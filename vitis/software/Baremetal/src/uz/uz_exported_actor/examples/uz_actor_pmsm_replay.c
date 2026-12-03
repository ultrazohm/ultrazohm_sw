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
#include "../../uz_HAL.h"
#include <math.h>

#define UZ_ACTOR_PMSM_PLANT_OVERSAMPLING 4U

/* Automatic id/iq setpoints of the reference (id_setpoints.csv, iq_setpoints.csv) for its 4.2 A
 * machine; scaled by I_rated / 4.2 A to the same normalized operating points of this machine. */
#define UZ_ACTOR_PMSM_REFERENCE_RATED_CURRENT_A 4.2f
static const float evaluation_setpoints_A[UZ_ACTOR_PMSM_EVALUATION_EPISODES][2] = {
        {0.0f, 0.0f},          {-1.0f, 1.0f},         {-0.778161f, 2.75411f}, {-3.53803f, 2.96539f},
        {-0.395674f, 0.149989f}, {-0.12351f, 0.133698f}, {-3.66666f, 3.56634f}, {-0.179899f, 1.16308f},
        {-0.363821f, 3.92277f}, {-2.16142f, 0.19392f}, {-1.54409f, 2.85069f}, {-0.838822f, 0.407953f},
        {-3.79033f, 3.18251f}, {-3.60408f, 3.45852f}, {-3.03031f, 3.12116f}, {-2.4286f, 2.91828f},
        {-1.9031f, 1.64735f},  {-0.353911f, 1.33182f}, {-0.178471f, 2.75301f}, {-0.872729f, 3.99093f},
        {-0.147468f, 0.718984f}, {-0.170132f, 0.144674f}};

static uz_actor_pmsm_example_t pmsm = {0};
static bool initialized = false;
static enum uz_actor_pmsm_replay_mode mode = UZ_PMSM_REPLAY_IDLE;
static uint32_t sample = 0U;
static uint32_t episode = 0U;
static uint32_t episode_step = 0U;
static bool overcurrent_termination = false;
static float episode_speed_rpm = 0.0f;
static float episode_setpoints_A[2][2] = {{0.0f, 0.0f}, {0.0f, 0.0f}};
static float noise_sigma = 0.0f;
/* Own deterministic xorshift32 stream (seed 1 at boot), kept across batches. */
static uint32_t random_state = 1U;

struct uz_actor_pmsm_replay_signals uz_actor_pmsm_replay_signals = {0};

static uint32_t random_uint32(void) {
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return random_state;
}

/* Uniform in (0,1); the half-step offset excludes 0 for the logarithm below. */
static float random_unit(void) {
	return ((float)(random_uint32() >> 8) + 0.5f) * (1.0f / 16777216.0f);
}

static float random_normal(void) {
	const float u1 = random_unit();
	const float u2 = random_unit();
	return sqrtf(-2.0f * logf(u1)) * cosf(6.28318530718f * u2);
}

/* Uniform id in [-I_rated, 0], iq in [-I_rated, I_rated], rejected outside |i| <= I_max. */
static void draw_setpoint(float setpoint[2]) {
	float d = 0.0f;
	float q = 0.0f;
	do {
		d = -PMSM_DDPG_RATED_CURRENT_A * random_unit();
		q = PMSM_DDPG_RATED_CURRENT_A * ((2.0f * random_unit()) - 1.0f);
	} while (((d * d) + (q * q)) > (PMSM_DDPG_MAX_CURRENT_A * PMSM_DDPG_MAX_CURRENT_A));
	setpoint[0] = d;
	setpoint[1] = q;
}

static void begin_episode(void) {
	if (mode == UZ_PMSM_REPLAY_EVALUATION) {
		const uint32_t next = (episode + 1U) % UZ_ACTOR_PMSM_EVALUATION_EPISODES;
		const float scale = PMSM_DDPG_RATED_CURRENT_A / UZ_ACTOR_PMSM_REFERENCE_RATED_CURRENT_A;
		episode_speed_rpm = UZ_ACTOR_PMSM_EVALUATION_SPEED_RPM;
		for (uint32_t i = 0U; i < 2U; ++i) {
			episode_setpoints_A[0][i] = scale * evaluation_setpoints_A[episode][i];
			episode_setpoints_A[1][i] = scale * evaluation_setpoints_A[next][i];
		}
	} else {
		episode_speed_rpm = PMSM_DDPG_RATED_SPEED_RPM * random_unit();
		draw_setpoint(episode_setpoints_A[0]);
		draw_setpoint(episode_setpoints_A[1]);
	}
	/* Zero currents, integrals and voltage history at every episode start. */
	uz_actor_pmsm_example_reset(&pmsm);
}

