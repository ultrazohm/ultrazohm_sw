"""Vectorised MJX environment and on-device rollouts (fast mode).

Every environment has its own randomised plant: the varying model fields (``plant.VARYING_FIELDS``)
are taken from CPU models after ``plant.apply_params`` + ``mj_setConst`` and stacked into a batched
``mjx.Model`` (vmapped with in_axes=0 on those fields only). Drive parameters (kt, current-loop alpha,
actuation delay) are per-environment arrays. One agent step = ``physics_substeps`` MJX steps.

``rollout`` runs a whole batch of episodes in one ``lax.scan`` with the actor inside, so collection
stays on the device (CPU here, GPU on the A6000 box).
"""

from __future__ import annotations

import functools
from typing import NamedTuple

import jax
import jax.numpy as jnp
import mujoco
import numpy as np
from mujoco import mjx

from . import plant as plant_mod
from . import reward as reward_mod
from .obs import observe, wrap_angle


class DriveParams(NamedTuple):
    force_per_amp: jax.Array  # kt * 2 / d       (N,)
    alpha: jax.Array  # current-loop discrete gain per physics step (N,)
    delay: jax.Array  # actuation delay in physics substeps (N,) int32


class EnvState(NamedTuple):
    data: mjx.Data
    iq: jax.Array
    prev_cmd: jax.Array
    a_prev: jax.Array
    t: jax.Array  # agent step index
    active: jax.Array  # False after a terminal transition


class Rollout(NamedTuple):
    obs: jax.Array  # (T, N, 6)
    action: jax.Array  # (T, N, 1) applied (after noise, clipped)
    actor: jax.Array  # (T, N, 1) actor output before noise
    obs_next: jax.Array  # (T, N, 6)
    reward: jax.Array  # (T, N)
    terminal: jax.Array  # (T, N) bool
    valid: jax.Array  # (T, N) bool, transition happened (env active before the step)
    x: jax.Array  # (T, N) cart position after the step
    theta: jax.Array  # (T, N) wrapped angle after the step


class MjxEnv:
    def __init__(self, P: dict, model_path=None):
        self.P = P
        self.cpu_model = plant_mod.load_model(model_path)
        self.base = mjx.put_model(self.cpu_model)
        self.substeps = int(P["timing"]["physics_substeps"])
        self.dt = float(self.cpu_model.opt.timestep)
        self.i_rl = float(P["limits"]["iq_rl_max_A"])
        self.i_max = float(P["motor"]["I_max_A"])
        self.d = float(P["mechanics"]["pulley_diameter_m"])
        self.episode_steps = int(P["episode"]["steps"])
        self._in_axes = None

    # ---------------------------------------------------------------- parameters
    def batch_params(self, plant_params: list[plant_mod.PlantParams]):
        """Batched mjx.Model and DriveParams for a list of PlantParams (host side, numpy)."""
        fields = {name: [] for name in plant_mod.VARYING_FIELDS}
        model = plant_mod.load_model()
        for pp in plant_params:
            plant_mod.apply_params(model, pp)
            for name, value in plant_mod.model_fields(model).items():
                fields[name].append(value)
        stacked = {name: jnp.asarray(np.stack(values)) for name, values in fields.items()}
        mx = self.base.replace(**stacked)
        drive = DriveParams(
            force_per_amp=jnp.asarray([pp.kt * 2.0 / self.d for pp in plant_params], jnp.float32),
            alpha=jnp.asarray([plant_mod.current_alpha(self.dt, pp.tau_i) for pp in plant_params], jnp.float32),
            delay=jnp.asarray([pp.delay_substeps for pp in plant_params], jnp.int32),
        )
        return mx, drive

    def model_in_axes(self):
        if self._in_axes is None:
            axes = jax.tree_util.tree_map(lambda _: None, self.base)
            self._in_axes = axes.replace(**{name: 0 for name in plant_mod.VARYING_FIELDS})
        return self._in_axes

    # ---------------------------------------------------------------- single env
    def _reset_one(self, mx, x, theta, x_dot, theta_dot):
        data = mjx.make_data(mx)
        data = data.replace(qpos=jnp.stack([x, theta]), qvel=jnp.stack([x_dot, theta_dot]))
        data = mjx.forward(mx, data)
        z = jnp.zeros((), jnp.float32)
        return EnvState(data, z, z, z, jnp.zeros((), jnp.int32), jnp.ones((), bool))

    def _step_one(self, mx, drive: DriveParams, state: EnvState, iq_ref):
        cmd = jnp.clip(iq_ref, -self.i_max, self.i_max)

        def substep(k, carry):
            data, iq = carry
            target = jnp.where(k < drive.delay, state.prev_cmd, cmd)
            iq = iq + drive.alpha * (target - iq)
            data = data.replace(ctrl=jnp.reshape(drive.force_per_amp * iq, (1,)))
            data = mjx.step(mx, data)
            return data, iq

        data, iq = jax.lax.fori_loop(0, self.substeps, substep, (state.data, state.iq))
        return state._replace(data=data, iq=iq, prev_cmd=cmd)

    def _obs_one(self, state: EnvState):
        q, v = state.data.qpos, state.data.qvel
        return observe(q[0], v[0], wrap_angle(q[1], jnp), v[1], state.a_prev, self.P, jnp)

    # ---------------------------------------------------------------- batched API
    @functools.partial(jax.jit, static_argnums=0)
    def reset(self, mx, init):
        """init: (N, 4) array of [x, theta, x_dot, theta_dot]."""
        fn = jax.vmap(self._reset_one, in_axes=(self.model_in_axes(), 0, 0, 0, 0))
        init = init.astype(jnp.float32)
        return fn(mx, init[:, 0], init[:, 1], init[:, 2], init[:, 3])

    @functools.partial(jax.jit, static_argnums=0)
    def step(self, mx, drive, state, iq_ref):
        """Advance every env by one agent step with phase-current references iq_ref (N,)."""
        return jax.vmap(self._step_one, in_axes=(self.model_in_axes(), 0, 0, 0))(mx, drive, state, iq_ref)

    @functools.partial(jax.jit, static_argnums=0)
    def observe(self, state):
        return jax.vmap(self._obs_one)(state)

    @functools.partial(jax.jit, static_argnums=(0, 1))
    def rollout(self, actor_apply, mx, drive, state, actor_params, noise):
        """Run len(noise) agent steps. noise: (T, N) added to the tanh output, then clipped to [-1, 1].

        Terminal transitions freeze the env (valid=False afterwards). Returns (final_state, Rollout).
        """
        step_v = jax.vmap(self._step_one, in_axes=(self.model_in_axes(), 0, 0, 0))
        obs_v = jax.vmap(self._obs_one)

        def body(state, eps):
            obs = obs_v(state)
            actor_out = actor_apply(actor_params, obs)  # (N, 1)
            action = jnp.clip(actor_out + eps[:, None], -1.0, 1.0)
            new = step_v(mx, drive, state, action[:, 0] * self.i_rl)
            new = new._replace(a_prev=action[:, 0], t=state.t + 1)
            obs_next = obs_v(new)
            r, term = reward_mod.reward(obs, action, obs_next, self.P, jnp)
            valid = state.active
            term = term & valid
            active = valid & ~term
            # frozen envs keep their state (no further physics) to avoid wasting NaN-prone steps
            keep = lambda a, b: jnp.where(  # noqa: E731
                jnp.reshape(valid, valid.shape + (1,) * (a.ndim - 1)), a, b
            )
            merged = jax.tree_util.tree_map(keep, new, state)
            merged = merged._replace(active=active)
            q = new.data.qpos
            out = Rollout(obs, action, actor_out, obs_next, r, term, valid, q[:, 0], wrap_angle(q[:, 1], jnp))
            return merged, out

        return jax.lax.scan(body, state, noise)


