"""Bench procedure and training-loop checks against a simulated board (no hardware)."""

import json
from contextlib import contextmanager
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

import numpy as np
import polars as pl
import pytest
import torch

import pmsm_bench
import pmsm_learner as pmsm
from pmsm_bench import (
    Bench, BenchError, StartRejected, Trainer, evaluate, run_pmsm_training, train_short,
    train_sweep,
)
from pmsm_learner import (
    CHANNELS, EVALUATION, OVERCURRENT, PLANT_REAL, PLANT_SWMODEL, PLATFORM_STATE, PREFIX,
    STATE_DONE, STATE_TRIPPED, SWEEP_EVALUATION, SWEEP_TRAINING, TRAINING, PMSMDDPGLearner,
    ReplayBuffer,
)
from test_pmsm_learner import pmsm_episode
from update_parameters_prototype import network_info

RECORDING = {"number": 1, "handle": "recording-1"}
COLUMNS = [*(f"{PREFIX}{name}" for name in CHANNELS), PLATFORM_STATE]


class FakeBoard:
    """Stands in for ultrazohm_cli.Client and for the firmware at the recording level.

    Platform state machine, control-mode buttons, inverter enable toggles and one logged
    episode per accepted PMSM-Run. trips lists the episode numbers that end in an
    overcurrent, which stops the platform like the firmware does.
    """

    def __init__(self, trips=(), speed_rejects=0, lost_enable_control=0, lost_enable_system=0):
        self.lost_enable_control = lost_enable_control
        self.lost_enable_system = lost_enable_system
        self.frames = []
        self.count = 0
        self.platform = pmsm_bench.PLATFORM_IDLE
        self.plant = 0
        self.enabled = [False] * 8
        self.speed = 0.0
        self.sigma = 0.0
        self.reject = 0
        self.state = 0
        self.isr = 100
        self.trips = set(trips)
        self.speed_rejects = speed_rejects
        self.episodes = []
        self.calls = []

    # -- firmware side
    def _append(self, frame):
        self.frames.append(frame.select(COLUMNS))
        self.count += frame.height

    def _idle(self, count=3):
        values = dict.fromkeys(COLUMNS, 0.0)
        values.update({f"{PREFIX}speed_rpm": self.dut_speed(), f"{PREFIX}plant": self.plant,
                       f"{PREFIX}state": self.state, f"{PREFIX}reject": self.reject,
                       PLATFORM_STATE: self.platform})
        self._append(pl.DataFrame({name: np.full(count, value, dtype=np.float32)
                                   for name, value in values.items()}))
        self.isr += count

    def dut_speed(self):
        """The real DUT turns against the prime mover; the model runs at the reference."""
        return -self.speed if self.plant == PLANT_REAL else self.speed

    def _platform_stop(self):
        self.platform = pmsm_bench.PLATFORM_IDLE
        self.enabled = [False] * 8

    def _start(self, mode):
        enabled = self.plant == PLANT_SWMODEL or (self.plant == PLANT_REAL and self.enabled[1])
        if self.platform != pmsm_bench.PLATFORM_CONTROL or not enabled:
            self.reject = 3
        elif self.speed_rejects:
            self.speed_rejects -= 1
            self.reject = pmsm.REJECT_SPEED
        else:
            self.reject = 0
            number = len(self.episodes) + 1
            tripped = number in self.trips
            frame = pmsm_episode(mode, self.plant, self.sigma, seed=number, isr_start=self.isr,
                                 samples=37 if tripped else None,
                                 termination=OVERCURRENT if tripped else 0, speed=self.dut_speed())
            self.isr += frame.height
            self.episodes.append((mode, self.dut_speed(), tripped))
            self.state = STATE_TRIPPED if tripped else STATE_DONE
            self._append(frame)
            if tripped:
                self._platform_stop()

    # -- client side
    def status(self):
        return {"state": {"connected": True, "user_buttons": list(self.enabled)},
                "logging": {"fast": {"phase": "recording", "handle": RECORDING["handle"]}}}

    def stop(self):
        self.calls.append("stop")
        self._platform_stop()

    def enable_system(self):
        self.calls.append("enable_system")
        if self.lost_enable_system:
            self.lost_enable_system -= 1
        elif self.platform == pmsm_bench.PLATFORM_IDLE:
            self.platform = pmsm_bench.PLATFORM_RUNNING

    def enable_control(self):
        self.calls.append("enable_control")
        if self.lost_enable_control:
            self.lost_enable_control -= 1
        elif self.platform == pmsm_bench.PLATFORM_RUNNING:
            self.platform = pmsm_bench.PLATFORM_CONTROL

    def button(self, number):
        self.calls.append(("button", number))
        if number <= 4 and self.platform != pmsm_bench.PLATFORM_IDLE:
            self.enabled[number - 1] = not self.enabled[number - 1]
        elif number in (9, 10) and self.platform == pmsm_bench.PLATFORM_IDLE:
            self.plant = PLANT_REAL if number == 9 else PLANT_SWMODEL

    def set_variable(self, name, value):
        self.calls.append((name, value))
        if name == "m1_n_ref":
            self.speed = float(value)
        elif name == "DDPG-Noise":
            self.sigma = float(value)
        elif name == "PMSM-Run":
            self._start(int(value))

    def set_observable(self, name, slot):
        self.calls.append(("observable", name, slot))

    def data_info(self, recording=None):
        assert recording == RECORDING["number"]
        self._idle()
        return {"start": 0, "stop": self.count}

    def tail(self, n, recording=None):
        assert recording == RECORDING["number"]
        self._idle(n)
        return self.frames[-1]

    def read_range(self, start, stop, recording=None):
        assert recording == RECORDING["number"]
        self.frames = [pl.concat(self.frames)]
        return self.frames[0].slice(start, stop - start)

    def sent(self, name):
        return [call[1] for call in self.calls if isinstance(call, tuple) and call[0] == name]


@pytest.fixture(autouse=True)
def clock(monkeypatch):
    """Simulated time: every look at the clock and every sleep advances it."""
    now = [0.0]

    def monotonic():
        now[0] += 0.01
        return now[0]

    def sleep(seconds):
        now[0] += seconds

    monkeypatch.setattr(pmsm_bench, "time", SimpleNamespace(monotonic=monotonic, sleep=sleep))
    return now


@pytest.fixture
def short_sweep(monkeypatch):
    """Sweep episodes of 20 references x 10 ISRs keep the simulated recordings small."""
    monkeypatch.setattr(pmsm, "SWEEP_SETPOINT_STEPS", 10)
    monkeypatch.setattr(pmsm, "SWEEP_STEPS", 200)
    monkeypatch.setattr(pmsm, "MELODY_STEPS", 300)


TEN_SPEEDS = tuple(float(speed) for speed in range(0, 1000, 100))


def sweep_order(speeds=TEN_SPEEDS, seed=1):
    """Order in which train_sweep visits the speeds in its first pass: increasing magnitude."""
    return sorted(np.random.default_rng(seed).permutation(speeds).tolist(), key=abs)


