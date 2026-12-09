"""PT1 DQN and DDPG learners shared by train_pt1_live.py, evaluation and tests.

The PT1 actor and plant run exclusively on R5; this module only validates
logged transitions and performs host gradient updates. Both learners share the
observation [y, reference], reward -(reference - next_y)^2, gamma 0.99, batch
size 32 and the 2-32-32 hidden ReLU layout of the bundled exports.

A learner object bundles everything train_pt1_live.py needs to know about one
algorithm: how a batch is started and recognized in the recording, the
exploration send field and its logged channel, recorded channels and live
plots, the network to upload, the host update and the checkpoint. The
registry of all learners, including PMSM DDPG, is learners.LEARNERS.
"""

import copy

import numpy as np
import torch
from torch import nn

GAMMA = 0.99
BATCH_SIZE = 32
EPISODES = 6
STEPS_PER_EPISODE = 500
TRANSITIONS = EPISODES * STEPS_PER_EPISODE
UPLOAD_PLOT = ("nn_update_received", "nn_update_expected")
# Logged by both actors; time and done are reconstructed from the episode counters.
COMMON_CHANNELS = ("actor", "episode", "episode_k", "y", "reference", "action_value",
                   "reward", "next_y", "isr_0", "isr_1", "isr_2", "isr_3")


def parameters(network):
    """Export Linear layers in uz_nn order for update_parameters_prototype."""
    # uz_nn stores [input, neuron], PyTorch Linear stores [neuron, input].
    return [{"weights": layer.weight.detach().numpy().T.flatten().tolist(),
             "bias": layer.bias.detach().numpy().tolist()}
            for layer in network if isinstance(layer, nn.Linear)]


def layer_shapes(network):
    """(inputs, neurons) per Linear layer, comparable with network_info()."""
    return [(layer.in_features, layer.out_features)
            for layer in network if isinstance(layer, nn.Linear)]


