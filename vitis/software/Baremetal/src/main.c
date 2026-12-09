/******************************************************************************
 * Copyright 2021 Eyke Liegmann, Tobias Schindler, Sebastian Wendel
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and limitations under the License.
 ******************************************************************************/

// Includes from own files
#include "main.h"
#include "include/deskbench_control.h"
#include "include/block_transfer.h"
#if UZ_PT1_REPLAY == 1U
#include "uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
#include "uz/uz_exported_actor/examples/uz_actor_pmsm_replay.h"
#endif
#include "xparameters.h"

// Initialize the global variables
DS_Data Global_Data = {
    .rasv = {
/* Project Wizard BEGIN: rasv_initializer */
        .pwm_2L_0_halfBridgeDutyCycle_1 = 0.0f,
        .pwm_2L_0_halfBridgeDutyCycle_2 = 0.0f,
        .pwm_2L_0_halfBridgeDutyCycle_3 = 0.0f,
        .pwm_2L_1_halfBridgeDutyCycle_1 = 0.0f,
        .pwm_2L_1_halfBridgeDutyCycle_2 = 0.0f,
        .pwm_2L_1_halfBridgeDutyCycle_3 = 0.0f,
        .pwm_2L_2_halfBridgeDutyCycle_1 = 0.0f,
        .pwm_2L_2_halfBridgeDutyCycle_2 = 0.0f,
        .pwm_2L_2_halfBridgeDutyCycle_3 = 0.0f,
        .pwm_2L_3_halfBridgeDutyCycle_1 = 0.0f,
        .pwm_2L_3_halfBridgeDutyCycle_2 = 0.0f,
        .pwm_2L_3_halfBridgeDutyCycle_3 = 0.0f,
        .pwm_3L_0_halfBridgeDutyCycle_1 = 0.0f,
        .pwm_3L_0_halfBridgeDutyCycle_2 = 0.0f,
        .pwm_3L_0_halfBridgeDutyCycle_3 = 0.0f,
/* Project Wizard END: rasv_initializer */
    },
    .av.pwm_frequency_hz = UZ_PWM_FREQUENCY,
    .av.isr_samplerate_s = INTERRUPT_ADC_TO_ISR_RATIO_USER_CHOICE / (UZ_PWM_FREQUENCY * Interrupt_ISR_freq_factor)};

enum init_chain
{
    init_assertions = 0,
    wait_for_apu_handshake,
    init_gpios,
    init_software,
    init_ip_cores,
    print_msg,
    init_interrupts,
    infinite_loop
};
enum init_chain initialization_chain = init_assertions;
#include "APU_RPU_shared.h"
#include "xil_cache.h"

uint32_t apu_version_final = 0;
uint32_t rpu_version_final = 0;

struct uz_PWM_duty_freq_detection_config_t temp_m1_h1_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_0_BASEADDR,.ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m1_h2_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_1_BASEADDR,.ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m1_h3_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_2_BASEADDR,.ip_clk_frequency_Hz = 100000000U};

struct uz_PWM_duty_freq_detection_config_t temp_m2_h1_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_3_BASEADDR, .ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m2_h2_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_4_BASEADDR, .ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m2_h3_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_5_BASEADDR, .ip_clk_frequency_Hz = 100000000U};

struct uz_PWM_duty_freq_detection_config_t temp_m3_h1_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_6_BASEADDR, .ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m3_h2_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_7_BASEADDR, .ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m3_h3_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_8_BASEADDR, .ip_clk_frequency_Hz = 100000000U};

struct uz_PWM_duty_freq_detection_config_t temp_m4_h1_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_9_BASEADDR, .ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m4_h2_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_10_BASEADDR, .ip_clk_frequency_Hz = 100000000U};
struct uz_PWM_duty_freq_detection_config_t temp_m4_h3_config = {.base_address = XPAR_UZ_DIGITAL_ADAPTER_D3_ADAPTER_UZ_PWMDUTYFREQDETECT_11_BASEADDR, .ip_clk_frequency_Hz = 100000000U};


