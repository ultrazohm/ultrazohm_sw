/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PMSM_DDPG_CONFIG_H
#define PMSM_DDPG_CONFIG_H
#include "../../uz_exported_actor.h"

/* Controller contract of the IEMDC DDPG current controller (Branch_iemdc_d1, NN_9_INPUT_1_64):
 * observations, tanh x U_max action, space-vector limitation with the measured current,
 * anti-windup and one-step delay. Its normalization uses the machine below. The policy is
 * algorithm-agnostic: host DDPG and TD3 learners both upload to this actor (NN-Target 3). */

/* Machine: Beckhoff AM8141 (as plant_parameters of examples/pmsm_td3/selection.json). */
#define PMSM_DDPG_MACHINE_NAME "beckhoff_am8141"
#define PMSM_DDPG_RESISTANCE_OHM 0.45f
#define PMSM_DDPG_LD_HENRY 1.75e-03f
#define PMSM_DDPG_LQ_HENRY 1.75e-03f
#define PMSM_DDPG_PSI_PM_VS 0.042f
#define PMSM_DDPG_POLE_PAIRS 4.0f
#define PMSM_DDPG_RATED_CURRENT_A 8.0f
#define PMSM_DDPG_MAX_CURRENT_A 12.0f
#define PMSM_DDPG_RATED_SPEED_RPM 1000.0f
#define PMSM_DDPG_DC_VOLTAGE_V 48.0f
#define PMSM_DDPG_CONTROL_FREQUENCY_HZ 10000.0f

extern const struct uz_exported_actor_config pmsm_ddpg_config;
#endif
