"""PMSM DDPG/TD3 host contract checks; no UltraZohm connection required."""
import random
import re
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

import numpy as np
import polars as pl
import pytest
import torch

from learners import LEARNERS
from pmsm_learner import (
    CHANNELS, EVALUATION_EPISODES, MAX_CURRENT_A, OVERCURRENT_PENALTY, PREFIX, RATED_CURRENT_A, RATED_SPEED_RPM, SETPOINT_STEPS, SIGNAL_CHANNELS,
    STEPS_PER_EPISODE, TRAINING_EPISODES, PMSMDDPGLearner, PMSMTD3Learner, make_pmsm_actor,
    pmsm_transitions, rewards,
)
from pt1_learner import layer_shapes, parameters
from test_pt1_learner import forward
from train_pt1_live import collect_replay, evaluate_final
from update_parameters_prototype import ROOT, TARGETS, feedback_slots, network_info

JAVASCOPE = ROOT / "vitis/software/Baremetal/src/include/javascope.h"
U_MAX = 48 / 3 ** 0.5


def pmsm_batch(evaluation=False, sigma=0.1, seed=0, isr_start=65000, overcurrent=None,
               termination=False):
    """Firmware-shaped batch: currents follow a first-order lag towards the setpoints.

    overcurrent maps episode number -> step at which the current jumps to 13 A; with
    termination that ISR is flagged terminal and the next ISR starts a new episode.
    """
    overcurrent = overcurrent or {}
    rng = np.random.default_rng(seed)
    count = (EVALUATION_EPISODES if evaluation else TRAINING_EPISODES) * STEPS_PER_EPISODE
    obs = np.zeros((count, 9), dtype=np.float32)
    actions = np.clip(rng.normal(0, 0.7, (count, 2)), -1, 1).astype(np.float32)
    signals = {name: np.zeros(count) for name in (*SIGNAL_CHANNELS, "episode_step", "terminated")}
    row = episode = 0
    while row < count:
        setpoints = rng.uniform([-RATED_CURRENT_A] * 2, [0, RATED_CURRENT_A], (2, 2))
        speed = 0.5 * RATED_SPEED_RPM if evaluation else rng.uniform(0, RATED_SPEED_RPM)
        current = np.zeros(2)
        integral = np.zeros(2)
        applied = np.zeros(2, dtype=np.float32)
        for k in range(STEPS_PER_EPISODE):
            if row == count:
                break
            if overcurrent.get(episode) == k:
                current = np.array([-MAX_CURRENT_A - 1.0, 0.0])
            reference = setpoints[0 if k < SETPOINT_STEPS else 1]
            error = (reference - current) / RATED_CURRENT_A
            obs[row] = [error[0], integral[0] * 1e4, error[1], integral[1] * 1e4,
                        *(current / RATED_CURRENT_A), speed / RATED_SPEED_RPM, *(applied / U_MAX)]
            requested = actions[row] * U_MAX
            magnitude = np.hypot(*requested)
            saturated = magnitude > U_MAX
            command = (requested * (U_MAX / magnitude) if saturated else requested)
            command = command.astype(np.float32)
            if not saturated:
                integral += error * 1e-4
            terminated = termination and np.hypot(*current) > MAX_CURRENT_A
            for name, value in (("id_ref", reference[0]), ("iq_ref", reference[1]),
                                ("id", current[0]), ("iq", current[1]),
                                ("vd_cmd", command[0]), ("vq_cmd", command[1]),
                                ("vd", applied[0]), ("vq", applied[1]),
                                ("saturated", float(saturated)), ("speed_rpm", speed),
                                ("mode", 2.0 if evaluation else 1.0),
                                ("episode_step", k), ("terminated", float(terminated))):
                signals[name][row] = value
            applied = command
            current = current + 0.2 * (reference - current)
            row += 1
            if terminated:
                break
        episode += 1
    fields = {"sample": np.arange(1, count + 1), "noise_sigma": np.full(count, np.float32(sigma)),
              "isr": (isr_start + np.arange(count)) % 65536,
              "action_d": actions[:, 0], "action_q": actions[:, 1],
              **{f"obs_{i}": obs[:, i] for i in range(9)}, **signals}
    data = pl.DataFrame({f"{PREFIX}{name}": np.asarray(fields[name], dtype=np.float32)
                         for name in CHANNELS})
    # Idle rows around the batch, as in the continuous recording.
    idle = pl.DataFrame({name: np.zeros(3, dtype=np.float32) for name in data.columns})
    return pl.concat([idle, data, idle])


