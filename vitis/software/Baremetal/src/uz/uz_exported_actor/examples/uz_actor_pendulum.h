/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_ACTOR_PENDULUM_H
#define UZ_ACTOR_PENDULUM_H
#include <stdbool.h>
#include "../../uz_global_configuration.h"

/* Adapter between uz_pendulum (episode sequencer) and uz_exported_actor (pendulum_ddpg_config, NN-Target 4).
 * The parameters are uploaded with the upload machinery of uz_actor_pt1_replay (send fields or block target 4). */

/** @brief Initializes the actor; call once after uz_actor_pt1_replay_init. */
void uz_actor_pendulum_init(void);
/** @brief Deterministic action a in [-1, 1] for the observation (uz_pendulum_actor_fn). */
float uz_actor_pendulum_act(void *context, const float obs[6]);
/** @brief Parameters complete and no upload in progress (uz_pendulum_actor_ready_fn). */
bool uz_actor_pendulum_ready(void *context);
/** @brief Episode start (uz_pendulum_actor_reset_fn). */
void uz_actor_pendulum_reset(void *context);

#endif