def make_trainer(board, tmp_path, plant=PLANT_SWMODEL, **options):
    args = SimpleNamespace(noise_sigma=0.1, overcurrent_penalty=-30.0, gradient_steps=2,
                           max_failed_episodes=0, output=tmp_path, seed=1, mode="short",
                           sweep_speeds=TEN_SPEEDS, noise_final=0.1, warmup_episodes=0,
                           reference_step=2.0, exploration="gaussian", speed_schedule=None,
                           trips_per_update=1, critic_only_episodes=0,
                           warmup_controller="p", actor_learning_rate=1e-3,
                           plant="real" if plant == PLANT_REAL else "swmodel")
    vars(args).update(options)
    trainer = Trainer(args, Bench(board, RECORDING, plant), PMSMDDPGLearner(args),
                      network_info("pmsm_ddpg"), ReplayBuffer(100_000), np.random.default_rng(1))
    trainer.upload = lambda policy=None: board.calls.append(
        "upload" if policy is None else "upload warm-up")
    return trainer


def progress(tmp_path):
    return [json.loads(line) for line in (tmp_path / "progress.jsonl").read_text().splitlines()]


def test_arm_real_plant_selects_the_mode_and_enables_m1_and_m2_before_control():
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_REAL)
    bench.arm()
    assert board.calls == [("button", 9), "enable_system", ("button", 1), ("button", 2),
                           "enable_control"]
    assert board.platform == pmsm_bench.PLATFORM_CONTROL and board.enabled[:2] == [True, True]
    bench.arm()  # already armed: nothing is sent
    assert len(board.calls) == 5


def test_arm_does_not_toggle_an_inverter_that_is_already_enabled():
    board = FakeBoard()
    enable_system = board.enable_system

    def enable_with_m1_on():
        enable_system()
        board.enabled[0] = True

    board.enable_system = enable_with_m1_on
    Bench(board, RECORDING, PLANT_REAL).arm()
    assert board.sent("button") == [9, 2] and board.enabled[:2] == [True, True]


def test_arm_software_model_touches_no_inverter_enable():
    board = FakeBoard()
    Bench(board, RECORDING, PLANT_SWMODEL).arm()
    assert board.calls == [("button", 10), "enable_system", "enable_control"]


def test_arm_from_another_state_goes_through_idle():
    board = FakeBoard()
    board.platform = pmsm_bench.PLATFORM_CONTROL
    board.plant = PLANT_REAL
    Bench(board, RECORDING, PLANT_SWMODEL).arm()
    assert board.calls[:2] == ["stop", ("button", 10)]
    assert board.plant == PLANT_SWMODEL and board.platform == pmsm_bench.PLATFORM_CONTROL


def test_error_state_ends_the_run_instead_of_being_cleared():
    board = FakeBoard()
    board.platform = pmsm_bench.PLATFORM_ERROR
    with pytest.raises(BenchError, match="error state"):
        Bench(board, RECORDING, PLANT_REAL).arm()
    assert board.calls == []


def test_run_episode_returns_exactly_the_logged_episode():
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_SWMODEL)
    bench.arm()
    bench.set_speed(-250.0)
    bench.wait_speed(-250.0)
    before = board.count
    data, segment = bench.run_episode(TRAINING)
    assert data[f"{PREFIX}sample"].to_list() == list(range(1, 101))
    assert segment["recording"] == RECORDING["handle"]
    assert before <= segment["start"] < segment["stop"] <= board.count
    episode = pmsm.validated_episode(data, 0.0, TRAINING, PLANT_SWMODEL)
    assert episode.complete and episode.speed_rpm == -250.0


def test_refused_start_reports_the_firmware_reason():
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_SWMODEL)  # not armed: platform idle
    with pytest.raises(StartRejected, match="control state") as error:
        bench.run_episode(TRAINING)
    assert error.value.reason == 3 and board.episodes == []


def test_free_shaft_episode_runs_with_the_prime_mover_disabled_from_standstill():
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_REAL)
    bench.collect(TRAINING, 400.0, free_shaft=True)
    # Armed with M1, standstill, then M1 off (button 1 a second time) before the start.
    assert board.calls[-2:] == [("button", 1), ("PMSM-Run", TRAINING)]
    assert board.enabled[:2] == [False, True] and board.episodes[0][1] == 0.0
    assert set(board.sent("m1_n_ref")) == {0.0}
    # The next episode with prime mover enables M1 again and then sets the speed.
    board.calls.clear()
    bench.collect(EVALUATION, 100.0)
    assert board.calls[1] == ("button", 1) and board.calls[0][0] == "m1_n_ref"
    assert board.enabled[:2] == [True, True] and board.episodes[1][1] == 100.0


def test_song_exploration_selects_the_song_and_sets_the_episode_length(tmp_path, monkeypatch):
    monkeypatch.setattr(pmsm, "SONG_EPISODE_STEPS", 2000)
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", exploration="song", song_index=1,
                           episode_seconds=0.2, sweep_speeds=(0.0, 100.0))
    train_sweep(trainer, 1)
    # Song 1 of the firmware catalog; every training episode has the set length.
    assert board.sent("RL-Explore") == [5, 5] and board.sent("RL-Song-Time") == [0.2, 0.2]
    assert [mode for mode, _, _ in board.episodes] == [pmsm.SWEEP_WARMUP] * 2
    assert [r["samples"] for r in progress(tmp_path)] == [2000, 2000]


class FakeBlockTransfer:
    sent = []

    def __init__(self, host):
        self.host = host

    def send(self, target, payload, timeout=None):
        FakeBlockTransfer.sent.append((self.host, target, bytes(payload)))
        return 0.01

    def close(self):
        pass


def test_block_upload_sends_all_parameters_as_one_block(tmp_path, monkeypatch):
    import block_transfer

    FakeBlockTransfer.sent = []
    monkeypatch.setattr(block_transfer, "BlockTransfer", FakeBlockTransfer)
    board = FakeBoard()
    args = SimpleNamespace(noise_sigma=0.1, weight_upload="block", device="10.0.0.5:1000",
                           exploration="gaussian")
    learner = PMSMDDPGLearner(args)
    trainer = Trainer(args, Bench(board, RECORDING, PLANT_SWMODEL), learner,
                      network_info("pmsm_ddpg"), ReplayBuffer(1000), np.random.default_rng(1))
    trainer.upload()
    trainer.upload()
    # One connection, one block per upload, nothing through the send fields.
    assert [(host, target, len(payload)) for host, target, payload in FakeBlockTransfer.sent] == [
        ("10.0.0.5", 3, 4 * 770)] * 2
    assert board.calls == []
    values = np.frombuffer(FakeBlockTransfer.sent[0][2], dtype="<f4")
    assert values[0] == learner.policy[0].weight.detach().numpy()[0, 0]


def test_song_file_is_loaded_and_selected_with_its_own_selector(tmp_path, monkeypatch):
    import block_transfer

    FakeBlockTransfer.sent = []
    monkeypatch.setattr(block_transfer, "BlockTransfer", FakeBlockTransfer)
    pcm = np.arange(40, dtype=np.int16).reshape(20, 2)
    monkeypatch.setattr(block_transfer, "load_song", lambda path: pcm)
    monkeypatch.setattr(pmsm, "SONG_EPISODE_STEPS", 2000)
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", exploration="song", song_index=0,
                           song_file=tmp_path / "my_song.mp3", episode_seconds=0.2,
                           sweep_speeds=(0.0,), device="10.0.0.5:1000")
    trainer.load_song_file()
    assert FakeBlockTransfer.sent == [("10.0.0.5", block_transfer.TARGET_SONG,
                                       block_transfer.song_payload(pcm))]
    train_sweep(trainer, 1)
    assert board.sent("RL-Explore") == [block_transfer.EXPLORE_LOADED_SONG]


