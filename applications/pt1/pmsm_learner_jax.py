"""JAX copy of the PMSM DDPG/TD3 host learners (train_pt1_live.py --backend jax).

Same networks, losses, optimizers, target updates and hyperparameters as pmsm_learner.py;
the two files are independent and pmsm_learner.py does not import this one. What differs
is how an update call runs: all gradient steps of one call, including the drawing of the
minibatches, are one compiled loop (jax.lax.fori_loop inside jax.jit) instead of one
Python iteration per step. The networks are tiny, so the PyTorch time per step is mostly
call overhead, which the compiled loop does not have.

Interfaces to the rest of the trainer:

- Episode validation, rewards, metrics and the replay buffer are the NumPy code of
  pmsm_learner.py, used as it is.
- Networks are tuples of (weights, bias) per layer with weights[input, neuron], the uz_nn
  order, so that weights.flatten() is what the firmware takes.
- learner.policy, .actor, .critic (and the targets) are torch.nn.Sequential snapshots of
  the JAX parameters, refreshed on every access. Everything that takes the PyTorch actor
  (pt1_learner.parameters, export_policy, Trainer.upload, the simulator tools) works on
  them unchanged. They are read-only: a write to a snapshot does not reach the learner.
- Checkpoints are the state dicts of these snapshots, i.e. the same network.pt, critic.pt
  (and critic2.pt) files as the PyTorch learner writes. As there, the Adam moments are
  not part of a checkpoint.
- The replay buffer stays the host-side pmsm.ReplayBuffer. The compiled loop draws from a
  copy of it (ReplayMirror) that only receives the transitions added since the last call.

Random numbers: the initial networks come from the PyTorch initialization, so a seed
starts both backends from the same weights. The minibatch indices and the TD3 target
noise come from a JAX key that is drawn from the trainer's NumPy generator once per update
call, so the runs of the two backends differ after the first update.
"""

import copy
import functools
import math
import os
import weakref
from pathlib import Path

import jax
import jax.numpy as jnp
import numpy as np
import torch
from torch import nn

import pmsm_learner as pmsm

# CPU only: a GPU does not help with networks of this size, and without this jax warns
# about the missing CUDA build on every start. JAX_PLATFORMS in the environment has priority.
if "JAX_PLATFORMS" not in os.environ:
    jax.config.update("jax_platforms", "cpu")


def start_backend_single_threaded():
    """Start the JAX CPU backend with one worker thread.

    The backend sizes its thread pool to the CPUs this thread may run on at the moment it
    starts, and there is no option for it. With the pool of a 32-thread machine an update
    takes 0.43 to 0.48 ms, with one thread 0.25 ms: the matrices are too small to share. So
    the backend is started while this thread is limited to one CPU, and the limit is removed
    again right after. No effect if the backend already runs or the platform has no CPU
    affinity (the learner then works with the pool, only slower).
    """
    try:
        cpus = os.sched_getaffinity(0)
    except (AttributeError, OSError):
        return
    os.sched_setaffinity(0, {min(cpus)})
    try:
        jax.devices()
    finally:
        os.sched_setaffinity(0, cpus)


start_backend_single_threaded()

# torch.optim.Adam defaults.
ADAM_BETA1, ADAM_BETA2, ADAM_EPSILON = 0.9, 0.999, 1e-8
CRITIC_LEARNING_RATE = 1e-3
# One replay row: obs, action, reward, next_obs, done.
ROW = 2 * pmsm.OBSERVATIONS + 4
# Rows per call that copies new transitions into the mirror.
MIRROR_CHUNK = 32768


def from_torch(network):
    """Parameters of the Linear layers of a PyTorch network as JAX arrays in uz_nn order."""
    # uz_nn stores [input, neuron], PyTorch Linear stores [neuron, input].
    return tuple((jnp.asarray(layer.weight.detach().numpy().T.copy()),
                  jnp.asarray(layer.bias.detach().numpy().copy()))
                 for layer in network if isinstance(layer, nn.Linear))


def to_torch(network, params):
    """Copy JAX parameters into the Linear layers of a PyTorch network; returns it."""
    layers = [layer for layer in network if isinstance(layer, nn.Linear)]
    with torch.no_grad():
        for layer, (weights, bias) in zip(layers, params, strict=True):
            layer.weight.copy_(torch.from_numpy(np.asarray(weights).T.copy()))
            layer.bias.copy_(torch.from_numpy(np.asarray(bias).copy()))
    return network


