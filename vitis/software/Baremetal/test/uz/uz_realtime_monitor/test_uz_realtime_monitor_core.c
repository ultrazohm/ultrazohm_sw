#ifdef TEST

#include "unity.h"
#include "uz_realtime_monitor_core.h"
#include "uz_error_code.h"
#include "test_assert_with_exception.h"
#include <stdint.h>
#include <stdbool.h>

#define PERIOD_CYCLES 50000U // 100 us at 500 MHz
#define TIMEOUT_PERIODS 5U
#define OVERRUN_TRIP_COUNT 3U
#define HEARTBEAT_AT_INIT 7U
#define NORMAL_ISR_CYCLES 20000U
#define FREE_CYCLES 30000U

static uz_realtime_monitor_core_t monitor = {0};
static uz_realtime_monitor_config_t config = {0};

static uz_realtime_monitor_action_t evaluate(uint32_t heartbeat, uint32_t isr_cycles) {
    uz_realtime_monitor_sample_t sample = {.heartbeat = heartbeat, .isr_cycles = isr_cycles, .free_cycles = FREE_CYCLES};
    return (uz_realtime_monitor_core_evaluate(&monitor, sample));
}

static void evaluate_n_times(uint32_t n, uint32_t heartbeat, uint32_t isr_cycles, uz_realtime_monitor_action_t expected) {
    for (uint32_t i = 0U; i < n; i++) {
        TEST_ASSERT_EQUAL(expected, evaluate(heartbeat, isr_cycles));
    }
}

void setUp(void) {
    config.period_cycles = PERIOD_CYCLES;
    config.main_loop_timeout_periods = TIMEOUT_PERIODS;
    config.overrun_trip_count = OVERRUN_TRIP_COUNT;
    uz_realtime_monitor_core_init(&monitor, config, HEARTBEAT_AT_INIT);
}

void tearDown(void) {
}

void test_init_is_armed_with_cleared_statistics(void) {
    TEST_ASSERT_TRUE(monitor.is_ready);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_OK, monitor.status.state);
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_NONE, monitor.status.error_code);
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.trip_count);
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.overrun_count);
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.isr_cycles_max);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, monitor.status.free_cycles_min);
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.main_loop_gap_max);
}

void test_init_asserts_on_null_and_on_zero_period(void) {
    TEST_ASSERT_FAIL_ASSERT(uz_realtime_monitor_core_init(NULL, config, 0U));
    config.period_cycles = 0U;
    TEST_ASSERT_FAIL_ASSERT(uz_realtime_monitor_core_init(&monitor, config, 0U));
}

void test_evaluate_asserts_before_init(void) {
    uz_realtime_monitor_core_t fresh = {0};
    uz_realtime_monitor_sample_t sample = {.heartbeat = 0U, .isr_cycles = 0U, .free_cycles = UINT32_MAX};
    TEST_ASSERT_FAIL_ASSERT(uz_realtime_monitor_core_evaluate(&fresh, sample));
    TEST_ASSERT_FAIL_ASSERT(uz_realtime_monitor_core_evaluate(NULL, sample));
    TEST_ASSERT_FAIL_ASSERT(uz_realtime_monitor_core_rearm(&fresh));
}

void test_no_main_loop_check_before_the_first_heartbeat(void) {
    // start-up: the ISR runs before the main loop reaches its first iteration
    evaluate_n_times(100U, HEARTBEAT_AT_INIT, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_OK, monitor.status.state);
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.main_loop_gap_max);
}

void test_main_loop_gap_counts_control_periods_without_a_heartbeat(void) {
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(8U, NORMAL_ISR_CYCLES)); // first iteration of the main loop
    evaluate_n_times(3U, 8U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL_UINT32(3U, monitor.status.main_loop_gap_max);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(9U, NORMAL_ISR_CYCLES)); // main loop moved: gap restarts
    evaluate_n_times(2U, 9U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL_UINT32(3U, monitor.status.main_loop_gap_max);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_OK, monitor.status.state);
}

