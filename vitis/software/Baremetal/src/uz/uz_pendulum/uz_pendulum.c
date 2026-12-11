/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_pendulum.h"
#include <math.h>
#include <string.h>

static float uz_pendulum_clamp(float value, float limit) {
	return fmaxf(-limit, fminf(limit, value));
}

void uz_pendulum_init(struct uz_pendulum *self, float isr_dt, uz_pendulum_actor_fn actor, uz_pendulum_actor_ready_fn ready,
                      uz_pendulum_actor_reset_fn reset, void *actor_context) {
	memset(self, 0, sizeof(*self));
	self->dt = isr_dt;
	uz_pendulum_estimation_init(&self->estimation, isr_dt);
	const struct uz_pendulum_catch_config catch_config = {
	        .kp_pos = UZ_PENDULUM_CATCH_KP_POS,
	        .v_max = UZ_PENDULUM_CATCH_V_MAX,
	        .k_angle = UZ_PENDULUM_CATCH_K_ANGLE,
	        .kp_v = UZ_PENDULUM_CATCH_KP_V,
	        .ki_v = UZ_PENDULUM_CATCH_KI_V,
	        .iq_max = UZ_PENDULUM_IQ_CATCH_MAX_A};
	uz_pendulum_catch_init(&self->catch_controller, catch_config, isr_dt);
	uz_pendulum_speed_pi_init(&self->speed_pi, UZ_PENDULUM_SPEED_KP, UZ_PENDULUM_SPEED_KI, UZ_PENDULUM_IQ_CATCH_MAX_A, isr_dt);
	uz_pendulum_rl_init(&self->rl, isr_dt, actor, ready, reset, actor_context);
	self->home_current = UZ_PENDULUM_HOME_CURRENT_A;
	self->offset_index_request = UZ_PENDULUM_THETA_OFFSET_INDEX_RAD;
	self->mode = UZ_PENDULUM_MODE_IDLE;
}

static bool uz_pendulum_mode_uses_power(enum uz_pendulum_mode mode) {
	return (mode == UZ_PENDULUM_MODE_OFFSET_ID) || (mode == UZ_PENDULUM_MODE_SPEED) || (mode == UZ_PENDULUM_MODE_AUTO_HOME) ||
	       (mode == UZ_PENDULUM_MODE_CATCH) || (mode == UZ_PENDULUM_MODE_RL);
}

static void uz_pendulum_reset_controllers(struct uz_pendulum *self) {
	uz_pendulum_catch_reset(&self->catch_controller);
	self->speed_pi.integral = 0.0f;
	self->aligning = false;
	self->align_time = 0.0f;
}

bool uz_pendulum_set_mode(struct uz_pendulum *self, float mode) {
	bool applied = false;
	if ((isfinite(mode) != 0) && (mode >= 0.0f) && (mode < (float)UZ_PENDULUM_MODE_COUNT) && (floorf(mode) == mode) &&
	    !uz_pendulum_rl_is_busy(&self->rl)) {
		const enum uz_pendulum_mode requested = (enum uz_pendulum_mode)(uint32_t)mode;
		if (requested != self->mode) {
			if (self->mode == UZ_PENDULUM_MODE_RL) {
				uz_pendulum_rl_stop(&self->rl);
			}
			self->mode = requested;
			uz_pendulum_reset_controllers(self);
			if (requested == UZ_PENDULUM_MODE_AUTO_HOME) {
				uz_pendulum_home_start(&self->home, self->dt, self->home_current);
			}
		}
		applied = true;
	}
	return applied;
}

bool uz_pendulum_request_run(struct uz_pendulum *self, float run, bool power_on) {
	bool accepted = false;
	if ((isfinite(run) != 0) && (run == 0.0f)) {
		accepted = uz_pendulum_rl_request(&self->rl, run);
	} else if ((self->mode == UZ_PENDULUM_MODE_RL) && power_on && self->offset_valid) {
		accepted = uz_pendulum_rl_request(&self->rl, run);
	} else {
		/* refused: not in RL mode, no power or the rotor is not aligned yet */
	}
	return accepted;
}

void uz_pendulum_set_x_ref(struct uz_pendulum *self, float x_ref) {
	if (isfinite(x_ref) != 0) {
		self->x_ref = uz_pendulum_clamp(x_ref, UZ_PENDULUM_X_SOFT_M);
	}
}

void uz_pendulum_set_n_ref(struct uz_pendulum *self, float n_ref_rpm) {
	if (isfinite(n_ref_rpm) != 0) {
		self->n_ref_rpm = uz_pendulum_clamp(n_ref_rpm, UZ_PENDULUM_SPEED_RPM_MAX);
	}
}

void uz_pendulum_set_catch_kp_pos(struct uz_pendulum *self, float kp) {
	if ((isfinite(kp) != 0) && (kp >= 0.0f) && (kp <= 50.0f)) {
		self->catch_controller.config.kp_pos = kp;
	}
}

