"""Watch mode: episode logic on the CpuPlant, live threads, DataViewer and browser endpoints."""

from __future__ import annotations

import asyncio
import json
import socket
import struct
import time
import urllib.request

import numpy as np
import pytest

from applications.pendulum import watch
from applications.pendulum.pendulum import dataviewer_bridge as dvb
from applications.pendulum.pendulum import params
from applications.pendulum.pendulum.live_viewer import (
    Command,
    NoiseStream,
    PendulumSim,
    PolicyCache,
    actor_forward,
    random_layers,
)

P = params.load()


def _free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def test_actor_forward_matches_layer_definition():
    layers = random_layers(P, 3)
    o = np.linspace(-1, 1, P["network"]["actor_layers"][0]).astype(np.float32)
    h = o
    for w, b in layers[:-1]:
        h = np.maximum(h @ w + b, 0)
    expected = np.tanh(h @ layers[-1][0] + layers[-1][1])[0]
    assert actor_forward(layers, o) == pytest.approx(float(expected), rel=1e-6)
    assert [w.shape for w, _ in layers] == [(6, 64), (64, 64), (64, 1)]


def test_episode_rollover_and_zero_actor_keeps_pendulum_hanging():
    sim = PendulumSim(P, PolicyCache(None), NoiseStream(None))
    for _ in range(P["episode"]["steps"]):
        row = sim.step()
    assert sim.stats.episode == 2 and sim.stats.last_length == P["episode"]["steps"]
    assert abs(row[dvb.INDEX["pd_x"]]) < 1e-3
    assert abs(abs(row[dvb.INDEX["pd_theta"]]) - np.pi) < 1e-3


def test_noise_disable_push_and_randomize():
    sim = PendulumSim(P, PolicyCache(None), NoiseStream(None), seed=1)
    sim.apply(Command("sigma", 0.5))
    rows = np.array([sim.step() for _ in range(50)])
    assert rows[:, dvb.INDEX["pd_noise"]].std() > 0.2
    assert np.allclose(rows[:, dvb.INDEX["pd_sigma"]], 0.5)
    sim.apply(Command("enable", 0.0))
    row = sim.step()
    assert row[dvb.INDEX["pd_action"]] == 0.0 and row[dvb.INDEX["pd_iq_ref"]] == 0.0
    before = sim.plant.state()[3]
    sim.apply(Command("push", 4.0))
    assert sim.plant.state()[3] == pytest.approx(before + 4.0)
    episode = sim.stats.episode
    sim.apply(Command("randomize"))
    assert sim.stats.episode == episode + 1 and sim.stats.step == 0


def test_policy_provider_is_polled_for_new_weights():
    current = {"layers": random_layers(P, 0)}
    cache = PolicyCache(lambda: current["layers"])
    cache.refresh(0.0, force=True)
    v0 = cache.version
    current["layers"] = random_layers(P, 1)
    cache.refresh(0.1)  # rate limited
    assert cache.version == v0
    cache.refresh(10.0)
    assert cache.version == v0 + 1


def test_start_streams_to_dataviewer_client_without_browser():
    layers = random_layers(P, 0)
    handle = watch.start(
        P,
        lambda: layers,
        http_port=None,
        dataviewer=True,
        host="127.0.0.1",
        dataviewer_port=_free_port(),
        catalog_port=_free_port(),
    )
    try:
        mapping = json.loads(
            urllib.request.urlopen(f"http://127.0.0.1:{handle.server.config_port}/channel-mapping.json", timeout=5).read()
        )
        assert mapping["channels"] == dvb.CHANNELS
        client = socket.create_connection(("127.0.0.1", handle.server.port), timeout=5)
        client.settimeout(5)
        data = b""
        while len(data) < 3 * dvb.FRAME_BYTES:
            data += client.recv(65536)
        frames = [data[i * dvb.FRAME_BYTES : (i + 1) * dvb.FRAME_BYTES] for i in range(3)]
        times = []
        for frame in frames:
            status, slow, channels, slow_ids = dvb.decode_frame(frame)
            assert status >> 30 == 2
            times += list(slow[slow_ids == 1])
        assert np.all(np.diff(times) > 0)  # simulation time advances across frames
        client.sendall(struct.pack("<If", dvb.COMMANDS["Stop"], 0.0))
        deadline = time.monotonic() + 5
        while handle.sim.enabled and time.monotonic() < deadline:
            time.sleep(0.02)
        assert not handle.sim.enabled
        client.close()
        handle.check()
    finally:
        handle.stop()


def test_browser_viewer_serves_page_and_state():
    websockets = pytest.importorskip("websockets")
    port = _free_port()
    layers = random_layers(P, 0)
    handle = watch.start(P, lambda: layers, http_port=port, dataviewer=False)
    try:
        deadline = time.monotonic() + 15
        page = None
        while page is None and time.monotonic() < deadline:
            try:
                page = urllib.request.urlopen(f"http://127.0.0.1:{port}/", timeout=2).read()
            except OSError:
                time.sleep(0.2)
        assert page

        async def count_states():
            async with websockets.connect(f"ws://127.0.0.1:{port}/state?sid=pytest", max_size=None) as ws:
                n = 0
                end = time.monotonic() + 2
                while time.monotonic() < end:
                    try:
                        message = await asyncio.wait_for(ws.recv(), 2)
                    except asyncio.TimeoutError:
                        break
                    if isinstance(message, bytes):
                        n += 1
                        await ws.send("state_ack")
                return n

        assert asyncio.run(count_states()) > 20  # ~60 Hz
        handle.check()
    finally:
        handle.stop()


def test_checkpoint_provider_and_training_noise(tmp_path):
    ddpg = pytest.importorskip("applications.pendulum.pendulum.ddpg")
    noise = pytest.importorskip("applications.pendulum.pendulum.noise")
    agent = ddpg.DDPG.create(P, seed=0)
    path = ddpg.save_checkpoint(agent, tmp_path / "ck")
    provider = watch._checkpoint_provider(str(path))
    cache = PolicyCache(provider)
    cache.refresh(0.0, force=True)
    o = np.zeros(6, np.float32)
    assert cache.error == "" and cache.layers is not None
    assert cache(o) == pytest.approx(float(np.asarray(agent.act(o[None])).reshape(-1)[0]), abs=1e-5)
    sim = PendulumSim(P, cache, NoiseStream(noise.Gaussian(0.3, seed=2)))
    rows = np.array([sim.step() for _ in range(100)])
    assert rows[:, dvb.INDEX["pd_noise"]].std() == pytest.approx(0.3, rel=0.35)