def test_transitions_drop_episode_ends_and_use_post_action_l1_reward():
    data = pmsm_batch()
    replay = pmsm_transitions(data, 0.1)
    assert len(replay) == TRAINING_EPISODES * (STEPS_PER_EPISODE - 1)
    rows = data.filter(pl.col(f"{PREFIX}sample") > 0)
    obs = np.column_stack([rows[f"{PREFIX}obs_{i}"] for i in range(9)])
    # Transition 49 of episode 2 spans the setpoint switch: reward uses the old setpoint.
    k = STEPS_PER_EPISODE + SETPOINT_STEPS - 1
    o, a, r, n, done = replay[k - 1]  # one dropped transition before episode 2
    np.testing.assert_array_equal(o, obs[k])
    np.testing.assert_array_equal(n, obs[k + 1])
    np.testing.assert_array_equal(a, [rows[f"{PREFIX}action_d"][k], rows[f"{PREFIX}action_q"][k]])
    reference = (obs[k, [0, 2]] + obs[k, [4, 5]]) * RATED_CURRENT_A
    current_next = obs[k + 1, [4, 5]] * RATED_CURRENT_A
    assert r == pytest.approx(-np.abs(reference - current_next).sum() / RATED_CURRENT_A, abs=1e-5)
    assert not np.allclose(obs[k + 1, [0, 2]] + obs[k + 1, [4, 5]], obs[k, [0, 2]] + obs[k, [4, 5]])
    assert done == 0 and all(t[4] == 0 for t in replay)


def test_reward_is_zero_only_for_perfect_tracking():
    obs = np.zeros((1, 3, 9), dtype=np.float32)
    obs[0, :, 0] = [0.5, 0.0, 0.0]  # reference d = 0.5 * I_rated, reached after one step
    obs[0, 1:, 4] = 0.5
    np.testing.assert_allclose(rewards(obs), [[0.0, 0.0]], atol=1e-7)
    obs[0, 1, 4] = 0.25
    np.testing.assert_allclose(rewards(obs)[0, 0], -0.25)


@pytest.mark.parametrize("kind", ["missing", "duplicate", "isr_gap", "sigma", "action", "nan",
                                  "current", "reference", "delay", "command", "mode",
                                  "saturated", "step", "terminated"])
def test_reject_invalid_batches(kind):
    data = pmsm_batch()
    column = {"isr_gap": "isr", "sigma": "noise_sigma", "action": "action_d",
              "nan": "obs_3", "current": "id", "reference": "iq_ref", "delay": "vd",
              "command": "vq_cmd", "mode": "mode", "saturated": "saturated",
              "step": "episode_step", "terminated": "terminated"}.get(kind)
    if kind == "missing":
        data = pl.concat([data.head(500), data.slice(501)])
    elif kind == "duplicate":
        data = pl.concat([data.head(501), data.slice(500)])
    else:
        value = {"isr_gap": 7.0, "sigma": 0.2, "action": 1.5, "nan": float("nan"),
                 "current": 1.0, "reference": 1.0, "delay": 3.0, "command": 30.0,
                 "mode": 2.0, "saturated": 0.5, "step": 7.0, "terminated": 1.0}[kind]
        data = data.with_columns(
            pl.when(pl.col(f"{PREFIX}sample") == 1234).then(value)
            .otherwise(pl.col(f"{PREFIX}{column}")).alias(f"{PREFIX}{column}"))
    with pytest.raises(ValueError):
        pmsm_transitions(data, 0.1)


def machine_macro(name):
    header = (ROOT / "vitis/software/Baremetal/src/uz/uz_exported_actor/examples/pmsm_ddpg/"
              "pmsm_ddpg_config.h").read_text()
    return float(re.search(rf"#define PMSM_DDPG_{name}\s+\(?([-0-9.e]+)f", header).group(1))


def test_host_normalization_matches_firmware_am8141():
    assert RATED_CURRENT_A == machine_macro("RATED_CURRENT_A") == 8.0
    assert RATED_SPEED_RPM == machine_macro("RATED_SPEED_RPM") == 1000.0


