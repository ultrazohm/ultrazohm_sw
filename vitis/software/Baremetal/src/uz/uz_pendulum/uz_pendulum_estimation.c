/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_pendulum_estimation.h"
#include "uz_pendulum_params.h"
#include <math.h>
#include <string.h>

#define UZ_PENDULUM_PI 3.14159265358979f
#define UZ_PENDULUM_TWO_PI 6.28318530717959f

float uz_pendulum_wrap_2pi(float angle) {
	float wrapped = fmodf(angle, UZ_PENDULUM_TWO_PI);
	if (wrapped < 0.0f) {
		wrapped += UZ_PENDULUM_TWO_PI;
	}
	if (wrapped >= UZ_PENDULUM_TWO_PI) {
		wrapped = 0.0f;
	}
	return wrapped;
}

float uz_pendulum_wrap_pi(float angle) {
	float wrapped = fmodf(angle + UZ_PENDULUM_PI, UZ_PENDULUM_TWO_PI);
	if (wrapped <= 0.0f) {
		wrapped += UZ_PENDULUM_TWO_PI;
	}
	return wrapped - UZ_PENDULUM_PI; /* (-pi, pi] */
}

void uz_pendulum_counter_init(struct uz_pendulum_counter *self, uint32_t range, uint32_t glitch_threshold) {
	memset(self, 0, sizeof(*self));
	self->range = range;
	self->glitch_threshold = glitch_threshold;
}

/* Delta of a modulo-range counter wrapped to (-range/2, range/2]. */
static int32_t uz_pendulum_counter_delta(const struct uz_pendulum_counter *self, uint32_t count) {
	const int64_t range = (int64_t)self->range;
	int64_t delta = ((int64_t)count - (int64_t)self->last) % range;
	if (delta > (range / 2)) {
		delta -= range;
	} else if (delta <= -(range / 2)) {
		delta += range;
	}
	return (int32_t)delta;
}

void uz_pendulum_counter_update(struct uz_pendulum_counter *self, uint32_t count, bool index_found) {
	const uint32_t wrapped_count = count % self->range;
	if (!self->initialized) {
		self->initialized = true;
		self->last = wrapped_count;
		self->last_index = index_found;
		self->accumulated = 0;
		if (index_found) {
			/* Index already found before the first sample: the counter is referenced to the index. */
			self->index_known = true;
			self->at_index = -(int64_t)wrapped_count;
		}
		return;
	}
	if (index_found && !self->last_index) {
		/* The IP core reset its counter at the index pulse during this ISR: the delta is not a motion.
		 * The motion within one ISR is negligible, so the current count is the distance from the index. */
		self->index_known = true;
		self->at_index = self->accumulated - (int64_t)wrapped_count;
	} else {
		const int32_t delta = uz_pendulum_counter_delta(self, wrapped_count);
		const uint32_t magnitude = (uint32_t)((delta < 0) ? -delta : delta);
		if (magnitude > self->glitch_threshold) {
			self->glitches++;
		} else {
			self->accumulated += delta;
		}
	}
	self->last = wrapped_count;
	self->last_index = index_found;
}

void uz_pendulum_diff_init(struct uz_pendulum_diff *self, uint32_t window, float dt, float cutoff_hz) {
	memset(self, 0, sizeof(*self));
	if (window < 1U) {
		window = 1U;
	}
	if (window >= UZ_PENDULUM_DIFF_MAX_WINDOW) {
		window = UZ_PENDULUM_DIFF_MAX_WINDOW - 1U;
	}
	self->window = window;
	self->dt = dt;
	/* Discrete first-order low pass: y += alpha (u - y), alpha = 1 - exp(-2 pi fc dt) */
	self->alpha = 1.0f - expf(-UZ_PENDULUM_TWO_PI * cutoff_hz * dt);
}

