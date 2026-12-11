/* Copyright Contributors to the UltraZohm project. SPDX-License-Identifier: Apache-2.0 */
#ifdef TEST
#include "unity.h"
#include <math.h>
#include "uz_actor_pmsm_example.h"
#include "pmsm_ddpg_config.h"
#include "uz_space_vector_limitation.h"
TEST_SOURCE_FILE("uz_exported_actor.c")
TEST_SOURCE_FILE("uz_nn.c")
TEST_SOURCE_FILE("uz_nn_layer.c")
TEST_SOURCE_FILE("uz_nn_activation_functions.c")
TEST_SOURCE_FILE("uz_matrix.c")
TEST_SOURCE_FILE("pmsm_ddpg_config.c")
TEST_SOURCE_FILE("pendulum_ddpg_config.c")
TEST_SOURCE_FILE("uz_pmsm_swmodel.c")
TEST_SOURCE_FILE("uz_PMSM_config.c")
TEST_SOURCE_FILE("uz_integrator.c")
TEST_SOURCE_FILE("uz_space_vector_limitation.c")
TEST_SOURCE_FILE("uz_signals.c")

/* Parity of the exported PMSM DDPG actor with the IEMDC reference controller
 * (control structure from IEMDC, machine constants switched to the Beckhoff AM8141)
 * (ultrazohm_sw Branch_iemdc_d1, sw/isr.c, control_state branch of select_DDPG_1,
 * NN_9_INPUT_1_64). The reference is transcribed below; only the hardware MLP IP core
 * is replaced by a plain float forward pass over the same weight layout. */

#define STEPS 100U

/* --- reference globals (isr.c) --- */
static const float rated_current = PMSM_DDPG_RATED_CURRENT_A;
static const float UZ_PWM_FREQUENCY = 10000.0f;
static const float ts = 1.0f / 10000.0f;
static const float speed_weight = 1.0f / PMSM_DDPG_RATED_SPEED_RPM;
static const float U_max = 48.0f / 1.732050808f;
static const float Voltage_Scaling = 1.0f / (48.0f / 1.732050808f);
static const float U_ZK = 48.0f;
static const float max_modulation_index = 1.0f / 1.732050808f;
static const float pole_pairs = PMSM_DDPG_POLE_PAIRS;

struct reference_controller {
	uz_3ph_dq_t i_dq_error_Amp;
	uz_3ph_dq_t i_dq_integrated_error_Amp;
	uz_3ph_dq_t v_dq_limited_Volts;
	uz_3ph_dq_t v_dq_limited_Volts_k_old;
	uz_3ph_dq_t v_dq_non_limited_Volts;
	bool ext_clamping;
	float observation_ip_9n[9];
};

static float hidden[64];

static void reference_mlp(const float observation[9], float output[2]) {
	const struct uz_nn_layer_config *layers = pmsm_ddpg_config.layers;
	for (uint32_t j = 0U; j < 64U; ++j) {
		float sum = layers[0].bias[j];
		for (uint32_t i = 0U; i < 9U; ++i) {
			sum += observation[i] * layers[0].weights[(i * 64U) + j];
		}
		hidden[j] = fmaxf(sum, 0.0f);
	}
	for (uint32_t j = 0U; j < 2U; ++j) {
		float sum = layers[1].bias[j];
		for (uint32_t i = 0U; i < 64U; ++i) {
			sum += hidden[i] * layers[1].weights[(i * 2U) + j];
		}
		output[j] = sum; /* linear, like the IP core */
	}
}

static void reference_isr(struct reference_controller *r, uz_3ph_dq_t i_dq_reference_Ampere,
                          uz_3ph_dq_t i_dq_actual_Ampere, float mechanicalRotorSpeed) {
	const float omega_elec = (mechanicalRotorSpeed / 60.0f) * 2.0f * 3.14159265f * pole_pairs;
	if (r->ext_clamping == false) {
		r->i_dq_integrated_error_Amp.d = (r->i_dq_integrated_error_Amp.d + (r->i_dq_error_Amp.d * ts));
		r->i_dq_integrated_error_Amp.q = (r->i_dq_integrated_error_Amp.q + (r->i_dq_error_Amp.q * ts));
	}
	r->i_dq_error_Amp.d = (i_dq_reference_Ampere.d - i_dq_actual_Ampere.d) / rated_current;
	r->i_dq_error_Amp.q = (i_dq_reference_Ampere.q - i_dq_actual_Ampere.q) / rated_current;
	r->observation_ip_9n[0] = r->i_dq_error_Amp.d;
	r->observation_ip_9n[1] = r->i_dq_integrated_error_Amp.d * UZ_PWM_FREQUENCY;
	r->observation_ip_9n[2] = r->i_dq_error_Amp.q;
	r->observation_ip_9n[3] = r->i_dq_integrated_error_Amp.q * UZ_PWM_FREQUENCY;
	r->observation_ip_9n[4] = i_dq_actual_Ampere.d / rated_current;
	r->observation_ip_9n[5] = i_dq_actual_Ampere.q / rated_current;
	r->observation_ip_9n[6] = mechanicalRotorSpeed * speed_weight;
	r->observation_ip_9n[7] = r->v_dq_limited_Volts_k_old.d * Voltage_Scaling;
	r->observation_ip_9n[8] = r->v_dq_limited_Volts_k_old.q * Voltage_Scaling;
	float mlp_ip_output[2];
	reference_mlp(r->observation_ip_9n, mlp_ip_output);
	r->v_dq_non_limited_Volts.d = tanhf(mlp_ip_output[0]) * U_max;
	r->v_dq_non_limited_Volts.q = tanhf(mlp_ip_output[1]) * U_max;
	r->v_dq_limited_Volts = uz_CurrentControl_SpaceVector_Limitation(r->v_dq_non_limited_Volts, U_ZK, max_modulation_index,
	                                                                 omega_elec, i_dq_actual_Ampere, &r->ext_clamping);
	r->v_dq_limited_Volts_k_old = r->v_dq_limited_Volts;
}

