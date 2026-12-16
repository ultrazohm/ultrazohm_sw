/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stddef.h>
#include "../../uz_global_configuration.h"
#if UZ_PT1_REPLAY == 1U
#include "uz_actor_pmsm_replay.h"
#include "uz_actor_pmsm_example.h"
#include "uz_actor_pt1_replay.h"
#include "pmsm_ddpg/pmsm_ddpg_config.h"
#include "../../uz_inclined_sine_jerk_free/uz_inclined_sine_jerk_free.h"
#include "../../uz_music_player/uz_music_player.h"
#include "../../uz_music_player/uz_music_song_catalog.h"
#include "../../uz_HAL.h"
#include "../../uz_math_constants.h"
#include <math.h>

#define UZ_ACTOR_PMSM_PLANT_OVERSAMPLING 4U
#define UZ_ACTOR_PMSM_MAX_SEED 16777215.0f
/* The evaluation setpoints belong to the 4.2 A reference machine. */
#define UZ_ACTOR_PMSM_TABLE_RATED_CURRENT_A 4.2f

/* Transition of one reference along the inclined sine (no-jump references). */
struct uz_actor_pmsm_replay_transition {
	float start_A;
	float target_A;
	uint32_t step;
	uint32_t steps;
};

/* Single-instance module: all data of the sequencer. */
struct uz_actor_pmsm_replay_t {
	bool is_ready;
	uz_actor_pmsm_example_t pmsm;
	enum uz_actor_pmsm_replay_state state;
	enum uz_actor_pmsm_replay_mode mode;
	enum uz_actor_pmsm_replay_plant plant;
	enum uz_actor_pmsm_replay_reject reject;
	bool start_requested;
	float requested_mode;
	uint32_t episode_step;
	uint32_t episode_steps;
	uint32_t setpoint_steps;
	uint32_t table_offset;
	uint32_t evaluation_index;
	uint32_t phase_sum_count;
	float episode_speed_rpm;
	float speed_deviation_rpm;
	float speed_deviation_integral_rpm_per_s;
	float reference_A[2];
	bool mirror_active;
	uint32_t mirror_step;
	float mirror_start_A;
	bool no_jump;
	struct uz_actor_pmsm_replay_transition transition[2];
	float noise_sigma;
	float reference_limit_A;
	enum uz_actor_pmsm_replay_exploration exploration;
	float melody_phase_rad;
	struct uz_music_player song_player;
	bool song_selected;
	uint32_t song_index;
	uint32_t song_episode_steps;
	uint32_t random_state;
};

/* The actor and model storage (pmsm) is zero until uz_actor_pmsm_replay_init. */
static struct uz_actor_pmsm_replay_t sequencer = {
        .is_ready = false,
        .state = UZ_PMSM_REPLAY_STATE_IDLE,
        .mode = UZ_PMSM_REPLAY_IDLE,
        .plant = UZ_PMSM_REPLAY_PLANT_NONE,
        .reject = UZ_PMSM_REPLAY_REJECT_NONE,
        .start_requested = false,
        .requested_mode = 0.0f,
        .episode_step = 0U,
        .episode_steps = 0U,
        .setpoint_steps = 1U,
        .table_offset = 0U,
        .evaluation_index = 0U,
        .phase_sum_count = 0U,
        .episode_speed_rpm = 0.0f,
        .speed_deviation_rpm = 0.0f,
        .speed_deviation_integral_rpm_per_s = 0.0f,
        .reference_A = {0.0f, 0.0f},
        .mirror_active = false,
        .mirror_step = 0U,
        .mirror_start_A = 0.0f,
        .no_jump = false,
        .transition = {{.start_A = 0.0f, .target_A = 0.0f, .step = 0U, .steps = 0U}, {.start_A = 0.0f, .target_A = 0.0f, .step = 0U, .steps = 0U}},
        .noise_sigma = 0.0f,
        .reference_limit_A = UZ_ACTOR_PMSM_REFERENCE_LIMIT_A,
        .exploration = UZ_PMSM_REPLAY_EXPLORE_GAUSSIAN,
        .melody_phase_rad = 0.0f,
        .song_player = {.is_ready = false, .song = NULL, .position = 0U},
        .song_selected = false,
        .song_index = 0U,
        .song_episode_steps = (uint32_t)(UZ_ACTOR_PMSM_SONG_EPISODE_DEFAULT_S * PMSM_DDPG_CONTROL_FREQUENCY_HZ),
        /* Deterministic xorshift32 stream (seed 1 at boot), kept across episodes. */
        .random_state = 1U,
};

struct uz_actor_pmsm_replay_signals uz_actor_pmsm_replay_signals = {0};

static uint32_t uz_actor_pmsm_replay_random_uint32(void);
static float uz_actor_pmsm_replay_random_unit(void);
static float uz_actor_pmsm_replay_random_normal(void);
static bool uz_actor_pmsm_replay_is_integer_in_range(float value, float minimum, float maximum);
static bool uz_actor_pmsm_replay_is_within(float value, float limit);
static bool uz_actor_pmsm_replay_is_training(void);
static enum uz_actor_pmsm_replay_mode uz_actor_pmsm_replay_to_mode(float requested);
static void uz_actor_pmsm_replay_select_reference(uint32_t index, float setpoint_A[2]);
static enum uz_actor_pmsm_replay_reject uz_actor_pmsm_replay_check_real_plant(const struct uz_actor_pmsm_replay_inputs *inputs,
                                                                               enum uz_actor_pmsm_replay_mode requested);
static bool uz_actor_pmsm_replay_is_free_shaft(const struct uz_actor_pmsm_replay_inputs *inputs);
static void uz_actor_pmsm_replay_limit_free_shaft_reference(float speed_rpm, bool new_reference);
static void uz_actor_pmsm_replay_start_transition(uint32_t axis, float target_A, uint32_t steps);
static void uz_actor_pmsm_replay_update_no_jump_reference(float speed_rpm, bool free_shaft, bool new_reference);
static void uz_actor_pmsm_replay_update_reference(float speed_rpm, bool free_shaft);
static enum uz_actor_pmsm_replay_reject uz_actor_pmsm_replay_check_start(const struct uz_actor_pmsm_replay_inputs *inputs,
                                                                          enum uz_actor_pmsm_replay_mode requested);
static void uz_actor_pmsm_replay_begin_episode(const struct uz_actor_pmsm_replay_inputs *inputs,
                                               enum uz_actor_pmsm_replay_mode requested);
