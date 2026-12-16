"""PMSM DDPG/TD3 learners: R5 runs the IEMDC-style actor, the host learns.

The firmware actor (examples/pmsm_ddpg) reproduces ultrazohm_sw Branch_iemdc_d1
select_DDPG_1 with NN_9_INPUT_1_64 for a Beckhoff AM8141 (8 A rated, 1000 rpm
rated, see pmsm_ddpg_config.h):

    obs = [(id_ref-id)/8, int_d*1e4, (iq_ref-iq)/8, int_q*1e4,
           id/8, iq/8, n/1000, vd_prev/(48/sqrt3), vq_prev/(48/sqrt3)]
    v   = tanh(actor(obs)) * 48/sqrt3, then uz_CurrentControl_SpaceVector_Limitation
          (V_dc 48 V, m 1/sqrt3, measured current), applied one ISR later.

The episode sequencer (uz_actor_pmsm_replay) runs one episode per start command,
against the real DUT or uz_pmsm_swmodel (PC simulator), and logs the 9 observations and the
(noisy) tanh action of every ISR. This module validates the recording of one
episode, derives the post-action reward from the next observation and trains
DDPG or TD3; both upload to the same firmware actor (NN target "pmsm_ddpg").

Episodes: short = 100 ISRs with two references (switch after 50), sweep = 100
references of 1000 ISRs each. Training references are uniform in +/- 2 A per
axis, evaluation uses the IEMDC setpoint table scaled to 2 A. An episode ends
early when a phase current exceeds 5 A (software model: |i_dq|); that last
transition is terminal and gets the overcurrent penalty.
"""

import copy
import re
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import torch
from torch import nn

from pt1_learner import UPLOAD_PLOT, soft_update

BATCH_SIZE = 32  # default of ReplayBuffer; the trainer chooses it per mode (--batch-size)

GAMMA = 0.95
# Ten times slower than the critic: the actor follows the critic's slope, which is wrong for
# actions the critic has not seen yet (first passes after a warm-up).
ACTOR_LEARNING_RATE = 1e-4
TAU = 0.005
# TD3 (examples/pmsm_td3/configuration.json): target policy smoothing, delayed updates.
TARGET_NOISE_SIGMA = 0.2
TARGET_NOISE_CLIP = 0.5
POLICY_DELAY = 2
RATED_CURRENT_A = 8.0  # Beckhoff AM8141, PMSM_DDPG_RATED_CURRENT_A
RATED_SPEED_RPM = 1000.0  # PMSM_DDPG_RATED_SPEED_RPM
U_MAX_V = 48.0 / 1.732050808  # tanh action scaling and limiter radius
# Mirrors of uz_actor_pmsm_replay.h.
REFERENCE_LIMIT_A = 2.0  # UZ_ACTOR_PMSM_REFERENCE_LIMIT_A
FREE_SHAFT_MIRROR_STEPS = 250  # UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS
# Warm-up controller: P gain in V/A, as tuned for the FOC of the same machine.
WARMUP_GAIN_V_PER_A = 5.8333
TRIP_CURRENT_A = 5.0  # UZ_ACTOR_PMSM_TRIP_CURRENT_A
STEPS_PER_EPISODE = 100
SETPOINT_STEPS = 50
SWEEP_REFERENCES = 100
SWEEP_SETPOINT_STEPS = 1000
SWEEP_STEPS = SWEEP_REFERENCES * SWEEP_SETPOINT_STEPS
# Warm-up episode (SWEEP_WARMUP): as sweep training, but as long as the exploration melody.
MELODY_EIGHTHS = 256  # UZ_ACTOR_PMSM_MELODY_EIGHTHS
MELODY_EIGHTH_STEPS = 2000  # UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS
MELODY_STEPS = MELODY_EIGHTHS * MELODY_EIGHTH_STEPS
# With a song as exploration signal the host sets the length of these episodes (RL-Song-Time,
# UZ_ACTOR_PMSM_SONG_EPISODE_MIN_S..MAX_S); None: the melody.
SONG_EPISODE_SECONDS = (1.0, 600.0)
SONG_EPISODE_STEPS = None
EVALUATION_SETPOINTS = 22
OBSERVATIONS = 9
# A checkpoint keeps the newest transitions of its run (45 MB), so that a continued run
# does not start its updates on the first new episode alone.
REPLAY_CHECKPOINT_TRANSITIONS = 500_000
REPLAY_FILE = "replay.npz"
# enum uz_actor_pmsm_replay_mode, written to the send field "PMSM-Run".
TRAINING, EVALUATION, SWEEP_TRAINING, SWEEP_EVALUATION, SWEEP_WARMUP = 1, 2, 3, 4, 5
# enum uz_actor_pmsm_replay_plant.
PLANT_SWMODEL, PLANT_REAL = 1, 2
# enum uz_actor_pmsm_replay_state.
STATE_IDLE, STATE_RUN, STATE_DONE, STATE_TRIPPED, STATE_ABORTED = 0, 1, 2, 3, 4
# enum uz_actor_pmsm_replay_termination.
NOT_TERMINATED, OVERCURRENT, PHASE_SUM, SPEED_LIMIT, DC_OVERVOLTAGE = 0, 1, 2, 3, 4
# Trips: the platform was stopped. SPEED_LIMIT only ends a free-shaft episode early.
TRIPS = (OVERCURRENT, PHASE_SUM, DC_OVERVOLTAGE)
# Trips the actor is penalized for. A DC-link overvoltage comes from braking as the reference
# asks for it, so it ends the episode like a trip but without penalty.
PENALIZED = (OVERCURRENT, PHASE_SUM)
# enum uz_actor_pmsm_replay_reject.
REJECT_REASONS = {
    1: "PMSM-Run value is not a run mode",
    2: "an episode is running",
    3: "platform not in control state, RL backend not selected, or "
       "evaluation without prime mover",
    4: "weight upload active or no complete actor upload yet",
    5: "speed reference not finite or speed not settled",
    6: "DUT currents not near zero",
    7: "DC-link voltage too low",
}
REJECT_SPEED = 5
# Free shaft (UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM): an episode starts up to this speed,
# and above it the firmware lets the q reference only brake.
FREE_SHAFT_SOFT_SPEED_RPM = 600.0
# A trip must cost more than any sustained tracking error: the worst per-step reward inside
# the 5 A limit is about -1.4, and -1.4 / (1 - gamma) = -28. With a weaker penalty the
# agent is paid for tripping.
OVERCURRENT_PENALTY = -30.0
# Reward functions (--reward). sigmoid: r_sigma of the thesis "Robust Evaluation of Reinforcement
# Learning-based Current Controllers for PMSMs", eq. (5.18) to (5.20): per axis the logistic
# function of -ln(19) (2 |e| / b_bad - 1), so 0.95 at zero error, 0.5 at b_bad / 2 and 0.05 at
# b_bad; b_bad = 0.1 I_n is its recommended scaling (Sec. 5.7).
REWARDS = ("l1", "sigmoid")
REWARD_BAD = 0.1  # b_bad relative to the rated current