def test_actor_export_matches_firmware_layout_and_upload_target():
    torch.manual_seed(1)
    actor = make_pmsm_actor()
    info = network_info("pmsm_ddpg")
    assert TARGETS["pmsm_ddpg"] == ("pmsm_ddpg", 3)
    assert layer_shapes(actor) == [(x["inputs"], x["neurons"]) for x in info["layers"]] \
        == [(9, 64), (64, 2)]
    obs = np.random.default_rng(1).normal(0, 2, (5, 9)).astype(np.float32)
    np.testing.assert_allclose(forward(parameters(actor), obs, np.tanh),
                               actor(torch.from_numpy(obs)).detach().numpy(), atol=1e-6)
    source = (ROOT / "vitis/software/Baremetal/src/uz/uz_exported_actor/examples/pmsm_ddpg/"
              "pmsm_ddpg_config.c").read_text()
    assert "activation_ReLU, .number_of_neurons=64U, .number_of_inputs=9U" in source
    assert "activation_tanh, .number_of_neurons=2U, .number_of_inputs=64U" in source


def test_channels_and_send_fields_exist_in_firmware_javascope():
    header = JAVASCOPE.read_text()
    learner = PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1))
    assert len(learner.channels) < feedback_slots().start  # last five slots: upload feedback
    assert feedback_slots() == range(36, 41)
    for name in SIGNAL_CHANNELS:
        assert name in learner.channels
    for name in learner.channels:
        assert re.search(rf"\b{PREFIX}{name},", header), name
    for field in ("PMSM-Run", "DDPG-Noise", "PMSM-Terminate"):
        assert re.search(rf"\b{field},", header), field
    for names in learner.plots:
        for name in names:
            assert name.startswith("nn_update_") or name in learner.channels
    assert LEARNERS["pmsm_ddpg"] is PMSMDDPGLearner


def test_training_updates_actor_critic_and_targets():
    torch.manual_seed(1)
    learner = PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1))
    before = [m[0].weight.detach().clone()
              for m in (learner.actor, learner.critic, learner.actor_target)]
    losses = learner.update(pmsm_transitions(pmsm_batch(), 0.1), random.Random(1), 20)
    assert np.isfinite(losses["critic_loss"]) and np.isfinite(losses["actor_loss"])
    for old, new in zip(before, (learner.actor, learner.critic, learner.actor_target),
                        strict=True):
        assert not torch.equal(old, new[0].weight)


def recording_client(data):
    uz = MagicMock()
    uz.status.return_value = {"state": {"connected": True},
                              "logging": {"fast": {"phase": "recording"}}}
    half = data.height // 2
    uz.data_info.side_effect = [{"stop": 100}, {"stop": 100 + half}, {"stop": 100 + data.height}]
    uz.read_range.side_effect = [data.head(half), data.tail(data.height - half)]
    return uz


@pytest.mark.parametrize(("evaluation", "mode", "episodes"),
                         [(False, 1, TRAINING_EPISODES), (True, 2, EVALUATION_EPISODES)])
def test_collector_starts_pmsm_run_and_keeps_only_active_samples(evaluation, mode, episodes):
    data = pmsm_batch(evaluation)
    uz = recording_client(data)
    learner = PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1))
    result, segment = collect_replay(uz, {"number": 1, "handle": "h"}, learner, evaluation)
    assert uz.set_variable.call_args_list[-1].args == ("PMSM-Run", mode)
    uz.button.assert_not_called()
    uz.stop.assert_called_once()
    assert result.height == episodes * STEPS_PER_EPISODE
    assert result[f"{PREFIX}sample"].to_list() == list(range(1, result.height + 1))
    assert segment == {"recording": "h", "start": 100, "stop": 100 + data.height}


@patch("train_pt1_live.time.sleep")
@patch("train_pt1_live.collect_replay")
def test_evaluation_reports_iemdc_setpoint_episodes(collect, sleep, tmp_path):
    collect.return_value = pmsm_batch(True, sigma=0.0), {"start": 1, "stop": 2}
    learner = PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1))
    uz = MagicMock()
    summary = evaluate_final(uz, tmp_path, {"number": 1, "handle": "h"}, learner)
    uz.set_variable.assert_called_once_with("DDPG-Noise", 0.0)
    assert collect.call_args.kwargs == {"evaluation": True}
    assert summary["transitions"] == EVALUATION_EPISODES * STEPS_PER_EPISODE
    assert len(summary["episodes"]) == EVALUATION_EPISODES
    first = summary["episodes"][0]
    assert first["setpoints_A"][0] != first["setpoints_A"][1]
    assert all(e["return"] <= 0 for e in summary["episodes"])
    assert (tmp_path / "evaluation.json").is_file()