static void uz_actor_pmsm_replay_end_episode(enum uz_actor_pmsm_replay_state next);
static void uz_actor_pmsm_replay_handle_start_request(const struct uz_actor_pmsm_replay_inputs *inputs);
static bool uz_actor_pmsm_replay_update_phase_sum(const struct uz_actor_pmsm_replay_inputs *inputs);
static enum uz_actor_pmsm_replay_termination uz_actor_pmsm_replay_detect_termination(
        const struct uz_actor_pmsm_replay_inputs *inputs, const float measured_A[2], bool phase_sum_trip);
static void uz_actor_pmsm_replay_melody(float exploration[2]);
static bool uz_actor_pmsm_replay_sample_actor(const float measured_A[2], float speed_rpm);
static void uz_actor_pmsm_replay_advance_model(float speed_rpm);
static void uz_actor_pmsm_replay_advance_speed_deviation(float current_q_A);
static void uz_actor_pmsm_replay_publish_sample(const float measured_A[2], float speed_rpm, bool explore,
                                                enum uz_actor_pmsm_replay_termination termination);
static void uz_actor_pmsm_replay_publish_idle(const struct uz_actor_pmsm_replay_inputs *inputs);
static void uz_actor_pmsm_replay_publish_live(const struct uz_actor_pmsm_replay_inputs *inputs);
static void uz_actor_pmsm_replay_run_step(const struct uz_actor_pmsm_replay_inputs *inputs, bool phase_sum_trip,
                                          struct uz_actor_pmsm_replay_outputs *outputs);

static uint32_t uz_actor_pmsm_replay_random_uint32(void) {
	sequencer.random_state ^= sequencer.random_state << 13U;
	sequencer.random_state ^= sequencer.random_state >> 17U;
	sequencer.random_state ^= sequencer.random_state << 5U;
	return sequencer.random_state;
}

/* Uniform in (0,1); the half-step offset excludes 0 for the logarithm of the normal sample. */
static float uz_actor_pmsm_replay_random_unit(void) {
	const uint32_t mantissa = uz_actor_pmsm_replay_random_uint32() >> 8U;
	return ((float)mantissa + 0.5f) * (1.0f / 16777216.0f);
}

/* Standard normal sample (Box-Muller). */
static float uz_actor_pmsm_replay_random_normal(void) {
	const float u1 = uz_actor_pmsm_replay_random_unit();
	const float u2 = uz_actor_pmsm_replay_random_unit();
	return sqrtf(-2.0f * logf(u1)) * cosf(2.0f * UZ_PIf * u2);
}

/* The host protocol carries integer selectors as floats; this is the check before a conversion. */
static bool uz_actor_pmsm_replay_is_integer_in_range(float value, float minimum, float maximum) {
	bool result = false;
	if ((isfinite(value) != 0) && (value >= minimum) && (value <= maximum)) {
		result = !(floorf(value) < value);
	}
	return result;
}

/* False for values beyond the limit and for NaN, so a broken measurement counts as a violation. */
static bool uz_actor_pmsm_replay_is_within(float value, float limit) {
	return fabsf(value) <= limit;
}

static bool uz_actor_pmsm_replay_is_training(void) {
	return (sequencer.mode == UZ_PMSM_REPLAY_TRAINING) || (sequencer.mode == UZ_PMSM_REPLAY_SWEEP_TRAINING) ||
	       (sequencer.mode == UZ_PMSM_REPLAY_SWEEP_WARMUP);
}

/* UZ_PMSM_REPLAY_IDLE for everything that is not one of the five run modes. */
static enum uz_actor_pmsm_replay_mode uz_actor_pmsm_replay_to_mode(float requested) {
	enum uz_actor_pmsm_replay_mode result = UZ_PMSM_REPLAY_IDLE;
	if (uz_actor_pmsm_replay_is_integer_in_range(requested, 1.0f, 5.0f)) {
		const uint32_t selector = (uint32_t)requested;
		if (selector == (uint32_t)UZ_PMSM_REPLAY_TRAINING) {
			result = UZ_PMSM_REPLAY_TRAINING;
		} else if (selector == (uint32_t)UZ_PMSM_REPLAY_EVALUATION) {
			result = UZ_PMSM_REPLAY_EVALUATION;
		} else if (selector == (uint32_t)UZ_PMSM_REPLAY_SWEEP_TRAINING) {
			result = UZ_PMSM_REPLAY_SWEEP_TRAINING;
		} else if (selector == (uint32_t)UZ_PMSM_REPLAY_SWEEP_EVALUATION) {
			result = UZ_PMSM_REPLAY_SWEEP_EVALUATION;
		} else {
			result = UZ_PMSM_REPLAY_SWEEP_WARMUP;
		}
	}
	return result;
}

/* Training: id and iq each uniform in +/- the reference range set by the host. Evaluation: setpoint table. */
static void uz_actor_pmsm_replay_select_reference(uint32_t index, float setpoint_A[2]) {
	/* Automatic id/iq setpoints of the reference implementation (id_setpoints.csv, iq_setpoints.csv),
	 * scaled so that the largest entry stays inside the reference range. */
	static const float evaluation_setpoints_A[UZ_ACTOR_PMSM_EVALUATION_SETPOINTS][2] = {
	        {0.0f, 0.0f},            {-1.0f, 1.0f},          {-0.778161f, 2.75411f}, {-3.53803f, 2.96539f},
	        {-0.395674f, 0.149989f}, {-0.12351f, 0.133698f}, {-3.66666f, 3.56634f},  {-0.179899f, 1.16308f},
	        {-0.363821f, 3.92277f},  {-2.16142f, 0.19392f},  {-1.54409f, 2.85069f},  {-0.838822f, 0.407953f},
	        {-3.79033f, 3.18251f},   {-3.60408f, 3.45852f},  {-3.03031f, 3.12116f},  {-2.4286f, 2.91828f},
	        {-1.9031f, 1.64735f},    {-0.353911f, 1.33182f}, {-0.178471f, 2.75301f}, {-0.872729f, 3.99093f},
	        {-0.147468f, 0.718984f}, {-0.170132f, 0.144674f}};
	if (uz_actor_pmsm_replay_is_training()) {
		const float unit_d = uz_actor_pmsm_replay_random_unit();
		const float unit_q = uz_actor_pmsm_replay_random_unit();
		setpoint_A[0] = sequencer.reference_limit_A * ((2.0f * unit_d) - 1.0f);
		setpoint_A[1] = sequencer.reference_limit_A * ((2.0f * unit_q) - 1.0f);
	} else {
		const float scale = UZ_ACTOR_PMSM_REFERENCE_LIMIT_A / UZ_ACTOR_PMSM_TABLE_RATED_CURRENT_A;
		const uint32_t entry = (sequencer.table_offset + index) % UZ_ACTOR_PMSM_EVALUATION_SETPOINTS;
		setpoint_A[0] = scale * evaluation_setpoints_A[entry][0];
		setpoint_A[1] = scale * evaluation_setpoints_A[entry][1];
	}
}

