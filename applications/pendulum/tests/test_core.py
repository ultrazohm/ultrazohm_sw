"""Unit tests: params, obs, reward, noise, export, ddpg (fork A)."""

import math

import jax.numpy as jnp
import numpy as np
import pytest

from applications.pendulum.pendulum import ddpg, export, noise, obs, params, reward


@pytest.fixture(scope="module")
def P():
    return params.load()


def test_params_consistency(P):
    m = P["mechanics"]
    assert math.isclose(math.pi * m["pulley_diameter_m"], m["feed_m_per_rev"], rel_tol=0.01)
    t = P["timing"]
    assert t["isr_hz"] // t["agent_hz"] == t["isr_per_agent_step"]
    assert math.isclose(t["physics_dt_s"] * t["physics_substeps"], 1.0 / t["agent_hz"])
    assert P["episode"]["steps"] == int(P["episode"]["seconds"] * t["agent_hz"])
    assert P["network"]["actor_layers"][0] == len(P["observation"]["names"]) == obs.OBS_DIM
    assert P["network"]["critic_layers"][0] == obs.OBS_DIM + P["action"]["dim"]
    assert len(params.params_hash(P)) == 16


def test_wrap_angle():
    a = np.array([math.pi, -math.pi, 3 * math.pi, 0.1, -0.1, 2 * math.pi + 0.5])
    w = obs.wrap_angle(a)
    assert np.all(w > -math.pi) and np.all(w <= math.pi)
    assert np.allclose(w[:2], math.pi)
    assert np.allclose(np.sin(w), np.sin(a)) and np.allclose(np.cos(w), np.cos(a))


def test_observe_layout_and_jnp(P):
    o = obs.observe(0.35, 3.0, math.pi, 15.0, 0.5, P)
    assert o.shape == (6,) and o.dtype == np.float32
    assert np.allclose(o, [0.0, -1.0, 1.0, 1.0, 1.0, 0.5], atol=1e-6)
    oj = np.asarray(obs.observe(0.35, 3.0, math.pi, 15.0, 0.5, P, jnp))
    assert np.allclose(o, oj, atol=1e-6)
    batch = obs.observe(np.zeros(4), np.zeros(4), np.full(4, 0.3), np.zeros(4), 0.0, P)
    assert batch.shape == (4, 6)
    q = obs.unpack(o, P)
    assert math.isclose(float(q["x"]), 0.35, rel_tol=1e-6)
    assert math.isclose(abs(float(q["theta"])), math.pi, rel_tol=1e-6)


def test_reward_shape_and_values(P):
    up = obs.observe(0.0, 0.0, 0.0, 0.0, 0.0, P)
    down = obs.observe(0.0, 0.0, math.pi, 0.0, 0.0, P)
    r_up, t_up = reward.reward(down, np.array([0.0]), up, P)
    r_down, t_down = reward.reward(up, np.array([0.0]), down, P)
    assert math.isclose(float(r_up), 1.0, rel_tol=1e-6) and not t_up
    assert abs(float(r_down)) < 1e-6 and not t_down
    off = obs.observe(0.2, 0.0, 0.0, 0.0, 0.0, P)
    assert float(reward.reward(up, np.array([0.0]), off, P)[0]) < float(r_up)
    effort = float(reward.reward(up, np.array([1.0]), up, P)[0])
    # 0.01 a^2 effort + action_rate_weight (a - a_prev)^2 (a_prev of the current observation = 0)
    assert math.isclose(effort, 1.0 - 0.01 - P["reward"]["action_rate_weight"], rel_tol=1e-6)
    held = obs.observe(0.0, 0.0, 0.0, 0.0, 1.0, P)
    assert math.isclose(float(reward.reward(held, np.array([1.0]), up, P)[0]), 0.99, rel_tol=1e-6)
    moving = obs.observe(0.0, 1.0, 0.0, 0.0, 0.0, P)
    r_move, t_move = reward.reward(up, np.array([0.0]), moving, P)
    v_max = P["limits"]["x_dot_max_m_s"]
    assert not t_move
    assert math.isclose(float(r_move), 1.0 - P["reward"]["speed_weight"] / v_max**2, rel_tol=1e-5)
    out = obs.observe(0.36, 0.0, 0.0, 0.0, 0.0, P)
    r, t = reward.reward(up, np.array([0.0]), out, P)
    assert t and float(r) < -99.0
    spin = obs.observe(0.0, 0.0, math.pi, 21.0, 0.0, P)
    assert bool(reward.reward(up, np.array([0.0]), spin, P)[1])

    # jnp batch path equals numpy
    o1 = np.stack([up, down, off, out])
    o2 = np.stack([down, up, out, off])
    a = np.array([[0.1], [-0.3], [0.5], [1.0]], np.float32)
    rn, tn = reward.reward(o1, a, o2, P)
    rj, tj = reward.reward(jnp.asarray(o1), jnp.asarray(a), jnp.asarray(o2), P, jnp)
    assert np.allclose(rn, np.asarray(rj), atol=1e-5) and np.array_equal(tn, np.asarray(tj))

