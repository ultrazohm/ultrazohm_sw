#pragma once

void uz_rpu_assert_configuration(void);

/**
 * @brief Registers handlers for data abort, prefetch abort and undefined instruction that switch the FPGA outputs off.
 *
 * The BSP handlers spin with the outputs left on. The UltraZohm handlers switch the PWM and power-electronics enables
 * off with the AXI GPIO driver, print the exception and the address of the faulting instruction on the UART and then
 * spin forever as well. ISR_Control and the main loop do not run again; the error LED stays off; a reboot is required.
 *
 * Call it right after Initialize_AXI_GPIO(): the driver asserts if the GPIO is not initialized. Until then the BSP
 * handlers are in place. A fork with its own main.c that does not call it keeps the BSP handlers.
 */
void uz_rpu_exception_configuration(void);
