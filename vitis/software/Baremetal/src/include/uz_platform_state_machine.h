#pragma once
#include <stdbool.h>
#include <stdint.h>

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
 * Returns ``error_state`` from the moment ``ultrazohm_state_machine_set_error(true)`` was called,
 * also before the main loop has completed the transition.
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
 * @brief Requests the error state. Can be called from any context, including ISR_Control.
 *
 * ``true`` switches PWM and power electronics off and the error LED on in the same call. From then on
 * ``ultrazohm_state_machine_get_state`` returns ``error_state`` and ``ultrazohm_state_machine_is_control_state``
 * returns false, so ISR_Control skips the control algorithm.
 * The state machine itself does not run in the caller's context: the next ``ultrazohm_state_machine_step`` in the
 * main loop completes the transition, replaces a transition that is still pending, and prints one line on the UART.
 * The error state is left with stop. Passing ``false`` has no effect.
 * 
 * @param error Set to ``true`` to request the error state.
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
 * Returns false as soon as ``ultrazohm_state_machine_set_error(true)`` was called.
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