def spy_on_updates(trainer):
    """Record, for every call of learner.update, the thread, the transitions in the buffer and
    the episodes that the board had run when it started."""
    import threading

    calls = []
    update = trainer.learner.update

    def spied(replay, rng, steps, **options):
        calls.append({"thread": threading.current_thread().name, "transitions": len(replay),
                      "steps": steps, "episodes": len(trainer.bench.uz.episodes)})
        return update(replay, rng, steps, **options)

    trainer.learner.update = spied
    return calls


def test_async_training_updates_during_the_next_episode_on_the_data_before_it(tmp_path):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", async_training=True,
                           sweep_speeds=(0.0, 100.0, 200.0, 300.0))
    trainer.replay = ReplayBuffer(1_000_000)
    calls = spy_on_updates(trainer)
    considered = []
    train_sweep(trainer, 1, after_pass=considered.append)
    per_episode = pmsm.episode_steps(SWEEP_TRAINING) - 1
    # Episode 1: the buffer is empty while it runs, so its updates follow it as usual.
    # Episodes 2 to 4: the updates start before the episode is recorded and see the data of
    # the episodes before it. Then one more round on all data before the evaluation.
    # (in the background, episodes whose data the updates see, episodes the board had run)
    held = [min(per_episode * n, trainer.replay.capacity) for n in (1, 2, 3, 4)]
    # The background updates start with the start command of an episode (the fake board has
    # then already run it) and see the data of the episodes before it.
    assert [(c["thread"] == "host-training", c["transitions"], c["episodes"]) for c in calls] == [
        (False, held[0], 1), (True, held[0], 2), (True, held[1], 3), (True, held[2], 4),
        (False, held[3], 4)]
    assert considered == ["pass 1"] and trainer.background is None
    rows = progress(tmp_path)
    assert [r["gradient_steps"] for r in rows] == [2, 2, 2, 2]
    assert [r["transitions"] for r in rows] == held
    # Host time of the steps around every episode.
    assert all(set(r["host_seconds"]) == {"prepare", "start", "check", "wait_training", "learn",
                                          "last_read", "last_read_rows", "join"} for r in rows)
    # One upload per episode, each before the updates of that episode start.
    assert board.calls.count("upload") == 4


def test_async_training_keeps_the_order_of_the_synchronous_run_for_tripped_episodes(tmp_path):
    board = FakeBoard(trips={2})
    trainer = make_trainer(board, tmp_path, mode="sweep", async_training=True,
                           sweep_speeds=(0.0, 100.0))
    calls = spy_on_updates(trainer)
    train_sweep(trainer, 1)
    rows = progress(tmp_path)
    # The tripped attempt is stored, the episode repeated; every attempt had its updates.
    assert [(r["attempt"], r["trips"]) for r in rows] == [(1, 0), (1, 1), (2, 0)]
    assert [c["thread"] == "host-training" for c in calls] == [False, True, True, False]
    assert len(trainer.replay) == rows[-1]["transitions"]


def test_async_training_raises_an_error_of_the_background_updates(tmp_path):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", async_training=True,
                           sweep_speeds=(0.0, 100.0))
    update = trainer.learner.update
    state = {"calls": 0}

    def failing(replay, rng, steps, **options):
        state["calls"] += 1
        if state["calls"] == 2:
            raise RuntimeError("update failed")
        return update(replay, rng, steps, **options)

    trainer.learner.update = failing
    with pytest.raises(RuntimeError, match="update failed"):
        train_sweep(trainer, 1)
    assert trainer.background is None


def test_free_shaft_without_catching_never_uses_the_prime_mover_for_training(tmp_path):
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_REAL)
    bench.collect(TRAINING, 400.0, free_shaft=True, catch=False)
    bench.collect(TRAINING, 400.0, free_shaft=True, catch=False)
    # Armed with the DUT inverter only; no speed reference, no M1 enable.
    assert ("button", 1) not in board.calls and board.sent("m1_n_ref") == []
    assert board.calls[:4] == [("button", 9), "enable_system", ("button", 2), "enable_control"]
    assert board.enabled[:2] == [False, True] and len(board.episodes) == 2
    # The evaluation still gets the prime mover, taken over at the speed of the shaft.
    board.calls.clear()
    bench.collect(EVALUATION, 100.0)
    assert board.calls[0][0] == "m1_n_ref" and board.calls[1] == ("button", 1)
    assert board.enabled[:2] == [True, True] and board.episodes[2][1] == 100.0
    # After that, training switches M1 off again.
    bench.collect(TRAINING, 0.0, free_shaft=True, catch=False)
    assert board.enabled[:2] == [False, True]


def test_free_shaft_without_catching_waits_for_the_shaft_to_coast_down(monkeypatch):
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_REAL)
    speeds = iter([700.0, 650.0, 545.0, 539.0])
    latest = bench.latest
    seen = []

    def coasting():
        row = dict(latest())
        if seen is not None and bench.uz.platform == pmsm_bench.PLATFORM_CONTROL and len(seen) < 4:
            row[pmsm_bench.SPEED] = next(speeds)
            seen.append(row[pmsm_bench.SPEED])
        return row

    monkeypatch.setattr(bench, "latest", coasting)
    bench.collect(TRAINING, 0.0, free_shaft=True, catch=False)
    # The start waits until the shaft is below 90 % of the 600 rpm of the firmware.
    assert seen[-1] == 539.0 and len(board.episodes) == 1
    assert pmsm_bench.FREE_SHAFT_START_FRACTION * pmsm.FREE_SHAFT_SOFT_SPEED_RPM == 540.0


def test_free_shaft_applies_to_training_episodes_only(tmp_path):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, plant=PLANT_REAL, mode="sweep", free_shaft=True,
                           sweep_speeds=(-300.0, 300.0))
    train_sweep(trainer, 1)
    assert [speed for _, speed, _ in board.episodes] == [0.0, 0.0]
    assert [r["speed_rpm"] for r in progress(tmp_path)] == [0.0, 0.0]
    evaluate(trainer)
    assert [(mode, speed) for mode, speed, _ in board.episodes[2:]] == [
        (SWEEP_EVALUATION, -300.0), (SWEEP_EVALUATION, 300.0)]
    assert board.enabled[:2] == [True, True]


def test_start_refused_for_the_speed_is_repeated_but_not_forever():
    board = FakeBoard(speed_rejects=2)
    bench = Bench(board, RECORDING, PLANT_REAL)
    data, _ = bench.collect(TRAINING, 400.0)
    assert data.height == 100 and board.sent("PMSM-Run") == [TRAINING] * 3
    # The DUT is to turn at +400 rpm: the prime mover is commanded the other way.
    # It gets there in steps of 50 rpm, then the repeated starts find it at speed.
    ramp = [-50.0 * step for step in range(1, 9)]
    assert board.sent("m1_n_ref") == ramp + [-400.0] * 2 and board.episodes[0][1] == 400.0
    board.speed_rejects = pmsm_bench.START_RETRIES
    with pytest.raises(BenchError, match="did not stay settled"):
        bench.collect(TRAINING, 400.0)


