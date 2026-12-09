#ifdef TEST

#include <float.h>
#include <math.h>
#include <stddef.h>

#include "unity.h"
#include "uz_math_constants.h"

#include "uz_pos_to_speed_pll.h"
#include "uz_codegen_pos_to_speed_pll_ert_rtw/uz_codegen_pos_to_speed_pll.h"
#include "test_assert_with_exception.h"

#define FLOAT_TOLERANCE 1e-3f

struct uz_pos_to_speed_pll_config_t config = {
    .machine_polepairs = 2.0f,
    .kp_pll = 628.3185f,
    .ki_pll = 98696.0f,
    .sampling_time_in_seconds = 0.0001f
};

void setUp(void)
{
}

void tearDown(void)
{
}

void test_uz_pos_to_speed_pll_initialize(void)
{
    uz_pos_to_speed_pll_init(config);
}

void test_uz_pos_to_speed_pll_first_position_updates_next_speed(void);
void test_uz_pos_to_speed_pll_seed_and_advance_with_updated_config(void);
void test_uz_pos_to_speed_pll_zero_reset_after_operation_is_repeatable(void);
void test_uz_pos_to_speed_pll_wraps_forward_and_reverse(void);
void test_uz_pos_to_speed_pll_tiny_reverse_step_from_zero(void);
void test_uz_pos_to_speed_pll_reset_is_local_to_instance(void);
void test_uz_pos_to_speed_pll_rejects_invalid_seeds_before_changing_state(void);

void test_uz_pos_to_speed_pll_first_position_updates_next_speed(void) {
	uz_pos_to_speed_pll_t* pll = uz_pos_to_speed_pll_init(config);
	const float position_rad = 0.5f * UZ_PIf;
	const float expected_speed_rad_per_sec = config.ki_pll * config.sampling_time_in_seconds;

	uz_pos_to_speed_pll_step(pll, position_rad);
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 0.0f, uz_pos_to_speed_pll_get_omega_mech_si(pll));
	uz_pos_to_speed_pll_step(pll, position_rad);
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, expected_speed_rad_per_sec, uz_pos_to_speed_pll_get_omega_mech_si(pll));
}

static uz_pos_to_speed_pll_t* pll_for_reset_tests(void) {
	static uz_pos_to_speed_pll_t* pll = NULL;
	if (pll == NULL) {
		pll = uz_pos_to_speed_pll_init(config);
	}
	uz_pos_to_speed_pll_set_config(pll, config);
	return pll;
}

void test_uz_pos_to_speed_pll_seed_and_advance_with_updated_config(void) {
	uz_pos_to_speed_pll_t* pll = pll_for_reset_tests();
	struct uz_pos_to_speed_pll_config_t updated = {
		.machine_polepairs = 3.0f, .kp_pll = 30.0f, .ki_pll = 80.0f, .sampling_time_in_seconds = 0.002f
	};
	uz_pos_to_speed_pll_set_config(pll, updated);
	uz_pos_to_speed_pll_reset(pll, 0.75f, -5.0f);
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 0.75f, uz_pos_to_speed_pll_get_position_rad(pll));
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, -5.0f, uz_pos_to_speed_pll_get_omega_mech_si(pll));
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, -15.0f, uz_pos_to_speed_pll_get_omega_el_si(pll));

	// sin(pi/6) = 0.5. The angle advances by (30 * 0.5 - 5) * 0.002 rad.
	uz_pos_to_speed_pll_step(pll, 0.75f + UZ_PIf / 6.0f);
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 0.77f, uz_pos_to_speed_pll_get_position_rad(pll));
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, -5.0f, uz_pos_to_speed_pll_get_omega_mech_si(pll));
	uz_pos_to_speed_pll_step(pll, 0.77f);
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, -4.92f, uz_pos_to_speed_pll_get_omega_mech_si(pll));
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, -14.76f, uz_pos_to_speed_pll_get_omega_el_si(pll));
}

void test_uz_pos_to_speed_pll_zero_reset_after_operation_is_repeatable(void) {
	uz_pos_to_speed_pll_t* pll = pll_for_reset_tests();
	uz_pos_to_speed_pll_reset(pll, 1.0f, 20.0f);
	uz_pos_to_speed_pll_step(pll, 1.5f);
	for (unsigned int repeat = 0U; repeat < 2U; repeat++) {
		uz_pos_to_speed_pll_reset(pll, 0.0f, 0.0f);
		TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, uz_pos_to_speed_pll_get_position_rad(pll));
		TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, uz_pos_to_speed_pll_get_omega_mech_si(pll));
		TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, uz_pos_to_speed_pll_get_omega_el_si(pll));
		uz_pos_to_speed_pll_step(pll, 0.0f);
		TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, uz_pos_to_speed_pll_get_position_rad(pll));
	}
}