def test_speed_termination(P):
    lim = P["limits"]
    v_max, decel, x_soft = lim["x_dot_max_m_s"], lim["brake_decel_m_s2"], lim["x_soft_m"]
    assert bool(reward.speed_terminal(np.float32(0.0), np.float32(v_max + 0.01), P))
    assert not bool(reward.speed_terminal(np.float32(0.0), np.float32(v_max - 0.01), P))
    v = 1.2
    edge = x_soft - v * v / (2 * decel)
    assert bool(reward.speed_terminal(np.float32(edge + 0.005), np.float32(v), P))  # cannot stop in time
    assert not bool(reward.speed_terminal(np.float32(edge - 0.005), np.float32(v), P))
    assert not bool(reward.speed_terminal(np.float32(edge + 0.005), np.float32(-v), P))  # moving inwards
    assert bool(reward.speed_terminal(np.float32(-edge - 0.005), np.float32(-v), P))
    o = obs.observe(edge + 0.005, v, 0.0, 0.0, 0.0, P)
    r, t = reward.reward(o, np.array([0.0]), o, P)
    assert t and float(r) < -99.0
    q = dict(P, limits={k: v for k, v in lim.items() if k not in ("x_dot_max_m_s", "brake_decel_m_s2")})
    assert not bool(reward.speed_terminal(np.float32(0.3), np.float32(2.5), q))  # limits absent = off


def test_gaussian_noise():
    g = noise.Gaussian(0.3, seed=1)
    x = g.sample(20000)
    assert abs(x.std() - 0.3) < 0.01
    assert g.sample_batch(8, 100).shape == (100, 8)


def test_song_decimation_and_carry_over(tmp_path):
    frames = np.arange(10_000 * 2, dtype=np.int32) % 32768
    pcm = np.stack([frames.astype(np.int16), (-frames).astype(np.int16)], axis=1)
    path = tmp_path / "uz_music_song_data_0.bin"
    pcm.astype("<i2").tofile(path)
    s = noise.Song.from_bin(path, sigma=1.0)
    a = s.sample(3)
    assert np.allclose(a * 32768, [0, 100, 200])  # every 100th frame of the direct channel
    b = s.sample(2)
    assert np.allclose(b * 32768, [300, 400])  # position carries over
    s2 = noise.Song.from_bin(path, sigma=0.5)
    batch = s2.sample_batch(2, 3)
    assert batch.shape == (3, 2)
    assert np.allclose(batch[:, 1] * 32768 / 0.5, [300, 400, 500])
    # wraps at the end of the song
    s3 = noise.Song(pcm, 1.0, start=pcm.shape[0] - 100)
    assert np.allclose(s3.sample(2) * 32768, [pcm[-100, 0], pcm[0, 0]])