def test_speed_that_never_settles_times_out():
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_SWMODEL)
    bench.arm()
    with pytest.raises(BenchError, match="speed 300 rpm"):
        bench.wait_speed(300.0)  # the reference was never sent


def test_short_round_ends_at_a_trip_trains_on_it_and_rearms_after_the_upload(tmp_path):
    board = FakeBoard(trips={4})
    trainer = make_trainer(board, tmp_path, plant=PLANT_REAL)
    train_short(trainer, 2)
    assert [e[2] for e in board.episodes] == [False] * 3 + [True] + [False] * 30
    assert all(mode == TRAINING and abs(speed) <= 500 for mode, speed, _ in board.episodes)
    assert len({speed for _, speed, _ in board.episodes}) == 34
    first, second = progress(tmp_path)
    assert (first["round"], first["episodes"], first["trips"], first["samples"]) == (1, 4, 1, 337)
    assert (second["episodes"], second["trips"]) == (30, 0)
    assert first["transitions"] == 3 * 99 + 36 and second["transitions"] == 33 * 99 + 36
    assert np.isfinite(first["critic_loss"]) and first["stop"] <= second["start"]
    assert (tmp_path / "network.pt").is_file() and (tmp_path / "critic.pt").is_file()
    # After the trip the platform is idle: train, upload, and only then re-arm.
    uploads = [i for i, call in enumerate(board.calls) if call == "upload"]
    systems = [i for i, call in enumerate(board.calls) if call == "enable_system"]
    assert len(uploads) == 2 and len(systems) == 2
    assert uploads[0] < systems[0] < uploads[1] < systems[1]
    assert board.sent("button") == [9, 1, 2, 1, 2]  # the control mode stays selected
    assert board.sent("DDPG-Noise") == [0.1, 0.1]


def test_host_updates_are_limited_to_the_collected_transitions(tmp_path):
    """Thousands of updates on a few dozen transitions make the critic diverge."""
    board = FakeBoard(trips={1})
    trainer = make_trainer(board, tmp_path, gradient_steps=5000)
    steps = []
    update = trainer.learner.update

    def recorded(replay, rng, count):
        steps.append(count)
        return update(replay, rng, min(count, 3))

    trainer.learner.update = recorded
    train_short(trainer, 3)
    # Round 1: one tripped episode of 37 ISRs; round 2: 30 more episodes; then the full count.
    assert steps == [36, 36 + 30 * 99, 5000]
    assert [r["gradient_steps"] for r in progress(tmp_path)] == steps


def test_no_update_without_a_transition(tmp_path):
    trainer = make_trainer(FakeBoard(), tmp_path, gradient_steps=100)
    first_isr = pmsm.validated_episode(pmsm_episode(samples=1, termination=OVERCURRENT), 0.1,
                                       TRAINING, PLANT_SWMODEL)
    losses = trainer.learn([first_isr])
    assert losses["gradient_steps"] == 0 and np.isnan(losses["critic_loss"])
    assert not (tmp_path / "network.pt").exists()


def test_sweep_repeats_the_speed_after_a_trip_and_trains_after_every_episode(
        tmp_path, short_sweep):
    board = FakeBoard(trips={2})
    trainer = make_trainer(board, tmp_path, mode="sweep")
    train_sweep(trainer, 1)
    speeds = [speed for _, speed, _ in board.episodes]
    order = sweep_order()
    assert speeds == [order[0], order[1], *order[1:]]
    assert all(mode == SWEEP_TRAINING for mode, _, _ in board.episodes)
    records = progress(tmp_path)
    assert len(records) == 11 and board.calls.count("upload") == 11
    assert [(r["speed_rpm"], r["attempt"], r["trips"]) for r in records[:3]] == [
        (order[0], 1, 0), (order[1], 1, 1), (order[1], 2, 0)]
    assert all(r["pass"] == 1 for r in records)
    assert records[-1]["transitions"] == 10 * 199 + 36


def test_two_passes_run_every_speed_twice(tmp_path, short_sweep):
    board = FakeBoard()
    train_sweep(make_trainer(board, tmp_path, mode="sweep"), 2)
    speeds = [speed for _, speed, _ in board.episodes]
    assert speeds[:10] == sweep_order()
    assert sorted(speeds[:10]) == sorted(speeds[10:]) == list(TEN_SPEEDS)
    assert speeds[:10] != speeds[10:]  # no speed is trained at the same place every pass
    assert [r["pass"] for r in progress(tmp_path)] == [1] * 10 + [2] * 10


def test_warmup_runs_the_p_controller_before_pass_1_and_the_host_learns_from_it(
        tmp_path, short_sweep):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", warmup_episodes=3)
    before = [p.detach().clone() for p in trainer.learner.actor.parameters()]
    train_sweep(trainer, 1)
    uploads = [call for call in board.calls if str(call).startswith("upload")]
    assert uploads == ["upload warm-up"] * 3 + ["upload"] * 10
    rows = progress(tmp_path)
    assert [r["pass"] for r in rows] == [0] * 3 + [1] * 10
    assert all(r["speed_rpm"] in TEN_SPEEDS and r["gradient_steps"] > 0 for r in rows[:3])
    # The host actor is trained during the warm-up; it is not replaced by the P controller.
    after = list(trainer.learner.actor.parameters())
    assert any(not torch.equal(x, y) for x, y in zip(before, after, strict=True))


def test_zero_warmup_controller_runs_at_standstill_with_a_network_of_zeros(
        tmp_path, short_sweep):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", warmup_episodes=3,
                           warmup_controller="zero")
    uploaded = []
    trainer.upload = lambda policy=None: uploaded.append(policy)
    train_sweep(trainer, 1)
    assert [r["speed_rpm"] for r in progress(tmp_path)[:3]] == [0.0] * 3
    for policy in uploaded[:3]:
        assert all(float(p.abs().sum()) == 0.0 for p in policy.parameters())
    assert uploaded[3:] == [None] * 10  # afterwards the learner's actor


def test_melody_warmup_episodes_are_as_long_as_the_song_and_take_the_octaves_in_turn(
        tmp_path, short_sweep):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", warmup_episodes=4,
                           warmup_controller="zero", exploration="melody")
    train_sweep(trainer, 1)
    # Warm-up and training episodes are as long as the song (300 ISRs here, sweep 200).
    assert [mode for mode, _, _ in board.episodes] == [pmsm.SWEEP_WARMUP] * 14
    assert board.sent("RL-Explore") == [1, 2, 3, 1] + [2] * 10
    assert [r["samples"] for r in progress(tmp_path)] == [300] * 14
    assert [r["gradient_steps"] for r in progress(tmp_path)] == [2] * 14  # --gradient-steps
    # Gaussian warm-up episodes are ordinary sweep training episodes.
    board = FakeBoard()
    (tmp_path / "gaussian").mkdir()
    train_sweep(make_trainer(board, tmp_path / "gaussian", mode="sweep", warmup_episodes=2,
                             warmup_controller="zero"), 1)
    assert [mode for mode, _, _ in board.episodes] == [SWEEP_TRAINING] * 12


