"""PMSM DDPG/TD3 learners: R5 runs the IEMDC-style actor on uz_pmsm_swmodel, the host learns.

The firmware actor (examples/pmsm_ddpg) reproduces ultrazohm_sw Branch_iemdc_d1
select_DDPG_1 with NN_9_INPUT_1_64, simulating a Beckhoff AM8141 (8 A rated,
1000 rpm rated, see pmsm_ddpg_config.h):

    obs = [(id_ref-id)/8, int_d*1e4, (iq_ref-iq)/8, int_q*1e4,
           id/8, iq/8, n/1000, vd_prev/(48/sqrt3), vq_prev/(48/sqrt3)]
    v   = tanh(actor(obs)) * 48/sqrt3, then uz_CurrentControl_SpaceVector_Limitation
          (V_dc 48 V, m 1/sqrt3, measured current), applied one ISR later.

The R5 logs the 9 observations and the (noisy) tanh action per ISR; the host
derives the post-action reward from the next observation and trains DDPG or
TD3; both upload to the same firmware actor (NN target "pmsm_ddpg").
Batches: training = 30 episodes x 100 ISRs (random speed and two setpoints,
switching after 50 ISRs; optionally ended early when |i_dq| > 12 A), evaluation = the 22 IEMDC setpoints scaled
to 8 A rated current, at 500 rpm.
"""

import copy

import numpy as np
import torch
from torch import nn

from pt1_learner import UPLOAD_PLOT, sample, soft_update

GAMMA = 0.95
TAU = 0.005
# TD3 (examples/pmsm_td3/configuration.json): target policy smoothing, delayed updates.
TARGET_NOISE_SIGMA = 0.2
TARGET_NOISE_CLIP = 0.5
POLICY_DELAY = 2
RATED_CURRENT_A = 8.0  # Beckhoff AM8141, PMSM_DDPG_RATED_CURRENT_A
RATED_SPEED_RPM = 1000.0  # PMSM_DDPG_RATED_SPEED_RPM
MAX_CURRENT_A = 12.0  # PMSM_DDPG_MAX_CURRENT_A, overcurrent termination threshold
# Overcurrent termination (--overcurrent-termination): the transition into the
# overcurrent ISR is terminal (no bootstrap) and this penalty is added to its
# reward (--overcurrent-penalty, <= 0).
OVERCURRENT_PENALTY = -1.0
STEPS_PER_EPISODE = 100
SETPOINT_STEPS = 50
TRAINING_EPISODES = 30
EVALUATION_EPISODES = 22
OBSERVATIONS = 9
PREFIX = "JSO_pmsm_"
# Training contract: everything the learner needs.
TRAINING_CHANNELS = ("sample", *(f"obs_{i}" for i in range(OBSERVATIONS)),
                     "action_d", "action_q", "noise_sigma", "isr", "episode_step", "terminated")
# Controller references and actual values of each ISR (A, V, rpm), logged for analysis
# and cross-checked against the observations: setpoints, measured currents, limited
# command, applied (delayed) voltage, limiter clamping, speed and run mode.
SIGNAL_CHANNELS = ("id_ref", "iq_ref", "id", "iq", "vd_cmd", "vq_cmd", "vd", "vq",
                   "saturated", "speed_rpm", "mode")
CHANNELS = (*TRAINING_CHANNELS, *SIGNAL_CHANNELS)
U_MAX_V = 48.0 / 1.732050808  # tanh action scaling and limiter radius
# Run modes written to send field "PMSM-Run"; "PMSM-Terminate" 1 enables
# overcurrent termination of training episodes.
TRAINING, EVALUATION = 1, 2


def make_pmsm_actor():
    """9-64-2 policy of pmsm_ddpg_config.c; tanh output is scaled by U_max on R5."""
    return nn.Sequential(nn.Linear(OBSERVATIONS, 64), nn.ReLU(), nn.Linear(64, 2), nn.Tanh())