void test_uz_pos_to_speed_pll_wraps_forward_and_reverse(void) {
	uz_pos_to_speed_pll_t* pll = pll_for_reset_tests();
	const float turn_rad = 2.0f * UZ_PIf;
	const float upper_seed_rad = nextafterf(turn_rad, 0.0f);
	uz_pos_to_speed_pll_reset(pll, upper_seed_rad, 100.0f);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, upper_seed_rad, uz_pos_to_speed_pll_get_position_rad(pll));
	uz_pos_to_speed_pll_step(pll, upper_seed_rad);
	const float forward_rad = uz_pos_to_speed_pll_get_position_rad(pll);
	TEST_ASSERT_TRUE((forward_rad >= 0.0f) && (forward_rad < turn_rad));
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, upper_seed_rad - turn_rad + 0.01f, forward_rad);

	uz_pos_to_speed_pll_reset(pll, 0.0f, -100.0f);
	uz_pos_to_speed_pll_step(pll, 0.0f);
	const float reverse_rad = uz_pos_to_speed_pll_get_position_rad(pll);
	TEST_ASSERT_TRUE((reverse_rad >= 0.0f) && (reverse_rad < turn_rad));
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, turn_rad - 0.01f, reverse_rad);
}

void test_uz_pos_to_speed_pll_tiny_reverse_step_from_zero(void) {
	uz_pos_to_speed_pll_t* pll = pll_for_reset_tests();
	const float speed_rad_per_sec = -0.0001f;
	uz_pos_to_speed_pll_reset(pll, 0.0f, speed_rad_per_sec);
	uz_pos_to_speed_pll_step(pll, 0.0f);
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.0f, uz_pos_to_speed_pll_get_position_rad(pll));
	TEST_ASSERT_FLOAT_WITHIN(0.0f, speed_rad_per_sec, uz_pos_to_speed_pll_get_omega_mech_si(pll));
	const float electrical_speed_rad_per_sec = speed_rad_per_sec * config.machine_polepairs;
	TEST_ASSERT_FLOAT_WITHIN(0.0f, electrical_speed_rad_per_sec, uz_pos_to_speed_pll_get_omega_el_si(pll));

	// The zero phase error on the first step leaves the integral speed at the seed.
	uz_pos_to_speed_pll_t* reference = uz_pos_to_speed_pll_init(config);
	uz_pos_to_speed_pll_reset(reference, 0.0f, speed_rad_per_sec);
	for (unsigned int sample = 0U; sample < 2U; sample++) {
		uz_pos_to_speed_pll_step(pll, 0.01f);
		uz_pos_to_speed_pll_step(reference, 0.01f);
		TEST_ASSERT_FLOAT_WITHIN(1e-9f, uz_pos_to_speed_pll_get_position_rad(reference), uz_pos_to_speed_pll_get_position_rad(pll));
		TEST_ASSERT_FLOAT_WITHIN(1e-7f, uz_pos_to_speed_pll_get_omega_mech_si(reference), uz_pos_to_speed_pll_get_omega_mech_si(pll));
		TEST_ASSERT_FLOAT_WITHIN(1e-7f, uz_pos_to_speed_pll_get_omega_el_si(reference), uz_pos_to_speed_pll_get_omega_el_si(pll));
	}
}

void test_uz_pos_to_speed_pll_reset_is_local_to_instance(void) {
	uz_pos_to_speed_pll_t* first = pll_for_reset_tests();
	uz_pos_to_speed_pll_t* second = uz_pos_to_speed_pll_init(config);
	uz_pos_to_speed_pll_reset(first, 1.0f, 10.0f);
	uz_pos_to_speed_pll_reset(second, 2.0f, -20.0f);
	uz_pos_to_speed_pll_step(second, 2.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 1.0f, uz_pos_to_speed_pll_get_position_rad(first));
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 20.0f, uz_pos_to_speed_pll_get_omega_el_si(first));
	uz_pos_to_speed_pll_step(first, 1.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 1.001f, uz_pos_to_speed_pll_get_position_rad(first));
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 1.998f, uz_pos_to_speed_pll_get_position_rad(second));
}

