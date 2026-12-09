#ifdef TEST
#include <float.h>
#include <math.h>
#include <stddef.h>
#include "unity.h"
#include "test_assert_with_exception.h"
#include "uz_math_constants.h"
#include "uz_pmsm_flux_estimator.h"
#include "uz_pos_to_speed_pll.h"
#include "uz_codegen_pos_to_speed_pll_ert_rtw/uz_codegen_pos_to_speed_pll.h"

static const uz_pmsm_flux_estimator_config_t normal = {
	.R_ph_Ohm = 2.0f * UZ_PIf * 5.0f, .Lq_Henry = 1.0f,
	.sampling_time_seconds = 50e-6f, .cutoff_frequency_Hz = 5.0f,
	.pll_kp = 628.3185f, .pll_ki = 98696.044f,
	.minimum_omega_el_rad_per_sec = 0.01f, .minimum_flux_magnitude_Vs = 0.01f,
	.maximum_pll_phase_error_rad = 0.25f, .acquisition_time_seconds = 125e-6f
};
static const uz_pmsm_flux_estimator_config_t fast = {
	.R_ph_Ohm = 1.5f, .Lq_Henry = 2.0f,
	.sampling_time_seconds = 0.125f, .cutoff_frequency_Hz = 0.5f,
	.pll_kp = 28.0f, .pll_ki = 204.8f,
	.minimum_omega_el_rad_per_sec = 0.01f, .minimum_flux_magnitude_Vs = 0.01f,
	.maximum_pll_phase_error_rad = 0.25f, .acquisition_time_seconds = 0.0f
};
static uz_pmsm_flux_estimator_t* motor = NULL;
static uz_pmsm_flux_estimator_t* other = NULL;
static const uz_3ph_alphabeta_t zero = {0.0f};

void test_invalid_configurations_leave_both_allocation_slots_available(void);
void test_first_sample_then_two_axis_trapezoid_and_independent_reset(void);
void test_dwell_counts_only_consecutive_plausible_samples(void);
void test_nyquist_rejection_keeps_filter_history_and_reacquires(void);
void test_finite_large_flux_uses_scaled_magnitude_and_ignores_gamma(void);
void test_raw_corrected_and_signed_phase_endpoints(void);
void test_hard_faults_clear_filter_and_pll_including_first_sample_overflow(void);
void test_rotating_voltage_tracks_both_directions_and_corrects_signed_phase_lead(void);

void setUp(void) {}
void tearDown(void) {}

// Reuse the two lifetime allocations, including when a single test is selected.
static void reset_instances(void) {
	if (motor == NULL) {
		motor = uz_pmsm_flux_estimator_init(normal);
		other = uz_pmsm_flux_estimator_init(fast);
	}
	uz_pmsm_flux_estimator_reset(motor);
	uz_pmsm_flux_estimator_reset(other);
}

static void assert_zero_diagnostics(uz_pmsm_flux_estimator_output_t out) {
	TEST_ASSERT_FALSE(out.is_valid);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.theta_raw_el_rad);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.theta_el_rad);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.omega_el_rad_per_sec);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.pll_phase_error_rad);
}

static void assert_zero_output(uz_pmsm_flux_estimator_output_t out) {
	assert_zero_diagnostics(out);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.flux_magnitude_Vs);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.flux_alphabeta_Vs.alpha);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.flux_alphabeta_Vs.beta);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.flux_alphabeta_Vs.gamma);
}