def test_pass_1_runs_the_speeds_in_order_of_increasing_magnitude(tmp_path, short_sweep):
    board = FakeBoard()
    speeds = (-600.0, -300.0, 0.0, 300.0, 600.0)
    train_sweep(make_trainer(board, tmp_path, mode="sweep", sweep_speeds=speeds), 2)
    order = [speed for _, speed, _ in board.episodes]
    assert [abs(speed) for speed in order[:5]] == [0.0, 300.0, 300.0, 600.0, 600.0]
    assert sorted(order[5:]) == list(speeds)


def test_trips_per_update_repeats_a_tripped_episode_with_the_same_actor(tmp_path, short_sweep):
    # Episodes 2..5 trip: three are stored without training, the third in a row trains.
    board = FakeBoard(trips={2, 3, 4, 5})
    trainer = make_trainer(board, tmp_path, mode="sweep", trips_per_update=3,
                           sweep_speeds=(0.0, 100.0))
    train_sweep(trainer, 1)
    rows = progress(tmp_path)
    assert [r["trips"] for r in rows] == [0, 1, 1, 1, 1, 0]
    assert [r["gradient_steps"] for r in rows] == [2, 0, 0, 2, 0, 2]
    # No upload before an attempt that follows a stored, untrained trip.
    assert board.calls.count("upload") == 3
    assert rows[-1]["transitions"] == 2 * 199 + 4 * 36  # every episode is in the buffer


def test_critic_only_episodes_keep_the_actor_until_the_critic_has_trained(tmp_path, short_sweep):
    board = FakeBoard(trips={2})
    trainer = make_trainer(board, tmp_path, mode="sweep", critic_only_episodes=2,
                           sweep_speeds=(0.0, 100.0, 200.0))
    start = [p.detach().clone() for p in trainer.learner.actor.parameters()]
    critic = [p.detach().clone() for p in trainer.learner.critic.parameters()]
    unchanged = []
    learn = trainer.learn

    def spy(episodes, **options):
        losses = learn(episodes, **options)
        unchanged.append(all(torch.equal(x, y) for x, y in zip(
            start, trainer.learner.actor.parameters(), strict=True)))
        return losses

    trainer.learn = spy
    train_sweep(trainer, 1)
    # Two episodes (one of them tripped) train the critic only, then the actor moves.
    assert unchanged == [True, True, False, False]
    assert any(not torch.equal(x, y) for x, y in zip(
        critic, trainer.learner.critic.parameters(), strict=True))
    rows = progress(tmp_path)
    assert [np.isnan(r["actor_loss"]) for r in rows] == [True, True, False, False]


def test_speed_schedule_runs_every_pass_in_the_given_order(tmp_path, short_sweep):
    schedule = (0.0, 0.0, 100.0, 200.0, -100.0, -200.0, 300.0, -300.0, 500.0, -500.0)
    board = FakeBoard(trips={4})
    labels = []
    trainer = make_trainer(board, tmp_path, mode="sweep", speed_schedule=schedule,
                           sweep_speeds=tuple(sorted(set(schedule))))
    train_sweep(trainer, 2, after_pass=labels.append)
    completed = [speed for _, speed, tripped in board.episodes if not tripped]
    assert completed == list(schedule) * 2
    assert [speed for _, speed, tripped in board.episodes if tripped] == [200.0]  # repeated
    assert labels == ["pass 1", "pass 2"]


def test_default_replay_size_holds_the_planned_training():
    def size(**options):
        args = SimpleNamespace(mode="sweep", exploration="melody", warmup_episodes=0, passes=1,
                               speed_schedule=None, sweep_speeds=(0.0,), checkpoint=None,
                               rounds=20)
        vars(args).update(options)
        return pmsm_bench.planned_transitions(args)

    song = pmsm.MELODY_STEPS
    assert size(speed_schedule=(0.0,) * 10, passes=4) == int(40 * song * 1.1)
    assert size(sweep_speeds=(0.0,) * 5, passes=4, warmup_episodes=3) == int(23 * song * 1.1)
    assert size(exploration="gaussian", sweep_speeds=(0.0,) * 19, passes=2) == int(38 * 100_000 * 1.1)
    assert size(mode="short") == 2_000_000 == size(exploration="gaussian")


def test_passes_below_the_full_reference_range_are_not_evaluated(tmp_path, short_sweep):
    labels = []
    trainer = make_trainer(FakeBoard(), tmp_path, mode="sweep", reference_step=0.5)
    train_sweep(trainer, 5, after_pass=labels.append)
    assert labels == ["pass 4", "pass 5"]
    labels.clear()
    (tmp_path / "short").mkdir()
    trainer = make_trainer(FakeBoard(), tmp_path / "short", mode="sweep", reference_step=0.5)
    train_sweep(trainer, 2, after_pass=labels.append)
    assert labels == ["pass 2"]  # the last pass is always evaluated


def test_noise_falls_from_start_to_final_and_the_reference_range_grows_per_pass(
        tmp_path, short_sweep):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, mode="sweep", warmup_episodes=2, noise_sigma=0.2,
                           noise_final=0.05, reference_step=0.5)
    train_sweep(trainer, 5)
    rows = progress(tmp_path)
    sigma = [r["noise_sigma"] for r in rows]
    assert sigma[0] == pytest.approx(0.2) and sigma[-1] == pytest.approx(0.05)
    assert all(later < earlier for earlier, later in zip(sigma, sigma[1:], strict=False))
    assert sigma[len(sigma) // 2] == pytest.approx(0.1, rel=0.05)  # geometric: half way 0.1
    assert sigma == pytest.approx(board.sent("DDPG-Noise"))
    limits = {r["pass"]: r["reference_limit_A"] for r in rows}
    assert limits == {0: 0.5, 1: 0.5, 2: 1.0, 3: 1.5, 4: 2.0, 5: 2.0}
    assert board.sent("RL-Ref-Limit") == [r["reference_limit_A"] for r in rows]


def test_exploration_signal_is_selected_before_every_episode(tmp_path, short_sweep):
    board = FakeBoard()
    train_sweep(make_trainer(board, tmp_path, mode="sweep", exploration="melody"), 1)
    assert board.sent("RL-Explore") == [2] * 10  # middle octave
    board = FakeBoard()
    (tmp_path / "high").mkdir()
    trainer = make_trainer(board, tmp_path / "high", mode="sweep", exploration="melody",
                           melody_octave="high")
    train_sweep(trainer, 1)
    assert board.sent("RL-Explore") == [3] * 10
    assert all(mode == pmsm.SWEEP_WARMUP for mode, _, _ in board.episodes)
    board = FakeBoard()
    (tmp_path / "gaussian").mkdir()
    train_sweep(make_trainer(board, tmp_path / "gaussian", mode="sweep"), 1)
    assert board.sent("RL-Explore") == [0] * 10
    assert set(board.sent("RL-Int-Gain")) == {1.0}


def test_default_sweep_covers_standstill_and_both_directions():
    import train_pt1_live

    assert pmsm_bench.SWEEP_SPEEDS_RPM == tuple(float(s) for s in range(-900, 1000, 100))
    assert train_pt1_live.SWEEP_SPEEDS_RPM == pmsm_bench.SWEEP_SPEEDS_RPM


def test_sweep_on_the_real_plant_turns_the_prime_mover_against_the_dut_speed(
        tmp_path, short_sweep):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path, plant=PLANT_REAL, mode="sweep",
                           sweep_speeds=(-300.0, 300.0))
    train_sweep(trainer, 1)
    order = sweep_order((-300.0, 300.0))
    assert [speed for _, speed, _ in board.episodes] == order
    references = board.sent("m1_n_ref")
    assert [-speed for speed in order] == [references[5], references[-1]]
    # No reference step larger than the ramp step, also through the reversal.
    assert np.max(np.abs(np.diff([0.0, *references]))) <= pmsm_bench.SPEED_RAMP_STEP_RPM
    assert len(references) == 6 + 12


