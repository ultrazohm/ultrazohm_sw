"""Bench procedures and training loops for the PMSM RL current controller.

The firmware runs one episode per start command (uz_actor_pmsm_replay), against
uz_pmsm_swmodel or the real DUT M2 with M1 as speed-controlled prime mover. This
module drives it through ultrazohm_cli:

    upload weights -> set noise -> arm -> set m1_n_ref -> wait until the speed has
    settled -> PMSM-Run -> read the recording until the episode ended -> learn

Short mode collects up to 30 episodes of 100 ISRs at random speeds per round and
then trains. Sweep mode runs one episode of 100 references per speed (-900..900 rpm,
in a new random order every pass) and trains after every episode. A trip (5 A or phase-current sum) stops the
platform: the DUT is tristated, the prime mover coasts, and the host trains,
uploads and re-arms. On the real plant the same procedures switch real inverters;
read the safety notes in the README first.
"""

import contextlib
import json
import math
import time
# Host time for the progress log; `time` itself is replaced by a simulated clock in tests and
# on the fast simulator.
from time import perf_counter as wall_clock

import numpy as np

import pmsm_learner as pmsm

PLATFORM_IDLE, PLATFORM_RUNNING, PLATFORM_CONTROL, PLATFORM_ERROR = 0, 1, 2, 3
PLATFORM_NAMES = ("idle", "running", "control", "error")
SAMPLE_RATE_HZ = 10_000
# DUT speeds. Both directions and standstill: the actor is only as good as the speeds it
# was trained at, and on the bench the DUT turns against the prime mover.
SWEEP_SPEEDS_RPM = tuple(float(speed) for speed in range(-900, 1000, 100))
# A checkpoint is not taken to the real plant if an evaluation episode had the voltage
# limiter active in more than this fraction of its ISRs (chatter between the limits).
MAX_LIMITED_FRACTION = 0.2
SHORT_SPEED_LIMIT_RPM = 500.0
SHORT_EPISODES_PER_ROUND = 30
EVALUATION_SPEED_RPM = 500.0  # half rated speed, like the reference's 1500 of 3000 rpm
# Host settling check: tighter than the firmware start condition (30 rpm), held for 0.2 s.
SPEED_TOLERANCE_RPM = 20.0
SPEED_HOLD_SAMPLES = 2000
SPEED_TIMEOUT_S = 15.0
# The prime mover follows a reference step with its full current: a reversal from 600 to
# -600 rpm took 30 ms and put the platform into the error state. Its reference is moved in
# steps instead.
SPEED_RAMP_STEP_RPM = 50.0
SPEED_RAMP_STEP_S = 0.05
# Free shaft without catching: the host starts an episode when the shaft is this far below the
# soft speed limit of the firmware, and waits this long for friction to get it there.
FREE_SHAFT_START_FRACTION = 0.9
FREE_SHAFT_COAST_TIMEOUT_S = 60.0
START_TIMEOUT_S = 2.0
# Enable System and Enable Control are one-shot requests that the platform state machine
# discards in the step that enters idle or running (uz_platform_state_machine.c: idle_entry
# clears them, Enable Control needs a finished running entry). The logged state changes before
# that step, so a command sent right after it is lost once in a few hundred arming sequences.
# It is sent again before the run is given up.
ENABLE_ATTEMPTS = 3
ENABLE_TIMEOUT_S = 1.5
START_RETRIES = 5
EPISODE_MARGIN_S = 10.0
MANUAL_ARM_TIMEOUT_S = 3600.0
READ_CHUNK = 10_000
# Frames of a running episode that are joined into one block (see Bench.run_episode).
FRAMES_PER_BLOCK = 256
# javascope.h of this branch: buttons 1..4 toggle the inverter enables (with status
# feedback), 9 and 10 select the RL control modes (accepted in idle only).
# enum uz_actor_pmsm_replay_exploration: 0 Gaussian, 1..3 melody in the low, middle, high octave,
# 4 + n song n of the firmware catalog (--song).
EXPLORATION = {"gaussian": 0, "melody": 2, "song": 4}
MELODY_OCTAVE = {"low": 1, "middle": 2, "high": 3}  # --melody-octave of training episodes
MELODY_OCTAVES = (1, 2, 3)  # one per warm-up episode, in turn
BEST_DIRECTORY = "best"  # networks of the best evaluated actor of a sweep training
MAX_SEED = 16_777_215  # RL-Seed is sent to the R5 as float
BUTTON_M1_ENABLE, BUTTON_M2_ENABLE = 1, 2
BUTTON_RL_REAL, BUTTON_RL_SWMODEL = 9, 10
# M1 and M2 are coupled face to face: the DUT turns against the prime mover
# (DESKBENCH_RL_DUT_SPEED_PER_PRIME_MOVER_SPEED in deskbench_rl.c).
DUT_SPEED_PER_PRIME_MOVER_SPEED = -1.0

SAMPLE = f"{pmsm.PREFIX}sample"
STATE = f"{pmsm.PREFIX}state"
PLANT = f"{pmsm.PREFIX}plant"
REJECT = f"{pmsm.PREFIX}reject"
SPEED = f"{pmsm.PREFIX}speed_rpm"
PLANTS = {"swmodel": pmsm.PLANT_SWMODEL, "real": pmsm.PLANT_REAL}


class BenchError(RuntimeError):
    """The bench did not do what the procedure needs; the run ends."""


class StartRejected(BenchError):
    """The firmware refused a start command."""

    def __init__(self, reason):
        self.reason = reason
        text = pmsm.REJECT_REASONS.get(reason, "no episode started and no reason was reported")
        super().__init__(f"Episode start refused: {text} (code {reason})")


