#include "../include/pmsm_control.h"
#include "../uz/uz_global_configuration.h"

#if (UZ_APP == UZ_APP_DDPG_PMSM)
#include "../uz/uz_pmsm_swmodel/uz_pmsm_swmodel.h"
#include "../uz/uz_nn/uz_nn.h"
#include "../uz/uz_matrix/uz_matrix.h"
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
static const struct uz_pmsm_swmodel_config_t pmsm_model_config = {
    .sample_time = 1.0f / UZ_PWM_FREQUENCY,
    .pmsm_parameters = {
        .R_ph_Ohm = 0.208f,
        .Ld_Henry = 0.00144f,
        .Lq_Henry = 0.00144f,
        .Psi_PM_Vs = 0.112f,
        .polePairs = 4.0f,
        .J_kg_m_squared = 0.000108f,
        .I_max_Ampere = 16.0f},
};

/* Last model outputs, kept so the observation can be built before the next
 * integration step (the swmodel returns outputs at k=1 for inputs at k=0). */
static struct uz_pmsm_swmodel_outputs_t pmsm_model_outputs = {0};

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

static uz_prng_t *pmsm_d_ref_rng = NULL;
static uz_prng_t *pmsm_q_ref_rng = NULL;
static uz_prng_t *pmsm_d_ref_value_rng = NULL;
static uz_prng_t *pmsm_q_ref_value_rng = NULL;
static uz_prng_t *pmsm_d_exploration_rng = NULL;
static uz_prng_t *pmsm_q_exploration_rng = NULL;

float n_i_d = 0.0f;
float n_i_q = 0.0f;

static void apply_weight_update(DS_Data *data)
{
    if (data->rasv.RL_allow_update)
    {
        if (data->rasv.RL_param_idx >= ddpg_layers[data->rasv.RL_layer_idx].length_of_bias)
        {
            ddpg_layers[data->rasv.RL_layer_idx].weights[data->rasv.RL_param_idx - ddpg_layers[data->rasv.RL_layer_idx].length_of_bias] = data->rasv.RL_param_value;
        } else {
            ddpg_layers[data->rasv.RL_layer_idx].bias[data->rasv.RL_param_idx] = data->rasv.RL_param_value;
        }
    }
}