def make_pmsm_critic():
    """Q(observation, action); host only, never uploaded."""
    return nn.Sequential(nn.Linear(OBSERVATIONS + 2, 64), nn.ReLU(), nn.Linear(64, 64),
                         nn.ReLU(), nn.Linear(64, 1))


def batch_episodes(evaluation):
    return EVALUATION_EPISODES if evaluation else TRAINING_EPISODES


def validated_samples(data, sigma, evaluation=False, overcurrent_termination=False):
    """Flat arrays of one intact batch: obs (N, 9), actions (N, 2), episode step (N,)
    and terminated (N,) of every ISR in order. Episodes last 100 ISRs, or end early at
    an overcurrent ISR if termination is enabled (training only)."""
    count = batch_episodes(evaluation) * STEPS_PER_EPISODE
    rows = data.filter(data[f"{PREFIX}sample"] > 0).select(
        [f"{PREFIX}{name}" for name in CHANNELS]).to_numpy().astype(np.float64)
    if rows.shape != (count, len(CHANNELS)) or not np.isfinite(rows).all():
        raise ValueError(f"Expected {count:,} finite PMSM samples, got {rows.shape[0]:,}; "
                         "check logging and ISR rate")
    col = {name: rows[:, i] for i, name in enumerate(CHANNELS)}
    if not np.array_equal(col["sample"], np.arange(1, count + 1)):
        raise ValueError("Invalid sample index: missing, duplicate or reordered samples")
    isr = col["isr"]
    if not np.all((isr >= 0) & (isr <= 65535) & (isr == np.floor(isr))):
        raise ValueError("Invalid ISR counter")
    if not np.all(np.mod(np.diff(isr), 65536) == 1):
        raise ValueError("ISR counter gap: collection must log every ISR")
    if not np.all(col["noise_sigma"] == np.float32(sigma)):
        raise ValueError(f"Firmware did not accept noise_sigma={sigma}")
    actions = np.column_stack((col["action_d"], col["action_q"])).astype(np.float32)
    if not np.all(np.abs(actions) <= 1):
        raise ValueError("PMSM action outside [-1, 1]")
    obs = np.column_stack([col[f"obs_{i}"] for i in range(OBSERVATIONS)]).astype(np.float32)
    step, terminated = check_episodes(col, overcurrent_termination and not evaluation)
    check_signals(col, obs, TRAINING if not evaluation else EVALUATION, step)
    return obs, actions, step, terminated


def validated_batch(data, sigma, evaluation=False):
    """Observation/action arrays of a batch without termination, shape (episodes, 100, ...)."""
    obs, actions, _, _ = validated_samples(data, sigma, evaluation)
    shape = (batch_episodes(evaluation), STEPS_PER_EPISODE)
    return obs.reshape(*shape, OBSERVATIONS), actions.reshape(*shape, 2)


def check_episodes(col, overcurrent_termination):
    """Episode step/termination flags must follow the firmware's episode rule."""
    step, flag = col["episode_step"], col["terminated"]
    if not np.all(np.isin(flag, (0.0, 1.0))):
        raise ValueError("Invalid termination flag")
    terminated = flag == 1.0
    magnitude = np.hypot(col["id"], col["iq"])
    if overcurrent_termination:
        # Tolerate float32 rounding of hypotf exactly at the threshold.
        unclear = np.abs(magnitude - MAX_CURRENT_A) < 1e-4
        if np.any((terminated != (magnitude > MAX_CURRENT_A)) & ~unclear):
            raise ValueError("Termination flag does not match |i_dq| > I_max")
    elif terminated.any():
        raise ValueError("Episode terminated although overcurrent termination is off")
    ends = terminated[:-1] | (step[:-1] == STEPS_PER_EPISODE - 1)
    expected = np.concatenate(([0.0], np.where(ends, 0.0, step[:-1] + 1)))
    if not np.array_equal(step, expected):
        raise ValueError("Invalid episode step sequence")
    return step.astype(np.int64), terminated


