/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_PENDULUM_CONTROL_H
#define UZ_PENDULUM_CONTROL_H

#include <stdbool.h>
#include <stdint.h>
#include "uz_pendulum_estimation.h"

/* Observation of the agent (applications/pendulum/CONTRACT.md section 1), identical to pendulum.obs.observe():
 * [sin theta, cos theta, x/0.35, x_dot/3, theta_dot/15, a_prev] */
void uz_pendulum_observe(const struct uz_pendulum_state *state, float a_prev, float obs[6]);

/* All commands of this module are in the cart frame: positive iq_cart accelerates the cart to +x. */

/* Catch controller (non-RL, PD-Mode 6 and the reset phase of the RL sequencer):
 *   v_ref = sat(kp_pos * (x_ref - x), v_max) + k_angle * sin(theta)      (pendulum damping, hanging)
 *   iq    = sat(kp_v * (v_ref - x_dot) + ki_v * int(v_ref - x_dot), iq_max)   (anti-windup by clamping)
 * Derivation of the damping sign: hanging pendulum, alpha = pi - theta, alpha'' = -(g/l) sin(alpha) - (x''/l) cos(alpha);
 * x'' = k alpha' (cart velocity ~ k alpha = k sin(theta)) adds the damping term -(k/l) alpha'. */
struct uz_pendulum_catch_config {
	float kp_pos;   /* (m/s)/m */
	float v_max;    /* m/s */
	float k_angle;  /* m/s per unit sin(theta) */
	float kp_v;     /* A/(m/s) */
	float ki_v;     /* A/m */
	float iq_max;   /* A */
};
struct uz_pendulum_catch {
	struct uz_pendulum_catch_config config;
	float integral;
	float v_ref;
	float dt;
};
void uz_pendulum_catch_init(struct uz_pendulum_catch *self, struct uz_pendulum_catch_config config, float dt);
void uz_pendulum_catch_reset(struct uz_pendulum_catch *self);
/* Velocity loop only (used by catch and auto-home). */
float uz_pendulum_velocity_step(struct uz_pendulum_catch *self, float v_ref, float x_dot, float iq_max);
float uz_pendulum_catch_step(struct uz_pendulum_catch *self, const struct uz_pendulum_state *state, float x_ref);

/* Motor speed PI for the speed bring-up mode (PD-Mode 4); output iq_motor [A]. */
struct uz_pendulum_speed_pi {
	float kp;      /* A per rad/s */
	float ki;      /* A per rad */
	float iq_max;
	float integral;
	float dt;
};
void uz_pendulum_speed_pi_init(struct uz_pendulum_speed_pi *self, float kp, float ki, float iq_max, float dt);
float uz_pendulum_speed_pi_step(struct uz_pendulum_speed_pi *self, float n_ref_rpm, float n_rpm);

/* Auto-home: push towards -x at a low speed with |iq| <= home current until the end stop stalls the cart. */
enum uz_pendulum_home_state {
	UZ_PENDULUM_HOME_IDLE = 0,
	UZ_PENDULUM_HOME_PUSH,
	UZ_PENDULUM_HOME_DONE,
	UZ_PENDULUM_HOME_FAILED
};
struct uz_pendulum_home {
	enum uz_pendulum_home_state state;
	float time;
	float stall_time;
	float dt;
	float iq_limit;
};
void uz_pendulum_home_start(struct uz_pendulum_home *self, float dt, float iq_limit);
/* Returns iq_cart; on DONE the caller sets x = -stroke/2 (uz_pendulum_estimation_set_x). */
float uz_pendulum_home_step(struct uz_pendulum_home *self, struct uz_pendulum_catch *velocity_loop, const struct uz_pendulum_state *state);

/* Safety (contract section 4). Returns 0 if fine, otherwise a stop code. */
enum uz_pendulum_stop_code {
	UZ_PENDULUM_STOP_NONE = 0,
	UZ_PENDULUM_STOP_X_HARD = 1,
	UZ_PENDULUM_STOP_OVERCURRENT = 2,
	UZ_PENDULUM_STOP_OVERVOLTAGE = 3,
	UZ_PENDULUM_STOP_PLAUSIBILITY = 4
};
struct uz_pendulum_safety_inputs {
	float x;
	float plausibility_error; /* |x - x_motor| */
	float i_abc[3];
	float v_dc;
	bool power_on;
	bool position_limits_active; /* false during auto-home (x not referenced yet) */
};
enum uz_pendulum_stop_code uz_pendulum_safety_check(const struct uz_pendulum_safety_inputs *in);

#endif // UZ_PENDULUM_CONTROL_H
