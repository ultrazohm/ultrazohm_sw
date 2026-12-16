"""PMSM learner checks: episode validation, rewards, replay buffer and host updates."""

import re
from types import SimpleNamespace

import numpy as np
import polars as pl
import pytest
import torch

import pmsm_bench
import pmsm_learner as pmsm
from learners import LEARNERS
from pmsm_learner import (
    CHANNELS, DC_OVERVOLTAGE, EVALUATION, OBSERVABLES, OVERCURRENT, PHASE_SUM, PLANT_REAL, PLANT_SWMODEL,
    PLATFORM_STATE, PREFIX, RATED_CURRENT_A, RATED_SPEED_RPM, SPEED_LIMIT, STATE_ABORTED,
    STATE_DONE, STATE_RUN, STATE_TRIPPED, SWEEP_TRAINING, TRAINING, U_MAX_V, PMSMDDPGLearner,
    PMSMTD3Learner, ReplayBuffer, check_no_jump, episode_metrics, episode_steps,
    episode_transitions, is_training, setpoint_steps, validated_episode,
)
from pt1_learner import layer_shapes, parameters
from test_pt1_learner import forward
from update_parameters_prototype import ROOT, TARGETS, feedback_slots, network_info

FIRMWARE = ROOT / "vitis/software/Baremetal/src"
EXAMPLES = FIRMWARE / "uz/uz_exported_actor/examples"
ARGS = SimpleNamespace(noise_sigma=0.1, overcurrent_penalty=-30.0)


