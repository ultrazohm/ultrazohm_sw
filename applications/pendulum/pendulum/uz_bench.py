"""Procedures on the real pendulum bench (or the fake UZ) through ultrazohm_cli.

The firmware (applications/pendulum/CONTRACT.md, sections 4-7) runs the episodes; the host only

    uploads the actor (block transfer target 4, fallback: NN send fields)
    -> sets noise / exploration / steps -> PD-Run -> reads the continuous recording
    -> validates the episode -> builds (s, a, r, s', done) transitions -> learns.

Every ISR (10 kHz) is logged. Agent-step quantities are held for the 100 ISRs of a step; a
transition uses the first row of every new ``JSO_pd_sample``. The 16-bit ISR counter of all rows
of an episode must be gapless, otherwise the episode is rejected (lost JavaScope frames).

The functions below the ``Bench`` class are pure (numpy / polars in, numpy out) and are tested
without a device.
"""

from __future__ import annotations

import contextlib
import math
import time
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

from . import params as params_module

ROOT = Path(__file__).resolve().parents[3]
PT1_DIR = ROOT / "applications" / "pt1"

SAMPLE_RATE_HZ = 10_000
READ_CHUNK = 20_000

# CONTRACT.md section 6: 1-based JavaScope slot -> observable.
CHANNELS = {
    1: "JSO_pd_sample",
    2: "JSO_pd_episode",
    3: "JSO_pd_obs0",
    4: "JSO_pd_obs1",
    5: "JSO_pd_obs2",
    6: "JSO_pd_obs3",
    7: "JSO_pd_obs4",
    8: "JSO_pd_obs5",
    9: "JSO_pd_action",
    10: "JSO_pd_actor",
    11: "JSO_pd_noise",
    12: "JSO_pd_sigma",
    13: "JSO_pd_seq",
    14: "JSO_pd_term",
    15: "JSO_pd_isr",
    16: "JSO_pd_mode",
    17: "JSO_pd_x",
    18: "JSO_pd_x_dot",
    19: "JSO_pd_theta",
    20: "JSO_pd_theta_dot",
    21: "JSO_pd_x_motor",
    22: "JSO_pd_n_motor",
    23: "JSO_pd_iq_ref",
    24: "JSO_pd_iq",
    25: "JSO_pd_id",
    26: "JSO_pd_ud",
    27: "JSO_pd_uq",
    28: "JSO_pd_vdc",
    29: "JSO_pd_ia",
    30: "JSO_pd_ib",
    31: "JSO_pd_ic",
    32: "JSO_pd_theta_el",
    33: "JSO_pd_theta_offset",
    34: "JSO_pd_n_ref",
    35: "JSO_pd_x_ref",
    36: "JSO_nn_update_active",
    37: "JSO_nn_update_received",
    38: "JSO_nn_update_error",
    39: "JSO_nn_update_target",
    40: "JSO_nn_update_expected",
}
OBS = [f"JSO_pd_obs{i}" for i in range(6)]
SAMPLE, SEQ, TERM, ISR, MODE = "JSO_pd_sample", "JSO_pd_seq", "JSO_pd_term", "JSO_pd_isr", "JSO_pd_mode"
ACTION, ACTOR, NOISE, SIGMA = "JSO_pd_action", "JSO_pd_actor", "JSO_pd_noise", "JSO_pd_sigma"
X, X_DOT, THETA, THETA_DOT = "JSO_pd_x", "JSO_pd_x_dot", "JSO_pd_theta", "JSO_pd_theta_dot"

# Section 4: PD-Mode.
MODE_IDLE, MODE_OFFSET_ID, MODE_CHECK_CART, MODE_CHECK_PENDULUM = 0, 1, 2, 3
MODE_SPEED, MODE_AUTO_HOME, MODE_CATCH, MODE_RL = 4, 5, 6, 7
MODE_NAMES = {0: "idle", 1: "offset_id", 2: "check_cart", 3: "check_pendulum", 4: "speed",
              5: "auto_home", 6: "catch", 7: "rl"}
