"""fake_device: the real-time fake UltraZohm behind the JavaScope and block-transfer protocols."""

import math
import socket
import struct
import time

import numpy as np
import pytest

from applications.pendulum.pendulum import fake_device as fd
from applications.pendulum.pendulum import fake_uz
from applications.pendulum.pendulum import params
from applications.pendulum.pendulum import uz_bench as ub

P = params.load()

SEND_FIELDS = {1: "PD-Mode", 2: "PD-x-Ref", 3: "PD-n-Ref", 4: "PD-Iq-Max", 5: "PD-Kp-Pos", 6: "PD-K-Angle",
               7: "PD-Offset", 8: "PD-Home-Iq", 21: "NN-Layer", 22: "NN-Type", 23: "NN-Index", 24: "NN-Value",
               25: "NN-Target", 26: "DDPG-Noise", 27: "PD-Run", 28: "RL-Seed", 29: "PD-Episode-Steps",
               30: "RL-Explore", 32: "RL-Song-Time"}


def synthetic_mapping():
    """Channel mapping with the IDs of the pendulum firmware (as ultrazohm_cli channel-mapping prints)."""
    commands = {"GUI_BTN_ZEROVALUE": 0, "Enable_System": 1, "Enable_Control": 2, "Stop": 3}
    commands.update({f"Set_Send_Field_{i}": i + 3 for i in range(1, 21)})
    commands.update({f"My_Button_{i}": i + 23 for i in range(1, 9)})
    commands["Error_Reset"] = 32
    commands.update({f"Set_Send_Field_{i}": 33 + i - 21 for i in range(21, 29)})
    commands.update({f"My_Button_{i}": 41 + i - 9 for i in range(9, 13)})
    commands.update({f"Set_Send_Field_{i}": 45 + i - 29 for i in range(29, 33)})
    variables = {label: commands[f"Set_Send_Field_{i}"] for i, label in SEND_FIELDS.items()}
    observables = {"JSO_ZEROVALUE": 0, "JSO_ISR_ExecTime_us": 1, "JSO_ISR_Period_us": 2, "JSO_lifecheck": 3}
    observables.update({name: 4 + i for i, name in enumerate(fake_uz.NAMES)})
    return {"channels": 40, "samples_per_packet": 15, "observables": observables, "commands": commands,
            "variables": variables, "javascope": {},
            "slow_signals": {"JSSD_ZEROVALUE": 0, "JSSD_FLOAT_SecondsSinceSystemStart": 1,
                             "JSSD_FLOAT_ISR_ExecTime_us": 2, "JSSD_FLOAT_ISR_Period_us": 3,
                             "JSSD_FLOAT_Milliseconds": 4, "JSSD_FLOAT_Error_Code": 5},
            "platform_state": {"mask": 0xC0000000, "shift": 30}}


MAPPING = synthetic_mapping()


def send(sock, name_or_id, value=0.0):
    command = MAPPING["commands"].get(name_or_id, name_or_id) if isinstance(name_or_id, str) else name_or_id
    sock.sendall(struct.pack("<If", command, value))


def read_frames(sock, wire, count, timeout=10.0):
    data = bytearray()
    deadline = time.monotonic() + timeout
    while len(data) < count * wire.frame_bytes:
        assert time.monotonic() < deadline, "no frames from the fake device"
        data.extend(sock.recv(65536))
    frames = []
    for k in range(count):
        frame = bytes(data[k * wire.frame_bytes:(k + 1) * wire.frame_bytes])
        status = struct.unpack_from("<I", frame)[0]
        words = np.frombuffer(frame, "<f4", offset=4).reshape(wire.channels + 2, wire.samples)
        frames.append((status, words[1:-1], words[-1]))
    return frames, data[count * wire.frame_bytes:]


@pytest.fixture
def device():
    dev = fd.FakeDevice(P, mapping=MAPPING, port=0, block_port=0, http_port=None, speed=5.0, log=lambda *_: None)
    try:
        yield dev
    finally:
        dev.close()
    dev.check()


