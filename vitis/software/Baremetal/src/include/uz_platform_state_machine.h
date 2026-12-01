#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "../uz/uz_error_code/uz_error_code.h"

/**
 * @brief Enum for the available states of the UltraZohm
 * 
 */
typedef enum
{
    idle_state = 0, // _state is used here to prevent name duplication with the flags
    running_state,
    control_state,
    error_state
} platform_state_t;


/**
 * @brief Returns the current state of the ultrazohm
 * 
 * @return platform_state_t 
 */
platform_state_t ultrazohm_state_machine_get_state(void);

/**
 * @brief Exectures the central state machine of the UltraZohm once
 * 
 */
void ultrazohm_state_machine_step(void);

/**
 * @brief Requests the error state from any context, including ISR_Control.
 *
 * Switches the FPGA outputs off and the error LED on at once, latches the error code for the GUI and makes
 * ``ultrazohm_state_machine_get_state`` and ``ultrazohm_state_machine_is_control_state`` report the error state
 * from now on, so ISR_Control skips the user control code from its next run.
 * The main loop completes the transition (``error_entry``) in its next ``ultrazohm_state_machine_step``;
 * a transition that is still pending at that time is replaced by the error.
 * Unlike ``ultrazohm_state_machine_set_error``, this does not run the state machine in the caller's context.
 *
 * @param code Cause of the error, not ``UZ_ERROR_NONE``
 */
void ultrazohm_state_machine_request_error(uz_error_code_t code);

/**
 * @brief Returns the code of the last error, ``UZ_ERROR_NONE`` if there was none or after ``ultrazohm_state_machine_clear_error_code``.
 *
 * The code stays readable after STOP returned the system to idle. JavaScope shows it in the ``error code`` field.
 *
 * @return uz_error_code_t as uint32_t
 */
uint32_t ultrazohm_state_machine_get_error_code(void);

/**
 * @brief Clears the latched error code (JavaScope ``Error Reset``). Does not leave the error state, only STOP does.
 */
void ultrazohm_state_machine_clear_error_code(void);

/**
 * @brief Latches a one-shot enable system request for the next state machine step.
 *
 * Passing ``false`` has no effect. The flag is consumed and cleared by
 * ``ultrazohm_state_machine_step``; a stop active at that time discards it.
 *
 * @param enable_system Set to ``true`` to latch the request.
 */
void ultrazohm_state_machine_set_enable_system(bool enable_system);

/**
 * @brief Latches a one-shot enable control request for the next state machine step.
 *
 * Passing ``false`` has no effect. The flag is consumed and cleared by
 * ``ultrazohm_state_machine_step``; a stop active at that time discards it.
 *
 * @param enable_control Set to ``true`` to latch the request.
 */
void ultrazohm_state_machine_set_enable_control(bool enable_control);

/**
 * @brief Latches a one-shot stop request for the next state machine step.
 *
 * Passing ``false`` has no effect. Stop takes priority over any pending
 * enable requests in the same step.
 *
 * @param stop Set to ``true`` to latch the request.
 */
void ultrazohm_state_machine_set_stop(bool stop);

/**
 * @brief Sets the user LED
 *
 * @param onoff
 */
void ultrazohm_state_machine_set_userLED(bool onoff);

/**
 * @brief Sets the input signal error of the state machine and runs one state machine step in the caller's context.
 * Not safe from ISR_Control, use ``ultrazohm_state_machine_request_error`` there. Latches ``UZ_ERROR_SW_SET_ERROR`` as error code.
 * 
 * @param error 
 */
void ultrazohm_state_machine_set_error(bool error);

/**
 * @brief Get state of the input signal enable system
 * 
 * @return true 
 * @return false 
 */
bool ultrazohm_state_machine_get_enable_system(void);

/**
 * @brief Get state of the input signal enable control
 * 
 * @return true 
 * @return false 
 */
bool ultrazohm_state_machine_get_enable_control(void);

/**
 * @brief Special function to check if the state machine is in the state "control" - should only be used in the ISR!
 * Returns false as soon as an error was requested with ``ultrazohm_state_machine_request_error``.
 * 
 * @return true 
 * @return false 
 */
bool ultrazohm_state_machine_is_control_state(void);

/**
 * @brief Returns the current state of the running led
 * 
 * @return true 
 * @return false 
 */
bool ultrazohm_state_get_led_running(void);

/**
 * @brief Returns the current state of the ready led
 * 
 * @return true 
 * @return false 
 */
bool ultrazohm_state_get_led_ready(void);

/**
 * @brief Returns the current state of the error led
 * 
 * @return true 
 * @return false 
 */
bool ultrazohm_state_get_led_error(void);

/**
 * @brief Returns the current state of the user led
 *
 * @return true
 * @return false
 */
bool ultrazohm_state_get_led_user(void);

void ultrazohm_state_machine_init(uint32_t ultrazohm_revision);