/* Real plant without prime mover: nothing but the DUT and friction act on the shaft. */
static bool uz_actor_pmsm_replay_is_free_shaft(const struct uz_actor_pmsm_replay_inputs *inputs) {
	return (inputs->plant == UZ_PMSM_REPLAY_PLANT_REAL) && (!inputs->prime_mover_enabled);
}

/* Free shaft: a q reference with the sign of the speed accelerates the shaft. Above the soft speed limit it is
 * mirrored, so that tracking it brakes. A reference drawn in this ISR is a step anyway and is mirrored at once.
 * A reference that is already applied moves to its mirror image along the inclined sine. */
static void uz_actor_pmsm_replay_limit_free_shaft_reference(float speed_rpm, bool new_reference) {
	const bool above = !uz_actor_pmsm_replay_is_within(speed_rpm, UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM);
	const bool accelerating = (sequencer.reference_A[1] * speed_rpm) > 0.0f;
	if (new_reference) {
		sequencer.mirror_active = false;
		if (above && accelerating) {
			sequencer.reference_A[1] = -sequencer.reference_A[1];
		}
	} else if (sequencer.mirror_active) {
		const float sample_time_s = 1.0f / PMSM_DDPG_CONTROL_FREQUENCY_HZ;
		const float transition_time_s = (float)UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS * sample_time_s;
		sequencer.mirror_step++;
		sequencer.reference_A[1] = uz_inclined_sine_jerk_free_transition(
		        sequencer.mirror_start_A, -sequencer.mirror_start_A, (float)sequencer.mirror_step * sample_time_s, transition_time_s);
		if (sequencer.mirror_step >= UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS) {
			sequencer.mirror_active = false;
		}
	} else if (above && accelerating) {
		sequencer.mirror_active = true;
		sequencer.mirror_step = 0U;
		sequencer.mirror_start_A = sequencer.reference_A[1];
	} else {
		/* The reference brakes, or the shaft is below the soft speed limit. */
	}
}

/* A transition starts at the present reference, also when it replaces one that has not ended yet. */
static void uz_actor_pmsm_replay_start_transition(uint32_t axis, float target_A, uint32_t steps) {
	sequencer.transition[axis].start_A = sequencer.reference_A[axis];
	sequencer.transition[axis].target_A = target_A;
	sequencer.transition[axis].step = 0U;
	sequencer.transition[axis].steps = steps;
}

/* No-jump references: every change of a reference takes half the duration of a setpoint along the inclined sine.
 * The episode starts at 0 A, and its last transition reaches 0 A with the last sample; setpoints that would begin
 * during that transition are left out. On a free shaft above the soft speed limit the q reference turns towards
 * the mirror image of a setpoint that accelerates the shaft, within the shorter time of the free shaft. */
static void uz_actor_pmsm_replay_update_no_jump_reference(float speed_rpm, bool free_shaft, bool new_reference) {
	const float sample_time_s = 1.0f / PMSM_DDPG_CONTROL_FREQUENCY_HZ;
	const uint32_t transition_steps = sequencer.setpoint_steps / 2U;
	const uint32_t remaining_steps = sequencer.episode_steps - (sequencer.episode_step + 1U);
	if (remaining_steps == transition_steps) {
		uz_actor_pmsm_replay_start_transition(0U, 0.0f, transition_steps);
		uz_actor_pmsm_replay_start_transition(1U, 0.0f, transition_steps);
	} else if (new_reference && (remaining_steps > transition_steps)) {
		float setpoint_A[2] = {0.0f, 0.0f};
		uz_actor_pmsm_replay_select_reference(sequencer.episode_step / sequencer.setpoint_steps, setpoint_A);
		uz_actor_pmsm_replay_start_transition(0U, setpoint_A[0], transition_steps);
		uz_actor_pmsm_replay_start_transition(1U, setpoint_A[1], transition_steps);
	} else {
		/* The transitions and setpoints go on. */
	}
	const bool above = !uz_actor_pmsm_replay_is_within(speed_rpm, UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM);
	if (free_shaft && above && ((sequencer.transition[1].target_A * speed_rpm) > 0.0f)) {
		const uint32_t mirror_steps =
		        (transition_steps < UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS) ? transition_steps : UZ_ACTOR_PMSM_FREE_SHAFT_MIRROR_STEPS;
		uz_actor_pmsm_replay_start_transition(1U, -sequencer.transition[1].target_A, mirror_steps);
	}
	for (uint32_t axis = 0U; axis < 2U; axis++) {
		struct uz_actor_pmsm_replay_transition *transition = &sequencer.transition[axis];
		if (transition->step < transition->steps) {
			sequencer.reference_A[axis] = uz_inclined_sine_jerk_free_transition(
			        transition->start_A, transition->target_A, (float)transition->step * sample_time_s,
			        (float)transition->steps * sample_time_s);
			transition->step++;
		} else {
			sequencer.reference_A[axis] = transition->target_A;
		}
	}
}

/* References of this ISR. */
static void uz_actor_pmsm_replay_update_reference(float speed_rpm, bool free_shaft) {
	const bool new_reference = ((sequencer.episode_step % sequencer.setpoint_steps) == 0U);
	if (sequencer.no_jump) {
		uz_actor_pmsm_replay_update_no_jump_reference(speed_rpm, free_shaft, new_reference);
	} else {
		if (new_reference) {
			uz_actor_pmsm_replay_select_reference(sequencer.episode_step / sequencer.setpoint_steps, sequencer.reference_A);
		}
		if (free_shaft) {
			uz_actor_pmsm_replay_limit_free_shaft_reference(speed_rpm, new_reference);
		} else {
			sequencer.mirror_active = false;
		}
	}
}

/* The DUT is released against a spinning prime mover: the inverter has to be enabled, the speed
 * has to be the commanded one, the DUT current-free and the DC link up before the first command.
 * Without prime mover the shaft is free: only training episodes start, at any speed up to the soft
 * speed limit of the free shaft. The host decides whether it stops the shaft before (standstill) or
 * starts with the speed that the shaft has left from the episode before. */