class Bench:
    """Procedures on the running firmware: arm, set the speed, run one episode."""

    def __init__(self, uz, recording, plant, manual_arm=False):
        self.uz = uz
        self.number = recording["number"]
        self.handle = recording["handle"]
        self.plant = plant
        self.manual_arm = manual_arm

    def latest(self):
        """Newest logged sample as a dict of observable name -> value."""
        return self.uz.tail(1, recording=self.number).row(0, named=True)

    def require_recording(self):
        status = self.uz.status()
        if not status["state"]["connected"]:
            raise BenchError("Device disconnected")
        if status["logging"]["fast"]["phase"] != "recording":
            raise BenchError(f"Continuous recording interrupted: {status['logging']['fast']}")
        return status

    def wait_for(self, check, description, timeout=5.0):
        """Poll the newest sample until check(sample) holds; an error state ends the run."""
        deadline = time.monotonic() + timeout
        while True:
            self.require_recording()
            row = self.latest()
            if int(row[pmsm.PLATFORM_STATE]) == PLATFORM_ERROR:
                raise BenchError("Platform is in the error state; check the bench, then "
                                 "leave the error state with Stop")
            if check(row):
                return row
            if time.monotonic() >= deadline:
                raise BenchError(
                    f"Timed out waiting for {description}; platform "
                    f"{PLATFORM_NAMES[int(row[pmsm.PLATFORM_STATE])]}, sequencer state "
                    f"{int(row[STATE])}, plant {int(row[PLANT])}")
            time.sleep(0.02)

    def wait_platform(self, state, timeout=5.0):
        return self.wait_for(lambda row: int(row[pmsm.PLATFORM_STATE]) == state,
                             f"platform state {PLATFORM_NAMES[state]}", timeout)

    def enable(self, name, send, before, after):
        """Platform state before -> after. The command is repeated while the state stays."""
        for attempt in range(1, ENABLE_ATTEMPTS + 1):
            send()
            try:
                return self.wait_platform(after, ENABLE_TIMEOUT_S)
            except BenchError:
                unchanged = int(self.latest()[pmsm.PLATFORM_STATE]) == before
                if attempt == ENABLE_ATTEMPTS or not unchanged:
                    raise
                print(f"{name} did not take effect; sending it again", flush=True)
        return None

    def enable_system(self):
        return self.enable("Enable System", self.uz.enable_system, PLATFORM_IDLE, PLATFORM_RUNNING)

    def enable_control(self):
        return self.enable("Enable Control", self.uz.enable_control, PLATFORM_RUNNING,
                           PLATFORM_CONTROL)

    def enable_inverter(self, button):
        """The enable buttons toggle: press only if the status feedback says off."""
        def enabled(_row=None):
            return bool(self.uz.status()["state"]["user_buttons"][button - 1])

        if not enabled():
            self.uz.button(button)
            self.wait_for(enabled, f"inverter enable {button}")

    def disable_inverter(self, button):
        """Counterpart of enable_inverter: press only if the status feedback says on."""
        def disabled(_row=None):
            return not self.uz.status()["state"]["user_buttons"][button - 1]

        if not disabled():
            self.uz.button(button)
            self.wait_for(disabled, f"inverter disable {button}")

    def match_prime_mover_reference(self):
        """Set the speed reference of M1 to the speed the shaft has, so that its speed
        controller takes over a coasting shaft without a step."""
        speed = float(self.latest()[SPEED])
        self.uz.set_variable("m1_n_ref", speed / DUT_SPEED_PER_PRIME_MOVER_SPEED)

    def engage_prime_mover(self):
        """Enable M1 if a free-shaft episode left it disabled."""
        if self.plant != pmsm.PLANT_REAL or self.manual_arm:
            return
        if not self.uz.status()["state"]["user_buttons"][BUTTON_M1_ENABLE - 1]:
            self.match_prime_mover_reference()
            self.enable_inverter(BUTTON_M1_ENABLE)

    def arm(self, prime_mover=True):
        """Bring the platform into control state in the RL control mode of this plant.

        After a trip the platform is idle with all inverters tristated and disabled. The
        firmware releases nothing before control state in the RL modes, so re-arming while
        the rotor still coasts does not short-circuit a machine.
        """
        if self.manual_arm:
            self.wait_for_operator()
            return
        row = self.wait_for(lambda _row: True, "a logged sample")
        if int(row[pmsm.PLATFORM_STATE]) == PLATFORM_CONTROL and int(row[PLANT]) == self.plant:
            return
        if int(row[pmsm.PLATFORM_STATE]) != PLATFORM_IDLE:
            self.uz.stop()
            row = self.wait_platform(PLATFORM_IDLE)
        if int(row[PLANT]) != self.plant:
            real = self.plant == pmsm.PLANT_REAL
            self.uz.button(BUTTON_RL_REAL if real else BUTTON_RL_SWMODEL)
            self.wait_for(lambda r: int(r[PLANT]) == self.plant, "the RL control mode")
        self.enable_system()
        if self.plant == pmsm.PLANT_REAL:
            # prime_mover=False: M1 stays off, the shaft is free (free-shaft training without
            # catching the shaft).
            if prime_mover:
                self.enable_inverter(BUTTON_M1_ENABLE)
            self.enable_inverter(BUTTON_M2_ENABLE)
        self.enable_control()

    def armed(self, row):
        """Control state in this plant's RL mode; on the real plant with M1 and M2 enabled."""
        if int(row[pmsm.PLATFORM_STATE]) != PLATFORM_CONTROL or int(row[PLANT]) != self.plant:
            return False
        if self.plant != pmsm.PLANT_REAL:
            return True
        buttons = self.uz.status()["state"]["user_buttons"]
        return bool(buttons[BUTTON_M1_ENABLE - 1] and buttons[BUTTON_M2_ENABLE - 1])

    def wait_for_operator(self):
        """--manual-arm: the operator arms the bench; the trainer sends none of these commands.

        Enable Control is the last click, so it is the one that starts the training. After
        a trip the platform is idle again and the trainer waits here for the next arming.
        """
        if self.armed(self.wait_for(lambda _row: True, "a logged sample")):
            return
        real = self.plant == pmsm.PLANT_REAL
        steps = ["in idle: rl_real" if real else "in idle: rl_swmodel", "Enable System"]
        if real:
            steps += ["m1_enable", "m2_enable"]
        steps.append("Enable Control")
        print("Waiting for manual arming in the DataViewer: " + " -> ".join(steps), flush=True)
        self.wait_for(self.armed, "manual arming", MANUAL_ARM_TIMEOUT_S)
        print("Armed; continuing.", flush=True)

    def set_speed(self, speed_rpm):
        """Set the DUT speed: through the prime mover M1, or directly in the software model.

        speed_rpm is the speed of the DUT, the one the actor observes and JSO_pmsm_speed_rpm
        logs. On the real plant M1 is commanded in the opposite direction, in steps of
        SPEED_RAMP_STEP_RPM from the measured speed.
        """
        if self.plant != pmsm.PLANT_REAL:
            self.uz.set_variable("m1_n_ref", float(speed_rpm))
            return
        start = float(self.latest()[SPEED])
        steps = max(1, math.ceil(abs(speed_rpm - start) / SPEED_RAMP_STEP_RPM))
        for step in range(1, steps + 1):
            if step > 1:
                time.sleep(SPEED_RAMP_STEP_S)
            dut_speed = start + (speed_rpm - start) * step / steps
            self.uz.set_variable("m1_n_ref", float(dut_speed / DUT_SPEED_PER_PRIME_MOVER_SPEED))

    def wait_speed(self, speed_rpm):
        def settled(_row):
            speed = self.uz.tail(SPEED_HOLD_SAMPLES, recording=self.number)[SPEED].to_numpy()
            return (speed.size == SPEED_HOLD_SAMPLES
                    and bool(np.all(np.abs(speed - speed_rpm) <= SPEED_TOLERANCE_RPM)))

        self.wait_for(settled, f"speed {speed_rpm:.0f} rpm", SPEED_TIMEOUT_S)

    def read_new(self, position):
        """Rows logged since position (at most READ_CHUNK) and the new position."""
        stop = min(self.uz.data_info(recording=self.number)["stop"], position + READ_CHUNK)
        if stop <= position:
            return None, position
        data = self.uz.read_range(position, stop, recording=self.number)
        if data.height != stop - position:
            raise BenchError("Incomplete recording range")
        return data, stop

    def run_episode(self, mode):
        """Start one episode; return its logged rows (sample > 0) and their recording range.
        self.on_start, if set, is called once right after the start command."""
        import polars as pl

        start = position = self.uz.data_info(recording=self.number)["stop"]
        self.uz.set_variable("PMSM-Run", mode)
        self.started_at = wall_clock()
        on_start, self.on_start = getattr(self, "on_start", None), None
        if on_start is not None:
            on_start()
        # The reads keep up with the board and bring 15 to 30 rows each, so an episode is
        # thousands of small frames. Joining them all at its end took 0.2 to 0.3 s of the pause
        # between two episodes; they are joined in blocks while the episode runs instead.
        frames, blocks, started = [], [], False
        begin_deadline = time.monotonic() + START_TIMEOUT_S
        end_deadline = (time.monotonic() + pmsm.episode_steps(mode) / SAMPLE_RATE_HZ
                        + EPISODE_MARGIN_S)
        while True:
            self.require_recording()
            read_started = wall_clock()
            data, position = self.read_new(position)
            if data is not None:
                # For the progress log: how long the read took that found the end of the
                # episode, and how many rows it brought. The host learns of the end that much
                # after the board has reached it.
                self.last_read = (wall_clock() - read_started, data.height)
                active = data.filter(pl.col(SAMPLE) > 0)
                if active.height > 0:
                    frames.append(active)
                    started = True
                    # The last sample of an episode carries the state it ended in.
                    if int(active[STATE][-1]) != pmsm.STATE_RUN:
                        join_started = wall_clock()
                        rows = pl.concat(blocks + frames)
                        self.join_seconds = wall_clock() - join_started
                        return rows, {"recording": self.handle, "start": start,
                                      "stop": position}
                    if len(frames) >= FRAMES_PER_BLOCK:
                        blocks.append(pl.concat(frames))
                        frames = []
            else:
                time.sleep(0.02)
            if not started and time.monotonic() >= begin_deadline:
                raise StartRejected(int(self.latest()[REJECT]))
            if time.monotonic() >= end_deadline:
                raise BenchError("Episode did not end; aborting it")

    def wait_free_shaft(self):
        """Wait until the free shaft is slow enough for the firmware to start an episode. It
        coasts with friction alone, e.g. after an episode that ended at its speed limit."""
        limit = FREE_SHAFT_START_FRACTION * pmsm.FREE_SHAFT_SOFT_SPEED_RPM
        self.wait_for(lambda row: abs(float(row[SPEED])) <= limit,
                      f"the free shaft to coast below {limit:.0f} rpm", FREE_SHAFT_COAST_TIMEOUT_S)

    def collect(self, mode, speed_rpm, free_shaft=False, catch=True):
        """Arm, settle the speed and run one episode. A start refused because the speed
        left its tolerance in that instant is repeated.

        free_shaft: the prime mover brings the shaft to standstill and is then disabled
        (tristated) for the episode, so that only the DUT and friction act on the shaft.
        free_shaft with catch=False: the prime mover is not used at all. The episode starts
        with the speed that the shaft has, once that is below the soft speed limit of the
        firmware."""
        if free_shaft:
            speed_rpm = 0.0
        if free_shaft and not catch:
            for _ in range(START_RETRIES):
                self.arm(prime_mover=False)
                self.disable_inverter(BUTTON_M1_ENABLE)
                self.wait_free_shaft()
                try:
                    return self.run_episode(mode)
                except StartRejected as rejected:
                    if rejected.reason != pmsm.REJECT_SPEED:
                        raise
            raise BenchError("The free shaft did not stay below its speed limit for a start")
        for _ in range(START_RETRIES):
            if free_shaft:
                # After a trip the shaft coasts with the reference still at standstill.
                self.match_prime_mover_reference()
            self.arm()
            self.engage_prime_mover()
            self.set_speed(speed_rpm)
            self.wait_speed(speed_rpm)
            if free_shaft:
                self.disable_inverter(BUTTON_M1_ENABLE)
            try:
                return self.run_episode(mode)
            except StartRejected as rejected:
                if rejected.reason != pmsm.REJECT_SPEED:
                    raise
        raise BenchError(f"Speed {speed_rpm:.0f} rpm did not stay settled for a start")


