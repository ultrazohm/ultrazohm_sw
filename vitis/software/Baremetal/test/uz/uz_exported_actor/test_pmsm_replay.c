/* Copyright Contributors to the UltraZohm project. SPDX-License-Identifier: Apache-2.0 */
#ifdef TEST
#include "unity.h"
#include <math.h>
#include "uz_actor_pmsm_replay.h"
#include "uz_actor_pt1_replay.h"
#include "pmsm_ddpg_config.h"
#include "uz_music_player.h"
TEST_SOURCE_FILE("uz_actor_pmsm_replay.c")
TEST_SOURCE_FILE("uz_inclined_sine_jerk_free.c")
TEST_SOURCE_FILE("uz_music_player.c")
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

#define TABLE_SCALE (UZ_ACTOR_PMSM_REFERENCE_LIMIT_A / 4.2f)

static const struct uz_actor_pmsm_replay_signals *const s = &uz_actor_pmsm_replay_signals;

static void write_parameter(uint32_t layer, uint32_t kind, uint32_t index, float value) {
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_LAYER, (float)layer);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TYPE, (float)kind);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_INDEX, (float)index);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_VALUE, value);
}

/* Small policy through the IPC upload path (target 3); scale 0 is the zero policy. */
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

static struct uz_actor_pmsm_replay_inputs model_inputs(float speed_rpm) {
	const struct uz_actor_pmsm_replay_inputs inputs = {
	        .plant = UZ_PMSM_REPLAY_PLANT_SWMODEL, .control_state = true, .inverter_enabled = false,
	        .speed_reference_rpm = speed_rpm, .current_dq_A = {0.0f, 0.0f}, .current_abc_A = {0.0f, 0.0f, 0.0f},
	        .speed_rpm = 0.0f, .dc_voltage_V = 0.0f};
	return inputs;
}

/* Settled, current-free DUT with the DC link up. */
static struct uz_actor_pmsm_replay_inputs real_inputs(float speed_rpm) {
	const struct uz_actor_pmsm_replay_inputs inputs = {
	        .plant = UZ_PMSM_REPLAY_PLANT_REAL, .control_state = true, .inverter_enabled = true, .prime_mover_enabled = true,
	        .speed_reference_rpm = speed_rpm, .current_dq_A = {0.0f, 0.0f}, .current_abc_A = {0.0f, 0.0f, 0.0f},
	        .speed_rpm = speed_rpm, .dc_voltage_V = 48.0f};
	return inputs;
}

static struct uz_actor_pmsm_replay_outputs start(float mode, struct uz_actor_pmsm_replay_inputs inputs) {
	uz_actor_pmsm_replay_start(mode);
	return uz_actor_pmsm_replay_step(inputs);
}

static void assert_rejected(enum uz_actor_pmsm_replay_reject reason) {
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)reason, s->reject);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->sample);
}

/* Catalog of this test instead of uz_music_song_catalog.c: a song with two channels and one with one.
 * Its header is not included: Ceedling would link uz_music_song_catalog.c for it. */
uint32_t uz_music_song_catalog_count(void);
uint32_t uz_music_song_catalog_firmware_count(void);
const struct uz_music_player_song *uz_music_song_catalog_get(uint32_t index);
#define TEST_SONG_FRAMES 3000U
#define TEST_MONO_FRAMES 700U
static int16_t test_song_samples[2U * TEST_SONG_FRAMES];
static int16_t test_mono_samples[TEST_MONO_FRAMES];
static const struct uz_music_player_song test_songs[2] = {
        {.samples = test_song_samples, .frames = TEST_SONG_FRAMES, .channels = 2U},
        {.samples = test_mono_samples, .frames = TEST_MONO_FRAMES, .channels = 1U}};

uint32_t uz_music_song_catalog_count(void) {
	return 2U;
}

/* The second song counts as loaded at runtime. */
uint32_t uz_music_song_catalog_firmware_count(void) {
	return 1U;
}

const struct uz_music_player_song *uz_music_song_catalog_get(uint32_t index) {
	return &test_songs[index];
}

static float test_song_direct(uint32_t frame) {
	return (float)test_song_samples[2U * frame] / UZ_MUSIC_PLAYER_FULL_SCALE;
}

static float test_song_quadrature(uint32_t frame) {
	return (float)test_song_samples[(2U * frame) + 1U] / UZ_MUSIC_PLAYER_FULL_SCALE;
}

void setUp(void) {
	static bool initialized = false;
	if (!initialized) {
		for (uint32_t frame = 0U; frame < TEST_SONG_FRAMES; frame++) {
			test_song_samples[2U * frame] = (int16_t)((int32_t)(frame * 10U) - 15000);
			test_song_samples[(2U * frame) + 1U] = (int16_t)(20000 - (int32_t)(frame * 13U));
		}
		for (uint32_t frame = 0U; frame < TEST_MONO_FRAMES; frame++) {
			test_mono_samples[frame] = (int16_t)(30000 - (int32_t)(frame * 40U));
		}
		uz_actor_pt1_replay_init(10000.0f);
		uz_actor_pmsm_replay_init(10000.0f);
		initialized = true;
	}
	uz_actor_pmsm_replay_stop();
	uz_actor_pmsm_replay_set_noise_sigma(0.0f);
	uz_actor_pmsm_replay_set_reference_limit(UZ_ACTOR_PMSM_REFERENCE_LIMIT_A);
	uz_actor_pmsm_replay_set_exploration(0.0f);
	uz_actor_pmsm_replay_set_song_episode_time(UZ_ACTOR_PMSM_SONG_EPISODE_DEFAULT_S);
	uz_actor_pmsm_replay_set_integral_gain(PMSM_DDPG_INTEGRAL_GAIN_DEFAULT);
	uz_actor_pmsm_replay_set_no_jump(0.0f);
	uz_actor_pmsm_replay_set_seed(1.0f);
	/* Outside control state: clears the phase-current sum counter. */
	struct uz_actor_pmsm_replay_inputs idle = model_inputs(0.0f);
	idle.control_state = false;
	(void)uz_actor_pmsm_replay_step(idle);
}

void tearDown(void) {
	uz_actor_pmsm_replay_stop();
}

/* Must stay the first test: it needs the boot state without an uploaded actor. */
void test_start_requires_upload_valid_mode_control_state_and_plant(void) {
	/* Zero boot weights would command zero voltage, i.e. short-circuit a spinning DUT. */
	TEST_ASSERT_FALSE(uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PMSM_DDPG));
	TEST_ASSERT_TRUE(uz_actor_pt1_update_parameters_ready(UZ_PT1_REPLAY_DQN));
	(void)start(1.0f, model_inputs(0.0f));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_PARAMETERS);

	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, 3.0f);
	uz_actor_pt1_update_begin();
	(void)start(1.0f, model_inputs(0.0f));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_PARAMETERS);
	uz_actor_pt1_update_finish(); /* incomplete: PMSM parameters stay invalid */
	TEST_ASSERT_EQUAL_FLOAT(4.0f, uz_actor_pt1_update_status.error);
	uz_actor_pt1_replay_stop();
	(void)start(1.0f, model_inputs(0.0f));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_PARAMETERS);

	upload_policy(0.1f);
	TEST_ASSERT_TRUE(uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PMSM_DDPG));
	const float invalid[] = {6.0f, 1.5f, -1.0f, NAN};
	for (uint32_t i = 0U; i < 4U; ++i) {
		(void)start(invalid[i], model_inputs(0.0f));
		assert_rejected(UZ_PMSM_REPLAY_REJECT_MODE);
	}
	struct uz_actor_pmsm_replay_inputs inputs = model_inputs(0.0f);
	inputs.control_state = false;
	(void)start(1.0f, inputs);
	assert_rejected(UZ_PMSM_REPLAY_REJECT_NOT_ENABLED);
	inputs = model_inputs(0.0f);
	inputs.plant = UZ_PMSM_REPLAY_PLANT_NONE;
	(void)start(1.0f, inputs);
	assert_rejected(UZ_PMSM_REPLAY_REJECT_NOT_ENABLED);
	(void)start(1.0f, model_inputs(NAN));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_SPEED);

	/* A request is consumed by one step: no start without a new command. */
	(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());

	(void)start(1.0f, model_inputs(0.0f));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_REJECT_NONE, s->reject);
	TEST_ASSERT_EQUAL_FLOAT(1.0f, s->sample);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_PLANT_SWMODEL, s->plant);
	(void)start(2.0f, model_inputs(0.0f));
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_REJECT_BUSY, s->reject);
	TEST_ASSERT_EQUAL_FLOAT(1.0f, s->mode); /* the running episode is untouched */
	TEST_ASSERT_EQUAL_FLOAT(2.0f, s->sample);
}

