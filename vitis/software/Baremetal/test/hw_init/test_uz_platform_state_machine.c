#ifdef TEST

#include "unity.h"
#include "uz_platform_state_machine.h"
#include "test_assert_with_exception.h"
#include "mock_uz_SystemTime.h"
#include "mock_uz_LED_facade.h"
#include "mock_uz_PushButton_facade.h"
#include "mock_gpio_axi.h"
#include <stdint.h>
#include <stdbool.h>

#define PLATFORM_REVISION 5U // the stop button reads true when pressed from revision 5 on

static bool enable_system_button = false;
static bool enable_control_button = false;
static bool stop_button = false;
static uint32_t number_of_steps = 0U; // every state machine step reads the stop button once

static _Bool get_enable_system_button(int num_calls) {
    (void)num_calls;
    return enable_system_button;
}

static _Bool get_enable_control_button(int num_calls) {
    (void)num_calls;
    return enable_control_button;
}

static _Bool get_stop_button(int num_calls) {
    (void)num_calls;
    number_of_steps++;
    return stop_button;
}

// Stands in for an ISR that interrupts the main loop while it enables the outputs
static void set_error_during_enable(int num_calls) {
    (void)num_calls;
    ultrazohm_state_machine_set_error(true);
}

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
    uz_GetPushButtonEnableSystem_Stub(get_enable_system_button);
    uz_GetPushButtonEnableControl_Stub(get_enable_control_button);
    uz_GetPushButtonStop_Stub(get_stop_button);
    uz_axigpio_disable_pwm_and_power_electronics_Ignore();
    uz_axigpio_enable_pwm_and_power_electronics_Ignore();
}

static void step_n_times(uint32_t n) {
    for (uint32_t i = 0U; i < n; i++) {
        ultrazohm_state_machine_step();
    }
}

// Buttons are read at the end of a step and act in the next one. Returns before running_entry has run.
static void switch_to_running_state_with_pending_entry(void) {
    enable_system_button = true;
    step_n_times(2U);
    enable_system_button = false;
    TEST_ASSERT_EQUAL(running_state, ultrazohm_state_machine_get_state());
}

static void bring_to_control_state(void) {
    switch_to_running_state_with_pending_entry();
    enable_control_button = true;
    step_n_times(3U);
    enable_control_button = false;
    TEST_ASSERT_EQUAL(control_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_TRUE(ultrazohm_state_machine_is_control_state());
}

void setUp(void) {
    ignore_all_platform_calls();
    enable_system_button = false;
    enable_control_button = false;
    ultrazohm_state_machine_init(PLATFORM_REVISION);
    // The state machine keeps its state from one test to the next: stop brings it back to idle from every state
    stop_button = true;
    step_n_times(4U);
    stop_button = false;
    step_n_times(1U);
    TEST_ASSERT_EQUAL(idle_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_FALSE(ultrazohm_state_get_led_error());
}

void tearDown(void) {
}

void test_set_error_switches_the_outputs_off_at_once_and_runs_no_step_in_the_callers_context(void) {
    bring_to_control_state();
    uz_axigpio_disable_pwm_and_power_electronics_StopIgnore();
    uz_led_set_errorLED_on_StopIgnore();
    uz_axigpio_disable_pwm_and_power_electronics_Expect();
    uz_led_set_errorLED_on_Expect();
    number_of_steps = 0U;
    ultrazohm_state_machine_set_error(true);
    TEST_ASSERT_EQUAL_UINT32(0U, number_of_steps);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_FALSE(ultrazohm_state_machine_is_control_state()); // ISR_Control skips the control algorithm from now on
    TEST_ASSERT_TRUE(ultrazohm_state_get_led_error());
}

void test_the_step_after_set_error_runs_the_error_entry_and_stop_returns_to_idle(void) {
    bring_to_control_state();
    ultrazohm_state_machine_set_error(true);
    uz_axigpio_disable_pwm_and_power_electronics_StopIgnore();
    uz_led_set_runningLED_off_StopIgnore();
    uz_axigpio_disable_pwm_and_power_electronics_Expect(); // error_entry
    uz_led_set_runningLED_off_Expect();
    step_n_times(3U);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_TRUE(ultrazohm_state_get_led_error());
    TEST_ASSERT_FALSE(ultrazohm_state_get_led_running());
    uz_axigpio_disable_pwm_and_power_electronics_Ignore();
    uz_led_set_runningLED_off_Ignore();
    stop_button = true;
    step_n_times(3U);
    TEST_ASSERT_EQUAL(idle_state, ultrazohm_state_machine_get_state());
    TEST_ASSERT_FALSE(ultrazohm_state_get_led_error());
}

void test_set_error_replaces_a_pending_transition_and_the_outputs_are_not_enabled(void) {
    switch_to_running_state_with_pending_entry();
    ultrazohm_state_machine_set_error(true);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    uz_axigpio_enable_pwm_and_power_electronics_StopIgnore(); // running_entry would call it
    TEST_ASSERT_PASS_ASSERT(step_n_times(2U));                // no assertion on the transition that was not handled
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
}

void test_set_error_while_the_main_loop_enables_the_outputs_disables_them_again_in_the_same_step(void) {
    switch_to_running_state_with_pending_entry();
    uz_axigpio_enable_pwm_and_power_electronics_Stub(set_error_during_enable);
    uz_axigpio_disable_pwm_and_power_electronics_StopIgnore();
    uz_axigpio_disable_pwm_and_power_electronics_Expect(); // ultrazohm_state_machine_set_error()
    uz_axigpio_disable_pwm_and_power_electronics_Expect(); // running_entry, after the enable
    step_n_times(1U);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
    uz_axigpio_disable_pwm_and_power_electronics_Expect(); // error_entry
    step_n_times(1U);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
}

void test_set_error_in_the_error_state_keeps_the_error_state(void) {
    ultrazohm_state_machine_set_error(true);
    step_n_times(2U);
    ultrazohm_state_machine_set_error(true);
    TEST_ASSERT_PASS_ASSERT(step_n_times(2U));
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state());
}

void test_set_error_false_has_no_effect(void) {
    bring_to_control_state();
    ultrazohm_state_machine_set_error(false);
    step_n_times(2U);
    TEST_ASSERT_EQUAL(control_state, ultrazohm_state_machine_get_state());
    ultrazohm_state_machine_set_error(true);
    step_n_times(2U);
    ultrazohm_state_machine_set_error(false);
    step_n_times(2U);
    TEST_ASSERT_EQUAL(error_state, ultrazohm_state_machine_get_state()); // only stop leaves the error state
}

void test_stop_returns_from_running_and_from_control_to_idle(void) {
    switch_to_running_state_with_pending_entry();
    stop_button = true;
    step_n_times(3U);
    TEST_ASSERT_EQUAL(idle_state, ultrazohm_state_machine_get_state());
    stop_button = false;
    step_n_times(1U);
    bring_to_control_state();
    stop_button = true;
    step_n_times(2U);
    TEST_ASSERT_EQUAL(idle_state, ultrazohm_state_machine_get_state());
}

#endif // TEST
