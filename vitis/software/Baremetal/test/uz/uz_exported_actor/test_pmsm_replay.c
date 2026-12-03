/* Copyright Contributors to the UltraZohm project. SPDX-License-Identifier: Apache-2.0 */
#ifdef TEST
#include "unity.h"
#include <math.h>
#include "uz_actor_pmsm_replay.h"
#include "uz_actor_pt1_replay.h"
#include "pmsm_ddpg_config.h"
TEST_SOURCE_FILE("uz_actor_pmsm_replay.c")
TEST_SOURCE_FILE("uz_actor_pmsm_example.c")
TEST_SOURCE_FILE("uz_actor_pt1_replay.c")
TEST_SOURCE_FILE("uz_actor_pt1_example.c")
TEST_SOURCE_FILE("uz_exported_actor.c")
TEST_SOURCE_FILE("uz_nn.c")
TEST_SOURCE_FILE("uz_nn_layer.c")
TEST_SOURCE_FILE("uz_nn_activation_functions.c")
TEST_SOURCE_FILE("uz_matrix.c")
TEST_SOURCE_FILE("pt1_dqn_config.c")
TEST_SOURCE_FILE("pt1_ddpg_config.c")
TEST_SOURCE_FILE("pmsm_ddpg_config.c")
TEST_SOURCE_FILE("uz_pmsm_swmodel.c")
TEST_SOURCE_FILE("uz_PMSM_config.c")
TEST_SOURCE_FILE("uz_integrator.c")

#define TRAINING_SAMPLES (UZ_ACTOR_PMSM_TRAINING_EPISODES * UZ_ACTOR_PMSM_STEPS_PER_EPISODE)
#define EVALUATION_SAMPLES (UZ_ACTOR_PMSM_EVALUATION_EPISODES * UZ_ACTOR_PMSM_STEPS_PER_EPISODE)

static void write_parameter(uint32_t layer, uint32_t kind, uint32_t index, float value) {
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_LAYER, (float)layer);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TYPE, (float)kind);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_INDEX, (float)index);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_VALUE, value);
}

/* Small nonzero policy through the IPC upload path (target 3). */
static void upload_policy(float scale) {
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, 3.0f);
	uz_actor_pt1_update_begin();
	uint32_t state = 7U;
	for (uint32_t l = 0U; l < pmsm_ddpg_config.layer_count; ++l) {
		const struct uz_nn_layer_config *layer = &pmsm_ddpg_config.layers[l];
		for (uint32_t j = 0U; j < layer->length_of_weights; ++j) {
			state = (state * 1664525U) + 1013904223U;
			write_parameter(l, 0U, j, scale * (((float)(state >> 8) / 8388608.0f) - 1.0f));
		}
		for (uint32_t j = 0U; j < layer->length_of_bias; ++j) {
			write_parameter(l, 1U, j, 0.0f);
		}
	}
	uz_actor_pt1_update_finish();
	TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_actor_pt1_update_status.error);
	TEST_ASSERT_EQUAL_FLOAT(3.0f, uz_actor_pt1_update_status.target);
}

void setUp(void) {
	static bool initialized = false;
	if (!initialized) {
		uz_actor_pt1_replay_init(10000.0f);
		uz_actor_pmsm_replay_init(10000.0f);
		initialized = true;
	}
	uz_actor_pmsm_replay_stop();
	uz_actor_pmsm_replay_set_noise_sigma(0.0f);
	uz_actor_pmsm_replay_set_overcurrent_termination(0.0f);
}

void tearDown(void) {
	uz_actor_pmsm_replay_stop();
}

void test_start_requires_valid_mode_and_complete_upload(void) {
	uz_actor_pmsm_replay_start(0.0f);
	uz_actor_pmsm_replay_start(3.0f);
	uz_actor_pmsm_replay_start(1.5f);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());

	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, 3.0f);
	uz_actor_pt1_update_begin();
	uz_actor_pmsm_replay_start(1.0f);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	uz_actor_pt1_update_finish(); /* incomplete: PMSM parameters stay invalid */
	TEST_ASSERT_EQUAL_FLOAT(4.0f, uz_actor_pt1_update_status.error);
	uz_actor_pt1_replay_stop();
	uz_actor_pmsm_replay_start(1.0f);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_FALSE(uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PMSM_DDPG));
	TEST_ASSERT_TRUE(uz_actor_pt1_update_parameters_ready(UZ_PT1_REPLAY_DQN));

	upload_policy(0.1f);
	TEST_ASSERT_TRUE(uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PMSM_DDPG));
	uz_actor_pmsm_replay_start(1.0f);
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	/* Starting an upload aborts a running batch. */
	uz_actor_pt1_update_begin();
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	uz_actor_pt1_replay_stop();
	upload_policy(0.1f);
}