def hidden(params, x):
    """All layers but the last with ReLU, then the last one without activation."""
    for weights, bias in params[:-1]:
        x = jax.nn.relu(x @ weights + bias)
    weights, bias = params[-1]
    return x @ weights + bias


def policy(actor, obs):
    """Action in [-1, 1] of the 9-64-2 actor."""
    return jnp.tanh(hidden(actor, obs))


def q_value(critic, obs, action):
    """Q(observation, action) of an 11-64-64-1 critic, one value per row."""
    return hidden(critic, jnp.concatenate((obs, action), axis=1))[:, 0]


def soft_update(target, source):
    """Polyak step of the target network towards its source."""
    return jax.tree.map(lambda t, s: t * (1 - pmsm.TAU) + s * pmsm.TAU, target, source)


def adam_init(params):
    """First and second moment (zeros) and the step count of torch.optim.Adam."""
    zeros = jax.tree.map(jnp.zeros_like, params)
    return zeros, zeros, jnp.zeros((), jnp.float32)


def adam(params, gradients, state, learning_rate):
    """One step of torch.optim.Adam (no weight decay, no amsgrad) with its bias correction."""
    first, second, count = state
    count = count + 1
    first = jax.tree.map(lambda m, g: ADAM_BETA1 * m + (1 - ADAM_BETA1) * g, first, gradients)
    second = jax.tree.map(lambda v, g: ADAM_BETA2 * v + (1 - ADAM_BETA2) * g * g, second,
                          gradients)
    # 1 - beta^count without the float32 rounding of beta itself.
    step = learning_rate / -jnp.expm1(count * math.log(ADAM_BETA1))
    correction = jnp.sqrt(-jnp.expm1(count * math.log(ADAM_BETA2)))
    params = jax.tree.map(
        lambda p, m, v: p - step * m / (jnp.sqrt(v) / correction + ADAM_EPSILON),
        params, first, second)
    return params, (first, second, count)


def actor_step(state, obs, actor_learning_rate):
    """-Q actor loss on the first critic and one Adam step; returns the new actor parts."""
    critic = state["critics"][0]

    def loss(actor):
        return -jnp.mean(q_value(critic, obs, policy(actor, obs)))

    actor_loss, gradients = jax.value_and_grad(loss)(state["actor"])
    actor, optimizer = adam(state["actor"], gradients, state["actor_optimizer"],
                            actor_learning_rate)
    return actor, optimizer, actor_loss


def critic_step(state, obs, action, expected):
    """Sum of the MSE losses of all critics and one Adam step on them together."""
    def loss(critics):
        return sum(jnp.mean((q_value(critic, obs, action) - expected) ** 2)
                   for critic in critics)

    critic_loss, gradients = jax.value_and_grad(loss)(state["critics"])
    critics, optimizer = adam(state["critics"], gradients, state["critic_optimizer"],
                              CRITIC_LEARNING_RATE)
    return critics, optimizer, critic_loss


def ddpg_step(state, batch, actor_learning_rate, train_actor=True):
    """One update of pmsm_learner.train_pmsm_ddpg on one minibatch.

    state: dict of actor, critics (a tuple of one), their targets and Adam states.
    Returns (state, critic_loss, actor_loss); the actor loss is NaN without actor update.
    """
    obs, action, reward, next_obs, done = batch
    next_q = q_value(state["critic_targets"][0], next_obs,
                     policy(state["actor_target"], next_obs))
    expected = reward + pmsm.GAMMA * (1 - done) * next_q
    critics, critic_optimizer, critic_loss = critic_step(state, obs, action, expected)
    state = {**state, "critics": critics, "critic_optimizer": critic_optimizer}
    actor_loss = jnp.float32(jnp.nan)
    if train_actor:
        actor, actor_optimizer, actor_loss = actor_step(state, obs, actor_learning_rate)
        state = {**state, "actor": actor, "actor_optimizer": actor_optimizer,
                 "actor_target": soft_update(state["actor_target"], actor)}
    state = {**state, "critic_targets": soft_update(state["critic_targets"], critics)}
    return state, critic_loss, actor_loss


