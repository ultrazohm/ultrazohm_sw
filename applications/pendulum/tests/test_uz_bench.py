"""uz_bench: payload layout, episode validation and transitions against the fake firmware."""

import math

import numpy as np
import pytest

from applications.pendulum.pendulum import ddpg, params, reward
from applications.pendulum.pendulum import uz_bench as ub
from applications.pendulum.pendulum.fake_uz import FakeUZ, Faults

P = params.load()


def actor(bias=0.0, scale=0.0, seed=0):
    rng = np.random.default_rng(seed)
    sizes = P["network"]["actor_layers"]
    layers = [(scale * rng.standard_normal((a, b)).astype(np.float32), np.zeros(b, np.float32))
              for a, b in zip(sizes[:-1], sizes[1:])]
    layers[-1][1][:] = bias
    return layers


@pytest.fixture
def bench():
    def make(params=None, **kwargs):
        p = params or P
        fake = FakeUZ(p, **kwargs)
        fake.start_logging()
        bench = ub.Bench(fake, 1, p, transfer_factory=fake.transfer, poll=0.0, log=lambda *_: None)
        bench.prepare_rl()
        return bench, fake
    return make


def test_profile_maps_40_channels():
    doc = ub.profile_document()
    assert len(doc["initial_channels"]) == 40
    assert doc["initial_channels"]["1"] == "JSO_pd_sample"
    assert doc["initial_channels"]["40"] == "JSO_nn_update_expected"
    assert doc["sample_period_us"] == 100.0


def test_payload_round_trip_and_forward_matches_learner():
    agent = ddpg.DDPG.create(P, seed=3)
    layers = agent.actor_layers_np()
    payload = ub.layers_payload(layers)
    assert len(payload) == 4 * (6 * 64 + 64 + 64 * 64 + 64 + 64 + 1)
    back = ub.payload_layers(payload, P["network"]["actor_layers"])
    obs = np.random.default_rng(0).standard_normal((32, 6)).astype(np.float32)
    np.testing.assert_allclose(ub.actor_forward(back, obs), ddpg.actor_forward_np(layers, obs), atol=1e-6)
    np.testing.assert_allclose(ub.actor_forward(back, obs)[:, 0], np.asarray(agent.act(obs))[:, 0], atol=1e-5)


def test_episode_transitions_match_reward_definition(bench):
    b, fake = bench()
    b.upload_actor(actor(scale=0.05))
    b.configure_exploration(0.2, seed=5, steps=120)
    ep = b.run_episode(train=True, sigma=0.2, steps=120)
    assert ep.steps == 120 and ep.termination == ub.TERM_NONE and ep.done.sum() == 0
    np.testing.assert_array_equal(ep.next_obs[:-1], ep.obs[1:])
    # a_prev of step k+1 is the applied action of step k
    np.testing.assert_allclose(ep.obs[1:, 5], ep.action[:-1, 0], atol=1e-6)
    r, _ = reward.reward(ep.obs, ep.action, ep.next_obs, P)
    np.testing.assert_allclose(ep.reward, r, atol=1e-5)
    assert np.std(ep.action - ep.actor) > 0.05  # noise was applied


def no_speed_limit():
    limits = {k: v for k, v in P["limits"].items() if k not in ("x_dot_max_m_s", "brake_decel_m_s2")}
    return dict(P, limits=limits)


def test_terminal_transition_on_x_limit(bench):
    b, _ = bench(params=no_speed_limit())
    b.upload_actor(actor(bias=3.0))  # full positive current -> cart runs into the soft limit
    b.configure_exploration(0.0, steps=800)
    ep = b.run_episode(train=False, sigma=0.0, steps=800)
    assert ep.termination == ub.TERM_X and ep.terminated
    assert ep.done[-1] == 1.0 and ep.done[:-1].sum() == 0
    assert ep.reward[-1] < P["episode"]["terminal_penalty"] / 2
    x_next = ep.next_obs[-1, 2] * P["observation"]["x_scale_m"]
    assert x_next > P["limits"]["x_soft_m"]


def test_terminal_transition_on_speed_limit(bench):
    b, _ = bench()
    b.upload_actor(actor(bias=3.0))  # full current: the speed / braking-distance limit ends the episode first
    b.configure_exploration(0.0, steps=800)
    ep = b.run_episode(train=False, sigma=0.0, steps=800)
    assert ep.termination == ub.TERM_SPEED and ep.terminated
    assert ep.done[-1] == 1.0 and ep.done[:-1].sum() == 0
    assert ep.reward[-1] < P["episode"]["terminal_penalty"] / 2
    x_next = ep.next_obs[-1, 2] * P["observation"]["x_scale_m"]
    assert x_next < P["limits"]["x_soft_m"]


def test_isr_gap_is_rejected(bench):
    b, _ = bench(faults=Faults(gap_episodes={1}))
    b.configure_exploration(0.1, steps=50)
    with pytest.raises(ub.EpisodeInvalid, match="ISR counter gap"):
        b.run_episode(train=True, sigma=0.1, steps=50)
    ep = b.run_episode(train=True, sigma=0.1, steps=50)  # next episode is fine
    assert ep.steps == 50


def test_sigma_mismatch_is_rejected(bench):
    b, _ = bench()
    b.configure_exploration(0.2, steps=30)
    with pytest.raises(ub.EpisodeInvalid, match="sigma"):
        b.run_episode(train=True, sigma=0.3, steps=30)


def test_inconsistent_observation_is_rejected(bench):
    b, fake = bench()
    b.configure_exploration(0.1, steps=30)
    start = b.position()
    b.uz.set_variable("PD-Run", 1.0)
    for _ in range(40):
        fake.data_info()
    rows = fake.read_range(start, fake.total)
    rows = rows.with_columns((rows["JSO_pd_obs2"] + 0.1 * (rows["JSO_pd_sample"] == 7)).alias("JSO_pd_obs2"))
    with pytest.raises(ub.EpisodeInvalid, match="obs2"):
        ub.episode_from_rows(rows, P, sigma=0.1, train=True)


def test_check_isr_counter_wraps():
    ub.check_isr_counter(np.array([65534, 65535, 0, 1]))
    with pytest.raises(ub.EpisodeInvalid):
        ub.check_isr_counter(np.array([1, 2, 4]))


def test_metrics_success_when_upright_and_centred():
    n = 400
    state = np.zeros((n + 1, 4))
    state[:, 2] = np.linspace(math.pi, 0.0, n + 1).clip(0.0, None)
    state[200:, 2] = 0.0
    ep = ub.Episode(obs=np.zeros((n, 6)), action=np.zeros((n, 1)), actor=np.zeros((n, 1)), reward=np.ones(n),
                    next_obs=np.zeros((n, 6)), done=np.zeros(n), termination=0, state=state)
    m = ub.episode_metrics(ep, P)
    assert m["success"] and m["upright_fraction_last_2s"] == 1.0


def test_payload_equals_export_block_payload():
    from applications.pendulum.pendulum import export

    agent = ddpg.DDPG.create(P, seed=7)
    assert ub.layers_payload(agent.actor_layers_np()) == export.block_payload(agent)