PREFIX = "JSO_pmsm_"
# Training contract: everything the learner needs.
TRAINING_CHANNELS = ("sample", *(f"obs_{i}" for i in range(OBSERVATIONS)),
                     "action_d", "action_q", "noise_sigma", "isr", "episode_step", "terminated")
# Controller references and actual values of each ISR (A, V, rpm), logged for analysis
# and cross-checked against the observations: setpoints, measured currents, limited
# command, applied (delayed) voltage, limiter clamping, speed and run mode.
SIGNAL_CHANNELS = ("id_ref", "iq_ref", "id", "iq", "vd_cmd", "vq_cmd", "vd", "vq",
                   "saturated", "speed_rpm", "mode")
# DUT phase currents and DC-link voltage, plant selection, sequencer state and the reason
# why the last start command was refused.
BENCH_CHANNELS = ("ia", "ib", "ic", "v_dc", "plant", "state", "reject")
CHANNELS = (*TRAINING_CHANNELS, *SIGNAL_CHANNELS, *BENCH_CHANNELS)
PLATFORM_STATE = "JSO_platform_state"  # 0 idle, 1 running, 2 control, 3 error
# JavaScope slots 1..35; the last five of the 40 slots carry the upload feedback.
OBSERVABLES = (*(f"{PREFIX}{name}" for name in CHANNELS[:-1]), PLATFORM_STATE,
               f"{PREFIX}{CHANNELS[-1]}")


ACTOR_CSV_NAMES = (("layer1", "layer2"), ("ac_layer1", "ac_layer_out"))


def read_csv_values(path):
    """All numbers of a layer CSV, whatever its line breaks; a trailing comma is allowed."""
    fields = [field for field in re.split(r"[,\s]+", Path(path).read_text()) if field]
    values = np.array([float(field.rstrip("fF")) for field in fields], dtype=np.float32)
    if not np.isfinite(values).all():
        raise ValueError(f"{path} holds non-finite values")
    return values


def make_pmsm_actor():
    """9-64-2 policy of pmsm_ddpg_config.c; tanh output is scaled by U_max on R5."""
    return nn.Sequential(nn.Linear(OBSERVATIONS, 64), nn.ReLU(), nn.Linear(64, 2), nn.Tanh())