def check_signals(col, obs, mode, step):
    """Logged references/actual values must be the ones the actor observed."""
    def close(a, b, tolerance):
        return np.allclose(a, b, rtol=0, atol=tolerance)

    if not np.all(col["mode"] == mode):
        raise ValueError(f"Expected PMSM run mode {mode}")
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
    command = np.column_stack((col["vd_cmd"], col["vq_cmd"]))
    if not np.all(np.hypot(command[:, 0], command[:, 1]) <= U_MAX_V * (1 + 1e-5)):
        raise ValueError("Voltage command outside the limiter radius")
    within = step != 0
    if not np.array_equal(applied[1:][within[1:]], command[:-1][within[1:]]):
        raise ValueError("Applied voltage is not the previous command (actuator delay)")


def post_errors(obs):
    """Normalized tracking error after each action: (ref_k - i_{k+1}) / I_rated.

    obs[k,0] + obs[k,4] is ref_k/I_rated, obs[k+1,4] is i_{k+1}/I_rated (same for q).
    Uses the reference the action was chosen for, also across the setpoint switch.
    """
    d = obs[:, :-1, 0] + obs[:, :-1, 4] - obs[:, 1:, 4]
    q = obs[:, :-1, 2] + obs[:, :-1, 5] - obs[:, 1:, 5]
    return d, q


def rewards(obs):
    """weighted_l1_post_v1 with weights [1, 1] on rated-current-normalized errors."""
    d, q = post_errors(obs)
    return -(np.abs(d) + np.abs(q)).astype(np.float32)


def pmsm_transitions(data, sigma, evaluation=False, overcurrent_termination=False,
                     penalty=OVERCURRENT_PENALTY):
    """(obs, action, reward, next_obs, done) for every ISR with a successor in its episode.

    Time-limit ends are truncations: the last ISR has no logged successor and is
    dropped. With overcurrent termination, the transition into the overcurrent ISR
    has done = 1 and reward + penalty; the overcurrent ISR itself starts no transition.
    """
    obs, actions, step, terminated = validated_samples(data, sigma, evaluation,
                                                       overcurrent_termination)
    index = np.flatnonzero(step[1:] == step[:-1] + 1)
    reward, done = transition_rewards(obs, terminated, index, penalty)
    return list(zip(obs[index], actions[index], reward, obs[index + 1], done, strict=True))


def transition_rewards(obs, terminated, index, penalty):
    """Post-action rewards of transitions index -> index + 1 and their terminal flags."""
    now, after = obs[index], obs[index + 1]
    d = now[:, 0] + now[:, 4] - after[:, 4]
    q = now[:, 2] + now[:, 5] - after[:, 5]
    done = terminated[index + 1].astype(np.float32)
    return (-(np.abs(d) + np.abs(q)) + penalty * done).astype(np.float32), done


def train_pmsm_ddpg(actor, critic, actor_target, critic_target, actor_optimizer,
                    critic_optimizer, replay, rng, steps):
    """DDPG: MSE critic on gamma 0.95 targets, -Q actor loss, Polyak targets."""
    critic_loss = actor_loss = torch.tensor(float("nan"))
    for obs, action, reward, next_obs, done in sample(replay, rng, steps):
        with torch.no_grad():
            next_q = critic_target(torch.cat((next_obs, actor_target(next_obs)), 1))
            expected = reward + GAMMA * (1 - done) * next_q.squeeze(1)
        predicted = critic(torch.cat((obs, action), 1)).squeeze(1)
        critic_loss = nn.functional.mse_loss(predicted, expected)
        critic_optimizer.zero_grad()
        critic_loss.backward()
        critic_optimizer.step()
        actor_loss = -critic(torch.cat((obs, actor(obs)), 1)).mean()
        actor_optimizer.zero_grad()
        actor_loss.backward()
        actor_optimizer.step()
        soft_update(critic_target, critic, TAU)
        soft_update(actor_target, actor, TAU)
    return float(critic_loss.detach()), float(actor_loss.detach())


