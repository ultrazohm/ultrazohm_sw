"""CpuPlant (C MuJoCo, float64) vs MjxEnv (MJX, float32) for identical randomised parameters (fork A)."""

import math

import jax.numpy as jnp
import numpy as np
import pytest

from applications.pendulum.pendulum import ddpg, mjx_env, obs, params, plant, reward


@pytest.fixture(scope="module")
def P():
    return params.load()


@pytest.fixture(scope="module")
def env(P):
    return mjx_env.MjxEnv(P)


def _profile(k):
    return 4.0 * math.sin(0.07 * k) + (2.0 if (k // 30) % 2 else -2.0)


def test_cpu_vs_mjx_randomised(P, env):
    rng = np.random.default_rng(7)
    pps = [plant.PlantParams.nominal(P)] + [plant.PlantParams.sample(P, rng) for _ in range(5)]
    mx, drive = env.batch_params(pps)
    state = env.reset(mx, jnp.asarray(mjx_env.hanging_init(len(pps))))
    cpus = [plant.CpuPlant(P, pp) for pp in pps]
    for cp in cpus:
        cp.reset()
    for k in range(150):  # 1.5 s
        iq = np.array([_profile(k + 13 * i) for i in range(len(pps))], np.float32)
        state = env.step(mx, drive, state, jnp.asarray(iq))
        for cp, i in zip(cpus, iq):
            cp.step_agent(float(i))
    q = np.asarray(state.data.qpos)
    v = np.asarray(state.data.qvel)
    for i, cp in enumerate(cpus):
        x, xd, th, thd = cp.state()
        # float32 MJX vs float64 C MuJoCo on a chaotic trajectory (pendulum swings over the top)
        assert abs(q[i, 0] - x) < 5e-3, (i, q[i], cp.state())
        assert abs(math.remainder(q[i, 1] - th, 2 * math.pi)) < 5e-2, (i, q[i], cp.state())
        assert abs(v[i, 0] - xd) < 3e-2
        assert abs(v[i, 1] - thd) < 0.2
        assert abs(float(state.iq[i]) - cp.iq) < 1e-3


def test_hard_stop_and_friction_hold(P, env):
    pp = plant.PlantParams.nominal(P)
    cp = plant.CpuPlant(P, pp)
    cp.reset()
    for _ in range(200):
        cp.step_agent(6.0)
    assert 0.42 < cp.state()[0] < 0.44  # joint limit at 0.425 m
    cp.reset()
    for _ in range(50):
        cp.step_agent(0.5 * pp.cart_coulomb / (pp.kt * 2 / P["mechanics"]["pulley_diameter_m"]))
    assert abs(cp.state()[0]) < 2e-3  # below Coulomb friction the cart (almost) does not move


def test_step_isr_matches_step_agent(P):
    a = plant.CpuPlant(P)
    b = plant.CpuPlant(P)
    for k in range(50):
        iq = _profile(k)
        a.step_agent(iq)
        for _ in range(P["timing"]["isr_per_agent_step"]):
            b.step_isr(iq)
    assert abs(a.state()[0] - b.state()[0]) < 5e-3
    assert abs(math.remainder(a.state()[2] - b.state()[2], 2 * math.pi)) < 5e-2


def test_rollout_matches_manual_loop(P, env):
    """Rollout (scan + actor + noise + reward + termination) equals a CPU loop with the same actor."""
    agent = ddpg.DDPG.create(P, seed=11, actor_final_scale=3.0)
    rng = np.random.default_rng(3)
    pps = [plant.PlantParams.nominal(P), plant.PlantParams.sample(P, rng)]
    mx, drive = env.batch_params(pps)
    state = env.reset(mx, jnp.asarray(mjx_env.hanging_init(2)))
    T = 120
    eps = rng.normal(0, 0.4, (T, 2)).astype(np.float32)
    _, ro = env.rollout(ddpg.actor_apply, mx, drive, state, agent.actor_params, jnp.asarray(eps))
    layers = agent.actor_layers_np()
    i_rl = P["limits"]["iq_rl_max_A"]
    for e, pp in enumerate(pps):
        cp = plant.CpuPlant(P, pp)
        cp.reset()
        a_prev = 0.0
        for k in range(T):
            if not bool(ro.valid[k, e]):
                break
            o = obs.observe(*cp.state(), a_prev, P)
            assert np.allclose(o, np.asarray(ro.obs[k, e]), atol=2e-2), (e, k)
            a = float(np.clip(ddpg.actor_forward_np(layers, o)[0] + eps[k, e], -1, 1))
            cp.step_agent(a * i_rl)
            o2 = obs.observe(*cp.state(), a, P)
            r, t = reward.reward(o, np.array([a]), o2, P)
            assert abs(float(r) - float(ro.reward[k, e])) < 0.05 or bool(t)
            a_prev = a
    # after a terminal transition the env is frozen
    for e in range(2):
        term = np.asarray(ro.terminal[:, e])
        if term.any():
            k = int(np.argmax(term))
            assert not np.asarray(ro.valid[k + 1:, e]).any()