void test_trips_exactly_at_the_main_loop_timeout_and_only_once(void) {
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(8U, NORMAL_ISR_CYCLES));
    evaluate_n_times(TIMEOUT_PERIODS - 1U, 8U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(8U, NORMAL_ISR_CYCLES));
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_TRIPPED, monitor.status.state);
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_MAIN_LOOP_STARVED, monitor.status.error_code);
    TEST_ASSERT_EQUAL_UINT32(1U, monitor.status.trip_count);
    evaluate_n_times(50U, 8U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE); // still starved: no second trip
    TEST_ASSERT_EQUAL_UINT32(1U, monitor.status.trip_count);
    TEST_ASSERT_EQUAL_UINT32(TIMEOUT_PERIODS + 50U, monitor.status.main_loop_gap_max);
}

void test_main_loop_recovery_does_not_rearm(void) {
    evaluate(8U, NORMAL_ISR_CYCLES);
    evaluate_n_times(TIMEOUT_PERIODS - 1U, 8U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(8U, NORMAL_ISR_CYCLES));
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(9U, NORMAL_ISR_CYCLES)); // main loop runs again
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_TRIPPED, monitor.status.state);
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_MAIN_LOOP_STARVED, monitor.status.error_code);
}

void test_rearm_clears_the_trip_and_allows_the_next_one(void) {
    evaluate(8U, NORMAL_ISR_CYCLES);
    evaluate_n_times(TIMEOUT_PERIODS - 1U, 8U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(8U, NORMAL_ISR_CYCLES));
    uz_realtime_monitor_core_rearm(&monitor);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_OK, monitor.status.state);
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_NONE, monitor.status.error_code);
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.main_loop_gap_max);
    TEST_ASSERT_EQUAL_UINT32(1U, monitor.status.trip_count); // totals stay
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(9U, NORMAL_ISR_CYCLES));
    evaluate_n_times(TIMEOUT_PERIODS - 1U, 9U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(9U, NORMAL_ISR_CYCLES));
    TEST_ASSERT_EQUAL_UINT32(2U, monitor.status.trip_count);
}

void test_consecutive_overruns_trip_but_interrupted_ones_do_not(void) {
    uint32_t heartbeat = 8U;
    evaluate_n_times(2U, heartbeat++, PERIOD_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(heartbeat++, NORMAL_ISR_CYCLES));
    evaluate_n_times(2U, heartbeat++, PERIOD_CYCLES + 1U, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL_UINT32(4U, monitor.status.overrun_count);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_OK, monitor.status.state);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(heartbeat++, PERIOD_CYCLES)); // third in a row
    TEST_ASSERT_EQUAL_UINT32(5U, monitor.status.overrun_count);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_TRIPPED, monitor.status.state);
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_ISR_OVERRUN, monitor.status.error_code);
    TEST_ASSERT_EQUAL_UINT32(1U, monitor.status.trip_count);
    evaluate_n_times(10U, heartbeat, PERIOD_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE); // no second trip
    TEST_ASSERT_EQUAL_UINT32(15U, monitor.status.overrun_count);
}

void test_an_isr_one_cycle_short_of_the_period_is_no_overrun(void) {
    for (uint32_t heartbeat = 8U; heartbeat < 18U; heartbeat++) { // main loop alive
        TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(heartbeat, PERIOD_CYCLES - 1U));
    }
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.overrun_count);
}

void test_overruns_are_only_counted_when_the_trip_count_is_zero(void) {
    config.overrun_trip_count = 0U;
    uz_realtime_monitor_core_init(&monitor, config, HEARTBEAT_AT_INIT);
    for (uint32_t heartbeat = 8U; heartbeat < 18U; heartbeat++) { // main loop alive
        TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(heartbeat, PERIOD_CYCLES));
    }
    TEST_ASSERT_EQUAL_UINT32(10U, monitor.status.overrun_count);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_OK, monitor.status.state);
}

void test_overruns_trip_before_the_first_heartbeat(void) {
    // the template ISR at 100 kHz: the main loop never gets its first iteration
    evaluate_n_times(OVERRUN_TRIP_COUNT - 1U, HEARTBEAT_AT_INIT, PERIOD_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(HEARTBEAT_AT_INIT, PERIOD_CYCLES));
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_ISR_OVERRUN, monitor.status.error_code);
}

void test_overrun_wins_when_both_limits_are_reached_in_the_same_period(void) {
    evaluate(8U, NORMAL_ISR_CYCLES);
    evaluate_n_times(TIMEOUT_PERIODS - OVERRUN_TRIP_COUNT, 8U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    evaluate_n_times(OVERRUN_TRIP_COUNT - 1U, 8U, PERIOD_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(8U, PERIOD_CYCLES));
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_ISR_OVERRUN, monitor.status.error_code);
}