def test_wire_maps_fields_buttons_and_platform_state():
    wire = fd.Wire(MAPPING)
    assert wire.frame_bytes == 2524
    assert wire.fields[MAPPING["variables"]["PD-Run"]] == "PD-Run"
    assert wire.buttons[MAPPING["commands"]["My_Button_9"]] == ub.BUTTON_START
    assert len(wire.fields) == len(SEND_FIELDS)
    assert wire.status(ub.PLATFORM_CONTROL) >> 30 == 2
    assert wire.status(ub.PLATFORM_ERROR) >> 30 == 3
    assert wire.select(201, 7.0) and wire.selected[0] == 7
    assert not wire.select(201 + 40, 7.0)


def test_mapping_of_this_checkout_matches_the_contract():
    pytest.importorskip("ultrazohm_cli.configuration")
    mapping = fd.load_mapping()
    wire = fd.Wire(mapping)
    assert wire.channels == 40
    assert set(wire.fields.values()) == set(SEND_FIELDS.values())
    assert sorted(wire.buttons.values()) == list(range(1, 13))
    missing = [name for name in fake_uz.NAMES if name not in mapping["observables"]]
    assert not missing


def test_frames_are_gapless_and_follow_the_selection(device):
    wire = fd.Wire(MAPPING)
    with socket.create_connection(("127.0.0.1", device.port), timeout=5) as sock:
        isr_id = MAPPING["observables"][ub.ISR]
        mode_id = MAPPING["observables"][ub.MODE]
        send(sock, 201, float(isr_id))
        send(sock, 202, float(mode_id))
        send(sock, "Set_Send_Field_1", float(ub.MODE_RL))
        send(sock, "Enable_System")
        time.sleep(0.1)
        send(sock, "Enable_Control")
        time.sleep(0.3)
        frames, _ = read_frames(sock, wire, 2500)  # 3.75 s of rows: past the enable commands
    isr = np.concatenate([channels[0] for _, channels, _ in frames])
    isr = isr[np.flatnonzero(isr)[0]:]  # rows before the selection carry ZEROVALUE
    assert np.all(np.diff(isr) % 65536 == 1)
    assert frames[-1][1][1][-1] == ub.MODE_RL
    assert (frames[-1][0] >> 30) == 2  # control
    slow_ids = np.concatenate([ids for _, _, ids in frames])
    assert np.all((slow_ids >= 0) & (slow_ids < 6) & (slow_ids == np.round(slow_ids)))


def test_block_transfer_uploads_the_actor(device):
    block = ub.load_pt1_module("block_transfer")
    sizes = P["network"]["actor_layers"]
    layers = [(np.full((a, b), 0.01 * (k + 1), np.float32), np.zeros(b, np.float32))
              for k, (a, b) in enumerate(zip(sizes[:-1], sizes[1:]))]
    with block.BlockTransfer("127.0.0.1", device.block_port) as transfer:
        transfer.send(int(P["block_transfer"]["actor_target"]), ub.layers_payload(layers))
        with pytest.raises(block.BlockTransferError, match="unknown target"):
            transfer.send(99, b"\0" * 16)
    assert np.allclose(device.fake.layers[1][0], 0.02)


def test_firmware_catch_brings_the_bench_to_rest():
    fake = fake_uz.FakeUZ(P, firmware_catch=True, isr_physics=True, fast_reset=False)
    fake.enable_system()
    fake.enable_control()
    fake.set_variable("PD-Mode", ub.MODE_RL)
    fake.plant.reset(x=0.25, theta=0.3, x_dot=0.0, theta_dot=2.0)  # falling from near upright
    fake.set_variable("PD-Run", ub.RUN_TRAIN)
    for _ in range(1500):
        fake.agent_step()
        fake.chunks.clear()
        if fake.seq == ub.SEQ_RUN:
            break
    assert fake.seq == ub.SEQ_RUN
    x, x_dot, theta, theta_dot = fake.measured()
    assert abs(x) < 0.01 and abs(abs(theta) - math.pi) < 0.05


