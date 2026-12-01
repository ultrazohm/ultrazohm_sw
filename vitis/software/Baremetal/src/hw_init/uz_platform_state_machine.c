#include "../include/uz_platform_state_machine.h"

#include "../uz/uz_global_configuration.h"
#include "../uz/uz_SystemTime/uz_SystemTime.h"
#include "../uz/uz_LED/uz_LED_facade.h"
#include "../uz/uz_PushButton/uz_PushButton_facade.h"
#include "../include/gpio_axi.h"
#include "../uz/uz_realtime_monitor/uz_realtime_monitor.h"
typedef struct
{
    bool readyLED;
    bool runningLED;
    bool errorLED;
    bool userLED;
} uz_led_states_t;

typedef struct
{
    platform_state_t current_state;
    uz_led_states_t uz_led_states;
    bool event_handled;
    bool entry;
    bool enable_system;
    bool enable_control;
    bool stop_flag;
    bool btn_enable_system;
    bool btn_enable_control;
    bool btn_stop;
    // JavaScope-triggered requests from IPC/ISR.
    volatile bool js_enable_system;
    volatile bool js_enable_control;
    volatile bool js_stop;
    bool error_flag;
    uint32_t platform_revision;
} ultrazohm_state_t;

ultrazohm_state_t ultrazohm_state = {
    .current_state = idle_state,
    .event_handled = true,
    .entry = true};

static volatile uint32_t pending_error_code = UZ_ERROR_NONE; // written from any context, consumed by ultrazohm_state_machine_step()
static volatile uint32_t latched_error_code = UZ_ERROR_NONE; // last error for the GUI, cleared by Error Reset

static void poll_buttons(void);
static void update_state_machine_inputs(void);
static void ultrazohm_state_machine_switch_to_state(platform_state_t new_state);
static void ultrazohm_state_machine_event_handled(void);
static void enter_error_state_if_requested(void);
static void ready_LED_blink_slow(void);
static void ready_LED_blink_fast(void);

static void idle_entry(void);
static void running_entry(void);
static void control_entry(void);
static void error_entry(void);
static void idle_during(void);
static void running_during(void);
static void control_during(void);
static void error_during(void);

void ultrazohm_state_machine_init(uint32_t ultrazohm_revision)
{
    uz_assert(ultrazohm_revision > 0U);
    uz_assert(ultrazohm_revision <= UZ_HARDWARE_VERSION_MAX);
    ultrazohm_state_t initial_state = {
        .current_state = idle_state,
        .event_handled = true,
        .entry = true,
        .platform_revision = ultrazohm_revision};
    ultrazohm_state = initial_state;
    pending_error_code = UZ_ERROR_NONE;
    latched_error_code = UZ_ERROR_NONE;
}

void ultrazohm_state_machine_step(void)
{
    uz_realtime_monitor_main_loop_tick();
    enter_error_state_if_requested();
    switch (ultrazohm_state.current_state)
    {
    case idle_state:
        idle_entry();
        idle_during();
        break;
    case running_state:
        running_entry();
        running_during();
        break;
    case control_state:
        control_entry();
        control_during();
        break;
    case error_state:
        error_entry();
        error_during();
        break;
    default:
        break;
    }
    poll_buttons();
    update_state_machine_inputs();
}

bool ultrazohm_state_machine_is_control_state(void)
{
    return (ultrazohm_state_machine_get_state() == control_state);
}

bool ultrazohm_state_machine_get_enable_system(void)
{
    return ultrazohm_state.enable_system;
}

bool ultrazohm_state_machine_get_enable_control(void)
{
    return ultrazohm_state.enable_control;
}

void ultrazohm_state_machine_set_enable_system(bool enable_system)
{
    if (enable_system)
    {
        ultrazohm_state.js_enable_system = true;
    }
}

void ultrazohm_state_machine_set_enable_control(bool enable_control)
{
    if (enable_control)
    {
        ultrazohm_state.js_enable_control = true;
    }
}

void ultrazohm_state_machine_set_stop(bool stop)
{
    if (stop)
    {
        ultrazohm_state.js_stop = true;
    }
}

void ultrazohm_state_machine_set_userLED(bool onoff)
{
    if (onoff == true)
    {
        uz_led_set_userLED_on();
        ultrazohm_state.uz_led_states.userLED = true;
    }
    else
    {
        uz_led_set_userLED_off();
        ultrazohm_state.uz_led_states.userLED = false;
    }
}