class Trainer:
    """One training run: collection, replay buffer, host updates and the progress log."""

    def __init__(self, args, bench, learner, info, replay, rng):
        self.args = args
        self.bench = bench
        self.learner = learner
        self.info = info
        self.replay = replay
        self.rng = rng
        self.failed_in_a_row = 0
        self.reference_limit = pmsm.REFERENCE_LIMIT_A
        # --async-training: the updates that run while an episode is recorded.
        self.background = None
        self.background_rng = None
        # Host seconds of the steps between two episodes, written to the progress log.
        self.timing = {}

    def block_transfer(self):
        """Connection to the block transfer port of the board, opened at first use."""
        import block_transfer

        if getattr(self, "_block_transfer", None) is None:
            self._block_transfer = block_transfer.BlockTransfer(
                block_transfer.host_of(self.args.device))
        return self._block_transfer

    def upload(self, policy=None):
        """Works in idle and in control state, so the prime mover keeps turning.

        --weight-upload block sends all parameters as one block (block_transfer.py) instead
        of one value per command through the send fields."""
        from pt1_learner import parameters
        from update_parameters_prototype import uz_nn_update_weights

        policy = self.learner.policy if policy is None else policy
        if getattr(self.args, "weight_upload", "fields") == "block":
            import block_transfer

            payload = block_transfer.parameters_payload(parameters(policy), self.info)
            self.block_transfer().send(block_transfer.TARGET_ACTOR[self.info["target"]], payload)
            return
        uz_nn_update_weights(self.bench.uz, parameters(policy), self.info,
                             command_interval=0.0002, assign_feedback=False)

    def load_song_file(self):
        """--song-file: convert the audio file and load it into the board as the song of the
        exploration signal. The platform has to be idle or between two episodes."""
        import block_transfer

        path = self.args.song_file
        pcm = block_transfer.load_song(path)
        payload = block_transfer.song_payload(pcm)
        # About 4 MB/s measured on the bench.
        print(f"Loading {path.name} into the board: {len(payload) / 1e6:.1f} MB, about "
              f"{max(len(payload) / 4e6, 1):.0f} s ...", flush=True)
        seconds = self.block_transfer().send(block_transfer.TARGET_SONG, payload)
        print(f"Loaded {path.name}: {pcm.shape[0] / SAMPLE_RATE_HZ:.1f} s of song in "
              f"{seconds:.2f} s", flush=True)

    def prepare(self, policy=None, exploration=None, upload=True):
        """Upload the policy (default: the learner's) and set the exploration signal (default:
        --exploration), its amplitude and the range of the training references for the next
        episodes. upload=False: the board keeps the weights it has."""
        if exploration is None:
            exploration = EXPLORATION[self.args.exploration]
            if self.args.exploration == "melody":
                exploration = MELODY_OCTAVE[getattr(self.args, "melody_octave", "middle")]
            if self.args.exploration == "song":
                if getattr(self.args, "song_file", None) is not None:
                    import block_transfer

                    exploration = block_transfer.EXPLORE_LOADED_SONG
                else:
                    exploration += self.args.song_index
        if upload:
            self.upload(policy)
        self.bench.uz.set_variable("DDPG-Noise", self.learner.noise_sigma)
        self.bench.uz.set_variable("RL-Ref-Limit", self.reference_limit)
        self.bench.uz.set_variable("RL-Explore", exploration)
        self.bench.uz.set_variable("RL-Int-Gain", getattr(self.args, "integrator_gain", 1.0))
        if self.args.exploration == "song":
            self.bench.uz.set_variable("RL-Song-Time", self.args.episode_seconds)
        time.sleep(0.1)

    def collect(self, mode, speed_rpm):
        """One validated episode and its recording range. With --free-shaft the training
        episodes run without prime mover; evaluation episodes always run with it."""
        free_shaft = getattr(self.args, "free_shaft", False) and pmsm.is_training(mode)
        before = wall_clock()
        data, segment = self.bench.collect(mode, speed_rpm, free_shaft=free_shaft,
                                           catch=getattr(self.args, "catch_to_standstill", True))
        after = wall_clock()
        # Host time of the steps around an episode, for the progress log: from the call to
        # the start command (arming, speed, waiting), and the check of the recording.
        self.timing["start"] = getattr(self.bench, "started_at", after) - before
        last_read = getattr(self.bench, "last_read", None)
        if last_read is not None:
            self.timing["last_read"], self.timing["last_read_rows"] = last_read
        self.timing["join"] = getattr(self.bench, "join_seconds", 0.0)
        episode = pmsm.validated_episode(data, self.learner.noise_sigma, mode, self.bench.plant)
        self.timing["check"] = wall_clock() - after
        if episode.state == pmsm.STATE_ABORTED:
            raise BenchError("Episode aborted by the firmware: the platform left control "
                             "state or the DC-link voltage dropped below its minimum")
        return episode, segment

    def learn(self, episodes, update=True, train_actor=True):
        """Add the episodes to the replay buffer and run the --gradient-steps host updates.
        update=False only stores the episodes; train_actor=False updates the critic only.

        Never more updates than transitions collected so far. The first tripped episodes
        hold a few dozen transitions; thousands of updates on those make the critic diverge
        and cost many more trips (tested with the firmware actor and model in the loop).
        """
        for episode in episodes:
            self.replay.extend(*self.learner.transitions(episode))
        steps = min(self.args.gradient_steps, len(self.replay)) if update else 0
        if steps == 0:
            # A trip in the very first ISR leaves nothing to learn from yet.
            return {"critic_loss": float("nan"), "actor_loss": float("nan"), "gradient_steps": 0}
        losses = (self.learner.update(self.replay, self.rng, steps) if train_actor
                  else self.learner.update(self.replay, self.rng, steps, train_actor=False))
        self.learner.save(self.args.output)
        return {**losses, "gradient_steps": steps}

    def start_training(self, update=True, train_actor=True):
        """--async-training: start the --gradient-steps host updates in the background, on the
        replay buffer as it is now, and return at once. The episode that is recorded meanwhile
        is not part of it: its data is stored after finish_training(), so nothing changes the
        buffer or the networks while the updates run, and the result does not depend on timing.

        Nothing is started while the buffer is empty or with update=False; finish_training()
        then returns None and the caller trains as without the option."""
        import threading

        steps = min(self.args.gradient_steps, len(self.replay)) if update else 0
        if steps == 0:
            return
        if self.background_rng is None:
            # A generator of its own: the one of the run is used by the main thread.
            self.background_rng = np.random.default_rng(int(self.rng.integers(1, 2 ** 62)))
        result = {}

        def run():
            try:
                losses = (self.learner.update(self.replay, self.background_rng, steps)
                          if train_actor else
                          self.learner.update(self.replay, self.background_rng, steps,
                                              train_actor=False))
                result["losses"] = {**losses, "gradient_steps": steps}
            except BaseException as error:  # noqa: BLE001 - handed to the main thread
                result["error"] = error

        thread = threading.Thread(target=run, name="host-training", daemon=True)
        self.background = (thread, result)
        thread.start()

    def finish_training(self):
        """Wait for the updates of start_training() and return their losses, or None if none
        were started. An error of the updates is raised here."""
        if self.background is None:
            return None
        thread, result = self.background
        self.background = None
        thread.join()
        if "error" in result:
            raise result["error"]
        self.learner.save(self.args.output)
        return result["losses"]

    def catch_up(self):
        """--async-training: updates on all data, before an evaluation. The actor on the board
        is one episode behind the data otherwise."""
        self.finish_training()
        steps = min(self.args.gradient_steps, len(self.replay))
        if steps > 0:
            self.learner.update(self.replay, self.rng, steps)
            self.learner.save(self.args.output)

    def count_trips(self, episodes):
        """--max-failed-episodes: tripped episodes without a completed one in between."""
        for episode in episodes:
            self.failed_in_a_row = self.failed_in_a_row + 1 if episode.tripped else 0
        limit = self.args.max_failed_episodes
        if limit and self.failed_in_a_row >= limit:
            raise BenchError(f"{self.failed_in_a_row} tripped episodes in a row "
                             "(--max-failed-episodes); the checkpoint is saved")

    def record(self, entry, episodes, segments, losses):
        metrics = [self.learner.metrics(episode) for episode in episodes]
        entry = {
            **entry,
            "noise_sigma": self.learner.noise_sigma,
            "reference_limit_A": self.reference_limit,
            **losses,
            "episodes": len(episodes),
            "trips": sum(m["tripped"] for m in metrics),
            "terminations": [m["termination"] for m in metrics],
            # Host time around this episode: prepare (upload and settings before it), start
            # (arming and speed until the start command), check (of its recording),
            # wait_training (for background updates), learn (storing and updates after it),
            # last_read (the read of the recording that found the end of the episode), the
            # rows it returned, and join (of the frames of the episode into one table).
            "host_seconds": {name: round(value, 3) for name, value in self.timing.items()},
            "samples": sum(m["samples"] for m in metrics),
            "return": float(np.mean([m["return"] for m in metrics])),
            "transitions": len(self.replay),
            "recording": segments[0]["recording"],
            "start": segments[0]["start"],
            "stop": segments[-1]["stop"],
        }
        with (self.args.output / "progress.jsonl").open("a", encoding="utf-8") as log:
            log.write(json.dumps(entry) + "\n")
        print(json.dumps(entry), flush=True)


