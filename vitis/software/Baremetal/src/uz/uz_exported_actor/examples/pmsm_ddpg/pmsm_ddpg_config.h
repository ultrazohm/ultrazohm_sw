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

/* Machine: Beckhoff AM8141, values of the motor database
 * (docs/source/software/control/uz_pmsm/available_machines.csv on feature/jax_prototype). */
#define PMSM_DDPG_MACHINE_NAME "beckhoff_am8141"
#define PMSM_DDPG_RESISTANCE_OHM 0.51f
#define PMSM_DDPG_LD_HENRY 1.75e-03f
#define PMSM_DDPG_LQ_HENRY 1.75e-03f
#define PMSM_DDPG_PSI_PM_VS 0.042f
#define PMSM_DDPG_POLE_PAIRS 4.0f
#define PMSM_DDPG_RATED_CURRENT_A 8.0f
#define PMSM_DDPG_MAX_CURRENT_A 12.0f
#define PMSM_DDPG_RATED_SPEED_RPM 1000.0f
#define PMSM_DDPG_DC_VOLTAGE_V 48.0f
#define PMSM_DDPG_CONTROL_FREQUENCY_HZ 10000.0f

/* Gain of the integrated-error observations 1 and 3: observation = gain x sum of the normalized
 * error over the control steps. 1 is the IEMDC reference (plain sum), 1/f_c = 1e-4 the time
 * integral (1 after one second of rated-current error), 0 switches both observations off. */
#define PMSM_DDPG_INTEGRAL_GAIN_DEFAULT 1.0f
#define PMSM_DDPG_INTEGRAL_GAIN_MAX 1.0f

extern const struct uz_exported_actor_config pmsm_ddpg_config;

/**
 * @brief Sets the gain of the integrated-error observations.
 *
 * PMSM_DDPG_INTEGRAL_GAIN_DEFAULT after boot. Values outside of 0 to PMSM_DDPG_INTEGRAL_GAIN_MAX
 * are ignored. The integrator itself does not depend on the gain.
 *
 * @param gain Observation per sum of the normalized error.
 */
void pmsm_ddpg_set_integral_gain(float gain);

/**
 * @brief Returns the gain of the integrated-error observations.
 *
 * @return Observation per sum of the normalized error.
 */
float pmsm_ddpg_get_integral_gain(void);
#endif