static enum uz_actor_pmsm_replay_reject uz_actor_pmsm_replay_check_real_plant(const struct uz_actor_pmsm_replay_inputs *inputs,
                                                                               enum uz_actor_pmsm_replay_mode requested) {
	enum uz_actor_pmsm_replay_reject result = UZ_PMSM_REPLAY_REJECT_NONE;
	const bool free_shaft = uz_actor_pmsm_replay_is_free_shaft(inputs);
	const bool evaluation = (requested == UZ_PMSM_REPLAY_EVALUATION) || (requested == UZ_PMSM_REPLAY_SWEEP_EVALUATION);
	const bool speed_settled =
	        free_shaft ? uz_actor_pmsm_replay_is_within(inputs->speed_rpm, UZ_ACTOR_PMSM_FREE_SHAFT_SOFT_SPEED_RPM)
	                   : uz_actor_pmsm_replay_is_within(inputs->speed_rpm - inputs->speed_reference_rpm,
	                                                    UZ_ACTOR_PMSM_SPEED_TOLERANCE_RPM);
	const bool current_free = uz_actor_pmsm_replay_is_within(inputs->current_abc_A[0], UZ_ACTOR_PMSM_START_CURRENT_LIMIT_A) &&
	                          uz_actor_pmsm_replay_is_within(inputs->current_abc_A[1], UZ_ACTOR_PMSM_START_CURRENT_LIMIT_A) &&
	                          uz_actor_pmsm_replay_is_within(inputs->current_abc_A[2], UZ_ACTOR_PMSM_START_CURRENT_LIMIT_A);
	if ((!inputs->inverter_enabled) || (free_shaft && evaluation)) {
		result = UZ_PMSM_REPLAY_REJECT_NOT_ENABLED;
	} else if (!speed_settled) {
		result = UZ_PMSM_REPLAY_REJECT_SPEED;
	} else if (!current_free) {
		result = UZ_PMSM_REPLAY_REJECT_CURRENT;
	} else if (!(inputs->dc_voltage_V >= UZ_ACTOR_PMSM_MIN_DC_VOLTAGE_V)) {
		result = UZ_PMSM_REPLAY_REJECT_DC_VOLTAGE;
	} else {
		/* Start conditions of the real plant are met. */
	}
	return result;
}

static enum uz_actor_pmsm_replay_reject uz_actor_pmsm_replay_check_start(const struct uz_actor_pmsm_replay_inputs *inputs,
                                                                          enum uz_actor_pmsm_replay_mode requested) {
	enum uz_actor_pmsm_replay_reject result = UZ_PMSM_REPLAY_REJECT_NONE;
	const bool upload_active = uz_actor_pt1_update_is_active();
	const bool parameters_ready = uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PMSM_DDPG);
	if (requested == UZ_PMSM_REPLAY_IDLE) {
		result = UZ_PMSM_REPLAY_REJECT_MODE;
	} else if (sequencer.state == UZ_PMSM_REPLAY_STATE_RUN) {
		result = UZ_PMSM_REPLAY_REJECT_BUSY;
	} else if ((!inputs->control_state) || (inputs->plant == UZ_PMSM_REPLAY_PLANT_NONE)) {
		result = UZ_PMSM_REPLAY_REJECT_NOT_ENABLED;
	} else if (upload_active || (!parameters_ready)) {
		result = UZ_PMSM_REPLAY_REJECT_PARAMETERS;
	} else if (isfinite(inputs->speed_reference_rpm) == 0) {
		result = UZ_PMSM_REPLAY_REJECT_SPEED;
	} else if (inputs->plant == UZ_PMSM_REPLAY_PLANT_REAL) {
		result = uz_actor_pmsm_replay_check_real_plant(inputs, requested);
	} else {
		/* The software model has no further start conditions. */
	}
	return result;
}

static void uz_actor_pmsm_replay_begin_episode(const struct uz_actor_pmsm_replay_inputs *inputs,
                                               enum uz_actor_pmsm_replay_mode requested) {
	const bool warmup = (requested == UZ_PMSM_REPLAY_SWEEP_WARMUP);
	const bool sweep = (requested == UZ_PMSM_REPLAY_SWEEP_TRAINING) || (requested == UZ_PMSM_REPLAY_SWEEP_EVALUATION) || warmup;
	sequencer.mode = requested;
	sequencer.plant = inputs->plant;
	sequencer.episode_steps = sweep ? UZ_ACTOR_PMSM_SWEEP_STEPS : UZ_ACTOR_PMSM_STEPS_PER_EPISODE;
	if (warmup) {
		const bool song = (sequencer.exploration == UZ_PMSM_REPLAY_EXPLORE_SONG);
		sequencer.episode_steps = song ? sequencer.song_episode_steps : UZ_ACTOR_PMSM_MELODY_STEPS;
	}
	sequencer.setpoint_steps = sweep ? UZ_ACTOR_PMSM_SWEEP_SETPOINT_STEPS : UZ_ACTOR_PMSM_SETPOINT_STEPS;
	sequencer.episode_step = 0U;
	sequencer.episode_speed_rpm = inputs->speed_reference_rpm;
	sequencer.speed_deviation_rpm = 0.0f;
	sequencer.speed_deviation_integral_rpm_per_s = 0.0f;
	sequencer.melody_phase_rad = 0.0f;
	sequencer.mirror_active = false;
	sequencer.reference_A[0] = 0.0f;
	sequencer.reference_A[1] = 0.0f;
	sequencer.table_offset = 0U;
	if (requested == UZ_PMSM_REPLAY_EVALUATION) {
		/* Consecutive short evaluation episodes walk through the setpoint table. */
		sequencer.table_offset = sequencer.evaluation_index;
		sequencer.evaluation_index = (sequencer.evaluation_index + 1U) % UZ_ACTOR_PMSM_EVALUATION_SETPOINTS;
	}
	/* Zero model currents, integrals and voltage history at every episode start. */
	uz_actor_pmsm_example_reset(&sequencer.pmsm);
	sequencer.state = UZ_PMSM_REPLAY_STATE_RUN;
}

static void uz_actor_pmsm_replay_end_episode(enum uz_actor_pmsm_replay_state next) {
	sequencer.state = next;
	sequencer.mode = UZ_PMSM_REPLAY_IDLE;
}

static void uz_actor_pmsm_replay_handle_start_request(const struct uz_actor_pmsm_replay_inputs *inputs) {
	const enum uz_actor_pmsm_replay_mode requested = uz_actor_pmsm_replay_to_mode(sequencer.requested_mode);
	sequencer.start_requested = false;
	sequencer.reject = uz_actor_pmsm_replay_check_start(inputs, requested);
	if (sequencer.reject == UZ_PMSM_REPLAY_REJECT_NONE) {
		uz_actor_pmsm_replay_begin_episode(inputs, requested);
	}
}

/* Three current sensors of a star-connected machine sum to zero. A sum that stays off means a
 * sensor is wrong, and the overcurrent trip depends on all three. Returns true in the ISR in
 * which the limit was exceeded UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES times in a row. */