void test_noise_sigma_only_changes_while_idle_and_in_range(void) {
	upload_policy(0.1f);
	uz_actor_pmsm_replay_set_noise_sigma(0.2f);
	uz_actor_pmsm_replay_set_noise_sigma(1.5f);
	uz_actor_pmsm_replay_set_noise_sigma(-0.1f);
	uz_actor_pmsm_replay_set_noise_sigma(NAN);
	uz_actor_pmsm_replay_start(1.0f);
	uz_actor_pmsm_replay_step();
	TEST_ASSERT_EQUAL_FLOAT(0.2f, uz_actor_pmsm_replay_signals.noise_sigma);
	uz_actor_pmsm_replay_set_noise_sigma(0.5f);
	uz_actor_pmsm_replay_step();
	TEST_ASSERT_EQUAL_FLOAT(0.2f, uz_actor_pmsm_replay_signals.noise_sigma);
}

void test_training_batch_layout_exploration_and_reset(void) {
	upload_policy(0.0f); /* zero policy: the logged action is the clipped noise itself */
	uz_actor_pmsm_replay_set_noise_sigma(0.3f);
	uz_actor_pmsm_replay_start(1.0f);
	float noise_sum = 0.0f;
	float noise_square_sum = 0.0f;
	float first_setpoint[2] = {0.0f, 0.0f};
	float previous_command[2] = {0.0f, 0.0f};
	uint32_t clamped = 0U;
	for (uint32_t k = 0U; k < TRAINING_SAMPLES; ++k) {
		uz_actor_pmsm_replay_step();
		const struct uz_actor_pmsm_replay_signals *s = &uz_actor_pmsm_replay_signals;
		const uint32_t step = k % UZ_ACTOR_PMSM_STEPS_PER_EPISODE;
		/* Overcurrent termination is off: fixed 100-ISR episodes. */
		TEST_ASSERT_EQUAL_FLOAT((float)step, s->episode_step);
		TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
		/* Logged references and actual values are those the controller observed in this ISR. */
		for (uint32_t i = 0U; i < 2U; ++i) {
			TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, s->current_A[i] / PMSM_DDPG_RATED_CURRENT_A, s->observation[4U + i]);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, (s->reference_A[i] - s->current_A[i]) / PMSM_DDPG_RATED_CURRENT_A, s->observation[2U * i]);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, s->applied_voltage_V[i] / (48.0f / 1.732050808f), s->observation[7U + i]);
			/* One-step delay: the applied voltage is the previous ISR's command (zero after reset). */
			TEST_ASSERT_EQUAL_FLOAT((step == 0U) ? 0.0f : previous_command[i], s->applied_voltage_V[i]);
			previous_command[i] = s->command_V[i];
		}
		TEST_ASSERT_TRUE(hypotf(s->command_V[0], s->command_V[1]) <= (48.0f / 1.732050808f) + 1.0e-4f);
		TEST_ASSERT_TRUE((s->saturated == 0.0f) || (s->saturated == 1.0f));
		clamped += (s->saturated == 1.0f) ? 1U : 0U;
		TEST_ASSERT_EQUAL_FLOAT((float)(k + 1U), s->sample);
		TEST_ASSERT_EQUAL_FLOAT(1.0f, s->mode);
		TEST_ASSERT_EQUAL_FLOAT(0.3f, s->noise_sigma);
		TEST_ASSERT_TRUE((s->speed_rpm > 0.0f) && (s->speed_rpm < PMSM_DDPG_RATED_SPEED_RPM));
		TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, s->speed_rpm / PMSM_DDPG_RATED_SPEED_RPM, s->observation[6]);
		TEST_ASSERT_TRUE((s->reference_A[0] <= 0.0f) && (s->reference_A[0] >= -PMSM_DDPG_RATED_CURRENT_A));
		TEST_ASSERT_TRUE(fabsf(s->reference_A[1]) <= PMSM_DDPG_RATED_CURRENT_A);
		TEST_ASSERT_TRUE(hypotf(s->reference_A[0], s->reference_A[1]) <= PMSM_DDPG_MAX_CURRENT_A);
		for (uint32_t i = 0U; i < 2U; ++i) {
			TEST_ASSERT_TRUE(fabsf(s->action[i]) <= 1.0f);
			const float noise = s->action[i];
			noise_sum += noise;
			noise_square_sum += noise * noise;
		}
		if (step == 0U) {
			/* Fresh episode: zero current, integral and voltage history. */
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[1]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[3]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[4]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[5]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[7]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[8]);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, s->reference_A[0] / PMSM_DDPG_RATED_CURRENT_A, s->observation[0]);
			first_setpoint[0] = s->reference_A[0];
			first_setpoint[1] = s->reference_A[1];
		} else if (step < UZ_ACTOR_PMSM_SETPOINT_STEPS) {
			TEST_ASSERT_EQUAL_FLOAT(first_setpoint[0], s->reference_A[0]);
			TEST_ASSERT_EQUAL_FLOAT(first_setpoint[1], s->reference_A[1]);
		}
	}
	/* Noise up to 3 sigma of 0.3 on both axes exceeds the voltage circle now and then. */
	TEST_ASSERT_GREATER_THAN_UINT32(0U, clamped);
	const float count = 2.0f * (float)TRAINING_SAMPLES;
	const float mean = noise_sum / count;
	const float spread = sqrtf((noise_square_sum / count) - (mean * mean));
	/* Clipping at +-1 (3.3 sigma) is negligible. */
	TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.0f, mean);
	TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.3f, spread);
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	uz_actor_pmsm_replay_step();
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_actor_pmsm_replay_signals.sample);
}