void test_uz_pos_to_speed_pll_rejects_invalid_seeds_before_changing_state(void) {
	uz_pos_to_speed_pll_t* pll = pll_for_reset_tests();
	uz_pos_to_speed_pll_reset(pll, 0.5f, 7.0f);
	TEST_ASSERT_FAIL_ASSERT(TEST_ASSERT_TRUE(isfinite(uz_pos_to_speed_pll_get_position_rad(NULL)) != 0));
	TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_reset(NULL, 0.0f, 0.0f));
	const float invalid_angles[] = {-0.1f, 2.0f * UZ_PIf, NAN, INFINITY, -INFINITY};
	for (size_t i = 0U; i < sizeof(invalid_angles) / sizeof(invalid_angles[0]); i++) {
		TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_reset(pll, invalid_angles[i], 0.0f));
	}
	const float invalid_speeds[] = {NAN, INFINITY, -INFINITY, FLT_MAX, -FLT_MAX};
	for (size_t i = 0U; i < sizeof(invalid_speeds) / sizeof(invalid_speeds[0]); i++) {
		TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_reset(pll, 1.0f, invalid_speeds[i]));
	}
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 0.5f, uz_pos_to_speed_pll_get_position_rad(pll));
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 7.0f, uz_pos_to_speed_pll_get_omega_mech_si(pll));
	TEST_ASSERT_FLOAT_WITHIN(0.0f, 14.0f, uz_pos_to_speed_pll_get_omega_el_si(pll));
	uz_pos_to_speed_pll_step(pll, 0.5f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5007f, uz_pos_to_speed_pll_get_position_rad(pll));
	TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 7.0f, uz_pos_to_speed_pll_get_omega_mech_si(pll));
}

void test_uz_pos_to_speed_pll_set_config_assertions(void)
{
    uz_pos_to_speed_pll_t* test_instance = uz_pos_to_speed_pll_init(config);

    config.machine_polepairs = 0.0f;
    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_set_config(test_instance, config));
    config.machine_polepairs = 2.0f;
    config.kp_pll = -42.0f;
    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_set_config(test_instance, config));
    config.kp_pll = 628.3185f;
    config.ki_pll = -42.0f;
    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_set_config(test_instance, config));
    config.ki_pll = 98696.0f;
    config.sampling_time_in_seconds = 0.0f;
    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_set_config(test_instance, config));
    config.sampling_time_in_seconds = 0.0001f;
}

void test_uz_pos_to_speed_pll_get_functions_argument_null(void)
{
    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_get_omega_mech_si(NULL));
    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_get_omega_el_si(NULL));
}

void test_uz_pos_to_speed_pll_violate_input_boundaries_of_step(void)
{
    uz_pos_to_speed_pll_t* test_instance = uz_pos_to_speed_pll_init(config);
    float position_mech_SI_input_too_high = 6.290f;
    float position_mech_SI_input_too_low = -0.001f;

    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_step(test_instance, position_mech_SI_input_too_low));
    TEST_ASSERT_FAIL_ASSERT(uz_pos_to_speed_pll_step(test_instance, position_mech_SI_input_too_high));
}

void test_uz_pos_to_speed_pll_step_test(void)
{
    uz_pos_to_speed_pll_t* test_instance = uz_pos_to_speed_pll_init(config);

    float position_mech_SI_input = 0.0f;
    float output_omega_mech = 0.0f;
    float output_omega_el = 0.0f;
    // step 1
    uz_pos_to_speed_pll_step(test_instance, position_mech_SI_input);
    output_omega_mech = uz_pos_to_speed_pll_get_omega_mech_si(test_instance);
    output_omega_el = uz_pos_to_speed_pll_get_omega_el_si(test_instance);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 0.0f, output_omega_mech);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 0.0f, output_omega_el);
    // step 2
    position_mech_SI_input = 3.142e-2f;
    uz_pos_to_speed_pll_step(test_instance, position_mech_SI_input);
    output_omega_mech = uz_pos_to_speed_pll_get_omega_mech_si(test_instance);
    output_omega_el = uz_pos_to_speed_pll_get_omega_el_si(test_instance);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 0.0f, output_omega_mech);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 0.0f, output_omega_el);
    // step 3
    position_mech_SI_input = 6.283e-2f;
    uz_pos_to_speed_pll_step(test_instance, position_mech_SI_input);
    output_omega_mech = uz_pos_to_speed_pll_get_omega_mech_si(test_instance);
    output_omega_el = uz_pos_to_speed_pll_get_omega_el_si(test_instance);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 3.1e-1f, output_omega_mech);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 6.2e-1f, output_omega_el);

    // step 4
    position_mech_SI_input = 9.425e-2f;
    uz_pos_to_speed_pll_step(test_instance, position_mech_SI_input);
    output_omega_mech = uz_pos_to_speed_pll_get_omega_mech_si(test_instance);
    output_omega_el = uz_pos_to_speed_pll_get_omega_el_si(test_instance);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 9.103e-1f, output_omega_mech);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 1.821f, output_omega_el);    

    // step 5
    position_mech_SI_input = 1.257e-1f;
    uz_pos_to_speed_pll_step(test_instance, position_mech_SI_input);
    output_omega_mech = uz_pos_to_speed_pll_get_omega_mech_si(test_instance);
    output_omega_el = uz_pos_to_speed_pll_get_omega_el_si(test_instance);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 1.782f, output_omega_mech);
    TEST_ASSERT_FLOAT_WITHIN(FLOAT_TOLERANCE, 3.564f, output_omega_el);     
}
#endif // TEST