def test_max_failed_episodes_ends_the_run_with_a_saved_checkpoint(tmp_path, short_sweep):
    board = FakeBoard(trips={1, 2, 3, 4, 5})
    trainer = make_trainer(board, tmp_path, mode="sweep", max_failed_episodes=3)
    with pytest.raises(BenchError, match="3 tripped episodes in a row"):
        train_sweep(trainer, 1)
    assert len(board.episodes) == 3 and len(progress(tmp_path)) == 3
    assert (tmp_path / "network.pt").is_file()


def test_trips_in_a_row_are_reset_by_a_completed_episode(tmp_path, short_sweep):
    board = FakeBoard(trips={1, 2, 4, 5})
    train_sweep(make_trainer(board, tmp_path, mode="sweep", max_failed_episodes=3), 1)
    assert len(board.episodes) == 14


def test_short_evaluation_runs_the_setpoint_table_greedy_at_500_rpm(tmp_path):
    board = FakeBoard(trips={3})
    trainer = make_trainer(board, tmp_path)
    summary = evaluate(trainer)
    assert board.episodes == [(EVALUATION, 500.0, n == 3) for n in range(1, 23)]
    assert board.calls[0] == "upload" and board.sent("RL-Seed") == [1]
    assert summary == json.loads((tmp_path / "evaluation.json").read_text())
    assert (summary["algorithm"], summary["plant"], summary["mode"]) == ("pmsm_ddpg", "swmodel",
                                                                          "short")
    assert summary["noise_sigma"] == 0.0 and summary["trips"] == 1
    assert [e["episode"] for e in summary["episodes"]] == list(range(1, 23))
    assert summary["episodes"][2]["tripped"] and summary["episodes"][2]["samples"] == 37
    assert len(trainer.replay) == 0 and not (tmp_path / "network.pt").exists()


def test_sweep_evaluation_runs_one_table_episode_per_speed(tmp_path, short_sweep):
    board = FakeBoard()
    summary = evaluate(make_trainer(board, tmp_path, mode="sweep"))
    assert board.episodes == [(SWEEP_EVALUATION, speed, False) for speed in TEN_SPEEDS]
    assert [e["speed_rpm"] for e in summary["episodes"]] == list(TEN_SPEEDS)
    assert all({"limited", "sign_flips"} <= set(e) for e in summary["episodes"])
    assert summary["limited"] == max(e["limited"] for e in summary["episodes"])
    assert summary["sign_flips"] == max(e["sign_flips"] for e in summary["episodes"])


def test_aborted_episode_ends_the_run(tmp_path):
    board = FakeBoard()
    trainer = make_trainer(board, tmp_path)
    aborted = pmsm_episode(samples=20, state=pmsm.STATE_ABORTED)
    with patch.object(Bench, "collect", return_value=(aborted, {})), pytest.raises(
            BenchError, match="aborted by the firmware"):
        trainer.collect(TRAINING, 0.0)


def run_arguments(tmp_path, **options):
    args = SimpleNamespace(algorithm="pmsm_ddpg", plant="swmodel", mode="short", rounds=1,
                           passes=1, checkpoint=None, gradient_steps=2, replay_size=10_000, batch_size=32,
                           noise_sigma=0.1, overcurrent_penalty=-30.0, max_failed_episodes=0,
                           seed=7, output=tmp_path, manual_arm=False,
                           sweep_speeds=TEN_SPEEDS, evaluate_only=False, actor_csv=None,
                           noise_final=0.1, warmup_episodes=0, reference_step=2.0,
                           exploration="gaussian", actor_output_zero=False, speed_schedule=None,
                           trips_per_update=1, critic_only_episodes=0,
                           warmup_controller="p", actor_learning_rate=1e-3)
    vars(args).update(options)
    return args


@contextmanager
def fake_recording(uz, output):
    yield RECORDING


def test_run_assigns_the_channels_trains_evaluates_and_clears_the_speed_reference(tmp_path):
    board = FakeBoard()
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights") as upload:
        run_pmsm_training(run_arguments(tmp_path), board)
    assert board.calls[0] == "stop"
    observables = [call for call in board.calls if call[0] == "observable"]
    assert [slot for _, _, slot in observables] == list(range(1, 41))
    assert [name for _, name, _ in observables[:35]] == list(pmsm.OBSERVABLES)
    assert observables[35][1] == "JSO_nn_update_active"
    assert board.sent("RL-Seed") == [7, 7]  # at the start and before the evaluation
    assert len(board.episodes) == 30 + 22 and upload.call_count == 2
    assert upload.call_args.kwargs == {"command_interval": 0.0002, "assign_feedback": False}
    assert sorted(p.name for p in (tmp_path / "export").iterdir()) == [
        f"layer{i}_{k}.csv" for i in (1, 2) for k in ("bias", "weights")]
    assert (tmp_path / "evaluation.json").is_file() and len(progress(tmp_path)) == 1
    assert board.sent("m1_n_ref")[-1] == 0.0 and board.speed == 0.0


def test_run_clears_the_speed_reference_when_training_fails(tmp_path):
    board = FakeBoard(trips={1, 2})
    args = run_arguments(tmp_path, rounds=3, max_failed_episodes=2)
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights"), pytest.raises(BenchError):
        run_pmsm_training(args, board)
    assert board.sent("m1_n_ref")[-1] == 0.0
    assert not (tmp_path / "evaluation.json").exists()


def test_run_starts_from_a_checkpoint(tmp_path):
    source = tmp_path / "source"
    source.mkdir()
    saved = PMSMDDPGLearner(run_arguments(tmp_path))
    saved.save(source)
    board = FakeBoard()
    output = tmp_path / "run"
    output.mkdir()
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights") as upload, patch.object(
            pmsm_bench, "train_short"), patch.object(pmsm_bench, "evaluate"):
        run_pmsm_training(run_arguments(output, checkpoint=source), board)
    assert upload.call_count == 0  # training and evaluation are patched out
    # The exported policy is the checkpoint actor.
    exported = np.loadtxt(output / "export" / "layer2_bias.csv", delimiter=",")
    np.testing.assert_allclose(exported, saved.actor[2].bias.detach().numpy(), rtol=1e-6)