def make_zero_controller():
    """9-64-2 network of zeros: the board applies the exploration signal alone.

    Zero voltage short-circuits a turning machine against its back-EMF (about 3 A at 100 rpm,
    17 A at 900 rpm), so the warm-up runs it at standstill only.
    """
    network = make_pmsm_actor()
    with torch.no_grad():
        for layer in (network[0], network[2]):
            layer.weight.zero_()
            layer.bias.zero_()
    return network


def make_warmup_controller():
    """9-64-2 network that is a P current controller, for the warm-up episodes of a sweep run.

    All zeros except one path per axis: v_d = Kp e_d, v_q = Kp e_q. No integral part, no
    decoupling and no back-EMF term, so the q current has a speed-dependent offset. A path
    takes two hidden neurons, relu(z) - relu(-z) = z; the tanh output compresses large
    commands. It only collects data: the host networks keep their own initialization.
    """
    network = make_pmsm_actor()
    gain = WARMUP_GAIN_V_PER_A * RATED_CURRENT_A / U_MAX_V
    with torch.no_grad():
        for layer in (network[0], network[2]):
            layer.weight.zero_()
            layer.bias.zero_()
        for axis, error in enumerate((0, 2)):  # observations 0 and 2: normalized d and q error
            for neuron, sign in ((2 * axis, 1.0), (2 * axis + 1, -1.0)):
                network[0].weight[neuron, error] = sign * gain
                network[2].weight[axis, neuron] = sign
    return network


def make_pmsm_critic():
    """Q(observation, action); host only, never uploaded."""
    return nn.Sequential(nn.Linear(OBSERVATIONS + 2, 64), nn.ReLU(), nn.Linear(64, 64),
                         nn.ReLU(), nn.Linear(64, 1))


def is_training(mode):
    return mode in (TRAINING, SWEEP_TRAINING, SWEEP_WARMUP)


def episode_steps(mode):
    if mode == SWEEP_WARMUP:
        return MELODY_STEPS if SONG_EPISODE_STEPS is None else SONG_EPISODE_STEPS
    return SWEEP_STEPS if mode in (SWEEP_TRAINING, SWEEP_EVALUATION) else STEPS_PER_EPISODE


def setpoint_steps(mode):
    return (SWEEP_SETPOINT_STEPS if mode in (SWEEP_TRAINING, SWEEP_EVALUATION, SWEEP_WARMUP)
            else SETPOINT_STEPS)


@dataclass(frozen=True)
class Episode:
    """One validated episode: every logged ISR in order."""

    obs: np.ndarray  # (N, 9) float32
    actions: np.ndarray  # (N, 2) float32
    mode: int
    plant: int
    state: int  # sequencer state after the last ISR: done, tripped or aborted
    termination: int  # termination code of the last ISR, 0 if the episode ran to its end
    speed_rpm: float  # speed of the first ISR
    limited: float = 0.0  # fraction of ISRs in which the voltage limiter was active

    @property
    def complete(self):
        return self.state == STATE_DONE

    @property
    def tripped(self):
        return self.termination in TRIPS

    @property
    def penalized(self):
        return self.termination in PENALIZED

    @property
    def truncated(self):
        """Free shaft: ended early at the speed limit, without a trip and without penalty."""
        return self.termination == SPEED_LIMIT


def validated_episode(data, sigma, mode, plant, no_jump=False):
    """Check the recorded rows of one episode (sample > 0, in order) and return it.

    Never train on a recording with missing, repeated or foreign ISRs: the sample index
    and the ISR counter must be contiguous, and the logged references and actual values
    must be the ones the actor observed. no_jump: the references must follow the inclined
    sine of the firmware (RL-No-Jump) instead of steps.
    """
    rows = data.select([f"{PREFIX}{name}" for name in CHANNELS]).to_numpy().astype(np.float64)
    count = rows.shape[0]
    steps = episode_steps(mode)
    if count < 1 or count > steps or not np.isfinite(rows).all():
        raise ValueError(f"Expected 1..{steps:,} finite PMSM samples, got {count:,}; "
                         "check logging and ISR rate")
    col = {name: rows[:, i] for i, name in enumerate(CHANNELS)}
    if not np.array_equal(col["sample"], np.arange(1, count + 1)):
        raise ValueError("Invalid sample index: missing, duplicate or reordered samples")
    if not np.array_equal(col["episode_step"], np.arange(count)):
        raise ValueError("Invalid episode step sequence")
    isr = col["isr"]
    if not np.all((isr >= 0) & (isr <= 65535) & (isr == np.floor(isr))):
        raise ValueError("Invalid ISR counter")
    if not np.all(np.mod(np.diff(isr), 65536) == 1):
        raise ValueError("ISR counter gap: collection must log every ISR")
    if not (np.all(col["mode"] == mode) and np.all(col["plant"] == plant)):
        raise ValueError(f"Expected PMSM run mode {mode} on plant {plant}")
    expected_sigma = np.float32(sigma) if is_training(mode) else np.float32(0.0)
    if not np.all(col["noise_sigma"] == expected_sigma):
        raise ValueError(f"Firmware did not use noise_sigma={float(expected_sigma)}")
    actions = np.column_stack((col["action_d"], col["action_q"])).astype(np.float32)
    if not np.all(np.abs(actions) <= 1):
        raise ValueError("PMSM action outside [-1, 1]")
    obs = np.column_stack([col[f"obs_{i}"] for i in range(OBSERVATIONS)]).astype(np.float32)
    state, termination = check_end(col, count, steps)
    check_currents(col, plant, termination)
    check_signals(col, obs)
    reference = np.column_stack((col["id_ref"], col["iq_ref"]))
    if no_jump:
        check_no_jump(reference, mode, complete=state == STATE_DONE and count == steps)
    else:
        check_steps(reference, mode)
    return Episode(obs, actions, mode, plant, state, termination, float(col["speed_rpm"][0]),
                   float(np.mean(col["saturated"] != 0)))


