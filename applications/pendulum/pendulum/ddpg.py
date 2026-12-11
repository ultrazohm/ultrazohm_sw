"""JAX DDPG for the pendulum (CONTRACT.md section 3).

* actor  6-64-64-1, ReLU hidden, tanh output (firmware: uz_exported_actor / uz_nn)
* critic 7-256-256-1, ReLU hidden, linear output, input = [obs, action]
* Adam (optax), soft target updates (tau), gamma 0.99, bootstrapping cut only on terminal
* optional TD3 stabilisers (``Hyper.td3()`` / ``algorithm="td3"``): twin critics with clipped double-Q
  target, target-policy smoothing, delayed actor updates. The actor (and thus the firmware export) is
  identical for both; plain DDPG over-estimates "push into the end stop" and collapses on this task.
* ``update`` runs ``n_steps`` minibatch updates in one jit'ed ``lax.fori_loop``; minibatches are
  drawn on the host from the numpy ReplayBuffer and passed as a (n_steps, B, ...) block.
* n-step returns (``nstep_transitions``): the bootstrap discount of an m-step transition is encoded in the
  ``done`` column as ``done = 1 - gamma^(m-1) * (not terminal)`` so that the standard 1-step target
  ``r + gamma (1 - done) Q'`` becomes ``R_m + gamma^m Q'``. done = 1 still means terminal, done = 0 a
  normal 1-step transition, so the buffer/update API is unchanged.
* Device agnostic: runs on the GPU automatically when a CUDA jaxlib is installed.

Weights are stored as W[in, out] (uz_nn order: x @ W + b), so ``W.flatten()`` is the firmware layout.
"""

from __future__ import annotations

import dataclasses
import functools
import json
from pathlib import Path
from typing import NamedTuple

import jax
import jax.numpy as jnp
import numpy as np
import optax

from . import params as params_mod

Layers = list  # list of (W, b)


# ------------------------------------------------------------------ networks
def init_mlp(key, sizes: list[int], final_scale: float = 1.0) -> Layers:
    layers = []
    keys = jax.random.split(key, len(sizes) - 1)
    for i, (k, n_in, n_out) in enumerate(zip(keys, sizes[:-1], sizes[1:])):
        bound = 1.0 / np.sqrt(n_in)  # PyTorch Linear default (uniform +-1/sqrt(in))
        kw, kb = jax.random.split(k)
        if i == len(sizes) - 2:
            bound = bound * final_scale
        W = jax.random.uniform(kw, (n_in, n_out), jnp.float32, -bound, bound)
        b = jax.random.uniform(kb, (n_out,), jnp.float32, -bound, bound)
        layers.append((W, b))
    return layers


def _layer_norm(x, eps=1e-5):
    mu = jnp.mean(x, axis=-1, keepdims=True)
    var = jnp.var(x, axis=-1, keepdims=True)
    return (x - mu) * jax.lax.rsqrt(var + eps)


def mlp(layers: Layers, x, final=None, layer_norm: bool = False):
    for W, b in layers[:-1]:
        h = x @ W + b
        x = jax.nn.relu(_layer_norm(h) if layer_norm else h)
    W, b = layers[-1]
    x = x @ W + b
    return final(x) if final is not None else x


def actor_apply(layers: Layers, obs):
    return mlp(layers, obs, jnp.tanh)


def actor_preact(layers: Layers, obs):
    return mlp(layers, obs)


def critic_apply(layers: Layers, obs, action, layer_norm: bool = False):
    return mlp(layers, jnp.concatenate([obs, action], axis=-1), layer_norm=layer_norm)[..., 0]


def actor_forward_np(layers, obs: np.ndarray) -> np.ndarray:
    """Numpy forward of the actor (threads/viewers/fake UZ), same arithmetic as uz_nn."""
    x = np.asarray(obs, np.float32)
    for W, b in layers[:-1]:
        x = np.maximum(x @ np.asarray(W) + np.asarray(b), 0.0)
    W, b = layers[-1]
    return np.tanh(x @ np.asarray(W) + np.asarray(b))


# ------------------------------------------------------------------ hyper parameters / state
@dataclasses.dataclass(frozen=True)
class Hyper:
    actor_lr: float = 1e-4
    critic_lr: float = 1e-3
    gamma: float = 0.99
    tau: float = 0.005
    batch_size: int = 256
    actor_layers: tuple = (6, 64, 64, 1)
    critic_layers: tuple = (7, 256, 256, 1)
    grad_clip: float = 10.0
    actor_final_scale: float = 0.1  # small initial actions
    preact_penalty: float = 0.0  # lambda * mean(z^2) of the pre-tanh actor output (keeps tanh out of saturation)
    # TD3 stabilisers (Fujimoto et al. 2018); all off = plain DDPG.
    twin: bool = False  # clipped double-Q with a second critic
    target_noise: float = 0.0  # target-policy smoothing sigma
    noise_clip: float = 0.5
    policy_delay: int = 1  # actor/target update every n-th critic update
    # Critic-only layer normalisation (no affine parameters) before every hidden ReLU: keeps the Q values
    # bounded at high update-to-data ratios (Ball et al. 2023 RLPD, Nauman et al. 2024 BRO). The actor is
    # untouched (firmware uz_nn has no normalisation).
    critic_layernorm: bool = False

    @classmethod
    def td3(cls, **kw) -> "Hyper":
        base = dict(twin=True, target_noise=0.2, noise_clip=0.5, policy_delay=2)
        base.update(kw)
        return cls(**base)