void test_real_plant_start_needs_enabled_inverter_settled_speed_zero_current_and_dc_link(void) {
	upload_policy(0.1f);
	struct uz_actor_pmsm_replay_inputs inputs = real_inputs(600.0f);
	inputs.inverter_enabled = false;
	(void)start(1.0f, inputs);
	assert_rejected(UZ_PMSM_REPLAY_REJECT_NOT_ENABLED);

	inputs = real_inputs(600.0f);
	inputs.speed_rpm = 600.0f - UZ_ACTOR_PMSM_SPEED_TOLERANCE_RPM - 1.0f;
	(void)start(1.0f, inputs);
	assert_rejected(UZ_PMSM_REPLAY_REJECT_SPEED);
	inputs.speed_rpm = NAN;
	(void)start(1.0f, inputs);
	assert_rejected(UZ_PMSM_REPLAY_REJECT_SPEED);

	inputs = real_inputs(600.0f);
	inputs.current_abc_A[2] = -(UZ_ACTOR_PMSM_START_CURRENT_LIMIT_A + 0.1f);
	(void)start(1.0f, inputs);
	assert_rejected(UZ_PMSM_REPLAY_REJECT_CURRENT);

	inputs = real_inputs(600.0f);
	inputs.dc_voltage_V = UZ_ACTOR_PMSM_MIN_DC_VOLTAGE_V - 1.0f;
	(void)start(1.0f, inputs);
	assert_rejected(UZ_PMSM_REPLAY_REJECT_DC_VOLTAGE);

	inputs = real_inputs(600.0f);
	inputs.speed_rpm = 600.0f + UZ_ACTOR_PMSM_SPEED_TOLERANCE_RPM - 1.0f;
	(void)start(1.0f, inputs);
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_PLANT_REAL, s->plant);
	TEST_ASSERT_EQUAL_FLOAT(48.0f, s->dc_voltage_V);
	TEST_ASSERT_EQUAL_FLOAT(inputs.speed_rpm, s->speed_rpm);
}

void test_short_model_episode_reference_timing_tristated_first_interval_and_done(void) {
	/* A random policy is no controller: small weights and a low speed keep the currents far
	 * below the trip limit (back-EMF 0.9 V at 50 rpm). */
	upload_policy(0.02f);
	uz_actor_pmsm_replay_set_seed(7.0f);
	uz_actor_pmsm_replay_start(1.0f);
	float first[2] = {0.0f, 0.0f};
	float second[2] = {0.0f, 0.0f};
	float previous_command[2] = {0.0f, 0.0f};
	float deviation_rpm = 0.0f;
	float deviation_integral = 0.0f;
	bool speed_moved = false;
	for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_STEPS_PER_EPISODE; ++j) {
		const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(model_inputs(50.0f));
		/* The software model never drives a PWM block and a normal episode never stops the platform. */
		TEST_ASSERT_FALSE(outputs.release_pwm);
		TEST_ASSERT_FALSE(outputs.command_valid);
		TEST_ASSERT_FALSE(outputs.stop_platform);
		TEST_ASSERT_EQUAL_FLOAT((float)(j + 1U), s->sample);
		TEST_ASSERT_EQUAL_FLOAT((float)j, s->episode_step);
		TEST_ASSERT_EQUAL_FLOAT(1.0f, s->mode);
		/* The speed of the model is the reference plus the deviation the q current causes on the
		 * bench; the actor observes that speed. The deviation advances in the released intervals. */
		TEST_ASSERT_FLOAT_WITHIN(1.0e-3f, 50.0f + deviation_rpm, s->speed_rpm);
		TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, s->speed_rpm / PMSM_DDPG_RATED_SPEED_RPM, s->observation[6]);
		speed_moved = speed_moved || (fabsf(s->speed_rpm - 50.0f) > 0.01f);
		if ((j > 0U) && ((j + 1U) < UZ_ACTOR_PMSM_STEPS_PER_EPISODE)) {
			const float sample_time_s = 1.0f / PMSM_DDPG_CONTROL_FREQUENCY_HZ;
			deviation_rpm += sample_time_s * ((UZ_ACTOR_PMSM_SPEED_DEVIATION_GAIN_RPM_PER_AS * s->current_A[1]) -
			                                  (UZ_ACTOR_PMSM_SPEED_DEVIATION_DAMPING_PER_S * deviation_rpm) - deviation_integral);
			deviation_integral += sample_time_s * UZ_ACTOR_PMSM_SPEED_DEVIATION_STIFFNESS_PER_S2 * deviation_rpm;
		}
		TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
		TEST_ASSERT_EQUAL_FLOAT(0.0f, s->noise_sigma);
		for (uint32_t i = 0U; i < 2U; ++i) {
			TEST_ASSERT_TRUE(fabsf(s->reference_A[i]) <= UZ_ACTOR_PMSM_REFERENCE_LIMIT_A);
			if (j == 0U) {
				first[i] = s->reference_A[i];
			} else if (j == UZ_ACTOR_PMSM_SETPOINT_STEPS) {
				second[i] = s->reference_A[i];
			} else {
				TEST_ASSERT_EQUAL_FLOAT((j < UZ_ACTOR_PMSM_SETPOINT_STEPS) ? first[i] : second[i], s->reference_A[i]);
			}
			/* One-step delay: the voltage of this interval is the command of the previous ISR. */
			TEST_ASSERT_EQUAL_FLOAT(previous_command[i], s->applied_voltage_V[i]);
			previous_command[i] = s->command_V[i];
		}
		if (j <= 1U) {
			/* Interval 0 is tristated: the model is not advanced, so the second sample is still current-free. */
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->current_A[0]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->current_A[1]);
		}
		if (j == 2U) {
			TEST_ASSERT_TRUE((fabsf(s->current_A[0]) + fabsf(s->current_A[1])) > 0.0f);
		}
		const bool last = (j + 1U) == UZ_ACTOR_PMSM_STEPS_PER_EPISODE;
		TEST_ASSERT_EQUAL_FLOAT(last ? (float)UZ_PMSM_REPLAY_STATE_DONE : (float)UZ_PMSM_REPLAY_STATE_RUN, s->state);
		TEST_ASSERT_EQUAL(!last, uz_actor_pmsm_replay_is_active());
	}
	TEST_ASSERT_TRUE((first[0] != second[0]) || (first[1] != second[1]));
	TEST_ASSERT_TRUE(speed_moved);
	/* One start command is exactly one episode. */
	(void)uz_actor_pmsm_replay_step(model_inputs(50.0f));
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->sample);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->mode);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
	TEST_ASSERT_EQUAL_FLOAT(50.0f, s->speed_rpm);
}