def check_end(col, count, steps):
    """The episode must end the way the sequencer ends episodes; returns (state, termination)."""
    state, flag = col["state"], col["terminated"]
    if not np.all(state[:-1] == STATE_RUN) or np.any(flag[:-1] != NOT_TERMINATED):
        raise ValueError("Episode ended before its last sample")
    last_state, termination = int(state[-1]), int(flag[-1])
    if flag[-1] not in (NOT_TERMINATED, OVERCURRENT, PHASE_SUM, SPEED_LIMIT, DC_OVERVOLTAGE):
        raise ValueError("Invalid termination flag")
    if last_state == STATE_RUN:
        raise ValueError("Recording ends inside the episode")
    if last_state not in (STATE_DONE, STATE_TRIPPED, STATE_ABORTED):
        raise ValueError(f"Invalid sequencer state {last_state}")
    if (last_state == STATE_TRIPPED) != (termination in TRIPS):
        raise ValueError("Termination flag does not match the sequencer state")
    if termination == SPEED_LIMIT and last_state != STATE_DONE:
        raise ValueError("Speed-limit flag does not match the sequencer state")
    if last_state == STATE_DONE and count != steps and termination != SPEED_LIMIT:
        raise ValueError(f"Episode is done after {count:,} of {steps:,} samples")
    return last_state, termination


def check_currents(col, plant, termination):
    """The overcurrent flag must follow the firmware rule for the plant."""
    if plant == PLANT_REAL:
        peak = np.max(np.abs(np.column_stack((col["ia"], col["ib"], col["ic"]))), axis=1)
        unclear = np.zeros(peak.shape, dtype=bool)
    else:
        if np.any(col["ia"] != 0) or np.any(col["ib"] != 0) or np.any(col["ic"] != 0):
            raise ValueError("Software-model episode logged phase currents")
        peak = np.hypot(col["id"], col["iq"])
        # Tolerate float32 rounding of hypotf exactly at the threshold.
        unclear = np.abs(peak - TRIP_CURRENT_A) < 1e-4
    over = peak > TRIP_CURRENT_A
    if np.any(over[:-1] & ~unclear[:-1]):
        raise ValueError("Current above the trip level inside the episode")
    if not unclear[-1] and over[-1] != (termination == OVERCURRENT):
        raise ValueError("Overcurrent flag does not match the measured currents")


def check_steps(reference, mode):
    """References that change in steps are constant inside a setpoint segment."""
    first = np.arange(reference.shape[0]) // setpoint_steps(mode) * setpoint_steps(mode)
    # Free shaft: above its soft speed limit the firmware moves a q reference that accelerates
    # the shaft to its mirror image, so inside a segment the q reference stays within its
    # first value and the mirror image of it.
    if not (np.array_equal(reference[:, 0], reference[first, 0])
            and np.all(np.abs(reference[:, 1]) <= np.abs(reference[first, 1]) * (1 + 1e-6))):
        raise ValueError("Reference changed inside a setpoint segment")


