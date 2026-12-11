/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_inclined_sine_jerk_free.h"
#include <math.h>
#include <stdbool.h>
#include "../uz_HAL.h"
#include "../uz_math_constants.h"

static bool uz_inclined_sine_jerk_free_is_in_motion(float z);

static bool uz_inclined_sine_jerk_free_is_in_motion(float z)
{
    return (z > 0.0f) && (z < 1.0f);
}

float uz_inclined_sine_jerk_free_value(float z)
{
    float value = 0.0f;
    if (z >= 1.0f)
    {
        value = 1.0f;
    }
    else if (z > 0.0f)
    {
        value = z - (sinf(2.0f * UZ_PIf * z) / (2.0f * UZ_PIf));
    }
    else
    {
        // Dwell before the motion, also for a z that is not a number.
    }
    return value;
}

float uz_inclined_sine_jerk_free_first_derivative(float z)
{
    float derivative = 0.0f;
    if (uz_inclined_sine_jerk_free_is_in_motion(z))
    {
        derivative = 1.0f - cosf(2.0f * UZ_PIf * z);
    }
    return derivative;
}

float uz_inclined_sine_jerk_free_second_derivative(float z)
{
    float derivative = 0.0f;
    if (uz_inclined_sine_jerk_free_is_in_motion(z))
    {
        derivative = 2.0f * UZ_PIf * sinf(2.0f * UZ_PIf * z);
    }
    return derivative;
}

float uz_inclined_sine_jerk_free_transition(float start_value, float end_value, float elapsed_time_s, float transition_time_s)
{
    uz_assert(transition_time_s > 0.0f);
    const float z = elapsed_time_s / transition_time_s;
    return start_value + ((end_value - start_value) * uz_inclined_sine_jerk_free_value(z));
}
