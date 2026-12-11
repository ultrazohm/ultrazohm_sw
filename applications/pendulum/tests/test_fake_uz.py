"""fake_uz: firmware emulation details used by the bench procedures."""

import numpy as np
import pytest

from applications.pendulum.pendulum import params
from applications.pendulum.pendulum import uz_bench as ub
from applications.pendulum.pendulum.fake_uz import FakeUZ, Faults

P = params.load()


def make(**kwargs):
    fake = FakeUZ(P, **kwargs)
    fake.start_logging()
    bench = ub.Bench(fake, 1, P, transfer_factory=fake.transfer, poll=0.0, log=lambda *_: None)
    return bench, fake


def small_actor(seed=0):
    rng = np.random.default_rng(seed)
    sizes = P["network"]["actor_layers"]
    return [(0.2 * rng.standard_normal((a, b)).astype(np.float32), 0.01 * rng.standard_normal(b).astype(np.float32))
            for a, b in zip(sizes[:-1], sizes[1:])]


def test_platform_and_mode_sequence():
    bench, fake = make()
    assert bench.platform() == "idle"
    bench.set_mode(ub.MODE_RL)
    bench.arm()
    assert bench.platform() == "control"
    bench.disarm()
    assert bench.platform() == "idle"


def test_run_requires_control_state():
    bench, fake = make()
    bench.set_mode(ub.MODE_RL)
    with pytest.raises(ub.BenchError, match="did not start"):
        bench.run_episode(train=False, steps=20, timeout=0.5)


def test_trip_and_recovery():
    bench, fake = make(faults=Faults(trip_episodes={1: 10}))
    bench.prepare_rl()
    bench.configure_exploration(0.1, steps=50)
    with pytest.raises(ub.EpisodeTripped):
        bench.run_episode(train=True, sigma=0.1, steps=50)
    assert bench.platform() == "error"
    bench.recover()
    bench.prepare_rl()
    ep = bench.run_episode(train=True, sigma=0.1, steps=50)
    assert ep.steps == 50


def test_field_upload_equals_block_upload():
    bench, fake = make()
    layers = small_actor(1)
    bench.upload_actor_fields(layers, command_interval=0.0)
    for (w, b), (fw, fb) in zip(layers, fake.layers):
        np.testing.assert_array_equal(w, fw)
        np.testing.assert_array_equal(b, fb)
    bench.upload_actor(small_actor(2))
    assert fake.blocks == [4]


def test_block_failure_falls_back_to_fields():
    bench, fake = make()

    class Broken:
        def send(self, *_):
            raise OSError("no route")

        def close(self):
            pass

    bench.transfer_factory = Broken
    layers = small_actor(3)
    bench.upload_actor(layers)
    np.testing.assert_array_equal(fake.layers[0][0], layers[0][0])


def test_actor_shape_is_checked():
    bench, _ = make()
    with pytest.raises(ValueError, match="do not match"):
        bench.upload_actor([(np.zeros((5, 64)), np.zeros(64)), (np.zeros((64, 1)), np.zeros(1))])


def test_song_exploration_uses_every_100th_frame():
    bench, fake = make()
    bench.prepare_rl()
    t = np.arange(20_000)
    pcm = np.stack([(np.arange(20_000) % 32_000).astype(np.int16), np.zeros(20_000, np.int16)], axis=1)
    bench.upload_song(pcm)
    assert fake.song_loaded.shape == (20_000, 2)
    bench.configure_exploration(0.5, explore=ub.EXPLORE_SONG_LOADED, steps=40)
    ep = bench.run_episode(train=True, sigma=0.5, steps=40)
    noise = (ep.action - ep.actor)[:, 0]
    raw = ep.action[:, 0] - ep.actor[:, 0]
    unclipped = np.abs(ep.actor[:, 0] + raw) < 0.999
    frames = 0.5 * pcm[:, 0] / 32768.0
    # consecutive noise samples are 100 frames apart in the song
    idx = np.flatnonzero(unclipped)
    pos0 = int(round(noise[idx[0]] / 0.5 * 32768)) - 0
    steps = np.diff(np.rint(noise[idx] / 0.5 * 32768).astype(int))
    assert np.all(np.isin(steps % 32_000, [100 * k % 32_000 for k in range(1, 41)]))
    assert t.size and frames.size and pos0 >= 0


def test_gaussian_noise_is_seeded():
    noises = []
    for _ in range(2):
        bench, _ = make()
        bench.prepare_rl()
        bench.configure_exploration(0.2, seed=42, steps=30)
        ep = bench.run_episode(train=True, sigma=0.2, steps=30)
        noises.append(ep.action - ep.actor)
    np.testing.assert_allclose(noises[0], noises[1])
    assert 0.1 < np.std(noises[0]) < 0.3


def test_deploy_loop_episodes_back_to_back():
    bench, _ = make()
    bench.prepare_rl()
    bench.configure_exploration(0.0, steps=60)
    position = bench.start_deploy_loop()
    episodes = []
    for _ in range(3):
        ep = bench.collect_episode(position, train=False, sigma=0.0, steps=60)
        position = ep.info["next_start"]
        episodes.append(ep)
    bench.abort()
    assert [e.steps for e in episodes] == [60, 60, 60]
