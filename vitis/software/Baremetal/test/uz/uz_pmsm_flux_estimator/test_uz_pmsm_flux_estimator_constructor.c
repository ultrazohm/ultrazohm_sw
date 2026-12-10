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

void test_invalid_configurations_leave_both_allocation_slots_available(void);

void setUp(void) {}
void tearDown(void) {}

void test_invalid_configurations_leave_both_allocation_slots_available(void) {
	const uz_pmsm_flux_estimator_config_t normal = {
		.R_ph_Ohm = 2.0f * UZ_PIf * 5.0f, .Lq_Henry = 1.0f,
		.sampling_time_seconds = 50e-6f, .cutoff_frequency_Hz = 5.0f,
		.pll_kp = 628.3185f, .pll_ki = 98696.044f,
		.minimum_omega_el_rad_per_sec = 0.01f, .minimum_flux_magnitude_Vs = 0.01f,
		.maximum_pll_phase_error_rad = 0.25f, .acquisition_time_seconds = 125e-6f
	};
	const uz_pmsm_flux_estimator_config_t fast = {
		.R_ph_Ohm = 1.5f, .Lq_Henry = 2.0f,
		.sampling_time_seconds = 0.125f, .cutoff_frequency_Hz = 0.5f,
		.pll_kp = 28.0f, .pll_ki = 204.8f,
		.minimum_omega_el_rad_per_sec = 0.01f, .minimum_flux_magnitude_Vs = 0.01f,
		.maximum_pll_phase_error_rad = 0.25f, .acquisition_time_seconds = 0.0f
	};
	const uz_3ph_alphabeta_t zero = {0.0f};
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
	const uz_pmsm_flux_estimator_t* motor = uz_pmsm_flux_estimator_init(normal);
	const uz_pmsm_flux_estimator_t* other = uz_pmsm_flux_estimator_init(fast);
	TEST_ASSERT_NOT_NULL(motor);
	TEST_ASSERT_NOT_NULL(other);
	TEST_ASSERT_TRUE(motor != other);
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_NOT_NULL(uz_pmsm_flux_estimator_init(normal)));
	TEST_ASSERT_FAIL_ASSERT(uz_pmsm_flux_estimator_reset(NULL));
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_FALSE(uz_pmsm_flux_estimator_step(NULL, zero, zero).is_valid));
}

#endif