static uint32_t random_state = 12345U;
static float random_uniform(float amplitude) {
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return amplitude * ((((float)(random_state >> 8)) * (2.0f / 16777216.0f)) - 1.0f);
}

static void load_weights(float scale) {
	const struct uz_nn_layer_config *layers = pmsm_ddpg_config.layers;
	for (uint32_t l = 0U; l < 2U; ++l) {
		for (uint32_t i = 0U; i < layers[l].length_of_weights; ++i) {
			layers[l].weights[i] = random_uniform(scale * ((l == 0U) ? 0.5f : 0.25f));
		}
		for (uint32_t i = 0U; i < layers[l].length_of_bias; ++i) {
			layers[l].bias[i] = random_uniform(0.1f);
		}
	}
}

static uz_actor_pmsm_example_t example = {0};

void setUp(void) {
	static bool initialized = false;
	if (!initialized) {
		const struct uz_pmsm_swmodel_config_t plant = {
		        .sample_time = 1.0f / 40000.0f,
		        .pmsm_parameters = {.R_ph_Ohm = PMSM_DDPG_RESISTANCE_OHM, .Ld_Henry = PMSM_DDPG_LD_HENRY,
		                            .Lq_Henry = PMSM_DDPG_LQ_HENRY, .Psi_PM_Vs = PMSM_DDPG_PSI_PM_VS,
		                            .polePairs = PMSM_DDPG_POLE_PAIRS, .J_kg_m_squared = 1.0f, /* unused */
		                            .I_max_Ampere = PMSM_DDPG_MAX_CURRENT_A},
		        .integration_method = uz_pmsm_swmodel_heun,
		        .integrator_state = uz_pmsm_swmodel_integrator_state_current,
		        .simulate_mechanical_system = false};
		uz_actor_pmsm_example_init(&example, &pmsm_ddpg_config, plant, 4U);
		initialized = true;
	}
}

void tearDown(void) {
}

static float tolerance(float expected, float absolute) {
	return absolute * (1.0f + fabsf(expected));
}

void test_contract_constants_match_reference(void) {
	TEST_ASSERT_EQUAL_UINT32(9U, pmsm_ddpg_config.input_count);
	TEST_ASSERT_EQUAL_UINT32(2U, pmsm_ddpg_config.output_count);
	TEST_ASSERT_EQUAL_UINT32(64U, pmsm_ddpg_config.layers[0].number_of_neurons);
	TEST_ASSERT_EQUAL_UINT32(1U, pmsm_ddpg_config.delay_steps);
	TEST_ASSERT_EQUAL(UZ_ACTOR_AXIS_PRIORITY, pmsm_ddpg_config.limiter);
	TEST_ASSERT_FALSE(pmsm_ddpg_config.limiter_reference_current);
	TEST_ASSERT_EQUAL_FLOAT(U_ZK * max_modulation_index, pmsm_ddpg_config.voltage_limit);
}

/* Drive one plant with the actor's applied voltage and run the reference beside it on the
 * same measured currents. Covers both clamping states and both priority axes. */