void test_real_plant_writes_first_command_before_release_and_tristates_on_last_sample(void) {
	upload_policy(0.1f);
	uz_actor_pmsm_replay_start(2.0f);
	for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_STEPS_PER_EPISODE; ++j) {
		struct uz_actor_pmsm_replay_inputs inputs = real_inputs(300.0f);
		inputs.current_dq_A[0] = 0.01f * (float)j;
		inputs.current_dq_A[1] = -0.02f * (float)j;
		const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(inputs);
		const bool last = (j + 1U) == UZ_ACTOR_PMSM_STEPS_PER_EPISODE;
		/* ISR 0 only writes the first command; the block is released from ISR 1 on, when the PWM
		 * already holds that command. The last sample is observed with the block tristated again. */
		TEST_ASSERT_EQUAL((j > 0U) && (!last), outputs.release_pwm);
		TEST_ASSERT_EQUAL(!last, outputs.command_valid);
		TEST_ASSERT_FALSE(outputs.stop_platform);
		TEST_ASSERT_EQUAL_FLOAT(s->command_V[0], outputs.voltage_dq_V[0]);
		TEST_ASSERT_EQUAL_FLOAT(s->command_V[1], outputs.voltage_dq_V[1]);
		TEST_ASSERT_TRUE(hypotf(outputs.voltage_dq_V[0], outputs.voltage_dq_V[1]) <= (pmsm_ddpg_config.voltage_limit * 1.0001f));
		/* The actor acts on the measurements of the real plant. */
		TEST_ASSERT_EQUAL_FLOAT(inputs.current_dq_A[0], s->current_A[0]);
		TEST_ASSERT_EQUAL_FLOAT(inputs.current_dq_A[1], s->current_A[1]);
		TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, inputs.current_dq_A[1] / PMSM_DDPG_RATED_CURRENT_A, s->observation[5]);
		TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 300.0f / PMSM_DDPG_RATED_SPEED_RPM, s->observation[6]);
		TEST_ASSERT_EQUAL_FLOAT(0.0f, s->noise_sigma);
		TEST_ASSERT_EQUAL_FLOAT((float)(j + 1U), s->sample);
	}
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
	const struct uz_actor_pmsm_replay_outputs idle = uz_actor_pmsm_replay_step(real_inputs(300.0f));
	TEST_ASSERT_FALSE(idle.release_pwm);
	TEST_ASSERT_FALSE(idle.command_valid);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->sample);
}

/* Largest reference magnitude of a sweep training episode at standstill with a zero policy. */
static float largest_sweep_reference_A(void) {
	float largest_A = 0.0f;
	uz_actor_pmsm_replay_start(3.0f);
	for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_SWEEP_STEPS; ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		largest_A = fmaxf(largest_A, fmaxf(fabsf(s->reference_A[0]), fabsf(s->reference_A[1])));
	}
	return largest_A;
}

static struct uz_actor_pmsm_replay_inputs free_shaft_inputs(float speed_rpm) {
	struct uz_actor_pmsm_replay_inputs inputs = real_inputs(0.0f);
	inputs.prime_mover_enabled = false;
	inputs.speed_rpm = speed_rpm;
	return inputs;
}

void test_free_shaft_starts_training_episodes_below_the_soft_speed_limit(void) {
	upload_policy(0.0f);
	/* Evaluation needs the prime mover. */
	(void)start(2.0f, free_shaft_inputs(0.0f));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_NOT_ENABLED);
	(void)start(4.0f, free_shaft_inputs(0.0f));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_NOT_ENABLED);

	/* Too fast in either direction. */
	(void)start(3.0f, free_shaft_inputs(UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM + 1.0f));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_SPEED);
	(void)start(3.0f, free_shaft_inputs(-(UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM + 1.0f)));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_SPEED);

	/* The shaft may turn with what the episode before left, whatever the speed reference of the disabled
	 * prime mover is. The actor observes that speed from the first step on. */
	struct uz_actor_pmsm_replay_inputs turning = free_shaft_inputs(-(UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM - 1.0f));
	turning.speed_reference_rpm = 500.0f;
	(void)start(3.0f, turning);
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_REJECT_NONE, s->reject);
	TEST_ASSERT_EQUAL_FLOAT(turning.speed_rpm, s->speed_rpm);
	uz_actor_pmsm_replay_stop();

	/* Standstill as well. */
	(void)start(3.0f, free_shaft_inputs(0.0f));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
}