def train_short(trainer, rounds, check=lambda stage: None):
    """Rounds of up to 30 short episodes at random speeds; a trip ends the round early."""
    for number in range(1, rounds + 1):
        check("training finished")
        print(f"Round {number}/{rounds}: uploading weights", flush=True)
        trainer.prepare()
        episodes, segments = [], []
        for _ in range(SHORT_EPISODES_PER_ROUND):
            speed = float(trainer.rng.uniform(-SHORT_SPEED_LIMIT_RPM, SHORT_SPEED_LIMIT_RPM))
            episode, segment = trainer.collect(pmsm.TRAINING, speed)
            episodes.append(episode)
            segments.append(segment)
            if episode.tripped:
                break
        losses = trainer.learn(episodes)
        trainer.record({"round": number}, episodes, segments, losses)
        trainer.count_trips(episodes)


def train_sweep(trainer, passes, check=lambda stage: None, after_pass=lambda label: None):
    """Passes over the speeds; one episode per speed, repeated at that speed after a trip.

    The host trains and uploads after every episode, tripped or not. Only completed
    episodes count towards a pass. Pass 1 runs the speeds in order of increasing magnitude:
    after a warm-up at standstill the actor meets the back-EMF step by step. Every later pass
    has its own random order, so that no speed is only seen at the start of a run.
    --speed-schedule replaces both: every pass runs its speeds in the given order.

    --warmup-episodes: before pass 1 the board runs the --warmup-controller instead of the
    actor, and the host networks learn from that data. zero: a network of zeros, i.e. the
    exploration signal alone, at standstill. p: the P controller of make_warmup_controller
    at random speeds. With --exploration melody every warm-up and training episode is as
    long as the melody (run mode 5, 51.2 s); the warm-up episodes take the low, middle and
    high octave in turn, the training episodes the middle one.
    --reference-step: pass n draws its references in +/- n steps, at most +/- 2 A; the
    warm-up uses the range of pass 1. The noise falls geometrically from --noise-sigma to
    --noise-final over the completed episodes of the run.

    after_pass is called with a label after every pass that trained on the full reference
    range and after the last pass: an actor that has only seen small references trips on
    the +/- 2 A setpoints of the evaluation.
    """
    args = trainer.args
    speeds = args.sweep_speeds
    schedule = args.speed_schedule
    zero = args.warmup_controller == "zero"
    # A song is handled like the melody; its episodes have the length of --episode-seconds.
    melody = args.exploration in ("melody", "song")
    plan = [("warm-up", index, 0.0 if zero else float(trainer.rng.choice(speeds)))
            for index in range(1, args.warmup_episodes + 1)]
    for number in range(1, passes + 1):
        if schedule is not None:
            order = list(schedule)
        else:
            order = trainer.rng.permutation(speeds).tolist()
            if number == 1:
                order.sort(key=abs)
        plan += [(number, index, speed) for index, speed in enumerate(order, 1)]
    warmup_controller = pmsm.make_zero_controller() if zero else pmsm.make_warmup_controller()
    episodes_trained = 0
    asynchronous = getattr(args, "async_training", False)
    for done, (stage, index, speed) in enumerate(plan):
        if getattr(args, "free_shaft", False):
            # Every training episode starts at standstill; the DUT sets the speed itself.
            speed = 0.0
        warmup = stage == "warm-up"
        # With the melody every training episode is as long as the song (run mode 5).
        mode = pmsm.SWEEP_WARMUP if melody else pmsm.SWEEP_TRAINING
        exploration = (MELODY_OCTAVES[(index - 1) % len(MELODY_OCTAVES)]
                       if warmup and args.exploration == "melody"
                       else None)
        trainer.learner.noise_sigma = float(np.float32(
            args.noise_sigma * (args.noise_final / args.noise_sigma)
            ** (done / max(len(plan) - 1, 1))))
        trainer.reference_limit = min((1 if warmup else stage) * args.reference_step,
                                      pmsm.REFERENCE_LIMIT_A)
        attempt = 0
        completed = False
        updated = True
        trips_since_update = 0
        while not completed:
            check("training finished")
            attempt += 1
            name = (f"Warm-up {index}/{args.warmup_episodes}" if warmup
                    else f"Pass {stage}/{passes}")
            print(f"{name}, {speed:.0f} rpm, attempt {attempt}, references within "
                  f"{trainer.reference_limit:g} A, noise {trainer.learner.noise_sigma:.3f}: "
                  + ("uploading weights" if updated else "same weights again"), flush=True)
            mark = wall_clock()
            trainer.prepare(warmup_controller if warmup else None, exploration, upload=updated)
            trainer.timing = {"prepare": wall_clock() - mark}
            train_actor = episodes_trained >= args.critic_only_episodes
            if asynchronous:
                # The actor on the board is the one of the last finished updates. The next
                # updates run while the episode is recorded. They start with the start command
                # of the episode, not before: the steps until then would share the Python
                # interpreter with them and take longer.
                trainer.bench.on_start = (
                    lambda update=updated, actor=train_actor:
                    trainer.start_training(update=update, train_actor=actor))
            try:
                episode, segment = trainer.collect(mode, speed)
            finally:
                trainer.bench.on_start = None
                mark = wall_clock()
                background_losses = trainer.finish_training() if asynchronous else None
                trainer.timing["wait_training"] = wall_clock() - mark
            # --trips-per-update: a tripped episode is stored and repeated with the same actor;
            # the host trains after a completed episode or after that many trips in a row.
            trips_since_update = trips_since_update + 1 if episode.tripped else 0
            updated = episode.complete or trips_since_update >= args.trips_per_update
            if updated:
                trips_since_update = 0
            # --critic-only-episodes: after the first episodes of a run (tripped or not) only
            # the critic is trained, so that it knows the values of the starting actor before
            # the actor follows its slope.
            mark = wall_clock()
            if background_losses is None:
                losses = trainer.learn([episode], update=updated, train_actor=train_actor)
            else:
                # The updates of this episode ran during it; its data is for the next ones.
                trainer.learn([episode], update=False)
                losses = background_losses
            trainer.timing["learn"] = wall_clock() - mark
            episodes_trained += 1
            trainer.record({"pass": 0 if warmup else stage, "speed_rpm": speed,
                            "attempt": attempt}, [episode], [segment], losses)
            trainer.count_trips([episode])
            completed = episode.complete
        full_range = trainer.reference_limit >= pmsm.REFERENCE_LIMIT_A
        if not warmup and index == len(schedule or speeds) and (full_range or stage == passes):
            if asynchronous:
                trainer.catch_up()
            after_pass(f"pass {stage}")

