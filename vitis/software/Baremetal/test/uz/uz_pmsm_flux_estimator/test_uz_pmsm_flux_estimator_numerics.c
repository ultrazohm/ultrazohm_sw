#ifdef TEST
#include <math.h>
#include <stddef.h>
#include "unity.h"
#include "uz_math_constants.h"
#include "uz_pmsm_flux_estimator.h"
#include "uz_pos_to_speed_pll.h"
#include "uz_codegen_pos_to_speed_pll_ert_rtw/uz_codegen_pos_to_speed_pll.h"

void test_nominal_signed_operation_at_10_kHz(void);
void test_nominal_signed_operation_at_20_kHz(void);

void setUp(void) {}
void tearDown(void) {}

struct operating_point {
	double frequency_Hz;
	double ld_H;
	double id_A;
	double iq_A;
};

struct sampling_config {
	float period_seconds;
	unsigned int samples_per_second;
};

struct dq_reference {
	double d;
	double q;
};

// The two conversions round independent binary64 stimuli at the float32 API boundary.
static uz_3ph_alphabeta_t stationary_input(struct dq_reference dq, double angle_rad) {
	const double cosine = cos(angle_rad);
	const double sine = sin(angle_rad);
	const double alpha = (dq.d * cosine) - (dq.q * sine);
	const double beta = (dq.d * sine) + (dq.q * cosine);
	const uz_3ph_alphabeta_t result = {
		.alpha = (float)alpha,
		.beta = (float)beta,
		.gamma = 0.0f
	};
	return result;
}

struct test_run {
	uz_pmsm_flux_estimator_t* estimator;
	struct sampling_config sampling;
};

static void check_operating_point(struct test_run run, struct operating_point motor) {
	const double lq_H = 0.00024;
	const double speed_rad_per_sec = 2.0 * UZ_PId * motor.frequency_Hz;
	const double psi_d_Vs = 0.020 + (motor.ld_H * motor.id_A);
	const double psi_q_Vs = lq_H * motor.iq_A;
	const struct dq_reference current_A = {motor.id_A, motor.iq_A};
	const struct dq_reference voltage_V = {
		(0.2715 * motor.id_A) - (speed_rad_per_sec * psi_q_Vs),
		(0.2715 * motor.iq_A) + (speed_rad_per_sec * psi_d_Vs)
	};
	const double active_Vs = psi_d_Vs - (lq_H * motor.id_A);
	const double expected_Vs = active_Vs * fabs(motor.frequency_Hz) / hypot(motor.frequency_Hz, 5.0);
	const unsigned int count = run.sampling.samples_per_second;
	double scored_samples = 0.0;
	const double period_seconds = run.sampling.period_seconds;
	double time_seconds = 0.0;
	double sum_angle_deg2 = 0.0;
	double sum_speed_error_rad2_per_sec2 = 0.0;
	double sum_flux_Vs = 0.0;
	uz_pmsm_flux_estimator_reset(run.estimator);
	for (unsigned int k = 0U; k < count; k++) {
		const double theta_rad = speed_rad_per_sec * time_seconds;
		const uz_pmsm_flux_estimator_output_t out = uz_pmsm_flux_estimator_step(run.estimator,
				stationary_input(voltage_V, theta_rad), stationary_input(current_A, theta_rad));
		TEST_ASSERT_TRUE((isfinite(out.theta_el_rad) != 0) && (isfinite(out.theta_raw_el_rad) != 0)
				&& (isfinite(out.omega_el_rad_per_sec) != 0) && (isfinite(out.pll_phase_error_rad) != 0)
				&& (isfinite(out.flux_magnitude_Vs) != 0) && (isfinite(out.flux_alphabeta_Vs.alpha) != 0)
				&& (isfinite(out.flux_alphabeta_Vs.beta) != 0) && (isfinite(out.flux_alphabeta_Vs.gamma) != 0));
		TEST_ASSERT_TRUE((out.theta_raw_el_rad >= 0.0f) && (out.theta_raw_el_rad < (2.0f * UZ_PIf)));
		TEST_ASSERT_TRUE((out.theta_el_rad >= 0.0f) && (out.theta_el_rad < (2.0f * UZ_PIf)));
		if (k >= (count / 2U)) {
			const double measured_rad = out.theta_el_rad;
			const double measured_speed_rad_per_sec = out.omega_el_rad_per_sec;
			const double measured_Vs = out.flux_magnitude_Vs;
			const double error_deg = remainder(measured_rad - theta_rad, 2.0 * UZ_PId) * 180.0 / UZ_PId;
			const double speed_error_rad_per_sec = measured_speed_rad_per_sec - speed_rad_per_sec;
			TEST_ASSERT_TRUE(out.is_valid);
			TEST_ASSERT_TRUE(fabs(error_deg) <= 0.5);
			sum_angle_deg2 += error_deg * error_deg;
			sum_speed_error_rad2_per_sec2 += speed_error_rad_per_sec * speed_error_rad_per_sec;
			sum_flux_Vs += measured_Vs;
			scored_samples += 1.0;
		}
		time_seconds += period_seconds;
	}
	TEST_ASSERT_TRUE(sqrt(sum_angle_deg2 / scored_samples) < 0.1);
	TEST_ASSERT_TRUE(sqrt(sum_speed_error_rad2_per_sec2 / scored_samples) < 0.5);
	TEST_ASSERT_TRUE(fabs((sum_flux_Vs / (scored_samples * expected_Vs)) - 1.0) <= 0.005);
}

static void check_sample_rate(struct sampling_config sampling) {
	const uz_pmsm_flux_estimator_config_t config = {
		.R_ph_Ohm = 0.2715f, .Lq_Henry = 0.00024f, .sampling_time_seconds = sampling.period_seconds,
		.cutoff_frequency_Hz = 5.0f, .pll_kp = 628.3185f, .pll_ki = 98696.044f,
		.minimum_omega_el_rad_per_sec = 62.832f, .minimum_flux_magnitude_Vs = 0.010f,
		.maximum_pll_phase_error_rad = 0.087266f, .acquisition_time_seconds = 0.020f
	};
	const struct test_run run = {uz_pmsm_flux_estimator_init(config), sampling};
	const struct operating_point points[] = {
		{50.0, 0.00024, 0.0, 5.0}, {-50.0, 0.00024, 0.0, -5.0},
		{300.0, 0.00016, 10.0, 5.0}, {-300.0, 0.00016, -10.0, -5.0}
	};
	for (size_t k = 0U; k < (sizeof(points) / sizeof(points[0])); k++) {
		check_operating_point(run, points[k]);
	}
}

void test_nominal_signed_operation_at_10_kHz(void) {
	check_sample_rate((struct sampling_config){100e-6f, 10000U});
}

void test_nominal_signed_operation_at_20_kHz(void) {
	check_sample_rate((struct sampling_config){50e-6f, 20000U});
}
#endif
