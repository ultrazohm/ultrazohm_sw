/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_ACTOR_PT1_REPLAY_H
#define UZ_ACTOR_PT1_REPLAY_H

#include "../../uz_global_configuration.h"
#include <stdbool.h>
#include <stdint.h>

#define UZ_ACTOR_PT1_UPDATE_FIELD_LAYER 2U
#define UZ_ACTOR_PT1_UPDATE_FIELD_TYPE 3U
#define UZ_ACTOR_PT1_UPDATE_FIELD_INDEX 4U
#define UZ_ACTOR_PT1_UPDATE_FIELD_VALUE 5U
#define UZ_ACTOR_PT1_UPDATE_FIELD_TARGET 6U

enum uz_actor_pt1_replay_actor {
	UZ_PT1_REPLAY_IDLE = 0,
	UZ_PT1_REPLAY_DQN = 1,
	UZ_PT1_REPLAY_DDPG = 2,
	/* Upload target only; the PMSM actor runs in uz_actor_pmsm_replay. */
	UZ_REPLAY_PMSM_DDPG = 3,
	/* Upload target only; the pendulum actor runs in uz_pendulum (feature/pendulum26). */
	UZ_REPLAY_PENDULUM_DDPG = 4
};

struct uz_actor_pt1_replay_signals {
	float actor;
	float time;
	float episode;
	float episode_k;
	float y;
	float reference;
	float error;
	float action_value;
	float reward;
	float action_index;
	float q_values[3];
	float done;
	float next_y;
	float epsilon;
	/* Exact uint64 ISR number as four little-endian 16-bit limbs. */
	float isr[4];
	float noise_sigma;
};

/* Read-only to consumers; writable storage is required by JavaScope. */
extern struct uz_actor_pt1_replay_signals uz_actor_pt1_replay_signals;

/** @brief Float telemetry mirrors; consumers must not use them as control state. */
struct uz_actor_pt1_update_status {
	float active;
	float received;
	float error;  /* 0 OK, 1 invalid selector, 2 wrong order, 3 non-finite,
                     4 incomplete upload, 5 aborted */
	float target; /* 1 DQN, 2 DDPG, 3 PMSM DDPG, 4 pendulum DDPG */
	float expected;
};
extern struct uz_actor_pt1_update_status uz_actor_pt1_update_status;

/** @brief Stop inference and begin a complete ordered parameter upload. */
void uz_actor_pt1_update_begin(void);
/* Optional: another sequencer that uses an upload target (the pendulum) reports whether its actor is in use;
 * block uploads are then refused with UZ_BLOCK_TRANSFER_BUSY. NULL removes the hook. */
void uz_actor_pt1_update_set_external_busy(bool (*busy)(void));
/** @brief Accept a complete upload and leave the controller stopped. */
void uz_actor_pt1_update_finish(void);
/** @brief Report update mode using the internal boolean state, not telemetry. True also while a block
 * transfer holds the actors (uz_actor_pt1_update_hold_for_block). */
bool uz_actor_pt1_update_is_active(void);

/**
 * @brief Keeps the actors idle for a block that is on its way: no episode starts while they are held.
 *
 * Call it from the background loop. Holding fails while an upload through the send fields is active or an
 * actor runs an episode.
 *
 * @param hold true to hold the actors, false to release them.
 * @return true if the actors are held (hold) or released (not hold) now.
 */
bool uz_actor_pt1_update_hold_for_block(bool hold);

/**
 * @brief Number of parameters of an actor: all weights and biases.
 *
 * @param target Actor, as NN-Target.
 * @return uint32_t Number of parameters; 0 for an invalid target.
 */
uint32_t uz_actor_pt1_update_parameter_count(enum uz_actor_pt1_replay_actor target);

/**
 * @brief Replaces all parameters of an actor at once, as a completed upload through the send fields does.
 *
 * The actors have to be held (uz_actor_pt1_update_hold_for_block); the hold stays. Nothing is changed unless
 * the count is the parameter count of the actor and every value is finite.
 *
 * @param target Actor, as NN-Target.
 * @param values Parameters in upload order: per layer the weights, then the biases. Little-endian float32,
 *               not necessarily aligned.
 * @param count Number of parameters in values.
 * @return true if the parameters were taken.
 */
bool uz_actor_pt1_update_block(enum uz_actor_pt1_replay_actor target, const uint8_t *values, uint32_t count);
/** @brief True if the target's network holds a complete parameter set (PT1: or boot defaults;
 * the PMSM actor needs a completed upload). */
bool uz_actor_pt1_update_parameters_ready(enum uz_actor_pt1_replay_actor target);
/** @brief Receive one field of a serialized upload from the control ISR.
 * @details Send layer (zero-based), type (0 weights / 1 bias), index, then value
 * for every parameter, in layer order with weights before biases. Select the
 * target before beginning. Values overwrite RAM immediately; an incomplete
 * upload blocks inference until a complete upload or firmware restart.
 */
void uz_actor_pt1_update_field(uint32_t field, float value);

/** @brief Initialize both networks once at the actual ISR frequency. */
void uz_actor_pt1_replay_init(float control_frequency_hz);
/** @brief Start a ready actor from the control ISR; ignore requests during uploads. */
void uz_actor_pt1_replay_start(enum uz_actor_pt1_replay_actor actor);
/** @brief Stop inference and invalidate any interrupted upload. */
void uz_actor_pt1_replay_stop(void);
/** @brief Toggle continuous reference-driven simulation. */
void uz_actor_pt1_replay_toggle_manual(void);
/** @brief Accept a finite manual reference; ignore nonfinite inputs. */
void uz_actor_pt1_replay_set_reference(float reference);
#if UZ_PT1_TRAINING == 1U
/** @brief Set DQN epsilon in [0,1] while stopped; zero preserves greedy replay. */
void uz_actor_pt1_replay_set_epsilon(float epsilon);
/** @brief Set DDPG Gaussian action-noise sigma in [0,1] while stopped; zero is greedy. */
void uz_actor_pt1_replay_set_noise_sigma(float sigma);
#endif
/** @brief Report manual mode from the internal boolean state. */
bool uz_actor_pt1_replay_is_manual(void);
/** @brief Return the actor currently executing, or idle. */
enum uz_actor_pt1_replay_actor uz_actor_pt1_replay_get_active_actor(void);

/** @brief Advance the active actor before publishing the scope sample in the ISR. */
void uz_actor_pt1_replay_step(void);

#endif