void uz_pendulum_set_catch_k_angle(struct uz_pendulum *self, float k) {
	/* Negative values are allowed so that a wrong sign can be tried during bring-up. */
	if ((isfinite(k) != 0) && (fabsf(k) <= 2.0f)) {
		self->catch_controller.config.k_angle = k;
	}
}

void uz_pendulum_set_home_current(struct uz_pendulum *self, float iq) {
	if ((isfinite(iq) != 0) && (iq > 0.0f) && (iq <= UZ_PENDULUM_IQ_CATCH_MAX_A)) {
		self->home_current = iq;
	}
}

void uz_pendulum_set_offset_index(struct uz_pendulum *self, float offset) {
	if ((isfinite(offset) != 0) && (offset != 0.0f)) {
		self->offset_index_request = uz_pendulum_wrap_2pi(offset);
		self->offset_valid = false; /* re-apply at the next index-known ISR */
	}
}

void uz_pendulum_set_offset_boot(struct uz_pendulum *self, float offset) {
	if (isfinite(offset) != 0) {
		self->offset_boot = uz_pendulum_wrap_2pi(offset);
		self->offset_valid = true;
		self->offset_index_request = NAN;
	}
}

float uz_pendulum_offset_index_frame(const struct uz_pendulum *self) {
	float offset = self->offset_boot;
	if (uz_pendulum_estimation_motor_index_known(&self->estimation)) {
		offset = uz_pendulum_wrap_2pi(self->offset_boot - uz_pendulum_estimation_motor_index_shift_el(&self->estimation));
	}
	return offset;
}

bool uz_pendulum_set_x_zero(struct uz_pendulum *self) {
	bool applied = false;
	if ((self->mode == UZ_PENDULUM_MODE_IDLE) || (self->mode == UZ_PENDULUM_MODE_CHECK_CART) || (self->mode == UZ_PENDULUM_MODE_CHECK_PENDULUM)) {
		uz_pendulum_estimation_set_x(&self->estimation, 0.0f);
		applied = true;
	}
	return applied;
}

bool uz_pendulum_set_theta_hanging(struct uz_pendulum *self) {
	bool applied = false;
	if (!uz_pendulum_rl_is_busy(&self->rl)) {
		uz_pendulum_estimation_set_theta_hanging(&self->estimation);
		applied = true;
	}
	return applied;
}

/* Offset from the index-frame request as soon as the index of the motor encoder is known. */
static void uz_pendulum_apply_offset_request(struct uz_pendulum *self) {
	if ((!self->offset_valid) && (isfinite(self->offset_index_request) != 0) && uz_pendulum_estimation_motor_index_known(&self->estimation)) {
		self->offset_boot = uz_pendulum_wrap_2pi(self->offset_index_request + uz_pendulum_estimation_motor_index_shift_el(&self->estimation));
		self->offset_valid = true;
	}
}

/* Powered modes need a valid offset: otherwise align the rotor first (d-axis current at theta_el = 0). Returns true while aligning. */
static bool uz_pendulum_align(struct uz_pendulum *self, struct uz_pendulum_outputs *out) {
	if (self->offset_valid) {
		self->aligning = false;
		return false;
	}
	self->aligning = true;
	self->align_time += self->dt;
	out->drive = UZ_PENDULUM_DRIVE_ALIGN;
	/* Ramp the current to avoid a jerk of the cart. */
	const float ramp = fminf(1.0f, self->align_time / (0.3f * UZ_PENDULUM_ALIGN_TIME_S));
	out->id_ref = ramp * UZ_PENDULUM_ALIGN_CURRENT_A;
	out->iq_ref = 0.0f;
	out->theta_el = 0.0f;
	if (self->align_time >= UZ_PENDULUM_ALIGN_TIME_S) {
		/* The rotor rests at electrical angle 0: the raw angle is the offset. */
		self->offset_boot = uz_pendulum_estimation_theta_el_raw(&self->estimation);
		self->offset_valid = true;
		self->aligning = false;
		uz_pendulum_reset_controllers(self);
	}
	return true;
}

static void uz_pendulum_publish(struct uz_pendulum *self, const struct uz_pendulum_outputs *out) {
	const struct uz_pendulum_state *s = &self->estimation.state;
	struct uz_pendulum_signals *sig = &self->signals;
	sig->mode = (float)self->mode;
	sig->x = s->x;
	sig->x_dot = s->x_dot;
	sig->theta = s->theta;
	sig->theta_dot = s->theta_dot;
	sig->x_motor = s->x_motor;
	sig->n_motor = s->n_motor_rpm;
	sig->iq_ref = out->iq_ref;
	sig->x_ref = self->x_ref;
	sig->n_ref = (self->mode == UZ_PENDULUM_MODE_SPEED) ? self->n_ref_rpm : self->catch_controller.v_ref * (60.0f / UZ_PENDULUM_FEED_M_PER_REV);
	sig->theta_el = out->theta_el;
	sig->theta_offset = uz_pendulum_offset_index_frame(self);
	const struct uz_pendulum_estimation *e = &self->estimation;
	sig->index_flags = (float)((e->motor.index_known ? 1U : 0U) | (e->cart.index_known ? 2U : 0U) | (e->pendulum.index_known ? 4U : 0U) |
	                           (self->offset_valid ? 8U : 0U) | (e->zeroed ? 16U : 0U));
	sig->stop = (float)out->stop;
	sig->home_state = (float)self->home.state;
	sig->glitches = (float)(e->motor.glitches + e->cart.glitches + e->pendulum.glitches);
}