static bool uz_actor_pmsm_replay_update_phase_sum(const struct uz_actor_pmsm_replay_inputs *inputs) {
	bool trip = false;
	const bool supervised = inputs->control_state && (inputs->plant == UZ_PMSM_REPLAY_PLANT_REAL);
	const float sum_A = inputs->current_abc_A[0] + inputs->current_abc_A[1] + inputs->current_abc_A[2];
	if (supervised && (!uz_actor_pmsm_replay_is_within(sum_A, UZ_ACTOR_PMSM_PHASE_SUM_LIMIT_A))) {
		sequencer.phase_sum_count++;
		if (sequencer.phase_sum_count >= UZ_ACTOR_PMSM_PHASE_SUM_SAMPLES) {
			trip = true;
			sequencer.phase_sum_count = 0U;
		}
	} else {
		sequencer.phase_sum_count = 0U;
	}
	return trip;
}

/* Protection is evaluated on the measurement of this ISR, before the actor acts on it. */
static enum uz_actor_pmsm_replay_termination uz_actor_pmsm_replay_detect_termination(
        const struct uz_actor_pmsm_replay_inputs *inputs, const float measured_A[2], bool phase_sum_trip) {
	enum uz_actor_pmsm_replay_termination result = UZ_PMSM_REPLAY_NOT_TERMINATED;
	if (sequencer.plant == UZ_PMSM_REPLAY_PLANT_REAL) {
		const bool within_limit = uz_actor_pmsm_replay_is_within(inputs->current_abc_A[0], UZ_ACTOR_PMSM_TRIP_CURRENT_A) &&
		                          uz_actor_pmsm_replay_is_within(inputs->current_abc_A[1], UZ_ACTOR_PMSM_TRIP_CURRENT_A) &&
		                          uz_actor_pmsm_replay_is_within(inputs->current_abc_A[2], UZ_ACTOR_PMSM_TRIP_CURRENT_A);
		if (!within_limit) {
			result = UZ_PMSM_REPLAY_OVERCURRENT;
		} else if (phase_sum_trip) {
			result = UZ_PMSM_REPLAY_PHASE_SUM;
		} else if (inputs->dc_voltage_V > UZ_ACTOR_PMSM_MAX_DC_VOLTAGE_V) {
			result = UZ_PMSM_REPLAY_DC_OVERVOLTAGE;
		} else {
			/* Currents are plausible and inside the limit. */
		}
	} else {
		/* The amplitude of the dq vector is the amplitude of the phase currents. */
		const float amplitude_A = hypotf(measured_A[0], measured_A[1]);
		if (!uz_actor_pmsm_replay_is_within(amplitude_A, UZ_ACTOR_PMSM_TRIP_CURRENT_A)) {
			result = UZ_PMSM_REPLAY_OVERCURRENT;
		}
	}
	return result;
}

/* Exploration melody: Jingle Bells, verse and chorus in C major, 32 bars. The voltage vector has the amplitude
 * noise sigma and advances by the angle of the current note in every step; it is zero in rests and at the end of
 * every note. The tone is exact at standstill; at speed the phase currents carry it shifted by the electrical
 * frequency. */
static void uz_actor_pmsm_replay_melody(float exploration[2]) {
	/* Rest, G3, A3, B3, C4, D4, E4, F4, G4, A4. */
	static const float frequency_hz[10] = {0.0f,    196.00f, 220.00f, 246.94f, 261.63f,
	                                       293.66f, 329.63f, 349.23f, 392.00f, 440.00f};
	static const uint8_t pitch[UZ_ACTOR_PMSM_MELODY_NOTES] = {
	        1U, 6U, 5U, 4U, 1U, 1U, 1U, 1U, 6U, 5U, 4U, 2U, 0U, 2U, 7U, 6U, 5U, 3U, 0U, 8U,
	        8U, 7U, 5U, 6U, 0U, 1U, 6U, 5U, 4U, 1U, 0U, 1U, 6U, 5U, 4U, 2U, 2U, 2U, 7U, 6U,
	        5U, 8U, 8U, 8U, 8U, 9U, 8U, 7U, 5U, 4U, 8U, 6U, 6U, 6U, 6U, 6U, 6U, 6U, 8U, 4U,
	        5U, 6U, 7U, 7U, 7U, 7U, 7U, 6U, 6U, 6U, 6U, 6U, 5U, 5U, 6U, 5U, 8U, 6U, 6U, 6U,
	        6U, 6U, 6U, 6U, 8U, 4U, 5U, 6U, 7U, 7U, 7U, 7U, 7U, 6U, 6U, 6U, 6U, 8U, 8U, 7U,
	        5U, 4U};
	static const uint8_t eighths[UZ_ACTOR_PMSM_MELODY_NOTES] = {
	        2U, 2U, 2U, 2U, 6U, 1U, 1U, 2U, 2U, 2U, 2U, 6U, 2U, 2U, 2U, 2U, 2U, 6U, 2U, 2U,
	        2U, 2U, 2U, 6U, 2U, 2U, 2U, 2U, 2U, 6U, 2U, 2U, 2U, 2U, 2U, 6U, 2U, 2U, 2U, 2U,
	        2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 2U, 6U, 2U, 2U, 2U, 4U, 2U, 2U, 4U, 2U, 2U, 3U,
	        1U, 8U, 2U, 2U, 3U, 1U, 2U, 2U, 2U, 1U, 1U, 2U, 2U, 2U, 2U, 4U, 4U, 2U, 2U, 4U,
	        2U, 2U, 4U, 2U, 2U, 3U, 1U, 8U, 2U, 2U, 3U, 1U, 2U, 2U, 2U, 1U, 1U, 2U, 2U, 2U,
	        2U, 8U};
	uint32_t step_in_note = sequencer.episode_step % UZ_ACTOR_PMSM_MELODY_STEPS;
	uint32_t note = 0U;
	uint32_t note_steps = (uint32_t)eighths[note] * UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS;
	while ((step_in_note >= note_steps) && (note < (UZ_ACTOR_PMSM_MELODY_NOTES - 1U))) {
		step_in_note -= note_steps;
		++note;
		note_steps = (uint32_t)eighths[note] * UZ_ACTOR_PMSM_MELODY_EIGHTH_STEPS;
	}
	float octave = 1.0f;
	if (sequencer.exploration == UZ_PMSM_REPLAY_EXPLORE_MELODY_LOW) {
		octave = 0.5f;
	} else if (sequencer.exploration == UZ_PMSM_REPLAY_EXPLORE_MELODY_HIGH) {
		octave = 2.0f;
	} else {
		/* Middle octave. */
	}
	const bool sounding = (pitch[note] != 0U) && (step_in_note < (note_steps - UZ_ACTOR_PMSM_MELODY_PAUSE_STEPS));
	exploration[0] = 0.0f;
	exploration[1] = 0.0f;
	if (sounding) {
		exploration[0] = sequencer.noise_sigma * sinf(sequencer.melody_phase_rad);
		exploration[1] = sequencer.noise_sigma * cosf(sequencer.melody_phase_rad);
	}
	sequencer.melody_phase_rad += (2.0f * UZ_PIf * octave * frequency_hz[pitch[note]]) / PMSM_DDPG_CONTROL_FREQUENCY_HZ;
	if (sequencer.melody_phase_rad >= (2.0f * UZ_PIf)) {
		sequencer.melody_phase_rad -= 2.0f * UZ_PIf;
	}
}

