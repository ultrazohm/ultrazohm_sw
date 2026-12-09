/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_INCLINED_SINE_JERK_FREE_H
#define UZ_INCLINED_SINE_JERK_FREE_H

/* Normalized dwell-to-dwell motion law "inclined sine" (geneigte Sinuslinie, Helling-Bestehorn):
 *
 *   f(z)   = z - sin(2 pi z) / (2 pi)
 *   f'(z)  = 1 - cos(2 pi z)
 *   f''(z) = 2 pi sin(2 pi z)
 *
 * z runs from 0 to 1, f from 0 to 1. First and second derivative are zero at both ends, so a signal
 * that follows the law leaves and reaches its dwell without a step in its value, in its rate of
 * change or in the derivative of that rate: for a position this is a motion without impact and
 * without jerk step (stoss- und ruckfrei, VDI 2143). The functions keep no state. */

/**
 * @brief Value f(z) of the inclined sine.
 *
 * @param z Normalized progress. Values below 0 give 0, values above 1 give 1.
 * @return float f(z), from 0 to 1.
 */
float uz_inclined_sine_jerk_free_value(float z);

/**
 * @brief First derivative f'(z) of the inclined sine with respect to z.
 *
 * @param z Normalized progress. Outside of 0 to 1 the result is 0 (dwell).
 * @return float f'(z), from 0 to 2 with the maximum at z = 0.5.
 */
float uz_inclined_sine_jerk_free_first_derivative(float z);

/**
 * @brief Second derivative f''(z) of the inclined sine with respect to z.
 *
 * @param z Normalized progress. Outside of 0 to 1 the result is 0 (dwell).
 * @return float f''(z), from -2 pi to 2 pi with the extrema at z = 0.25 and z = 0.75.
 */
float uz_inclined_sine_jerk_free_second_derivative(float z);

/**
 * @brief Transition from one value to another along the inclined sine.
 *
 * Returns start_value before the transition, end_value after it, and
 * start_value + (end_value - start_value) * f(elapsed_time_s / transition_time_s) in between.
 *
 * @param start_value Value at the start of the transition.
 * @param end_value Value at the end of the transition.
 * @param elapsed_time_s Time since the start of the transition in seconds.
 * @param transition_time_s Duration of the transition in seconds. Must be greater than 0.
 * @return float Value of the transition at elapsed_time_s.
 */
float uz_inclined_sine_jerk_free_transition(float start_value, float end_value, float elapsed_time_s, float transition_time_s);

#endif // UZ_INCLINED_SINE_JERK_FREE_H
