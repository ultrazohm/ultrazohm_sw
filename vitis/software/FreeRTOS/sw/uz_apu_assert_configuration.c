#include <stdbool.h>

#include "../include/uz_apu_assert_configuration.h"
#include "xil_assert.h"
#include "FreeRTOS.h"
#include "task.h"

#include "../uz/uz_HAL.h"

/* FreeRTOS.h defines a missing portMEMORY_BARRIER() as empty, so only its expansion shows a BSP without the patch. */
#define UZ_APU_STRINGIFY_(x) #x
#define UZ_APU_STRINGIFY(x) UZ_APU_STRINGIFY_(x)
_Static_assert(sizeof(UZ_APU_STRINGIFY(portMEMORY_BARRIER())) > 1u,
               "FreeRTOS BSP without portMEMORY_BARRIER (A53 freezes under load): "
               "patch and rebuild the platform, see tcl_scripts/vitis_patch_UltraZohm_freertos_bsp.tcl");

static void uz_apu_assert_callback(const char8 *file, s32 line);

void uz_apu_assert_configuration(void)
{
    Xil_AssertSetCallback((Xil_AssertCallback)uz_apu_assert_callback);
}

static void uz_apu_assert_callback(const char8 *file, s32 line)
{
    uz_printf("\r\nAPU: Assertion in file %s on line %ld\r\n", file, (long)line);
    taskDISABLE_INTERRUPTS();
}