def check_no_jump(reference, mode, complete):
    """No-jump references start at 0 A, end a complete episode at 0 A and never change faster
    than the inclined sine over the whole reference range; id then holds its setpoint (iq may
    move to its mirror image on a free shaft, in a shorter time)."""
    transition = setpoint_steps(mode) // 2
    largest_step = 4 * REFERENCE_LIMIT_A / np.array(
        [transition, min(transition, FREE_SHAFT_MIRROR_STEPS)])
    if np.any(reference[0] != 0) or (complete and np.any(reference[-1] != 0)):
        raise ValueError("No-jump episode does not start and end with references of 0 A")
    steps = np.diff(reference, axis=0)
    if np.any(np.abs(steps) > largest_step * (1 + 1e-3)):
        raise ValueError("Reference jumps in a no-jump episode")
    index = np.arange(1, reference.shape[0])
    holds = ((index % setpoint_steps(mode) > transition)
             & (index < episode_steps(mode) - transition))
    if np.any(steps[holds, 0] != 0):
        raise ValueError("Reference changed after its no-jump transition")


def check_signals(col, obs):
    """Logged references/actual values must be the ones the actor observed."""
    def close(a, b, tolerance):
        return np.allclose(a, b, rtol=0, atol=tolerance)

    if not np.all(np.isin(col["saturated"], (0.0, 1.0))):
        raise ValueError("Invalid limiter clamping flag")
    current = np.column_stack((col["id"], col["iq"]))
    reference = np.column_stack((col["id_ref"], col["iq_ref"]))
    applied = np.column_stack((col["vd"], col["vq"]))
    if not (close(current / RATED_CURRENT_A, obs[:, 4:6], 1e-5)
            and close((reference - current) / RATED_CURRENT_A, obs[:, [0, 2]], 1e-5)
            and close(applied / U_MAX_V, obs[:, 7:9], 1e-5)
            and close(col["speed_rpm"] / RATED_SPEED_RPM, obs[:, 6], 1e-6)):
        raise ValueError("Logged references/actual values do not match the observations")
    if not np.all(np.abs(reference) <= REFERENCE_LIMIT_A * (1 + 1e-6)):
        raise ValueError("Reference outside the reference range")
    command = np.column_stack((col["vd_cmd"], col["vq_cmd"]))
    if not np.all(np.hypot(command[:, 0], command[:, 1]) <= U_MAX_V * (1 + 1e-5)):
        raise ValueError("Voltage command outside the limiter radius")
    if np.any(applied[0] != 0) or not np.array_equal(applied[1:], command[:-1]):
        raise ValueError("Applied voltage is not the previous command (actuator delay)")


def tracking_reward(d, q, reward=REWARDS[0], bad=REWARD_BAD):
    """Reward of the rated-current-normalized errors d and q, without the trip penalty.

    l1: -(|d| + |q|), at most 0. sigmoid: sigma(r_d) + sigma(r_q) with
    r = -ln(19) (2 |e| / bad - 1), between 0 and 1.9: good tracking is rewarded instead of
    bad tracking punished, so a value of zero is the worst case, not the best.
    """
    if reward == "l1":
        return -(np.abs(d) + np.abs(q))
    if reward != "sigmoid":
        raise ValueError(f"Unknown reward {reward!r}")
    scaled = [-np.log(19.0) * (2.0 * np.abs(axis) / bad - 1.0) for axis in (d, q)]
    return sum(1.0 / (1.0 + np.exp(-value)) for value in scaled)


def episode_transitions(episode, penalty=OVERCURRENT_PENALTY, reward=REWARDS[0],
                        bad=REWARD_BAD):
    """(obs, action, reward, next_obs, done) arrays for every ISR with a logged successor.

    The reward (tracking_reward) is taken on the rated-current-normalized errors after the
    action: (ref_k - i_{k+1}) / I_rated, where obs[k,0] + obs[k,4] is ref_k / I_rated and
    obs[k+1,4] is i_{k+1} / I_rated (same for q). The reference the action was chosen for
    is used, also across a setpoint switch. The end of a complete episode is a truncation,
    like the speed limit of a free shaft and a DC-link overvoltage: the last ISR has no
    successor and starts no transition. The transition into an overcurrent or phase-sum
    trip is terminal (no bootstrap) and gets the penalty.
    """
    now, after = episode.obs[:-1], episode.obs[1:]
    d = now[:, 0] + now[:, 4] - after[:, 4]
    q = now[:, 2] + now[:, 5] - after[:, 5]
    done = np.zeros(now.shape[0], dtype=np.float32)
    if episode.penalized and done.size:
        done[-1] = 1.0
    reward = (tracking_reward(d, q, reward, bad) + penalty * done).astype(np.float32)
    return now, episode.actions[:-1], reward, after, done


def episode_metrics(episode, penalty=OVERCURRENT_PENALTY, reward=REWARDS[0], bad=REWARD_BAD):
    """Tracking metrics of one episode for progress logs and the evaluation report."""
    now, _, reward, after, _ = episode_transitions(episode, penalty, reward, bad)
    d = now[:, 0] + now[:, 4] - after[:, 4]
    q = now[:, 2] + now[:, 5] - after[:, 5]
    mae = [float(np.abs(axis).mean() * RATED_CURRENT_A) if axis.size else float("nan")
           for axis in (d, q)]
    return {
        "speed_rpm": episode.speed_rpm,
        "samples": int(episode.obs.shape[0]),
        "return": float(reward.sum()),
        "mae_A": mae,
        "tripped": episode.tripped,
        "termination": episode.termination,
        "limited": episode.limited,
        "sign_flips": action_sign_flips(episode.actions),
    }


