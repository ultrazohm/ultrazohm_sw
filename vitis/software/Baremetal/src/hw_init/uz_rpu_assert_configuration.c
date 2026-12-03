#include <stdbool.h>

#include "../include/uz_rpu_assert_configuration.h"
#include "xil_assert.h"

#include "../uz/uz_HAL.h"
#include "../include/uz_platform_state_machine.h"

static void uz_rpu_assert_callback(const char8 *file, s32 line);

void uz_rpu_assert_configuration(void)
{
    Xil_AssertSetCallback((Xil_AssertCallback)uz_rpu_assert_callback);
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