POWER_MODES = {MODE_OFFSET_ID, MODE_SPEED, MODE_AUTO_HOME, MODE_CATCH, MODE_RL}
# Section 5: sequencer states and PD-Run.
SEQ_IDLE, SEQ_RESET, SEQ_SETTLE, SEQ_RUN, SEQ_DONE, SEQ_TERMINATED, SEQ_ABORTED = range(7)
SEQ_NAMES = ("idle", "reset", "settle", "run", "done", "terminated", "aborted")
RUN_TRAIN, RUN_EVAL, RUN_DEPLOY_LOOP = 1, 2, 3
# JSO_pd_term.
TERM_NONE, TERM_X, TERM_THETA_DOT, TERM_ABORTED, TERM_TRIP, TERM_SPEED = 0, 1, 2, 3, 4, 5
TERM_NAMES = ("none", "x limit", "theta_dot limit", "aborted", "trip", "speed limit")
TERMINAL_CODES = (TERM_X, TERM_THETA_DOT, TERM_SPEED)
# Buttons (section 4).
BUTTON_ZERO_X, BUTTON_ZERO_THETA, BUTTON_START, BUTTON_ABORT = 1, 2, 9, 10
BUTTON_NN_BEGIN, BUTTON_NN_FINISH = 11, 12
# RL-Explore.
EXPLORE_GAUSSIAN, EXPLORE_SONG_FIRST, EXPLORE_SONG_LOADED = 0, 4, 1000
NN_TARGET_PENDULUM = 4
MAX_SEED = 16_777_215  # sent as float32
PLATFORM_IDLE, PLATFORM_RUNNING, PLATFORM_CONTROL, PLATFORM_ERROR = "idle", "running", "control", "error"


class BenchError(RuntimeError):
    """The bench did not do what the procedure needs."""


class EpisodeInvalid(BenchError):
    """The recorded episode fails a consistency check; it is not used for learning."""


class EpisodeTripped(BenchError):
    """The platform tripped (error state) during an episode."""


def profile_document(name="pendulum-training"):
    """ultrazohm_cli profile that maps the 40 contract channels at acquisition start."""
    return {
        "schema_version": 1,
        "name": name,
        "sample_period_us": 1e6 / SAMPLE_RATE_HZ,
        "initial_channels": {str(slot): observable for slot, observable in CHANNELS.items()},
    }