def action_sign_flips(actions):
    """Fraction of ISRs in which an action changes its sign, the larger of the two axes.

    A controller that tracks changes the sign of its action a few times per reference; one
    that chatters between the voltage limits changes it in almost every ISR.
    """
    if actions.shape[0] < 2:
        return 0.0
    sign = np.sign(actions)
    return float(np.mean(sign[1:] != sign[:-1], axis=0).max())


class ReplayBuffer:
    """Preallocated ring buffer of transitions; a sweep episode alone adds 100,000."""

    def __init__(self, capacity, batch_size=BATCH_SIZE):
        if capacity < 1:
            raise ValueError("Replay capacity must be positive")
        if batch_size < 1:
            raise ValueError("Batch size must be positive")
        self.capacity = int(capacity)
        self.batch_size = int(batch_size)
        self.size = 0
        self.position = 0
        # All transitions ever appended: tells a reader with its own copy of the buffer
        # (pmsm_learner_jax.ReplayMirror) how many are new.
        self.written = 0
        self.obs = np.zeros((self.capacity, OBSERVATIONS), dtype=np.float32)
        self.action = np.zeros((self.capacity, 2), dtype=np.float32)
        self.reward = np.zeros(self.capacity, dtype=np.float32)
        self.next_obs = np.zeros((self.capacity, OBSERVATIONS), dtype=np.float32)
        self.done = np.zeros(self.capacity, dtype=np.float32)

    def __len__(self):
        return self.size

    def extend(self, obs, action, reward, next_obs, done):
        """Append transitions in order, overwriting the oldest ones when full."""
        columns = [np.asarray(c)[-self.capacity:] for c in (obs, action, reward, next_obs, done)]
        count = columns[0].shape[0]
        index = (self.position + np.arange(count)) % self.capacity
        for target, source in zip((self.obs, self.action, self.reward, self.next_obs, self.done),
                                  columns, strict=True):
            target[index] = source
        self.position = int((self.position + count) % self.capacity)
        self.size = min(self.capacity, self.size + count)
        self.written += count

    COLUMNS = ("obs", "action", "reward", "next_obs", "done")

    def newest(self, limit):
        """The newest `limit` transitions, oldest first, as a dict of arrays."""
        count = min(self.size, int(limit))
        index = (self.position - count + np.arange(count)) % self.capacity
        return {name: getattr(self, name)[index] for name in self.COLUMNS}

    def save(self, path, limit=REPLAY_CHECKPOINT_TRANSITIONS):
        """Write the newest transitions next to the networks of a checkpoint."""
        np.savez(path, **self.newest(limit))

    def load(self, path):
        """Append the transitions of a saved buffer; returns how many."""
        with np.load(path) as saved:
            columns = [saved[name] for name in self.COLUMNS]
        shapes = [(OBSERVATIONS,), (2,), (), (OBSERVATIONS,), ()]
        count = columns[0].shape[0]
        for column, shape in zip(columns, shapes, strict=True):
            if column.shape != (count, *shape) or not np.isfinite(column).all():
                raise ValueError(f"{path} is not a replay buffer of this actor")
        self.extend(*columns)
        return count

    def sample(self, rng, steps):
        """Yield `steps` uniformly sampled minibatches as float32 tensors."""
        if self.size == 0:
            raise ValueError("Replay buffer is empty")
        for _ in range(steps):
            index = rng.integers(0, self.size, size=self.batch_size)
            yield tuple(torch.from_numpy(column[index]) for column in
                        (self.obs, self.action, self.reward, self.next_obs, self.done))


def train_pmsm_ddpg(actor, critic, actor_target, critic_target, actor_optimizer,
                    critic_optimizer, replay, rng, steps, train_actor=True):
    """DDPG: MSE critic on gamma 0.95 targets, -Q actor loss, Polyak targets.

    train_actor=False updates the critic only: it learns the values of the actor as it is
    (--critic-only-episodes)."""
    critic_loss = actor_loss = torch.tensor(float("nan"))
    for obs, action, reward, next_obs, done in replay.sample(rng, steps):
        with torch.no_grad():
            next_q = critic_target(torch.cat((next_obs, actor_target(next_obs)), 1))
            expected = reward + GAMMA * (1 - done) * next_q.squeeze(1)
        predicted = critic(torch.cat((obs, action), 1)).squeeze(1)
        critic_loss = nn.functional.mse_loss(predicted, expected)
        critic_optimizer.zero_grad()
        critic_loss.backward()
        critic_optimizer.step()
        if train_actor:
            actor_loss = -critic(torch.cat((obs, actor(obs)), 1)).mean()
            actor_optimizer.zero_grad()
            actor_loss.backward()
            actor_optimizer.step()
            soft_update(actor_target, actor, TAU)
        soft_update(critic_target, critic, TAU)
    return float(critic_loss.detach()), float(actor_loss.detach())