def validated_columns(data, actor_id, channels, exploration_channel, exploration):
    """Require one intact batch; never silently train on missing/repeated ticks."""
    channels = (*channels, "time", "done")
    rows = data.filter(data["JSO_pt1_actor"] == actor_id).select(
        [f"JSO_pt1_{name}" for name in channels]).to_numpy()
    if rows.shape != (TRANSITIONS, len(channels)) or not np.isfinite(rows).all():
        raise ValueError(f"Expected {TRANSITIONS:,} finite transitions; "
                         "check logging and ISR rate")
    col = {name: rows[:, i] for i, name in enumerate(channels)}
    k = np.arange(TRANSITIONS)
    for name, expected in (("time", k),
                           ("episode", k // STEPS_PER_EPISODE + 1),
                           ("episode_k", k % STEPS_PER_EPISODE),
                           ("done", (k % STEPS_PER_EPISODE == STEPS_PER_EPISODE - 1)
                            .astype(float))):
        if not np.array_equal(col[name], expected):
            raise ValueError(f"Invalid {name}: missing, duplicate or reordered samples")
    counter = np.zeros(TRANSITIONS, dtype=np.uint64)
    for i in range(4):
        limb = col[f"isr_{i}"]
        if not np.all((limb >= 0) & (limb <= 65535) & (limb == np.floor(limb))):
            raise ValueError("Invalid ISR counter limb")
        counter |= limb.astype(np.uint64) << (16 * i)
    if not np.all(np.diff(counter) == 1):
        raise ValueError("ISR counter gap: collection must log every ISR")
    if not np.all(col[exploration_channel] == np.float32(exploration)):
        raise ValueError(f"Firmware did not accept {exploration_channel}={exploration}")
    within_episode = col["done"][:-1] == 0
    if not np.array_equal(col["next_y"][:-1][within_episode], col["y"][1:][within_episode]):
        raise ValueError("Next observation does not match the next ISR")
    return col


def observations(col):
    """Pre- and post-action observations of a validated batch.

    Episode ends are time-limit truncations (as in workshop/env_pt1.py), not
    terminal plant states: bootstrap from the logged final observation, never
    from the following reset.
    """
    obs = np.column_stack((col["y"], col["reference"])).astype(np.float32)
    next_obs = np.column_stack((col["next_y"], col["reference"])).astype(np.float32)
    return obs, next_obs


def sample(replay, rng, steps):
    """Yield `steps` uniformly sampled float32/int64 minibatches as tensors."""
    population = list(replay)
    for _ in range(steps):
        batch = rng.sample(population, BATCH_SIZE)
        yield tuple(torch.from_numpy(np.asarray(column)) for column in zip(*batch))


# --------------------------------------------------------------------------- DQN

DQN_CHANNELS = (*COMMON_CHANNELS, "action_index", "epsilon")


def make_dqn_network():
    return nn.Sequential(nn.Linear(2, 32), nn.ReLU(), nn.Linear(32, 32),
                         nn.ReLU(), nn.Linear(32, 3))


def dqn_transitions(data, epsilon):
    col = validated_columns(data, 1, DQN_CHANNELS, "epsilon", epsilon)
    actions = col["action_index"]
    if not np.all(np.isin(actions, [0, 1, 2])):
        raise ValueError("Invalid DQN action index")
    obs, next_obs = observations(col)
    return list(zip(obs, actions.astype(np.int64), col["reward"].astype(np.float32),
                    next_obs, strict=True))


def train_dqn(network, target, optimizer, replay, rng, steps, updates):
    """Huber DQN updates; the target network is copied every ten updates."""
    loss = torch.tensor(float("nan"))
    for obs, action, reward, next_obs in sample(replay, rng, steps):
        with torch.no_grad():
            expected = reward + GAMMA * target(next_obs).max(1).values
        predicted = network(obs).gather(1, action[:, None]).squeeze(1)
        loss = nn.functional.smooth_l1_loss(predicted, expected)
        optimizer.zero_grad()
        loss.backward()
        nn.utils.clip_grad_norm_(network.parameters(), 10.0)
        optimizer.step()
        updates += 1
        if updates % 10 == 0:
            target.load_state_dict(network.state_dict())
    return updates, float(loss.detach())


class PT1Learner:
    """Collection interface shared by the PT1 actors (see train_pt1_live.py).

    A batch is EPISODES x STEPS_PER_EPISODE ISRs of one actor, started by a
    button; evaluation batches use the same references without exploration.
    """

    prefix = "JSO_pt1_"

    @staticmethod
    def batch_metrics(data):
        """Extra per-round progress metrics of a training batch."""
        return {}

    def start(self, uz, evaluation):
        from update_parameters_prototype import require_button

        # The PT1 demo is only wired in firmware whose button has this label.
        require_button(self.start_button, self.start_label)
        uz.button(self.start_button)

    @staticmethod
    def batch_size(evaluation):
        return TRANSITIONS

    def active(self, data):
        return data.filter(data["JSO_pt1_actor"] == self.actor_id)

    @staticmethod
    def finish(data):
        """Reconstruct time and done from the episode counters."""
        import polars as pl

        return data.with_columns(
            ((pl.col("JSO_pt1_episode") - 1) * STEPS_PER_EPISODE
             + pl.col("JSO_pt1_episode_k")).alias("JSO_pt1_time"),
            (pl.col("JSO_pt1_episode_k") == STEPS_PER_EPISODE - 1)
            .cast(pl.Float32).alias("JSO_pt1_done"))

    def batch_return(self, data, evaluation=False):
        return float(self.active(data)["JSO_pt1_reward"].sum())

    def summarize(self, data):
        """Evaluation batch report; requires all intact transitions, no exploration."""
        self.transitions(data, 0.0)
        active = self.active(data)
        episodes = []
        for episode in range(1, EPISODES + 1):
            samples = active.filter(active["JSO_pt1_episode"] == episode)
            error = samples["JSO_pt1_reference"] - samples["JSO_pt1_next_y"]
            episodes.append({
                "episode": episode,
                "reference": float(samples["JSO_pt1_reference"][0]),
                "return": float(samples["JSO_pt1_reward"].sum()),
                "rmse": float((error * error).mean() ** 0.5),
                "final_y": float(samples["JSO_pt1_next_y"][-1]),
            })
        return {"episodes": episodes, "return": float(active["JSO_pt1_reward"].sum())}


class DQNLearner(PT1Learner):
    """Workshop DQN: Adam 1e-4, Huber loss, gradient clip 10, epsilon-greedy."""

    name = "dqn"
    upload_target = "dqn"  # firmware NN target
    actor_id = 1
    start_button = 4
    start_label = "PT1-DQN"
    exploration_variable = "DQN-Epsilon"
    exploration_channel = "epsilon"
    channels = DQN_CHANNELS
    plots = (("y", "reference", "next_y"), ("action_value", "action_index"),
             ("reward",), ("epsilon",), ("episode", "episode_k"), UPLOAD_PLOT)

    def __init__(self, args):
        self.network = make_dqn_network()
        self.target = copy.deepcopy(self.network)
        self.optimizer = torch.optim.Adam(self.network.parameters(), lr=1e-4)
        self.updates = 0

    @property
    def policy(self):
        return self.network

    @staticmethod
    def exploration(iteration, rounds):
        """Epsilon from 1 to 0.05 over the first 10% of rounds."""
        return max(0.05, 1 - 0.95 * iteration / max(1, rounds * 0.1))

    @staticmethod
    def transitions(data, exploration):
        return dqn_transitions(data, exploration)

    def update(self, replay, rng, steps):
        self.updates, loss = train_dqn(self.network, self.target, self.optimizer,
                                       replay, rng, steps, self.updates)
        return {"loss": loss}

    def save(self, directory):
        torch.save(self.network.state_dict(), directory / "network.pt")


# -------------------------------------------------------------------------- DDPG

DDPG_CHANNELS = (*COMMON_CHANNELS, "noise_sigma")
TAU = 0.005


def make_ddpg_actor():
    """Deterministic policy; tanh output is the PT1 command in [-1, 1]."""
    return nn.Sequential(nn.Linear(2, 32), nn.ReLU(), nn.Linear(32, 32),
                         nn.ReLU(), nn.Linear(32, 1), nn.Tanh())


def make_ddpg_critic():
    """Q(observation, action); host only, never uploaded."""
    return nn.Sequential(nn.Linear(3, 32), nn.ReLU(), nn.Linear(32, 32),
                         nn.ReLU(), nn.Linear(32, 1))


def ddpg_transitions(data, sigma):
    col = validated_columns(data, 2, DDPG_CHANNELS, "noise_sigma", sigma)
    actions = col["action_value"].astype(np.float32)
    if not np.all((actions >= -1) & (actions <= 1)):
        raise ValueError("DDPG action outside [-1, 1]")
    obs, next_obs = observations(col)
    return list(zip(obs, actions[:, None], col["reward"].astype(np.float32),
                    next_obs, strict=True))


def soft_update(target, source, tau=TAU):
    with torch.no_grad():
        for t, s in zip(target.parameters(), source.parameters(), strict=True):
            t.mul_(1 - tau).add_(s, alpha=tau)


def train_ddpg(actor, critic, actor_target, critic_target, actor_optimizer,
               critic_optimizer, replay, rng, steps):
    """SB3-style DDPG: MSE critic, -Q actor loss, Polyak targets every update."""
    critic_loss = actor_loss = torch.tensor(float("nan"))
    for obs, action, reward, next_obs in sample(replay, rng, steps):
        with torch.no_grad():
            next_q = critic_target(torch.cat((next_obs, actor_target(next_obs)), 1))
            expected = reward + GAMMA * next_q.squeeze(1)
        predicted = critic(torch.cat((obs, action), 1)).squeeze(1)
        critic_loss = nn.functional.mse_loss(predicted, expected)
        critic_optimizer.zero_grad()
        critic_loss.backward()
        critic_optimizer.step()
        actor_loss = -critic(torch.cat((obs, actor(obs)), 1)).mean()
        actor_optimizer.zero_grad()
        actor_loss.backward()
        actor_optimizer.step()
        soft_update(critic_target, critic)
        soft_update(actor_target, actor)
    return float(critic_loss.detach()), float(actor_loss.detach())


class DDPGLearner(PT1Learner):
    """Settings of the bundled pt1_ddpg export (pt1_workshop_ddpg).

    Actor and critic Adam at 1e-3, tau 0.005, no gradient clipping, constant
    Gaussian action noise (sigma 0.1 by default) clipped to [-1, 1] on R5.
    """

    name = "ddpg"
    upload_target = "ddpg"  # firmware NN target
    actor_id = 2
    start_button = 5
    start_label = "PT1-DDPG"
    exploration_variable = "DDPG-Noise"
    exploration_channel = "noise_sigma"
    channels = DDPG_CHANNELS
    plots = (("y", "reference", "next_y"), ("action_value",), ("reward",),
             ("noise_sigma",), ("episode", "episode_k"), UPLOAD_PLOT)

    def __init__(self, args):
        self.noise_sigma = args.noise_sigma
        self.actor = make_ddpg_actor()
        self.critic = make_ddpg_critic()
        self.actor_target = copy.deepcopy(self.actor)
        self.critic_target = copy.deepcopy(self.critic)
        self.actor_optimizer = torch.optim.Adam(self.actor.parameters(), lr=1e-3)
        self.critic_optimizer = torch.optim.Adam(self.critic.parameters(), lr=1e-3)

    @property
    def policy(self):
        return self.actor

    def exploration(self, iteration, rounds):
        return self.noise_sigma

    @staticmethod
    def transitions(data, exploration):
        return ddpg_transitions(data, exploration)

    def update(self, replay, rng, steps):
        critic_loss, actor_loss = train_ddpg(
            self.actor, self.critic, self.actor_target, self.critic_target,
            self.actor_optimizer, self.critic_optimizer, replay, rng, steps)
        return {"critic_loss": critic_loss, "actor_loss": actor_loss}

    def save(self, directory):
        torch.save(self.actor.state_dict(), directory / "network.pt")
        torch.save(self.critic.state_dict(), directory / "critic.pt")