/* One actor step on the current reference. Returns true if exploration noise was added. */
static bool uz_actor_pmsm_replay_sample_actor(const float measured_A[2], float speed_rpm) {
	const bool explore = uz_actor_pmsm_replay_is_training() && (sequencer.noise_sigma > 0.0f);
	const struct uz_exported_actor_signals actor_signals = {.current = {measured_A[0], measured_A[1]},
	                                                        .reference = {sequencer.reference_A[0], sequencer.reference_A[1]},
	                                                        .speed_rpm = speed_rpm};
	if (explore) {
		float noise[2] = {0.0f, 0.0f};
		if (sequencer.exploration == UZ_PMSM_REPLAY_EXPLORE_SONG) {
			/* The song as voltage vector: its channels on the d and q axis. */
			const struct uz_music_player_frame frame = uz_music_player_step(&sequencer.song_player);
			noise[0] = sequencer.noise_sigma * frame.direct;
			noise[1] = sequencer.noise_sigma * frame.quadrature;
		} else if (sequencer.exploration != UZ_PMSM_REPLAY_EXPLORE_GAUSSIAN) {
			uz_actor_pmsm_replay_melody(noise);
		} else {
			noise[0] = sequencer.noise_sigma * uz_actor_pmsm_replay_random_normal();
			noise[1] = sequencer.noise_sigma * uz_actor_pmsm_replay_random_normal();
		}
		uz_exported_actor_sample_explore(&sequencer.pmsm.actor, actor_signals, noise);
	} else {
		uz_exported_actor_sample(&sequencer.pmsm.actor, actor_signals);
	}
	return explore;
}

/* One control interval of the software model with the delayed actor command. */
static void uz_actor_pmsm_replay_advance_model(float speed_rpm) {
	const float rpm_to_rad_per_second = (2.0f * UZ_PIf) / 60.0f;
	const struct uz_pmsm_swmodel_inputs_t model_inputs = {
	        .v_dq_V = {.d = sequencer.pmsm.actor.applied[0], .q = sequencer.pmsm.actor.applied[1], .zero = 0.0f},
	        .omega_mech_1_s = speed_rpm * rpm_to_rad_per_second,
	        .load_torque = 0.0f};
	for (uint32_t i = 0U; i < sequencer.pmsm.oversampling; i++) {
		sequencer.pmsm.output = uz_pmsm_swmodel_step(sequencer.pmsm.plant, model_inputs);
	}
}

/* One control interval of the speed deviation of the model, driven by the q current of this ISR. */
static void uz_actor_pmsm_replay_advance_speed_deviation(float current_q_A) {
	const float sample_time_s = 1.0f / PMSM_DDPG_CONTROL_FREQUENCY_HZ;
	const float acceleration_rpm_per_s = (UZ_ACTOR_PMSM_SPEED_DEVIATION_GAIN_RPM_PER_AS * current_q_A) -
	                                     (UZ_ACTOR_PMSM_SPEED_DEVIATION_DAMPING_PER_S * sequencer.speed_deviation_rpm) -
	                                     sequencer.speed_deviation_integral_rpm_per_s;
	sequencer.speed_deviation_rpm += sample_time_s * acceleration_rpm_per_s;
	sequencer.speed_deviation_integral_rpm_per_s +=
	        sample_time_s * UZ_ACTOR_PMSM_SPEED_DEVIATION_STIFFNESS_PER_S2 * sequencer.speed_deviation_rpm;
}

static void uz_actor_pmsm_replay_publish_sample(const float measured_A[2], float speed_rpm, bool explore,
                                                enum uz_actor_pmsm_replay_termination termination) {
	struct uz_actor_pmsm_replay_signals *signals = &uz_actor_pmsm_replay_signals;
	const uz_exported_actor_t *actor = &sequencer.pmsm.actor;
	const uint32_t sample = sequencer.episode_step + 1U;
	signals->sample = (float)sample;
	for (uint32_t i = 0U; i < UZ_ACTOR_PMSM_OBSERVATIONS; i++) {
		signals->observation[i] = pmsm_ddpg_config.observations[i];
	}
	for (uint32_t i = 0U; i < 2U; i++) {
		signals->action[i] = actor->action[i];
		signals->reference_A[i] = sequencer.reference_A[i];
		signals->current_A[i] = measured_A[i];
		signals->command_V[i] = actor->limited[i];
		signals->applied_voltage_V[i] = actor->applied[i];
	}
	signals->noise_sigma = explore ? sequencer.noise_sigma : 0.0f;
	signals->mode = (float)sequencer.mode;
	signals->speed_rpm = speed_rpm;
	signals->saturated = actor->saturated ? 1.0f : 0.0f;
	signals->episode_step = (float)sequencer.episode_step;
	signals->terminated = (float)termination;
}

/* Signals of an ISR without an episode sample. Speed and currents stay live for the host. */
static void uz_actor_pmsm_replay_publish_idle(const struct uz_actor_pmsm_replay_inputs *inputs) {
	struct uz_actor_pmsm_replay_signals *signals = &uz_actor_pmsm_replay_signals;
	signals->sample = 0.0f;
	signals->mode = 0.0f;
	signals->episode_step = 0.0f;
	signals->terminated = 0.0f;
	signals->noise_sigma = 0.0f;
	if (inputs->plant == UZ_PMSM_REPLAY_PLANT_SWMODEL) {
		signals->current_A[0] = sequencer.pmsm.output.i_dq_A.d;
		signals->current_A[1] = sequencer.pmsm.output.i_dq_A.q;
		signals->speed_rpm = (isfinite(inputs->speed_reference_rpm) != 0) ? inputs->speed_reference_rpm : 0.0f;
	} else {
		signals->current_A[0] = inputs->current_dq_A[0];
		signals->current_A[1] = inputs->current_dq_A[1];
		signals->speed_rpm = inputs->speed_rpm;
	}
}

