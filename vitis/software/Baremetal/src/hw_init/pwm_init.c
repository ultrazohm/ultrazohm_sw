/*
 * Project Wizard generated file.
 *
 * This file is fully owned by Project Wizard code generation.
 * Manual changes may be overwritten the next time software files are generated.
 */

#include "../include/pwm_init.h"
#include "../defines.h"
#include "../uz/uz_HAL.h"
#include "../uz/uz_global_configuration.h"
#include "../IP_Cores/uz_interlockDeadtime2L/uz_interlockDeadtime2L_private.h"
#include "../IP_Cores/PWM_SS_3L_ip_addr.h"
#include "xil_io.h"
#include "xparameters.h"
#include <math.h>


static struct uz_PWM_SS_2L_config_t project_wizard_pwm_2l_0_config = {
    .base_address = XPAR_UZ_PWM_PWM_2L_PWM_AND_SS_CONTROL_V_0_BASEADDR,
    .ip_clk_frequency_Hz = 100000000,
    .Tristate_HB1 = false,
    .Tristate_HB2 = false,
    .Tristate_HB3 = false,
    .min_pulse_width_in_microseconds = UZ_PWM_MINIMUM_PULSE_WIDTH_IN_US + UZ_PWM_DEADTIME_IN_US,
    .PWM_freq_Hz = UZ_PWM_FREQUENCY,
    .PWM_mode = normalized_input_via_AXI,
    .PWM_en = true,
    .use_external_counter = true,
    .init_dutyCyc_HB1 = 0.0f,
    .init_dutyCyc_HB2 = 0.0f,
    .init_dutyCyc_HB3 = 0.0f,
    .triangle_shift_HB1 = 0.0f,
    .triangle_shift_HB2 = 0.0f,
    .triangle_shift_HB3 = 0.0f,
    .trigger_source = trigger_at_MIN
};

static uz_interlockDeadtime2L project_wizard_deadtime_2l_0 = {
    .base_address = XPAR_UZ_PWM_PWM_2L_UZ_INTERLOCKDEADTIME_0_BASEADDR,
    .clock_frequency_MHz = 100,
    .deadtime_us = UZ_PWM_DEADTIME_IN_US,
    .inverse_bottom_switch = false
};

uz_PWM_SS_2L_t* initialize_project_wizard_pwm_2l_0(void)
{
    return uz_PWM_SS_2L_init(project_wizard_pwm_2l_0_config);
}

uz_interlockDeadtime2L_handle initialize_project_wizard_deadtime_2l_0(void)
{
    return uz_interlockDeadtime2L_init(&project_wizard_deadtime_2l_0);
}



void project_wizard_update_pwm_outputs(DS_Data* data)
{

    uz_PWM_SS_2L_set_duty_cycle(
        data->objects.project_wizard_pwm_2l_0,
        data->rasv.pwm_2L_0_halfBridgeDutyCycle_1,
        data->rasv.pwm_2L_0_halfBridgeDutyCycle_2,
        data->rasv.pwm_2L_0_halfBridgeDutyCycle_3
    );


}