void test_actor_reproduces_reference_observations_actions_limits_and_anti_windup(void) {
	static const float episodes[][5] = {
	        /* id1, iq1, id2, iq2, speed */
	        /* IEMDC scenarios scaled to the AM8141 (8 A / 4.2 A, 1000 rpm / 3000 rpm). */
	        {-1.9f, 1.9f, -6.67f, 5.71f, 500.0f},  {0.0f, 0.0f, -0.76f, 0.29f, 100.0f},
	        {-4.19f, -5.71f, -1.52f, 3.81f, 950.0f}, {-7.05f, 6.67f, -0.19f, -7.62f, -500.0f},
	        {-0.38f, 2.29f, -3.62f, 3.05f, 17.0f},  {-5.71f, -1.9f, -4.57f, 5.52f, -833.0f},
	};
	static const float scales[] = {0.2f, 1.0f, 3.0f};
	uint32_t clamped = 0U;
	uint32_t free_running = 0U;
	uint32_t priority_d = 0U;
	uint32_t priority_q = 0U;
	for (uint32_t s = 0U; s < sizeof(scales) / sizeof(scales[0]); ++s) {
		load_weights(scales[s]);
		for (uint32_t e = 0U; e < sizeof(episodes) / sizeof(episodes[0]); ++e) {
			struct reference_controller r = {0};
			uz_actor_pmsm_example_reset(&example);
			const float speed = episodes[e][4];
			for (uint32_t k = 0U; k < STEPS; ++k) {
				const uint32_t half = (k < (STEPS / 2U)) ? 0U : 2U;
				const uz_3ph_dq_t reference = {.d = episodes[e][half], .q = episodes[e][half + 1U]};
				const uz_3ph_dq_t measured = {.d = example.output.i_dq_A.d, .q = example.output.i_dq_A.q};
				const float previous[2] = {example.actor.limited[0], example.actor.limited[1]};
				/* Compare each ISR from identical voltage history: with large weights the closed
				 * v_old -> v loop amplifies float32 rounding differences between the two forward
				 * passes. Integral and clamping state are not synchronized. */
				r.v_dq_limited_Volts_k_old.d = previous[0];
				r.v_dq_limited_Volts_k_old.q = previous[1];
				reference_isr(&r, reference, measured, speed);
				uz_actor_pmsm_example_step(&example, reference.d, reference.q, speed);

				for (uint32_t i = 0U; i < 9U; ++i) {
					TEST_ASSERT_FLOAT_WITHIN(tolerance(r.observation_ip_9n[i], 1.0e-5f), r.observation_ip_9n[i],
					                         pmsm_ddpg_config.observations[i]);
				}
				/* float32 summation order of the 64-term forward pass differs from uz_nn. */
				TEST_ASSERT_FLOAT_WITHIN(tolerance(r.v_dq_non_limited_Volts.d, 1.0e-3f), r.v_dq_non_limited_Volts.d, example.actor.requested[0]);
				TEST_ASSERT_FLOAT_WITHIN(tolerance(r.v_dq_non_limited_Volts.q, 1.0e-3f), r.v_dq_non_limited_Volts.q, example.actor.requested[1]);
				TEST_ASSERT_EQUAL(r.ext_clamping, example.actor.saturated);
				TEST_ASSERT_FLOAT_WITHIN(tolerance(r.v_dq_limited_Volts.d, 1.0e-3f), r.v_dq_limited_Volts.d, example.actor.limited[0]);
				TEST_ASSERT_FLOAT_WITHIN(tolerance(r.v_dq_limited_Volts.q, 1.0e-3f), r.v_dq_limited_Volts.q, example.actor.limited[1]);
				/* The PWM applies the previous ISR's command (one-step actuator delay). */
				TEST_ASSERT_EQUAL_FLOAT(previous[0], example.actor.applied[0]);
				TEST_ASSERT_EQUAL_FLOAT(previous[1], example.actor.applied[1]);
				TEST_ASSERT_TRUE(isfinite(example.output.i_dq_A.d) && isfinite(example.output.i_dq_A.q));

				if (r.ext_clamping) {
					++clamped;
					const bool d_priority = ((speed > 0.0f) == (measured.q > 0.0f)) && (measured.q != 0.0f);
					if (d_priority) {
						++priority_d;
					} else {
						++priority_q;
					}
				} else {
					++free_running;
				}
			}
		}
	}
	TEST_ASSERT_GREATER_THAN_UINT32(50U, clamped);
	TEST_ASSERT_GREATER_THAN_UINT32(50U, free_running);
	TEST_ASSERT_GREATER_THAN_UINT32(10U, priority_d);
	TEST_ASSERT_GREATER_THAN_UINT32(10U, priority_q);
}

void test_exploration_noise_is_added_to_tanh_action_and_clipped(void) {
	load_weights(0.2f);
	uz_actor_pmsm_example_reset(&example);
	const float noise[2] = {0.3f, -5.0f};
	uz_actor_pmsm_example_step(&example, -1.0f, 1.0f, 1000.0f);
	const float greedy[2] = {example.actor.action[0], example.actor.action[1]};
	uz_actor_pmsm_example_reset(&example);
	uz_actor_pmsm_example_step_explore(&example, -1.0f, 1.0f, 1000.0f, noise);
	TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, fminf(greedy[0] + 0.3f, 1.0f), example.actor.action[0]);
	TEST_ASSERT_EQUAL_FLOAT(-1.0f, example.actor.action[1]);
	TEST_ASSERT_FLOAT_WITHIN(1.0e-4f, example.actor.action[0] * U_max, example.actor.requested[0]);
	TEST_ASSERT_FLOAT_WITHIN(1.0e-4f, -U_max, example.actor.requested[1]);
}
#endif