void test_invalid_configurations_leave_both_allocation_slots_available(void) {
	uz_pmsm_flux_estimator_config_t c = normal;
	c.R_ph_Ohm = NAN;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	c = normal;
	c.minimum_flux_magnitude_Vs = INFINITY;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	c = normal;
	c.cutoff_frequency_Hz = 0.5f / c.sampling_time_seconds;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	c.cutoff_frequency_Hz = FLT_MIN; // a rounds to 1.
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	c = normal;
	c.pll_kp = 1.0f;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	c.pll_kp = 1e6f;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	c = normal;
	c.acquisition_time_seconds = 0x1p32f * c.sampling_time_seconds;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	// Jury-stable. ki * e can overflow before multiplication by Ts.
	c = normal;
	c.sampling_time_seconds = 1e-20f;
	c.cutoff_frequency_Hz = 1e18f;
	c.pll_kp = 1e19f;
	c.pll_ki = FLT_MAX;
	c.acquisition_time_seconds = 0.0f;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	// The individual products fit, but the angle_rad rate 2*Kp + hidden_speed does not.
	c.sampling_time_seconds = 1.6e-38f;
	c.cutoff_frequency_Hz = 1e36f;
	c.pll_kp = 1e38f;
	c.pll_ki = 1e30f;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	// Exact dyadic reference: Ts=1/8, Ki=64 gives B=8 and 2*Kp-B=32 at Kp=20.
	c = fast;
	c.pll_ki = 64.0f;
	const float rejected_kp[] = {
		nextafterf(8.0f, 0.0f), 8.0f, nextafterf(8.0f, INFINITY),
		nextafterf(20.0f, 0.0f), 20.0f, nextafterf(20.0f, INFINITY)
	};
	for (size_t sample = 0U; sample < sizeof(rejected_kp) / sizeof(rejected_kp[0]); sample++) {
		c.pll_kp = rejected_kp[sample];
		TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	}
	c.pll_ki = FLT_MIN; // The rounded product Ki*Ts is subnormal.
	c.pll_kp = 8.0f;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	// B is normal, but Kp*Ts underflows. The gain proof must fail closed.
	c.pll_ki = 8.0f * FLT_MIN;
	c.pll_kp = 2.0f * FLT_MIN;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	c.pll_ki = FLT_MAX;
	c.sampling_time_seconds = 2.0f;
	c.cutoff_frequency_Hz = 0.125f;
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(c)));
	reset_instances();
	TEST_ASSERT_TRUE(motor != other);
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(normal)));
	TEST_ASSERT_FAIL_ASSERT(uz_pmsm_flux_estimator_reset(NULL));
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_FALSE(uz_pmsm_flux_estimator_step(NULL, zero, zero).is_valid));
}

void test_first_sample_then_two_axis_trapezoid_and_independent_reset(void) {
	reset_instances();
	const uz_3ph_alphabeta_t voltage_V[] = {{2.0f,-4.0f,NAN},{-1.0f,3.0f,INFINITY},{4.0f,2.0f,0.0f}};
	const uz_3ph_alphabeta_t current_A[] = {{0.4f,-0.6f,INFINITY},{0.1f,0.2f,NAN},{-0.2f,0.1f,0.0f}};
	assert_zero_output(uz_pmsm_flux_estimator_step(other, voltage_V[0], current_A[0]));
	const double period_seconds = 0.125;
	const double cutoff_rad_per_sec = UZ_PId;
	const double resistance_Ohm = 1.5 - (cutoff_rad_per_sec * 2.0);
	const double half_step_seconds = period_seconds / 2.0;
	const double decay_term = half_step_seconds * cutoff_rad_per_sec;
	const double initial_alpha_A = current_A[0].alpha;
	const double initial_beta_A = current_A[0].beta;
	double x_Vs = 2.0 * initial_alpha_A;
	double y_Vs = 2.0 * initial_beta_A;
	for (unsigned int k = 1U; k <= 2U; k++) {
		// Independent double-precision trapezoidal balance of the differential equation.
		const double alpha_A = current_A[k].alpha;
		const double beta_A = current_A[k].beta;
		const double previous_alpha_A = current_A[k-1U].alpha;
		const double previous_beta_A = current_A[k-1U].beta;
		const double alpha_V = voltage_V[k].alpha;
		const double beta_V = voltage_V[k].beta;
		const double previous_alpha_V = voltage_V[k-1U].alpha;
		const double previous_beta_V = voltage_V[k-1U].beta;
		const double sum_alpha_V = (alpha_V + previous_alpha_V) - (resistance_Ohm * (alpha_A + previous_alpha_A));
		const double sum_beta_V = (beta_V + previous_beta_V) - (resistance_Ohm * (beta_A + previous_beta_A));
		x_Vs = (((1.0 - decay_term) * x_Vs) + (half_step_seconds * sum_alpha_V)) / (1.0 + decay_term);
		y_Vs = (((1.0 - decay_term) * y_Vs) + (half_step_seconds * sum_beta_V)) / (1.0 + decay_term);
		uz_pmsm_flux_estimator_reset(motor);
		assert_zero_output(uz_pmsm_flux_estimator_step(motor, voltage_V[k], current_A[k]));
		TEST_ASSERT_FALSE(uz_pmsm_flux_estimator_step(motor, zero, zero).is_valid);
		uz_pmsm_flux_estimator_output_t out = uz_pmsm_flux_estimator_step(other, voltage_V[k], current_A[k]);
		const double measured_alpha_Vs = out.flux_alphabeta_Vs.alpha;
		const double measured_beta_Vs = out.flux_alphabeta_Vs.beta;
		TEST_ASSERT_TRUE(fabs((x_Vs - (2.0 * alpha_A)) - measured_alpha_Vs) <= 1e-6);
		TEST_ASSERT_TRUE(fabs((y_Vs - (2.0 * beta_A)) - measured_beta_Vs) <= 1e-6);
		TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.flux_alphabeta_Vs.gamma);
	}
	uz_pmsm_flux_estimator_reset(other);
	uz_pmsm_flux_estimator_reset(other);
	assert_zero_output(uz_pmsm_flux_estimator_step(other, voltage_V[2], current_A[2]));
}

