/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PENDULUM_APP_H
#define PENDULUM_APP_H

#include <stdbool.h>
#include <stdint.h>
#include "../globalData.h"
#include "uz_platform_state_machine.h"
#include "../uz/uz_pendulum/uz_pendulum.h"

/* Hardware glue of the pendulum-on-cart bench (feature/pendulum26, applications/pendulum/CONTRACT.md):
 * A1 LTC2311 currents/voltages, D4 encoders, FOC on the D1 inverter, uz_pendulum logic, offset identification. */

/* JavaScope mirrors of the glue (the logic signals are in pendulum_app.signals / pendulum_app.rl.signals). */
struct pendulum_app_signals {
	float isr;           /* 16-bit ISR counter (wraps), incremented every ISR */
	float iq;
	float id;
	float ud;
	float uq;
	float vdc;
	float ia;
	float ib;
	float ic;
	float idc;
	float theta_el;
	float theta_offset;  /* electrical offset (index frame); changes when PD-Mode 1 has finished */
	float offset_id_state; /* 0 idle, 1 align, 2 spin to index, 3 estimate, 4 done, 5 failed */
	float offset_id_progress;
	float calibrated;
};

extern struct uz_pendulum pendulum_app;
extern struct pendulum_app_signals pendulum_app_signals;

/* main.c, after the wizard IP-core init and uz_actor_pt1_replay_init. */
void pendulum_app_init(DS_Data *data);
/* isr.c, every ISR after the platform-state blocks and before the PWM runtime update. */
void pendulum_app_isr(DS_Data *data, platform_state_t state);
/* ipc_ARM.c: send field n (1..32) and My_Button n (1..12). */
void pendulum_app_send_field(uint32_t field, float value);
void pendulum_app_button(uint32_t button);
/* Stop button of the GUI. */
void pendulum_app_stop(void);

#endif // PENDULUM_APP_H