@patch("update_parameters_prototype.time.sleep")
@patch("update_parameters_prototype.wait_feedback")
@patch("update_parameters_prototype.feedback")
def test_upload_keeps_the_platform_state_and_uses_the_nn_buttons(feedback, wait, sleep):
    from pt1_learner import parameters
    from update_parameters_prototype import uz_nn_update_weights

    feedback.return_value = {"active": 1, "received": 0, "error": 0, "target": 3,
                             "expected": 770}
    uz = MagicMock()
    uz_nn_update_weights(uz, parameters(pmsm.make_pmsm_actor()), network_info("pmsm_ddpg"),
                         command_interval=0.0002, assign_feedback=False)
    # No Stop: the prime mover keeps turning while the weights are uploaded.
    uz.stop.assert_not_called()
    uz.set_observable.assert_not_called()
    assert [call.args[0] for call in uz.button.call_args_list] == [11, 12]
    fields = [call.args for call in uz.set_variable.call_args_list]
    assert fields[0] == ("NN-Target", 3) and len(fields) == 1 + 4 * 770
    assert [name for name, _ in fields[1:5]] == ["NN-Layer", "NN-Type", "NN-Index", "NN-Value"]


@patch("update_parameters_prototype.time.sleep")
@patch("update_parameters_prototype.feedback", return_value=None)
def test_failed_upload_stops_the_platform(feedback, sleep):
    from pt1_learner import parameters
    from update_parameters_prototype import uz_nn_update_weights

    uz = MagicMock()
    with patch("update_parameters_prototype.time.monotonic", side_effect=[0.0, 10.0]), \
            pytest.raises(TimeoutError, match="did not enter update mode"):
        uz_nn_update_weights(uz, parameters(pmsm.make_pmsm_actor()), network_info("pmsm_ddpg"),
                             assign_feedback=False)
    uz.stop.assert_called_once()


def test_pt1_demo_refuses_to_press_bench_buttons_of_this_firmware():
    """Buttons 4 and 5 are m4_enable and ManualDuty here, not the PT1 demo of jax."""
    from pt1_learner import DDPGLearner, DQNLearner
    from pt1_recording import run_actor
    from update_parameters_prototype import button_label, require_button

    assert (button_label(4), button_label(5)) == ("m4_enable", "ManualDuty")
    assert (button_label(11), button_label(12)) == ("nn_begin", "nn_finish")
    require_button(11, "nn_begin")
    uz = MagicMock()
    for learner in (DQNLearner, DDPGLearner):
        with pytest.raises(RuntimeError, match="refusing to press"):
            learner.start(learner, uz, False)
    for name, number in (("dqn", 4), ("ddpg", 5)):
        with pytest.raises(RuntimeError, match="refusing to press"):
            run_actor(name, number, MagicMock(), "mapping", "profile", MagicMock())
    uz.button.assert_not_called()
    with pytest.raises(ValueError, match="no button 13"):
        button_label(13)


def operator(board, steps):
    """The operator clicks one button in the DataViewer every few polls of the trainer."""
    tail = board.tail
    pending = list(steps)
    polls = [0]

    def polled(n, recording=None):
        polls[0] += 1
        if pending and polls[0] % 3 == 0:
            pending.pop(0)()
        return tail(n, recording=recording)

    board.tail = polled
    return pending


def test_manual_arm_waits_for_the_operator_and_sends_no_arming_command(capsys):
    board = FakeBoard()
    bench = Bench(board, RECORDING, PLANT_REAL, manual_arm=True)
    pending = operator(board, [lambda: board.button(9), board.enable_system,
                               lambda: board.button(1), lambda: board.button(2),
                               board.enable_control])
    board.calls.clear()
    bench.arm()
    assert not pending and board.platform == pmsm_bench.PLATFORM_CONTROL
    # Every arming command in the log came from the operator, in the operator's order.
    assert board.calls == [("button", 9), "enable_system", ("button", 1), ("button", 2),
                           "enable_control"]
    assert "rl_real -> Enable System -> m1_enable -> m2_enable -> Enable Control" in (
        capsys.readouterr().out)
    bench.arm()  # still armed: returns at once
    assert len(board.calls) == 5


def test_manual_arm_is_not_satisfied_without_both_inverter_enables():
    board = FakeBoard()
    board.plant = PLANT_REAL
    board.platform = pmsm_bench.PLATFORM_CONTROL
    board.enabled[1] = True  # M2 only: the prime mover would not turn
    bench = Bench(board, RECORDING, PLANT_REAL, manual_arm=True)
    assert not bench.armed(bench.latest())
    board.enabled[0] = True
    assert bench.armed(bench.latest())
    with patch.object(pmsm_bench, "MANUAL_ARM_TIMEOUT_S", 1.0):
        board.enabled[0] = False
        with pytest.raises(BenchError, match="manual arming"):
            bench.arm()
    assert board.calls == []


def test_manual_arm_waits_again_after_a_trip(tmp_path):
    board = FakeBoard(trips={2})
    trainer = make_trainer(board, tmp_path)
    trainer.bench.manual_arm = True
    board.sigma = trainer.learner.noise_sigma  # as trainer.prepare() would set it

    def arm_model():
        board.button(10)
        board.enable_system()
        board.enable_control()

    operator(board, [arm_model])
    episode, _ = trainer.collect(TRAINING, 100.0)
    assert episode.complete
    tripped, _ = trainer.collect(TRAINING, 100.0)
    assert tripped.tripped and board.platform == pmsm_bench.PLATFORM_IDLE
    before = len(board.calls)
    with patch.object(pmsm_bench, "MANUAL_ARM_TIMEOUT_S", 1.0), pytest.raises(
            BenchError, match="manual arming"):
        trainer.collect(TRAINING, 100.0)  # nobody re-arms: the trainer does not do it itself
    assert all(call not in ("stop", "enable_system", "enable_control")
               for call in board.calls[before:])


def evaluation_report(path, limited=0.0, tripped=False, statistics=True):
    episode = {"episode": 1, "speed_rpm": -500.0, "tripped": tripped}
    if statistics:
        episode["limited"] = limited
    (path / "evaluation.json").write_text(json.dumps({"episodes": [episode]}))


def test_checkpoint_without_a_finished_evaluation_is_not_for_the_real_plant(tmp_path):
    assert "no evaluation.json" in pmsm_bench.checkpoint_problems(tmp_path)[0]
    evaluation_report(tmp_path, statistics=False)
    assert "no limiter statistics" in pmsm_bench.checkpoint_problems(tmp_path)[0]


def test_checkpoint_that_tripped_or_chattered_in_its_evaluation_is_not_for_the_real_plant(
        tmp_path):
    evaluation_report(tmp_path, limited=0.64, tripped=True)
    tripped, chatter = pmsm_bench.checkpoint_problems(tmp_path)
    assert "1 evaluation episode(s) tripped (at -500 rpm)" in tripped
    assert "worst: 64% at -500 rpm" in chatter


def test_checkpoint_with_a_clean_evaluation_passes(tmp_path):
    evaluation_report(tmp_path, limited=pmsm_bench.MAX_LIMITED_FRACTION)
    assert pmsm_bench.checkpoint_problems(tmp_path) == []


def test_run_saves_the_replay_buffer_and_a_continued_run_loads_it(tmp_path):
    first, second = tmp_path / "first", tmp_path / "second"
    first.mkdir()
    second.mkdir()
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights"):
        run_pmsm_training(run_arguments(first), FakeBoard())
        collected = progress(first)[-1]["transitions"]
        with np.load(first / pmsm.REPLAY_FILE) as saved:
            assert saved["obs"].shape == (collected, 9)
        run_pmsm_training(run_arguments(second, checkpoint=first), FakeBoard())
    # The first update of the continued run already samples the transitions of the first run.
    assert progress(second)[0]["transitions"] == 2 * collected