// For normal, Reff=0 and Lq=1. Zero initial state and voltage give flux equal to negative current.
static uz_pmsm_flux_estimator_output_t step_flux(float alpha_Vs, float beta_Vs) {
	return uz_pmsm_flux_estimator_step(motor, zero, (uz_3ph_alphabeta_t){-alpha_Vs, -beta_Vs, NAN});
}

static uz_pmsm_flux_estimator_output_t step_unit_flux_at_angle(float angle_rad) {
	return step_flux(cosf(angle_rad), sinf(angle_rad));
}

void test_dwell_counts_only_consecutive_plausible_samples(void) {
	reset_instances();
	assert_zero_output(step_flux(0.0f,0.0f));
	assert_zero_output(step_flux(0.0f,0.0f));
	TEST_ASSERT_FALSE(step_unit_flux_at_angle(0.0f).is_valid); // seed
	uz_pmsm_flux_estimator_output_t first = step_unit_flux_at_angle(0.1f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.1f, first.pll_phase_error_rad);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, first.omega_el_rad_per_sec);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, first.theta_raw_el_rad, first.theta_el_rad);
	TEST_ASSERT_FALSE(first.is_valid);
	for (unsigned int k = 1U; k <= 4U; k++) {
		uz_pmsm_flux_estimator_output_t out = step_unit_flux_at_angle(0.1f);
		TEST_ASSERT_TRUE(out.omega_el_rad_per_sec >= normal.minimum_omega_el_rad_per_sec);
		TEST_ASSERT_TRUE(fabsf(out.pll_phase_error_rad) <= normal.maximum_pll_phase_error_rad);
		const bool expected_valid = k >= 3U;
		TEST_ASSERT_TRUE(expected_valid == out.is_valid); // ceil(2.5) = 3
	}
	uz_pmsm_flux_estimator_output_t excessive = step_unit_flux_at_angle(1.0f);
	TEST_ASSERT_TRUE(fabsf(excessive.pll_phase_error_rad) > normal.maximum_pll_phase_error_rad);
	TEST_ASSERT_FALSE(excessive.is_valid);
	for (unsigned int k = 1U; k <= 3U; k++) {
		const bool expected_valid = k >= 3U;
		TEST_ASSERT_TRUE(expected_valid == step_unit_flux_at_angle(0.15f).is_valid);
	}
	uz_pmsm_flux_estimator_output_t weak = step_flux(0.001f,0.0f);
	assert_zero_diagnostics(weak);
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, 0.001f, weak.flux_magnitude_Vs);
	uz_pmsm_flux_estimator_output_t reseeded = step_unit_flux_at_angle(2.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 2.0f, reseeded.theta_el_rad);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, reseeded.omega_el_rad_per_sec);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, reseeded.pll_phase_error_rad);
	TEST_ASSERT_FALSE(reseeded.is_valid);
}