void ultrazohm_state_machine_set_error(bool error)
{
    // Prevent setting error state multiple times
    if (error & (!(ultrazohm_state.current_state == error_state)))
    {
        ultrazohm_state_machine_switch_to_state(error_state); // if the error is set to true, directly change the current state to error and skip everything in the state machine
    }
    if (error)
    {
        latched_error_code = UZ_ERROR_SW_SET_ERROR;
    }
    ultrazohm_state.error_flag = error;
    ultrazohm_state_machine_step(); // If the error bit is changed, execute the state machine again to enter the error state
}

void ultrazohm_state_machine_request_error(uz_error_code_t code)
{
    uz_assert(code != UZ_ERROR_NONE);
    uz_axigpio_disable_pwm_and_power_electronics(); // safe state first, this may run in ISR_Control
    uz_led_set_errorLED_on();
    ultrazohm_state.uz_led_states.errorLED = true;
    latched_error_code = code;
    pending_error_code = code;
}

uint32_t ultrazohm_state_machine_get_error_code(void)
{
    return (latched_error_code);
}

void ultrazohm_state_machine_clear_error_code(void)
{
    latched_error_code = UZ_ERROR_NONE;
}

static void enter_error_state_if_requested(void)
{
    if (pending_error_code != UZ_ERROR_NONE)
    {
        if (ultrazohm_state.current_state != error_state)
        {
            // The error replaces a transition that may still be pending, so not ultrazohm_state_machine_switch_to_state()
            ultrazohm_state.current_state = error_state;
            ultrazohm_state.entry = true;
            ultrazohm_state.event_handled = false;
        }
        pending_error_code = UZ_ERROR_NONE;
    }
}

static void idle_entry(void)
{
    if (ultrazohm_state.entry)
    {
        uz_axigpio_disable_pwm_and_power_electronics();
        uz_realtime_monitor_rearm();
        ultrazohm_state.enable_control = false; // Resets the flags
        ultrazohm_state.enable_system = false;
        ultrazohm_state.stop_flag = false;
        ultrazohm_state.js_enable_control = false;
        ultrazohm_state.js_enable_system = false;
        ultrazohm_state.js_stop = false;
        ultrazohm_state.error_flag = false;
        uz_led_set_errorLED_off();
        ultrazohm_state.uz_led_states.errorLED = false;
        uz_led_set_runningLED_off();
        ultrazohm_state.uz_led_states.runningLED = false;
        ultrazohm_state_machine_event_handled();
    }
}

static void running_entry(void)
{
    if (ultrazohm_state.entry)
    {
        uz_led_set_errorLED_off();
        ultrazohm_state.uz_led_states.errorLED = false;
        uz_led_set_runningLED_off();
        ultrazohm_state.uz_led_states.runningLED = false;
        uz_axigpio_enable_pwm_and_power_electronics();
        ultrazohm_state_machine_event_handled();
    }
}

static void control_entry(void)
{
    if (ultrazohm_state.entry)
    {
        uz_led_set_errorLED_off();
        ultrazohm_state.uz_led_states.errorLED = false;
        uz_led_set_runningLED_on();
        ultrazohm_state.uz_led_states.runningLED = true;
        ultrazohm_state_machine_event_handled();
    }
}

static void error_entry(void)
{
    if (ultrazohm_state.entry)
    {
        uz_axigpio_disable_pwm_and_power_electronics();
        uz_led_set_errorLED_on();
        ultrazohm_state.uz_led_states.errorLED = true;
        uz_led_set_runningLED_off();
        ultrazohm_state.uz_led_states.runningLED = false;
        uz_led_set_userLED_off();
        ultrazohm_state.uz_led_states.userLED = false;
        uz_led_set_readyLED_off();
        ultrazohm_state.uz_led_states.readyLED = false;
        ultrazohm_state_machine_event_handled();
    }
}

static void error_during(void)
{
    if (ultrazohm_state.stop_flag)
    {
        ultrazohm_state_machine_switch_to_state(idle_state);
    }
}

static void idle_during(void)
{
    ready_LED_blink_slow();
    if (ultrazohm_state.enable_system & (!ultrazohm_state.error_flag) & (!ultrazohm_state.stop_flag))
    {
        ultrazohm_state_machine_switch_to_state(running_state);
    }
    if (ultrazohm_state.error_flag)
    {
        ultrazohm_state_machine_switch_to_state(error_state);
    }
}

static void running_during(void)
{
    ready_LED_blink_fast();
    if (ultrazohm_state.error_flag)
    {
        ultrazohm_state_machine_switch_to_state(error_state);
    }
    if (ultrazohm_state.stop_flag & (!ultrazohm_state.error_flag))
    {
        ultrazohm_state_machine_switch_to_state(idle_state);
    }
    if (ultrazohm_state.enable_control & (!ultrazohm_state.error_flag) & (!ultrazohm_state.stop_flag))
    {
        ultrazohm_state_machine_switch_to_state(control_state);
    }
}