def train_pmsm_td3(actor, critics, actor_target, critic_targets, actor_optimizer,
                   critic_optimizer, replay, rng, steps, train_actor=True):
    """TD3 (Fujimoto et al. 2018) with the pmsm_td3 export hyperparameters.

    Clipped double Q (min of two target critics), target policy smoothing
    (N(0, 0.2) clipped to 0.5, next action clipped to [-1, 1]), actor and all
    target networks updated every POLICY_DELAY critic updates.
    """
    critic_loss = actor_loss = torch.tensor(float("nan"))
    for step, (obs, action, reward, next_obs, done) in enumerate(replay.sample(rng, steps), 1):
        with torch.no_grad():
            noise = (torch.randn_like(action) * TARGET_NOISE_SIGMA).clamp(
                -TARGET_NOISE_CLIP, TARGET_NOISE_CLIP)
            next_action = (actor_target(next_obs) + noise).clamp(-1.0, 1.0)
            next_input = torch.cat((next_obs, next_action), 1)
            next_q = torch.min(*(target(next_input) for target in critic_targets))
            expected = reward + GAMMA * (1 - done) * next_q.squeeze(1)
        current = torch.cat((obs, action), 1)
        critic_loss = sum(nn.functional.mse_loss(critic(current).squeeze(1), expected)
                          for critic in critics)
        critic_optimizer.zero_grad()
        critic_loss.backward()
        critic_optimizer.step()
        if step % POLICY_DELAY == 0:
            if train_actor:
                actor_loss = -critics[0](torch.cat((obs, actor(obs)), 1)).mean()
                actor_optimizer.zero_grad()
                actor_loss.backward()
                actor_optimizer.step()
            for target, source in zip(critic_targets, critics, strict=True):
                soft_update(target, source, TAU)
            soft_update(actor_target, actor, TAU)
    return float(critic_loss.detach()), float(actor_loss.detach())