def td3_step(state, batch, noise, delayed, actor_learning_rate, actor_loss, train_actor=True):
    """One update of pmsm_learner.train_pmsm_td3 on one minibatch.

    noise: standard normal values in the shape of the actions (target policy smoothing).
    delayed: True in every POLICY_DELAY-th step of a call, in which the actor (if
    train_actor) and all target networks are updated. actor_loss: the value of the
    previous step, returned again by a step without actor update.
    """
    obs, action, reward, next_obs, done = batch
    noise = jnp.clip(noise * pmsm.TARGET_NOISE_SIGMA, -pmsm.TARGET_NOISE_CLIP,
                     pmsm.TARGET_NOISE_CLIP)
    next_action = jnp.clip(policy(state["actor_target"], next_obs) + noise, -1.0, 1.0)
    next_q = jnp.minimum(*(q_value(target, next_obs, next_action)
                           for target in state["critic_targets"]))
    expected = reward + pmsm.GAMMA * (1 - done) * next_q
    critics, critic_optimizer, critic_loss = critic_step(state, obs, action, expected)
    state = {**state, "critics": critics, "critic_optimizer": critic_optimizer}

    def update(operands):
        state, actor_loss = operands
        if train_actor:
            actor, actor_optimizer, actor_loss = actor_step(state, obs, actor_learning_rate)
            state = {**state, "actor": actor, "actor_optimizer": actor_optimizer}
        return {**state,
                "critic_targets": soft_update(state["critic_targets"], state["critics"]),
                "actor_target": soft_update(state["actor_target"], state["actor"])}, actor_loss

    state, actor_loss = jax.lax.cond(delayed, update, lambda operands: operands,
                                     (state, actor_loss))
    return state, critic_loss, actor_loss


def split_rows(rows):
    """Replay rows -> (obs, action, reward, next_obs, done)."""
    n = pmsm.OBSERVATIONS
    return (rows[:, :n], rows[:, n:n + 2], rows[:, n + 2], rows[:, n + 3:2 * n + 3],
            rows[:, 2 * n + 3])


def draw(rows, size, batch_size, key, step):
    """Minibatch and TD3 target noise of step `step` (from 0) of the update call with `key`:
    batch_size of rows[:size], uniformly with replacement, and standard normal values."""
    index_key, noise_key = jax.random.split(jax.random.fold_in(key, step))
    batch = split_rows(rows[jax.random.randint(index_key, (batch_size,), 0, size)])
    return batch, jax.random.normal(noise_key, (batch_size, 2))


@functools.cache
def compiled_update(algorithm, batch_size, train_actor):
    """The update loop of one call as one compiled function.

    update(state, rows, size, steps, key, actor_learning_rate) runs `steps` updates, each
    on batch_size rows drawn uniformly from rows[:size], and returns the new state and the
    losses of the last step. size and steps are run-time values: a growing replay buffer
    or another number of steps does not compile again. Only the algorithm, the batch size
    and train_actor select a compiled function, and the capacity of the buffer (the shape
    of rows) is fixed for a run.
    """
    def update(state, rows, size, steps, key, actor_learning_rate):
        def body(step, carry):
            state, _, actor_loss = carry
            batch, noise = draw(rows, size, batch_size, key, step)
            if algorithm == "pmsm_ddpg":
                return ddpg_step(state, batch, actor_learning_rate, train_actor)
            # Steps count from 1 inside a call, as in train_pmsm_td3.
            delayed = (step + 1) % pmsm.POLICY_DELAY == 0
            return td3_step(state, batch, noise, delayed, actor_learning_rate, actor_loss,
                            train_actor)

        nan = jnp.float32(jnp.nan)
        return jax.lax.fori_loop(0, steps, body, (state, nan, nan))

    return jax.jit(update)


@functools.cache
def compiled_mirror_write(chunk_rows):
    """write(rows, chunk, start, count): the first `count` of the chunk_rows rows of
    `chunk` go to the ring positions from `start` on. A fixed chunk size, so that episodes
    of any length use the same compiled function."""
    def write(rows, chunk, start, count):
        # Rows past `count` repeat the last valid one (index and value): a harmless rewrite.
        index = (start + jnp.minimum(jnp.arange(chunk_rows), count - 1)) % rows.shape[0]
        return rows.at[index].set(chunk)

    # The old array is given up, so the rows are written in place instead of into a copy.
    return jax.jit(write, donate_argnums=0)


