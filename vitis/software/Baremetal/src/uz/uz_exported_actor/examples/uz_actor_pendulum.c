/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "../../uz_global_configuration.h"
#if UZ_PT1_REPLAY == 1U
#include "uz_actor_pendulum.h"
#include "uz_actor_pt1_replay.h"
#include "pendulum_ddpg/pendulum_ddpg_config.h"
#include "../uz_exported_actor.h"
#include <stddef.h>

static uz_exported_actor_t actor = {0};
static bool initialized = false;

void uz_actor_pendulum_init(void) {
	uz_exported_actor_init(&actor, &pendulum_ddpg_config, PENDULUM_DDPG_CONTROL_FREQUENCY_HZ);
	initialized = true;
}

float uz_actor_pendulum_act(void *context, const float obs[6]) {
	(void)context;
	float action = 0.0f;
	if (initialized) {
		pendulum_ddpg_set_observation(obs);
		const struct uz_exported_actor_signals signals = {0};
		uz_exported_actor_sample(&actor, signals);
		action = actor.action[0];
	}
	return action;
}

bool uz_actor_pendulum_ready(void *context) {
	(void)context;
	return initialized && uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PENDULUM_DDPG) && !uz_actor_pt1_update_is_active();
}

void uz_actor_pendulum_reset(void *context) {
	(void)context;
	if (initialized) {
		uz_exported_actor_reset(&actor, NULL);
	}
}
#endif