void test_nyquist_rejection_keeps_filter_history_and_reacquires(void) {
	reset_instances();
	// Hold x_alpha at 1 Vs with constant effective voltage cutoff_rad_per_sec*x. Flux is x-Lq*current_A.
	const float cutoff_rad_per_sec = UZ_PIf;
	const float resistance_Ohm = fast.R_ph_Ohm - (cutoff_rad_per_sec * fast.Lq_Henry);
	const float quarter_turn_rad = 0.5f * UZ_PIf;
	const float angles_rad[] = {0.0f, quarter_turn_rad, quarter_turn_rad, -quarter_turn_rad, -quarter_turn_rad+0.1f, -quarter_turn_rad+0.1f};
	const uz_3ph_alphabeta_t initial_i = {0.5f,0.0f,0.0f};
	assert_zero_output(uz_pmsm_flux_estimator_step(other,
			(uz_3ph_alphabeta_t){cutoff_rad_per_sec + (resistance_Ohm*0.5f),0.0f,0.0f}, initial_i));
	for (unsigned int k = 0U; k < 6U; k++) {
		const float alpha_Vs = cosf(angles_rad[k]);
		const float beta_Vs = sinf(angles_rad[k]);
		const uz_3ph_alphabeta_t current_A = {(1.0f-alpha_Vs)/2.0f,-beta_Vs/2.0f,0.0f};
		const uz_3ph_alphabeta_t voltage_V = {cutoff_rad_per_sec+(resistance_Ohm*current_A.alpha),resistance_Ohm*current_A.beta,0.0f};
		uz_pmsm_flux_estimator_output_t out = uz_pmsm_flux_estimator_step(other,voltage_V,current_A);
		TEST_ASSERT_FLOAT_WITHIN(1e-6f, alpha_Vs, out.flux_alphabeta_Vs.alpha);
		TEST_ASSERT_FLOAT_WITHIN(1e-6f, beta_Vs, out.flux_alphabeta_Vs.beta);
		TEST_ASSERT_FLOAT_WITHIN(1e-6f, 1.0f, out.flux_magnitude_Vs);
		if (k == 1U) {
			TEST_ASSERT_FLOAT_WITHIN(1e-6f, quarter_turn_rad, out.pll_phase_error_rad);
			TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, out.omega_el_rad_per_sec);
		} else if (k == 2U) {
			// Previous error was +pi/2. Exported speed_rad_per_sec 25.6 exceeds pi/Ts.
			assert_zero_diagnostics(out);
		} else if (k == 3U) {
			TEST_ASSERT_FLOAT_WITHIN(1e-6f, 3.0f*quarter_turn_rad, out.theta_raw_el_rad);
			TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, out.pll_phase_error_rad);
			TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, out.omega_el_rad_per_sec);
			TEST_ASSERT_FALSE(out.is_valid);
		} else if (k == 5U) {
			TEST_ASSERT_TRUE(out.is_valid); // zero dwell, first plausible sample
		} else {
			// Intermediate tracking sample.
		}
	}
}

void test_finite_large_flux_uses_scaled_magnitude_and_ignores_gamma(void) {
	reset_instances();
	assert_zero_output(step_flux(0.0f,0.0f));
	uz_pmsm_flux_estimator_output_t out = step_flux(3e20f,4e20f);
	TEST_ASSERT_FLOAT_WITHIN(1e14f, 5e20f, out.flux_magnitude_Vs);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, atan2f(4.0f,3.0f), out.theta_raw_el_rad);
}

void test_raw_corrected_and_signed_phase_endpoints(void) {
	reset_instances();
	assert_zero_output(step_flux(0.0f,0.0f));
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, step_flux(1.0f,-1e-8f).theta_raw_el_rad);
	uz_pmsm_flux_estimator_output_t half = step_flux(-1.0f,0.0f);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, -UZ_PIf, half.pll_phase_error_rad);
	uz_pmsm_flux_estimator_reset(motor);
	assert_zero_output(step_flux(0.0f,0.0f));
	TEST_ASSERT_FALSE(step_flux(1.0f,0.0f).is_valid);
	TEST_ASSERT_FALSE(step_flux(0.0f,1.0f).is_valid);
	const float speed_rad_per_sec = normal.pll_ki * normal.sampling_time_seconds;
	const float lead_rad = atan2f(2.0f*UZ_PIf*normal.cutoff_frequency_Hz, speed_rad_per_sec);
	uz_pmsm_flux_estimator_output_t corrected = step_unit_flux_at_angle(nextafterf(lead_rad,0.0f));
	TEST_ASSERT_TRUE(corrected.theta_raw_el_rad < lead_rad);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, corrected.theta_el_rad);
}