def test_song_demo_and_schedule():
    s = noise.Song.demo(0.3, seconds=10)
    x = s.sample(500)
    assert np.all(np.abs(x) <= 0.3 + 1e-6) and x.std() > 0.03
    assert math.isclose(noise.sigma_schedule(0.4, 0.1, 0.0), 0.4)
    assert math.isclose(noise.sigma_schedule(0.4, 0.1, 1.0), 0.1)
    assert math.isclose(noise.sigma_schedule(0.4, 0.1, 0.5), 0.2)
    assert isinstance(noise.make("song", 0.2, "demo"), noise.Song)


def test_export_layout_matches_uz_nn(P, tmp_path):
    agent = ddpg.DDPG.create(P, seed=3, actor_final_scale=1.0)
    files = export.export_all(agent, tmp_path)
    assert files["payload_bytes"] == 4 * (6 * 64 + 64 + 64 * 64 + 64 + 64 + 1) == 18692
    layers = export.read_csv(tmp_path)
    rng = np.random.default_rng(0)
    for _ in range(5):
        o = rng.normal(size=6).astype(np.float32)
        ref = export.uz_nn_forward(layers, o)
        jax_out = np.asarray(agent.act(o[None]))[0]
        assert np.allclose(ref, jax_out, atol=1e-5)
        assert np.allclose(ddpg.actor_forward_np(layers, o), ref, atol=1e-6)
    payload = (tmp_path / "actor_block.bin").read_bytes()
    from_payload = export.payload_to_layers(payload)
    for (W1, b1), (W2, b2) in zip(layers, from_payload):
        assert np.array_equal(W1, W2) and np.array_equal(b1, b2)
    # first floats of the payload are W1 row 0 (all neurons of input 0), like uz_nn's row-major matrix
    first = np.frombuffer(payload[:16], "<f4")
    assert np.array_equal(first, np.asarray(agent.actor_params[0][0])[0, :4])


def test_pt1_block_transfer_payload_compatible(P):
    """Same byte layout as applications/pt1/block_transfer.parameters_payload."""
    import importlib.util
    from pathlib import Path

    path = Path(__file__).resolve().parents[2] / "pt1" / "block_transfer.py"
    spec = importlib.util.spec_from_file_location("pt1_block_transfer", path)
    mod = importlib.util.module_from_spec(spec)
    try:
        spec.loader.exec_module(mod)
    except Exception as error:  # pragma: no cover - optional dependency of the RL branch
        pytest.skip(f"pt1 block_transfer not importable: {error}")
    agent = ddpg.DDPG.create(P, seed=4)
    layers = [{"weights": W, "bias": b} for W, b in export.actor_layers(agent)]
    assert mod.parameters_payload(layers) == export.block_payload(agent)


def test_ddpg_learns_toy_bandit(P):
    """Critic/actor update sanity: reward -(a-0.5)^2, one-step episodes."""
    agent = ddpg.DDPG.create(P, seed=0, batch_size=64, actor_lr=3e-3, critic_lr=3e-3)
    buf = ddpg.ReplayBuffer(5000, seed=0)
    rng = np.random.default_rng(0)
    o = rng.normal(size=(4000, 6)).astype(np.float32)
    a = rng.uniform(-1, 1, size=(4000, 1)).astype(np.float32)
    r = -((a[:, 0] - 0.5) ** 2)
    buf.add(o, a, r, o, np.ones(4000))
    for _ in range(10):
        agent = agent.update(buf.sample_block(100, 64))
    acts = np.asarray(agent.act(o[:100]))
    assert abs(acts.mean() - 0.5) < 0.15
    assert np.isfinite(float(agent.last_metrics["critic_loss"]))


