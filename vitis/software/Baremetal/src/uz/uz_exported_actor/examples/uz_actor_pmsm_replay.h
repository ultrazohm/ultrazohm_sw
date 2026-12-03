/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_ACTOR_PMSM_REPLAY_H
#define UZ_ACTOR_PMSM_REPLAY_H

#include "../../uz_global_configuration.h"
#include "pmsm_ddpg/pmsm_ddpg_config.h"
#include <stdbool.h>
#include <stdint.h>

/* Batch layout shared with the host trainer (applications/pt1/pt1_learner.py). */
#define UZ_ACTOR_PMSM_STEPS_PER_EPISODE 100U
#define UZ_ACTOR_PMSM_SETPOINT_STEPS 50U
#define UZ_ACTOR_PMSM_TRAINING_EPISODES 30U
#define UZ_ACTOR_PMSM_EVALUATION_EPISODES 22U
/* Half rated speed, like the reference's 1500 of 3000 rpm. */
#define UZ_ACTOR_PMSM_EVALUATION_SPEED_RPM (0.5f * PMSM_DDPG_RATED_SPEED_RPM)

/* Value written to send field 9 (PMSM-Run) to start a batch. */
enum uz_actor_pmsm_replay_mode {
	UZ_PMSM_REPLAY_IDLE = 0,
	UZ_PMSM_REPLAY_TRAINING = 1,  /* 30 x 100 ISRs of random episodes with exploration noise */
	UZ_PMSM_REPLAY_EVALUATION = 2 /* 22 IEMDC setpoint episodes (scaled to the machine) at half rated speed, greedy */
};

struct uz_actor_pmsm_replay_signals {
	float sample; /* 1-based sample index within the running batch; 0 while idle */
	float observation[9];
	float action[2]; /* tanh action after exploration noise, before scaling and limitation */
	float noise_sigma;
	/* Controller references and actual values of this ISR (all logged by the trainer). */
	float mode;
	float reference_A[2];        /* id/iq setpoints */
	float current_A[2];          /* measured id/iq the controller acted on (observation 4..5 * I_rated) */
	float command_V[2];          /* limited voltage command of this ISR */
	float applied_voltage_V[2];  /* voltage applied to the plant in this interval (previous command) */
	float saturated;             /* 1 if the space-vector limiter clamped (integral held) */
	float speed_rpm;
	float episode_step; /* ISR index within the current episode, 0 at its first ISR */
	float terminated;   /* 1 if |i_dq| > I_max ended the episode at this ISR (training, switch on) */
};

/* Read-only to consumers; writable storage is required by JavaScope. */
extern struct uz_actor_pmsm_replay_signals uz_actor_pmsm_replay_signals;

/** @brief Initialize actor and software plant once at the actual ISR frequency. */
void uz_actor_pmsm_replay_init(float control_frequency_hz);
/** @brief Start a training or evaluation batch while idle with uploaded parameters; else ignored. */
void uz_actor_pmsm_replay_start(float mode);
/** @brief Stop the running batch. */
void uz_actor_pmsm_replay_stop(void);
/** @brief Report whether a batch is running. */
bool uz_actor_pmsm_replay_is_active(void);
#if UZ_PT1_TRAINING == 1U
/** @brief Set the Gaussian action-noise sigma in [0,1] for training batches while idle. */
void uz_actor_pmsm_replay_set_noise_sigma(float sigma);
#endif
#if UZ_PT1_TRAINING == 1U
/** @brief Enable (value 1) or disable (0) ending a training episode when the measured |i_dq|
 * exceeds PMSM_DDPG_MAX_CURRENT_A; accepted while idle. The ISR that observes the overcurrent is
 * logged with terminated = 1, the next ISR starts a new episode, the batch keeps its ISR budget. */
void uz_actor_pmsm_replay_set_overcurrent_termination(float enable);
#endif
/** @brief Advance the running batch by one control interval from the ISR. */
void uz_actor_pmsm_replay_step(void);

#endif