def evaluate(trainer):
    """Greedy episodes with the uploaded final weights; no learning.

    Short mode: the 22 setpoint pairs of the IEMDC table at 500 rpm. Sweep mode: the table
    as 100 setpoints per speed. A tripped episode is reported and the evaluation continues.
    limited and sign_flips show chatter: the worst episode is in the summary.
    """
    args, uz = trainer.args, trainer.bench.uz
    trainer.upload()
    # Restarts the evaluation setpoint table.
    uz.set_variable("RL-Seed", args.seed)
    # --evaluate-only has no training episode that sets it.
    uz.set_variable("RL-Int-Gain", getattr(args, "integrator_gain", 1.0))
    time.sleep(0.1)
    if args.mode == "short":
        plan = [(pmsm.EVALUATION, EVALUATION_SPEED_RPM)] * pmsm.EVALUATION_SETPOINTS
    else:
        plan = [(pmsm.SWEEP_EVALUATION, speed) for speed in args.sweep_speeds]
    print(f"Evaluating final {trainer.learner.name.upper()} network: {len(plan)} episodes, "
          "no exploration, no learning", flush=True)
    episodes = []
    segments = []
    for mode, speed in plan:
        episode, segment = trainer.collect(mode, speed)
        episodes.append({"episode": len(episodes) + 1, **trainer.learner.metrics(episode)})
        segments.append(segment)
    summary = {
        "algorithm": trainer.learner.name,
        "plant": args.plant,
        "mode": args.mode,
        "noise_sigma": 0.0,
        "recording": segments[0]["recording"],
        "start": segments[0]["start"],
        "stop": segments[-1]["stop"],
        "trips": sum(e["tripped"] for e in episodes),
        "return": float(np.mean([e["return"] for e in episodes])),
        "mae_A": [float(np.mean([e["mae_A"][axis] for e in episodes])) for axis in (0, 1)],
        "limited": max(e["limited"] for e in episodes),
        "sign_flips": max(e["sign_flips"] for e in episodes),
        "episodes": episodes,
    }
    (args.output / "evaluation.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(f"Evaluation: {json.dumps({k: v for k, v in summary.items() if k != 'episodes'})}",
          flush=True)
    return summary