def test_checkpoint_roundtrip(P, tmp_path):
    agent = ddpg.DDPG.create(P, seed=5)
    buf = ddpg.ReplayBuffer(1000)
    buf.add(np.zeros((300, 6)), np.zeros((300, 1)), np.zeros(300), np.zeros((300, 6)), np.zeros(300))
    agent = agent.update(buf.sample_block(3, 32))
    path = ddpg.save_checkpoint(agent, tmp_path / "agent", extra={"note": "x"})
    loaded = ddpg.load_checkpoint(path, P, check_params=True)
    assert loaded.steps == agent.steps == 3
    assert loaded.meta["note"] == "x"
    o = np.random.default_rng(1).normal(size=(5, 6)).astype(np.float32)
    assert np.allclose(np.asarray(loaded.act(o)), np.asarray(agent.act(o)))
    loaded2 = loaded.update(buf.sample_block(2, 32))  # optimizer state restored and usable
    assert loaded2.steps == 5
    assert ddpg.load_checkpoint(tmp_path, P).steps == 3  # directory form


def test_replay_ring():
    buf = ddpg.ReplayBuffer(10)
    for k in range(3):
        buf.add(np.full((4, 6), k), np.zeros((4, 1)), np.full(4, k), np.zeros((4, 6)), np.zeros(4))
    assert len(buf) == 10 and buf.ptr == 2
    assert set(np.unique(buf.rew)) == {0.0, 1.0, 2.0}
    assert buf.sample_block(2, 5)[0].shape == (2, 5, 6)


def test_td3_variant_and_checkpoint(P, tmp_path):
    agent = ddpg.DDPG.create(P, seed=0, algorithm="td3", batch_size=32)
    assert agent.hyper.twin and agent.hyper.policy_delay == 2
    buf = ddpg.ReplayBuffer(1000)
    rng = np.random.default_rng(0)
    buf.add(rng.normal(size=(500, 6)), rng.uniform(-1, 1, (500, 1)), rng.normal(size=500), rng.normal(size=(500, 6)), np.zeros(500))
    a0 = agent.actor_layers_np()[0][0].copy()
    agent = agent.update(buf.sample_block(4, 32))
    assert not np.array_equal(a0, agent.actor_layers_np()[0][0])  # actor updated at steps 0 and 2
    ddpg.save_checkpoint(agent, tmp_path / "agent")
    loaded = ddpg.load_checkpoint(tmp_path)
    assert loaded.hyper == agent.hyper and loaded.steps == 4
    o = rng.normal(size=(3, 6)).astype(np.float32)
    assert np.allclose(np.asarray(loaded.act(o)), np.asarray(agent.act(o)))


def test_nstep_transitions():
    g = 0.9
    T, N = 6, 2
    rew = np.array([[1, 1], [2, 2], [3, 3], [4, 4], [5, 5], [6, 6]], np.float32)
    terminal = np.zeros((T, N), bool)
    terminal[2, 1] = True  # env 1 terminates at step 2
    valid = np.ones((T, N), bool)
    valid[3:, 1] = False
    obs = np.arange(T * N * 6, dtype=np.float32).reshape(T, N, 6)
    obs_next = obs + 1000
    act = np.zeros((T, N, 1), np.float32)
    o, a, R, nxt, done = ddpg.nstep_transitions(obs, act, rew, obs_next, terminal, valid, 3, g)
    assert o.shape == (T * N - 3, 6)
    # env 0, t=0: 1 + .9*2 + .81*3, next = obs_next[2], done = 1 - .81
    assert np.isclose(R[0], 1 + 0.9 * 2 + 0.81 * 3) and np.array_equal(nxt[0], obs_next[2, 0]) and np.isclose(done[0], 1 - 0.81)
    # env 1, t=1: 2 + .9*3 then terminal -> done 1
    assert np.isclose(R[3], 2 + 0.9 * 3) and done[3] == 1.0 and np.array_equal(nxt[3], obs_next[2, 1])
    # env 0, t=5 (end of data, truncation): 1-step, done = 1 - g^0 = 0
    assert np.isclose(R[-1], 6) and done[-1] == 0.0
    # n=1 reproduces plain transitions
    o1, _, R1, n1, d1 = ddpg.nstep_transitions(obs, act, rew, obs_next, terminal, valid, 1, g)
    assert np.array_equal(R1, rew.reshape(-1)[valid.reshape(-1)]) and np.array_equal(d1, terminal.reshape(-1)[valid.reshape(-1)].astype(np.float32))