void test_free_shaft_moves_an_applied_q_reference_to_its_mirror_image_without_a_step(void) {
	upload_policy(0.0f);
	(void)start(3.0f, free_shaft_inputs(0.0f));
	const float reference_q_A = s->reference_A[1];
	const float direction = (reference_q_A > 0.0f) ? 1.0f : -1.0f;
	const float above_rpm = direction * (UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM + 1.0f);
	TEST_ASSERT_TRUE(fabsf(reference_q_A) > 0.01f);

	/* Below the soft limit and while braking the reference is kept. */
	(void)uz_actor_pmsm_replay_step(free_shaft_inputs(direction * (UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM - 1.0f)));
	TEST_ASSERT_EQUAL_FLOAT(reference_q_A, s->reference_A[1]);
	(void)uz_actor_pmsm_replay_step(free_shaft_inputs(-above_rpm));
	TEST_ASSERT_EQUAL_FLOAT(reference_q_A, s->reference_A[1]);

	/* Above it the transition starts: no step in the ISR that detects it, nor in the next ones. */
	(void)uz_actor_pmsm_replay_step(free_shaft_inputs(above_rpm));
	TEST_ASSERT_EQUAL_FLOAT(reference_q_A, s->reference_A[1]);
	float previous_A = reference_q_A;
	float largest_step_A = 0.0f;
	/* The episode is in step 3 of its first reference: the transition ends before the next reference. */
	TEST_ASSERT_TRUE((UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS + 4U) < UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS);
	for (uint32_t step = 1U; step <= (UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS + 10U); step++) {
		/* The transition goes on when the shaft is slow again. */
		(void)uz_actor_pmsm_replay_step(free_shaft_inputs((step < 100U) ? above_rpm : 0.0f));
		largest_step_A = fmaxf(largest_step_A, fabsf(s->reference_A[1] - previous_A));
		/* Monotonic from the reference to its mirror image. */
		TEST_ASSERT_TRUE((direction * (previous_A - s->reference_A[1])) >= 0.0f);
		previous_A = s->reference_A[1];
		if (step == (UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS / 2U)) {
			TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, 0.0f, s->reference_A[1]);
		}
	}
	/* It stays at the mirror image afterwards. */
	TEST_ASSERT_EQUAL_FLOAT(-reference_q_A, s->reference_A[1]);
	/* Largest slope of the inclined sine: twice the mean slope. */
	TEST_ASSERT_TRUE(largest_step_A <= (1.01f * 4.0f * fabsf(reference_q_A) / (float)UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
}

void test_free_shaft_mirrors_a_new_q_reference_above_the_soft_speed_limit_at_once(void) {
	upload_policy(0.0f);
	/* Second reference of seed 1 on a shaft at standstill. */
	uz_actor_pmsm_replay_set_seed(1.0f);
	(void)start(3.0f, free_shaft_inputs(0.0f));
	for (uint32_t step = 1U; step <= UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS; step++) {
		(void)uz_actor_pmsm_replay_step(free_shaft_inputs(0.0f));
	}
	const float drawn_A = s->reference_A[1];
	uz_actor_pmsm_replay_stop();
	TEST_ASSERT_TRUE(fabsf(drawn_A) > 0.01f);

	/* The same episode with the shaft above the soft limit, in the direction that this reference accelerates. */
	uz_actor_pmsm_replay_set_seed(1.0f);
	(void)start(3.0f, free_shaft_inputs(0.0f));
	const float direction = (drawn_A > 0.0f) ? 1.0f : -1.0f;
	for (uint32_t step = 1U; step < UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS; step++) {
		(void)uz_actor_pmsm_replay_step(free_shaft_inputs(0.0f));
	}
	(void)uz_actor_pmsm_replay_step(free_shaft_inputs(direction * (UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM + 1.0f)));
	TEST_ASSERT_EQUAL_FLOAT(-drawn_A, s->reference_A[1]);
	(void)uz_actor_pmsm_replay_step(free_shaft_inputs(direction * (UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM + 1.0f)));
	TEST_ASSERT_EQUAL_FLOAT(-drawn_A, s->reference_A[1]);
}

/* Inclined sine, written out independently of the firmware. */
static float expected_transition(float start_A, float target_A, uint32_t step, uint32_t steps) {
	const double z = (step >= steps) ? 1.0 : ((double)step / (double)steps);
	const double pi = 3.14159265358979323846;
	return (float)((double)start_A + (((double)target_A - (double)start_A) * (z - (sin(2.0 * pi * z) / (2.0 * pi)))));
}

/* Runs the episode once with steps to get its setpoints and once without jumps, and compares every reference. */
static void assert_episode_without_jumps(float mode, uint32_t steps, uint32_t setpoint_steps) {
	static float setpoint_A[100][2];
	const uint32_t transition_steps = setpoint_steps / 2U;
	const uint32_t last_start = steps - 1U - transition_steps;
	uz_actor_pmsm_replay_set_no_jump(0.0f);
	uz_actor_pmsm_replay_set_seed(5.0f);
	uz_actor_pmsm_replay_start(mode);
	for (uint32_t j = 0U; j < steps; ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		TEST_ASSERT_TRUE((j / setpoint_steps) < 100U);
		setpoint_A[j / setpoint_steps][0] = s->reference_A[0];
		setpoint_A[j / setpoint_steps][1] = s->reference_A[1];
	}
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);

	uz_actor_pmsm_replay_set_no_jump(1.0f);
	uz_actor_pmsm_replay_set_seed(5.0f);
	uz_actor_pmsm_replay_start(mode);
	float start_A[2] = {0.0f, 0.0f};
	float target_A[2] = {0.0f, 0.0f};
	float previous_A[2] = {0.0f, 0.0f};
	uint32_t begin = 0U;
	for (uint32_t j = 0U; j < steps; ++j) {
		const bool last = (j == last_start);
		if (last || (((j % setpoint_steps) == 0U) && (j < last_start))) {
			begin = j;
			for (uint32_t axis = 0U; axis < 2U; ++axis) {
				start_A[axis] = previous_A[axis];
				target_A[axis] = last ? 0.0f : setpoint_A[j / setpoint_steps][axis];
			}
		}
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		for (uint32_t axis = 0U; axis < 2U; ++axis) {
			TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, expected_transition(start_A[axis], target_A[axis], j - begin, transition_steps),
			                         s->reference_A[axis]);
			/* Largest slope of the inclined sine over the largest distance, both ends of the range. */
			TEST_ASSERT_TRUE(fabsf(s->reference_A[axis] - previous_A[axis]) <=
			                 ((4.0f * UZ_ACTOR_PMSM_REFERENCE_LIMIT_A * 1.001f) / (float)transition_steps));
			previous_A[axis] = s->reference_A[axis];
		}
	}
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[0]);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[1]);
}

void test_no_jump_references_follow_the_inclined_sine_in_every_run_mode(void) {
	upload_policy(0.0f);
	assert_episode_without_jumps(1.0f, UZ_ACTOR_PMSM_STEPS_PER_EPISODE, UZ_ACTOR_PMSM_SETPOINT_STEPS);
	assert_episode_without_jumps(2.0f, UZ_ACTOR_PMSM_STEPS_PER_EPISODE, UZ_ACTOR_PMSM_SETPOINT_STEPS);
	assert_episode_without_jumps(3.0f, UZ_ACTOR_PMSM_SWEEP_STEPS, UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS);
	assert_episode_without_jumps(4.0f, UZ_ACTOR_PMSM_SWEEP_STEPS, UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS);
}

void test_no_jump_song_episode_of_any_length_ends_at_zero(void) {
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_exploration(4.0f);
	/* A setpoint would begin during the last transition, with it, and while the transition before still runs. */
	const uint32_t steps[3] = {12300U, 12501U, 12700U};
	for (uint32_t i = 0U; i < 3U; ++i) {
		uz_actor_pmsm_replay_set_song_episode_time((float)steps[i] / 10000.0f);
		assert_episode_without_jumps(5.0f, steps[i], UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS);
	}
}

void test_no_jump_free_shaft_turns_to_the_mirror_image_from_the_present_reference(void) {
	upload_policy(0.0f);
	const uint32_t transition_steps = UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS / 2U;
	/* The shaft becomes too fast during the first transition and after it, in both directions. */
	for (uint32_t seed = 1U; seed <= 8U; ++seed) {
		const uint32_t detected = ((seed % 2U) == 0U) ? 200U : 450U;
		uz_actor_pmsm_replay_set_no_jump(0.0f);
		uz_actor_pmsm_replay_set_seed((float)seed);
		(void)start(3.0f, free_shaft_inputs(0.0f));
		const float setpoint_A = s->reference_A[1];
		const float direction = (setpoint_A > 0.0f) ? 1.0f : -1.0f;
		uz_actor_pmsm_replay_stop();

		uz_actor_pmsm_replay_set_no_jump(1.0f);
		uz_actor_pmsm_replay_set_seed((float)seed);
		uz_actor_pmsm_replay_start(3.0f);
		float previous_A = 0.0f;
		float start_A = 0.0f;
		for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS; ++j) {
			const bool fast = (j >= detected);
			const float speed_rpm = fast ? (direction * (UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM + 1.0f)) : 0.0f;
			if (j == detected) {
				start_A = previous_A;
			}
			(void)uz_actor_pmsm_replay_step(free_shaft_inputs(speed_rpm));
			const float expected_A = fast ? expected_transition(start_A, -setpoint_A, j - detected, UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS)
			                              : expected_transition(0.0f, setpoint_A, j, transition_steps);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, expected_A, s->reference_A[1]);
			previous_A = s->reference_A[1];
		}
		TEST_ASSERT_EQUAL_FLOAT(-setpoint_A, s->reference_A[1]);
		uz_actor_pmsm_replay_stop();
	}
}

void test_no_jump_only_changes_between_episodes_and_takes_0_or_1(void) {
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_no_jump(1.0f);
	const float invalid[4] = {0.5f, -1.0f, 2.0f, NAN};
	for (uint32_t i = 0U; i < 4U; ++i) {
		uz_actor_pmsm_replay_set_no_jump(invalid[i]);
		(void)start(3.0f, model_inputs(0.0f));
		TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[0]);
		TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[1]);
		uz_actor_pmsm_replay_stop();
	}
	(void)start(3.0f, model_inputs(0.0f));
	uz_actor_pmsm_replay_set_no_jump(0.0f); /* Ignored: the episode runs. */
	uz_actor_pmsm_replay_stop();
	(void)start(3.0f, model_inputs(0.0f));
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->reference_A[1]);
	uz_actor_pmsm_replay_stop();
	uz_actor_pmsm_replay_set_no_jump(0.0f);
	(void)start(3.0f, model_inputs(0.0f));
	TEST_ASSERT_TRUE(fabsf(s->reference_A[1]) > 0.0f);
}

