"""Hardware-in-the-loop stand-in for the pendulum firmware and the ultrazohm_cli Client.

``FakeUZ`` implements the subset of ``ultrazohm_cli.Client`` that ``uz_bench.Bench`` uses
(start/stop_logging, recordings, data_info, read_range, tail, status, stop, enable_system,
enable_control, set_variable, set_observable, button, close) and emulates the firmware of
CONTRACT.md sections 4-7 on top of ``plant.CpuPlant``:

* platform state machine idle -> running -> control, Stop, error on trips
* PD-Mode 0..7 incl. bring-up behaviour (scripted "operator" motion in the check modes,
  offset estimation, auto-home), CATCH, the RL sequencer RESET -> SETTLE -> RUN -> DONE/TERMINATED
* actor upload by block transfer (target 4) or NN send fields, songs (target 16)
* exploration: gaussian (seeded by RL-Seed), baked songs (synthetic), loaded song; the song player
  advances every ISR and the agent takes the current frame every 100th ISR
* 40 JavaScope channels, one row per ISR (10 kHz), 16-bit ISR counter
* fault injection: lost rows (ISR gaps) and trips in chosen episodes

Time is simulated: every ``data_info``/``tail`` call advances the firmware by ``rows_per_poll``
ISRs, so the host procedures run unchanged and as fast as the plant simulation allows.
``fake_device.FakeDevice`` instead runs it in real time behind the JavaScope and block-transfer
TCP protocols (``firmware_catch=True``, ``isr_physics=True``, ``fast_reset=False``).

    fake = FakeUZ()
    bench = Bench(fake, recording=1, transfer_factory=fake.transfer)
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field

import numpy as np

from . import obs as obs_module
from . import params as params_module
from . import plant as plant_module
from . import reward as reward_mod
from . import uz_bench as ub

NAMES = [ub.CHANNELS[slot] for slot in sorted(ub.CHANNELS)]
COL = {name: index for index, name in enumerate(NAMES)}

DEFAULT_FIELDS = {
    "PD-Mode": 0.0, "PD-x-Ref": 0.0, "PD-n-Ref": 0.0, "PD-Iq-Max": 4.0, "PD-Kp-Pos": 2000.0,
    "PD-K-Angle": 400.0, "PD-Offset": 0.0, "PD-Home-Iq": 1.0,
    "NN-Layer": 0.0, "NN-Type": 0.0, "NN-Index": 0.0, "NN-Value": 0.0, "NN-Target": 0.0,
    "DDPG-Noise": 0.0, "PD-Run": 0.0, "RL-Seed": 1.0, "PD-Episode-Steps": 800.0, "RL-Explore": 0.0,
    "RL-Song-Time": 0.0,
}


# Catch controller of the firmware (uz_pendulum_params.h / uz_pendulum_control.c).
CATCH_KP_POS = 4.0     # (m/s)/m
CATCH_V_MAX = 0.4      # m/s
CATCH_KP_V = 8.0       # A/(m/s)
CATCH_KI_V = 40.0      # A/m
CATCH_K_ANGLE = 0.3    # m/s per unit sin(theta)
SETTLE_TIME_S = 0.5
RESET_TIMEOUT_S = 60.0


@dataclass
class Faults:
    """Fault injection; episodes are counted from 1 (JSO_pd_episode)."""
    gap_episodes: set = field(default_factory=set)      # drop rows in the middle of these episodes
    trip_episodes: dict = field(default_factory=dict)   # episode -> agent step of the trip


class FakeBlockTransfer:
    def __init__(self, fake):
        self.fake = fake

    def send(self, target, payload):
        self.fake.receive_block(int(target), bytes(payload))
        return 0.001

    def close(self):
        pass


class FakeUZ:
    def __init__(self, P=None, *, plant_params=None, seed=0, fast_reset=True, isr_physics=False,
                 rows_per_poll=5_000, faults=None, theta_offset_true=0.42, firmware_catch=False):
        self.P = P or params_module.load()
        self.rng_plant = np.random.default_rng(seed)
        pp = plant_params or plant_module.PlantParams.nominal(self.P)
        self.plant = plant_module.CpuPlant(self.P, pp)
        self.plant.reset(x=0.0, theta=math.pi, x_dot=0.0, theta_dot=0.0)
        self.fast_reset = fast_reset
        self.isr_physics = isr_physics
        # firmware_catch: position P + angle damping -> velocity PI at 1 kHz (needs isr_physics),
        # as uz_pendulum_catch_step; otherwise a PD at the agent rate.
        self.firmware_catch = bool(firmware_catch)
        self.catch_integral = 0.0
        self.catch_active = False
        self.reset_time = 0.0
        self.pending = False
        self.post_steps = 0
        self.operator_log = []  # firmware_catch: what the emulated operator did (fake_device logs it)
        self.rows_per_poll = int(rows_per_poll)
        self.faults = faults or Faults()
        self.theta_offset_true = theta_offset_true
        self.isr_per_step = int(self.P["timing"]["isr_per_agent_step"])
        self.agent_hz = float(self.P["timing"]["agent_hz"])
        self.sizes = list(self.P["network"]["actor_layers"])
        self.layers = [(np.zeros((a, b), np.float32), np.zeros(b, np.float32))
                       for a, b in zip(self.sizes[:-1], self.sizes[1:])]
        self.fields = dict(DEFAULT_FIELDS)
        self.fields["PD-Episode-Steps"] = float(self.P["episode"]["steps"])
        self.fields["PD-Iq-Max"] = float(self.P["limits"]["iq_rl_max_A"])
        self.platform = ub.PLATFORM_IDLE
        self.mode = ub.MODE_IDLE
        self.seq = ub.SEQ_IDLE
        self.term = ub.TERM_NONE
        self.run_kind = 0
        self.pending_run = 0
        self.sample = 0
        self.episode = 0
        self.a_prev = 0.0
        self.step_values = {"actor": 0.0, "noise": 0.0, "action": 0.0, "sigma": 0.0, "obs": np.zeros(6)}
        self.iq_ref = 0.0
        self.n_ref = 0.0
        self.x_zero = 0.0
        self.theta_zero = 0.0
        self.theta_offset = 0.0
        self.mode_time = 0.0
        self.settle_time = 0.0
        self.isr = 0
        self.logging = False
        self.recording_number = 0
        self.chunks = []
        self.total = 0
        self.noise_rng = np.random.default_rng(1)
        self.song_loaded = None
        self.baked_songs = [self._synthetic_song(seconds=4.0, base=0.7), self._synthetic_song(seconds=6.0, base=1.9)]
        self.song_pos = 0
        self.nn_upload = {"active": 0, "received": 0, "error": 0, "target": 0, "expected": 0}
        self.nn_buffer = None
        self.blocks = []
        self.closed = False

    # ---- helpers ---------------------------------------------------------------------------

    @staticmethod
    def _synthetic_song(seconds, base):
        t = np.arange(int(seconds * 10_000)) / 10_000.0
        direct = 0.6 * np.sin(2 * np.pi * base * t) + 0.3 * np.sin(2 * np.pi * 3.1 * base * t + 1.0)
        quad = 0.6 * np.cos(2 * np.pi * base * t) + 0.3 * np.cos(2 * np.pi * 3.1 * base * t + 1.0)
        return np.stack([direct, quad], axis=1).clip(-1, 1).__mul__(32767).astype(np.int16)

    def transfer(self):
        return FakeBlockTransfer(self)

    def measured(self):
        x, x_dot, theta, theta_dot = self.plant.state()
        theta_m = math.remainder(theta - self.theta_zero, 2 * math.pi)
        return x - self.x_zero, x_dot, theta_m, theta_dot

    # ---- Client API ------------------------------------------------------------------------

    def close(self):
        self.closed = True

    def start_logging(self, stream="fast"):
        self.logging = True
        self.recording_number += 1
        return {"ok": True}

    def stop_logging(self, stream="fast"):
        self.logging = False
        return {"ok": True}

    def recordings(self):
        return [{"stream": "fast", "recording": n} for n in range(1, self.recording_number + 1)]

    def data_info(self, *, stream="fast", recording=None):
        self.advance_rows(self.rows_per_poll)
        return {"start": 0, "stop": self.total}

    def read_range(self, start, stop, *, stream="fast", recording=None, channels=None):
        import polars as pl

        if not 0 <= start <= stop <= self.total:
            raise RuntimeError(f"range {start}..{stop} outside 0..{self.total}")
        parts, offset = [], 0
        for chunk in self.chunks:
            lo, hi = offset, offset + chunk.shape[0]
            if hi > start and lo < stop:
                parts.append(chunk[max(start, lo) - lo:min(stop, hi) - lo])
            offset = hi
            if offset >= stop:
                break
        data = np.concatenate(parts) if parts else np.zeros((0, len(NAMES)), np.float32)
        columns = channels or NAMES
        return pl.DataFrame({name: data[:, COL[name]] for name in columns})

    def tail(self, n, *, stream="fast", recording=None, channels=None):
        self.advance_rows(self.isr_per_step)
        return self.read_range(max(0, self.total - n), self.total, channels=channels)

    def status(self):
        return {"state": {"connected": True, "platform_state": self.platform,
                          "user_buttons": [False] * 12},
                "logging": {"fast": {"phase": "recording" if self.logging else "idle",
                                     "handle": "fake"}}}

    def stop(self):
        self.platform = ub.PLATFORM_IDLE
        self.iq_ref = 0.0
        self.pending = False
        x = self.measured()[0]
        if self.firmware_catch and abs(x) > self.P["limits"]["x_hard_m"] - 0.02:
            # The emulated operator pushes the cart from the end stop back inside the limits (on
            # the bench a person does this before the platform can be armed again).
            back = math.copysign(self.P["limits"]["x_soft_m"] - 0.05, x)
            self.plant.reset(x=back + self.x_zero, theta=math.pi + self.theta_zero, x_dot=0.0, theta_dot=0.0)
            self.operator_log.append(f"operator: cart pushed back from x = {x:+.3f} m to {back:+.3f} m")
        if self.seq in (ub.SEQ_RESET, ub.SEQ_SETTLE, ub.SEQ_RUN):
            self.seq, self.term = ub.SEQ_ABORTED, ub.TERM_ABORTED
        self.pending_run = 0
        return {"ok": True}

    def enable_system(self):
        if self.platform == ub.PLATFORM_IDLE:
            self.platform = ub.PLATFORM_RUNNING
        return {"ok": True}

    def enable_control(self):
        if self.platform == ub.PLATFORM_RUNNING:
            self.platform = ub.PLATFORM_CONTROL
        return {"ok": True}

    def set_observable(self, name, channel):
        return {"ok": True}

    def set_variable(self, name, value):
        if name not in self.fields:
            raise RuntimeError(f"unknown variable {name!r}")
        value = float(np.float32(value))
        self.fields[name] = value
        if name == "PD-Mode":
            if self.seq in (ub.SEQ_RESET, ub.SEQ_SETTLE, ub.SEQ_RUN):
                return {"ok": True}  # ignored while an episode runs (as the firmware)
            self.enter_mode(int(value))
        elif name == "PD-Run" and value > 0:
            self.request_run(int(value))
        elif name == "RL-Seed":
            self.noise_rng = np.random.default_rng(int(value))
        elif name == "NN-Value" and self.nn_upload["active"]:
            layer, kind, index = int(self.fields["NN-Layer"]), int(self.fields["NN-Type"]), int(self.fields["NN-Index"])
            w, b = self.nn_buffer[layer]
            (w.reshape(-1) if kind == 0 else b)[index] = value
            self.nn_upload["received"] += 1
        return {"ok": True}

    def button(self, number):
        if number == ub.BUTTON_ZERO_X:
            self.x_zero = self.plant.state()[0]
        elif number == ub.BUTTON_ZERO_THETA:
            # pendulum hanging at rest -> theta = pi
            self.theta_zero = math.remainder(self.plant.state()[2] - math.pi, 2 * math.pi)
        elif number == ub.BUTTON_START:
            self.request_run(int(self.fields["PD-Run"]) or ub.RUN_TRAIN)
        elif number == ub.BUTTON_ABORT:
            if self.seq in (ub.SEQ_RESET, ub.SEQ_SETTLE, ub.SEQ_RUN):
                self.seq, self.term, self.sample = ub.SEQ_ABORTED, ub.TERM_ABORTED, 0
            self.pending_run = 0
        elif number == ub.BUTTON_NN_BEGIN:
            if self.seq == ub.SEQ_RUN:
                self.nn_upload["error"] = 1
            else:
                self.nn_buffer = [(np.zeros_like(w), np.zeros_like(b)) for w, b in self.layers]
                total = sum(w.size + b.size for w, b in self.layers)
                self.nn_upload = {"active": 1, "received": 0, "error": 0,
                                  "target": int(self.fields["NN-Target"]), "expected": total}
        elif number == ub.BUTTON_NN_FINISH:
            if self.nn_upload["active"] and self.nn_upload["received"] == self.nn_upload["expected"]:
                self.layers = self.nn_buffer
            self.nn_upload["active"] = 0
        return {"ok": True}

    def receive_block(self, target, payload):
        if self.seq == ub.SEQ_RUN:
            raise RuntimeError("busy: an episode is running")
        if target == int(self.P["block_transfer"]["actor_target"]):
            self.layers = ub.payload_layers(payload, self.sizes)
        elif target == int(self.P["block_transfer"]["song_target"]):
            channels, frames = np.frombuffer(payload[:8], "<u4")
            pcm = np.frombuffer(payload[8:], "<i2").reshape(int(frames), int(channels))
            self.song_loaded = pcm.copy()
            self.song_pos = 0
        else:
            raise RuntimeError(f"unknown target {target}")
        self.blocks.append(target)

    # ---- firmware emulation ----------------------------------------------------------------

    def enter_mode(self, mode):
        self.mode = mode
        self.mode_time = 0.0
        self.seq = ub.SEQ_IDLE if mode != ub.MODE_RL else self.seq
        if mode == ub.MODE_CHECK_PENDULUM:
            # the "operator" deflects the hanging pendulum by 0.6 rad and lets it go
            x, _, _, _ = self.plant.state()
            self.plant.reset(x=x, theta=math.pi - 0.6, x_dot=0.0, theta_dot=0.0)

    def request_run(self, kind):
        if self.mode != ub.MODE_RL or self.platform != ub.PLATFORM_CONTROL:
            return
        if self.firmware_catch:
            # uz_pendulum_rl_request: accepted unless running or already pending; RESET/SETTLE go on
            if self.seq == ub.SEQ_RUN or self.pending:
                return
            self.run_kind, self.pending, self.reset_time, self.term = kind, True, 0.0, ub.TERM_NONE
            self.fields["PD-Run"] = 0.0
            if self.seq in (ub.SEQ_IDLE, ub.SEQ_ABORTED, ub.SEQ_DONE, ub.SEQ_TERMINATED):
                self.seq, self.settle_time = ub.SEQ_RESET, 0.0
            return
        if self.seq in (ub.SEQ_RESET, ub.SEQ_SETTLE, ub.SEQ_RUN):
            return
        self.run_kind = kind
        self.pending = True
        self.seq, self.term, self.settle_time, self.reset_time = ub.SEQ_RESET, ub.TERM_NONE, 0.0, 0.0
        self.fields["PD-Run"] = 0.0

    def power(self):
        return self.platform == ub.PLATFORM_CONTROL and self.mode in ub.POWER_MODES

    def catch_iq(self, x, x_dot, theta):
        # position P -> speed -> iq, simplified as PD on x at agent rate, + pendulum damping
        x_ref = self.fields["PD-x-Ref"]
        iq = 12.0 * (x_ref - x) - 4.0 * x_dot
        return float(np.clip(iq, -self.P["limits"]["iq_catch_max_A"], self.P["limits"]["iq_catch_max_A"]))

    def firmware_catch_iq(self):
        """uz_pendulum_catch_step on the measured state (velocity PI with clamping anti-windup)."""
        x, x_dot, theta, _ = self.measured()
        iq_max = float(self.P["limits"]["iq_catch_max_A"])
        dt = 1.0 / float(self.P["timing"]["isr_hz"]) * self.plant.isr_per_physics
        v_ref = float(np.clip(CATCH_KP_POS * (self.fields["PD-x-Ref"] - x), -CATCH_V_MAX, CATCH_V_MAX))
        v_ref = float(np.clip(v_ref + CATCH_K_ANGLE * math.sin(theta), -2 * CATCH_V_MAX, 2 * CATCH_V_MAX))
        error = v_ref - x_dot
        integral = float(np.clip(self.catch_integral + CATCH_KI_V * error * dt, -iq_max, iq_max))
        unsaturated = CATCH_KP_V * error + integral
        out = float(np.clip(unsaturated, -iq_max, iq_max))
        if unsaturated == out or ((unsaturated > out) != (error > 0.0)):
            self.catch_integral = integral
        return out

    def noise(self):
        if self.run_kind != ub.RUN_TRAIN:
            return 0.0, 0.0
        sigma = self.fields["DDPG-Noise"]
        explore = int(self.fields["RL-Explore"])
        if explore == ub.EXPLORE_GAUSSIAN:
            return sigma, sigma * float(self.noise_rng.standard_normal())
        song = None
        if explore == ub.EXPLORE_SONG_LOADED:
            song = self.song_loaded
        elif explore >= ub.EXPLORE_SONG_FIRST and explore - ub.EXPLORE_SONG_FIRST < len(self.baked_songs):
            song = self.baked_songs[explore - ub.EXPLORE_SONG_FIRST]
        if song is None:
            return sigma, sigma * float(self.noise_rng.standard_normal())
        frame = song[self.song_pos % song.shape[0], 0] / 32768.0
        return sigma, sigma * float(frame)

    def agent_step(self):
        """One agent period (100 ISRs): decide iq_ref, advance the plant, emit the rows."""
        dt = 1.0 / self.agent_hz
        self.mode_time += dt
        x, x_dot, theta, theta_dot = self.measured()
        sample = 0
        trip = False
        was_catching = self.catch_active
        self.catch_active = False
        if self.platform == ub.PLATFORM_ERROR:
            self.iq_ref = 0.0
        elif self.mode == ub.MODE_RL and self.seq in (ub.SEQ_RESET, ub.SEQ_SETTLE) and self.firmware_catch:
            # firmware sequencer: settled (x, x_dot, theta, theta_dot) for 0.5 s -> RUN, 60 s -> abort
            self.catch_active = self.power()
            self.iq_ref = 0.0
            self.reset_time += dt
            settled = (abs(x) < 0.005 and abs(x_dot) < 0.005 and abs(abs(theta) - math.pi) < 0.03
                       and abs(theta_dot) < 0.05)
            if settled:
                self.seq = ub.SEQ_SETTLE
                self.settle_time += dt
            else:
                self.seq, self.settle_time = ub.SEQ_RESET, 0.0
            if self.settle_time >= SETTLE_TIME_S and self.power() and not self.pending:
                self.seq = ub.SEQ_IDLE  # reset after an episode, no run requested: hold
            elif self.settle_time >= SETTLE_TIME_S and self.power():
                self.seq, self.sample, self.a_prev, self.term = ub.SEQ_RUN, 0, 0.0, ub.TERM_NONE
                self.episode += 1
                self.pending = False
                self.catch_active = False
            elif self.pending and self.reset_time > RESET_TIMEOUT_S:
                self.seq, self.term, self.catch_active = ub.SEQ_ABORTED, ub.TERM_ABORTED, False
        elif self.mode == ub.MODE_RL and self.seq in (ub.SEQ_RESET, ub.SEQ_SETTLE):
            self.iq_ref = self.catch_iq(x, x_dot, theta) if self.power() else 0.0
            if self.seq == ub.SEQ_RESET and self.mode_time >= 0.0:
                self.settle_time += dt
                if self.fast_reset and self.settle_time >= 0.2:
                    self.plant.reset(x=self.x_zero, theta=math.pi + self.theta_zero, x_dot=0.0, theta_dot=0.0)
                    self.seq, self.settle_time = ub.SEQ_SETTLE, 0.0
                elif not self.fast_reset and abs(x) < 0.005 and abs(x_dot) < 0.005:
                    self.seq, self.settle_time = ub.SEQ_SETTLE, 0.0
                elif self.settle_time > 20.0:  # fake shortcut when the catch PD does not settle
                    self.plant.reset(x=self.x_zero, theta=math.pi + self.theta_zero, x_dot=0.0, theta_dot=0.0)
            elif self.seq == ub.SEQ_SETTLE:
                settled = (abs(x) < 0.005 and abs(x_dot) < 0.005 and abs(abs(theta) - math.pi) < 0.03
                           and abs(theta_dot) < 0.05)
                self.settle_time = self.settle_time + dt if settled else 0.0
                if self.settle_time >= (0.05 if self.fast_reset else 0.5):
                    self.seq, self.sample, self.a_prev, self.term = ub.SEQ_RUN, 0, 0.0, ub.TERM_NONE
                    self.episode += 1
        elif self.firmware_catch and self.mode == ub.MODE_RL and self.seq in (ub.SEQ_DONE, ub.SEQ_TERMINATED):
            # uz_pendulum_rl_step: the final row is held for one agent step (DONE controlled,
            # TERMINATED coasting), then RESET: the catch controller brakes and returns the cart.
            self.catch_active = self.power() and self.seq == ub.SEQ_DONE
            self.iq_ref = 0.0
            self.post_steps += 1
            if self.post_steps >= 1:
                self.post_steps = 0
                self.pending = self.run_kind == ub.RUN_DEPLOY_LOOP
                self.seq, self.settle_time, self.reset_time = ub.SEQ_RESET, 0.0, 0.0
        elif self.firmware_catch and self.mode == ub.MODE_RL and self.seq in (ub.SEQ_IDLE, ub.SEQ_ABORTED):
            self.catch_active = self.power()  # hold the cart at x = 0 with the pendulum hanging
            self.iq_ref = 0.0
        elif self.mode == ub.MODE_RL and self.seq in (ub.SEQ_DONE, ub.SEQ_TERMINATED, ub.SEQ_ABORTED):
            self.iq_ref = 0.0
            if self.seq != ub.SEQ_ABORTED or self.mode_time > 0:
                if self.run_kind == ub.RUN_DEPLOY_LOOP and self.seq != ub.SEQ_ABORTED:
                    self.seq, self.settle_time, self.reset_time = ub.SEQ_RESET, 0.0, 0.0
                else:
                    self.seq_hold = getattr(self, "seq_hold", 0) + 1
                    if self.seq_hold > 2:  # DONE is shown for a few agent steps, then back to catch/idle
                        self.seq_hold = 0
                        self.seq = ub.SEQ_IDLE
        elif self.mode == ub.MODE_CATCH and self.firmware_catch:
            self.catch_active = self.power()
            self.iq_ref = 0.0
        elif self.mode == ub.MODE_CATCH:
            self.iq_ref = self.catch_iq(x, x_dot, theta) if self.power() else 0.0
        elif self.mode == ub.MODE_AUTO_HOME and self.power():
            self.iq_ref = 0.0
            if self.mode_time > 1.0:  # "stall" reached: x = -stroke/2, then catch to 0
                stroke = self.P["mechanics"]["stroke_m"]
                self.x_zero = self.plant.state()[0] + stroke / 2.0
                self.enter_mode(ub.MODE_CATCH)
                self.fields["PD-Mode"] = float(ub.MODE_CATCH)
        elif self.mode == ub.MODE_OFFSET_ID and self.power():
            self.iq_ref = 0.0
            if self.mode_time > 1.0:
                self.theta_offset = self.theta_offset_true
        elif self.mode == ub.MODE_CHECK_CART:
            # the "operator" moves the cart slowly from end to end (power off)
            self.iq_ref = 0.0
            target = -0.42 * math.cos(2 * math.pi * self.mode_time / 6.0)
            _, _, th, thd = self.plant.state()
            self.plant.reset(x=target + self.x_zero, theta=th, x_dot=0.0, theta_dot=thd)
        else:
            self.iq_ref = 0.0

        if self.catch_active and not was_catching:
            self.catch_integral = 0.0
        if self.mode == ub.MODE_RL and self.seq == ub.SEQ_RUN:
            self.sample += 1
            sample = self.sample
            observation = obs_module.observe(x, x_dot, theta, theta_dot, self.a_prev, self.P)
            actor = float(ub.actor_forward(self.layers, observation)[0])
            sigma, noise = self.noise()
            action = float(np.clip(actor + noise, -1.0, 1.0))
            self.step_values = {"actor": actor, "noise": noise, "action": action, "sigma": sigma,
                                "obs": observation}
            self.iq_ref = action * self.fields["PD-Iq-Max"]
            self.a_prev = action
            trip_step = self.faults.trip_episodes.get(self.episode)
            trip = trip_step is not None and self.sample >= trip_step

        rows = self.emit(sample, trip)
        self.chunks.append(rows)
        self.total += rows.shape[0]
        self.song_pos += self.isr_per_step

        if trip:
            self.platform, self.seq, self.term, self.sample = ub.PLATFORM_ERROR, ub.SEQ_ABORTED, ub.TERM_TRIP, 0
            self.chunks.append(self.emit(0, False))
            self.total += self.chunks[-1].shape[0]
            return
        if self.mode == ub.MODE_RL and self.seq == ub.SEQ_RUN:
            x, x_dot, theta, theta_dot = self.measured()
            if abs(x) > self.P["limits"]["x_soft_m"]:
                self.seq, self.term, self.sample = ub.SEQ_TERMINATED, ub.TERM_X, 0
            elif abs(theta_dot) > self.P["limits"]["theta_dot_max_rad_s"]:
                self.seq, self.term, self.sample = ub.SEQ_TERMINATED, ub.TERM_THETA_DOT, 0
            elif bool(reward_mod.speed_terminal(x, x_dot, self.P)):
                self.seq, self.term, self.sample = ub.SEQ_TERMINATED, ub.TERM_SPEED, 0
            elif self.sample >= int(self.fields["PD-Episode-Steps"]):
                self.seq, self.term, self.sample = ub.SEQ_DONE, ub.TERM_NONE, 0
            if self.seq != ub.SEQ_RUN:
                self.mode_time = 0.0
        if abs(self.measured()[0]) > self.P["limits"]["x_hard_m"] and self.power():
            self.platform = ub.PLATFORM_ERROR

    def emit(self, sample, trip):
        """Rows of one agent period; physics per ISR (isr_physics) or per agent step."""
        n = self.isr_per_step
        rows = np.zeros((n, len(NAMES)), np.float32)
        held = sample > 0
        if self.isr_physics:
            states, iq_refs = [], []
            per_physics = self.plant.isr_per_physics
            for k in range(n):
                if self.catch_active and k % per_physics == 0:
                    self.iq_ref = self.firmware_catch_iq()
                states.append(self.measured())
                iq_refs.append(self.iq_ref)
                self.plant.step_isr(self.iq_ref)
            states = np.asarray(states)
        else:
            states = np.repeat(np.asarray(self.measured())[None, :], n, axis=0)
            iq_refs = [self.iq_ref] * n
            self.plant.step_agent(self.iq_ref)
        isr = (self.isr + np.arange(n)) % 65536
        self.isr = (self.isr + n) % 65536
        gap = self.episode in self.faults.gap_episodes and held and sample == 3
        rows[:, COL["JSO_pd_sample"]] = sample
        rows[:, COL["JSO_pd_episode"]] = self.episode
        if held:
            for i in range(6):
                rows[:, COL[f"JSO_pd_obs{i}"]] = self.step_values["obs"][i]
            rows[:, COL["JSO_pd_action"]] = self.step_values["action"]
            rows[:, COL["JSO_pd_actor"]] = self.step_values["actor"]
            rows[:, COL["JSO_pd_noise"]] = self.step_values["noise"]
            rows[:, COL["JSO_pd_sigma"]] = self.step_values["sigma"]
        else:
            rows[:, COL["JSO_pd_sigma"]] = self.fields["DDPG-Noise"] if self.run_kind == ub.RUN_TRAIN else 0.0
        rows[:, COL["JSO_pd_seq"]] = self.seq
        rows[:, COL["JSO_pd_term"]] = self.term if not held else 0
        rows[:, COL["JSO_pd_isr"]] = isr
        rows[:, COL["JSO_pd_mode"]] = self.mode
        rows[:, COL["JSO_pd_x"]] = states[:, 0]
        rows[:, COL["JSO_pd_x_dot"]] = states[:, 1]
        rows[:, COL["JSO_pd_theta"]] = states[:, 2]
        rows[:, COL["JSO_pd_theta_dot"]] = states[:, 3]
        rows[:, COL["JSO_pd_x_motor"]] = states[:, 0] + 2e-4
        d = self.P["mechanics"]["pulley_diameter_m"]
        rows[:, COL["JSO_pd_n_motor"]] = (self.fields["PD-n-Ref"] if self.mode == ub.MODE_SPEED and self.power()
                                          else states[:, 1] / (math.pi * d) * 60.0)
        rows[:, COL["JSO_pd_iq_ref"]] = iq_refs
        rows[:, COL["JSO_pd_iq"]] = getattr(self.plant, "iq", self.iq_ref)
        rows[:, COL["JSO_pd_vdc"]] = 48.0
        rows[:, COL["JSO_pd_theta_offset"]] = self.theta_offset
        rows[:, COL["JSO_pd_x_ref"]] = self.fields["PD-x-Ref"]
        rows[:, COL["JSO_pd_n_ref"]] = self.fields["PD-n-Ref"]
        for key, name in (("active", "JSO_nn_update_active"), ("received", "JSO_nn_update_received"),
                          ("error", "JSO_nn_update_error"), ("target", "JSO_nn_update_target"),
                          ("expected", "JSO_nn_update_expected")):
            rows[:, COL[name]] = self.nn_upload[key]
        if gap:
            rows = np.delete(rows, slice(40, 45), axis=0)
        return rows

    def advance_rows(self, n_rows):
        for _ in range(max(1, int(n_rows) // self.isr_per_step)):
            self.agent_step()
