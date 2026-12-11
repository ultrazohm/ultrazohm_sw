/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_pendulum_control.h"
#include "uz_pendulum_params.h"
#include <math.h>
#include <string.h>

static float uz_pendulum_clamp(float value, float limit) {
	float out = value;
	if (out > limit) {
		out = limit;
	} else if (out < -limit) {
		out = -limit;
	}
	return out;
}

void uz_pendulum_observe(const struct uz_pendulum_state *state, float a_prev, float obs[6]) {
	obs[0] = sinf(state->theta);
	obs[1] = cosf(state->theta);
	obs[2] = state->x / UZ_PENDULUM_X_SCALE_M;
	obs[3] = state->x_dot / UZ_PENDULUM_X_DOT_SCALE;
	obs[4] = state->theta_dot / UZ_PENDULUM_THETA_DOT_SCALE;
	obs[5] = a_prev;
}

void uz_pendulum_catch_init(struct uz_pendulum_catch *self, struct uz_pendulum_catch_config config, float dt) {
	memset(self, 0, sizeof(*self));
	self->config = config;
	self->dt = dt;
}

void uz_pendulum_catch_reset(struct uz_pendulum_catch *self) {
	self->integral = 0.0f;
	self->v_ref = 0.0f;
}

float uz_pendulum_velocity_step(struct uz_pendulum_catch *self, float v_ref, float x_dot, float iq_max) {
	const float error = v_ref - x_dot;
	const float proportional = self->config.kp_v * error;
	float integral = self->integral + self->config.ki_v * error * self->dt;
	/* Clamping anti-windup: the integrator alone never exceeds the limit, and it does not grow while saturated. */
	integral = uz_pendulum_clamp(integral, iq_max);
	const float unsaturated = proportional + integral;
	const float out = uz_pendulum_clamp(unsaturated, iq_max);
	if ((unsaturated == out) || ((unsaturated > out) != (error > 0.0f))) {
		self->integral = integral;
	}
	self->v_ref = v_ref;
	return out;
}

float uz_pendulum_catch_step(struct uz_pendulum_catch *self, const struct uz_pendulum_state *state, float x_ref) {
	const struct uz_pendulum_catch_config *c = &self->config;
	float v_ref = uz_pendulum_clamp(c->kp_pos * (x_ref - state->x), c->v_max);
	v_ref += c->k_angle * sinf(state->theta);
	v_ref = uz_pendulum_clamp(v_ref, 2.0f * c->v_max);
	return uz_pendulum_velocity_step(self, v_ref, state->x_dot, c->iq_max);
}

void uz_pendulum_speed_pi_init(struct uz_pendulum_speed_pi *self, float kp, float ki, float iq_max, float dt) {
	memset(self, 0, sizeof(*self));
	self->kp = kp;
	self->ki = ki;
	self->iq_max = iq_max;
	self->dt = dt;
}

float uz_pendulum_speed_pi_step(struct uz_pendulum_speed_pi *self, float n_ref_rpm, float n_rpm) {
	const float rpm_to_rad = 6.28318530717959f / 60.0f;
	const float error = (uz_pendulum_clamp(n_ref_rpm, UZ_PENDULUM_SPEED_RPM_MAX) - n_rpm) * rpm_to_rad;
	float integral = uz_pendulum_clamp(self->integral + self->ki * error * self->dt, self->iq_max);
	const float unsaturated = self->kp * error + integral;
	const float out = uz_pendulum_clamp(unsaturated, self->iq_max);
	if ((unsaturated == out) || ((unsaturated > out) != (error > 0.0f))) {
		self->integral = integral;
	}
	return out;
}

void uz_pendulum_home_start(struct uz_pendulum_home *self, float dt, float iq_limit) {
	memset(self, 0, sizeof(*self));
	self->state = UZ_PENDULUM_HOME_PUSH;
	self->dt = dt;
	self->iq_limit = fabsf(iq_limit);
}

float uz_pendulum_home_step(struct uz_pendulum_home *self, struct uz_pendulum_catch *velocity_loop, const struct uz_pendulum_state *state) {
	float iq = 0.0f;
	if (self->state == UZ_PENDULUM_HOME_PUSH) {
		self->time += self->dt;
		iq = uz_pendulum_velocity_step(velocity_loop, -UZ_PENDULUM_HOME_SPEED, state->x_dot, self->iq_limit);
		/* Stall: almost no motion although the current pushes towards -x, after a start-up time. */
		const bool pushing = iq < -0.5f * self->iq_limit;
		const bool still = fabsf(state->x_dot) < UZ_PENDULUM_HOME_STALL_SPEED;
		if ((self->time > 0.5f) && pushing && still) {
			self->stall_time += self->dt;
		} else {
			self->stall_time = 0.0f;
		}
		if (self->stall_time >= UZ_PENDULUM_HOME_STALL_TIME_S) {
			self->state = UZ_PENDULUM_HOME_DONE;
			iq = 0.0f;
		} else if (self->time > UZ_PENDULUM_HOME_TIMEOUT_S) {
			self->state = UZ_PENDULUM_HOME_FAILED;
			iq = 0.0f;
		}
	}
	return iq;
}

enum uz_pendulum_stop_code uz_pendulum_safety_check(const struct uz_pendulum_safety_inputs *in) {
	enum uz_pendulum_stop_code code = UZ_PENDULUM_STOP_NONE;
	const float i_max = fmaxf(fabsf(in->i_abc[0]), fmaxf(fabsf(in->i_abc[1]), fabsf(in->i_abc[2])));
	if (i_max > UZ_PENDULUM_PHASE_CURRENT_TRIP_A) {
		code = UZ_PENDULUM_STOP_OVERCURRENT;
	} else if (in->v_dc > UZ_PENDULUM_DC_LINK_TRIP_V) {
		code = UZ_PENDULUM_STOP_OVERVOLTAGE;
	} else if (in->power_on && in->position_limits_active && (fabsf(in->x) > UZ_PENDULUM_X_HARD_M)) {
		code = UZ_PENDULUM_STOP_X_HARD;
	} else if (in->power_on && (in->plausibility_error > UZ_PENDULUM_PLAUSIBILITY_M)) {
		code = UZ_PENDULUM_STOP_PLAUSIBILITY;
	} else {
		/* fine */
	}
	return code;
}