class BestActor:
    """Keeps the best evaluated actor of a sweep training.

    More training does not always make the actor better: on the bench a further pass turned
    an actor without trips into one that tripped. So the actor is evaluated before the
    training (when it starts from a checkpoint) and after every pass. A pass that did not
    improve the evaluation is undone: actor and critics go back to the best ones, the
    replay buffer keeps its data. Fewer trips win, then the smaller mean current error.
    The return does not rank them: an episode that trips early collects less negative
    reward than one that completes. Every evaluation is appended to evaluations.jsonl.
    """

    def __init__(self, trainer):
        self.trainer = trainer
        self.directory = trainer.args.output / BEST_DIRECTORY
        self.summary = None
        self.uploaded_is_best = False

    @staticmethod
    def rank(summary):
        return (summary["trips"], sum(summary["mae_A"]))

    def consider(self, label):
        trainer = self.trainer
        summary = {"evaluated": label, **evaluate(trainer)}
        with (trainer.args.output / "evaluations.jsonl").open("a", encoding="utf-8") as log:
            log.write(json.dumps(summary) + "\n")
        if self.summary is None or self.rank(summary) < self.rank(self.summary):
            self.directory.mkdir(exist_ok=True)
            trainer.learner.save(self.directory)
            self.summary = summary
            self.uploaded_is_best = True
            print(f"Best actor so far: {label}", flush=True)
        else:
            trainer.learner.load_checkpoint(self.directory)
            trainer.learner.save(trainer.args.output)
            self.uploaded_is_best = False
            print(f"{label} did not improve the evaluation; back to the actor of "
                  f"{self.summary['evaluated']}", flush=True)
        # The evaluation restarted the firmware generator at the run's seed: the next pass
        # would repeat the references and the noise of the first one.
        trainer.bench.uz.set_variable("RL-Seed", int(trainer.rng.integers(1, MAX_SEED + 1)))

    def finish(self):
        """Leave the best actor on the board and its evaluation in evaluation.json."""
        if not self.uploaded_is_best:
            self.trainer.upload()
        report = self.trainer.args.output / "evaluation.json"
        report.write_text(json.dumps(self.summary, indent=2) + "\n")
        print(f"Final actor: {self.summary['evaluated']}", flush=True)
        return self.summary