@patch("train_pt1_live.time.sleep")
@patch("train_pt1_live.collect_replay")
def test_evaluation_rejects_exploration(collect, sleep, tmp_path):
    collect.return_value = pmsm_batch(True, sigma=0.1), {}
    with pytest.raises(ValueError, match="noise_sigma"):
        evaluate_final(MagicMock(), tmp_path, {"number": 1, "handle": "h"},
                       PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1)))


def test_launcher_accepts_pmsm_ddpg_with_noise_sigma():
    from train_pt1_live import parse_args

    args = parse_args(["--algorithm", "pmsm_ddpg", "--no-viewer", "--no-flash"])
    assert args.noise_sigma == 0.1 and "pmsm_ddpg" in args.output.name
    assert parse_args(["--algorithm", "pmsm_ddpg", "--noise-sigma", "0.3",
                       "--no-viewer"]).noise_sigma == 0.3
    with pytest.raises(SystemExit):
        parse_args(["--algorithm", "pmsm_ddpg", "--noise-sigma", "0"])


def test_td3_uploads_to_pmsm_ddpg_actor_and_has_twin_critics():
    assert LEARNERS["pmsm_td3"] is PMSMTD3Learner
    learner = PMSMTD3Learner(SimpleNamespace(noise_sigma=0.3))
    assert learner.upload_target == "pmsm_ddpg" and learner.name == "pmsm_td3"
    assert LEARNERS["pmsm_ddpg"].upload_target == "pmsm_ddpg"
    assert LEARNERS["dqn"].upload_target == "dqn" and LEARNERS["ddpg"].upload_target == "ddpg"
    assert layer_shapes(learner.policy) == [
        (x["inputs"], x["neurons"]) for x in network_info(learner.upload_target)["layers"]]
    assert learner.critic2 is not learner.critic
    assert not torch.equal(learner.critic[0].weight, learner.critic2[0].weight)
    optimized = {id(p) for group in learner.critic_optimizer.param_groups for p in group["params"]}
    assert {id(p) for p in learner.critic2.parameters()} <= optimized


def test_td3_update_trains_both_critics_and_delays_actor_and_targets():
    torch.manual_seed(1)
    learner = PMSMTD3Learner(SimpleNamespace(noise_sigma=0.3))
    nets = ("actor", "critic", "critic2", "actor_target", "critic_target", "critic2_target")
    replay = pmsm_transitions(pmsm_batch(sigma=0.3), 0.3)
    before = {n: getattr(learner, n)[0].weight.detach().clone() for n in nets}
    learner.update(replay, random.Random(1), 1)  # one critic step: no policy/target update
    for n in ("critic", "critic2"):
        assert not torch.equal(before[n], getattr(learner, n)[0].weight), n
    for n in ("actor", "actor_target", "critic_target", "critic2_target"):
        assert torch.equal(before[n], getattr(learner, n)[0].weight), n
    losses = learner.update(replay, random.Random(2), 2)  # second step updates policy+targets
    assert np.isfinite(losses["critic_loss"]) and np.isfinite(losses["actor_loss"])
    for n in nets:
        assert not torch.equal(before[n], getattr(learner, n)[0].weight), n


def test_td3_saves_both_critics(tmp_path):
    learner = PMSMTD3Learner(SimpleNamespace(noise_sigma=0.3))
    learner.save(tmp_path)
    assert {p.name for p in tmp_path.iterdir()} == {"network.pt", "critic.pt", "critic2.pt"}


def test_launcher_accepts_pmsm_td3_with_default_noise():
    from train_pt1_live import parse_args

    args = parse_args(["--algorithm", "pmsm_td3", "--no-viewer", "--no-flash"])
    assert args.noise_sigma == 0.3 and "pmsm_td3" in args.output.name
    assert parse_args(["--algorithm", "pmsm_td3", "--noise-sigma", "0.1",
                       "--no-viewer"]).noise_sigma == 0.1
    with pytest.raises(SystemExit):
        parse_args(["--algorithm", "dqn", "--noise-sigma", "0.1"])