def train_pmsm_td3(actor, critics, actor_target, critic_targets, actor_optimizer,
                   critic_optimizer, replay, rng, steps):
    """TD3 (Fujimoto et al. 2018) with the pmsm_td3 export hyperparameters.

    Clipped double Q (min of two target critics), target policy smoothing
    (N(0, 0.2) clipped to 0.5, next action clipped to [-1, 1]), actor and all
    target networks updated every POLICY_DELAY critic updates.
    """
    critic_loss = actor_loss = torch.tensor(float("nan"))
    for step, (obs, action, reward, next_obs, done) in enumerate(sample(replay, rng, steps), 1):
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
            actor_loss = -critics[0](torch.cat((obs, actor(obs)), 1)).mean()
            actor_optimizer.zero_grad()
            actor_loss.backward()
            actor_optimizer.step()
            for target, source in zip(critic_targets, critics, strict=True):
                soft_update(target, source, TAU)
            soft_update(actor_target, actor, TAU)
    return float(critic_loss.detach()), float(actor_loss.detach())


def episode_summary(obs):
    """Per-episode tracking metrics of a validated batch (evaluation report)."""
    d, q = post_errors(obs)
    reward = rewards(obs)
    summary = []
    for e in range(obs.shape[0]):
        reference_d = (obs[e, :, 0] + obs[e, :, 4]) * RATED_CURRENT_A
        reference_q = (obs[e, :, 2] + obs[e, :, 5]) * RATED_CURRENT_A
        summary.append({
            "episode": e + 1,
            "speed_rpm": float(obs[e, 0, 6] * RATED_SPEED_RPM),
            "setpoints_A": [[float(reference_d[k]), float(reference_q[k])]
                            for k in (0, SETPOINT_STEPS)],
            "return": float(reward[e].sum()),
            "mae_A": [float(np.abs(d[e]).mean() * RATED_CURRENT_A),
                      float(np.abs(q[e]).mean() * RATED_CURRENT_A)],
            "final_error_A": [float(d[e, -1] * RATED_CURRENT_A),
                              float(q[e, -1] * RATED_CURRENT_A)],
        })
    return summary


