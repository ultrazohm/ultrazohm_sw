#ifdef TEST

#include "unity.h"
#include "uz_platform_state_machine.h"
#include "uz_error_code.h"
#include "test_assert_with_exception.h"
#include "mock_uz_SystemTime.h"
#include "mock_uz_LED_facade.h"
#include "mock_uz_PushButton_facade.h"
#include "mock_gpio_axi.h"
#include "mock_uz_realtime_monitor.h"
#include <stdint.h>
#include <stdbool.h>

#define PLATFORM_REVISION 5U // the stop button reads true when pressed from revision 5 on

static void ignore_all_platform_calls(void) {
    uz_SystemTime_GetUptimeInMs_IgnoreAndReturn(0U);
    uz_SystemTime_GetUptimeInSec_IgnoreAndReturn(0U);
    uz_led_set_readyLED_on_Ignore();
    uz_led_set_readyLED_off_Ignore();
    uz_led_set_runningLED_on_Ignore();
    uz_led_set_runningLED_off_Ignore();
    uz_led_set_errorLED_on_Ignore();
    uz_led_set_errorLED_off_Ignore();
    uz_led_set_userLED_on_Ignore();
    uz_led_set_userLED_off_Ignore();
    uz_GetPushButtonEnableSystem_IgnoreAndReturn(false);
    uz_GetPushButtonEnableControl_IgnoreAndReturn(false);
    uz_GetPushButtonStop_IgnoreAndReturn(false);
    uz_axigpio_disable_pwm_and_power_electronics_Ignore();
    uz_axigpio_enable_pwm_and_power_electronics_Ignore();
    uz_realtime_monitor_main_loop_tick_Ignore();
    uz_realtime_monitor_rearm_Ignore();
}

static void step_n_times(uint32_t n) {
    for (uint32_t i = 0U; i < n; i++) {
        ultrazohm_state_machine_step();
    }
}

// Buttons are read at the end of a step and act in the next one; idle -> running -> control takes five steps
static void bring_to_control_state(void) {
    uz_GetPushButtonEnableSystem_IgnoreAndReturn(true);
    step_n_times(2U);
    uz_GetPushButtonEnableSystem_IgnoreAndReturn(false);
    TEST_ASSERT_EQUAL(running_state, ultrazohm_state_machine_get_state());
    uz_GetPushButtonEnableControl_IgnoreAndReturn(true);
    step_n_times(3U);
    uz_GetPushButtonEnableControl_IgnoreAndReturn(false);
    TEST_ASSERT_EQUAL(control_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_TRUE(ultrazohm_state_machine_is_control_state());
}

void setUp(void) {
    ignore_all_platform_calls();
    ultrazohm_state_machine_init(PLATFORM_REVISION);
    ultrazohm_state_machine_step(); // idle_entry; also consumes the first queued return value of every mocked button
}

void tearDown(void) {
}

void test_state_machine_starts_in_idle_without_an_error_code(void) {
    TEST_ASSERT_EQUAL(idle_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_FALSE(ultrazohm_state_machine_is_control_state());
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_NONE, ultrazohm_state_machine_get_error_code());
    TEST_ASSERT_FALSE(ultrazohm_state_get_led_error());
}

void test_request_error_switches_the_outputs_off_and_reports_the_error_state_at_once(void) {
    bring_to_control_state();
    uz_axigpio_disable_pwm_and_power_electronics_StopIgnore();
    uz_led_set_errorLED_on_StopIgnore();
    uz_axigpio_disable_pwm_and_power_electronics_Expect(); // first, before anything else
    uz_led_set_errorLED_on_Expect();
    ultrazohm_state_machine_request_error(UZ_ERROR_RT_ISR_OVERRUN);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_FALSE(ultrazohm_state_machine_is_control_state()); // ISR_Control skips the user control code from now on
    TEST_ASSERT_TRUE(ultrazohm_state_get_led_error());
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_ISR_OVERRUN, ultrazohm_state_machine_get_error_code());
}

void test_request_error_asserts_on_no_error(void) {
    TEST_ASSERT_FAIL_ASSERT(ultrazohm_state_machine_request_error(UZ_ERROR_NONE));
}

void test_the_next_step_runs_the_error_entry(void) {
    bring_to_control_state();
    ultrazohm_state_machine_request_error(UZ_ERROR_RT_MAIN_LOOP_STARVED);
    uz_axigpio_disable_pwm_and_power_electronics_StopIgnore();
    uz_led_set_runningLED_off_StopIgnore();
    uz_axigpio_disable_pwm_and_power_electronics_Expect(); // error_entry
    uz_led_set_runningLED_off_Expect();
    step_n_times(2U);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_TRUE(ultrazohm_state_get_led_error());
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_MAIN_LOOP_STARVED, ultrazohm_state_machine_get_error_code());
}

void test_request_error_overrides_a_transition_that_is_still_pending(void) {
    // the main loop switched idle -> running at the end of its last step and has not run running_entry yet
    uz_GetPushButtonEnableSystem_IgnoreAndReturn(true);
    step_n_times(2U);
    uz_GetPushButtonEnableSystem_IgnoreAndReturn(false);
    ultrazohm_state_machine_request_error(UZ_ERROR_RT_ISR_OVERRUN);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_PASS_ASSERT(step_n_times(2U)); // error_entry instead of running_entry, no event_handled assertion
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
}

void test_a_second_request_in_the_error_state_updates_the_code(void) {
    ultrazohm_state_machine_request_error(UZ_ERROR_RT_ISR_OVERRUN);
    step_n_times(2U);
    ultrazohm_state_machine_request_error(UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING);
    TEST_ASSERT_PASS_ASSERT(step_n_times(2U));
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING, ultrazohm_state_machine_get_error_code());
}

void test_stop_leaves_the_error_state_rearms_the_monitor_and_keeps_the_code(void) {
    bring_to_control_state();
    ultrazohm_state_machine_request_error(UZ_ERROR_RT_ISR_OVERRUN);
    step_n_times(1U); // error_entry
    uz_GetPushButtonStop_IgnoreAndReturn(true);
    step_n_times(2U); // reads STOP, error_during switches to idle
    uz_realtime_monitor_rearm_StopIgnore();
    uz_realtime_monitor_rearm_Expect(); // idle_entry
    step_n_times(1U);
    TEST_ASSERT_EQUAL(idle_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_FALSE(ultrazohm_state_get_led_error());
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_RT_ISR_OVERRUN, ultrazohm_state_machine_get_error_code()); // stays readable until Error Reset
}

void test_clear_error_code_does_not_leave_the_error_state(void) {
    ultrazohm_state_machine_request_error(UZ_ERROR_RT_CONTROL_INTERRUPT_MISSING);
    step_n_times(2U);
    ultrazohm_state_machine_clear_error_code(); // Error Reset in the GUI
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_NONE, ultrazohm_state_machine_get_error_code());
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
}

void test_set_error_latches_the_software_error_code(void) {
    ultrazohm_state_machine_set_error(true);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_EQUAL_UINT32(UZ_ERROR_SW_SET_ERROR, ultrazohm_state_machine_get_error_code());
}

void test_step_calls_the_main_loop_tick_of_the_monitor(void) {
    uz_realtime_monitor_main_loop_tick_StopIgnore();
    uz_realtime_monitor_main_loop_tick_Expect();
    ultrazohm_state_machine_step();
}

#endif // TEST
