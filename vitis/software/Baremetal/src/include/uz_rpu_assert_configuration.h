#pragma once

/**
 * @brief Registers the assertion callback and the handlers for data abort, prefetch abort and undefined instruction.
 *
 * All of them print where it happened on the UART and call ultrazohm_state_machine_set_error(true), which switches the
 * FPGA outputs off and the error LED on. The exception handlers then spin in the BSP handler; a reboot is required.
 * Before the GPIOs are initialized in main(), the drivers behind ultrazohm_state_machine_set_error() assert, as for an
 * assertion at that point.
 */
void uz_rpu_assert_configuration(void);