class PMSMDDPGLearner:
    """DDPG for the IEMDC 9-observation PMSM current controller on uz_pmsm_swmodel.

    Actor 9-64-2 (fixed by firmware), critic 11-64-64-1, Adam 1e-3, tau 0.005,
    gamma 0.95, constant Gaussian action noise (sigma 0.1 by default) clipped to
    [-1, 1] on R5.
    """

    name = "pmsm_ddpg"
    upload_target = "pmsm_ddpg"  # firmware NN target the policy is uploaded to
    prefix = PREFIX
    exploration_variable = "DDPG-Noise"
    exploration_channel = "noise_sigma"
    channels = CHANNELS
    plots = (("id_ref", "id"), ("iq_ref", "iq"), ("vd_cmd", "vq_cmd", "vd", "vq"),
             ("action_d", "action_q"), ("speed_rpm", "saturated"), UPLOAD_PLOT)

    def __init__(self, args):
        self.noise_sigma = args.noise_sigma
        self.overcurrent_termination = getattr(args, "overcurrent_termination", False)
        self.overcurrent_penalty = getattr(args, "overcurrent_penalty", OVERCURRENT_PENALTY)
        self.actor = make_pmsm_actor()
        self.critic = make_pmsm_critic()
        self.actor_target = copy.deepcopy(self.actor)
        self.critic_target = copy.deepcopy(self.critic)
        self.actor_optimizer = torch.optim.Adam(self.actor.parameters(), lr=1e-3)
        self.critic_optimizer = torch.optim.Adam(self.critic.parameters(), lr=1e-3)

    @property
    def policy(self):
        return self.actor

    def exploration(self, iteration, rounds):
        return self.noise_sigma

    # -- collection interface used by train_pt1_live.py
    def start(self, uz, evaluation):
        # Accepted by R5 only while idle, so it is set before the batch starts.
        uz.set_variable("PMSM-Terminate", int(self.overcurrent_termination and not evaluation))
        uz.set_variable("PMSM-Run", EVALUATION if evaluation else TRAINING)

    @staticmethod
    def batch_size(evaluation):
        return batch_episodes(evaluation) * STEPS_PER_EPISODE

    @staticmethod
    def active(data):
        return data.filter(data[f"{PREFIX}sample"] > 0)

    @staticmethod
    def finish(data):
        return data

    def transitions(self, data, exploration):
        return pmsm_transitions(data, exploration, overcurrent_termination=self.overcurrent_termination,
                                penalty=self.overcurrent_penalty)

    def _training_samples(self, data):
        active = data.filter(data[f"{PREFIX}sample"] > 0)
        return validated_samples(data, float(active[f"{PREFIX}noise_sigma"][0]),
                                 overcurrent_termination=self.overcurrent_termination)

    def batch_return(self, data):
        """Mean return per episode of a training batch, termination penalties included."""
        obs, _, step, terminated = self._training_samples(data)
        index = np.flatnonzero(step[1:] == step[:-1] + 1)
        reward, _ = transition_rewards(obs, terminated, index, self.overcurrent_penalty)
        return float(reward.sum() / np.count_nonzero(step == 0))

    def batch_metrics(self, data):
        _, _, step, terminated = self._training_samples(data)
        return {"episodes": int(np.count_nonzero(step == 0)),
                "overcurrent_terminations": int(terminated.sum())}

    @staticmethod
    def summarize(data):
        """Evaluation batch report; requires zero exploration."""
        obs, _ = validated_batch(data, 0.0, evaluation=True)
        episodes = episode_summary(obs)
        return {"episodes": episodes,
                "return": float(np.mean([e["return"] for e in episodes])),
                "mae_A": [float(np.mean([e["mae_A"][i] for e in episodes])) for i in (0, 1)]}

    def update(self, replay, rng, steps):
        critic_loss, actor_loss = train_pmsm_ddpg(
            self.actor, self.critic, self.actor_target, self.critic_target,
            self.actor_optimizer, self.critic_optimizer, replay, rng, steps)
        return {"critic_loss": critic_loss, "actor_loss": actor_loss}

    def save(self, directory):
        torch.save(self.actor.state_dict(), directory / "network.pt")
        torch.save(self.critic.state_dict(), directory / "critic.pt")


class PMSMTD3Learner(PMSMDDPGLearner):
    """TD3 for the same firmware actor: twin 11-64-64-1 critics, clipped double Q,
    target policy smoothing (0.2, clip 0.5), actor/target updates every 2nd critic
    update, Adam 1e-3, tau 0.005, gamma 0.95, exploration sigma 0.3 by default
    (examples/pmsm_td3/configuration.json). Collection, rewards and upload are
    identical to PMSM DDPG; only the host update differs.
    """

    name = "pmsm_td3"
    upload_target = "pmsm_ddpg"

    def __init__(self, args):
        super().__init__(args)
        self.critic2 = make_pmsm_critic()
        self.critic2_target = copy.deepcopy(self.critic2)
        self.critic_optimizer = torch.optim.Adam(
            [*self.critic.parameters(), *self.critic2.parameters()], lr=1e-3)

    def update(self, replay, rng, steps):
        critic_loss, actor_loss = train_pmsm_td3(
            self.actor, (self.critic, self.critic2), self.actor_target,
            (self.critic_target, self.critic2_target), self.actor_optimizer,
            self.critic_optimizer, replay, rng, steps)
        return {"critic_loss": critic_loss, "actor_loss": actor_loss}

    def save(self, directory):
        super().save(directory)
        torch.save(self.critic2.state_dict(), directory / "critic2.pt")
