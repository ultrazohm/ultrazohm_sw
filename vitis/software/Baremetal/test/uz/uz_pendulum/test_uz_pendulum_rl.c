#ifdef TEST

#include "unity.h"
#include <math.h>
#include "uz_pendulum_rl.h"
#include "uz_pendulum_params.h"
#include "uz_music_song_catalog.h"
TEST_SOURCE_FILE("uz_pendulum_rl.c")
TEST_SOURCE_FILE("uz_pendulum_control.c")
TEST_SOURCE_FILE("uz_pendulum_estimation.c")
TEST_SOURCE_FILE("uz_music_player.c")
TEST_SOURCE_FILE("uz_music_song_catalog.c")

#define DT 1.0e-4f
#define PI_F 3.14159265358979f
#define STEP UZ_PENDULUM_ISR_PER_AGENT_STEP

static struct uz_pendulum_rl rl;
static struct uz_pendulum_catch catch_controller;
static struct uz_pendulum_state state;
static float actor_output;
static bool actor_ready;
static uint32_t actor_calls;
static uint32_t actor_resets;
static float last_obs[6];

static float actor(void *context, const float obs[6]) {
	(void)context;
	actor_calls++;
	for (uint32_t i = 0U; i < 6U; i++) {
		last_obs[i] = obs[i];
	}
	return actor_output;
}
static bool ready(void *context) {
	(void)context;
	return actor_ready;
}
static void reset(void *context) {
	(void)context;
	actor_resets++;
}

void setUp(void) {
	const struct uz_pendulum_catch_config config = {
	        .kp_pos = 4.0f, .v_max = 0.4f, .k_angle = 0.3f, .kp_v = 8.0f, .ki_v = 40.0f, .iq_max = 4.0f};
	uz_pendulum_catch_init(&catch_controller, config, DT);
	uz_pendulum_rl_init(&rl, DT, actor, ready, reset, NULL);
	state = (struct uz_pendulum_state){0};
	state.theta = PI_F;
	actor_output = 0.5f;
	actor_ready = true;
	actor_calls = 0U;
	actor_resets = 0U;
	uz_music_song_catalog_clear_loaded_song();
}

void tearDown(void) {}

static float run(uint32_t isrs) {
	float iq = 0.0f;
	for (uint32_t i = 0U; i < isrs; i++) {
		iq = uz_pendulum_rl_step(&rl, &state, &catch_controller);
	}
	return iq;
}

/* settle time 0.5 s = 5000 ISRs */
static void start_episode(float mode) {
	TEST_ASSERT_TRUE(uz_pendulum_rl_request(&rl, mode));
	run(5000U + 2U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, rl.seq);
}

void test_settle_criteria(void) {
	TEST_ASSERT_TRUE(uz_pendulum_rl_is_settled(&state));
	state.theta = -PI_F + 0.01f;
	TEST_ASSERT_TRUE(uz_pendulum_rl_is_settled(&state));
	state.theta = PI_F - 0.1f;
	TEST_ASSERT_FALSE(uz_pendulum_rl_is_settled(&state));
	state.theta = PI_F;
	state.x = 0.01f;
	TEST_ASSERT_FALSE(uz_pendulum_rl_is_settled(&state));
	state.x = 0.0f;
	state.theta_dot = 0.1f;
	TEST_ASSERT_FALSE(uz_pendulum_rl_is_settled(&state));
}

void test_request_goes_through_reset_and_settle_to_run(void) {
	TEST_ASSERT_TRUE(uz_pendulum_rl_request(&rl, 2.0f));
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RESET, rl.seq);
	run(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_SETTLE, rl.seq);
	run(4990U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_SETTLE, rl.seq);
	run(20U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, rl.seq);
	TEST_ASSERT_EQUAL_UINT32(1U, actor_resets);
	TEST_ASSERT_EQUAL_FLOAT(1.0f, rl.signals.episode);
}

void test_not_settled_stays_in_reset(void) {
	state.theta = PI_F - 0.2f;
	TEST_ASSERT_TRUE(uz_pendulum_rl_request(&rl, 1.0f));
	run(10000U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RESET, rl.seq);
}