void uz_pendulum_diff_reset(struct uz_pendulum_diff *self, float position) {
	for (uint32_t i = 0U; i < UZ_PENDULUM_DIFF_MAX_WINDOW; i++) {
		self->history[i] = position;
	}
	self->head = 0U;
	self->filled = self->window;
	self->value = 0.0f;
}

float uz_pendulum_diff_update(struct uz_pendulum_diff *self, float position) {
	if (self->filled == 0U) {
		uz_pendulum_diff_reset(self, position);
	}
	/* history[head] holds the sample from `window` ISRs ago */
	const float old = self->history[self->head];
	self->history[self->head] = position;
	self->head = (self->head + 1U) % self->window;
	const float raw = (position - old) / ((float)self->window * self->dt);
	self->value += self->alpha * (raw - self->value);
	return self->value;
}

void uz_pendulum_estimation_init(struct uz_pendulum_estimation *self, float isr_dt) {
	memset(self, 0, sizeof(*self));
	uz_pendulum_counter_init(&self->motor, (uint32_t)UZ_PENDULUM_MOTOR_COUNTS_PER_REV, UZ_PENDULUM_MOTOR_GLITCH_COUNTS);
	uz_pendulum_counter_init(&self->cart, (uint32_t)UZ_PENDULUM_CART_COUNTS_PER_PERIOD, UZ_PENDULUM_CART_GLITCH_COUNTS);
	uz_pendulum_counter_init(&self->pendulum, (uint32_t)UZ_PENDULUM_PENDULUM_COUNTS_PER_REV, UZ_PENDULUM_PENDULUM_GLITCH_COUNTS);
	uz_pendulum_diff_init(&self->x_diff, UZ_PENDULUM_SPEED_WINDOW, isr_dt, UZ_PENDULUM_SPEED_LP_HZ);
	uz_pendulum_diff_init(&self->theta_diff, UZ_PENDULUM_SPEED_WINDOW, isr_dt, UZ_PENDULUM_SPEED_LP_HZ);
	uz_pendulum_diff_init(&self->motor_diff, UZ_PENDULUM_MOTOR_SPEED_WINDOW, isr_dt, UZ_PENDULUM_MOTOR_SPEED_LP_HZ);
	self->state.theta = UZ_PENDULUM_PI;
}

static float uz_pendulum_cart_raw(const struct uz_pendulum_estimation *self) {
	return UZ_PENDULUM_CART_ENCODER_DIR * (float)self->cart.accumulated * (UZ_PENDULUM_CART_PERIOD_M / UZ_PENDULUM_CART_COUNTS_PER_PERIOD);
}

static float uz_pendulum_motor_mech(const struct uz_pendulum_estimation *self) {
	return (float)self->motor.accumulated * (UZ_PENDULUM_TWO_PI / UZ_PENDULUM_MOTOR_COUNTS_PER_REV);
}

static float uz_pendulum_motor_x_raw(const struct uz_pendulum_estimation *self) {
	return UZ_PENDULUM_MOTOR_DIR * uz_pendulum_motor_mech(self) * (UZ_PENDULUM_FEED_M_PER_REV / UZ_PENDULUM_TWO_PI);
}

static float uz_pendulum_theta_raw(const struct uz_pendulum_estimation *self) {
	return UZ_PENDULUM_THETA_DIR * (float)self->pendulum.accumulated * (UZ_PENDULUM_TWO_PI / UZ_PENDULUM_PENDULUM_COUNTS_PER_REV);
}