def test_failed_run_still_saves_its_replay_buffer(tmp_path):
    board = FakeBoard(trips={1, 2})
    args = run_arguments(tmp_path, rounds=3, max_failed_episodes=2)
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights"), pytest.raises(BenchError):
        run_pmsm_training(args, board)
    with np.load(tmp_path / pmsm.REPLAY_FILE) as saved:
        assert saved["done"].sum() == 2 and saved["obs"].shape[0] == 2 * 36


def test_evaluate_only_uploads_the_checkpoint_and_does_not_train(tmp_path):
    source, output = tmp_path / "source", tmp_path / "run"
    source.mkdir()
    output.mkdir()
    saved = PMSMDDPGLearner(run_arguments(tmp_path))
    saved.save(source)
    ReplayBuffer(10).save(source / pmsm.REPLAY_FILE)
    board = FakeBoard()
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights") as upload:
        run_pmsm_training(run_arguments(output, checkpoint=source, evaluate_only=True), board)
    assert upload.call_count == 1 and board.sent("DDPG-Noise") == []
    assert board.episodes == [(EVALUATION, 500.0, False)] * 22
    assert (output / "evaluation.json").is_file()
    assert not (output / "progress.jsonl").exists() and not (output / pmsm.REPLAY_FILE).exists()
    # The run directory is itself a checkpoint of the evaluated networks.
    uploaded = upload.call_args.args[1]
    np.testing.assert_allclose(uploaded[1]["bias"], saved.actor[2].bias.detach().numpy())
    assert PMSMDDPGLearner(run_arguments(tmp_path)).load_checkpoint(output)


def test_evaluate_only_runs_an_external_actor_from_csv(tmp_path):
    source, output = tmp_path / "source", tmp_path / "run"
    output.mkdir()
    external = PMSMDDPGLearner(run_arguments(tmp_path))
    pmsm_bench.export_policy(external.policy, source)
    board = FakeBoard()
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights") as upload:
        run_pmsm_training(run_arguments(output, actor_csv=source, evaluate_only=True), board)
    uploaded = upload.call_args.args[1]
    from pt1_learner import parameters
    for sent, expected in zip(uploaded, parameters(external.policy), strict=True):
        np.testing.assert_allclose(sent["weights"], expected["weights"], rtol=1e-6)
        np.testing.assert_allclose(sent["bias"], expected["bias"], rtol=1e-6)
    assert len(board.episodes) == 22


def run_sweep(tmp_path, board, **options):
    args = run_arguments(tmp_path, mode="sweep", **options)
    with patch("train_pt1_live.continuous_recording", fake_recording), patch(
            "update_parameters_prototype.uz_nn_update_weights") as upload:
        run_pmsm_training(args, board)
    return upload


def networks(directory):
    import torch
    return {name: torch.load(directory / name, weights_only=True)
            for name in ("network.pt", "critic.pt")}


def same_networks(first, second):
    return all(bool((first[name][key] == second[name][key]).all())
               for name in first for key in first[name])


def test_sweep_training_evaluates_every_pass_and_ends_on_the_best_actor(tmp_path, short_sweep):
    # Pass 1: episodes 1-10, its evaluation 11-20. Pass 2: 21-30, its evaluation 31-40 trips.
    board = FakeBoard(trips={35})
    upload = run_sweep(tmp_path, board, passes=2)
    assert len(board.episodes) == 40
    summary = json.loads((tmp_path / "evaluation.json").read_text())
    assert summary["evaluated"] == "pass 1" and summary["trips"] == 0
    # The second pass is undone: the checkpoint and the export hold the actor of pass 1 ...
    best = networks(tmp_path / "best")
    assert same_networks(networks(tmp_path), best)
    exported = np.loadtxt(tmp_path / "export" / "layer2_bias.csv", delimiter=",")
    assert np.allclose(exported, best["network.pt"]["2.bias"].numpy())
    # ... and it is uploaded again: 20 training uploads, 2 evaluations, the final actor.
    assert upload.call_count == 23
    # Every evaluation restarts the firmware generator; the passes get different seeds.
    seeds = board.sent("RL-Seed")
    assert seeds[:2] == [7, 7] and len(seeds) == 5 and len(set(seeds[2::2])) == 2
    assert (tmp_path / "replay.npz").is_file()


def test_sweep_training_keeps_a_later_pass_that_is_better(tmp_path, short_sweep):
    board = FakeBoard(trips={15})
    upload = run_sweep(tmp_path, board, passes=2)
    summary = json.loads((tmp_path / "evaluation.json").read_text())
    assert summary["evaluated"] == "pass 2" and summary["trips"] == 0
    history = [json.loads(line) for line in
               (tmp_path / "evaluations.jsonl").read_text().splitlines()]
    assert [(e["evaluated"], e["trips"]) for e in history] == [("pass 1", 1), ("pass 2", 0)]

    assert same_networks(networks(tmp_path), networks(tmp_path / "best"))
    assert upload.call_count == 22


def test_equal_trips_are_ranked_by_the_current_error_not_by_the_return():
    # A late trip costs more return than an early one, so the return would pick the worse actor.
    worse = {"trips": 1, "return": -50.0, "mae_A": [0.045, 0.080]}
    better = {"trips": 1, "return": -170.0, "mae_A": [0.005, 0.010]}
    assert pmsm_bench.BestActor.rank(better) < pmsm_bench.BestActor.rank(worse)
    assert pmsm_bench.BestActor.rank({"trips": 0, "return": -900.0, "mae_A": [0.5, 0.5]}) < \
        pmsm_bench.BestActor.rank(better)


def test_continued_sweep_training_falls_back_to_its_checkpoint(tmp_path, short_sweep):
    start = tmp_path / "start"
    start.mkdir()
    run_sweep(start, FakeBoard(), passes=1)
    # The checkpoint is evaluated first (episodes 1-10); the evaluation of the pass trips.
    board = FakeBoard(trips={25})
    (tmp_path / "continued").mkdir()
    run_sweep(tmp_path / "continued", board, passes=1, checkpoint=start)
    summary = json.loads((tmp_path / "continued" / "evaluation.json").read_text())
    assert summary["evaluated"] == "the checkpoint" and summary["trips"] == 0
    assert same_networks(networks(tmp_path / "continued"), networks(start))
    assert not pmsm_bench.checkpoint_problems(tmp_path / "continued")


def test_enable_control_that_does_not_take_effect_is_sent_again(clock):
    board = FakeBoard(lost_enable_control=2)
    Bench(board, RECORDING, PLANT_SWMODEL).arm()
    assert board.calls.count("enable_control") == 3
    assert board.platform == pmsm_bench.PLATFORM_CONTROL


def test_enable_system_that_does_not_take_effect_is_sent_again(clock):
    board = FakeBoard(lost_enable_system=2)
    Bench(board, RECORDING, PLANT_SWMODEL).arm()
    assert board.calls.count("enable_system") == 3
    assert board.platform == pmsm_bench.PLATFORM_CONTROL


def test_enable_control_is_given_up_after_three_attempts(clock):
    board = FakeBoard(lost_enable_control=3)
    with pytest.raises(BenchError, match="platform state control; platform running"):
        Bench(board, RECORDING, PLANT_SWMODEL).arm()
    assert board.calls.count("enable_control") == 3