void uz_actor_pmsm_replay_init(float control_frequency_hz) {
	uz_assert(!initialized);
	uz_assert(isfinite(control_frequency_hz));
	uz_assert(fabsf(control_frequency_hz - PMSM_DDPG_CONTROL_FREQUENCY_HZ) <= 0.01f);
	const struct uz_pmsm_swmodel_config_t plant = {
	        .sample_time = 1.0f / (PMSM_DDPG_CONTROL_FREQUENCY_HZ * (float)UZ_ACTOR_PMSM_PLANT_OVERSAMPLING),
	        .pmsm_parameters = {.R_ph_Ohm = PMSM_DDPG_RESISTANCE_OHM,
	                            .Ld_Henry = PMSM_DDPG_LD_HENRY,
	                            .Lq_Henry = PMSM_DDPG_LQ_HENRY,
	                            .Psi_PM_Vs = PMSM_DDPG_PSI_PM_VS,
	                            .polePairs = PMSM_DDPG_POLE_PAIRS,
	                            /* Unused: speed is imposed (no mechanical simulation); same
	                             * placeholder as the pmsm_td3 export's plant. */
	                            .J_kg_m_squared = 1.0f,
	                            .I_max_Ampere = PMSM_DDPG_MAX_CURRENT_A},
	        .integration_method = uz_pmsm_swmodel_heun,
	        .integrator_state = uz_pmsm_swmodel_integrator_state_current,
	        .simulate_mechanical_system = false};
	uz_actor_pmsm_example_init(&pmsm, &pmsm_ddpg_config, plant, UZ_ACTOR_PMSM_PLANT_OVERSAMPLING);
	initialized = true;
}

void uz_actor_pmsm_replay_start(float requested) {
	const bool training = requested == (float)UZ_PMSM_REPLAY_TRAINING;
	const bool evaluation = requested == (float)UZ_PMSM_REPLAY_EVALUATION;
	if (initialized && (mode == UZ_PMSM_REPLAY_IDLE) && (training || evaluation) && !uz_actor_pt1_update_is_active() &&
	    uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PMSM_DDPG)) {
		mode = training ? UZ_PMSM_REPLAY_TRAINING : UZ_PMSM_REPLAY_EVALUATION;
		sample = 0U;
		episode = 0U;
		episode_step = 0U;
	}
}

void uz_actor_pmsm_replay_stop(void) {
	mode = UZ_PMSM_REPLAY_IDLE;
	uz_actor_pmsm_replay_signals.sample = 0.0f;
	uz_actor_pmsm_replay_signals.mode = 0.0f;
}

bool uz_actor_pmsm_replay_is_active(void) {
	return mode != UZ_PMSM_REPLAY_IDLE;
}

#if UZ_PT1_TRAINING == 1U
void uz_actor_pmsm_replay_set_noise_sigma(float sigma) {
	if ((mode == UZ_PMSM_REPLAY_IDLE) && isfinite(sigma) && (sigma >= 0.0f) && (sigma <= 1.0f)) {
		noise_sigma = sigma;
	}
}

void uz_actor_pmsm_replay_set_overcurrent_termination(float enable) {
	if ((mode == UZ_PMSM_REPLAY_IDLE) && ((enable == 0.0f) || (enable == 1.0f))) {
		overcurrent_termination = enable == 1.0f;
	}
}
#endif

void uz_actor_pmsm_replay_step(void) {
	if (mode == UZ_PMSM_REPLAY_IDLE) {
		return;
	}
	/* Fixed ISR budget per batch; episodes end after 100 ISRs or, if enabled, at overcurrent. */
	const uint32_t episodes =
	        (mode == UZ_PMSM_REPLAY_EVALUATION) ? UZ_ACTOR_PMSM_EVALUATION_EPISODES : UZ_ACTOR_PMSM_TRAINING_EPISODES;
	if (sample >= (episodes * UZ_ACTOR_PMSM_STEPS_PER_EPISODE)) {
		uz_actor_pmsm_replay_stop();
		return;
	}
	if (episode_step == 0U) {
		begin_episode();
	}
	const float *reference = episode_setpoints_A[(episode_step < UZ_ACTOR_PMSM_SETPOINT_STEPS) ? 0U : 1U];
	const bool explore = (mode == UZ_PMSM_REPLAY_TRAINING) && (noise_sigma > 0.0f);
	float noise[2] = {0.0f, 0.0f};
	if (explore) {
		noise[0] = noise_sigma * random_normal();
		noise[1] = noise_sigma * random_normal();
	}
	const float measured_A[2] = {pmsm.output.i_dq_A.d, pmsm.output.i_dq_A.q};
	/* The actor still observes and acts on the terminal ISR (logged observation); its action is
	 * discarded by the reset of the next episode. */
	const bool terminated = (mode == UZ_PMSM_REPLAY_TRAINING) && overcurrent_termination &&
	                        (hypotf(measured_A[0], measured_A[1]) > PMSM_DDPG_MAX_CURRENT_A);
	(void)uz_actor_pmsm_example_step_explore(&pmsm, reference[0], reference[1], episode_speed_rpm, explore ? noise : NULL);

	struct uz_actor_pmsm_replay_signals *s = &uz_actor_pmsm_replay_signals;
	s->sample = (float)(sample + 1U);
	for (uint32_t i = 0U; i < 9U; ++i) {
		s->observation[i] = pmsm_ddpg_config.observations[i];
	}
	s->noise_sigma = explore ? noise_sigma : 0.0f;
	s->mode = (float)mode;
	s->speed_rpm = episode_speed_rpm;
	for (uint32_t i = 0U; i < 2U; ++i) {
		s->action[i] = pmsm.actor.action[i];
		s->reference_A[i] = reference[i];
		s->current_A[i] = measured_A[i];
		s->command_V[i] = pmsm.actor.limited[i];
		s->applied_voltage_V[i] = pmsm.actor.applied[i];
	}
	s->saturated = pmsm.actor.saturated ? 1.0f : 0.0f;
	s->episode_step = (float)episode_step;
	s->terminated = terminated ? 1.0f : 0.0f;
	++sample;
	++episode_step;
	if (terminated || (episode_step == UZ_ACTOR_PMSM_STEPS_PER_EPISODE)) {
		episode_step = 0U;
		++episode;
	}
}
#endif