class ReplayMirror:
    """Copy of a pmsm.ReplayBuffer as one (capacity, 22) JAX array for the compiled loop.

    A NumPy array handed to a compiled function is copied in full on every call (0.1 s for
    1.5 million transitions, as much as a thousand updates take). The mirror is a JAX array,
    which is passed without a copy, and sync() writes only the transitions that the buffer
    got since the last call (ReplayBuffer.written), at the same ring positions. It costs
    the memory of the buffer a second time (88 bytes per transition of capacity).
    """

    def __init__(self, chunk_rows=MIRROR_CHUNK):
        self.chunk_rows = chunk_rows
        self.source = None
        self.written = 0
        self.rows = None
        self.copied = 0  # transitions that the last sync() copied

    def sync(self, replay):
        """Bring the mirror up to date with `replay` and return its rows."""
        if (self.rows is None or self.source is None or self.source() is not replay
                or self.rows.shape[0] != replay.capacity):
            self.source = weakref.ref(replay)
            self.rows = jnp.zeros((replay.capacity, ROW), jnp.float32)
            pending = replay.size
        else:
            # More than the buffer holds: only the surviving ones are left to copy.
            pending = min(replay.written - self.written, replay.size)
        self.written = replay.written
        self.copied = pending
        write = compiled_mirror_write(self.chunk_rows)
        for offset in range(0, pending, self.chunk_rows):
            count = min(self.chunk_rows, pending - offset)
            start = (replay.position - pending + offset) % replay.capacity
            index = (start + np.minimum(np.arange(self.chunk_rows), count - 1)) % replay.capacity
            chunk = np.column_stack([getattr(replay, name)[index] for name in replay.COLUMNS])
            self.rows = write(self.rows, chunk, start, count)
        return self.rows