class State(NamedTuple):
    actor: Layers
    critic: Layers
    actor_t: Layers
    critic_t: Layers
    actor_opt: optax.OptState
    critic_opt: optax.OptState
    step: jax.Array
    critic2: Layers
    critic2_t: Layers
    critic2_opt: optax.OptState
    key: jax.Array


def _optimizers(h: Hyper):
    a = optax.chain(optax.clip_by_global_norm(h.grad_clip), optax.adam(h.actor_lr))
    c = optax.chain(optax.clip_by_global_norm(h.grad_clip), optax.adam(h.critic_lr))
    return a, c


def _soft(target, online, tau):
    return jax.tree_util.tree_map(lambda t, o: (1.0 - tau) * t + tau * o, target, online)


def _select(flag, new, old):
    return jax.tree_util.tree_map(lambda n, o: jnp.where(flag, n, o), new, old)


@functools.partial(jax.jit, static_argnames=("h", "train_actor"))
def _update(state: State, batch, h: Hyper, train_actor: bool = True):
    """batch = (obs, act, rew, next_obs, done) each with leading (n_steps, B)."""
    a_opt, c_opt = _optimizers(h)
    n_steps = batch[0].shape[0]

    def one(i, carry):
        st, closs, aloss = carry
        obs, act, rew, nobs, done = (x[i] for x in batch)
        key, k_noise = jax.random.split(st.key)
        next_a = actor_apply(st.actor_t, nobs)
        if h.target_noise > 0.0:
            eps = jnp.clip(h.target_noise * jax.random.normal(k_noise, next_a.shape), -h.noise_clip, h.noise_clip)
            next_a = jnp.clip(next_a + eps, -1.0, 1.0)
        q_next = critic_apply(st.critic_t, nobs, next_a, h.critic_layernorm)
        if h.twin:
            q_next = jnp.minimum(q_next, critic_apply(st.critic2_t, nobs, next_a, h.critic_layernorm))
        target = jax.lax.stop_gradient(rew + h.gamma * (1.0 - done) * q_next)

        def critic_loss(c):
            return jnp.mean((critic_apply(c, obs, act, h.critic_layernorm) - target) ** 2)

        cl, cg = jax.value_and_grad(critic_loss)(st.critic)
        cu, copt = c_opt.update(cg, st.critic_opt, st.critic)
        critic = optax.apply_updates(st.critic, cu)
        if h.twin:
            cl2, cg2 = jax.value_and_grad(critic_loss)(st.critic2)
            cu2, copt2 = c_opt.update(cg2, st.critic2_opt, st.critic2)
            critic2 = optax.apply_updates(st.critic2, cu2)
            cl = 0.5 * (cl + cl2)
        else:
            critic2, copt2 = st.critic2, st.critic2_opt

        def actor_loss(a):
            z = actor_preact(a, obs)
            loss = -jnp.mean(critic_apply(critic, obs, jnp.tanh(z), h.critic_layernorm))
            if h.preact_penalty > 0.0:
                loss = loss + h.preact_penalty * jnp.mean(z**2)
            return loss

        do_actor = (st.step % h.policy_delay) == 0
        if train_actor:
            al, ag = jax.value_and_grad(actor_loss)(st.actor)
            au, aopt = a_opt.update(ag, st.actor_opt, st.actor)
            actor = _select(do_actor, optax.apply_updates(st.actor, au), st.actor)
            aopt = _select(do_actor, aopt, st.actor_opt)
        else:
            al, actor, aopt = actor_loss(st.actor), st.actor, st.actor_opt
        tau_eff = jnp.where(do_actor, h.tau, 0.0)
        st = State(
            actor,
            critic,
            _soft(st.actor_t, actor, tau_eff),
            _soft(st.critic_t, critic, tau_eff),
            aopt,
            copt,
            st.step + 1,
            critic2,
            _soft(st.critic2_t, critic2, tau_eff) if h.twin else st.critic2_t,
            copt2,
            key,
        )
        return st, closs + cl, aloss + al

    z = jnp.zeros((), jnp.float32)
    state, closs, aloss = jax.lax.fori_loop(0, n_steps, one, (state, z, z))
    return state, {"critic_loss": closs / n_steps, "actor_loss": aloss / n_steps}