def test_session_fake_live_runs_an_episode_through_ultrazohm_cli(tmp_path):
    pytest.importorskip("ultrazohm_cli")
    import argparse

    parser = argparse.ArgumentParser()
    ub.add_session_arguments(parser)
    args = parser.parse_args(["--fake-live", "--no-mujoco", "--fake-port", "11030", "--block-port", "11032",
                              "--endpoint", "127.0.0.1:19790"])
    sizes = P["network"]["actor_layers"]
    layers = [(np.zeros((a, b), np.float32), np.zeros(b, np.float32)) for a, b in zip(sizes[:-1], sizes[1:])]
    with ub.session(args, P, tmp_path, name="test-fake-live", log=lambda *_: None) as (bench, _uz):
        bench.prepare_rl()
        bench.upload_actor(layers)
        bench.configure_exploration(0.2, seed=5, steps=50)
        episode = bench.run_episode(train=True, sigma=0.2, steps=50)
        bench.disarm()
    assert episode.steps == 50
    assert np.allclose(episode.actor, 0.0)
    assert np.any(episode.action != 0.0)


def saturated_actor():
    sizes = P["network"]["actor_layers"]
    layers = [(np.zeros((a, b), np.float32), np.zeros(b, np.float32)) for a, b in zip(sizes[:-1], sizes[1:])]
    layers[-1][1][:] = 10.0  # tanh -> +1: full current from the first step
    return layers


def test_speed_limit_stops_a_saturated_actor_before_the_hard_limit():
    """With limits.x_dot_max_m_s / brake_decel_m_s2 the saturated actor ends at the speed limit and the
    firmware catch controller brakes the cart inside x_hard: no trip."""
    fake = fake_uz.FakeUZ(P, firmware_catch=True, isr_physics=True, fast_reset=False, rows_per_poll=500)
    fake.start_logging()
    bench = ub.Bench(fake, 1, P, transfer_factory=fake.transfer, poll=0.0, log=lambda *_: None)
    bench.prepare_rl()
    bench.upload_actor(saturated_actor())
    bench.configure_exploration(0.0, steps=800)
    episode = bench.run_episode(train=True, sigma=0.0)
    assert episode.termination == ub.TERM_SPEED and episode.done[-1] == 1.0
    peak = 0.0
    for _ in range(20):
        fake.advance_rows(1_000)
        peak = max(peak, abs(float(bench.latest()[ub.X])))
    assert bench.platform() != ub.PLATFORM_ERROR
    assert peak < P["limits"]["x_hard_m"]


def test_trip_after_an_x_limit_episode_keeps_the_episode_and_recovers():
    """Saturated actor without the speed limit (old parameters): x-limit termination at speed, the cart
    coasts past the hard limit and trips afterwards. The episode is valid (kept for learning); recover()
    waits until the (emulated) operator has pushed the cart back, then the platform can be armed again."""
    limits = {k: v for k, v in P["limits"].items() if k not in ("x_dot_max_m_s", "brake_decel_m_s2")}
    Q = dict(P, limits=limits)
    fake = fake_uz.FakeUZ(Q, firmware_catch=True, isr_physics=True, fast_reset=False, rows_per_poll=500)
    fake.start_logging()
    bench = ub.Bench(fake, 1, Q, transfer_factory=fake.transfer, poll=0.0, log=lambda *_: None)
    bench.prepare_rl()
    bench.upload_actor(saturated_actor())
    bench.configure_exploration(0.0, steps=800)
    episode = bench.run_episode(train=True, sigma=0.0)
    assert episode.termination == ub.TERM_X and episode.done[-1] == 1.0
    fake.advance_rows(10_000)  # the cart coasts past the hard limit after the episode
    assert bench.platform() == ub.PLATFORM_ERROR
    bench.recover()
    assert abs(float(bench.latest()[ub.X])) < P["limits"]["x_hard_m"]
    bench.prepare_rl()
    assert bench.platform() == ub.PLATFORM_CONTROL