/* Large exploration on a zero policy drives the currents past I_max now and then. */
void test_overcurrent_termination_ends_training_episodes_within_the_isr_budget(void) {
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_noise_sigma(1.0f);
	uz_actor_pmsm_replay_set_overcurrent_termination(0.5f); /* invalid: ignored */
	uz_actor_pmsm_replay_start(1.0f);
	for (uint32_t k = 0U; k < TRAINING_SAMPLES; ++k) {
		uz_actor_pmsm_replay_step();
		TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_actor_pmsm_replay_signals.terminated);
	}
	uz_actor_pmsm_replay_step();
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());

	uz_actor_pmsm_replay_set_overcurrent_termination(1.0f);
	uz_actor_pmsm_replay_start(1.0f);
	uint32_t terminations = 0U;
	uint32_t episodes = 0U;
	float expected_step = 0.0f;
	for (uint32_t k = 0U; k < TRAINING_SAMPLES; ++k) {
		uz_actor_pmsm_replay_step();
		if (k == 0U) {
			uz_actor_pmsm_replay_set_overcurrent_termination(0.0f); /* ignored while active */
		}
		const struct uz_actor_pmsm_replay_signals *s = &uz_actor_pmsm_replay_signals;
		TEST_ASSERT_EQUAL_FLOAT((float)(k + 1U), s->sample);
		TEST_ASSERT_EQUAL_FLOAT(expected_step, s->episode_step);
		const bool overcurrent = hypotf(s->current_A[0], s->current_A[1]) > PMSM_DDPG_MAX_CURRENT_A;
		TEST_ASSERT_EQUAL_FLOAT(overcurrent ? 1.0f : 0.0f, s->terminated);
		if (s->episode_step == 0.0f) {
			++episodes;
			/* A new episode after a termination starts from the reset state. */
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->current_A[0]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->current_A[1]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[1]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[3]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[7]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[8]);
		}
		terminations += (s->terminated == 1.0f) ? 1U : 0U;
		const bool ends = (s->terminated == 1.0f) ||
		                  (s->episode_step == (float)(UZ_ACTOR_PMSM_STEPS_PER_EPISODE - 1U));
		expected_step = ends ? 0.0f : expected_step + 1.0f;
	}
	TEST_ASSERT_GREATER_THAN_UINT32(0U, terminations);
	TEST_ASSERT_GREATER_THAN_UINT32(UZ_ACTOR_PMSM_TRAINING_EPISODES, episodes);
	uz_actor_pmsm_replay_step(); /* the ISR budget ends the batch */
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_actor_pmsm_replay_signals.sample);
}

void test_evaluation_is_greedy_on_reference_setpoints_and_repeatable(void) {
	static float first[EVALUATION_SAMPLES][2];
	upload_policy(0.1f);
	uz_actor_pmsm_replay_set_noise_sigma(0.3f);
	uz_actor_pmsm_replay_set_overcurrent_termination(1.0f); /* training only */
	for (uint32_t repeat = 0U; repeat < 2U; ++repeat) {
		uz_actor_pmsm_replay_start(2.0f);
		for (uint32_t k = 0U; k < EVALUATION_SAMPLES; ++k) {
			uz_actor_pmsm_replay_step();
			const struct uz_actor_pmsm_replay_signals *s = &uz_actor_pmsm_replay_signals;
			TEST_ASSERT_EQUAL_FLOAT(2.0f, s->mode);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->noise_sigma);
			TEST_ASSERT_EQUAL_FLOAT(UZ_ACTOR_PMSM_EVALUATION_SPEED_RPM, s->speed_rpm);
			TEST_ASSERT_EQUAL_FLOAT((float)(k % UZ_ACTOR_PMSM_STEPS_PER_EPISODE), s->episode_step);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
			if (k == 0U) {
				TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[0]);
				TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[1]);
			} else if (k == 50U) {
				TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, -1.0f * PMSM_DDPG_RATED_CURRENT_A / 4.2f, s->reference_A[0]);
				TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, 1.0f * PMSM_DDPG_RATED_CURRENT_A / 4.2f, s->reference_A[1]);
			} else if (k == EVALUATION_SAMPLES - 1U) {
				TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[0]); /* wraps to setpoint 0 */
			}
			for (uint32_t i = 0U; i < 2U; ++i) {
				if (repeat == 0U) {
					first[k][i] = s->action[i];
				} else {
					TEST_ASSERT_EQUAL_FLOAT(first[k][i], s->action[i]);
				}
			}
			TEST_ASSERT_TRUE(isfinite(s->current_A[0]) && isfinite(s->current_A[1]));
			TEST_ASSERT_TRUE(hypotf(s->applied_voltage_V[0], s->applied_voltage_V[1]) <= (48.0f / 1.732050808f) + 1.0e-4f);
		}
		uz_actor_pmsm_replay_step();
		TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	}
}
#endif
