/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
/* Hand-written configuration (same layout as the generated examples), zero-initialized parameters for runtime upload. */
#include "pendulum_ddpg_config.h"
#include <stddef.h>

_Static_assert(UZ_EXPORTED_ACTOR_ABI == 1U, "Actor adapter ABI mismatch");
static float layer1_weights[PENDULUM_DDPG_INPUTS * PENDULUM_DDPG_HIDDEN] = {0.0f};
static float layer1_bias[PENDULUM_DDPG_HIDDEN] = {0.0f};
static float layer1_output[PENDULUM_DDPG_HIDDEN];
static float layer2_weights[PENDULUM_DDPG_HIDDEN * PENDULUM_DDPG_HIDDEN] = {0.0f};
static float layer2_bias[PENDULUM_DDPG_HIDDEN] = {0.0f};
static float layer2_output[PENDULUM_DDPG_HIDDEN];
static float layer3_weights[PENDULUM_DDPG_HIDDEN * PENDULUM_DDPG_OUTPUTS] = {0.0f};
static float layer3_bias[PENDULUM_DDPG_OUTPUTS] = {0.0f};
static float layer3_output[PENDULUM_DDPG_OUTPUTS];
static struct uz_nn_layer_config layers[UZ_NN_MAX_LAYER] = {
    {.activation_function=activation_ReLU, .number_of_neurons=64U, .number_of_inputs=6U, .length_of_weights=384U, .length_of_bias=64U, .length_of_output=64U, .weights=layer1_weights, .bias=layer1_bias, .output=layer1_output},
    {.activation_function=activation_ReLU, .number_of_neurons=64U, .number_of_inputs=64U, .length_of_weights=4096U, .length_of_bias=64U, .length_of_output=64U, .weights=layer2_weights, .bias=layer2_bias, .output=layer2_output},
    {.activation_function=activation_tanh, .number_of_neurons=1U, .number_of_inputs=64U, .length_of_weights=64U, .length_of_bias=1U, .length_of_output=1U, .weights=layer3_weights, .bias=layer3_bias, .output=layer3_output},
};
static float observations[PENDULUM_DDPG_INPUTS];
static float pending_observation[PENDULUM_DDPG_INPUTS];

void pendulum_ddpg_set_observation(const float observation[PENDULUM_DDPG_INPUTS]) {
    for (uint32_t i = 0U; i < PENDULUM_DDPG_INPUTS; i++) {
        pending_observation[i] = observation[i];
    }
}

static void observe(const struct uz_exported_actor_signals *signals, const struct uz_exported_actor_state *state, float *out) {
    (void)signals; (void)state;
    for (uint32_t i = 0U; i < PENDULUM_DDPG_INPUTS; i++) {
        out[i] = pending_observation[i];
    }
}
static void advance(const struct uz_exported_actor_signals *signals, struct uz_exported_actor_state *state, bool saturated) {
    (void)signals; (void)state; (void)saturated;
}
static void map_action(const float *action, float *out) {
    out[0] = action[0];
}
const struct uz_exported_actor_config pendulum_ddpg_config = {
    .abi=1U, .contract_sha256="pendulum26-6-64-64-1",
    .layers=layers, .layer_count=3U, .observations=observations,
    .input_count=PENDULUM_DDPG_INPUTS, .output_count=PENDULUM_DDPG_OUTPUTS, .command_count=1U,
    .discrete_actions=NULL,
    .control_frequency_hz=PENDULUM_DDPG_CONTROL_FREQUENCY_HZ, .delay_steps=0U,
    .limiter=UZ_ACTOR_NO_LIMITER, .limiter_reference_current=false,
    .voltage_limit=0.0f, .initial_integral={0.0f, 0.0f},
    .observe=observe, .advance=advance, .map_action=map_action
};