def no_jump_reference(setpoints, mode):
    """References of a whole episode along the inclined sine, as the sequencer moves them."""
    steps, segment = episode_steps(mode), setpoint_steps(mode)
    transition = segment // 2
    z = np.arange(transition) / transition
    shape = (z - np.sin(2 * np.pi * z) / (2 * np.pi))[:, None]
    reference = np.zeros((steps, 2))
    present = np.zeros(2)
    starts = [(first, setpoints[first // segment]) for first in range(0, steps, segment)
              if first < steps - 1 - transition] + [(steps - 1 - transition, np.zeros(2))]
    for (first, target), (end, _) in zip(starts, [*starts[1:], (steps, None)]):
        moving = min(transition, end - first)
        reference[first:first + moving] = present + (target - present) * shape[:moving]
        reference[first + moving:end] = target
        present = reference[end - 1]
    return reference


def pmsm_episode(mode=TRAINING, plant=PLANT_SWMODEL, sigma=0.1, seed=0, isr_start=65000,
                 samples=None, termination=0, state=None, speed=300.0, no_jump=False):
    """Rows of one episode as the sequencer logs them, with consistent signals.

    samples shortens the episode; termination sets the code of the last ISR and puts its
    current above the trip level; state overrides the state of the last ISR (abort);
    no_jump moves the references along the inclined sine.
    """
    rng = np.random.default_rng(seed)
    steps = episode_steps(mode)
    count = steps if samples is None else samples
    f32 = np.float32
    segments = -(-steps // setpoint_steps(mode))
    setpoints = rng.uniform(-2, 2, (segments, 2))
    if no_jump:
        reference = no_jump_reference(setpoints, mode)[:count].astype(f32)
    else:
        reference = np.repeat(setpoints, setpoint_steps(mode), axis=0)[:count].astype(f32)
    current = rng.uniform(-1.5, 1.5, (count, 2)).astype(f32)
    phase = np.zeros((count, 3), dtype=f32)
    if plant == PLANT_REAL:
        phase[:, 0] = current[:, 0]
        phase[:, 1] = -current[:, 0]
    if termination == OVERCURRENT:
        current[-1] = (5.5, 0.5)
        if plant == PLANT_REAL:
            phase[-1] = (5.5, -5.5, 0.0)
    command = rng.uniform(-10, 10, (count, 2)).astype(f32)
    applied = np.vstack((np.zeros((1, 2), dtype=f32), command[:-1]))
    speed_rpm = np.full(count, speed, dtype=f32)
    obs = np.column_stack((
        (reference[:, 0] - current[:, 0]) / f32(RATED_CURRENT_A), rng.uniform(-1, 1, count),
        (reference[:, 1] - current[:, 1]) / f32(RATED_CURRENT_A), rng.uniform(-1, 1, count),
        current / f32(RATED_CURRENT_A), speed_rpm / f32(RATED_SPEED_RPM),
        applied / f32(U_MAX_V))).astype(f32)
    states = np.full(count, STATE_RUN, dtype=f32)
    if state is not None:
        states[-1] = state
    elif termination == SPEED_LIMIT:
        states[-1] = STATE_DONE
    elif termination:
        states[-1] = STATE_TRIPPED
    elif count == steps:
        states[-1] = STATE_DONE
    terminated = np.zeros(count, dtype=f32)
    terminated[-1] = termination
    columns = {
        "sample": np.arange(1, count + 1),
        **{f"obs_{i}": obs[:, i] for i in range(9)},
        "action_d": rng.uniform(-1, 1, count), "action_q": rng.uniform(-1, 1, count),
        "noise_sigma": np.full(count, sigma if is_training(mode) else 0.0),
        "isr": (isr_start + np.arange(count)) % 65536,
        "episode_step": np.arange(count), "terminated": terminated,
        "id_ref": reference[:, 0], "iq_ref": reference[:, 1],
        "id": current[:, 0], "iq": current[:, 1],
        "vd_cmd": command[:, 0], "vq_cmd": command[:, 1],
        "vd": applied[:, 0], "vq": applied[:, 1],
        "saturated": np.zeros(count), "speed_rpm": speed_rpm, "mode": np.full(count, mode),
        "ia": phase[:, 0], "ib": phase[:, 1], "ic": phase[:, 2],
        "v_dc": np.full(count, 48.0 if plant == PLANT_REAL else 0.0),
        "plant": np.full(count, plant), "state": states, "reject": np.zeros(count),
    }
    assert tuple(columns) == CHANNELS
    data = {f"{PREFIX}{name}": np.asarray(values, dtype=f32) for name, values in columns.items()}
    data[PLATFORM_STATE] = np.full(count, 2, dtype=f32)
    return pl.DataFrame(data)


def altered(data, name, values):
    return data.with_columns(pl.Series(f"{PREFIX}{name}", values, dtype=pl.Float32))


def column(data, name):
    return data[f"{PREFIX}{name}"].to_numpy().copy()


@pytest.mark.parametrize("mode", [TRAINING, EVALUATION])
@pytest.mark.parametrize("plant", [PLANT_SWMODEL, PLANT_REAL])
def test_complete_episode_is_accepted_on_both_plants(mode, plant):
    episode = validated_episode(pmsm_episode(mode, plant), 0.1, mode, plant)
    assert episode.complete and not episode.tripped
    assert episode.obs.shape == (100, 9) and episode.actions.shape == (100, 2)
    assert episode.obs.dtype == np.float32
    assert (episode.mode, episode.plant, episode.speed_rpm) == (mode, plant, 300.0)


def test_transitions_drop_the_last_isr_and_use_post_action_l1_reward():
    data = pmsm_episode()
    episode = validated_episode(data, 0.1, TRAINING, PLANT_SWMODEL)
    obs, action, reward, next_obs, done = episode_transitions(episode)
    assert obs.shape == (99, 9) and action.shape == (99, 2) and next_obs.shape == (99, 9)
    np.testing.assert_array_equal(next_obs[:-1], obs[1:])
    # Reference of the acting ISR minus the current of the next ISR, per rated current.
    reference = np.column_stack((column(data, "id_ref"), column(data, "iq_ref")))
    current = np.column_stack((column(data, "id"), column(data, "iq")))
    expected = -np.abs(reference[:-1] - current[1:]).sum(axis=1) / RATED_CURRENT_A
    np.testing.assert_allclose(reward, expected, atol=1e-6)
    assert not done.any()


def test_reward_is_zero_only_for_perfect_tracking():
    obs = np.zeros((3, 9), dtype=np.float32)
    obs[:, 4] = 0.25  # id constant at its reference
    episode = pmsm.Episode(obs, np.zeros((3, 2), np.float32), TRAINING, PLANT_SWMODEL,
                           STATE_DONE, 0, 0.0)
    assert not episode_transitions(episode)[2].any()
    obs[1, 5] = 0.125  # iq leaves its zero reference by 1 A after the first action
    obs[1, 2] = -0.125
    reward = episode_transitions(episode)[2]
    assert reward[0] == pytest.approx(-0.125) and reward[1] == 0


@pytest.mark.parametrize("plant", [PLANT_SWMODEL, PLANT_REAL])
def test_trip_ends_the_episode_with_a_penalized_terminal_transition(plant):
    data = pmsm_episode(plant=plant, samples=40, termination=OVERCURRENT)
    episode = validated_episode(data, 0.1, TRAINING, plant)
    assert episode.tripped and not episode.complete and episode.state == STATE_TRIPPED
    _, _, reward, _, done = episode_transitions(episode, penalty=-30.0)
    assert done.tolist() == [0.0] * 38 + [1.0]
    plain = episode_transitions(episode, penalty=0.0)[2]
    np.testing.assert_allclose(reward - plain, -30.0 * done, atol=1e-5)
    metrics = episode_metrics(episode, -30.0)
    assert metrics["tripped"] and metrics["samples"] == 40
    assert metrics["return"] == pytest.approx(float(reward.sum()))


def test_phase_sum_trip_is_terminal_without_a_current_above_the_limit():
    data = pmsm_episode(plant=PLANT_REAL, samples=12, termination=PHASE_SUM)
    episode = validated_episode(data, 0.1, TRAINING, PLANT_REAL)
    assert episode.termination == PHASE_SUM and episode.tripped
    assert episode_transitions(episode)[4][-1] == 1.0


def test_trip_in_the_first_isr_leaves_no_transition():
    data = pmsm_episode(samples=1, termination=OVERCURRENT)
    episode = validated_episode(data, 0.1, TRAINING, PLANT_SWMODEL)
    assert all(part.shape[0] == 0 for part in episode_transitions(episode))
    assert np.isnan(episode_metrics(episode)["mae_A"]).all()


def test_free_shaft_speed_limit_ends_the_episode_without_trip_or_penalty():
    data = pmsm_episode(plant=PLANT_REAL, samples=40, termination=SPEED_LIMIT)
    episode = validated_episode(data, 0.1, TRAINING, PLANT_REAL)
    assert episode.truncated and episode.complete and not episode.tripped
    _, _, reward, _, done = episode_transitions(episode, penalty=-30.0)
    assert done.tolist() == [0.0] * 39 and reward.min() > -30.0
    assert not episode_metrics(episode, -30.0)["tripped"]
    # The flag belongs to an episode that is done, not to a trip.
    with pytest.raises(ValueError, match="Speed-limit flag"):
        validated_episode(altered(data, "state", [STATE_RUN] * 39 + [STATE_ABORTED]), 0.1,
                          TRAINING, PLANT_REAL)


def test_free_shaft_may_move_the_q_reference_to_its_mirror_image_inside_a_segment():
    data = pmsm_episode(plant=PLANT_REAL)
    drawn = column(data, "iq_ref").copy()
    current = column(data, "iq")

    def with_reference(reference):
        error = (reference - current) / np.float32(RATED_CURRENT_A)
        return altered(altered(data, "iq_ref", reference), "obs_2", error)

    # Transition from the drawn reference to its mirror image, as the firmware does it.
    reference = drawn.copy()
    reference[20:40] = drawn[20:40] * np.linspace(1, -1, 20, dtype=np.float32)
    reference[40:50] = -drawn[40:50]
    assert validated_episode(with_reference(reference), 0.1, TRAINING, PLANT_REAL).complete
    # Never beyond the drawn reference or its mirror image.
    reference[30] = 1.5 * drawn[30]
    with pytest.raises(ValueError, match="Reference changed"):
        validated_episode(with_reference(reference), 0.1, TRAINING, PLANT_REAL)


def test_no_jump_episodes_are_accepted_only_with_the_option():
    for mode in (TRAINING, EVALUATION, SWEEP_TRAINING):
        data = pmsm_episode(mode, PLANT_REAL, no_jump=True)
        assert validated_episode(data, 0.1, mode, PLANT_REAL, no_jump=True).complete
        with pytest.raises(ValueError, match="Reference changed inside"):
            validated_episode(data, 0.1, mode, PLANT_REAL)
        # A firmware that ignores RL-No-Jump is noticed.
        with pytest.raises(ValueError, match="start and end with references of 0 A"):
            validated_episode(pmsm_episode(mode, PLANT_REAL), 0.1, mode, PLANT_REAL, no_jump=True)
    tripped = pmsm_episode(plant=PLANT_REAL, samples=40, termination=OVERCURRENT, no_jump=True)
    assert validated_episode(tripped, 0.1, TRAINING, PLANT_REAL, no_jump=True).tripped


@pytest.mark.parametrize("row, message", [
    (60, "Reference jumps"), (40, "Reference changed after"), (99, "start and end")])
def test_no_jump_episode_with_a_wrong_reference_is_rejected(row, message):
    data = pmsm_episode(plant=PLANT_REAL, no_jump=True)
    reference = column(data, "id_ref")
    reference[row] += np.float32({60: -np.sign(reference[row]) * 1.5, 40: 1e-3, 99: 0.01}[row])
    if abs(reference[row]) > 2:
        reference[row] = 0
    error = (reference - column(data, "id")) / np.float32(RATED_CURRENT_A)
    moved = altered(altered(data, "id_ref", reference), "obs_0", error)
    with pytest.raises(ValueError, match=message):
        validated_episode(moved, 0.1, TRAINING, PLANT_REAL, no_jump=True)


def test_no_jump_allows_the_fast_reversal_on_a_free_shaft_only_for_the_q_reference():
    samples, mirror = 2000, 250
    z = np.arange(mirror) / mirror
    reference = np.full((samples, 2), 2.0)
    reference[:500] *= (np.arange(500) / 500)[:, None]
    reversal = 2.0 - 4.0 * (z - np.sin(2 * np.pi * z) / (2 * np.pi))
    for axis, accepted in ((1, True), (0, False)):
        moved = reference.copy()
        moved[600:600 + mirror, axis] = reversal
        moved[600 + mirror:, axis] = -2.0
        if accepted:
            check_no_jump(moved, SWEEP_TRAINING, complete=False)
        else:
            with pytest.raises(ValueError, match="Reference jumps"):
                check_no_jump(moved, SWEEP_TRAINING, complete=False)


def test_dc_link_overvoltage_is_a_trip_without_penalty():
    data = pmsm_episode(plant=PLANT_REAL, samples=40, termination=DC_OVERVOLTAGE)
    episode = validated_episode(data, 0.1, TRAINING, PLANT_REAL)
    # The platform was stopped: the trainer re-arms and repeats the episode.
    assert episode.tripped and not episode.complete and episode.state == STATE_TRIPPED
    assert not episode.penalized and not episode.truncated
    _, _, reward, _, done = episode_transitions(episode, penalty=-30.0)
    assert done.tolist() == [0.0] * 39 and reward.min() > -30.0
    metrics = episode_metrics(episode, -30.0)
    assert metrics["tripped"] and metrics["termination"] == DC_OVERVOLTAGE


def test_aborted_episode_is_reported_as_such():
    data = pmsm_episode(samples=30, state=STATE_ABORTED)
    episode = validated_episode(data, 0.1, TRAINING, PLANT_SWMODEL)
    assert episode.state == STATE_ABORTED and not episode.complete and not episode.tripped


def test_sweep_episode_layout(monkeypatch):
    monkeypatch.setattr(pmsm, "SWEEP_SETPOINT_STEPS", 30)
    monkeypatch.setattr(pmsm, "SWEEP_STEPS", 600)
    data = pmsm_episode(SWEEP_TRAINING)
    episode = validated_episode(data, 0.1, SWEEP_TRAINING, PLANT_SWMODEL)
    assert episode.obs.shape[0] == 600 and episode.complete
    reference = column(data, "id_ref")
    assert len(set(reference.tolist())) == 20
    reference[45] += 0.5  # with the matching observation: only the timing is wrong
    moved = _shift(altered(data, "id_ref", reference), "obs_0", 45, 0.5 / RATED_CURRENT_A)
    with pytest.raises(ValueError, match="inside a setpoint segment"):
        validated_episode(moved, 0.1, SWEEP_TRAINING, PLANT_SWMODEL)


def _shift(data, name, index, delta):
    values = column(data, name)
    values[index] += delta
    return altered(data, name, values)


INVALID = {
    "missing sample": lambda d: d.filter(pl.col(f"{PREFIX}sample") != 50),
    "isr gap": lambda d: _shift(d, "isr", slice(60, None), 1),
    "wrong noise": lambda d: altered(d, "noise_sigma", np.full(100, 0.2)),
    "action range": lambda d: _shift(d, "action_d", 3, 2.5),
    "episode step": lambda d: _shift(d, "episode_step", 10, 1),
    "wrong mode": lambda d: altered(d, "mode", np.full(100, 2.0)),
    "wrong plant": lambda d: altered(d, "plant", np.full(100, 2.0)),
    "not a number": lambda d: _shift(d, "obs_1", 5, np.nan),
    "current not observed": lambda d: _shift(d, "id", 7, 0.5),
    "reference range": lambda d: altered(d, "id_ref", np.full(100, 2.5)),
    "command radius": lambda d: _shift(d, "vd_cmd", 99, 40.0),
    "actuator delay": lambda d: _shift(d, "vd", 20, 0.25),
    "ends inside": lambda d: altered(d, "state", np.full(100, 1.0)),
    "early termination flag": lambda d: _shift(d, "terminated", 10, 1.0),
    "untripped overcurrent": lambda d: _shift(_shift(d, "id", 99, 6.0), "obs_4", 99, 0.75),
    "phase current in model": lambda d: _shift(d, "ia", 4, 0.1),
    "done too early": lambda d: d.head(60).with_columns(
        pl.when(pl.col(f"{PREFIX}sample") == 60).then(2.0).otherwise(pl.col(f"{PREFIX}state"))
        .cast(pl.Float32).alias(f"{PREFIX}state")),
}


@pytest.mark.parametrize("kind", list(INVALID))
def test_reject_invalid_episodes(kind):
    data = INVALID[kind](pmsm_episode())
    with pytest.raises(ValueError):
        validated_episode(data, 0.1, TRAINING, PLANT_SWMODEL)


def test_evaluation_episodes_must_be_greedy():
    with pytest.raises(ValueError, match="noise_sigma"):
        validated_episode(pmsm_episode(TRAINING).with_columns(
            pl.lit(2.0).cast(pl.Float32).alias(f"{PREFIX}mode")), 0.1, EVALUATION, PLANT_SWMODEL)
    validated_episode(pmsm_episode(EVALUATION), 0.3, EVALUATION, PLANT_SWMODEL)


def macro(header, name):
    text = (FIRMWARE / header).read_text()
    return re.search(rf"#define {name} +\(?([-0-9.eEfU]+)", text).group(1).rstrip("fU")


def test_host_constants_match_the_firmware_headers():
    config = "uz/uz_exported_actor/examples/pmsm_ddpg/pmsm_ddpg_config.h"
    assert float(macro(config, "PMSM_DDPG_RATED_CURRENT_A")) == RATED_CURRENT_A
    assert float(macro(config, "PMSM_DDPG_RATED_SPEED_RPM")) == RATED_SPEED_RPM
    assert float(macro(config, "PMSM_DDPG_DC_VOLTAGE_V")) / 3 ** 0.5 == pytest.approx(U_MAX_V)
    # Software model: motor-database values of the AM8141.
    assert float(macro(config, "PMSM_DDPG_RESISTANCE_OHM")) == 0.51
    assert float(macro(config, "PMSM_DDPG_LD_HENRY")) == 1.75e-3
    replay = "uz/uz_exported_actor/examples/uz_actor_pmsm_replay.h"
    for name, value in {
        "UZ_ACTOR_PMSM_OBSERVATIONS": pmsm.OBSERVATIONS,
        "UZ_ACTOR_PMSM_STEPS_PER_EPISODE": pmsm.STEPS_PER_EPISODE,
        "UZ_ACTOR_PMSM_SETPOINT_STEPS": pmsm.SETPOINT_STEPS,
        "UZ_ACTOR_PMSM_SWEEP_REFERENCES": pmsm.SWEEP_REFERENCES,
        "UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS": pmsm.SWEEP_SETPOINT_STEPS,
        "UZ_ACTOR_PMSM_EVALUATION_SETPOINTS": pmsm.EVALUATION_SETPOINTS,
        "UZ_ACTOR_PMSM_MELODY_EIGHTHS": pmsm.MELODY_EIGHTHS,
        "UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS": pmsm.MELODY_EIGHTH_STEPS,
        "UZ_ACTOR_PMSM_REFERENCE_LIMIT_A": pmsm.REFERENCE_LIMIT_A,
        "UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM": pmsm.FREE_SHAFT_SOFT_SPEED_RPM,
        "UZ_ACTOR_PMSM_TRIP_CURRENT_A": pmsm.TRIP_CURRENT_A,
    }.items():
        assert float(macro(replay, name)) == value, name
    text = (FIRMWARE / replay).read_text()
    for name, value in {"UZ_PMSM_REPLAY_SWEEP_EVALUATION": pmsm.SWEEP_EVALUATION,
                        "UZ_PMSM_REPLAY_SWEEP_WARMUP": pmsm.SWEEP_WARMUP,
                        "UZ_PMSM_REPLAY_EXPLORE_MELODY": 2,
                        "UZ_PMSM_REPLAY_PLANT_REAL": PLANT_REAL,
                        "UZ_PMSM_REPLAY_STATE_ABORTED": STATE_ABORTED,
                        "UZ_PMSM_REPLAY_PHASE_SUM": PHASE_SUM,
                        "UZ_PMSM_REPLAY_REJECT_SPEED": pmsm.REJECT_SPEED,
                        "UZ_PMSM_REPLAY_REJECT_DC_VOLTAGE": max(pmsm.REJECT_REASONS)}.items():
        assert re.search(rf"\b{name} = {value}\b", text), name


def test_actor_export_matches_firmware_layout_and_upload_target():
    actor = pmsm.make_pmsm_actor()
    info = network_info("pmsm_ddpg")
    assert layer_shapes(actor) == [(layer["inputs"], layer["neurons"]) for layer in info["layers"]]
    assert TARGETS["pmsm_ddpg"] == ("pmsm_ddpg", 3)
    exported = parameters(actor)
    assert [len(layer["weights"]) for layer in exported] == [576, 128]
    observation = np.linspace(-1, 1, 9, dtype=np.float32)[None, :]
    expected = actor(torch.from_numpy(observation)).detach().numpy()
    np.testing.assert_allclose(forward(exported, observation, np.tanh), expected, atol=1e-6)


def test_channels_send_fields_and_buttons_exist_in_firmware_javascope():
    header = (FIRMWARE / "include/javascope.h").read_text()
    for name in OBSERVABLES:
        assert re.search(rf"^\s*{name},", header, re.MULTILINE), name
    # 35 training channels and five upload feedback channels fill the 40 slots.
    assert len(OBSERVABLES) == feedback_slots().start - 1 == 35
    labels = re.search(r"SND_FLD_ZEROVALUE=0,(.*?)SND_FLD_ENDMARKER", header, re.DOTALL).group(1)
    fields = [line.strip().rstrip(",") for line in labels.splitlines() if line.strip()]
    assert fields[0] == pmsm_bench.PRIME_MOVER_SPEED and fields[6] == pmsm_bench.PRIME_MOVER_ENABLE
    assert fields[7] == "RL-No-Jump"
    assert fields[20:] == ["NN-Layer", "NN-Type", "NN-Index", "NN-Value", "NN-Target",
                           "DDPG-Noise", "PMSM-Run", "RL-Seed", "RL-Ref-Limit", "RL-Explore",
                           "RL-Int-Gain", "RL-Song-Time"]
    buttons = re.search(r"MYBUTTONS_LABELS_ZEROVALUE=0,(.*?)MYBUTTONS_LABELS_ENDMARKER", header,
                        re.DOTALL).group(1).split(",")
    buttons = [name.strip() for name in buttons if name.strip()]
    assert buttons[8:] == ["rl_real", "nn_begin", "nn_finish"]
    assert buttons.index("rl_real") + 1 == pmsm_bench.BUTTON_RL_REAL


def test_replay_buffer_keeps_the_newest_transitions():
    replay = ReplayBuffer(5)
    with pytest.raises(ValueError, match="empty"):
        next(replay.sample(np.random.default_rng(0), 1))

    def block(start, count):
        index = np.arange(start, start + count, dtype=np.float32)
        return (np.repeat(index[:, None], 9, 1), np.repeat(index[:, None], 2, 1), index,
                np.repeat(index[:, None], 9, 1) + 0.5, np.zeros(count, np.float32))

    replay.extend(*block(0, 3))
    assert len(replay) == 3
    replay.extend(*block(3, 4))
    assert len(replay) == 5 and sorted(replay.reward.tolist()) == [2, 3, 4, 5, 6]
    replay.extend(*block(10, 8))  # more than the capacity at once: the last five stay
    assert sorted(replay.reward.tolist()) == [13, 14, 15, 16, 17]
    batch = next(replay.sample(np.random.default_rng(0), 1))
    assert [tuple(t.shape) for t in batch] == [(32, 9), (32, 2), (32,), (32, 9), (32,)]
    replay.batch_size = 256
    assert next(replay.sample(np.random.default_rng(0), 1))[0].shape == (256, 9)
    obs, action, reward, next_obs, _ = batch
    assert torch.equal(obs[:, 0], reward) and torch.equal(action[:, 0], reward)
    assert torch.equal(next_obs[:, 0], reward + 0.5)


def filled_replay(learner, episodes=3):
    replay = ReplayBuffer(1000)
    for seed in range(episodes):
        data = pmsm_episode(seed=seed, samples=60, termination=OVERCURRENT)
        replay.extend(*learner.transitions(validated_episode(data, 0.1, TRAINING, PLANT_SWMODEL)))
    return replay


def snapshot(network):
    return [p.detach().clone() for p in network.parameters()]


def changed(network, before):
    return any(not torch.equal(a, b) for a, b in zip(network.parameters(), before, strict=True))


def test_ddpg_update_trains_actor_critic_and_targets():
    torch.manual_seed(0)
    learner = PMSMDDPGLearner(ARGS)
    networks = (learner.actor, learner.critic, learner.actor_target, learner.critic_target)
    before = [snapshot(n) for n in networks]
    losses = learner.update(filled_replay(learner), np.random.default_rng(0), 5)
    assert all(np.isfinite(v) for v in losses.values())
    assert all(changed(n, b) for n, b in zip(networks, before, strict=True))


def test_td3_has_twin_critics_and_delays_actor_and_targets():
    torch.manual_seed(0)
    learner = LEARNERS["pmsm_td3"](ARGS)
    assert isinstance(learner, PMSMTD3Learner) and learner.upload_target == "pmsm_ddpg"
    replay = filled_replay(learner)
    delayed = (learner.actor, learner.actor_target, learner.critic_target,
               learner.critic2_target)
    before = [snapshot(n) for n in (learner.critic, learner.critic2, *delayed)]
    learner.update(replay, np.random.default_rng(0), 1)  # below POLICY_DELAY
    assert changed(learner.critic, before[0]) and changed(learner.critic2, before[1])
    assert not any(changed(n, b) for n, b in zip(delayed, before[2:], strict=True))
    learner.update(replay, np.random.default_rng(0), 2)
    assert all(changed(n, b) for n, b in zip(delayed, before[2:], strict=True))


@pytest.mark.parametrize("algorithm", ["pmsm_ddpg", "pmsm_td3"])
def test_checkpoint_round_trip(algorithm, tmp_path):
    torch.manual_seed(1)
    source = LEARNERS[algorithm](ARGS)
    source.save(tmp_path)
    expected = {"network.pt", "critic.pt"} | ({"critic2.pt"} if algorithm == "pmsm_td3" else set())
    assert {p.name for p in tmp_path.iterdir()} == expected
    torch.manual_seed(2)
    target = LEARNERS[algorithm](ARGS)
    assert changed(target.actor, snapshot(source.actor))
    assert set(target.load_checkpoint(tmp_path)) == expected
    for name, network in target.networks().items():
        assert not changed(network, snapshot(source.networks()[name])), name
    assert not changed(target.actor_target, snapshot(source.actor))
    with pytest.raises(FileNotFoundError, match="lacks network.pt"):
        target.load_checkpoint(tmp_path / "missing")


def test_checkpoint_needs_the_critics_of_the_algorithm(tmp_path):
    """An actor without trained critics would be degraded by the first host updates."""
    PMSMDDPGLearner(ARGS).save(tmp_path)
    with pytest.raises(FileNotFoundError, match=r"lacks critic2\.pt"):
        LEARNERS["pmsm_td3"](ARGS).load_checkpoint(tmp_path)
    (tmp_path / "critic.pt").unlink()
    with pytest.raises(FileNotFoundError, match=r"lacks critic\.pt"):
        PMSMDDPGLearner(ARGS).load_checkpoint(tmp_path)
    with pytest.raises(FileNotFoundError):
        PMSMDDPGLearner(ARGS).load_checkpoint(tmp_path / "network.pt")


def test_replay_buffer_saves_its_newest_transitions_and_loads_them_in_order(tmp_path):
    buffer = pmsm.ReplayBuffer(8)
    index = np.arange(12, dtype=np.float32)
    buffer.extend(np.tile(index[:, None], (1, 9)), np.tile(index[:, None], (1, 2)), index,
                  np.tile(index[:, None] + 1, (1, 9)), (index == 11).astype(np.float32))
    buffer.save(tmp_path / "replay.npz", limit=5)
    restored = pmsm.ReplayBuffer(100)
    assert restored.load(tmp_path / "replay.npz") == 5 and len(restored) == 5
    np.testing.assert_array_equal(restored.reward[:5], [7, 8, 9, 10, 11])
    np.testing.assert_array_equal(restored.obs[:5, 0], [7, 8, 9, 10, 11])
    np.testing.assert_array_equal(restored.next_obs[:5, 8], [8, 9, 10, 11, 12])
    np.testing.assert_array_equal(restored.done[:5], [0, 0, 0, 0, 1])


def test_replay_buffer_refuses_a_file_of_another_shape(tmp_path):
    np.savez(tmp_path / "replay.npz", obs=np.zeros((3, 7), np.float32),
             action=np.zeros((3, 2), np.float32), reward=np.zeros(3, np.float32),
             next_obs=np.zeros((3, 7), np.float32), done=np.zeros(3, np.float32))
    with pytest.raises(ValueError, match="not a replay buffer of this actor"):
        pmsm.ReplayBuffer(10).load(tmp_path / "replay.npz")


def test_action_sign_flips_tell_chatter_from_tracking():
    chatter = np.tile([[1.0, -0.5], [-1.0, -0.5]], (50, 1)).astype(np.float32)
    steady = np.full((100, 2), 0.3, np.float32)
    assert pmsm.action_sign_flips(chatter) == 1.0
    assert pmsm.action_sign_flips(steady) == 0.0
    assert pmsm.action_sign_flips(steady[:1]) == 0.0


def csv_actor(directory, names=("ac_layer1", "ac_layer_out"), hidden=64):
    """Layer files as on the IEMDC branch: C initializer lists with a trailing comma."""
    directory.mkdir()
    rng = np.random.default_rng(3)
    layers = [(rng.normal(size=(9, hidden)), rng.normal(size=hidden)),
              (rng.normal(size=(hidden, 2)), rng.normal(size=2))]
    for name, (weights, bias) in zip(names, layers, strict=True):
        (directory / f"{name}_weights.csv").write_text(
            ",\n".join(f"{value:.9g}f" for value in weights.flatten()) + ",\n")
        (directory / f"{name}_bias.csv").write_text(", ".join(f"{v:.9g}" for v in bias))
    return layers


def test_actor_csv_in_uz_nn_order_gives_the_same_network_output(tmp_path):
    (w1, b1), (w2, b2) = csv_actor(tmp_path / "actor")
    learner = pmsm.PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1))
    assert len(learner.load_actor_csv(tmp_path / "actor")) == 4
    obs = np.linspace(-1, 1, 9)
    expected = np.tanh(np.maximum(obs @ w1 + b1, 0) @ w2 + b2)  # uz_nn: y = x W + b
    with torch.no_grad():
        actual = learner.actor(torch.tensor(obs, dtype=torch.float32)).numpy()
    np.testing.assert_allclose(actual, expected, rtol=1e-4, atol=1e-5)
    with torch.no_grad():
        target = learner.actor_target(torch.tensor(obs, dtype=torch.float32)).numpy()
    np.testing.assert_array_equal(target, actual)


def test_actor_csv_of_another_network_size_is_refused(tmp_path):
    csv_actor(tmp_path / "actor", hidden=128)
    learner = pmsm.PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1))
    with pytest.raises(ValueError, match="1152 weights and 128 biases do not fit the 9-64"):
        learner.load_actor_csv(tmp_path / "actor")
    with pytest.raises(FileNotFoundError, match="holds no actor"):
        learner.load_actor_csv(tmp_path)


