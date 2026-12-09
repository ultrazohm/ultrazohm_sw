#ifdef TEST

#include "unity.h"

#include "uz_inclined_sine_jerk_free.h"
#include "test_assert_with_exception.h"
#include <math.h>
#include "uz_math_constants.h"

void setUp(void)
{
}

void tearDown(void)
{
}

void test_uz_inclined_sine_jerk_free_value_runs_from_zero_to_one(void)
{
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_value(0.0f));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, uz_inclined_sine_jerk_free_value(1.0f));
    // Point symmetry about (0.5, 0.5).
    TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 0.5f, uz_inclined_sine_jerk_free_value(0.5f));
    // f(0.25) = 0.25 - 1 / (2 pi), f(0.75) = 0.75 + 1 / (2 pi).
    TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 0.25f - (1.0f / (2.0f * UZ_PIf)), uz_inclined_sine_jerk_free_value(0.25f));
    TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 0.75f + (1.0f / (2.0f * UZ_PIf)), uz_inclined_sine_jerk_free_value(0.75f));
}

void test_uz_inclined_sine_jerk_free_value_dwells_outside_of_the_motion(void)
{
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_value(-0.3f));
    TEST_ASSERT_EQUAL_FLOAT(1.0f, uz_inclined_sine_jerk_free_value(1.7f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_value(NAN));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_first_derivative(-0.3f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_first_derivative(1.7f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_second_derivative(-0.3f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_second_derivative(1.7f));
}

void test_uz_inclined_sine_jerk_free_value_rises_monotonically(void)
{
    float previous = 0.0f;
    for (int step = 1; step <= 1000; step++)
    {
        const float value = uz_inclined_sine_jerk_free_value((float)step / 1000.0f);
        TEST_ASSERT_TRUE(value >= previous);
        previous = value;
    }
}

void test_uz_inclined_sine_jerk_free_derivatives_are_zero_at_both_ends(void)
{
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_first_derivative(0.0f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_first_derivative(1.0f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_second_derivative(0.0f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_inclined_sine_jerk_free_second_derivative(1.0f));
    // No step next to the ends either.
    TEST_ASSERT_FLOAT_WITHIN(1.0e-4f, 0.0f, uz_inclined_sine_jerk_free_first_derivative(0.001f));
    TEST_ASSERT_FLOAT_WITHIN(1.0e-4f, 0.0f, uz_inclined_sine_jerk_free_first_derivative(0.999f));
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 0.0f, uz_inclined_sine_jerk_free_second_derivative(0.001f));
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 0.0f, uz_inclined_sine_jerk_free_second_derivative(0.999f));
}

void test_uz_inclined_sine_jerk_free_derivative_extrema(void)
{
    // Characteristic values of the law: Cv = 2, Ca = 2 pi.
    TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 2.0f, uz_inclined_sine_jerk_free_first_derivative(0.5f));
    TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, 2.0f * UZ_PIf, uz_inclined_sine_jerk_free_second_derivative(0.25f));
    TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, -2.0f * UZ_PIf, uz_inclined_sine_jerk_free_second_derivative(0.75f));
    TEST_ASSERT_FLOAT_WITHIN(1.0e-5f, 0.0f, uz_inclined_sine_jerk_free_second_derivative(0.5f));
}

void test_uz_inclined_sine_jerk_free_derivatives_match_the_difference_quotients(void)
{
    const float h = 1.0e-2f;
    for (int step = 5; step <= 95; step += 5)
    {
        const float z = (float)step / 100.0f;
        const float slope = (uz_inclined_sine_jerk_free_value(z + h) - uz_inclined_sine_jerk_free_value(z - h)) / (2.0f * h);
        TEST_ASSERT_FLOAT_WITHIN(2.0e-3f, slope, uz_inclined_sine_jerk_free_first_derivative(z));
        const float curvature = (uz_inclined_sine_jerk_free_first_derivative(z + h) - uz_inclined_sine_jerk_free_first_derivative(z - h)) / (2.0f * h);
        TEST_ASSERT_FLOAT_WITHIN(1.0e-2f, curvature, uz_inclined_sine_jerk_free_second_derivative(z));
    }
}

void test_uz_inclined_sine_jerk_free_transition_between_two_values(void)
{
    // From 1.5 to -1.5 in 0.5 s.
    TEST_ASSERT_EQUAL_FLOAT(1.5f, uz_inclined_sine_jerk_free_transition(1.5f, -1.5f, 0.0f, 0.5f));
    TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, 0.0f, uz_inclined_sine_jerk_free_transition(1.5f, -1.5f, 0.25f, 0.5f));
    TEST_ASSERT_EQUAL_FLOAT(-1.5f, uz_inclined_sine_jerk_free_transition(1.5f, -1.5f, 0.5f, 0.5f));
    const float quarter = 1.5f - (3.0f * (0.25f - (1.0f / (2.0f * UZ_PIf))));
    TEST_ASSERT_FLOAT_WITHIN(1.0e-6f, quarter, uz_inclined_sine_jerk_free_transition(1.5f, -1.5f, 0.125f, 0.5f));
    // Dwell before and after the transition.
    TEST_ASSERT_EQUAL_FLOAT(1.5f, uz_inclined_sine_jerk_free_transition(1.5f, -1.5f, -1.0f, 0.5f));
    TEST_ASSERT_EQUAL_FLOAT(-1.5f, uz_inclined_sine_jerk_free_transition(1.5f, -1.5f, 2.0f, 0.5f));
    // A transition between equal values stays there.
    TEST_ASSERT_EQUAL_FLOAT(0.7f, uz_inclined_sine_jerk_free_transition(0.7f, 0.7f, 0.2f, 0.5f));
}

void test_uz_inclined_sine_jerk_free_transition_needs_a_positive_duration(void)
{
    TEST_ASSERT_FAIL_ASSERT(uz_inclined_sine_jerk_free_transition(0.0f, 1.0f, 0.1f, 0.0f));
    TEST_ASSERT_FAIL_ASSERT(uz_inclined_sine_jerk_free_transition(0.0f, 1.0f, 0.1f, -0.5f));
}

#endif // TEST