/* Signals that are valid in every ISR. */
static void uz_actor_pmsm_replay_publish_live(const struct uz_actor_pmsm_replay_inputs *inputs) {
	struct uz_actor_pmsm_replay_signals *signals = &uz_actor_pmsm_replay_signals;
	const bool model = (inputs->plant == UZ_PMSM_REPLAY_PLANT_SWMODEL);
	for (uint32_t i = 0U; i < 3U; i++) {
		signals->current_abc_A[i] = model ? 0.0f : inputs->current_abc_A[i];
	}
	signals->dc_voltage_V = model ? 0.0f : inputs->dc_voltage_V;
	signals->plant = (float)inputs->plant;
	signals->state = (float)sequencer.state;
	signals->reject = (float)sequencer.reject;
}

static void uz_actor_pmsm_replay_run_step(const struct uz_actor_pmsm_replay_inputs *inputs, bool phase_sum_trip,
                                          struct uz_actor_pmsm_replay_outputs *outputs) {
	const bool real = (sequencer.plant == UZ_PMSM_REPLAY_PLANT_REAL);
	const float measured_A[2] = {real ? inputs->current_dq_A[0] : sequencer.pmsm.output.i_dq_A.d,
	                             real ? inputs->current_dq_A[1] : sequencer.pmsm.output.i_dq_A.q};
	const float speed_rpm = real ? inputs->speed_rpm : (sequencer.episode_speed_rpm + sequencer.speed_deviation_rpm);
	const bool free_shaft = uz_actor_pmsm_replay_is_free_shaft(inputs);
	uz_actor_pmsm_replay_update_reference(speed_rpm, free_shaft);
	enum uz_actor_pmsm_replay_termination termination =
	        uz_actor_pmsm_replay_detect_termination(inputs, measured_A, phase_sum_trip);
	const bool tripped = (termination != UZ_PMSM_REPLAY_NOT_TERMINATED);
	if ((!tripped) && free_shaft && (!uz_actor_pmsm_replay_is_within(speed_rpm, UZ_ACTOR_PMSM_FREE_SHAFT_SPEED_LIMIT_RPM))) {
		termination = UZ_PMSM_REPLAY_SPEED_LIMIT;
	}
	const bool undervoltage = real && (!(inputs->dc_voltage_V >= UZ_ACTOR_PMSM_MIN_DC_VOLTAGE_V));
	/* The actor still observes and acts on the last and on a terminal ISR, so that the observation
	 * is logged; that command is never applied. */
	const bool explore = uz_actor_pmsm_replay_sample_actor(measured_A, speed_rpm);

	const bool last = ((sequencer.episode_step + 1U) == sequencer.episode_steps);
	const bool stop = (termination != UZ_PMSM_REPLAY_NOT_TERMINATED) || undervoltage;
	/* Released from the second ISR on: the PWM then already holds the first command. */
	const bool release = (sequencer.episode_step > 0U) && (!last) && (!stop);
	if (real) {
		outputs->release_pwm = release;
		outputs->command_valid = (!last) && (!stop);
		outputs->voltage_dq_V[0] = sequencer.pmsm.actor.limited[0];
		outputs->voltage_dq_V[1] = sequencer.pmsm.actor.limited[1];
	} else if (release) {
		uz_actor_pmsm_replay_advance_model(speed_rpm);
		uz_actor_pmsm_replay_advance_speed_deviation(measured_A[1]);
	} else {
		/* Tristated interval of the model: the currents stay as they are. */
	}
	uz_actor_pmsm_replay_publish_sample(measured_A, speed_rpm, explore, termination);

	sequencer.episode_step++;
	if (tripped) {
		/* Both plants take the platform stop, so the host re-arms the same way. */
		outputs->stop_platform = true;
		uz_actor_pmsm_replay_end_episode(UZ_PMSM_REPLAY_STATE_TRIPPED);
	} else if (termination == UZ_PMSM_REPLAY_SPEED_LIMIT) {
		/* The DUT is tristated and the shaft coasts; the platform stays in control state. */
		uz_actor_pmsm_replay_end_episode(UZ_PMSM_REPLAY_STATE_DONE);
	} else if (undervoltage) {
		outputs->stop_platform = true;
		uz_actor_pmsm_replay_end_episode(UZ_PMSM_REPLAY_STATE_ABORTED);
	} else if (last) {
		uz_actor_pmsm_replay_end_episode(UZ_PMSM_REPLAY_STATE_DONE);
	} else {
		/* The episode continues. */
	}
}

void uz_actor_pmsm_replay_init(float control_frequency_hz) {
	uz_assert(!sequencer.is_ready);
	uz_assert(isfinite(control_frequency_hz) != 0);
	uz_assert(fabsf(control_frequency_hz - PMSM_DDPG_CONTROL_FREQUENCY_HZ) <= 0.01f);
	const struct uz_pmsm_swmodel_config_t model = {
	        .sample_time = 1.0f / (PMSM_DDPG_CONTROL_FREQUENCY_HZ * (float)UZ_ACTOR_PMSM_PLANT_OVERSAMPLING),
	        .pmsm_parameters = {.R_ph_Ohm = PMSM_DDPG_RESISTANCE_OHM,
	                            .Ld_Henry = PMSM_DDPG_LD_HENRY,
	                            .Lq_Henry = PMSM_DDPG_LQ_HENRY,
	                            .Psi_PM_Vs = PMSM_DDPG_PSI_PM_VS,
	                            .polePairs = PMSM_DDPG_POLE_PAIRS,
	                            /* Not used: the speed is imposed, the mechanical system is not simulated. */
	                            .J_kg_m_squared = 1.0f,
	                            .I_max_Ampere = PMSM_DDPG_MAX_CURRENT_A},
	        .integration_method = uz_pmsm_swmodel_heun,
	        .integrator_state = uz_pmsm_swmodel_integrator_state_current,
	        .simulate_mechanical_system = false};
	uz_actor_pmsm_example_init(&sequencer.pmsm, &pmsm_ddpg_config, model, UZ_ACTOR_PMSM_PLANT_OVERSAMPLING);
	sequencer.is_ready = true;
}

void uz_actor_pmsm_replay_start(float mode) {
	if (uz_actor_pmsm_replay_is_integer_in_range(mode, 0.0f, 0.0f)) {
		uz_actor_pmsm_replay_stop();
	} else {
		sequencer.requested_mode = mode;
		sequencer.start_requested = true;
	}
}

void uz_actor_pmsm_replay_stop(void) {
	sequencer.start_requested = false;
	if (sequencer.state == UZ_PMSM_REPLAY_STATE_RUN) {
		uz_actor_pmsm_replay_end_episode(UZ_PMSM_REPLAY_STATE_ABORTED);
	}
}

bool uz_actor_pmsm_replay_is_active(void) {
	return sequencer.state == UZ_PMSM_REPLAY_STATE_RUN;
}

void uz_actor_pmsm_replay_set_seed(float seed) {
	if ((sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) &&
	    uz_actor_pmsm_replay_is_integer_in_range(seed, 1.0f, UZ_ACTOR_PMSM_MAX_SEED)) {
		/* xorshift needs a nonzero state. */
		sequencer.random_state = (uint32_t)seed;
		sequencer.evaluation_index = 0U;
	}
}