void test_hard_faults_clear_filter_and_pll_including_first_sample_overflow(void) {
	reset_instances();
	assert_zero_output(step_flux(0.0f,0.0f));
	TEST_ASSERT_FALSE(step_unit_flux_at_angle(1.0f).is_valid);
	TEST_ASSERT_FALSE(step_unit_flux_at_angle(1.1f).is_valid);
	TEST_ASSERT_TRUE(step_unit_flux_at_angle(1.1f).omega_el_rad_per_sec > 0.0f);
	assert_zero_output(step_flux(NAN,0.0f));
	assert_zero_output(step_flux(0.0f,0.0f)); // prime from scratch
	uz_pmsm_flux_estimator_output_t out = step_unit_flux_at_angle(2.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 2.0f, out.theta_raw_el_rad);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.pll_phase_error_rad);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, out.omega_el_rad_per_sec);
	assert_zero_output(uz_pmsm_flux_estimator_step(motor,(uz_3ph_alphabeta_t){0.0f,INFINITY,0.0f},zero));
	assert_zero_output(uz_pmsm_flux_estimator_step(other,zero,(uz_3ph_alphabeta_t){FLT_MAX,0.0f,0.0f}));
	assert_zero_output(uz_pmsm_flux_estimator_step(other,(uz_3ph_alphabeta_t){FLT_MAX,0.0f,0.0f},zero));
	assert_zero_output(uz_pmsm_flux_estimator_step(other,(uz_3ph_alphabeta_t){FLT_MAX,0.0f,0.0f},zero));
	assert_zero_output(uz_pmsm_flux_estimator_step(other,(uz_3ph_alphabeta_t){1.0f,2.0f,0.0f},zero));
	TEST_ASSERT_TRUE(uz_pmsm_flux_estimator_step(other,zero,zero).flux_magnitude_Vs > 0.0f);
}

void test_rotating_voltage_tracks_both_directions_and_corrects_signed_phase_lead(void) {
	const double speeds_rad_per_sec[] = {-100.0 * UZ_PId, 100.0 * UZ_PId};
	for (size_t rotation = 0U; rotation < 2U; rotation++) {
		reset_instances();
		const double omega_rad_per_sec = speeds_rad_per_sec[rotation];
		const double period_seconds = normal.sampling_time_seconds;
		double time_seconds = 0.0;
		for (unsigned int k = 0U; k <= 12000U; k++) {
			const double theta_rad = omega_rad_per_sec * time_seconds;
			// Independently calculated voltages cross the binary32 input interface here.
			const uz_3ph_alphabeta_t voltage_V = {
				.alpha = (float)(-0.02 * omega_rad_per_sec * sin(theta_rad)),
				.beta = (float)(0.02 * omega_rad_per_sec * cos(theta_rad)),
				.gamma = 0.0f
			};
			uz_pmsm_flux_estimator_output_t out = uz_pmsm_flux_estimator_step(motor,voltage_V,zero);
			if (k >= 11000U) {
				TEST_ASSERT_TRUE(out.is_valid);
				TEST_ASSERT_TRUE((out.theta_el_rad >= 0.0f) && (out.theta_el_rad < (2.0f*UZ_PIf)));
				TEST_ASSERT_TRUE((out.theta_raw_el_rad >= 0.0f) && (out.theta_raw_el_rad < (2.0f*UZ_PIf)));
				const double measured_raw_rad = out.theta_raw_el_rad;
				const double measured_rad = out.theta_el_rad;
				const double measured_rad_per_sec = out.omega_el_rad_per_sec;
				const double correction_rad = remainder(measured_raw_rad - measured_rad, 2.0*UZ_PId);
				TEST_ASSERT_TRUE(fabs(atan((2.0*UZ_PId*5.0)/omega_rad_per_sec) - correction_rad) <= 0.001);
				TEST_ASSERT_TRUE(fabs(remainder(measured_rad-theta_rad, 2.0*UZ_PId)) <= 0.001);
				TEST_ASSERT_TRUE(fabs(omega_rad_per_sec - measured_rad_per_sec) <= 0.5);
			}
			time_seconds += period_seconds;
		}
	}
}
#endif