def planned_transitions(args):
    """Replay capacity that holds every transition of the planned run (--replay-size default).

    Completed episodes of the plan, the replay of a checkpoint, and a tenth on top for the
    tripped episodes in between; at least 2 million.
    """
    if args.mode == "short":
        planned = args.rounds * SHORT_EPISODES_PER_ROUND * pmsm.STEPS_PER_EPISODE
    else:
        melody = args.exploration in ("melody", "song")
        steps = pmsm.episode_steps(pmsm.SWEEP_WARMUP if melody else pmsm.SWEEP_TRAINING)
        per_pass = len(args.speed_schedule or args.sweep_speeds)
        planned = (args.warmup_episodes + args.passes * per_pass) * steps
    if args.checkpoint is not None:
        planned += pmsm.REPLAY_CHECKPOINT_TRANSITIONS
    return max(2_000_000, int(planned * 1.1))


def checkpoint_problems(path):
    """Reasons not to take the checkpoint in `path` to the real plant; empty if none.

    The run that made the checkpoint must have finished its evaluation without a trip and
    without an episode that chatters between the voltage limits.
    """
    report = path / "evaluation.json"
    if not report.is_file():
        return [f"{path} has no evaluation.json: its run did not finish the evaluation"]
    summary = json.loads(report.read_text())
    episodes = summary.get("episodes", [])
    if not episodes or any("limited" not in episode for episode in episodes):
        return [f"{report} has no limiter statistics; evaluate the checkpoint again with "
                "--plant swmodel --evaluate-only"]
    problems = []
    tripped = [e for e in episodes if e["tripped"]]
    if tripped:
        speeds = ", ".join(f"{e['speed_rpm']:.0f}" for e in tripped)
        problems.append(f"{len(tripped)} evaluation episode(s) tripped (at {speeds} rpm)")
    chatter = [e for e in episodes if e["limited"] > MAX_LIMITED_FRACTION]
    if chatter:
        worst = max(chatter, key=lambda e: e["limited"])
        problems.append(
            f"{len(chatter)} evaluation episode(s) had the voltage limiter active in more "
            f"than {MAX_LIMITED_FRACTION:.0%} of the ISRs (worst: {worst['limited']:.0%} at "
            f"{worst['speed_rpm']:.0f} rpm): the actor chatters there")
    return problems


