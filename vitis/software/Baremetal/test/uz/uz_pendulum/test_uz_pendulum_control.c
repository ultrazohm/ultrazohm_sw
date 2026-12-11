#ifdef TEST

#include "unity.h"
#include <math.h>
#include "uz_pendulum_control.h"
#include "uz_pendulum_params.h"
TEST_SOURCE_FILE("uz_pendulum_control.c")
TEST_SOURCE_FILE("uz_pendulum_estimation.c")

#define DT 1.0e-4f
#define PI_F 3.14159265358979f

static struct uz_pendulum_catch catch_controller;
static const struct uz_pendulum_catch_config config = {
        .kp_pos = 4.0f, .v_max = 0.4f, .k_angle = 0.3f, .kp_v = 8.0f, .ki_v = 40.0f, .iq_max = 4.0f};

void setUp(void) {
	uz_pendulum_catch_init(&catch_controller, config, DT);
}

void tearDown(void) {}

static struct uz_pendulum_state hanging_at(float x) {
	struct uz_pendulum_state s = {0};
	s.x = x;
	s.theta = PI_F;
	return s;
}

void test_observation_matches_contract(void) {
	struct uz_pendulum_state s = {.x = 0.175f, .x_dot = -1.5f, .theta = PI_F / 2.0f, .theta_dot = 7.5f};
	float obs[6];
	uz_pendulum_observe(&s, -0.25f, obs);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 1.0f, obs[0]);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, obs[1]);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5f, obs[2]);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -0.5f, obs[3]);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5f, obs[4]);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -0.25f, obs[5]);
}

void test_observation_hanging(void) {
	struct uz_pendulum_state s = hanging_at(0.0f);
	float obs[6];
	uz_pendulum_observe(&s, 0.0f, obs);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, obs[0]);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -1.0f, obs[1]);
}

void test_catch_pushes_towards_reference(void) {
	struct uz_pendulum_state left = hanging_at(-0.1f);
	TEST_ASSERT_TRUE(uz_pendulum_catch_step(&catch_controller, &left, 0.0f) > 0.0f);
	uz_pendulum_catch_reset(&catch_controller);
	struct uz_pendulum_state right = hanging_at(0.1f);
	TEST_ASSERT_TRUE(uz_pendulum_catch_step(&catch_controller, &right, 0.0f) < 0.0f);
}

void test_catch_brakes_a_moving_cart(void) {
	struct uz_pendulum_state s = hanging_at(0.0f);
	s.x_dot = 0.5f;
	TEST_ASSERT_TRUE(uz_pendulum_catch_step(&catch_controller, &s, 0.0f) < 0.0f);
}

void test_catch_damping_moves_cart_towards_the_bob(void) {
	/* theta slightly below pi: sin(theta) > 0, bob at +x relative to the cart -> v_ref > 0 */
	struct uz_pendulum_state s = hanging_at(0.0f);
	s.theta = PI_F - 0.2f;
	(void)uz_pendulum_catch_step(&catch_controller, &s, 0.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.3f * sinf(PI_F - 0.2f), catch_controller.v_ref);
}

void test_catch_output_is_limited_and_integrator_does_not_wind_up(void) {
	struct uz_pendulum_state far = hanging_at(-0.3f);
	float iq = 0.0f;
	for (uint32_t i = 0U; i < 100000U; i++) {
		iq = uz_pendulum_catch_step(&catch_controller, &far, 0.0f);
	}
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 4.0f, iq);
	TEST_ASSERT_TRUE(catch_controller.integral <= 4.0f);
	/* reference reached and moving: output reverses quickly */
	struct uz_pendulum_state there = hanging_at(0.0f);
	there.x_dot = 0.4f;
	TEST_ASSERT_TRUE(uz_pendulum_catch_step(&catch_controller, &there, 0.0f) < 1.0f);
}

void test_speed_pi_sign(void) {
	struct uz_pendulum_speed_pi pi;
	uz_pendulum_speed_pi_init(&pi, UZ_PENDULUM_SPEED_KP, UZ_PENDULUM_SPEED_KI, 4.0f, DT);
	TEST_ASSERT_TRUE(uz_pendulum_speed_pi_step(&pi, 500.0f, 0.0f) > 0.0f);
	TEST_ASSERT_TRUE(uz_pendulum_speed_pi_step(&pi, -500.0f, 0.0f) < 0.0f);
}

void test_home_detects_stall_at_the_end_stop(void) {
	struct uz_pendulum_home home;
	uz_pendulum_home_start(&home, DT, 1.0f);
	struct uz_pendulum_state s = hanging_at(0.0f);
	/* moving at the home speed: no stall */
	s.x_dot = -UZ_PENDULUM_HOME_SPEED;
	for (uint32_t i = 0U; i < 20000U; i++) {
		float iq = uz_pendulum_home_step(&home, &catch_controller, &s);
		TEST_ASSERT_TRUE(fabsf(iq) <= 1.0f + 1e-6f);
	}
	TEST_ASSERT_EQUAL(UZ_PENDULUM_HOME_PUSH, home.state);
	/* end stop: speed 0 -> the integrator pushes to the limit, then stall */
	s.x_dot = 0.0f;
	for (uint32_t i = 0U; (i < 30000U) && (home.state == UZ_PENDULUM_HOME_PUSH); i++) {
		(void)uz_pendulum_home_step(&home, &catch_controller, &s);
	}
	TEST_ASSERT_EQUAL(UZ_PENDULUM_HOME_DONE, home.state);
}

void test_home_times_out(void) {
	struct uz_pendulum_home home;
	uz_pendulum_home_start(&home, 0.01f, 1.0f);
	struct uz_pendulum_state s = hanging_at(0.0f);
	s.x_dot = -UZ_PENDULUM_HOME_SPEED;
	for (uint32_t i = 0U; (i < 10000U) && (home.state == UZ_PENDULUM_HOME_PUSH); i++) {
		(void)uz_pendulum_home_step(&home, &catch_controller, &s);
	}
	TEST_ASSERT_EQUAL(UZ_PENDULUM_HOME_FAILED, home.state);
}

void test_safety_checks(void) {
	struct uz_pendulum_safety_inputs in = {.x = 0.0f, .v_dc = 48.0f, .power_on = true, .position_limits_active = true};
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_NONE, uz_pendulum_safety_check(&in));
	in.x = 0.44f;
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_X_HARD, uz_pendulum_safety_check(&in));
	in.position_limits_active = false; /* auto-home */
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_NONE, uz_pendulum_safety_check(&in));
	in.power_on = false;
	in.position_limits_active = true;
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_NONE, uz_pendulum_safety_check(&in)); /* hand moving without power is fine */
	in.i_abc[1] = -10.5f;
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_OVERCURRENT, uz_pendulum_safety_check(&in));
	in.i_abc[1] = 0.0f;
	in.v_dc = 61.0f;
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_OVERVOLTAGE, uz_pendulum_safety_check(&in));
	in.v_dc = 48.0f;
	in.x = 0.0f;
	in.power_on = true;
	in.plausibility_error = 0.03f;
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_PLAUSIBILITY, uz_pendulum_safety_check(&in));
}

#endif // TEST