void test_dc_link_overvoltage_trips_the_real_plant_like_an_overcurrent(void) {
	upload_policy(0.0f);
	struct uz_actor_pmsm_replay_inputs inputs = real_inputs(300.0f);
	(void)start(3.0f, inputs);
	inputs.dc_voltage_V = UZ_ACTOR_PMSM_MAX_DC_VOLTAGE_V;
	struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(inputs);
	TEST_ASSERT_TRUE(outputs.release_pwm);
	TEST_ASSERT_FALSE(outputs.stop_platform);

	inputs.dc_voltage_V = UZ_ACTOR_PMSM_MAX_DC_VOLTAGE_V + 0.1f;
	outputs = uz_actor_pmsm_replay_step(inputs);
	TEST_ASSERT_FALSE(outputs.release_pwm);
	TEST_ASSERT_FALSE(outputs.command_valid);
	TEST_ASSERT_TRUE(outputs.stop_platform);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_DC_OVERVOLTAGE, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_TRIPPED, s->state);

	/* The same on a free shaft; the software model has no DC link. */
	struct uz_actor_pmsm_replay_inputs free_shaft = free_shaft_inputs(0.0f);
	(void)start(3.0f, free_shaft);
	free_shaft.dc_voltage_V = UZ_ACTOR_PMSM_MAX_DC_VOLTAGE_V + 0.1f;
	outputs = uz_actor_pmsm_replay_step(free_shaft);
	TEST_ASSERT_TRUE(outputs.stop_platform);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_DC_OVERVOLTAGE, s->terminated);
	struct uz_actor_pmsm_replay_inputs model = model_inputs(0.0f);
	(void)start(3.0f, model);
	model.dc_voltage_V = UZ_ACTOR_PMSM_MAX_DC_VOLTAGE_V + 10.0f;
	outputs = uz_actor_pmsm_replay_step(model);
	TEST_ASSERT_FALSE(outputs.stop_platform);
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
}

void test_free_shaft_speed_limit_ends_the_episode_without_platform_stop(void) {
	upload_policy(0.0f);
	(void)start(3.0f, free_shaft_inputs(0.0f));
	struct uz_actor_pmsm_replay_outputs outputs =
	        uz_actor_pmsm_replay_step(free_shaft_inputs(UZ_ACTOR_PMSM_FREE_SHAFT_SPEED_LIMIT_RPM - 1.0f));
	TEST_ASSERT_TRUE(outputs.release_pwm);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_NOT_TERMINATED, s->terminated);

	outputs = uz_actor_pmsm_replay_step(free_shaft_inputs(-(UZ_ACTOR_PMSM_FREE_SHAFT_SPEED_LIMIT_RPM + 1.0f)));
	TEST_ASSERT_FALSE(outputs.release_pwm);
	TEST_ASSERT_FALSE(outputs.command_valid);
	TEST_ASSERT_FALSE(outputs.stop_platform);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_SPEED_LIMIT, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
	TEST_ASSERT_EQUAL_FLOAT(3.0f, s->sample);

	/* An overcurrent above the speed limit is still a trip with platform stop. */
	(void)start(3.0f, free_shaft_inputs(0.0f));
	struct uz_actor_pmsm_replay_inputs overcurrent = free_shaft_inputs(UZ_ACTOR_PMSM_FREE_SHAFT_SPEED_LIMIT_RPM + 1.0f);
	overcurrent.current_abc_A[0] = UZ_ACTOR_PMSM_TRIP_CURRENT_A + 0.5f;
	overcurrent.current_abc_A[1] = -(UZ_ACTOR_PMSM_TRIP_CURRENT_A + 0.5f);
	outputs = uz_actor_pmsm_replay_step(overcurrent);
	TEST_ASSERT_TRUE(outputs.stop_platform);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_OVERCURRENT, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_TRIPPED, s->state);
}

void test_song_exploration_adds_its_two_channels_to_the_voltages_and_goes_on_over_episodes(void) {
	const float sigma = 0.1f;
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_noise_sigma(sigma);
	uz_actor_pmsm_replay_set_exploration(4.0f);
	uz_actor_pmsm_replay_set_song_episode_time(1.0f);
	/* The actor outputs 0, so the logged action is the exploration signal. */
	(void)start(5.0f, model_inputs(0.0f));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	for (uint32_t step = 0U; step < 10000U; step++) {
		const uint32_t frame = step % TEST_SONG_FRAMES;
		TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, sigma * test_song_direct(frame), s->action[0]);
		TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, sigma * test_song_quadrature(frame), s->action[1]);
		TEST_ASSERT_EQUAL_FLOAT((float)(step + 1U), s->sample);
		if (step < 9999U) {
			TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
			(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		}
	}
	/* One second at 10 kHz. */
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);

	/* The next episode goes on in the song, also when the host selects the same song again. */
	uz_actor_pmsm_replay_set_exploration(4.0f);
	(void)start(5.0f, model_inputs(0.0f));
	TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, sigma * test_song_direct(10000U % TEST_SONG_FRAMES), s->action[0]);
	uz_actor_pmsm_replay_stop();

	/* Another song starts at its beginning; one channel leaves the q axis alone. It is the song that was
	 * loaded at runtime, which has its own selector. */
	uz_actor_pmsm_replay_set_exploration(1000.0f);
	(void)start(5.0f, model_inputs(0.0f));
	TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, sigma * ((float)test_mono_samples[0] / UZ_MUSIC_PLAYER_FULL_SCALE), s->action[0]);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->action[1]);
	uz_actor_pmsm_replay_stop();
	uz_actor_pmsm_replay_set_exploration(4.0f);
	(void)start(5.0f, model_inputs(0.0f));
	TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, sigma * test_song_direct(0U), s->action[0]);
}

void test_song_selection_and_episode_time_are_checked(void) {
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_noise_sigma(0.1f);
	uz_actor_pmsm_replay_set_exploration(4.0f);
	uz_actor_pmsm_replay_set_song_episode_time(2.0f);
	/* Not a song of the catalog: the selection stays. Invalid times are ignored as well. */
	uz_actor_pmsm_replay_set_exploration(6.0f);
	uz_actor_pmsm_replay_set_song_episode_time(UZ_ACTOR_PMSM_SONG_EPISODE_MIN_S - 0.1f);
	uz_actor_pmsm_replay_set_song_episode_time(UZ_ACTOR_PMSM_SONG_EPISODE_MAX_S + 1.0f);
	uz_actor_pmsm_replay_set_song_episode_time(NAN);
	(void)start(5.0f, model_inputs(0.0f));
	/* Ignored while an episode runs. */
	uz_actor_pmsm_replay_set_song_episode_time(1.0f);
	uint32_t steps = 1U;
	while (uz_actor_pmsm_replay_is_active() && (steps < 100000U)) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		steps++;
	}
	TEST_ASSERT_EQUAL_UINT32(20000U, steps);

	/* With the melody, run mode 5 keeps the length of the melody. */
	uz_actor_pmsm_replay_set_exploration(2.0f);
	(void)start(5.0f, model_inputs(0.0f));
	steps = 1U;
	while (uz_actor_pmsm_replay_is_active() && (steps < (2U * UZ_ACTOR_PMSM_MELODY_STEPS))) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		steps++;
	}
	TEST_ASSERT_EQUAL_UINT32(UZ_ACTOR_PMSM_MELODY_STEPS, steps);
}

/* Integrated d-axis error observation after 500 steps of the first reference of seed 1; the
 * actor commands 0 V, so the model current stays zero and the error is the reference. */
static float integral_observation(void) {
	uz_actor_pmsm_replay_set_seed(1.0f);
	uz_actor_pmsm_replay_start(3.0f);
	for (uint32_t step = 0U; step < 500U; step++) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
	}
	const float observation = s->observation[1];
	uz_actor_pmsm_replay_stop();
	return observation;
}