class PMSMDDPGLearner:
    """DDPG for the IEMDC 9-observation PMSM current controller.

    Actor 9-64-2 (fixed by firmware), critic 11-64-64-1, Adam (actor 1e-4, critic 1e-3), tau 0.005,
    gamma 0.95, constant Gaussian action noise clipped to [-1, 1] on R5.
    """

    name = "pmsm_ddpg"
    upload_target = "pmsm_ddpg"  # firmware NN target the policy is uploaded to
    prefix = PREFIX
    plots = (("id_ref", "id"), ("iq_ref", "iq"), ("vd_cmd", "vq_cmd", "vd", "vq"),
             ("action_d", "action_q"), ("speed_rpm", "saturated"), UPLOAD_PLOT)

    def __init__(self, args):
        self.noise_sigma = args.noise_sigma
        self.overcurrent_penalty = getattr(args, "overcurrent_penalty", OVERCURRENT_PENALTY)
        self.reward = getattr(args, "reward", REWARDS[0])
        self.reward_bad = getattr(args, "reward_bad", REWARD_BAD)
        self.actor = make_pmsm_actor()
        self.critic = make_pmsm_critic()
        self.actor_optimizer = torch.optim.Adam(
            self.actor.parameters(), lr=getattr(args, "actor_learning_rate", ACTOR_LEARNING_RATE))
        self.critic_optimizer = torch.optim.Adam(self.critic.parameters(), lr=1e-3)
        self.sync_targets()

    @property
    def policy(self):
        return self.actor

    def networks(self):
        """Checkpoint file name -> network; the actor is network.pt."""
        return {"network.pt": self.actor, "critic.pt": self.critic}

    def sync_targets(self):
        self.actor_target = copy.deepcopy(self.actor)
        self.critic_target = copy.deepcopy(self.critic)

    def load_checkpoint(self, path):
        """Start from the run directory of a previous run of the same algorithm.

        Actor and critics are loaded together. An actor without its critics would be
        pulled away from its policy by the first updates of an untrained critic.
        """
        path = Path(path)
        networks = self.networks()
        missing = [name for name in networks if not (path / name).is_file()]
        if missing:
            raise FileNotFoundError(
                f"Checkpoint {path} lacks {', '.join(missing)}; use the run directory of a "
                f"{self.name} run")
        for name, network in networks.items():
            network.load_state_dict(torch.load(path / name, weights_only=True))
        self.sync_targets()
        return list(networks)

    def transitions(self, episode):
        return episode_transitions(episode, self.overcurrent_penalty, self.reward,
                                   self.reward_bad)

    def metrics(self, episode):
        return episode_metrics(episode, self.overcurrent_penalty, self.reward, self.reward_bad)

    def zero_actor_output(self):
        """Start with an actor that commands 0 V for every input (--actor-output-zero).

        The default initialization gives the output an offset at zero input (seed 1: -2.2 V
        and +5.7 V; above 2.8 V in about half of the seeds), and 2.8 V of constant voltage
        reach the 5 A trip at standstill. Only the output layer is zeroed. The hidden layer
        keeps its random weights, so its activations are not zero and the output weights get
        a gradient from the first update on; a network of zeros in both layers could only
        learn its output bias.
        """
        output = [layer for layer in self.actor if isinstance(layer, nn.Linear)][-1]
        with torch.no_grad():
            output.weight.zero_()
            output.bias.zero_()
        self.sync_targets()

    def update(self, replay, rng, steps, train_actor=True):
        critic_loss, actor_loss = train_pmsm_ddpg(
            self.actor, self.critic, self.actor_target, self.critic_target,
            self.actor_optimizer, self.critic_optimizer, replay, rng, steps, train_actor)
        return {"critic_loss": critic_loss, "actor_loss": actor_loss}

    def save(self, directory):
        for name, network in self.networks().items():
            torch.save(network.state_dict(), directory / name)

    def load_actor_csv(self, directory):
        """Load an externally trained actor from layer CSVs in uz_nn order.

        Accepts the names of this trainer's export (layer1_weights.csv, ...) and of the
        IEMDC reference (ac_layer1_weights.csv, ..., ac_layer_out_bias.csv). There are no
        critics, so such an actor can be evaluated but not trained further.
        """
        directory = Path(directory)
        layers = [layer for layer in self.actor if isinstance(layer, nn.Linear)]
        for names in ACTOR_CSV_NAMES:
            if all((directory / f"{name}_{kind}.csv").is_file()
                   for name in names for kind in ("weights", "bias")):
                break
        else:
            raise FileNotFoundError(
                f"{directory} holds no actor: expected layer1/layer2 or ac_layer1/ac_layer_out "
                "_weights.csv and _bias.csv")
        with torch.no_grad():
            for layer, name in zip(layers, names, strict=True):
                weights = read_csv_values(directory / f"{name}_weights.csv")
                bias = read_csv_values(directory / f"{name}_bias.csv")
                if (weights.size, bias.size) != (layer.in_features * layer.out_features,
                                                 layer.out_features):
                    raise ValueError(
                        f"{name}: {weights.size} weights and {bias.size} biases do not fit "
                        f"the {layer.in_features}-{layer.out_features} layer of the firmware "
                        "actor")
                # uz_nn stores [input, neuron], PyTorch Linear stores [neuron, input].
                layer.weight.copy_(torch.from_numpy(
                    weights.reshape(layer.in_features, layer.out_features).T.copy()))
                layer.bias.copy_(torch.from_numpy(bias))
        self.sync_targets()
        return [f"{name}_{kind}.csv" for name in names for kind in ("weights", "bias")]


class PMSMTD3Learner(PMSMDDPGLearner):
    """TD3 for the same firmware actor: twin 11-64-64-1 critics, clipped double Q,
    target policy smoothing (0.2, clip 0.5), actor/target updates every 2nd critic
    update, Adam 1e-3, tau 0.005, gamma 0.95. Collection, rewards and upload are
    identical to PMSM DDPG; only the host update differs.
    """

    name = "pmsm_td3"
    upload_target = "pmsm_ddpg"

    def __init__(self, args):
        self.critic2 = make_pmsm_critic()
        super().__init__(args)
        self.critic_optimizer = torch.optim.Adam(
            [*self.critic.parameters(), *self.critic2.parameters()], lr=1e-3)

    def networks(self):
        return {**super().networks(), "critic2.pt": self.critic2}

    def sync_targets(self):
        super().sync_targets()
        self.critic2_target = copy.deepcopy(self.critic2)

    def update(self, replay, rng, steps, train_actor=True):
        critic_loss, actor_loss = train_pmsm_td3(
            self.actor, (self.critic, self.critic2), self.actor_target,
            (self.critic_target, self.critic2_target), self.actor_optimizer,
            self.critic_optimizer, replay, rng, steps, train_actor)
        return {"critic_loss": critic_loss, "actor_loss": actor_loss}