class PMSMDDPGLearner:
    """DDPG for the IEMDC 9-observation PMSM current controller, computed with JAX.

    The JAX counterpart of pmsm_learner.PMSMDDPGLearner with the same interface towards
    the trainer; see the module text for what the PyTorch-typed attributes are.
    """

    name = "pmsm_ddpg"
    upload_target = "pmsm_ddpg"  # firmware NN target the policy is uploaded to
    prefix = pmsm.PREFIX
    plots = pmsm.PMSMDDPGLearner.plots
    critic_files = ("critic.pt",)

    def __init__(self, args):
        self.noise_sigma = args.noise_sigma
        self.overcurrent_penalty = getattr(args, "overcurrent_penalty",
                                           pmsm.OVERCURRENT_PENALTY)
        self.reward = getattr(args, "reward", pmsm.REWARDS[0])
        self.reward_bad = getattr(args, "reward_bad", pmsm.REWARD_BAD)
        self.actor_learning_rate = getattr(args, "actor_learning_rate",
                                           pmsm.ACTOR_LEARNING_RATE)
        # PyTorch initialization, in the order in which the PyTorch learner creates its
        # networks: the same torch seed gives the same starting weights in both backends.
        # The PyTorch networks then serve as the snapshots that the properties hand out.
        critics = [pmsm.make_pmsm_critic() for _ in self.critic_files[1:]]
        self._actor = pmsm.make_pmsm_actor()
        self._critics = (pmsm.make_pmsm_critic(), *critics)
        self._actor_target = copy.deepcopy(self._actor)
        self._critic_targets = copy.deepcopy(self._critics)
        actor = from_torch(self._actor)
        critics = tuple(from_torch(critic) for critic in self._critics)
        self.state = {"actor": actor, "critics": critics,
                      "actor_optimizer": adam_init(actor),
                      "critic_optimizer": adam_init(critics)}
        self.sync_targets()
        self.mirror = ReplayMirror()

    @property
    def actor(self):
        return to_torch(self._actor, self.state["actor"])

    policy = actor

    @property
    def critic(self):
        return to_torch(self._critics[0], self.state["critics"][0])

    @property
    def actor_target(self):
        return to_torch(self._actor_target, self.state["actor_target"])

    @property
    def critic_target(self):
        return to_torch(self._critic_targets[0], self.state["critic_targets"][0])

    def networks(self):
        """Checkpoint file name -> snapshot of the network; the actor is network.pt."""
        critics = {name: to_torch(self._critics[i], self.state["critics"][i])
                   for i, name in enumerate(self.critic_files)}
        return {"network.pt": self.actor, **critics}

    def sync_targets(self):
        self.state = {**self.state, "actor_target": self.state["actor"],
                      "critic_targets": self.state["critics"]}

    def set_actor(self, params):
        """Replace the actor by (weights[input, neuron], bias) per layer; targets follow."""
        params = tuple((jnp.asarray(weights, jnp.float32), jnp.asarray(bias, jnp.float32))
                       for weights, bias in params)
        shapes = [(w.shape, b.shape) for w, b in params]
        if shapes != [(w.shape, b.shape) for w, b in self.state["actor"]]:
            raise ValueError(f"Actor parameters of shapes {shapes} do not fit the 9-64-2 actor")
        self.state = {**self.state, "actor": params}
        self.sync_targets()

    def load_checkpoint(self, path):
        """Start from the run directory of a previous run of the same algorithm.

        Actor and critics are loaded together. An actor without its critics would be
        pulled away from its policy by the first updates of an untrained critic.
        """
        path = Path(path)
        networks = self.networks()
        missing = [name for name in networks if not (path / name).is_file()]
        if missing:
            raise FileNotFoundError(
                f"Checkpoint {path} lacks {', '.join(missing)}; use the run directory of a "
                f"{self.name} run")
        for name, network in networks.items():
            network.load_state_dict(torch.load(path / name, weights_only=True))
        self.state = {**self.state, "actor": from_torch(networks["network.pt"]),
                      "critics": tuple(from_torch(networks[name])
                                       for name in self.critic_files)}
        self.sync_targets()
        return list(networks)

    def transitions(self, episode):
        return pmsm.episode_transitions(episode, self.overcurrent_penalty, self.reward,
                                        self.reward_bad)

    def metrics(self, episode):
        return pmsm.episode_metrics(episode, self.overcurrent_penalty, self.reward,
                                    self.reward_bad)

    def zero_actor_output(self):
        """Start with an actor that commands 0 V for every input (--actor-output-zero).

        Only the output layer is zeroed; the hidden layer keeps its random weights, so the
        output weights get a gradient from the first update on (see pmsm_learner.py).
        """
        *first, (weights, bias) = self.state["actor"]
        self.set_actor((*first, (jnp.zeros_like(weights), jnp.zeros_like(bias))))

    def update(self, replay, rng, steps, train_actor=True):
        """`steps` updates on minibatches of replay.batch_size transitions, as one compiled
        loop. The first call of a process compiles it (see compiled_update)."""
        if len(replay) == 0:
            raise ValueError("Replay buffer is empty")
        run = compiled_update(self.name, replay.batch_size, bool(train_actor))
        key = jax.random.key(int(rng.integers(0, 2**31)))
        self.state, critic_loss, actor_loss = run(
            self.state, self.mirror.sync(replay), len(replay), int(steps), key,
            self.actor_learning_rate)
        return {"critic_loss": float(critic_loss), "actor_loss": float(actor_loss)}

    def save(self, directory):
        for name, network in self.networks().items():
            torch.save(network.state_dict(), directory / name)

    def load_actor_csv(self, directory):
        """Load an externally trained actor from layer CSVs in uz_nn order.

        Accepts the names of this trainer's export (layer1_weights.csv, ...) and of the
        IEMDC reference (ac_layer1_weights.csv, ..., ac_layer_out_bias.csv). There are no
        critics, so such an actor can be evaluated but not trained further.
        """
        directory = Path(directory)
        for names in pmsm.ACTOR_CSV_NAMES:
            if all((directory / f"{name}_{kind}.csv").is_file()
                   for name in names for kind in ("weights", "bias")):
                break
        else:
            raise FileNotFoundError(
                f"{directory} holds no actor: expected layer1/layer2 or ac_layer1/ac_layer_out "
                "_weights.csv and _bias.csv")
        params = []
        for (old_weights, old_bias), name in zip(self.state["actor"], names, strict=True):
            weights = pmsm.read_csv_values(directory / f"{name}_weights.csv")
            bias = pmsm.read_csv_values(directory / f"{name}_bias.csv")
            inputs, neurons = old_weights.shape
            if (weights.size, bias.size) != (old_weights.size, old_bias.size):
                raise ValueError(
                    f"{name}: {weights.size} weights and {bias.size} biases do not fit "
                    f"the {inputs}-{neurons} layer of the firmware actor")
            # The CSV is in uz_nn order [input, neuron], as the JAX parameters are.
            params.append((weights.reshape(inputs, neurons), bias))
        self.set_actor(params)
        return [f"{name}_{kind}.csv" for name in names for kind in ("weights", "bias")]


class PMSMTD3Learner(PMSMDDPGLearner):
    """TD3 for the same firmware actor, computed with JAX: twin critics, clipped double Q,
    target policy smoothing, actor and target updates every 2nd critic update. The JAX
    counterpart of pmsm_learner.PMSMTD3Learner.
    """

    name = "pmsm_td3"
    upload_target = "pmsm_ddpg"
    critic_files = ("critic.pt", "critic2.pt")

    @property
    def critic2(self):
        return to_torch(self._critics[1], self.state["critics"][1])

    @property
    def critic2_target(self):
        return to_torch(self._critic_targets[1], self.state["critic_targets"][1])
