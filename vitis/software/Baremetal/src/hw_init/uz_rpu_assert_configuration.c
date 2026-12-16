#include <stdbool.h>
#include <stddef.h>

#include "../include/uz_rpu_assert_configuration.h"
#include "xil_assert.h"

#include "../uz/uz_HAL.h"
#include "../include/uz_platform_state_machine.h"
#include "../globalData.h"
#include "../IP_Cores/uz_PWM_SS_2L/uz_PWM_SS_2L.h"

extern DS_Data Global_Data;

static void uz_rpu_assert_callback(const char8 *file, s32 line);
static void uz_rpu_assert_tristate(uz_PWM_SS_2L_t *pwm);
static void uz_rpu_assert_disable_gates(uz_inverter_adapter_t *inverter);

void uz_rpu_assert_configuration(void)
{
    Xil_AssertSetCallback((Xil_AssertCallback)uz_rpu_assert_callback);
}

static void uz_rpu_assert_tristate(uz_PWM_SS_2L_t *pwm)
{
    // Handles are NULL until the IP cores are initialized; the driver asserts on NULL.
    if (pwm != NULL)
    {
        uz_PWM_SS_2L_set_tristate(pwm, true, true, true);
    }
}

static void uz_rpu_assert_disable_gates(uz_inverter_adapter_t *inverter)
{
    if (inverter != NULL)
    {
        uz_inverter_adapter_set_PWM_EN(inverter, false);
    }
}

static void uz_rpu_assert_callback(const char8 *file, s32 line)
{
    // An assertion never returns (Xil_Assert waits forever). If it fires inside the ISR, the ISR
    // never runs again, so its error-state code cannot tristate the inverters and they would keep
    // switching with their last duty cycles. Tristate all four 2L PWM blocks here, before anything
    // slow, and switch off the gate enables of both inverters. The flag keeps an assertion of the
    // driver itself from recursing.
    static bool tristate_requested = false;
    if (!tristate_requested)
    {
        tristate_requested = true;
        uz_rpu_assert_tristate(Global_Data.objects.project_wizard_pwm_2l_0);
        uz_rpu_assert_tristate(Global_Data.objects.project_wizard_pwm_2l_1);
        uz_rpu_assert_tristate(Global_Data.objects.project_wizard_pwm_2l_2);
        uz_rpu_assert_tristate(Global_Data.objects.project_wizard_pwm_2l_3);
        uz_rpu_assert_disable_gates(Global_Data.objects.inverter_adapter_d1);
        uz_rpu_assert_disable_gates(Global_Data.objects.inverter_adapter_d2);
    }
    uz_printf("\r\n RPU: Assertion in file %s on line %d\r\n", file, line);
    ultrazohm_state_machine_set_error(true);
}