void test_integral_gain_scales_the_integrated_error_observations(void) {
	upload_policy(0.0f);
	/* After boot: the sum of the normalized error over the steps, as in the IEMDC reference. */
	TEST_ASSERT_EQUAL_FLOAT(1.0f, pmsm_ddpg_get_integral_gain());
	const float sum = integral_observation();
	const float error = s->observation[0];
	TEST_ASSERT_TRUE(fabsf(error) > 1.0e-3f);
	TEST_ASSERT_FLOAT_WITHIN(2.0f * fabsf(error), 500.0f * error, sum);

	/* 1 / f_c: the time integral, 1 after one second of rated-current error. */
	uz_actor_pmsm_replay_set_integral_gain(1.0e-4f);
	TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 1.0e-4f * sum, integral_observation());

	/* Values outside of 0 to the largest gain are ignored. */
	uz_actor_pmsm_replay_set_integral_gain(-0.1f);
	uz_actor_pmsm_replay_set_integral_gain(PMSM_DDPG_INTEGRAL_GAIN_MAX + 0.1f);
	uz_actor_pmsm_replay_set_integral_gain(NAN);
	TEST_ASSERT_EQUAL_FLOAT(1.0e-4f, pmsm_ddpg_get_integral_gain());

	/* Ignored while an episode runs. */
	uz_actor_pmsm_replay_start(3.0f);
	(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
	uz_actor_pmsm_replay_set_integral_gain(1.0f);
	uz_actor_pmsm_replay_stop();
	TEST_ASSERT_EQUAL_FLOAT(1.0e-4f, pmsm_ddpg_get_integral_gain());

	/* 0 switches both observations off; the error observation is not affected. */
	uz_actor_pmsm_replay_set_integral_gain(0.0f);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, integral_observation());
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->observation[3]);
	TEST_ASSERT_EQUAL_FLOAT(error, s->observation[0]);
}

void test_reference_limit_sets_the_range_of_training_references(void) {
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_reference_limit(0.5f);
	/* 200 uniform draws: the largest one is close to the range and never above it. */
	const float limited_A = largest_sweep_reference_A();
	TEST_ASSERT_TRUE((limited_A <= 0.5f) && (limited_A > 0.45f));

	/* Values outside of 0 (excluded) to the largest range are ignored. */
	uz_actor_pmsm_replay_set_reference_limit(0.0f);
	uz_actor_pmsm_replay_set_reference_limit(-1.0f);
	uz_actor_pmsm_replay_set_reference_limit(UZ_ACTOR_PMSM_REFERENCE_LIMIT_A + 0.1f);
	uz_actor_pmsm_replay_set_reference_limit(NAN);
	TEST_ASSERT_TRUE(largest_sweep_reference_A() <= 0.5f);

	/* Ignored while an episode runs. */
	uz_actor_pmsm_replay_start(3.0f);
	(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
	uz_actor_pmsm_replay_set_reference_limit(UZ_ACTOR_PMSM_REFERENCE_LIMIT_A);
	uz_actor_pmsm_replay_stop();
	TEST_ASSERT_TRUE(largest_sweep_reference_A() <= 0.5f);

	uz_actor_pmsm_replay_set_reference_limit(UZ_ACTOR_PMSM_REFERENCE_LIMIT_A);
	const float full_A = largest_sweep_reference_A();
	TEST_ASSERT_TRUE((full_A <= UZ_ACTOR_PMSM_REFERENCE_LIMIT_A) && (full_A > 1.8f));

	/* The evaluation table does not depend on the range. */
	uz_actor_pmsm_replay_set_reference_limit(0.5f);
	uz_actor_pmsm_replay_set_seed(1.0f);
	uz_actor_pmsm_replay_start(4.0f);
	for (uint32_t j = 0U; j < (UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS + 17U); ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
	}
	TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, TABLE_SCALE * 1.0f, s->reference_A[1]);
}

void test_sweep_episode_has_100_references_of_1000_steps(void) {
	upload_policy(0.0f); /* zero policy at standstill: the model stays current-free */
	uz_actor_pmsm_replay_set_seed(3.0f);
	uz_actor_pmsm_replay_start(3.0f);
	float reference[2] = {0.0f, 0.0f};
	uint32_t changes = 0U;
	for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_SWEEP_STEPS; ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		if ((j % UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS) == 0U) {
			if ((j > 0U) && ((reference[0] != s->reference_A[0]) || (reference[1] != s->reference_A[1]))) {
				++changes;
			}
			reference[0] = s->reference_A[0];
			reference[1] = s->reference_A[1];
			TEST_ASSERT_TRUE(fabsf(reference[0]) <= UZ_ACTOR_PMSM_REFERENCE_LIMIT_A);
			TEST_ASSERT_TRUE(fabsf(reference[1]) <= UZ_ACTOR_PMSM_REFERENCE_LIMIT_A);
		} else if ((reference[0] != s->reference_A[0]) || (reference[1] != s->reference_A[1])) {
			TEST_FAIL_MESSAGE("reference changed inside a 0.1 s segment");
		} else {
			/* Reference held. */
		}
		if (s->sample != (float)(j + 1U)) {
			TEST_FAIL_MESSAGE("sample index is not contiguous");
		}
	}
	TEST_ASSERT_EQUAL_UINT32(UZ_ACTOR_PMSM_SWEEP_REFERENCES - 1U, changes);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_ACTOR_PMSM_SWEEP_STEPS, s->sample);
	TEST_ASSERT_EQUAL_FLOAT(3.0f, s->mode);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
}

void test_real_overcurrent_tristates_in_the_detecting_isr_and_requests_the_platform_stop(void) {
	upload_policy(0.1f);
	(void)start(1.0f, real_inputs(900.0f));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	for (uint32_t j = 1U; j < 10U; ++j) {
		struct uz_actor_pmsm_replay_inputs inputs = real_inputs(900.0f);
		inputs.current_abc_A[1] = -UZ_ACTOR_PMSM_TRIP_CURRENT_A; /* at the limit is not above it */
		inputs.current_abc_A[2] = UZ_ACTOR_PMSM_TRIP_CURRENT_A;
		const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(inputs);
		TEST_ASSERT_FALSE(outputs.stop_platform);
		TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
	}
	struct uz_actor_pmsm_replay_inputs inputs = real_inputs(900.0f);
	inputs.current_abc_A[1] = -(UZ_ACTOR_PMSM_TRIP_CURRENT_A + 0.01f);
	inputs.current_dq_A[1] = 5.0f;
	const struct uz_actor_pmsm_replay_outputs trip = uz_actor_pmsm_replay_step(inputs);
	TEST_ASSERT_FALSE(trip.release_pwm);
	TEST_ASSERT_FALSE(trip.command_valid);
	TEST_ASSERT_TRUE(trip.stop_platform);
	/* The terminal sample is logged with its observation. */
	TEST_ASSERT_EQUAL_FLOAT(11.0f, s->sample);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_OVERCURRENT, s->terminated);
	TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 5.0f / PMSM_DDPG_RATED_CURRENT_A, s->observation[5]);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_TRIPPED, s->state);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());

	const struct uz_actor_pmsm_replay_outputs after = uz_actor_pmsm_replay_step(real_inputs(900.0f));
	TEST_ASSERT_FALSE(after.release_pwm);
	TEST_ASSERT_FALSE(after.stop_platform); /* requested once */
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->sample);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_TRIPPED, s->state);
}