def test_warmup_controller_is_a_p_controller_on_the_two_current_errors():
    network = pmsm.make_warmup_controller()
    gain = pmsm.WARMUP_GAIN_V_PER_A * pmsm.RATED_CURRENT_A / pmsm.U_MAX_V
    assert sum(int((layer.weight != 0).sum()) for layer in (network[0], network[2])) == 8
    obs = torch.zeros(4, pmsm.OBSERVATIONS)
    obs[0, 0], obs[1, 0], obs[2, 2] = 0.1, -0.1, 0.05
    obs[3, 1], obs[3, 3:] = 5.0, 0.7  # everything but the two errors is ignored
    expected = torch.tensor([[0.1, 0.0], [-0.1, 0.0], [0.0, 0.05], [0.0, 0.0]]) * gain
    assert torch.allclose(network(obs), torch.tanh(expected), atol=1e-6)
    # 1 A of error commands 5.8333 V before the tanh compression.
    volts = torch.atanh(network(torch.tensor([[1 / 8, 0, 0, 0, 0, 0, 0, 0, 0.0]]))[0, 0]).detach()
    assert float(volts) * pmsm.U_MAX_V == pytest.approx(pmsm.WARMUP_GAIN_V_PER_A, rel=1e-5)


def test_sigmoid_reward_follows_the_thesis_and_is_positive_for_good_tracking():
    zero = np.zeros(1)
    # 0.95 per axis at zero error, 0.5 at half of bad, 0.05 at bad.
    assert pmsm.tracking_reward(zero, zero, "sigmoid", 0.1) == pytest.approx(1.9)
    assert pmsm.tracking_reward(np.array([0.05]), zero, "sigmoid", 0.1) == pytest.approx(1.45)
    assert pmsm.tracking_reward(np.array([-0.1]), np.array([0.1]), "sigmoid", 0.1) == pytest.approx(0.1)
    assert pmsm.tracking_reward(np.array([0.2]), zero, "sigmoid", 0.2) == pytest.approx(1.0)
    assert pmsm.tracking_reward(np.array([0.05]), np.array([-0.1]), "l1") == pytest.approx(-0.15)
    with pytest.raises(ValueError, match="Unknown reward"):
        pmsm.tracking_reward(zero, zero, "l2")
    episode = validated_episode(pmsm_episode(TRAINING), 0.1, TRAINING, PLANT_SWMODEL)
    l1 = episode_transitions(episode)[2]
    sigmoid = episode_transitions(episode, reward="sigmoid", bad=0.1)[2]
    assert (l1 <= 0).all() and (sigmoid >= 0).all() and (sigmoid <= 1.9).all()
    learner = PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1, reward="sigmoid", reward_bad=0.1))
    np.testing.assert_array_equal(learner.transitions(episode)[2], sigmoid)
    assert learner.metrics(episode)["return"] == pytest.approx(float(sigmoid.sum()), rel=1e-5)