struct uz_pendulum_outputs uz_pendulum_update(struct uz_pendulum *self, const struct uz_pendulum_inputs *in) {
	struct uz_pendulum_outputs out = {.drive = UZ_PENDULUM_DRIVE_OFF, .stop = UZ_PENDULUM_STOP_NONE};
	uz_pendulum_estimation_update(&self->estimation, &in->raw);
	uz_pendulum_apply_offset_request(self);
	const struct uz_pendulum_state *state = &self->estimation.state;
	const bool powered = in->power_on && uz_pendulum_mode_uses_power(self->mode);

	const struct uz_pendulum_safety_inputs safety = {
	        .x = state->x,
	        .plausibility_error = uz_pendulum_estimation_plausibility_error(&self->estimation),
	        .i_abc = {in->i_abc[0], in->i_abc[1], in->i_abc[2]},
	        .v_dc = in->v_dc,
	        .power_on = powered && (self->mode != UZ_PENDULUM_MODE_OFFSET_ID), /* motor not coupled to the cart in mode 1 */
	        .position_limits_active = (self->mode != UZ_PENDULUM_MODE_AUTO_HOME)};
	out.stop = uz_pendulum_safety_check(&safety);

	float iq_cart = 0.0f;
	if (!powered || (out.stop != UZ_PENDULUM_STOP_NONE)) {
		if (uz_pendulum_rl_is_busy(&self->rl)) {
			uz_pendulum_rl_abort(&self->rl, UZ_PENDULUM_TERM_TRIP);
		}
		uz_pendulum_reset_controllers(self);
		out.drive = UZ_PENDULUM_DRIVE_OFF;
	} else if (self->mode == UZ_PENDULUM_MODE_OFFSET_ID) {
		out.drive = UZ_PENDULUM_DRIVE_OFFSET_ID;
	} else if (!uz_pendulum_align(self, &out)) {
		out.drive = UZ_PENDULUM_DRIVE_CURRENT;
		switch (self->mode) {
		case UZ_PENDULUM_MODE_SPEED:
			/* motor frame directly */
			out.iq_ref = uz_pendulum_speed_pi_step(&self->speed_pi, self->n_ref_rpm, state->n_motor_rpm);
			iq_cart = UZ_PENDULUM_MOTOR_DIR * out.iq_ref;
			break;
		case UZ_PENDULUM_MODE_AUTO_HOME:
			iq_cart = uz_pendulum_home_step(&self->home, &self->catch_controller, state);
			if (self->home.state == UZ_PENDULUM_HOME_DONE) {
				uz_pendulum_estimation_set_x(&self->estimation, -0.5f * UZ_PENDULUM_STROKE_M);
				self->x_ref = 0.0f;
				self->mode = UZ_PENDULUM_MODE_CATCH;
				uz_pendulum_catch_reset(&self->catch_controller);
			} else if (self->home.state == UZ_PENDULUM_HOME_FAILED) {
				self->mode = UZ_PENDULUM_MODE_IDLE;
			} else {
				/* pushing */
			}
			break;
		case UZ_PENDULUM_MODE_CATCH:
			iq_cart = uz_pendulum_catch_step(&self->catch_controller, state, self->x_ref);
			break;
		case UZ_PENDULUM_MODE_RL:
			iq_cart = uz_pendulum_rl_step(&self->rl, state, &self->catch_controller);
			break;
		default:
			out.drive = UZ_PENDULUM_DRIVE_OFF;
			break;
		}
		/* RL episodes may use PD-Iq-Max (default 6 A); all other commands stay within the catch limit. */
		const bool rl_running = (self->mode == UZ_PENDULUM_MODE_RL) && uz_pendulum_rl_is_running(&self->rl);
		iq_cart = uz_pendulum_clamp(iq_cart, rl_running ? self->rl.iq_max : UZ_PENDULUM_IQ_CATCH_MAX_A);
		if (self->mode != UZ_PENDULUM_MODE_SPEED) {
			out.iq_ref = UZ_PENDULUM_MOTOR_DIR * iq_cart;
		}
		out.id_ref = 0.0f;
	} else {
		/* aligning: outputs set by uz_pendulum_align */
	}
	if ((out.drive == UZ_PENDULUM_DRIVE_CURRENT) || (out.drive == UZ_PENDULUM_DRIVE_OFFSET_ID)) {
		out.theta_el = uz_pendulum_wrap_2pi(uz_pendulum_estimation_theta_el_raw(&self->estimation) - self->offset_boot);
	}
	out.iq_cart = iq_cart;
	uz_pendulum_publish(self, &out);
	return out;
}