static void control_during(void)
{
    ready_LED_blink_fast();
    if (ultrazohm_state.error_flag)
    {
        ultrazohm_state_machine_switch_to_state(error_state);
    }
    if (ultrazohm_state.stop_flag & (!ultrazohm_state.error_flag))
    {
        ultrazohm_state_machine_switch_to_state(idle_state);
    }
}

static void ready_LED_blink_fast(void)
{
    uint32_t uptime_ms = uz_SystemTime_GetUptimeInMs();
    if ((uptime_ms % 200) > 100)
    {
        uz_led_set_readyLED_on();
        ultrazohm_state.uz_led_states.readyLED = true;
    }
    else
    {
        uz_led_set_readyLED_off();
        ultrazohm_state.uz_led_states.readyLED = false;
    }
}

static void ready_LED_blink_slow(void)
{
    uint32_t uptime_sec = uz_SystemTime_GetUptimeInSec();
    if (uptime_sec % 2)
    {
        uz_led_set_readyLED_on();
        ultrazohm_state.uz_led_states.readyLED = true;
    }
    else
    {
        uz_led_set_readyLED_off();
        ultrazohm_state.uz_led_states.readyLED = false;
    }
}

void poll_buttons(void)
{
    uz_assert(ultrazohm_state.platform_revision > 0U);
    uz_assert(ultrazohm_state.platform_revision <= UZ_HARDWARE_VERSION_MAX);
    ultrazohm_state.btn_enable_control = false;
    ultrazohm_state.btn_enable_system = false;
    ultrazohm_state.btn_stop = false;

    if (ultrazohm_state.platform_revision > 2U) // in CarrierBoard_v2 there are no buttons.
    {
        ultrazohm_state.btn_enable_control = uz_GetPushButtonEnableControl();
        ultrazohm_state.btn_enable_system = uz_GetPushButtonEnableSystem();
        if (ultrazohm_state.platform_revision > 4U)
        {
            ultrazohm_state.btn_stop = uz_GetPushButtonStop();
        }
        else
        {
            ultrazohm_state.btn_stop = !uz_GetPushButtonStop();
        }
    }


#if UZ_USE_EXTERNAL_STOP
    ultrazohm_state.btn_stop = ultrazohm_state.btn_stop || (!uz_GetExternalStop());
#endif
}

static void update_state_machine_inputs(void)
{
    const bool enable_control_allowed = (ultrazohm_state.current_state == running_state) && (!ultrazohm_state.entry);

    // Consume one-shot JavaScope flags: read then clear so a new ISR event
    // queued during this function is not lost.
    const bool js_enable_system = ultrazohm_state.js_enable_system;
    const bool js_enable_control = ultrazohm_state.js_enable_control;
    const bool js_stop = ultrazohm_state.js_stop;
    ultrazohm_state.js_enable_system = false;
    ultrazohm_state.js_enable_control = false;
    ultrazohm_state.js_stop = false;

    // Stop takes priority: discard any pending enable requests.
    const bool stop_requested = ultrazohm_state.btn_stop || js_stop;
    ultrazohm_state.enable_system = !stop_requested && (ultrazohm_state.btn_enable_system || js_enable_system);
    ultrazohm_state.enable_control = !stop_requested && enable_control_allowed
                                     && (ultrazohm_state.btn_enable_control || js_enable_control);
    ultrazohm_state.stop_flag = stop_requested;
}

static void ultrazohm_state_machine_event_handled(void)
{
    ultrazohm_state.event_handled = true;
    ultrazohm_state.entry = false;
}

static void ultrazohm_state_machine_switch_to_state(platform_state_t new_state)
{
    uz_assert(ultrazohm_state.event_handled);
    ultrazohm_state.event_handled = false;
    ultrazohm_state.entry = true;
    ultrazohm_state.current_state = new_state;
}

platform_state_t ultrazohm_state_machine_get_state(void)
{
    platform_state_t state = ultrazohm_state.current_state;
    if (pending_error_code != UZ_ERROR_NONE)
    {
        state = error_state; // requested, the main loop has not completed the transition yet
    }
    return (state);
}

bool ultrazohm_state_get_led_running(void)
{
    return (ultrazohm_state.uz_led_states.runningLED);
}
bool ultrazohm_state_get_led_ready(void)
{
    return (ultrazohm_state.uz_led_states.readyLED);
}
bool ultrazohm_state_get_led_error(void)
{
    return (ultrazohm_state.uz_led_states.errorLED || (pending_error_code != UZ_ERROR_NONE));
}
bool ultrazohm_state_get_led_user(void)
{
    return (ultrazohm_state.uz_led_states.userLED);
}