void uz_actor_pmsm_replay_set_integral_gain(float gain) {
	if (sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) {
		pmsm_ddpg_set_integral_gain(gain);
	}
}

void uz_actor_pmsm_replay_set_no_jump(float no_jump) {
	if ((sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) && uz_actor_pmsm_replay_is_integer_in_range(no_jump, 0.0f, 1.0f)) {
		sequencer.no_jump = (no_jump > 0.5f);
	}
}

void uz_actor_pmsm_replay_release_song(uint32_t index) {
	if ((sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) && sequencer.song_selected && (sequencer.song_index == index)) {
		sequencer.song_selected = false;
		if (sequencer.exploration == UZ_PMSM_REPLAY_EXPLORE_SONG) {
			sequencer.exploration = UZ_PMSM_REPLAY_EXPLORE_GAUSSIAN;
		}
	}
}

#if UZ_PT1_TRAINING == 1U
void uz_actor_pmsm_replay_set_noise_sigma(float sigma) {
	if ((sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) && (isfinite(sigma) != 0) && (sigma >= 0.0f) && (sigma <= 1.0f)) {
		sequencer.noise_sigma = sigma;
	}
}

void uz_actor_pmsm_replay_set_exploration(float exploration) {
	const uint32_t songs = uz_music_song_catalog_count();
	const float last = (float)UZ_PMSM_REPLAY_EXPLORE_MELODY_HIGH + (float)songs;
	float requested = exploration;
	if (uz_actor_pmsm_replay_is_integer_in_range(exploration, (float)UZ_PMSM_REPLAY_EXPLORE_LOADED_SONG,
	                                             (float)UZ_PMSM_REPLAY_EXPLORE_LOADED_SONG)) {
		/* The song that was loaded at runtime is the last one of the catalog, after those of the firmware.
		 * Without one, the value stays outside of the valid range and is ignored. */
		if (songs > uz_music_song_catalog_firmware_count()) {
			requested = last;
		}
	}
	if ((sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) && uz_actor_pmsm_replay_is_integer_in_range(requested, 0.0f, last)) {
		const uint32_t selector = (uint32_t)requested;
		if (selector >= (uint32_t)UZ_PMSM_REPLAY_EXPLORE_SONG) {
			const uint32_t index = selector - (uint32_t)UZ_PMSM_REPLAY_EXPLORE_SONG;
			if ((!sequencer.song_selected) || (index != sequencer.song_index)) {
				/* Another song starts at its beginning; the selected one goes on. */
				uz_music_player_init(&sequencer.song_player, uz_music_song_catalog_get(index));
				sequencer.song_selected = true;
				sequencer.song_index = index;
			}
			sequencer.exploration = UZ_PMSM_REPLAY_EXPLORE_SONG;
		} else if (selector == (uint32_t)UZ_PMSM_REPLAY_EXPLORE_MELODY_LOW) {
			sequencer.exploration = UZ_PMSM_REPLAY_EXPLORE_MELODY_LOW;
		} else if (selector == (uint32_t)UZ_PMSM_REPLAY_EXPLORE_MELODY) {
			sequencer.exploration = UZ_PMSM_REPLAY_EXPLORE_MELODY;
		} else if (selector == (uint32_t)UZ_PMSM_REPLAY_EXPLORE_MELODY_HIGH) {
			sequencer.exploration = UZ_PMSM_REPLAY_EXPLORE_MELODY_HIGH;
		} else {
			sequencer.exploration = UZ_PMSM_REPLAY_EXPLORE_GAUSSIAN;
		}
	}
}

void uz_actor_pmsm_replay_set_song_episode_time(float seconds) {
	if ((sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) && (isfinite(seconds) != 0) && (seconds >= UZ_ACTOR_PMSM_SONG_EPISODE_MIN_S) &&
	    (seconds <= UZ_ACTOR_PMSM_SONG_EPISODE_MAX_S)) {
		sequencer.song_episode_steps = (uint32_t)((seconds * PMSM_DDPG_CONTROL_FREQUENCY_HZ) + 0.5f);
	}
}

void uz_actor_pmsm_replay_set_reference_limit(float limit_A) {
	if ((sequencer.state != UZ_PMSM_REPLAY_STATE_RUN) && (isfinite(limit_A) != 0) && (limit_A > 0.0f) &&
	    (limit_A <= UZ_ACTOR_PMSM_REFERENCE_LIMIT_A)) {
		sequencer.reference_limit_A = limit_A;
	}
}
#endif

struct uz_actor_pmsm_replay_outputs uz_actor_pmsm_replay_step(struct uz_actor_pmsm_replay_inputs inputs) {
	struct uz_actor_pmsm_replay_outputs outputs = {
	        .release_pwm = false, .command_valid = false, .stop_platform = false, .voltage_dq_V = {0.0f, 0.0f}};
	uz_assert(sequencer.is_ready);
	uz_assert((inputs.plant == UZ_PMSM_REPLAY_PLANT_NONE) || (inputs.plant == UZ_PMSM_REPLAY_PLANT_SWMODEL) ||
	          (inputs.plant == UZ_PMSM_REPLAY_PLANT_REAL));
	const bool enabled = inputs.control_state && (inputs.plant != UZ_PMSM_REPLAY_PLANT_NONE);

	/* A running episode ends when the platform leaves control state or the plant selection changes. */
	if ((sequencer.state == UZ_PMSM_REPLAY_STATE_RUN) && ((!enabled) || (inputs.plant != sequencer.plant))) {
		uz_actor_pmsm_replay_end_episode(UZ_PMSM_REPLAY_STATE_ABORTED);
	}

	const bool phase_sum_trip = uz_actor_pmsm_replay_update_phase_sum(&inputs);
	if (phase_sum_trip && (sequencer.state != UZ_PMSM_REPLAY_STATE_RUN)) {
		/* Between episodes there is no sample to terminate; only the platform is stopped. */
		sequencer.state = UZ_PMSM_REPLAY_STATE_TRIPPED;
		sequencer.start_requested = false;
		outputs.stop_platform = true;
	}

	if (sequencer.start_requested) {
		uz_actor_pmsm_replay_handle_start_request(&inputs);
	}

	if (sequencer.state == UZ_PMSM_REPLAY_STATE_RUN) {
		uz_actor_pmsm_replay_run_step(&inputs, phase_sum_trip, &outputs);
	} else {
		uz_actor_pmsm_replay_publish_idle(&inputs);
	}
	uz_actor_pmsm_replay_publish_live(&inputs);
	return outputs;
}
#endif