void test_model_overcurrent_takes_the_same_path(void) {
	/* Zero voltage at 900 rpm is a short circuit of the model: about 19 A in steady state. */
	upload_policy(0.0f);
	uz_actor_pmsm_replay_start(1.0f);
	bool tripped = false;
	for (uint32_t j = 0U; (j < UZ_ACTOR_PMSM_STEPS_PER_EPISODE) && (!tripped); ++j) {
		const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(model_inputs(900.0f));
		tripped = outputs.stop_platform;
		if (!tripped) {
			TEST_ASSERT_TRUE(hypotf(s->current_A[0], s->current_A[1]) <= UZ_ACTOR_PMSM_TRIP_CURRENT_A);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
		}
	}
	TEST_ASSERT_TRUE(tripped);
	TEST_ASSERT_TRUE(hypotf(s->current_A[0], s->current_A[1]) > UZ_ACTOR_PMSM_TRIP_CURRENT_A);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_OVERCURRENT, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_TRIPPED, s->state);
	TEST_ASSERT_TRUE(s->sample > 2.0f);
	TEST_ASSERT_TRUE(s->sample < 40.0f);
}

void test_phase_current_sum_trips_after_five_consecutive_samples(void) {
	upload_policy(0.1f);
	struct uz_actor_pmsm_replay_inputs bad = real_inputs(100.0f);
	bad.current_abc_A[0] = 0.6f;
	bad.current_abc_A[1] = 0.6f; /* sum 1.2 A, every phase far below the overcurrent limit */

	uz_actor_pmsm_replay_start(1.0f);
	(void)uz_actor_pmsm_replay_step(real_inputs(100.0f));
	for (uint32_t i = 0U; i < (UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES - 1U); ++i) {
		TEST_ASSERT_FALSE(uz_actor_pmsm_replay_step(bad).stop_platform);
	}
	/* One plausible sample restarts the count. */
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_step(real_inputs(100.0f)).stop_platform);
	for (uint32_t i = 0U; i < (UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES - 1U); ++i) {
		TEST_ASSERT_FALSE(uz_actor_pmsm_replay_step(bad).stop_platform);
	}
	const struct uz_actor_pmsm_replay_outputs trip = uz_actor_pmsm_replay_step(bad);
	TEST_ASSERT_TRUE(trip.stop_platform);
	TEST_ASSERT_FALSE(trip.release_pwm);
	TEST_ASSERT_FALSE(trip.command_valid);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_PHASE_SUM, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_TRIPPED, s->state);
	TEST_ASSERT_TRUE(s->sample > 0.0f);

	/* Between episodes: the platform is stopped, but there is no sample to terminate. */
	uz_actor_pmsm_replay_stop();
	struct uz_actor_pmsm_replay_inputs idle = real_inputs(100.0f);
	idle.control_state = false;
	(void)uz_actor_pmsm_replay_step(idle);
	(void)start(2.0f, real_inputs(100.0f));
	uz_actor_pmsm_replay_stop();
	(void)uz_actor_pmsm_replay_step(real_inputs(100.0f));
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_ABORTED, s->state);
	for (uint32_t i = 0U; i < (UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES - 1U); ++i) {
		TEST_ASSERT_FALSE(uz_actor_pmsm_replay_step(bad).stop_platform);
	}
	uz_actor_pmsm_replay_start(1.0f); /* a start in the tripping ISR is dropped */
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_step(bad).stop_platform);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->sample);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_TRIPPED, s->state);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());

	/* Not supervised outside control state or in the other plant selections. */
	bad.control_state = false;
	for (uint32_t i = 0U; i < (2U * UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES); ++i) {
		TEST_ASSERT_FALSE(uz_actor_pmsm_replay_step(bad).stop_platform);
	}
	bad.control_state = true;
	bad.plant = UZ_PMSM_REPLAY_PLANT_NONE;
	for (uint32_t i = 0U; i < (2U * UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES); ++i) {
		TEST_ASSERT_FALSE(uz_actor_pmsm_replay_step(bad).stop_platform);
	}
}

void test_dc_link_undervoltage_stops_without_termination(void) {
	upload_policy(0.1f);
	uz_actor_pmsm_replay_start(1.0f);
	for (uint32_t j = 0U; j < 5U; ++j) {
		TEST_ASSERT_TRUE(uz_actor_pmsm_replay_step(real_inputs(200.0f)).command_valid);
	}
	struct uz_actor_pmsm_replay_inputs inputs = real_inputs(200.0f);
	inputs.dc_voltage_V = UZ_ACTOR_PMSM_MIN_DC_VOLTAGE_V - 0.5f;
	const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(inputs);
	/* No command is issued, so the modulator never sees the low DC-link voltage. */
	TEST_ASSERT_FALSE(outputs.command_valid);
	TEST_ASSERT_FALSE(outputs.release_pwm);
	TEST_ASSERT_TRUE(outputs.stop_platform);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->terminated);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_ABORTED, s->state);
}

void test_episode_ends_when_the_platform_leaves_control_state_or_the_host_aborts(void) {
	upload_policy(0.1f);
	uz_actor_pmsm_replay_start(3.0f);
	for (uint32_t j = 0U; j < 20U; ++j) {
		(void)uz_actor_pmsm_replay_step(real_inputs(0.0f));
	}
	struct uz_actor_pmsm_replay_inputs inputs = real_inputs(0.0f);
	inputs.control_state = false;
	struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(inputs);
	TEST_ASSERT_FALSE(outputs.release_pwm);
	TEST_ASSERT_FALSE(outputs.command_valid);
	TEST_ASSERT_FALSE(outputs.stop_platform);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->sample);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_ABORTED, s->state);

	/* PMSM-Run 0 aborts; the next ISR tristates. */
	(void)start(3.0f, real_inputs(0.0f));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_step(real_inputs(0.0f)).release_pwm);
	uz_actor_pmsm_replay_start(0.0f);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	outputs = uz_actor_pmsm_replay_step(real_inputs(0.0f));
	TEST_ASSERT_FALSE(outputs.release_pwm);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_ABORTED, s->state);

	/* Switching the plant selection ends an episode as well. */
	(void)start(1.0f, real_inputs(0.0f));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
}

/* Sign changes of the d-axis action in [first, first + count) of a sweep training episode with a zero policy;
 * the logged action is then the exploration signal itself. */
static uint32_t melody_sign_changes(uint32_t first, uint32_t count, float sigma) {
	uint32_t changes = 0U;
	float previous = 0.0f;
	uz_actor_pmsm_replay_start(3.0f);
	for (uint32_t j = 0U; j < (first + count); ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		if (j >= first) {
			const float magnitude = sqrtf((s->action[0] * s->action[0]) + (s->action[1] * s->action[1]));
			if (fabsf(magnitude - sigma) > 1.0e-4f) {
				TEST_FAIL_MESSAGE("melody amplitude differs from the noise sigma");
			}
			if ((j > first) && ((previous * s->action[0]) < 0.0f)) {
				++changes;
			}
			previous = s->action[0];
		}
	}
	uz_actor_pmsm_replay_stop();
	return changes;
}