int main(void)
{
    int status = UZ_SUCCESS;
    while (1)
    {
        switch (initialization_chain)
        {
        case init_assertions:
            uz_rpu_assert_configuration();
            initialization_chain = wait_for_apu_handshake;
            break;
        case wait_for_apu_handshake:
            write_rpu_version(0U);
            do
            {
                apu_version_final = read_apu_version();
            } while (!(apu_version_final == 257U));
            write_rpu_version(UZ_HARDWARE_VERSION);
            do
            {
                apu_version_final = read_apu_version();
            } while ((apu_version_final == 257U));
            write_rpu_version(apu_version_final);
            initialization_chain = init_gpios;
            break;
        case init_gpios:
        	uz_sleep_seconds(5);
            Initialize_AXI_GPIO();
            uz_assert((apu_version_final > 0U) && (apu_version_final <= UZ_HARDWARE_VERSION_MAX));
            uz_frontpanel_button_and_led_init(apu_version_final);
            ultrazohm_state_machine_init(apu_version_final);
            initialization_chain = init_software;
            break;
        case init_software:
            uz_SystemTime_init();
#if UZ_PT1_REPLAY == 1U
            // RL actor, weight upload and software model; used by control_mode_m12_rl and control_mode_rl_swmodel.
            uz_assert(Global_Data.av.isr_samplerate_s > 0.0f);
            uz_actor_pt1_replay_init(1.0f / Global_Data.av.isr_samplerate_s);
            uz_actor_pmsm_replay_init(1.0f / Global_Data.av.isr_samplerate_s);
#endif
            initialization_chain = init_ip_cores;
            break;
        case init_ip_cores:
            /* Project Wizard BEGIN: init_ip_cores */
			Global_Data.objects.project_wizard_deadtime_2l_0 = initialize_project_wizard_deadtime_2l_0();
			uz_interlockDeadtime2L_set_enable_output(Global_Data.objects.project_wizard_deadtime_2l_0, true);
			Global_Data.objects.project_wizard_pwm_2l_0 = initialize_project_wizard_pwm_2l_0();
			Global_Data.objects.project_wizard_deadtime_2l_1 = initialize_project_wizard_deadtime_2l_1();
			uz_interlockDeadtime2L_set_enable_output(Global_Data.objects.project_wizard_deadtime_2l_1, true);
			Global_Data.objects.project_wizard_pwm_2l_1 = initialize_project_wizard_pwm_2l_1();
			Global_Data.objects.project_wizard_deadtime_2l_2 = initialize_project_wizard_deadtime_2l_2();
			uz_interlockDeadtime2L_set_enable_output(Global_Data.objects.project_wizard_deadtime_2l_2, true);
			Global_Data.objects.project_wizard_pwm_2l_2 = initialize_project_wizard_pwm_2l_2();
			Global_Data.objects.project_wizard_deadtime_2l_3 = initialize_project_wizard_deadtime_2l_3();
			uz_interlockDeadtime2L_set_enable_output(Global_Data.objects.project_wizard_deadtime_2l_3, true);
			Global_Data.objects.project_wizard_pwm_2l_3 = initialize_project_wizard_pwm_2l_3();
			initialize_project_wizard_pwm_3l(&Global_Data);
			Global_Data.objects.three_phase_sine = uz_wavegen_three_phase_init();
			Global_Data.objects.adc_ltc2311_a1 = initialize_adc_ltc2311_a1();
			Global_Data.objects.adc_ltc2311_a2 = initialize_adc_ltc2311_a2();
			Global_Data.objects.adc_ltc2311_a3 = initialize_adc_ltc2311_a3();
			Global_Data.objects.axi_gpio_d1 = initialize_axi_gpio_d1();
			Global_Data.objects.axi_gpio_d2 = initialize_axi_gpio_d2();
			Global_Data.objects.axi_gpio_d3 = initialize_axi_gpio_d3();
			Global_Data.objects.resolver_ip_d4_1 = initialize_resolver_ip_d4_1();
			Global_Data.objects.resolver_pl_interface_d4_1 = initialize_resolver_pl_interface_d4_1();
			Global_Data.objects.resolver_ip_d4_2 = initialize_resolver_ip_d4_2();
			Global_Data.objects.resolver_pl_interface_d4_2 = initialize_resolver_pl_interface_d4_2();
			Global_Data.objects.resolver_ip_d4_3 = initialize_resolver_ip_d4_3();
			Global_Data.objects.resolver_pl_interface_d4_3 = initialize_resolver_pl_interface_d4_3();
			Global_Data.objects.resolver_ip_d5_1 = initialize_resolver_ip_d5_1();
			Global_Data.objects.resolver_pl_interface_d5_1 = initialize_resolver_pl_interface_d5_1();
			Global_Data.objects.resolver_ip_d5_2 = initialize_resolver_ip_d5_2();
			Global_Data.objects.resolver_pl_interface_d5_2 = initialize_resolver_pl_interface_d5_2();
            Global_Data.objects.m1_sine = uz_wavegen_three_phase_init();
            Global_Data.objects.m2_sine = uz_wavegen_three_phase_init();
            Global_Data.objects.m3_sine = uz_wavegen_three_phase_init();
            Global_Data.objects.m4_sine = uz_wavegen_three_phase_init();
            Global_Data.objects.temp_m1_h1 = uz_PWM_duty_freq_detection_init(temp_m1_h1_config);
            Global_Data.objects.temp_m1_h2 = uz_PWM_duty_freq_detection_init(temp_m1_h2_config);
            Global_Data.objects.temp_m1_h3 = uz_PWM_duty_freq_detection_init(temp_m1_h3_config);
            Global_Data.objects.temp_m2_h1 = uz_PWM_duty_freq_detection_init(temp_m2_h1_config);
            Global_Data.objects.temp_m2_h2 = uz_PWM_duty_freq_detection_init(temp_m2_h2_config);
            Global_Data.objects.temp_m2_h3 = uz_PWM_duty_freq_detection_init(temp_m2_h3_config);
            Global_Data.objects.temp_m3_h1 = uz_PWM_duty_freq_detection_init(temp_m3_h1_config);
            Global_Data.objects.temp_m3_h2 = uz_PWM_duty_freq_detection_init(temp_m3_h2_config);
            Global_Data.objects.temp_m3_h3 = uz_PWM_duty_freq_detection_init(temp_m3_h3_config);
            Global_Data.objects.temp_m4_h1 = uz_PWM_duty_freq_detection_init(temp_m4_h1_config);
            Global_Data.objects.temp_m4_h2 = uz_PWM_duty_freq_detection_init(temp_m4_h2_config);
            Global_Data.objects.temp_m4_h3 = uz_PWM_duty_freq_detection_init(temp_m4_h3_config);
            deskbench_control_init(&Global_Data);
            JavaScope_initialize(&Global_Data);
                /* Project Wizard END: init_ip_cores */
                initialization_chain = print_msg;
            break;
        case print_msg:
            uz_printf("\r\n\r\n");
            uz_printf("Welcome to the UltraZohm\r\n");
            uz_printf("----------------------------------------\r\n");
            uz_printf("RPU: Build Date of main.c: %s at %s,\r\n", __DATE__, __TIME__);
            uz_print_bitstream_timestamp();
            uz_print_control_frequency(Global_Data.av.pwm_frequency_hz, Global_Data.av.isr_samplerate_s);
            initialization_chain = init_interrupts;
            break;
        case init_interrupts:
            uz_axigpio_enable_datamover();
            block_transfer_init();
            Initialize_ISR();
            Global_Data.objects.mux_axi = initialize_uz_mux_axi(); // Initialize the Interrupt-Mux - last line of code before infinite loop
            initialization_chain = infinite_loop;
            break;
        case infinite_loop:
            ultrazohm_state_machine_step();
            // Blocks from the host (actor parameters, songs) are checked and taken here, outside of the control interrupt.
            block_transfer_step();
            break;
        default:
            break;
        }
    }
    return (status);
}