def load_pt1_module(name):
    """Import a script module of applications/pt1 (block_transfer, music.convert_music)."""
    import importlib.util
    import sys

    path = PT1_DIR / (name.replace(".", "/") + ".py")
    key = f"_pt1_{name.replace('.', '_')}"
    if key in sys.modules:
        return sys.modules[key]
    spec = importlib.util.spec_from_file_location(key, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[key] = module
    spec.loader.exec_module(module)
    return module


# --------------------------------------------------------------------------------------------
# Actor payload (firmware layout: per layer W[in, out] row-major, then b)
# --------------------------------------------------------------------------------------------


def layers_payload(layers):
    values = []
    for weights, bias in layers:
        values.append(np.asarray(weights, dtype="<f4").reshape(-1))
        values.append(np.asarray(bias, dtype="<f4").reshape(-1))
    flat = np.concatenate(values)
    if not np.isfinite(flat).all():
        raise ValueError("actor parameters must be finite")
    return flat.tobytes()


def payload_layers(payload, sizes):
    """Inverse of layers_payload for the layer sizes [6, 64, 64, 1]."""
    flat = np.frombuffer(payload, dtype="<f4")
    expected = sum(a * b + b for a, b in zip(sizes[:-1], sizes[1:]))
    if flat.size != expected:
        raise ValueError(f"payload has {flat.size} floats, the actor needs {expected}")
    layers, offset = [], 0
    for inputs, outputs in zip(sizes[:-1], sizes[1:]):
        w = flat[offset:offset + inputs * outputs].reshape(inputs, outputs)
        offset += inputs * outputs
        b = flat[offset:offset + outputs]
        offset += outputs
        layers.append((w.copy(), b.copy()))
    return layers


def actor_forward(layers, obs):
    """Reference forward pass of the firmware actor (ReLU hidden, tanh output), float32."""
    h = np.asarray(obs, dtype=np.float32)
    for index, (w, b) in enumerate(layers):
        h = h @ w + b
        h = np.tanh(h) if index == len(layers) - 1 else np.maximum(h, 0.0)
    return h


# --------------------------------------------------------------------------------------------
# Episode validation and transitions (pure)
# --------------------------------------------------------------------------------------------


@dataclass
class Episode:
    obs: np.ndarray            # (N, 6) observation of step k
    action: np.ndarray         # (N, 1) applied action (after noise, clipped)
    actor: np.ndarray          # (N, 1) actor output before noise
    reward: np.ndarray         # (N,)
    next_obs: np.ndarray       # (N, 6)
    done: np.ndarray           # (N,) 1.0 on a terminal transition (bootstrap cut)
    termination: int           # JSO_pd_term of the end of the episode
    state: np.ndarray          # (N + 1, 4) x, x_dot, theta, theta_dot at the step starts and the end
    info: dict = field(default_factory=dict)

    @property
    def steps(self):
        return int(self.obs.shape[0])

    @property
    def terminated(self):
        return self.termination in TERMINAL_CODES


def _column(rows, name):
    return np.asarray(rows[name].to_numpy() if hasattr(rows[name], "to_numpy") else rows[name],
                      dtype=np.float64)


def check_isr_counter(isr):
    """The 16-bit ISR counter increments by one in every logged row."""
    isr = np.asarray(np.rint(isr), dtype=np.int64)
    if isr.size < 2:
        return
    gaps = np.flatnonzero((np.diff(isr) % 65536) != 1)
    if gaps.size:
        first = int(gaps[0])
        raise EpisodeInvalid(
            f"ISR counter gap at row {first}: {int(isr[first])} -> {int(isr[first + 1])} "
            f"({gaps.size} gaps): JavaScope rows were lost")


def episode_from_rows(rows, P, *, sigma=None, train=True, steps_per_agent=None, strict_rows=True,
                      obs_atol=2e-3):
    """Validate the rows of one episode and build its transitions.

    rows: all logged rows from before the start of RUN until at least one row after its end
    (polars DataFrame or dict of arrays with the contract channel names). Raises EpisodeInvalid.
    """
    from . import obs as obs_module
    from . import reward as reward_module

    steps_per_agent = steps_per_agent or int(P["timing"]["isr_per_agent_step"])
    sample = np.asarray(np.rint(_column(rows, SAMPLE)), dtype=np.int64)
    check_isr_counter(_column(rows, ISR))
    running = np.flatnonzero(sample > 0)
    if running.size == 0:
        raise EpisodeInvalid("no RUN rows (JSO_pd_sample > 0) in the recording range")
    first = int(running[0])
    # the first contiguous RUN block is this episode (later rows may belong to the next one)
    breaks = np.flatnonzero(np.diff(running) != 1)
    last = int(running[breaks[0]]) if breaks.size else int(running[-1])
    if last + 1 >= sample.size:
        raise EpisodeInvalid("the recording ends before the row after the episode")
    starts = first + np.flatnonzero(np.diff(sample[first:last + 1], prepend=-1) != 0)
    values = sample[starts]
    n = values.size
    if not np.array_equal(values, np.arange(1, n + 1)):
        raise EpisodeInvalid(f"JSO_pd_sample is not 1..{n} contiguous: {values[:10]} ...")
    counts = np.diff(np.append(starts, last + 1))
    termination = int(round(_column(rows, TERM)[last + 1]))
    if strict_rows:
        bad = np.flatnonzero(counts[:-1] != steps_per_agent)
        if bad.size:
            raise EpisodeInvalid(f"agent step {int(bad[0]) + 1} lasted {int(counts[bad[0]])} ISRs, "
                                 f"not {steps_per_agent}")
        if counts[-1] > steps_per_agent or (counts[-1] != steps_per_agent and termination == TERM_NONE):
            raise EpisodeInvalid(f"last agent step lasted {int(counts[-1])} ISRs")
    seq_end = int(round(_column(rows, SEQ)[last + 1]))
    if seq_end not in (SEQ_DONE, SEQ_TERMINATED, SEQ_ABORTED, SEQ_RESET):
        raise EpisodeInvalid(f"sequencer state after the episode is {seq_end}")
    if termination == TERM_TRIP:
        raise EpisodeTripped("the platform tripped during the episode")
    if termination == TERM_ABORTED or seq_end == SEQ_ABORTED:
        raise EpisodeInvalid("the episode was aborted")

    obs = np.stack([_column(rows, name)[starts] for name in OBS], axis=1)
    action = _column(rows, ACTION)[starts][:, None]
    actor = _column(rows, ACTOR)[starts][:, None]
    noise = _column(rows, NOISE)[starts][:, None]
    logged_sigma = _column(rows, SIGMA)[starts]
    state_rows = np.append(starts, last + 1)
    state = np.stack([_column(rows, name)[state_rows] for name in (X, X_DOT, THETA, THETA_DOT)], axis=1)

    if not np.all(np.isfinite(obs)) or not np.all(np.isfinite(action)):
        raise EpisodeInvalid("non-finite observation or action")
    if np.any(np.abs(action) > 1.0 + 1e-6):
        raise EpisodeInvalid("action outside [-1, 1]")
    if not np.allclose(action, np.clip(actor + noise, -1.0, 1.0), atol=1e-5):
        raise EpisodeInvalid("applied action != clip(actor + noise)")
    if sigma is not None:
        expected = float(sigma) if train else 0.0
        if not np.allclose(logged_sigma, np.float32(expected), rtol=1e-6, atol=1e-7):
            raise EpisodeInvalid(f"logged sigma {logged_sigma[0]} != commanded {expected}")
        if not train and np.any(noise != 0.0):
            raise EpisodeInvalid("noise in an evaluation episode")
    # The logged observation must be the contract formula of the logged state.
    previous = np.vstack([np.zeros((1, 1)), action[:-1]])
    recomputed = np.stack([obs_module.observe(*state[k], previous[k, 0], P) for k in range(n)])
    error = np.abs(recomputed - obs)
    if np.any(error > obs_atol):
        k, i = np.unravel_index(int(np.argmax(error)), error.shape)
        raise EpisodeInvalid(f"logged obs{i} of step {k + 1} = {obs[k, i]:.5f}, "
                             f"state gives {recomputed[k, i]:.5f}")
    next_obs = np.empty_like(obs)
    next_obs[:-1] = obs[1:]
    next_obs[-1] = obs_module.observe(*state[-1], action[-1, 0], P)
    done = np.zeros(n)
    if termination in TERMINAL_CODES:
        done[-1] = 1.0
    rewards = transition_rewards(reward_module, obs, action, next_obs, done, P)
    return Episode(obs=obs.astype(np.float32), action=action.astype(np.float32),
                   actor=actor.astype(np.float32), reward=rewards.astype(np.float32),
                   next_obs=next_obs.astype(np.float32), done=done.astype(np.float32),
                   termination=termination, state=state,
                   info={"first_row": first, "last_row": last, "isr_rows": int(last - first + 1)})


def transition_rewards(reward_module, obs, action, next_obs, done, P):
    """Rewards from reward.py; the firmware's termination code decides the terminal penalty."""
    fn = getattr(reward_module, "reward_np", None) or reward_module.reward
    try:
        result = fn(obs, action, next_obs, P)
    except TypeError:
        result = fn(obs, action, next_obs)
    if isinstance(result, tuple):  # (reward, terminal) variant
        result = result[0]
    r = np.asarray(result, dtype=np.float64).reshape(-1)
    # reward.py adds the terminal penalty when it detects the limit itself; make the firmware's
    # verdict authoritative so that host and firmware never disagree about done.
    penalty = float(P["episode"]["terminal_penalty"])
    host_terminal = np.asarray(terminal_mask(reward_module, next_obs, P), dtype=bool)
    r = r - penalty * host_terminal + penalty * (done > 0)
    return r


def terminal_mask(reward_module, next_obs, P):
    fn = getattr(reward_module, "terminal_np", None) or getattr(reward_module, "terminal", None)
    if fn is None:
        return np.zeros(next_obs.shape[0], dtype=bool)
    try:
        return np.asarray(fn(next_obs, P), dtype=bool).reshape(-1)
    except TypeError:
        return np.asarray(fn(next_obs), dtype=bool).reshape(-1)


def episode_metrics(episode, P):
    """Success metrics of one episode (also used for evaluation)."""
    theta = episode.state[1:, 2]
    x = episode.state[1:, 0]
    tail = max(1, int(round(2.0 * P["timing"]["agent_hz"])))
    upright = (np.cos(theta) > math.cos(0.2)) & (np.abs(x) < 0.05)
    last = upright[-tail:] if episode.steps >= tail else upright
    first_up = int(np.argmax(np.cos(theta) > math.cos(0.2))) if np.any(np.cos(theta) > math.cos(0.2)) else -1
    return {
        "return": float(episode.reward.sum()),
        "steps": episode.steps,
        "terminated": bool(episode.terminated),
        "termination": TERM_NAMES[episode.termination] if 0 <= episode.termination < len(TERM_NAMES) else episode.termination,
        "upright_fraction_last_2s": float(last.mean()),
        "swing_up_time_s": first_up / P["timing"]["agent_hz"] if first_up >= 0 else None,
        "max_abs_x": float(np.max(np.abs(episode.state[:, 0]))),
        "success": bool(not episode.terminated and episode.steps >= tail and last.mean() >= 0.9),
    }


# --------------------------------------------------------------------------------------------
# Bench
# --------------------------------------------------------------------------------------------


@contextlib.contextmanager
def continuous_recording(uz, timeout=20.0):
    """One recording for the whole session (as applications/pt1/train_pt1_live.py)."""
    uz.start_logging()
    try:
        number = max(r["recording"] for r in uz.recordings() if r["stream"] == "fast")
        deadline = time.monotonic() + timeout
        while True:
            try:
                info = uz.data_info(recording=number)
                if info.get("stop") is not None:
                    break
            except RuntimeError as error:
                if "initializing" not in str(error):
                    raise
            if time.monotonic() > deadline:
                raise BenchError("continuous recording did not start")
            time.sleep(0.05)
        yield number
    finally:
        try:
            uz.stop()
        finally:
            uz.stop_logging()


class Bench:
    """Bench procedures on the running pendulum firmware."""

    def __init__(self, uz, recording, P=None, *, device="192.168.1.233:1000", transfer_factory=None,
                 allow_field_upload=True, settle_timeout=60.0, poll=0.02, block_port=None, log=print):
        self.uz = uz
        self.recording = recording
        self.P = P or params_module.load()
        self.device = device
        self.block_port = block_port
        self.transfer_factory = transfer_factory
        self.allow_field_upload = allow_field_upload
        self.settle_timeout = settle_timeout
        self.poll = poll
        self.log = log
        self.sizes = list(self.P["network"]["actor_layers"])
        self.last_read = None

    # ---- low level -------------------------------------------------------------------------

    def status(self):
        status = self.uz.status()
        state = status.get("state", {})
        if state.get("connected") is False:
            raise BenchError("device disconnected")
        fast = status.get("logging", {}).get("fast", {})
        if fast.get("phase") not in (None, "recording"):
            raise BenchError(f"continuous recording interrupted: {fast}")
        return status

    def platform(self):
        return self.status()["state"].get("platform_state")

    def latest(self):
        return self.uz.tail(1, recording=self.recording).row(0, named=True)

    def position(self):
        return int(self.uz.data_info(recording=self.recording)["stop"])

    def read(self, start, stop):
        data = self.uz.read_range(start, stop, recording=self.recording)
        if data.height != stop - start:
            raise BenchError(f"incomplete recording range {start}..{stop}: {data.height} rows")
        return data

    def wait_for(self, check, description, timeout=5.0):
        deadline = time.monotonic() + timeout
        while True:
            row = self.latest()
            if self.platform() == PLATFORM_ERROR:
                raise EpisodeTripped(f"platform in error state while waiting for {description}")
            if check(row):
                return row
            if time.monotonic() >= deadline:
                raise BenchError(f"timed out waiting for {description} (mode {int(row[MODE])}, "
                                 f"seq {SEQ_NAMES[int(row[SEQ])] if 0 <= int(row[SEQ]) < 7 else row[SEQ]})")
            time.sleep(self.poll)

    def wait_platform(self, state, timeout=3.0):
        deadline = time.monotonic() + timeout
        while self.platform() != state:
            if time.monotonic() > deadline:
                raise BenchError(f"platform did not reach {state}: {self.platform()}")
            time.sleep(self.poll)

    # ---- platform --------------------------------------------------------------------------

    def arm(self, attempts=3):
        """Idle/running -> control. After an error the platform is stopped first."""
        state = self.platform()
        if state == PLATFORM_CONTROL:
            return
        if state == PLATFORM_ERROR:
            raise EpisodeTripped("platform is in the error state; check the bench and press Stop "
                                 "(bench.recover()) before arming again")
        if state != PLATFORM_IDLE and state != PLATFORM_RUNNING:
            self.uz.stop()
            self.wait_platform(PLATFORM_IDLE)
        for send, target in ((self.uz.enable_system, PLATFORM_RUNNING),
                             (self.uz.enable_control, PLATFORM_CONTROL)):
            if self.platform() in (target, PLATFORM_CONTROL):
                continue
            for attempt in range(attempts):
                send()
                try:
                    self.wait_platform(target, 1.5)
                    break
                except BenchError:
                    if attempt == attempts - 1:
                        raise

    def recover(self, operator_timeout=300.0):
        """Leave the error state (Stop) and wait for idle.

        After a hard-limit trip the cart stands beyond x_hard, where powering up trips again at
        once: wait (operator_timeout) until it is pushed back inside the limits."""
        self.uz.stop()
        self.wait_platform(PLATFORM_IDLE, 5.0)
        limit = float(self.P["limits"]["x_hard_m"]) - 0.02
        deadline = time.monotonic() + operator_timeout
        x = float(self.latest()[X])
        if abs(x) > limit:
            self.log(f"cart at x = {x:+.3f} m, beyond the hard limit: push it back towards the middle "
                     f"(waiting up to {operator_timeout:.0f} s)")
        while abs(x) > limit:
            if time.monotonic() > deadline:
                raise BenchError(f"cart still at x = {x:+.3f} m beyond the hard limit; push it back and restart")
            time.sleep(max(self.poll, 0.1))
            x = float(self.latest()[X])

    def disarm(self):
        self.uz.stop()
        with contextlib.suppress(BenchError):
            self.wait_platform(PLATFORM_IDLE)

    def set_mode(self, mode, timeout=3.0):
        self.uz.set_variable("PD-Mode", float(mode))
        return self.wait_for(lambda row: int(round(row[MODE])) == int(mode),
                             f"PD-Mode {MODE_NAMES.get(mode, mode)}", timeout)

    def set_fields(self, **values):
        """Send fields by contract name: set_fields(**{"PD-x-Ref": 0.0})."""
        for name, value in values.items():
            self.uz.set_variable(name, float(value))

    def button(self, number):
        self.uz.button(number)

    # ---- uploads ---------------------------------------------------------------------------

    def _transfer(self):
        if self.transfer_factory is not None:
            return self.transfer_factory()
        block = load_pt1_module("block_transfer")
        return block.BlockTransfer(block.host_of(self.device), self.block_port or block.PORT)

    def upload_actor(self, layers):
        """Upload the actor [(W[in,out], b)] by block transfer, fallback: NN send fields."""
        sizes = [np.asarray(layers[0][0]).shape[0]] + [np.asarray(b).shape[-1] for _, b in layers]
        if sizes != self.sizes:
            raise ValueError(f"actor layers {sizes} do not match the firmware actor {self.sizes}")
        payload = layers_payload(layers)
        target = int(self.P["block_transfer"]["actor_target"])
        try:
            with contextlib.closing(self._transfer()) as transfer:
                return transfer.send(target, payload)
        except Exception as error:
            if not self.allow_field_upload:
                raise
            self.log(f"block transfer failed ({error}); uploading through the NN send fields")
            return self.upload_actor_fields(layers)

    def upload_actor_fields(self, layers, command_interval=0.002, timeout=10.0):
        """Slow path (send fields 21..25, buttons 11/12) as on the RL branch, NN-Target 4."""
        total = sum(np.asarray(w).size + np.asarray(b).size for w, b in layers)
        started = time.perf_counter()
        self.uz.set_variable("NN-Target", float(NN_TARGET_PENDULUM))
        time.sleep(0.05)
        self.uz.button(BUTTON_NN_BEGIN)
        self.wait_for(lambda r: int(r["JSO_nn_update_active"]) == 1 and int(r["JSO_nn_update_received"]) == 0,
                      "NN upload begin", timeout)
        sent = 0
        for layer_index, (w, b) in enumerate(layers):
            for kind, values in ((0, np.asarray(w, dtype=np.float32).reshape(-1)),
                                 (1, np.asarray(b, dtype=np.float32).reshape(-1))):
                for index, value in enumerate(values):
                    for name, field_value in (("NN-Layer", layer_index), ("NN-Type", kind),
                                              ("NN-Index", index), ("NN-Value", float(value))):
                        self.uz.set_variable(name, float(field_value))
                        if command_interval:
                            time.sleep(command_interval)
                    sent += 1
                    if sent % 32 == 0 or sent == total:
                        self.wait_for(lambda r, s=sent: int(r["JSO_nn_update_received"]) >= s
                                      and int(r["JSO_nn_update_error"]) == 0,
                                      f"NN upload receipt {sent}/{total}", timeout)
        self.uz.button(BUTTON_NN_FINISH)
        self.wait_for(lambda r: int(r["JSO_nn_update_active"]) == 0
                      and int(r["JSO_nn_update_received"]) == total, "NN upload finish", timeout)
        return time.perf_counter() - started

    def upload_song(self, pcm):
        """Load a song (int16 frames, 10 kHz, 1 or 2 channels) as RL-Explore 1000."""
        block = load_pt1_module("block_transfer")
        payload = block.song_payload(np.asarray(pcm, dtype=np.int16))
        target = int(self.P["block_transfer"]["song_target"])
        with contextlib.closing(self._transfer()) as transfer:
            return transfer.send(target, payload)

    # ---- episodes --------------------------------------------------------------------------

    def configure_exploration(self, sigma, explore=EXPLORE_GAUSSIAN, seed=None, steps=None):
        fields = {"DDPG-Noise": float(sigma), "RL-Explore": float(explore)}
        if seed is not None:
            fields["RL-Seed"] = float(int(seed) % MAX_SEED + 1)
        if steps is not None:
            fields["PD-Episode-Steps"] = float(steps)
        self.set_fields(**fields)

    def prepare_rl(self, iq_max=None):
        """RL mode, armed (control state)."""
        if iq_max is not None:
            self.set_fields(**{"PD-Iq-Max": iq_max})
        row = self.latest()
        if int(round(row[MODE])) != MODE_RL:
            if int(round(row[SEQ])) not in (SEQ_IDLE, SEQ_DONE, SEQ_TERMINATED, SEQ_ABORTED):
                raise BenchError("an episode is running; abort it before changing the mode")
            self.set_mode(MODE_RL)
        self.arm()

    def run_episode(self, train=True, sigma=0.0, steps=None, timeout=None):
        """Start one episode (PD-Run 1/2), read its rows, validate, return an Episode."""
        start = self.position()
        self.uz.set_variable("PD-Run", float(RUN_TRAIN if train else RUN_EVAL))
        return self.collect_episode(start, train=train, sigma=sigma, steps=steps, timeout=timeout)

    def start_deploy_loop(self):
        """PD-Run 3: evaluation episodes back to back until abort(); read them with collect_episode."""
        start = self.position()
        self.uz.set_variable("PD-Run", float(RUN_DEPLOY_LOOP))
        return start

    def collect_episode(self, start, train=True, sigma=0.0, steps=None, timeout=None):
        """Read from recording position `start` until the next episode has ended; validate it.

        episode.info["next_start"] is the position right after the episode (start of the next
        one in the deploy loop)."""
        import polars as pl

        steps = int(steps or self.P["episode"]["steps"])
        timeout = timeout or (self.settle_timeout + steps / self.P["timing"]["agent_hz"] + 10.0)
        position = start
        frames, run_seen = [], None
        tripped = False
        deadline = time.monotonic() + timeout
        while True:
            if self.platform() == PLATFORM_ERROR:
                if run_seen is None:
                    raise EpisodeTripped("platform tripped during the episode")
                # The trip may come after the episode ended (e.g. the cart coasting past the hard
                # limit after an x-limit termination): read the rest and keep a complete episode.
                tripped = True
                end = self.position()
                while position < end:
                    stop = min(end, position + READ_CHUNK)
                    frames.append(self.read(position, stop))
                    position = stop
                break
            stop = min(self.position(), position + READ_CHUNK)
            if stop > position:
                read_started = time.perf_counter()
                data = self.read(position, stop)
                self.last_read = (time.perf_counter() - read_started, data.height)
                position = stop
                frames.append(data)
                sample = data[SAMPLE].to_numpy()
                if run_seen is None and np.any(sample > 0):
                    run_seen = len(frames) - 1
                if run_seen is not None:
                    tail = np.concatenate([f[SAMPLE].to_numpy() for f in frames[run_seen:]])
                    running = np.flatnonzero(tail > 0)
                    if running.size and (np.any(np.diff(running) != 1) or running[-1] + 1 < tail.size):
                        break
                elif len(frames) > 4:  # bounded memory while resetting / settling
                    start += sum(f.height for f in frames[:-2])
                    frames = frames[-2:]
            if time.monotonic() > deadline:
                raise BenchError(f"episode did not {'end' if run_seen is not None else 'start'} within "
                                 f"{timeout:.0f} s (seq {SEQ_NAMES[int(self.latest()[SEQ]) % 7]})")
            time.sleep(self.poll)
        rows = pl.concat(frames)
        if tripped:
            try:
                episode = episode_from_rows(rows, self.P, sigma=sigma, train=train)
            except EpisodeInvalid as error:
                raise EpisodeTripped(f"platform tripped during the episode ({error})") from error
            episode.info["tripped_after"] = True
        else:
            episode = episode_from_rows(rows, self.P, sigma=sigma, train=train)
        episode.info.update({"recording": self.recording, "start": start, "stop": position,
                             "next_start": start + episode.info["last_row"] + 1})
        return episode

    def abort(self):
        self.uz.button(BUTTON_ABORT)


# --------------------------------------------------------------------------------------------
# Session: acquisition service + client (real bench) or FakeUZ
# --------------------------------------------------------------------------------------------


def add_session_arguments(parser):
    """CLI options shared by train_uz.py and bringup.py."""
    parser.add_argument("--device", default="192.168.1.233:1000", help="UltraZohm JavaScope address")
    parser.add_argument("--endpoint", default="127.0.0.1:19740", help="ultrazohm_cli acquisition service")
    parser.add_argument("--fake", action="store_true",
                        help="run against the simulated firmware (pendulum.fake_uz) instead of the board")
    parser.add_argument("--fake-live", action="store_true",
                        help="real-time fake UltraZohm (pendulum.fake_device) behind the real ultrazohm_cli "
                             "acquisition: same path as the board, works with --viewer, MuJoCo in the browser")
    parser.add_argument("--fake-randomize", action="store_true",
                        help="--fake / --fake-live: sample the plant parameters (domain randomisation) instead of nominal")
    parser.add_argument("--fake-port", type=int, default=11000, help="--fake-live: JavaScope port of the fake")
    parser.add_argument("--block-port", type=int, default=None,
                        help="block transfer port (board: 1001; --fake-live: 11002)")
    parser.add_argument("--http-port", type=int, default=8080, help="--fake-live: MuJoCo Studio port")
    parser.add_argument("--no-mujoco", action="store_true", help="--fake-live: no MuJoCo browser viewer")
    parser.add_argument("--fake-speed", type=float, default=1.0,
                        help="--fake-live: simulation speed relative to real time")
    parser.add_argument("--flash", action="store_true",
                        help="build and program the board first (python -m ultrazohm_cli flash)")
    parser.add_argument("--xsct", default=None, help="xsct executable for --flash")
    parser.add_argument("--params", type=Path, default=None, help="pendulum_params.json (default: the repo's)")
    parser.add_argument("--seed", type=int, default=0)


@contextlib.contextmanager
def session(args, P, output, *, name="pendulum", log=print):
    """Yield (bench, uz): continuous recording of the 40 contract channels on the board or the fake."""
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    if args.fake:
        from . import fake_uz, plant

        pp = (plant.PlantParams.sample(P, np.random.default_rng(args.seed)) if args.fake_randomize
              else plant.PlantParams.nominal(P))
        uz = fake_uz.FakeUZ(P, plant_params=pp, seed=args.seed)
        with continuous_recording(uz) as number:
            yield Bench(uz, number, P, device="fake", transfer_factory=uz.transfer, poll=0.0, log=log), uz
        return
    import json
    import subprocess
    import sys
    from contextlib import closing

    from ultrazohm_cli import Acquisition, Client

    if getattr(args, "fake_live", False):
        if args.flash:
            raise BenchError("--flash and --fake-live exclude each other")
        with fake_device_process(args, output, log) as (device, block_port):
            args.device = device
            args.block_port = block_port
            with session(_without_fake_live(args), P, output, name=name, log=log) as result:
                yield result
        return

    profile = output / "profile.json"
    profile.write_text(json.dumps(profile_document(name), indent=2))
    acquisition = {"repo": str(ROOT), "endpoint": args.endpoint, "profile": str(profile),
                   "output": str(output / "acquisition")}
    if args.flash:
        acquisition["xsct"] = args.xsct
    else:
        acquisition["device"] = args.device
    with Acquisition(**acquisition), closing(Client(args.endpoint)) as uz:
        if args.flash:
            log("Building and programming the UltraZohm (ultrazohm_cli flash) ...")
            subprocess.run([sys.executable, "-m", "ultrazohm_cli", "--endpoint", args.endpoint, "flash",
                            "--device", args.device], check=True, cwd=ROOT)
        # The profile maps the channels at start; assign them again in case the service kept an
        # older selection (set_observable is idempotent).
        for slot, observable in CHANNELS.items():
            try:
                uz.set_observable(observable, slot)
            except RuntimeError as error:
                raise BenchError(f"firmware has no observable {observable} for slot {slot} ({error}); "
                                 "is the pendulum firmware with 40 JavaScope channels on the board?") from error
        with continuous_recording(uz) as number:
            yield Bench(uz, number, P, device=args.device, block_port=getattr(args, "block_port", None), log=log), uz


def _without_fake_live(args):
    import argparse

    values = dict(vars(args))
    values["fake_live"] = False
    return argparse.Namespace(**values)


@contextlib.contextmanager
def fake_device_process(args, output, log=print, timeout=60.0):
    """Start ``python -m applications.pendulum.pendulum.fake_device`` and yield (device address, block port)."""
    import json
    import subprocess
    import sys

    output = Path(output)
    ready = output / "fake_device.ready"
    ready.unlink(missing_ok=True)
    block_port = args.block_port or 11002
    command = [sys.executable, "-u", "-m", "applications.pendulum.pendulum.fake_device", "--port", str(args.fake_port),
               "--block-port", str(block_port), "--seed", str(args.seed), "--ready-file", str(ready),
               "--speed", str(getattr(args, "fake_speed", 1.0))]
    if getattr(args, "no_mujoco", False):
        command.append("--no-mujoco")
    else:
        command += ["--http-port", str(args.http_port)]
    if getattr(args, "fake_randomize", False):
        command.append("--randomize")
    if getattr(args, "params", None):
        command += ["--params", str(args.params)]
    log_path = output / "fake_device.log"
    with log_path.open("w", encoding="utf-8") as handle:
        process = subprocess.Popen(command, cwd=ROOT, stdout=handle, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + timeout
            while not ready.exists():
                if process.poll() is not None:
                    raise BenchError(f"fake UltraZohm exited ({process.returncode}); see {log_path}")
                if time.monotonic() > deadline:
                    raise BenchError(f"fake UltraZohm did not start within {timeout:.0f} s; see {log_path}")
                time.sleep(0.1)
            ports = json.loads(ready.read_text())
            log(f"fake UltraZohm: JavaScope 127.0.0.1:{ports['port']}, block transfer :{ports['block_port']}"
                + ("" if getattr(args, "no_mujoco", False) else f", MuJoCo http://localhost:{args.http_port}")
                + f" (log {log_path})")
            yield f"127.0.0.1:{ports['port']}", int(ports["block_port"])
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            ready.unlink(missing_ok=True)


def samples_since(bench, position):
    """Recorded seconds since a recording position (simulated time for the fake)."""
    return (bench.position() - position) / SAMPLE_RATE_HZ


__all__ = [name for name in dir() if not name.startswith("_")]