void test_waits_for_actor_parameters(void) {
	actor_ready = false;
	TEST_ASSERT_TRUE(uz_pendulum_rl_request(&rl, 2.0f));
	run(8000U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_SETTLE, rl.seq);
	actor_ready = true;
	run(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, rl.seq);
}

void test_agent_runs_every_100th_isr_and_holds_the_current(void) {
	start_episode(2.0f); /* evaluation: no noise */
	TEST_ASSERT_EQUAL_UINT32(1U, actor_calls);
	TEST_ASSERT_EQUAL_FLOAT(1.0f, rl.signals.sample);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5f * UZ_PENDULUM_IQ_RL_MAX_A, rl.iq_hold);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, last_obs[5]); /* a_prev = 0 at the start */
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -1.0f, last_obs[1]); /* hanging */
	float iq = run(STEP - 1U);
	TEST_ASSERT_EQUAL_UINT32(1U, actor_calls);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5f * UZ_PENDULUM_IQ_RL_MAX_A, iq);
	actor_output = -0.25f;
	iq = run(1U);
	TEST_ASSERT_EQUAL_UINT32(2U, actor_calls);
	TEST_ASSERT_EQUAL_FLOAT(2.0f, rl.signals.sample);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -0.25f * UZ_PENDULUM_IQ_RL_MAX_A, iq);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5f, last_obs[5]); /* previous action */
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, rl.signals.noise);
}

void test_episode_ends_with_done_and_a_final_row(void) {
	uz_pendulum_rl_set_episode_steps(&rl, 3.0f);
	start_episode(2.0f);
	run(3U * STEP - 1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT(3.0f, rl.signals.sample);
	run(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_DONE, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, rl.signals.sample);  /* s_{k+1} row: sample 0, seq DONE */
	TEST_ASSERT_EQUAL_FLOAT(0.0f, rl.signals.action);
	TEST_ASSERT_EQUAL_FLOAT(4.0f, rl.signals.seq);
	TEST_ASSERT_EQUAL_UINT32(3U, actor_calls);
	run(STEP);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RESET, rl.seq);
	run(5100U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_IDLE, rl.seq); /* single episode: back to idle (catch hold) */
	TEST_ASSERT_FALSE(uz_pendulum_rl_is_busy(&rl));
}

void test_termination_at_x_limit(void) {
	start_episode(1.0f);
	run(250U);
	state.x = 0.351f;
	float iq = run(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_TERMINATED, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PENDULUM_TERM_X_LIMIT, rl.signals.term);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, rl.signals.sample); /* after 3 actions: final row with sample 0 */
	TEST_ASSERT_EQUAL_UINT32(3U, rl.step);
	TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.351f / 0.35f, rl.signals.obs[2]);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, iq);
	iq = run(STEP - 1U);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, iq); /* coast for one agent step */
	run(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RESET, rl.seq);
}

void test_termination_at_theta_dot_limit(void) {
	start_episode(1.0f);
	state.theta_dot = -20.5f;
	run(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_TERMINATED, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PENDULUM_TERM_THETA_DOT, rl.signals.term);
}

void test_termination_at_speed_limit(void) {
	start_episode(1.0f);
	run(STEP + 10U);
	state.x_dot = 1.6f; /* above x_dot_max: ends at the next agent step, not in between */
	run(STEP - 11U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, rl.seq);
	run(1U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_TERMINATED, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PENDULUM_TERM_SPEED, rl.signals.term);
}

void test_termination_when_cart_cannot_stop(void) {
	start_episode(1.0f);
	run(STEP);
	state.x = 0.30f;
	state.x_dot = 1.3f; /* 0.30 + 1.3^2/30 = 0.356 > 0.35 */
	run(STEP);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_TERMINATED, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PENDULUM_TERM_SPEED, rl.signals.term);
}

void test_inward_motion_near_limit_is_allowed(void) {
	start_episode(1.0f);
	run(STEP);
	state.x = 0.30f;
	state.x_dot = -1.3f; /* moving back to the centre */
	run(2U * STEP);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, rl.seq);
}

