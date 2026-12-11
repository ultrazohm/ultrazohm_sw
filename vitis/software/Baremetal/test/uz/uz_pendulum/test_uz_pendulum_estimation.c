#ifdef TEST

#include "unity.h"
#include <math.h>
#include "uz_pendulum_estimation.h"
#include "uz_pendulum_params.h"
TEST_SOURCE_FILE("uz_pendulum_estimation.c")

#define DT 1.0e-4f
#define PI_F 3.14159265358979f

static struct uz_pendulum_estimation est;
static struct uz_pendulum_raw raw;

void setUp(void) {
	uz_pendulum_estimation_init(&est, DT);
	raw = (struct uz_pendulum_raw){0};
}

void tearDown(void) {}

/* Cart moves by `counts` (positive or negative) one count per ISR, the IP counter wraps modulo 2000. */
static void move_cart(int32_t counts) {
	const int32_t step = (counts > 0) ? 1 : -1;
	for (int32_t i = 0; i != counts; i += step) {
		raw.cart_count = (uint32_t)(((int32_t)raw.cart_count + step + 2000) % 2000);
		uz_pendulum_estimation_update(&est, &raw);
	}
}

void test_counter_wraps_forward_and_backward_without_jump(void) {
	raw.cart_count = 1990U;
	uz_pendulum_estimation_update(&est, &raw); /* first sample defines x = 0 */
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, 0.0f, est.state.x);
	move_cart(30); /* crosses the period boundary 1999 -> 0 */
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, 30.0f * 0.005f / 2000.0f, est.state.x);
	move_cart(-60);
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, -30.0f * 0.005f / 2000.0f, est.state.x);
}

void test_cart_travels_several_periods(void) {
	uz_pendulum_estimation_update(&est, &raw);
	move_cart(2000 * 20 + 500); /* 20.25 periods = 101.25 mm */
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.10125f, est.state.x);
}

void test_counter_reset_at_first_index_is_not_a_motion(void) {
	raw.cart_count = 700U;
	uz_pendulum_estimation_update(&est, &raw);
	move_cart(100); /* count 800, x = 100 counts */
	/* IP core resets the counter at the index: count jumps 800 -> 3 (index passed 3 counts ago) */
	raw.cart_count = 3U;
	raw.cart_index = true;
	uz_pendulum_estimation_update(&est, &raw);
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, 100.0f * 0.005f / 2000.0f, est.state.x);
	TEST_ASSERT_TRUE(est.cart.index_known);
	move_cart(10);
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, 110.0f * 0.005f / 2000.0f, est.state.x);
}

void test_impossible_jump_is_discarded_and_counted(void) {
	uz_pendulum_estimation_update(&est, &raw);
	raw.cart_count = 900U; /* 900 counts in 0.1 ms = 22 m/s */
	uz_pendulum_estimation_update(&est, &raw);
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, 0.0f, est.state.x);
	TEST_ASSERT_EQUAL_UINT32(1U, est.cart.glitches);
}

void test_set_x_zero_and_auto_home_value(void) {
	uz_pendulum_estimation_update(&est, &raw);
	move_cart(4000);
	uz_pendulum_estimation_set_x(&est, 0.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-7f, 0.0f, est.state.x);
	TEST_ASSERT_TRUE(est.zeroed);
	move_cart(2000);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.005f, est.state.x);
	uz_pendulum_estimation_set_x(&est, -0.425f);
	uz_pendulum_estimation_update(&est, &raw);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -0.425f, est.state.x);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -0.425f, est.state.x_motor);
}

void test_theta_starts_hanging_and_wraps(void) {
	raw.pendulum_count = 12345U;
	uz_pendulum_estimation_update(&est, &raw);
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, PI_F, fabsf(est.state.theta));
	/* +quarter turn: hanging + pi/2 -> wrapped to -pi/2 */
	for (uint32_t i = 0U; i < 5000U; i++) {
		raw.pendulum_count = (raw.pendulum_count + 1U) % 20000U;
		uz_pendulum_estimation_update(&est, &raw);
	}
	TEST_ASSERT_FLOAT_WITHIN(1e-3f, -PI_F / 2.0f, est.state.theta);
	/* another quarter: upright = 0 */
	for (uint32_t i = 0U; i < 5000U; i++) {
		raw.pendulum_count = (raw.pendulum_count + 1U) % 20000U;
		uz_pendulum_estimation_update(&est, &raw);
	}
	TEST_ASSERT_FLOAT_WITHIN(1e-3f, 0.0f, est.state.theta);
}

