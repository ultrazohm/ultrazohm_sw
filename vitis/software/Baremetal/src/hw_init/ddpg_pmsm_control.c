#include "../include/pmsm_control.h"
#include "../uz/uz_global_configuration.h"

#if (UZ_APP == UZ_APP_DDPG_PMSM)
#include "../IP_Cores/uz_pmsmmodel/uz_pmsmModel.h"
#include "../uz/uz_nn/uz_nn.h"
#include "../uz/uz_matrix/uz_matrix.h"
#include "xparameters.h"
#include "../uz/uz_HAL.h"
#include "../uz/uz_prng/uz_prng.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <math.h>

#include "../uz/uz_ddpg/uz_ddpg_agent.h"

/* -------------------------------------------------------------------------
 * Network weights (exported from training, 5 layers x 16 hidden neurons)
 * ---------------------------------------------------------------------- */
static float ddpg_layer1_weights[PMSM_DDPG_NUMBER_OF_INPUTS * PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer1_weights.csv"
};
static float ddpg_layer1_bias[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer1_bias.csv"
};
static float ddpg_layer1_output[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {0.0f};

static float ddpg_layer2_weights[PMSM_DDPG_NEURONS_HIDDEN_LAYER * PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer2_weights.csv"
};
static float ddpg_layer2_bias[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer2_bias.csv"
};
static float ddpg_layer2_output[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {0.0f};

static float ddpg_layer3_weights[PMSM_DDPG_NEURONS_HIDDEN_LAYER * PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer3_weights.csv"
};
static float ddpg_layer3_bias[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer3_bias.csv"
};
static float ddpg_layer3_output[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {0.0f};

static float ddpg_layer4_weights[PMSM_DDPG_NEURONS_HIDDEN_LAYER * PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer4_weights.csv"
};
static float ddpg_layer4_bias[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {
#include "../../../../../workshop/exported_paras_ddpg/layer4_bias.csv"
};
static float ddpg_layer4_output[PMSM_DDPG_NEURONS_HIDDEN_LAYER] = {0.0f};

static float ddpg_layer5_weights[PMSM_DDPG_NEURONS_HIDDEN_LAYER * PMSM_DDPG_NUMBER_OF_OUTPUTS] = {
#include "../../../../../workshop/exported_paras_ddpg/layer5_weights.csv"
};
static float ddpg_layer5_bias[PMSM_DDPG_NUMBER_OF_OUTPUTS] = {
#include "../../../../../workshop/exported_paras_ddpg/layer5_bias.csv"
};
static float ddpg_layer5_output[PMSM_DDPG_NUMBER_OF_OUTPUTS] = {0.0f};

static struct uz_nn_layer_config ddpg_layers[PMSM_DDPG_NUMBER_OF_LAYERS] = {
    [0] = {.activation_function = activation_leakyReLU,
           .leaky_relu_alpha = 0.3f,
           .number_of_neurons = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .number_of_inputs = PMSM_DDPG_NUMBER_OF_INPUTS,
           .length_of_weights = UZ_MATRIX_SIZE(ddpg_layer1_weights),
           .length_of_bias = UZ_MATRIX_SIZE(ddpg_layer1_bias),
           .length_of_output = UZ_MATRIX_SIZE(ddpg_layer1_output),
           .weights = ddpg_layer1_weights,
           .bias = ddpg_layer1_bias,
           .output = ddpg_layer1_output},
    [1] = {.activation_function = activation_leakyReLU,
           .leaky_relu_alpha = 0.3f,
           .number_of_neurons = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .number_of_inputs = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .length_of_weights = UZ_MATRIX_SIZE(ddpg_layer2_weights),
           .length_of_bias = UZ_MATRIX_SIZE(ddpg_layer2_bias),
           .length_of_output = UZ_MATRIX_SIZE(ddpg_layer2_output),
           .weights = ddpg_layer2_weights,
           .bias = ddpg_layer2_bias,
           .output = ddpg_layer2_output},
    [2] = {.activation_function = activation_leakyReLU,
           .leaky_relu_alpha = 0.3f,
           .number_of_neurons = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .number_of_inputs = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .length_of_weights = UZ_MATRIX_SIZE(ddpg_layer3_weights),
           .length_of_bias = UZ_MATRIX_SIZE(ddpg_layer3_bias),
           .length_of_output = UZ_MATRIX_SIZE(ddpg_layer3_output),
           .weights = ddpg_layer3_weights,
           .bias = ddpg_layer3_bias,
           .output = ddpg_layer3_output},
    [3] = {.activation_function = activation_leakyReLU,
           .leaky_relu_alpha = 0.3f,
           .number_of_neurons = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .number_of_inputs = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .length_of_weights = UZ_MATRIX_SIZE(ddpg_layer4_weights),
           .length_of_bias = UZ_MATRIX_SIZE(ddpg_layer4_bias),
           .length_of_output = UZ_MATRIX_SIZE(ddpg_layer4_output),
           .weights = ddpg_layer4_weights,
           .bias = ddpg_layer4_bias,
           .output = ddpg_layer4_output},
    [4] = {.activation_function = activation_linear,
           .number_of_neurons = PMSM_DDPG_NUMBER_OF_OUTPUTS,
           .number_of_inputs = PMSM_DDPG_NEURONS_HIDDEN_LAYER,
           .length_of_weights = UZ_MATRIX_SIZE(ddpg_layer5_weights),
           .length_of_bias = UZ_MATRIX_SIZE(ddpg_layer5_bias),
           .length_of_output = UZ_MATRIX_SIZE(ddpg_layer5_output),
           .weights = ddpg_layer5_weights,
           .bias = ddpg_layer5_bias,
           .output = ddpg_layer5_output},
};

/* PMSM model parameters (reuse deskbench machine) */
static const struct uz_pmsmModel_config_t pmsm_model_config = {
    .base_address = XPAR_UZ_USER_UZ_PMSM_MODEL_0_BASEADDR,
    .ip_core_frequency_Hz = 100000000U,
    .polepairs = 4.0f,
    .r_1 = 0.51f,
    .L_d = 0.002f,
    .L_q = 0.002f,
    .psi_pm = 0.042f,
    .friction_coefficient = 0.001f,
    .coulomb_friction_constant = 0.0f,
    .inertia = 0.000108f,
    .simulate_mechanical_system = false,
};

/* Observation vector layout (9 dims) */
#define PMSM_OBS_I_D_IDX 0U
#define PMSM_OBS_I_Q_IDX 1U
#define PMSM_OBS_I_S_IDX 2U
#define PMSM_OBS_U_D_PREV_IDX 3U
#define PMSM_OBS_U_Q_PREV_IDX 4U
#define PMSM_OBS_OMEGA_IDX 5U
#define PMSM_OBS_U_DC_IDX 6U
#define PMSM_OBS_I_D_REF_IDX 7U
#define PMSM_OBS_I_Q_REF_IDX 8U

static uz_prng_t *pmsm_ref_rng = NULL;
static uz_prng_t *pmsm_ref_value_rng = NULL;

static void apply_weight_update(DS_Data *data)
{
    if (data->rasv.RL_allow_update)
    {
        if (data->rasv.RL_param_idx >= ddpg_layers[data->rasv.RL_layer_idx].length_of_bias)
        {
            ddpg_layers[data->rasv.RL_layer_idx].weights[data->rasv.RL_param_idx - ddpg_layers[data->rasv.RL_layer_idx].length_of_bias] = data->rasv.RL_param_value;
        }
        else
        {
            ddpg_layers[data->rasv.RL_layer_idx].bias[data->rasv.RL_param_idx] = data->rasv.RL_param_value;
        }
    }
}

void pmsm_control_init(DS_Data *data)
{
    uz_assert_not_zero_uint32(XPAR_UZ_USER_UZ_PMSM_MODEL_0_BASEADDR);
    data->objects.ddpg_agent = NULL;
    data->objects.deskbench_dut_pmsm_model = NULL;

    struct uz_ddpg_agent_config ddpg_config = {
        .layers = ddpg_layers,
        .number_of_layers = PMSM_DDPG_NUMBER_OF_LAYERS,
        .number_of_inputs = PMSM_DDPG_NUMBER_OF_INPUTS,
        .number_of_outputs = PMSM_DDPG_NUMBER_OF_OUTPUTS,
        .input_data = data->av.RL_obs,
        .action_min = PMSM_CONTROL_ACTION_MIN,
        .action_max = PMSM_CONTROL_ACTION_MAX,
    };
    data->objects.ddpg_agent = uz_ddpg_agent_init(ddpg_config);

    data->objects.deskbench_dut_pmsm_model = uz_pmsmModel_init(pmsm_model_config);
    uz_pmsmModel_reset(data->objects.deskbench_dut_pmsm_model);

    data->av.RL_reward = 0.0f;
    data->av.RL_done_flag = false;
    data->av.RL_i_d_ref = PMSM_CONTROL_INITIAL_I_D_REF_A;
    data->av.RL_i_q_ref = PMSM_CONTROL_INITIAL_I_Q_REF_A;
    for (uint32_t i = 0U; i < PMSM_DDPG_NUMBER_OF_INPUTS; i++)
    {
        data->av.RL_obs[i] = 0.0f;
    }
    for (uint32_t i = 0U; i < PMSM_DDPG_NUMBER_OF_OUTPUTS; i++)
    {
        data->av.RL_act[i] = 0.0f;
    }
}

void pmsm_control_step(DS_Data *data)
{
    uz_assert_not_NULL(data->objects.deskbench_dut_pmsm_model);
    uz_assert_not_NULL(data->objects.ddpg_agent);

    /* Read model outputs */
    uz_pmsmModel_trigger_output_strobe(data->objects.deskbench_dut_pmsm_model);
    struct uz_pmsmModel_outputs_t outputs = uz_pmsmModel_get_outputs(data->objects.deskbench_dut_pmsm_model);

    /* Randomize current reference during learning */
    if (data->rasv.RL_activate_learning > 0.0f)
    {
        if (pmsm_ref_rng == NULL)
        {
            pmsm_ref_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 0U);
        }
        if (pmsm_ref_value_rng == NULL)
        {
            pmsm_ref_value_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 1U);
        }
        if (uz_prng_get_uniform_float_min_to_max(pmsm_ref_rng, 0.0f, 1.0f) <= PMSM_CONTROL_REFERENCE_RANDOMIZE_PROBABILITY)
        {
            data->av.RL_i_d_ref = uz_prng_get_uniform_float_min_to_max(pmsm_ref_value_rng, PMSM_CONTROL_REFERENCE_MIN_A, PMSM_CONTROL_REFERENCE_MAX_A);
        }
    }

    /* Apply any pending weight update from the host */
    apply_weight_update(data);

    /* Build observation vector:
     * [i_d, i_q, i_s, u_d_prev, u_q_prev, omega, u_dc, i_d_ref, i_q_ref] */
    data->av.RL_obs[PMSM_OBS_I_D_IDX] = outputs.i_d_A;
    data->av.RL_obs[PMSM_OBS_I_Q_IDX] = outputs.i_q_A;
    data->av.RL_obs[PMSM_OBS_I_S_IDX] = sqrtf(outputs.i_d_A * outputs.i_d_A + outputs.i_q_A * outputs.i_q_A);
    data->av.RL_obs[PMSM_OBS_U_D_PREV_IDX] = data->av.RL_act[0];
    data->av.RL_obs[PMSM_OBS_U_Q_PREV_IDX] = data->av.RL_act[1];
    data->av.RL_obs[PMSM_OBS_OMEGA_IDX] = outputs.omega_mech_1_s;
    data->av.RL_obs[PMSM_OBS_U_DC_IDX] = UZ_DESKBENCH_DUT_PMSM_MODEL_V_DC;
    data->av.RL_obs[PMSM_OBS_I_D_REF_IDX] = data->av.RL_i_d_ref;
    data->av.RL_obs[PMSM_OBS_I_Q_REF_IDX] = data->av.RL_i_q_ref;

    /* Run the actor: normalized u_dq in [-1, 1] */
    uz_ddpg_agent_step(data->objects.ddpg_agent, data->av.RL_obs, data->av.RL_act);

    /* Scale normalized action to voltage: u_dq = action * (u_dc / 2) */
    const float u_scale = UZ_DESKBENCH_DUT_PMSM_MODEL_V_DC / 2.0f;
    struct uz_pmsmModel_inputs_t model_inputs = {
        .v_d_V = data->av.RL_act[0] * u_scale,
        .v_q_V = data->av.RL_act[1] * u_scale,
        .omega_mech_1_s = outputs.omega_mech_1_s,
        .load_torque = 0.0f,
    };
    uz_pmsmModel_set_inputs(data->objects.deskbench_dut_pmsm_model, model_inputs);
    uz_pmsmModel_trigger_input_strobe(data->objects.deskbench_dut_pmsm_model);

    /* Reward placeholder: filled in later */
    data->av.RL_reward = 0.0f;
    data->av.RL_done_flag = false;
}

void pmsm_control_stop(DS_Data *data)
{
    uz_assert_not_NULL(data->objects.deskbench_dut_pmsm_model);
    for (uint32_t i = 0U; i < PMSM_DDPG_NUMBER_OF_OUTPUTS; i++)
    {
        data->av.RL_act[i] = 0.0f;
    }
    struct uz_pmsmModel_inputs_t zero_inputs = {0.0f, 0.0f, 0.0f, 0.0f};
    uz_pmsmModel_set_inputs(data->objects.deskbench_dut_pmsm_model, zero_inputs);
    uz_pmsmModel_trigger_input_strobe(data->objects.deskbench_dut_pmsm_model);
    uz_pmsmModel_reset(data->objects.deskbench_dut_pmsm_model);
}

#endif