_act = jax.jit(actor_apply)


class DDPG:
    """Immutable-style wrapper: ``agent = agent.update(batch, n)`` returns a new agent."""

    def __init__(self, state: State, hyper: Hyper, P: dict | None = None, meta: dict | None = None):
        self.state = state
        self.hyper = hyper
        self.P = P
        self.meta = dict(meta or {})
        self.last_metrics: dict = {}

    @classmethod
    def create(cls, P: dict | None = None, seed: int = 0, **hyper) -> "DDPG":
        if P is not None:
            net = P["network"]
            hyper.setdefault("actor_layers", tuple(net["actor_layers"]))
            hyper.setdefault("critic_layers", tuple(net["critic_layers"]))
        algorithm = hyper.pop("algorithm", "ddpg")
        hyper = {k: tuple(v) if isinstance(v, list) else v for k, v in hyper.items()}
        h = Hyper.td3(**hyper) if algorithm == "td3" else Hyper(**hyper)
        ka, kc, kc2, kn = jax.random.split(jax.random.PRNGKey(seed), 4)
        actor = init_mlp(ka, list(h.actor_layers), h.actor_final_scale)
        critic = init_mlp(kc, list(h.critic_layers))
        critic2 = init_mlp(kc2, list(h.critic_layers))
        a_opt, c_opt = _optimizers(h)
        state = State(actor, critic, actor, critic, a_opt.init(actor), c_opt.init(critic), jnp.zeros((), jnp.int32),
                      critic2, critic2, c_opt.init(critic2), kn)
        return cls(state, h, P)

    # ---------------------------------------------------------------- acting
    def act(self, obs):
        """Deterministic actions for a batch (or a single) observation(s)."""
        return _act(self.state.actor, jnp.asarray(obs, jnp.float32))

    @property
    def actor_params(self) -> Layers:
        return self.state.actor

    def actor_layers_np(self) -> list[tuple[np.ndarray, np.ndarray]]:
        return [(np.asarray(W, np.float32), np.asarray(b, np.float32)) for W, b in self.state.actor]

    # ---------------------------------------------------------------- learning
    def update(self, batch, n_steps: int | None = None, train_actor: bool = True) -> "DDPG":
        """batch: tuple (obs, act, rew, next_obs, done) shaped (n_steps, B, ...) or (n_steps*B, ...)."""
        batch = tuple(jnp.asarray(x, jnp.float32) for x in batch)
        if n_steps is not None and batch[0].shape[0] != n_steps:
            batch = tuple(x.reshape((n_steps, -1) + x.shape[1:]) for x in batch)
        state, metrics = _update(self.state, batch, self.hyper, train_actor)
        new = DDPG(state, self.hyper, self.P, self.meta)
        new.last_metrics = metrics
        return new

    @property
    def steps(self) -> int:
        return int(self.state.step)


# ------------------------------------------------------------------ n-step returns
def nstep_transitions(obs, act, rew, obs_next, terminal, valid, n: int, gamma: float):
    """Turn (T, N, ...) rollout arrays into n-step transitions (flattened, only valid starts).

    For every valid start t: R = sum_{k<m} gamma^k r_{t+k}, next = obs_next[t+m-1], where m <= n stops at a
    terminal transition or at the end of the valid data (truncation -> bootstrap). Returns
    (obs, act, R, next_obs, done) with done encoding the bootstrap discount (see module docstring).
    """
    obs, act, rew, obs_next = (np.asarray(x, np.float32) for x in (obs, act, rew, obs_next))
    terminal = np.asarray(terminal, bool)
    valid = np.asarray(valid, bool)
    T = rew.shape[0]
    R = np.zeros_like(rew)
    disc = np.ones_like(rew)  # gamma^(m-1) of the last included step
    alive = valid.copy()  # still accumulating
    last = np.repeat(np.arange(T)[:, None], rew.shape[1], axis=1)
    ended_terminal = np.zeros_like(terminal)
    for k in range(n):
        idx = np.arange(T) + k
        inb = idx < T
        idx_c = np.minimum(idx, T - 1)
        step_valid = alive & inb[:, None] & valid[idx_c]
        R = R + np.where(step_valid, (gamma**k) * rew[idx_c], 0.0)
        last = np.where(step_valid, idx_c[:, None], last)
        disc = np.where(step_valid, gamma**k, disc)
        hit = step_valid & terminal[idx_c]
        ended_terminal |= hit
        alive = step_valid & ~terminal[idx_c]
    cols = np.arange(rew.shape[1])[None, :].repeat(T, axis=0)
    nxt = obs_next[last, cols]
    done = np.where(ended_terminal, 1.0, 1.0 - disc).astype(np.float32)
    sel = valid.reshape(-1)
    flat = lambda x: x.reshape((-1,) + x.shape[2:])[sel]  # noqa: E731
    return flat(obs), flat(act), flat(R.astype(np.float32)), flat(nxt), flat(done)


