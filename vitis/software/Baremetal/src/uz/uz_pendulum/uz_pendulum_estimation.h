/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_PENDULUM_ESTIMATION_H
#define UZ_PENDULUM_ESTIMATION_H

#include <stdbool.h>
#include <stdint.h>

/* Hardware-independent state estimation of the pendulum-on-cart bench (feature/pendulum26).
 *
 * Inputs are the raw `position` counters of the three Incremental_Encoder_v26 channels on D4
 * (ch1 motor, ch2 cart linear encoder, ch3 pendulum) and their `index_found` flags.
 *
 * Every counter is integrated from its wrapped per-ISR delta (uz_pendulum_counter). This makes the estimate
 * continuous across the natural modulo wrap of the IP core counter and across the reset of the counter at the
 * first index pulse (rising edge of index_found), which the IP core performs once per channel. Deltas that are
 * physically impossible within one ISR (glitch_threshold) are discarded and counted.
 */

struct uz_pendulum_counter {
	uint32_t range;            /* counter modulus (counts per period / revolution as configured in the IP core) */
	uint32_t glitch_threshold; /* |delta| per ISR above this is discarded */
	uint32_t last;
	bool last_index;
	bool initialized;
	int64_t accumulated;       /* continuous count since init */
	int64_t at_index;          /* accumulated count that corresponds to IP count 0 after the first index */
	bool index_known;
	uint32_t glitches;
};

void uz_pendulum_counter_init(struct uz_pendulum_counter *self, uint32_t range, uint32_t glitch_threshold);
void uz_pendulum_counter_update(struct uz_pendulum_counter *self, uint32_t count, bool index_found);

/* Finite difference over a fixed window followed by a first-order low pass. */
#define UZ_PENDULUM_DIFF_MAX_WINDOW 64U
struct uz_pendulum_diff {
	float history[UZ_PENDULUM_DIFF_MAX_WINDOW];
	uint32_t window;
	uint32_t head;
	uint32_t filled;
	float alpha;  /* low-pass coefficient */
	float dt;
	float value;
};
void uz_pendulum_diff_init(struct uz_pendulum_diff *self, uint32_t window, float dt, float cutoff_hz);
float uz_pendulum_diff_update(struct uz_pendulum_diff *self, float position);
void uz_pendulum_diff_reset(struct uz_pendulum_diff *self, float position);

struct uz_pendulum_raw {
	uint32_t motor_count;
	uint32_t cart_count;
	uint32_t pendulum_count;
	bool motor_index;
	bool cart_index;
	bool pendulum_index;
};

struct uz_pendulum_state {
	float x;            /* m, linear encoder, zeroed */
	float x_dot;        /* m/s */
	float theta;        /* rad, 0 upright, pi hanging, (-pi, pi] */
	float theta_dot;    /* rad/s */
	float x_motor;      /* m, from the motor encoder (feed per revolution), zeroed together with x */
	float x_motor_dot;  /* m/s */
	float n_motor_rpm;  /* motor speed */
	float theta_mech_motor; /* rad, continuous motor angle (multi-turn) in the motor counter frame */
};

struct uz_pendulum_estimation {
	struct uz_pendulum_counter motor;
	struct uz_pendulum_counter cart;
	struct uz_pendulum_counter pendulum;
	struct uz_pendulum_diff x_diff;
	struct uz_pendulum_diff theta_diff;
	struct uz_pendulum_diff motor_diff;
	float x_offset;
	float x_motor_offset;
	float theta_zero;      /* raw angle that corresponds to theta = pi (hanging) */
	bool zeroed;           /* x zero set by button or auto-home */
	bool theta_zeroed;
	struct uz_pendulum_state state;
};

void uz_pendulum_estimation_init(struct uz_pendulum_estimation *self, float isr_dt);
/* Call every ISR. The first call defines x = 0 and theta = pi (hanging) until set explicitly. */
void uz_pendulum_estimation_update(struct uz_pendulum_estimation *self, const struct uz_pendulum_raw *raw);
/* x := value at the current position (manual zero: value = 0, auto-home: value = -stroke/2). x_motor follows. */
void uz_pendulum_estimation_set_x(struct uz_pendulum_estimation *self, float value);
/* Current pendulum position is "hanging" (theta = pi). */
void uz_pendulum_estimation_set_theta_hanging(struct uz_pendulum_estimation *self);
/* |x - x_motor| */
float uz_pendulum_estimation_plausibility_error(const struct uz_pendulum_estimation *self);

/* Motor angle for FOC: raw electrical angle (not offset corrected) in the boot frame (frame of the first sample),
 * wrapped to [0, 2pi). It stays continuous when the motor index is found. Offsets that refer to the index (persistent
 * across power cycles, e.g. the result of uz_encoder_offset_estimation) convert with the shift below. */
float uz_pendulum_estimation_theta_el_raw(const struct uz_pendulum_estimation *self);
bool uz_pendulum_estimation_motor_index_known(const struct uz_pendulum_estimation *self);
/* Electrical angle in the boot frame that corresponds to 0 in the index frame (valid when the index is known).
 * offset_index_frame = offset_boot_frame - shift. */
float uz_pendulum_estimation_motor_index_shift_el(const struct uz_pendulum_estimation *self);

/* Wrap helpers */
float uz_pendulum_wrap_pi(float angle);     /* (-pi, pi] */
float uz_pendulum_wrap_2pi(float angle);    /* [0, 2pi) */

#endif // UZ_PENDULUM_ESTIMATION_H
