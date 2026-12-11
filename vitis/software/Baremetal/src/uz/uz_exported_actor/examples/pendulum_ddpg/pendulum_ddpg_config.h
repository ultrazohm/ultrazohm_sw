/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PENDULUM_DDPG_CONFIG_H
#define PENDULUM_DDPG_CONFIG_H
#include "../../uz_exported_actor.h"

/* Actor of the pendulum swing-up (feature/pendulum26, applications/pendulum/CONTRACT.md):
 * 6 observations [sin theta, cos theta, x/0.35, x_dot/3, theta_dot/15, a_prev] -> 64 ReLU -> 64 ReLU -> 1 tanh.
 * The action a in [-1, 1] is scaled to iq_cart = a * PD-Iq-Max by uz_pendulum_rl (map_action is the identity).
 * Weights are zero at boot and uploaded at runtime: block transfer target 4 or NN-Target 4 (send fields).
 * Parameter order (host export.block_payload): per layer the weights [in, out] row-major (uz_nn order), then the biases. */
#define PENDULUM_DDPG_INPUTS 6U
#define PENDULUM_DDPG_HIDDEN 64U
#define PENDULUM_DDPG_OUTPUTS 1U
#define PENDULUM_DDPG_CONTROL_FREQUENCY_HZ 100.0f
#define PENDULUM_DDPG_PARAMETER_COUNT ((6U * 64U) + 64U + (64U * 64U) + 64U + 64U + 1U) /* 4673 */

extern const struct uz_exported_actor_config pendulum_ddpg_config;

/** @brief Observation used by the next uz_exported_actor_sample (the observe callback copies it). */
void pendulum_ddpg_set_observation(const float observation[PENDULUM_DDPG_INPUTS]);

#endif