# ------------------------------------------------------------------ replay buffer
class ReplayBuffer:
    """Numpy ring buffer; ``sample_block(n_steps, B)`` returns (n_steps, B, ...) arrays."""

    def __init__(self, capacity: int, obs_dim: int = 6, act_dim: int = 1, seed: int = 0):
        self.capacity = int(capacity)
        self.obs = np.zeros((capacity, obs_dim), np.float32)
        self.act = np.zeros((capacity, act_dim), np.float32)
        self.rew = np.zeros((capacity,), np.float32)
        self.next_obs = np.zeros((capacity, obs_dim), np.float32)
        self.done = np.zeros((capacity,), np.float32)
        self.ptr = 0
        self.size = 0
        self.rng = np.random.default_rng(seed)

    def __len__(self) -> int:
        return self.size

    def add(self, obs, act, rew, next_obs, done) -> None:
        obs = np.asarray(obs, np.float32).reshape(-1, self.obs.shape[1])
        n = obs.shape[0]
        if n == 0:
            return
        if n > self.capacity:
            raise ValueError("batch larger than the buffer")
        idx = (self.ptr + np.arange(n)) % self.capacity
        self.obs[idx] = obs
        self.act[idx] = np.asarray(act, np.float32).reshape(n, -1)
        self.rew[idx] = np.asarray(rew, np.float32).reshape(n)
        self.next_obs[idx] = np.asarray(next_obs, np.float32).reshape(n, -1)
        self.done[idx] = np.asarray(done, np.float32).reshape(n)
        self.ptr = int((self.ptr + n) % self.capacity)
        self.size = int(min(self.size + n, self.capacity))

    def sample_block(self, n_steps: int, batch_size: int):
        idx = self.rng.integers(0, self.size, size=(n_steps, batch_size))
        return (self.obs[idx], self.act[idx], self.rew[idx], self.next_obs[idx], self.done[idx])

    def sample(self, batch_size: int):
        return tuple(x[0] for x in self.sample_block(1, batch_size))

    def save(self, path) -> None:
        n = self.size
        np.savez_compressed(path, obs=self.obs[:n], act=self.act[:n], rew=self.rew[:n],
                            next_obs=self.next_obs[:n], done=self.done[:n])

    def load(self, path) -> None:
        with np.load(path) as z:
            self.add(z["obs"], z["act"], z["rew"], z["next_obs"], z["done"])


# ------------------------------------------------------------------ checkpoints
def save_checkpoint(agent: DDPG, path, extra: dict | None = None) -> Path:
    """Write ``<path>.npz`` (all state leaves) and ``<path>.json`` (hyper, params hash, meta)."""
    path = Path(path)
    if path.suffix == ".npz":
        path = path.with_suffix("")
    path.parent.mkdir(parents=True, exist_ok=True)
    leaves = jax.tree_util.tree_leaves(agent.state)
    np.savez(path.with_suffix(".npz"), *[np.asarray(x) for x in leaves])
    meta = {
        "format": "pendulum-ddpg-v1",
        "hyper": dataclasses.asdict(agent.hyper),
        "params_hash": params_mod.params_hash(agent.P) if agent.P else None,
        "updates": agent.steps,
        **agent.meta,
        **(extra or {}),
    }
    path.with_suffix(".json").write_text(json.dumps(meta, indent=2, default=float) + "\n")
    return path.with_suffix(".npz")


def load_checkpoint(path, P: dict | None = None, check_params: bool = False) -> DDPG:
    path = Path(path)
    if path.is_dir():
        path = path / "agent"
    if path.suffix == ".npz":
        path = path.with_suffix("")
    meta = json.loads(path.with_suffix(".json").read_text())
    hyper = {k: tuple(v) if isinstance(v, list) else v for k, v in meta["hyper"].items()}
    skeleton = DDPG.create(None, 0, **hyper)
    treedef = jax.tree_util.tree_structure(skeleton.state)
    with np.load(path.with_suffix(".npz")) as z:
        leaves = [jnp.asarray(z[f"arr_{i}"]) for i in range(len(z.files))]
    state = jax.tree_util.tree_unflatten(treedef, leaves)
    if check_params and P is not None and meta.get("params_hash") not in (None, params_mod.params_hash(P)):
        raise ValueError(f"{path}: trained with different pendulum_params.json (hash {meta['params_hash']})")
    meta_rest = {k: v for k, v in meta.items() if k not in ("hyper", "format", "params_hash", "updates")}
    return DDPG(state, skeleton.hyper, P, meta_rest)