void pmsm_control_init(DS_Data *data)
{
    data->objects.ddpg_agent = NULL;
    data->objects.ddpg_pmsm_swmodel = NULL;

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

    data->objects.ddpg_pmsm_swmodel = uz_pmsm_swmodel_init(pmsm_model_config);
    uz_pmsm_swmodel_reset(data->objects.ddpg_pmsm_swmodel);
    pmsm_model_outputs = (struct uz_pmsm_swmodel_outputs_t){0};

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
    uz_assert_not_NULL(data->objects.ddpg_pmsm_swmodel);
    uz_assert_not_NULL(data->objects.ddpg_agent);

    /* Randomize current reference during learning */
    if (data->rasv.RL_activate_learning > 0.0f)
    {
        if (pmsm_d_ref_rng == NULL)
        {
            pmsm_d_ref_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 0U);
        }
        if (pmsm_q_ref_rng == NULL)
        {
            pmsm_q_ref_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 1U);
        }
        if (pmsm_d_ref_value_rng == NULL)
        {
            pmsm_d_ref_value_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 2U);
        }
        if (pmsm_q_ref_value_rng == NULL)
        {
            pmsm_q_ref_value_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 3U);
        }

        if (pmsm_d_exploration_rng == NULL)
        {
            pmsm_d_exploration_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 4U);
        }
        if (pmsm_q_exploration_rng == NULL)
        {
            pmsm_q_exploration_rng = uz_prng_init(uz_prng_generator_squares, uz_prng_float_scale_fp_shift_multiply, 5U);
        }

        if (uz_prng_get_uniform_float_min_to_max(pmsm_d_ref_rng, 0.0f, 1.0f) <= PMSM_CONTROL_REFERENCE_RANDOMIZE_PROBABILITY)
        {
            data->av.RL_i_d_ref = uz_prng_get_uniform_float_min_to_max(pmsm_d_ref_value_rng, PMSM_CONTROL_I_D_REF_MIN, PMSM_CONTROL_I_D_REF_MAX);
        }

        if (uz_prng_get_uniform_float_min_to_max(pmsm_q_ref_rng, 0.0f, 1.0f) <= PMSM_CONTROL_REFERENCE_RANDOMIZE_PROBABILITY)
        {
            data->av.RL_i_q_ref = uz_prng_get_uniform_float_min_to_max(pmsm_q_ref_value_rng, PMSM_CONTROL_I_Q_REF_MIN, PMSM_CONTROL_I_Q_REF_MAX);
        }
    }

    /* Apply any pending weight update from the host */
    apply_weight_update(data);

    /* Build observation vector from the last model outputs:
     * [i_d, i_q, i_s, u_d_prev, u_q_prev, omega, u_dc, i_d_ref, i_q_ref] */
    const float i_lim = 16.0f; // A
    const float u_lim = UZ_DESKBENCH_DUT_PMSM_MODEL_V_DC / sqrtf(3.0f); // V
    const float n_lim = 800.0f; // min^-1
    const float omega_lim = n_lim * 2.0f * M_PI / 60.0f; // 1/s

    data->av.RL_obs[PMSM_OBS_I_D_IDX] = pmsm_model_outputs.i_dq_A.d / i_lim;
    data->av.RL_obs[PMSM_OBS_I_Q_IDX] = pmsm_model_outputs.i_dq_A.q / i_lim;
    data->av.RL_obs[PMSM_OBS_I_S_IDX] = sqrtf(pmsm_model_outputs.i_dq_A.d * pmsm_model_outputs.i_dq_A.d + pmsm_model_outputs.i_dq_A.q * pmsm_model_outputs.i_dq_A.q) / i_lim;
    data->av.RL_obs[PMSM_OBS_U_D_PREV_IDX] = data->av.RL_act[0]; // RL_act was already normalized to [-1, 1] range
    data->av.RL_obs[PMSM_OBS_U_Q_PREV_IDX] = data->av.RL_act[1]; // RL_act was already normalized to [-1, 1] range
    data->av.RL_obs[PMSM_OBS_OMEGA_IDX] = pmsm_model_outputs.omega_mech_1_s / omega_lim;
    data->av.RL_obs[PMSM_OBS_U_DC_IDX] = (UZ_DESKBENCH_DUT_PMSM_MODEL_V_DC - UZ_DESKBENCH_DUT_PMSM_MODEL_V_DC) / (0.5f * UZ_DESKBENCH_DUT_PMSM_MODEL_V_DC);
    data->av.RL_obs[PMSM_OBS_I_D_REF_IDX] = data->av.RL_i_d_ref / i_lim;
    data->av.RL_obs[PMSM_OBS_I_Q_REF_IDX] = data->av.RL_i_q_ref / i_lim;

    uz_ddpg_agent_step(data->objects.ddpg_agent, data->av.RL_obs, data->av.RL_act);

    data->av.RL_act[0] = fmin(fmax(data->av.RL_act[0], -1.0f), 1.0f);
    data->av.RL_act[1] = fmin(fmax(data->av.RL_act[1], -1.0f), 1.0f);

    /* Exploration noise (Gaussian) is only applied while learning is active.
     * The RNGs are only initialized inside the learning block above, so calling
     * uz_prng_get_normal_float() unconditionally would dereference NULL. */

    if (data->rasv.RL_activate_learning > 0.0f)
    {
        float rn_d = uz_prng_get_normal_float(pmsm_d_exploration_rng, 0.0f, 1.0f);
        float rn_q = uz_prng_get_normal_float(pmsm_q_exploration_rng, 0.0f, 1.0f);
        n_i_d = (1 - PMSM_CONTROL_EXPLORATION_REVERSION * 100e-6f) * n_i_d + PMSM_CONTROL_EXPLORATION_NOISE_STDDEV * sqrtf(100e-6f) * rn_d;
        n_i_q = (1 - PMSM_CONTROL_EXPLORATION_REVERSION * 100e-6f) * n_i_q + PMSM_CONTROL_EXPLORATION_NOISE_STDDEV * sqrtf(100e-6f) * rn_q;
    } else {
        n_i_d = 0.0f;
        n_i_q = 0.0f;
    }

    data->av.RL_act[0] = data->av.RL_act[0] + n_i_d;
    data->av.RL_act[1] = data->av.RL_act[1] + n_i_q;

    struct uz_pmsm_swmodel_inputs_t model_inputs = {
        .v_dq_V = {.d = data->av.RL_act[0] * u_lim,
                   .q = data->av.RL_act[1] * u_lim,
                   .zero = 0.0f},
        .omega_mech_1_s = 0.0f * 2.0f * M_PI / 60.0f,
        .load_torque = 0.0f,
    };

    float e_d = fabsf(data->av.RL_obs[PMSM_OBS_I_D_REF_IDX] - data->av.RL_obs[PMSM_OBS_I_D_IDX]);
    float e_q = fabsf(data->av.RL_obs[PMSM_OBS_I_Q_REF_IDX] - data->av.RL_obs[PMSM_OBS_I_Q_IDX]);

    data->av.RL_reward = (1.0f-0.9f) * (1.0f - (e_d * e_d) / (8.0f) - (e_q * e_q) / (8.0f));
    data->av.RL_done_flag = 0.0f;
    if (data->av.RL_obs[PMSM_OBS_I_S_IDX] > 1.0f)
    {
        data->av.RL_done_flag = 1.0f;
        data->av.RL_reward = -1.0f - 10.0f * (data->av.RL_obs[PMSM_OBS_I_S_IDX] - 1.0f);
        uz_pmsm_swmodel_reset(data->objects.ddpg_pmsm_swmodel);
        pmsm_model_outputs = (struct uz_pmsm_swmodel_outputs_t){0};
    } else {
        pmsm_model_outputs = uz_pmsm_swmodel_step(data->objects.ddpg_pmsm_swmodel, model_inputs);
    }

    /* Integrate one step: the swmodel returns outputs at k=1 for the inputs at
     * k=0, which are stored and used to build the observation next iteration. */
    /* Publish model outputs to javascope observables (deskbench_control.c is
     * not compiled in this app, so these would otherwise stay at 0). */
    //data->av.deskbench_dut_pmsm_model_i_d_A = pmsm_model_outputs.i_dq_A.d;
    //data->av.deskbench_dut_pmsm_model_i_q_A = pmsm_model_outputs.i_dq_A.q;
    //data->av.deskbench_dut_pmsm_model_torque_Nm = pmsm_model_outputs.torque_Nm;
    //data->av.deskbench_dut_pmsm_model_omega_mech_rad_s = pmsm_model_outputs.omega_mech_1_s;
}

void pmsm_control_stop(DS_Data *data)
{
    uz_assert_not_NULL(data->objects.ddpg_pmsm_swmodel);
    for (uint32_t i = 0U; i < PMSM_DDPG_NUMBER_OF_OUTPUTS; i++)
    {
        data->av.RL_act[i] = 0.0f;
    }
    uz_pmsm_swmodel_reset(data->objects.ddpg_pmsm_swmodel);
    pmsm_model_outputs = (struct uz_pmsm_swmodel_outputs_t){0};

    apply_weight_update(data);
}

#endif
