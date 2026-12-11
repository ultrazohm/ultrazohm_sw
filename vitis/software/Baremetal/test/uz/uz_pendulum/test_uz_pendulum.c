#ifdef TEST

#include "unity.h"
#include <math.h>
#include "uz_pendulum.h"
#include "uz_music_song_catalog.h"
TEST_SOURCE_FILE("uz_pendulum.c")
TEST_SOURCE_FILE("uz_pendulum_rl.c")
TEST_SOURCE_FILE("uz_pendulum_control.c")
TEST_SOURCE_FILE("uz_pendulum_estimation.c")
TEST_SOURCE_FILE("uz_music_player.c")
TEST_SOURCE_FILE("uz_music_song_catalog.c")

#define DT 1.0e-4f
#define PI_F 3.14159265358979f

static struct uz_pendulum pd;
static struct uz_pendulum_inputs in;

static float actor(void *context, const float obs[6]) {
	(void)context;
	(void)obs;
	return 1.0f;
}
static bool ready(void *context) {
	(void)context;
	return true;
}

void setUp(void) {
	uz_pendulum_init(&pd, DT, actor, ready, NULL, NULL);
	in = (struct uz_pendulum_inputs){0};
	in.v_dc = 48.0f;
	in.power_on = true;
}

void tearDown(void) {}

static struct uz_pendulum_outputs step(uint32_t n) {
	struct uz_pendulum_outputs out = {0};
	for (uint32_t i = 0U; i < n; i++) {
		out = uz_pendulum_update(&pd, &in);
	}
	return out;
}

void test_idle_and_check_modes_do_not_drive(void) {
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_OFF, step(10U).drive);
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 2.0f));
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_OFF, step(10U).drive);
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 3.0f));
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_OFF, step(10U).drive);
}

void test_invalid_mode_is_refused(void) {
	TEST_ASSERT_FALSE(uz_pendulum_set_mode(&pd, 8.0f));
	TEST_ASSERT_FALSE(uz_pendulum_set_mode(&pd, 1.5f));
	TEST_ASSERT_EQUAL(UZ_PENDULUM_MODE_IDLE, pd.mode);
}

void test_catch_aligns_rotor_first_then_drives_current(void) {
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 6.0f));
	struct uz_pendulum_outputs out = step(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_ALIGN, out.drive);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, out.theta_el);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, out.iq_ref);
	out = step((uint32_t)(UZ_PENDULUM_ALIGN_TIME_S / DT));
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_CURRENT, out.drive);
	TEST_ASSERT_TRUE(pd.offset_valid);
}

void test_catch_command_sign_in_motor_frame(void) {
	uz_pendulum_set_offset_boot(&pd, 0.0f);
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 6.0f));
	uz_pendulum_set_x_ref(&pd, 0.1f); /* cart at 0 must move to +x */
	struct uz_pendulum_outputs out = step(5U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_CURRENT, out.drive);
	TEST_ASSERT_TRUE(out.iq_cart > 0.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, UZ_PENDULUM_MOTOR_DIR * out.iq_cart, out.iq_ref);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, out.id_ref);
}

void test_x_ref_is_clamped_to_soft_limit(void) {
	uz_pendulum_set_x_ref(&pd, 1.0f);
	TEST_ASSERT_EQUAL_FLOAT(UZ_PENDULUM_X_SOFT_M, pd.x_ref);
}

void test_power_off_drives_nothing(void) {
	uz_pendulum_set_offset_boot(&pd, 0.0f);
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 6.0f));
	in.power_on = false;
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_OFF, step(3U).drive);
}

void test_hard_limit_stops(void) {
	uz_pendulum_set_offset_boot(&pd, 0.0f);
	step(1U);
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 6.0f));
	/* cart at +0.44 m: 0.44 / 2.5 um = 176000 counts, moved in plausible steps; motor follows (plausibility) */
	for (uint32_t i = 0U; i < 176000U / 400U; i++) {
		in.raw.cart_count = (in.raw.cart_count + 400U) % 2000U;
		in.raw.motor_count = (uint32_t)(((uint64_t)(i + 1U) * 400ULL * 1024ULL * 5ULL / (2000ULL * 78ULL)) % 1024ULL);
		(void)uz_pendulum_update(&pd, &in);
	}
	in.power_on = true;
	struct uz_pendulum_outputs out = step(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_STOP_X_HARD, out.stop);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_DRIVE_OFF, out.drive);
}

void test_x_zero_only_in_unpowered_modes(void) {
	TEST_ASSERT_TRUE(uz_pendulum_set_x_zero(&pd));
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 6.0f));
	TEST_ASSERT_FALSE(uz_pendulum_set_x_zero(&pd));
}

void test_offset_index_request_applies_when_index_found(void) {
	in.raw.motor_count = 300U;
	step(1U);
	uz_pendulum_set_offset_index(&pd, 1.0f);
	step(1U);
	TEST_ASSERT_FALSE(pd.offset_valid);
	in.raw.motor_count = 0U;
	in.raw.motor_index = true;
	step(1U);
	TEST_ASSERT_TRUE(pd.offset_valid);
	TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f, uz_pendulum_offset_index_frame(&pd));
}

void test_rl_mode_runs_actor_and_mode_change_is_refused_while_busy(void) {
	uz_pendulum_set_offset_boot(&pd, 0.0f);
	TEST_ASSERT_FALSE(uz_pendulum_request_run(&pd, 2.0f, true)); /* not in RL mode */
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 7.0f));
	TEST_ASSERT_FALSE(uz_pendulum_request_run(&pd, 2.0f, false)); /* no power */
	TEST_ASSERT_TRUE(uz_pendulum_request_run(&pd, 2.0f, true));
	TEST_ASSERT_FALSE(uz_pendulum_set_mode(&pd, 6.0f));
	struct uz_pendulum_outputs out = step(5100U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, pd.rl.seq);
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, UZ_PENDULUM_IQ_RL_MAX_A, out.iq_cart);
	/* power lost during the episode: aborted with trip */
	in.power_on = false;
	step(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_ABORTED, pd.rl.seq);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PENDULUM_TERM_TRIP, pd.rl.signals.term);
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 0.0f));
}

void test_auto_home_sets_x_and_switches_to_catch(void) {
	uz_pendulum_set_offset_boot(&pd, 0.0f);
	TEST_ASSERT_TRUE(uz_pendulum_set_mode(&pd, 5.0f));
	/* cart does not move (end stop): stall after the start-up time */
	struct uz_pendulum_outputs out = step(1000U);
	TEST_ASSERT_TRUE(out.iq_cart < 0.0f);
	TEST_ASSERT_TRUE(fabsf(out.iq_cart) <= UZ_PENDULUM_HOME_CURRENT_A + 1e-6f);
	step(20000U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_MODE_CATCH, pd.mode);
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, -0.5f * UZ_PENDULUM_STROKE_M, pd.estimation.state.x);
}

#endif // TEST
