/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
/* dq current controller matching the IEMDC reference (ultrazohm_sw Branch_iemdc_d1,
 * sw/isr.c select_DDPG_1 with NN_9_INPUT_1_64): observations, action scaling, space-vector
 * limitation and anti-windup, normalized for the machine in pmsm_ddpg_config.h (the reference
 * uses 4.2 A and 3000 rpm of its own machine). Weights start at zero and are uploaded at runtime. */
#include "pmsm_ddpg_config.h"
#include <math.h>
#include <stddef.h>

_Static_assert(UZ_EXPORTED_ACTOR_ABI == 1U, "Actor adapter ABI mismatch");

/* Reference constants: U_max = 48 V / sqrt(3), Voltage_Scaling = 1/U_max, speed_weight = 1/n_rated,
 * ts = 1/UZ_PWM_FREQUENCY. The limiter radius is V_dc * max_modulation_index = 48 V / sqrt(3). */
#define PMSM_DDPG_U_MAX_V (PMSM_DDPG_DC_VOLTAGE_V / 1.732050808f)
#define PMSM_DDPG_MAX_MODULATION_INDEX (1.0f / 1.732050808f)

static float layer1_weights[576] = {0.0f};
static float layer1_bias[64] = {0.0f};
static float layer1_output[64];
static float layer2_weights[128] = {0.0f};
static float layer2_bias[2] = {0.0f};
static float layer2_output[2];
static struct uz_nn_layer_config layers[UZ_NN_MAX_LAYER] = {
    {.activation_function=activation_ReLU, .number_of_neurons=64U, .number_of_inputs=9U, .length_of_weights=576U, .length_of_bias=64U, .length_of_output=64U, .weights=layer1_weights, .bias=layer1_bias, .output=layer1_output},
    {.activation_function=activation_tanh, .number_of_neurons=2U, .number_of_inputs=64U, .length_of_weights=128U, .length_of_bias=2U, .length_of_output=2U, .weights=layer2_weights, .bias=layer2_bias, .output=layer2_output},
};
static float observations[9];
static float integral_gain = PMSM_DDPG_INTEGRAL_GAIN_DEFAULT;

/* observation_ip_9n of the reference. Integral times control frequency is the sum of the
 * normalized error as in the reference; integral_gain scales it. The previous limited voltage is the last command the
 * limiter produced (v_dq_limited_Volts_k_old): with one actuator delay step this is queue[0],
 * i.e. the voltage the plant applies during the current interval. */
static void observe(const struct uz_exported_actor_signals *signals, const struct uz_exported_actor_state *state, float *out) {
    const float speed_weight = 1.0f / PMSM_DDPG_RATED_SPEED_RPM;
    const float voltage_scaling = 1.0f / PMSM_DDPG_U_MAX_V;
    out[0] = (signals->reference[0] - signals->current[0]) / PMSM_DDPG_RATED_CURRENT_A;
    out[1] = state->integral[0] * PMSM_DDPG_CONTROL_FREQUENCY_HZ * integral_gain;
    out[2] = (signals->reference[1] - signals->current[1]) / PMSM_DDPG_RATED_CURRENT_A;
    out[3] = state->integral[1] * PMSM_DDPG_CONTROL_FREQUENCY_HZ * integral_gain;
    out[4] = signals->current[0] / PMSM_DDPG_RATED_CURRENT_A;
    out[5] = signals->current[1] / PMSM_DDPG_RATED_CURRENT_A;
    out[6] = signals->speed_rpm * speed_weight;
    out[7] = state->queue[0][0] * voltage_scaling;
    out[8] = state->queue[0][1] * voltage_scaling;
}

/* Forward Euler with this step's normalized error, held while the limiter clamps. The
 * reference adds the previous error at the start of the next ISR unless the previous
 * limitation clamped (ext_clamping); both orders yield the same observed integral. */
static void advance(const struct uz_exported_actor_signals *signals, struct uz_exported_actor_state *state, bool saturated) {
    const float ts = 1.0f / PMSM_DDPG_CONTROL_FREQUENCY_HZ;
    if (!saturated) {
        state->integral[0] += ((signals->reference[0] - signals->current[0]) / PMSM_DDPG_RATED_CURRENT_A) * ts;
        state->integral[1] += ((signals->reference[1] - signals->current[1]) / PMSM_DDPG_RATED_CURRENT_A) * ts;
    }
}

/* tanh output times U_max per axis ("scaling layer of nn"). */
static void map_action(const float *action, float *out) {
    out[0] = action[0] * PMSM_DDPG_U_MAX_V;
    out[1] = action[1] * PMSM_DDPG_U_MAX_V;
}

const struct uz_exported_actor_config pmsm_ddpg_config = {
    .abi=1U, .contract_sha256="iemdc-d1-nn-9-input-1-64-am8141",
    .layers=layers, .layer_count=2U, .observations=observations,
    .input_count=9U, .output_count=2U, .command_count=2U,
    .discrete_actions=NULL,
    .control_frequency_hz=PMSM_DDPG_CONTROL_FREQUENCY_HZ, .delay_steps=1U,
    /* uz_CurrentControl_SpaceVector_Limitation with the measured current (i_dq_actual_Ampere). */
    .limiter=UZ_ACTOR_AXIS_PRIORITY, .limiter_reference_current=false,
    .voltage_limit=PMSM_DDPG_DC_VOLTAGE_V * PMSM_DDPG_MAX_MODULATION_INDEX, .initial_integral={0.0f, 0.0f},
    .observe=observe, .advance=advance, .map_action=map_action
};

void pmsm_ddpg_set_integral_gain(float gain) {
    if ((isfinite(gain) != 0) && (gain >= 0.0f) && (gain <= PMSM_DDPG_INTEGRAL_GAIN_MAX)) {
        integral_gain = gain;
    }
}

float pmsm_ddpg_get_integral_gain(void) {
    return integral_gain;
}