void uz_pendulum_estimation_update(struct uz_pendulum_estimation *self, const struct uz_pendulum_raw *raw) {
	const bool first = !self->cart.initialized;
	uz_pendulum_counter_update(&self->motor, raw->motor_count, raw->motor_index);
	uz_pendulum_counter_update(&self->cart, raw->cart_count, raw->cart_index);
	uz_pendulum_counter_update(&self->pendulum, raw->pendulum_count, raw->pendulum_index);
	if (first) {
		/* Power-up position: x = 0 and pendulum hanging, until set explicitly. */
		self->x_offset = uz_pendulum_cart_raw(self);
		self->x_motor_offset = uz_pendulum_motor_x_raw(self);
		self->theta_zero = uz_pendulum_theta_raw(self);
	}
	struct uz_pendulum_state *s = &self->state;
	s->x = uz_pendulum_cart_raw(self) - self->x_offset;
	s->x_motor = uz_pendulum_motor_x_raw(self) - self->x_motor_offset;
	const float theta_continuous = uz_pendulum_theta_raw(self) - self->theta_zero + UZ_PENDULUM_PI;
	s->theta = uz_pendulum_wrap_pi(theta_continuous);
	s->theta_mech_motor = uz_pendulum_motor_mech(self);
	/* Differentiate continuous signals (no wrap discontinuity in theta_continuous). */
	s->x_dot = uz_pendulum_diff_update(&self->x_diff, s->x);
	s->theta_dot = uz_pendulum_diff_update(&self->theta_diff, theta_continuous);
	s->x_motor_dot = uz_pendulum_diff_update(&self->motor_diff, s->x_motor);
	s->n_motor_rpm = UZ_PENDULUM_MOTOR_DIR * s->x_motor_dot * (60.0f / UZ_PENDULUM_FEED_M_PER_REV);
}

void uz_pendulum_estimation_set_x(struct uz_pendulum_estimation *self, float value) {
	/* Shift the offsets so that x = value now; the speed estimates are not disturbed. */
	const float x_old = self->state.x;
	self->x_offset = uz_pendulum_cart_raw(self) - value;
	self->x_motor_offset = uz_pendulum_motor_x_raw(self) - value;
	self->state.x = value;
	self->state.x_motor = value;
	for (uint32_t i = 0U; i < UZ_PENDULUM_DIFF_MAX_WINDOW; i++) {
		self->x_diff.history[i] += value - x_old;
	}
	uz_pendulum_diff_reset(&self->motor_diff, value);
	self->zeroed = true;
}

void uz_pendulum_estimation_set_theta_hanging(struct uz_pendulum_estimation *self) {
	const float theta_old_continuous = uz_pendulum_theta_raw(self) - self->theta_zero + UZ_PENDULUM_PI;
	self->theta_zero = uz_pendulum_theta_raw(self);
	const float shift = UZ_PENDULUM_PI - theta_old_continuous;
	for (uint32_t i = 0U; i < UZ_PENDULUM_DIFF_MAX_WINDOW; i++) {
		self->theta_diff.history[i] += shift;
	}
	self->state.theta = UZ_PENDULUM_PI;
	self->theta_zeroed = true;
}

float uz_pendulum_estimation_plausibility_error(const struct uz_pendulum_estimation *self) {
	return fabsf(self->state.x - self->state.x_motor);
}

/* Electrical angle of a count, exact for any number of turns (modulo one revolution first). */
static float uz_pendulum_motor_count_to_el(int64_t count) {
	const int64_t per_rev = (int64_t)UZ_PENDULUM_MOTOR_COUNTS_PER_REV;
	int64_t in_rev = count % per_rev;
	if (in_rev < 0) {
		in_rev += per_rev;
	}
	const float mech = (float)in_rev * (UZ_PENDULUM_TWO_PI / UZ_PENDULUM_MOTOR_COUNTS_PER_REV);
	return uz_pendulum_wrap_2pi(UZ_PENDULUM_MOTOR_ELEC_DIR * UZ_PENDULUM_POLE_PAIRS * mech);
}

float uz_pendulum_estimation_theta_el_raw(const struct uz_pendulum_estimation *self) {
	return uz_pendulum_motor_count_to_el(self->motor.accumulated);
}

bool uz_pendulum_estimation_motor_index_known(const struct uz_pendulum_estimation *self) {
	return self->motor.index_known;
}

float uz_pendulum_estimation_motor_index_shift_el(const struct uz_pendulum_estimation *self) {
	return uz_pendulum_motor_count_to_el(self->motor.at_index);
}