def export_policy(policy, directory):
    """Layer CSVs in uz_nn order, the format of the bundled exports."""
    from pt1_learner import parameters

    directory.mkdir()
    for number, layer in enumerate(parameters(policy), 1):
        for kind, values in layer.items():
            np.savetxt(directory / f"layer{number}_{kind}.csv", [values], delimiter=",")


def run_pmsm_training(args, uz, viewer=None, viewer_process=None):
    """Train on the selected plant, then evaluate the final uploaded network.

    A sweep training evaluates after every pass and ends on its best actor (BestActor).

    --evaluate-only skips the training. viewer and viewer_process are None for CLI-only runs.
    """
    import torch
    from learners import learner_class
    from pt1_learner import layer_shapes
    from train_pt1_live import configure_viewer, continuous_recording, require_viewer
    from update_parameters_prototype import FEEDBACK, feedback_slots, network_info

    torch.set_num_threads(1)
    torch.manual_seed(args.seed)
    # Song episodes have the length the host sets with RL-Song-Time.
    pmsm.SONG_EPISODE_STEPS = (round(args.episode_seconds * SAMPLE_RATE_HZ)
                               if getattr(args, "exploration", None) == "song" else None)
    learner = learner_class(args.algorithm, getattr(args, "backend", "torch"))(args)
    if args.replay_size is None:
        args.replay_size = planned_transitions(args)
        print(f"Replay buffer: {args.replay_size:,} transitions hold the whole training "
              f"({args.replay_size * 84 / 1e6:,.0f} MB)", flush=True)
    replay = pmsm.ReplayBuffer(args.replay_size, args.batch_size)
    if args.checkpoint is not None:
        loaded = learner.load_checkpoint(args.checkpoint)
        saved_replay = args.checkpoint / pmsm.REPLAY_FILE
        if saved_replay.is_file() and not args.evaluate_only:
            loaded.append(f"{replay.load(saved_replay):,} replay transitions")
        print(f"Starting from {args.checkpoint}: {', '.join(loaded)}", flush=True)
    if args.actor_output_zero:
        learner.zero_actor_output()
        print("The actor starts with an output layer of zeros: 0 V for every input", flush=True)
    if args.actor_csv is not None:
        print(f"Actor from {args.actor_csv}: {', '.join(learner.load_actor_csv(args.actor_csv))}",
              flush=True)
    info = network_info(learner.upload_target)
    if layer_shapes(learner.policy) != [(x["inputs"], x["neurons"]) for x in info["layers"]]:
        raise ValueError(f"Host {learner.name.upper()} network differs from the compiled export")
    slots = feedback_slots()
    if len(pmsm.OBSERVABLES) >= slots.start:
        raise ValueError(f"{len(pmsm.OBSERVABLES)} channels do not fit before the upload "
                         f"feedback slots {slots.start}..{slots.stop - 1}")
    # Idle before anything else: the control mode can only be selected there.
    uz.stop()
    for slot, name in enumerate(pmsm.OBSERVABLES, 1):
        uz.set_observable(name, slot)
    for slot, name in zip(slots, FEEDBACK, strict=True):
        uz.set_observable(f"JSO_nn_update_{name}", slot)
    time.sleep(0.1)
    if viewer is not None:
        configure_viewer(viewer, learner)

    def check(stage):
        require_viewer(viewer_process, stage)

    with continuous_recording(uz, args.output) as recording:
        bench = Bench(uz, recording, PLANTS[args.plant], args.manual_arm)
        trainer = Trainer(args, bench, learner, info, replay, np.random.default_rng(args.seed))
        best = None
        try:
            uz.set_variable("RL-Seed", args.seed)
            if getattr(args, "song_file", None) is not None and not args.evaluate_only:
                trainer.load_song_file()
            if args.evaluate_only:
                # The run directory is a complete checkpoint of what was evaluated.
                learner.save(args.output)
            elif args.mode == "short":
                train_short(trainer, args.rounds, check)
            else:
                best = BestActor(trainer)
                if args.checkpoint is not None:
                    best.consider("the checkpoint")
                train_sweep(trainer, args.passes, check, best.consider)
            export_policy(learner.policy, args.output / "export")
            check("the final upload")
            if best is None:
                evaluate(trainer)
            else:
                best.finish()
            done = "Evaluation" if args.evaluate_only else "Training and evaluation"
            print(f"{done} complete. Results: {args.output}", flush=True)
        finally:
            # Also after a failed or interrupted run: its checkpoint can be continued.
            if len(replay) > 0 and not args.evaluate_only:
                replay.save(args.output / pmsm.REPLAY_FILE)
            # The send field keeps its value across the platform stop that ends the recording:
            # do not leave a speed reference behind for the next Enable Control. Best effort,
            # so that a lost connection does not hide the error that ended the run.
            with contextlib.suppress(Exception):
                uz.set_variable("m1_n_ref", 0.0)
            if getattr(trainer, "_block_transfer", None) is not None:
                trainer._block_transfer.close()