void test_melody_exploration_plays_the_notes_with_the_amplitude_of_the_noise_sigma(void) {
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_noise_sigma(0.2f);
	uz_actor_pmsm_replay_set_exploration(2.0f);
	/* A quarter note sounds for 0.37 s; two sign changes per period. */
	const uint32_t quarter = 2U * UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS;
	const uint32_t sounding = quarter - UZ_ACTOR_PMSM_MELODY_PAUSE_STEPS;
	/* "Dash-ing": G3 (196 Hz), then E4 (329.63 Hz). */
	TEST_ASSERT_UINT32_WITHIN(2U, 145U, melody_sign_changes(0U, sounding, 0.2f));
	TEST_ASSERT_UINT32_WITHIN(2U, 244U, melody_sign_changes(quarter, sounding, 0.2f));
	/* The other octaves halve and double the frequencies. */
	/* At 0.2 the low octave trips the model: 5.5 V at 98 Hz drive more than 5 A. */
	uz_actor_pmsm_replay_set_noise_sigma(0.1f);
	uz_actor_pmsm_replay_set_exploration(1.0f);
	TEST_ASSERT_UINT32_WITHIN(2U, 73U, melody_sign_changes(0U, sounding, 0.1f));
	uz_actor_pmsm_replay_set_exploration(3.0f);
	TEST_ASSERT_UINT32_WITHIN(2U, 290U, melody_sign_changes(0U, sounding, 0.1f));
	uz_actor_pmsm_replay_set_exploration(2.0f);
	uz_actor_pmsm_replay_set_noise_sigma(0.2f);

	/* The end of every note is silent. */
	uz_actor_pmsm_replay_start(3.0f);
	for (uint32_t j = 0U; j < quarter; ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
	}
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->action[0]);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->action[1]);
	TEST_ASSERT_EQUAL_FLOAT(0.2f, s->noise_sigma);

	/* Ignored while an episode runs and for other values; evaluation does not explore. */
	uz_actor_pmsm_replay_set_exploration(0.0f);
	uz_actor_pmsm_replay_stop();
	uz_actor_pmsm_replay_set_exploration(6.0f);
	uz_actor_pmsm_replay_set_exploration(0.5f);
	uz_actor_pmsm_replay_set_exploration(NAN);
	TEST_ASSERT_UINT32_WITHIN(2U, 145U, melody_sign_changes(0U, sounding, 0.2f));
	(void)start(4.0f, model_inputs(0.0f));
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->action[0]);
}

void test_warmup_episode_plays_the_whole_melody_once(void) {
	upload_policy(0.0f);
	uz_actor_pmsm_replay_set_noise_sigma(0.05f);
	uz_actor_pmsm_replay_set_exploration(2.0f);
	uz_actor_pmsm_replay_start(5.0f);
	uint32_t silent = 0U;
	for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_MELODY_STEPS; ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		if ((s->action[0] == 0.0f) && (s->action[1] == 0.0f)) {
			++silent;
		}
		if (j == 0U) {
			TEST_ASSERT_EQUAL_FLOAT(5.0f, s->mode);
			TEST_ASSERT_EQUAL_FLOAT(0.05f, s->noise_sigma);
		}
		if (j == ((30U * UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS) + 10U)) {
			/* The rest after "sleigh" (bar 4). */
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->action[0]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->action[1]);
		}
	}
	/* 102 notes: 4 rests of a quarter note and the 0.03 s at the end of the 98 others. */
	TEST_ASSERT_EQUAL_UINT32((4U * 2U * UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS) + (98U * UZ_ACTOR_PMSM_MELODY_PAUSE_STEPS), silent);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_ACTOR_PMSM_MELODY_STEPS, s->sample);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	/* 6.0 is not a run mode. */
	(void)start(6.0f, model_inputs(0.0f));
	assert_rejected(UZ_PMSM_REPLAY_REJECT_MODE);
}

void test_noise_sigma_only_changes_between_episodes_and_only_training_explores(void) {
	upload_policy(0.0f); /* zero policy: the logged action is the clipped noise itself */
	uz_actor_pmsm_replay_set_noise_sigma(0.2f);
	uz_actor_pmsm_replay_set_noise_sigma(1.5f);
	uz_actor_pmsm_replay_set_noise_sigma(-0.1f);
	uz_actor_pmsm_replay_set_noise_sigma(NAN);
	(void)start(2.0f, model_inputs(0.0f));
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->noise_sigma);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, s->action[0]);
	uz_actor_pmsm_replay_stop();

	uz_actor_pmsm_replay_start(3.0f);
	float sum = 0.0f;
	float square_sum = 0.0f;
	const uint32_t count = 4000U;
	for (uint32_t j = 0U; j < count; ++j) {
		struct uz_actor_pmsm_replay_inputs inputs = real_inputs(0.0f);
		(void)uz_actor_pmsm_replay_step(inputs);
		TEST_ASSERT_EQUAL_FLOAT(0.2f, s->noise_sigma);
		uz_actor_pmsm_replay_set_noise_sigma(0.5f); /* ignored while the episode runs */
		for (uint32_t i = 0U; i < 2U; ++i) {
			TEST_ASSERT_TRUE(fabsf(s->action[i]) <= 1.0f);
			sum += s->action[i];
			square_sum += s->action[i] * s->action[i];
		}
	}
	const float mean = sum / (2.0f * (float)count);
	const float deviation = sqrtf((square_sum / (2.0f * (float)count)) - (mean * mean));
	TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.0f, mean);
	TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.2f, deviation);
}

void test_seed_repeats_references_and_evaluation_walks_the_setpoint_table(void) {
	upload_policy(0.0f);
	float first[2][2] = {{0.0f, 0.0f}, {0.0f, 0.0f}};
	for (uint32_t run = 0U; run < 2U; ++run) {
		uz_actor_pmsm_replay_set_seed(42.0f);
		uz_actor_pmsm_replay_set_seed(0.0f);        /* invalid seeds are ignored */
		uz_actor_pmsm_replay_set_seed(1.5f);
		uz_actor_pmsm_replay_set_seed(16777216.0f);
		(void)start(1.0f, model_inputs(0.0f));
		first[run][0] = s->reference_A[0];
		first[run][1] = s->reference_A[1];
		uz_actor_pmsm_replay_stop();
	}
	TEST_ASSERT_EQUAL_FLOAT(first[0][0], first[1][0]);
	TEST_ASSERT_EQUAL_FLOAT(first[0][1], first[1][1]);

	/* Short evaluation episodes use two consecutive table entries and advance by one. */
	uz_actor_pmsm_replay_set_seed(1.0f);
	const float expected[3][2] = {{0.0f, 0.0f}, {-1.0f, 1.0f}, {-0.778161f, 2.75411f}};
	for (uint32_t episode = 0U; episode < 2U; ++episode) {
		uz_actor_pmsm_replay_start(2.0f);
		for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_STEPS_PER_EPISODE; ++j) {
			(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
			const uint32_t entry = episode + ((j < UZ_ACTOR_PMSM_SETPOINT_STEPS) ? 0U : 1U);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, TABLE_SCALE * expected[entry][0], s->reference_A[0]);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, TABLE_SCALE * expected[entry][1], s->reference_A[1]);
			TEST_ASSERT_EQUAL_FLOAT(0.0f, s->noise_sigma);
		}
		TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
	}

	/* A sweep evaluation walks through the table for 0.1 s per entry and starts over after the last one:
	 * reference 99 is table entry 11. */
	uz_actor_pmsm_replay_start(4.0f);
	for (uint32_t j = 0U; j < UZ_ACTOR_PMSM_SWEEP_STEPS; ++j) {
		(void)uz_actor_pmsm_replay_step(model_inputs(0.0f));
		if (j == (UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS + 17U)) {
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, TABLE_SCALE * -1.0f, s->reference_A[0]);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, TABLE_SCALE * 1.0f, s->reference_A[1]);
		}
		if (j == (UZ_ACTOR_PMSM_SWEEP_STEPS - 1U)) {
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, TABLE_SCALE * -0.838822f, s->reference_A[0]);
			TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, TABLE_SCALE * 0.407953f, s->reference_A[1]);
			TEST_ASSERT_TRUE(fabsf(s->reference_A[1]) <= UZ_ACTOR_PMSM_REFERENCE_LIMIT_A);
		}
	}
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_STATE_DONE, s->state);
}
#endif