void test_heartbeat_wrap_around_counts_as_progress(void) {
    uz_realtime_monitor_core_init(&monitor, config, UINT32_MAX);
    evaluate_n_times(3U, UINT32_MAX, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE); // not armed yet
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.main_loop_gap_max);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_NONE, evaluate(0U, NORMAL_ISR_CYCLES)); // wrapped: arms the check
    evaluate_n_times(TIMEOUT_PERIODS - 1U, 0U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL(UZ_REALTIME_MONITOR_ACTION_TRIP, evaluate(0U, NORMAL_ISR_CYCLES));
}

void test_main_loop_timeout_zero_disables_the_check(void) {
    config.main_loop_timeout_periods = 0U;
    uz_realtime_monitor_core_init(&monitor, config, HEARTBEAT_AT_INIT);
    evaluate(8U, NORMAL_ISR_CYCLES);
    evaluate_n_times(1000U, 8U, NORMAL_ISR_CYCLES, UZ_REALTIME_MONITOR_ACTION_NONE);
    TEST_ASSERT_EQUAL_UINT32(1000U, monitor.status.main_loop_gap_max);
    TEST_ASSERT_EQUAL_UINT32(UZ_REALTIME_MONITOR_STATE_OK, monitor.status.state);
}

void test_statistics_track_the_longest_isr_and_the_shortest_free_time(void) {
    uz_realtime_monitor_sample_t sample = {.heartbeat = 8U, .isr_cycles = 100U, .free_cycles = UINT32_MAX}; // first cycle: free time unknown
    uz_realtime_monitor_core_evaluate(&monitor, sample);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, monitor.status.free_cycles_min);
    sample.isr_cycles = 300U;
    sample.free_cycles = 4000U;
    uz_realtime_monitor_core_evaluate(&monitor, sample);
    sample.isr_cycles = 200U;
    sample.free_cycles = 9000U;
    uz_realtime_monitor_core_evaluate(&monitor, sample);
    TEST_ASSERT_EQUAL_UINT32(200U, monitor.status.isr_cycles_last);
    TEST_ASSERT_EQUAL_UINT32(300U, monitor.status.isr_cycles_max);
    TEST_ASSERT_EQUAL_UINT32(4000U, monitor.status.free_cycles_min);
    uz_realtime_monitor_core_rearm(&monitor);
    TEST_ASSERT_EQUAL_UINT32(0U, monitor.status.isr_cycles_max);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, monitor.status.free_cycles_min);
    TEST_ASSERT_EQUAL_UINT32(200U, monitor.status.isr_cycles_last);
}

void test_ms_to_periods_at_10_40_and_100_khz(void) {
    TEST_ASSERT_EQUAL_UINT32(1000U, uz_realtime_monitor_core_ms_to_periods(100U, 1.0e-4f));
    TEST_ASSERT_EQUAL_UINT32(4000U, uz_realtime_monitor_core_ms_to_periods(100U, 2.5e-5f));
    TEST_ASSERT_EQUAL_UINT32(10000U, uz_realtime_monitor_core_ms_to_periods(100U, 1.0e-5f));
    TEST_ASSERT_EQUAL_UINT32(100U, uz_realtime_monitor_core_ms_to_periods(10U, 1.0e-4f));
}

void test_ms_to_periods_rounds_and_returns_at_least_one_period(void) {
    TEST_ASSERT_EQUAL_UINT32(3U, uz_realtime_monitor_core_ms_to_periods(1U, 3.0e-4f)); // 3.33 periods
    TEST_ASSERT_EQUAL_UINT32(7U, uz_realtime_monitor_core_ms_to_periods(2U, 3.0e-4f)); // 6.67 periods
    TEST_ASSERT_EQUAL_UINT32(1U, uz_realtime_monitor_core_ms_to_periods(1U, 1.0f));    // 0.001 periods
    TEST_ASSERT_EQUAL_UINT32(0U, uz_realtime_monitor_core_ms_to_periods(0U, 1.0e-4f)); // check off
}

void test_ms_to_periods_asserts_on_a_period_of_zero(void) {
    TEST_ASSERT_FAIL_ASSERT(uz_realtime_monitor_core_ms_to_periods(100U, 0.0f));
}

#endif // TEST