@pytest.mark.parametrize("algorithm", ["pmsm_ddpg", "pmsm_td3"])
def test_actor_output_zero_commands_nothing_at_the_start_and_still_trains(algorithm):
    torch.manual_seed(1)
    learner = LEARNERS[algorithm](SimpleNamespace(noise_sigma=0.1))
    obs = torch.randn(32, pmsm.OBSERVATIONS)
    assert float(learner.actor(torch.zeros(1, pmsm.OBSERVATIONS)).abs().max()) > 0.0  # offset
    learner.zero_actor_output()
    assert float(learner.actor(obs).abs().max()) == 0.0
    assert float(learner.actor_target(obs).abs().max()) == 0.0
    assert float(learner.actor[0].weight.abs().sum()) > 0.0  # hidden layer stays random
    learner.update(filled_replay(learner), np.random.default_rng(0), 4)
    assert float(learner.actor(obs).abs().max()) > 0.0
    assert float(learner.actor[2].weight.abs().sum()) > 0.0



def test_backend_selects_the_learner_and_pytorch_runs_without_jax():
    import subprocess
    import sys

    from learners import BACKENDS, learner_class

    assert BACKENDS == ("torch", "jax")
    assert learner_class("pmsm_ddpg") is PMSMDDPGLearner
    assert learner_class("pmsm_td3", "torch") is PMSMTD3Learner
    with pytest.raises(ValueError, match="Unknown backend"):
        learner_class("pmsm_ddpg", "numpy")
    # A machine without JAX: the PyTorch path imports and trains, the JAX backend says why not.
    script = """
import sys
sys.modules["jax"] = None  # import jax raises ImportError
from types import SimpleNamespace
import numpy as np
import learners, pmsm_bench, pmsm_learner, train_pt1_live
assert train_pt1_live.parse_args([]).backend == "torch"
learner = learners.learner_class("pmsm_ddpg", "torch")(SimpleNamespace(noise_sigma=0.1))
replay = pmsm_learner.ReplayBuffer(10)
replay.extend(np.zeros((4, 9), np.float32), np.zeros((4, 2), np.float32),
              np.zeros(4, np.float32), np.zeros((4, 9), np.float32), np.zeros(4, np.float32))
learner.update(replay, np.random.default_rng(0), 2)
try:
    learners.learner_class("pmsm_ddpg", "jax")
except ImportError:
    print("pytorch runs without jax")
"""
    result = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True,
                            cwd=ROOT / "applications/pt1", check=False)
    assert result.stdout.strip() == "pytorch runs without jax", result.stderr