def test_overcurrent_termination_ends_episode_with_penalized_terminal_transition():
    data = pmsm_batch(overcurrent={1: 30, 4: 0}, termination=True)
    rows = data.filter(pl.col(f"{PREFIX}sample") > 0)
    obs = np.column_stack([rows[f"{PREFIX}obs_{i}"] for i in range(9)])
    replay = pmsm_transitions(data, 0.1, overcurrent_termination=True)
    # Episode 2 ends at its step 30 (31 ISRs, 30 transitions); episode 5 at step 0 (1 ISR,
    # no transition). Two extra episodes fill the 3000-ISR budget, the last one truncated.
    assert len(replay) == 3000 - 32  # every episode contributes its length - 1
    done = [t for t in replay if t[4] == 1]
    assert len(done) == 1
    terminal = STEPS_PER_EPISODE + 30  # row of the overcurrent ISR
    o, _, r, n, _ = done[0]
    np.testing.assert_array_equal(o, obs[terminal - 1])
    np.testing.assert_array_equal(n, obs[terminal])
    tracking = -(abs(obs[terminal - 1, 0] + obs[terminal - 1, 4] - obs[terminal, 4])
                 + abs(obs[terminal - 1, 2] + obs[terminal - 1, 5] - obs[terminal, 5]))
    assert r == pytest.approx(tracking + OVERCURRENT_PENALTY, abs=1e-4)
    # No transition starts at the overcurrent ISR or crosses into the next episode.
    assert not any(np.array_equal(t[0], obs[terminal]) for t in replay)
    learner = PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1, overcurrent_termination=True))
    assert learner.batch_metrics(data) == {"episodes": 32, "overcurrent_terminations": 2}
    assert np.isfinite(learner.batch_return(data))
    losses = learner.update(replay, random.Random(1), 5)
    assert np.isfinite(losses["critic_loss"])


def test_overcurrent_penalty_is_configurable():
    data = pmsm_batch(overcurrent={1: 30}, termination=True)

    def terminal_reward(penalty):
        replay = pmsm_transitions(data, 0.1, overcurrent_termination=True, penalty=penalty)
        return next(t[2] for t in replay if t[4] == 1)

    assert OVERCURRENT_PENALTY == -1.0
    assert terminal_reward(-10.0) == pytest.approx(terminal_reward(0.0) - 10.0, abs=1e-4)
    learner = PMSMTD3Learner(SimpleNamespace(noise_sigma=0.3, overcurrent_termination=True,
                                             overcurrent_penalty=-5.0))
    assert next(t[2] for t in learner.transitions(data, 0.1) if t[4] == 1) == \
        pytest.approx(terminal_reward(-5.0))


def test_overcurrent_flags_must_match_the_switch_and_currents():
    data = pmsm_batch(overcurrent={1: 30}, termination=True)
    with pytest.raises(ValueError, match="overcurrent termination is off"):
        pmsm_transitions(data, 0.1)
    # Overcurrent without the terminal flag while termination is on.
    unflagged = pmsm_batch(overcurrent={1: 30}, termination=False)
    with pytest.raises(ValueError, match="I_max"):
        pmsm_transitions(unflagged, 0.1, overcurrent_termination=True)
    assert len(pmsm_transitions(unflagged, 0.1)) == TRAINING_EPISODES * (STEPS_PER_EPISODE - 1)


def test_start_sets_termination_switch_for_training_only():
    learner = PMSMDDPGLearner(SimpleNamespace(noise_sigma=0.1, overcurrent_termination=True))
    for evaluation, expected in ((False, 1), (True, 0)):
        uz = MagicMock()
        learner.start(uz, evaluation)
        assert uz.set_variable.call_args_list[0].args == ("PMSM-Terminate", expected)
        assert uz.set_variable.call_args_list[-1].args == ("PMSM-Run", 2 if evaluation else 1)


def test_launcher_overcurrent_termination_switch():
    from train_pt1_live import parse_args

    assert not parse_args(["--algorithm", "pmsm_td3"]).overcurrent_termination
    assert parse_args(["--algorithm", "pmsm_ddpg",
                       "--overcurrent-termination"]).overcurrent_termination
    with pytest.raises(SystemExit):
        parse_args(["--algorithm", "ddpg", "--overcurrent-termination"])
    args = parse_args(["--algorithm", "pmsm_td3", "--overcurrent-termination"])
    assert args.overcurrent_penalty == -1.0
    assert parse_args(["--algorithm", "pmsm_td3", "--overcurrent-termination",
                       "--overcurrent-penalty", "-10"]).overcurrent_penalty == -10.0
    for bad in (["--overcurrent-penalty", "-1"],  # without the switch
                ["--overcurrent-termination", "--overcurrent-penalty", "1"],
                ["--overcurrent-termination", "--overcurrent-penalty", "nan"]):
        with pytest.raises(SystemExit):
            parse_args(["--algorithm", "pmsm_td3", *bad])