void test_set_theta_hanging(void) {
	uz_pendulum_estimation_update(&est, &raw);
	for (uint32_t i = 0U; i < 1000U; i++) {
		raw.pendulum_count = (raw.pendulum_count + 1U) % 20000U;
		uz_pendulum_estimation_update(&est, &raw);
	}
	TEST_ASSERT_TRUE(fabsf(est.state.theta) < 3.0f);
	uz_pendulum_estimation_set_theta_hanging(&est);
	uz_pendulum_estimation_update(&est, &raw);
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, PI_F, fabsf(est.state.theta));
	TEST_ASSERT_TRUE(est.theta_zeroed);
}

void test_cart_speed_estimate(void) {
	uz_pendulum_estimation_update(&est, &raw);
	/* 2 counts per ISR = 2 * 2.5 um / 0.1 ms = 0.05 m/s */
	for (uint32_t i = 0U; i < 400U; i++) {
		raw.cart_count = (raw.cart_count + 2U) % 2000U;
		uz_pendulum_estimation_update(&est, &raw);
	}
	TEST_ASSERT_FLOAT_WITHIN(1e-3f, 0.05f, est.state.x_dot);
}

void test_theta_speed_is_continuous_across_wrap(void) {
	raw.pendulum_count = 0U;
	uz_pendulum_estimation_update(&est, &raw);
	/* 10 counts per ISR = 10 * 2pi/20000 / 1e-4 = 31.4 rad/s through the upright position (wrap at +-pi) */
	for (uint32_t i = 0U; i < 1200U; i++) {
		raw.pendulum_count = (raw.pendulum_count + 10U) % 20000U;
		uz_pendulum_estimation_update(&est, &raw);
	}
	TEST_ASSERT_FLOAT_WITHIN(0.05f, 31.4159f, est.state.theta_dot);
}

void test_motor_position_and_plausibility(void) {
	uz_pendulum_estimation_update(&est, &raw);
	/* one motor revolution = 1024 counts = 78 mm; linear encoder 78 mm = 31200 counts */
	for (uint32_t i = 0U; i < 1024U; i++) {
		raw.motor_count = (raw.motor_count + 1U) % 1024U;
		uz_pendulum_estimation_update(&est, &raw);
	}
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.078f, est.state.x_motor);
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.078f, uz_pendulum_estimation_plausibility_error(&est));
	move_cart(31200);
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, uz_pendulum_estimation_plausibility_error(&est));
}

void test_motor_electrical_angle_and_index_shift(void) {
	raw.motor_count = 100U;
	uz_pendulum_estimation_update(&est, &raw);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, uz_pendulum_estimation_theta_el_raw(&est));
	/* 1024/3 counts = one electrical period */
	for (uint32_t i = 0U; i < 64U; i++) {
		raw.motor_count++;
		uz_pendulum_estimation_update(&est, &raw);
	}
	const float expected = 3.0f * 64.0f * 2.0f * PI_F / 1024.0f;
	TEST_ASSERT_FLOAT_WITHIN(1e-4f, expected, uz_pendulum_estimation_theta_el_raw(&est));
	/* index found: counter reset to 0 at the index; the boot-frame angle stays continuous */
	raw.motor_count = 0U;
	raw.motor_index = true;
	uz_pendulum_estimation_update(&est, &raw);
	TEST_ASSERT_TRUE(uz_pendulum_estimation_motor_index_known(&est));
	TEST_ASSERT_FLOAT_WITHIN(1e-4f, expected, uz_pendulum_estimation_theta_el_raw(&est));
	/* raw angle in the index frame = boot angle - shift = 0 at the index */
	const float index_frame = uz_pendulum_wrap_2pi(uz_pendulum_estimation_theta_el_raw(&est) - uz_pendulum_estimation_motor_index_shift_el(&est));
	TEST_ASSERT_TRUE((index_frame < 1e-4f) || (index_frame > 2.0f * PI_F - 1e-4f));
}

void test_wrap_helpers(void) {
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, PI_F, uz_pendulum_wrap_pi(PI_F));
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, PI_F, uz_pendulum_wrap_pi(-PI_F));
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, -PI_F / 2.0f, uz_pendulum_wrap_pi(3.0f * PI_F / 2.0f));
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.5f, uz_pendulum_wrap_2pi(0.5f + 4.0f * PI_F));
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, 2.0f * PI_F - 0.5f, uz_pendulum_wrap_2pi(-0.5f));
}

#endif // TEST
