/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_PENDULUM_H
#define UZ_PENDULUM_H

#include <stdbool.h>
#include <stdint.h>
#include "uz_pendulum_params.h"
#include "uz_pendulum_estimation.h"
#include "uz_pendulum_control.h"
#include "uz_pendulum_rl.h"

/* Hardware-independent application logic of the pendulum-on-cart bench (applications/pendulum/CONTRACT.md section 4).
 * sw/pendulum_app.c reads the hardware, calls uz_pendulum_update() every ISR and executes the outputs with FOC/PWM.
 * The electrical encoder offset of the motor is managed here; the flux-based offset identification (PD-Mode 1)
 * runs in the glue because it uses uz_encoder_offset_estimation. */

enum uz_pendulum_mode {
	UZ_PENDULUM_MODE_IDLE = 0,
	UZ_PENDULUM_MODE_OFFSET_ID = 1,
	UZ_PENDULUM_MODE_CHECK_CART = 2,
	UZ_PENDULUM_MODE_CHECK_PENDULUM = 3,
	UZ_PENDULUM_MODE_SPEED = 4,
	UZ_PENDULUM_MODE_AUTO_HOME = 5,
	UZ_PENDULUM_MODE_CATCH = 6,
	UZ_PENDULUM_MODE_RL = 7,
	UZ_PENDULUM_MODE_COUNT
};

/* What the glue has to do with the power stage in this ISR. */
enum uz_pendulum_drive {
	UZ_PENDULUM_DRIVE_OFF = 0,     /* tristate, controllers reset */
	UZ_PENDULUM_DRIVE_CURRENT,     /* FOC with id_ref / iq_ref at the offset-corrected electrical angle */
	UZ_PENDULUM_DRIVE_ALIGN,       /* FOC at theta_el = 0 (open loop) with id_ref: rotor alignment */
	UZ_PENDULUM_DRIVE_OFFSET_ID    /* the glue runs the offset identification (PD-Mode 1) */
};

struct uz_pendulum_inputs {
	struct uz_pendulum_raw raw;
	float i_abc[3];
	float v_dc;
	bool power_on;     /* platform in control state */
};

struct uz_pendulum_outputs {
	enum uz_pendulum_drive drive;
	float id_ref;          /* motor frame [A] */
	float iq_ref;          /* motor frame [A] */
	float iq_cart;         /* cart frame [A] (signals) */
	float theta_el;        /* electrical angle for FOC (offset corrected, or 0 when aligning) */
	enum uz_pendulum_stop_code stop;
};

/* Published to JavaScope. */
struct uz_pendulum_signals {
	float mode;
	float x;
	float x_dot;
	float theta;
	float theta_dot;
	float x_motor;
	float n_motor;
	float iq_ref;
	float x_ref;
	float n_ref;
	float theta_el;
	float theta_offset;     /* electrical offset in the index frame if known, else in the boot frame */
	float index_flags;      /* bit0 motor, bit1 cart, bit2 pendulum index known; bit3 offset valid; bit4 x zeroed */
	float stop;
	float home_state;
	float glitches;
};

struct uz_pendulum {
	struct uz_pendulum_estimation estimation;
	struct uz_pendulum_catch catch_controller;
	struct uz_pendulum_speed_pi speed_pi;
	struct uz_pendulum_home home;
	struct uz_pendulum_rl rl;
	enum uz_pendulum_mode mode;
	float dt;
	float x_ref;
	float n_ref_rpm;
	float home_current;
	/* motor encoder offset */
	float offset_boot;         /* electrical offset in the boot frame */
	bool offset_valid;
	float offset_index_request; /* NAN = none; applied as soon as the motor index is known */
	bool aligning;
	float align_time;
	struct uz_pendulum_signals signals;
};

void uz_pendulum_init(struct uz_pendulum *self, float isr_dt, uz_pendulum_actor_fn actor, uz_pendulum_actor_ready_fn ready,
                      uz_pendulum_actor_reset_fn reset, void *actor_context);
struct uz_pendulum_outputs uz_pendulum_update(struct uz_pendulum *self, const struct uz_pendulum_inputs *in);

/* Commands (send fields / buttons). Return true if applied. */
bool uz_pendulum_set_mode(struct uz_pendulum *self, float mode);
/* PD-Run (edge = one message). 1/2/3 only accepted in PD-Mode 7 with power on (control state); 0 aborts always. */
bool uz_pendulum_request_run(struct uz_pendulum *self, float run, bool power_on);  /* PD-Mode, refused while an episode is busy */
void uz_pendulum_set_x_ref(struct uz_pendulum *self, float x_ref);  /* clamped to +-x_soft */
void uz_pendulum_set_n_ref(struct uz_pendulum *self, float n_ref_rpm);
void uz_pendulum_set_catch_kp_pos(struct uz_pendulum *self, float kp);
void uz_pendulum_set_catch_k_angle(struct uz_pendulum *self, float k);
void uz_pendulum_set_home_current(struct uz_pendulum *self, float iq);
/* Electrical offset in the index frame (persistent): applied when the motor index is known. NAN/0 = keep. */
void uz_pendulum_set_offset_index(struct uz_pendulum *self, float offset);
/* Offset in the boot frame from the identification (glue, PD-Mode 1). */
void uz_pendulum_set_offset_boot(struct uz_pendulum *self, float offset);
bool uz_pendulum_set_x_zero(struct uz_pendulum *self);          /* My_Button_1, only without power or in IDLE/CHECK modes */
bool uz_pendulum_set_theta_hanging(struct uz_pendulum *self);   /* My_Button_2, not while an episode is busy */
float uz_pendulum_offset_index_frame(const struct uz_pendulum *self);

#endif // UZ_PENDULUM_H
