#include <stdbool.h>

#include "../include/uz_rpu_assert_configuration.h"
#include "xil_assert.h"
#include "xil_exception.h"
#include "xil_types.h"
#include "xpseudo_asm.h"
#include "xreg_cortexr5.h"

#include "../uz/uz_HAL.h"
#include "../include/uz_platform_state_machine.h"

// Addresses of the faulting instructions, written by the BSP exception vectors before the handler runs (xil_exception.c)
extern u32 DataAbortAddr;
extern u32 PrefetchAbortAddr;
extern u32 UndefinedExceptionAddr;

static void uz_rpu_assert_callback(const char8 *file, s32 line);
static void uz_rpu_data_abort_handler(void *callback_ref);
static void uz_rpu_prefetch_abort_handler(void *callback_ref);
static void uz_rpu_undefined_instruction_handler(void *callback_ref);

void uz_rpu_assert_configuration(void)
{
    Xil_AssertSetCallback((Xil_AssertCallback)uz_rpu_assert_callback);
    Xil_ExceptionRegisterHandler(XIL_EXCEPTION_ID_DATA_ABORT_INT, uz_rpu_data_abort_handler, NULL);
    Xil_ExceptionRegisterHandler(XIL_EXCEPTION_ID_PREFETCH_ABORT_INT, uz_rpu_prefetch_abort_handler, NULL);
    Xil_ExceptionRegisterHandler(XIL_EXCEPTION_ID_UNDEFINED_INT, uz_rpu_undefined_instruction_handler, NULL);
}

static void uz_rpu_assert_callback(const char8 *file, s32 line)
{
    // ultrazohm_state_machine_set_error() uses drivers that assert if they are not initialized yet (assertion early in main()).
    // That assertion calls back into here: the nested call only prints, then Xil_Assert() spins.
    static bool in_callback = false;
    uz_printf("\r\n RPU: Assertion in file %s on line %d\r\n", file, line);
    if (!in_callback)
    {
        in_callback = true;
        ultrazohm_state_machine_set_error(true);
        in_callback = false;
    }
}

// Same reaction as the assertion callback, then the BSP handler spins with IRQ masked: neither ISR_Control nor the main
// loop run again. Before the GPIOs are initialized, the drivers behind set_error() assert, as for an early assertion.
static void uz_rpu_data_abort_handler(void *callback_ref)
{
    const u32 fault_status = mfcp(XREG_CP15_DATA_FAULT_STATUS);
    const u32 fault_address = mfcp(XREG_CP15_DATA_FAULT_ADDRESS);
    uz_printf("\r\nRPU: Data abort by the instruction at 0x%08x, data address 0x%08x, DFSR 0x%08x. Outputs off, reboot required.\r\n",
              DataAbortAddr, fault_address, fault_status);
    ultrazohm_state_machine_set_error(true);
    Xil_DataAbortHandler(callback_ref); // spins forever
}

static void uz_rpu_prefetch_abort_handler(void *callback_ref)
{
    const u32 fault_status = mfcp(XREG_CP15_INST_FAULT_STATUS);
    uz_printf("\r\nRPU: Prefetch abort at 0x%08x, IFSR 0x%08x. Outputs off, reboot required.\r\n", PrefetchAbortAddr, fault_status);
    ultrazohm_state_machine_set_error(true);
    Xil_PrefetchAbortHandler(callback_ref); // spins forever
}

static void uz_rpu_undefined_instruction_handler(void *callback_ref)
{
    uz_printf("\r\nRPU: Undefined instruction at 0x%08x. Outputs off, reboot required.\r\n", UndefinedExceptionAddr);
    ultrazohm_state_machine_set_error(true);
    Xil_UndefinedExceptionHandler(callback_ref); // spins forever
}