def hanging_init(n: int, rng: np.random.Generator | None = None, perturb: float = 0.0) -> np.ndarray:
    """(n, 4) initial states at x=0, hanging at rest; ``perturb`` adds small random offsets."""
    init = np.zeros((n, 4), np.float32)
    init[:, 1] = np.pi
    if perturb > 0.0 and rng is not None:
        init[:, 0] += rng.uniform(-0.01, 0.01, n) * perturb
        init[:, 1] += rng.uniform(-0.05, 0.05, n) * perturb
        init[:, 2] += rng.uniform(-0.02, 0.02, n) * perturb
        init[:, 3] += rng.uniform(-0.1, 0.1, n) * perturb
    return init


def cpu_model_check():
    """Raise if the MJX model cannot be created (e.g. unsupported features)."""
    mjx.put_model(mujoco.MjModel.from_xml_path(str(plant_mod.params_mod.MODEL_PATH)))


def success_mask(ro: Rollout, P: dict, window_s: float = 2.0, theta_tol: float = 0.2, x_tol: float = 0.05):
    """Per-env success: no termination and |theta| < theta_tol, |x| < x_tol over the last window_s."""
    w = int(round(window_s * P["timing"]["agent_hz"]))
    valid = np.asarray(ro.valid)
    term = np.asarray(ro.terminal).any(axis=0)
    full = valid.all(axis=0)
    th = np.abs(np.asarray(ro.theta)[-w:])
    x = np.abs(np.asarray(ro.x)[-w:])
    held = (th < theta_tol).all(axis=0) & (x < x_tol).all(axis=0)
    return full & ~term & held


def evaluate(env: MjxEnv, actor_params, plant_params, P: dict, init=None, return_rollout=False):
    """Deterministic (noise-free) episodes on the given plants; returns metrics (and the rollout)."""
    from . import ddpg  # local import: ddpg imports nothing from here

    n = len(plant_params)
    mx, drive = env.batch_params(plant_params)
    init = hanging_init(n) if init is None else init
    state = env.reset(mx, jnp.asarray(init))
    noise = jnp.zeros((int(P["episode"]["steps"]), n), jnp.float32)
    _, ro = env.rollout(ddpg.actor_apply, mx, drive, state, actor_params, noise)
    ok = success_mask(ro, P)
    valid = np.asarray(ro.valid)
    returns = (np.asarray(ro.reward) * valid).sum(axis=0)
    theta = np.abs(np.asarray(ro.theta))
    up = theta < 0.2
    # first step from which the pendulum stays upright until the end (swing-up time)
    stays = np.flip(np.cumprod(np.flip(up, axis=0), axis=0), axis=0).astype(bool)
    t_up = np.where(stays.any(axis=0), np.argmax(stays, axis=0) / P["timing"]["agent_hz"], np.nan)
    metrics = {
        "success_rate": float(ok.mean()),
        "nominal_success": bool(ok[0]),
        "mean_return": float(returns.mean()),
        "terminated": float(np.asarray(ro.terminal).any(axis=0).mean()),
        "swingup_time_s": float(np.nanmean(t_up)) if np.isfinite(t_up).any() else float("nan"),
        "max_abs_x": float(np.abs(np.asarray(ro.x)).max()),
        "max_abs_x_dot": float(np.abs(np.asarray(ro.obs_next)[..., 3] * valid).max() * P["observation"]["x_dot_scale_m_per_s"]),
    }
    return (metrics, ro) if return_rollout else metrics