void test_deploy_loop_restarts_until_aborted(void) {
	uz_pendulum_rl_set_episode_steps(&rl, 2.0f);
	start_episode(3.0f);
	run(2U * STEP + STEP + 5100U);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_RUN, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT(2.0f, rl.signals.episode);
	TEST_ASSERT_TRUE(uz_pendulum_rl_request(&rl, 0.0f));
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_ABORTED, rl.seq);
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PENDULUM_TERM_ABORTED, rl.signals.term);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, rl.signals.sample);
	TEST_ASSERT_FALSE(uz_pendulum_rl_is_busy(&rl));
}

void test_requests_are_refused_while_running(void) {
	start_episode(2.0f);
	TEST_ASSERT_FALSE(uz_pendulum_rl_request(&rl, 1.0f));
	TEST_ASSERT_FALSE(uz_pendulum_rl_request(&rl, 1.5f));
	uz_pendulum_rl_set_noise_sigma(&rl, 0.5f);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, rl.sigma); /* settings ignored while RUN */
}

void test_gaussian_noise_only_in_training_and_clipped(void) {
	uz_pendulum_rl_set_noise_sigma(&rl, 1.0f);
	uz_pendulum_rl_set_seed(&rl, 7.0f);
	actor_output = 0.9f;
	start_episode(1.0f);
	float sum = 0.0f;
	float sum_sq = 0.0f;
	const uint32_t n = 400U;
	for (uint32_t i = 0U; i < n; i++) {
		TEST_ASSERT_TRUE(fabsf(rl.signals.action) <= 1.0f);
		TEST_ASSERT_FLOAT_WITHIN(1e-6f, fmaxf(-1.0f, fminf(1.0f, 0.9f + rl.signals.noise)), rl.signals.action);
		sum += rl.signals.noise;
		sum_sq += rl.signals.noise * rl.signals.noise;
		run(STEP);
	}
	const float mean = sum / (float)n;
	const float var = sum_sq / (float)n - mean * mean;
	TEST_ASSERT_FLOAT_WITHIN(0.2f, 0.0f, mean);
	TEST_ASSERT_FLOAT_WITHIN(0.25f, 1.0f, var);
	TEST_ASSERT_EQUAL_FLOAT(1.0f, rl.signals.sigma);
}

void test_box_muller_is_deterministic(void) {
	uz_pendulum_rl_set_seed(&rl, 3.0f);
	const float a = uz_pendulum_rl_random_normal(&rl);
	uz_pendulum_rl_set_seed(&rl, 3.0f);
	TEST_ASSERT_EQUAL_FLOAT(a, uz_pendulum_rl_random_normal(&rl));
}

static const int16_t song_samples[400] = {[0] = 16384, [100] = -16384, [200] = 8192, [300] = 32767};
static const struct uz_music_player_song song = {.samples = song_samples, .frames = 400U, .channels = 1U};

void test_song_noise_uses_every_100th_frame(void) {
	uz_music_song_catalog_set_loaded_song(song);
	uz_pendulum_rl_set_exploration(&rl, 1000.0f);
	TEST_ASSERT_TRUE(rl.song);
	uz_pendulum_rl_set_noise_sigma(&rl, 0.5f);
	actor_output = 0.0f;
	start_episode(1.0f);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5f * 0.5f, rl.signals.noise);   /* frame 0 */
	run(STEP);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, -0.5f * 0.5f, rl.signals.noise);  /* frame 100 */
	run(STEP);
	TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.5f * 0.25f, rl.signals.noise);  /* frame 200 */
}

void test_song_selection_without_loaded_song_is_ignored(void) {
	uz_pendulum_rl_set_exploration(&rl, 1000.0f);
	TEST_ASSERT_FALSE(rl.song);
	uz_pendulum_rl_set_exploration(&rl, 0.0f);
	TEST_ASSERT_FALSE(rl.song);
}

void test_stop_leaves_rl_immediately(void) {
	start_episode(1.0f);
	uz_pendulum_rl_stop(&rl);
	TEST_ASSERT_EQUAL(UZ_PENDULUM_SEQ_IDLE, rl.seq);
	TEST_ASSERT_FALSE(uz_pendulum_rl_is_busy(&rl));
}

#endif // TEST
