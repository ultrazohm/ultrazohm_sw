#ifndef GLOBAL_DATA_H
#define GLOBAL_DATA_H

#include <stdbool.h>
#include <stdint.h>
#include "IP_Cores/uz_PWM_SS_2L/uz_PWM_SS_2L.h"
#include "IP_Cores/uz_interlockDeadtime2L/uz_interlockDeadtime2L.h"
#include "IP_Cores/uz_mux_axi/uz_mux_axi.h"
#include "uz/uz_wavegen/uz_wavegen.h"
// Project Wizard adapter slot headers
#include "include/a1_adapter_init.h"
#include "include/a2_adapter_init.h"
#include "include/a3_adapter_init.h"
#include "include/d1_adapter_init.h"
#include "include/d2_adapter_init.h"
#include "include/d3_adapter_init.h"
#include "include/d4_adapter_init.h"
#include "include/d5_adapter_init.h"
#include "uz/uz_pmsm_control/uz_pmsm_control.h"
#include "IP_Cores/uz_PWM_duty_freq_detection/uz_PWM_duty_freq_detection.h"

typedef struct _actualValues_
{
	float pwm_frequency_hz;
	float isr_samplerate_s;
	uint32_t  heartbeatframe_content;
	float snd_fld[33]; // index 0 unused; send fields 1..32 (see javascope.h)
	uint32_t slowDataCounter;
	float d3_input_loopback_uint32;
	/* Project Wizard BEGIN: actualValues */
	float adc_ltc2311_a1_ch0;
	float adc_ltc2311_a1_ch1;
	float adc_ltc2311_a1_ch2;
	float adc_ltc2311_a1_ch3;
	float adc_ltc2311_a1_ch4;
	float adc_ltc2311_a1_ch5;
	float adc_ltc2311_a1_ch6;
	float adc_ltc2311_a1_ch7;
	float adc_ltc2311_a2_ch0;
	float adc_ltc2311_a2_ch1;
	float adc_ltc2311_a2_ch2;
	float adc_ltc2311_a2_ch3;
	float adc_ltc2311_a2_ch4;
	float adc_ltc2311_a2_ch5;
	float adc_ltc2311_a2_ch6;
	float adc_ltc2311_a2_ch7;
	float adc_ltc2311_a3_ch0;
	float adc_ltc2311_a3_ch1;
	float adc_ltc2311_a3_ch2;
	float adc_ltc2311_a3_ch3;
	float adc_ltc2311_a3_ch4;
	float adc_ltc2311_a3_ch5;
	float adc_ltc2311_a3_ch6;
	float adc_ltc2311_a3_ch7;
	uint32_t io_card_d1_state;
	uint32_t io_card_d2_state;
	uint32_t io_card_d3_state;
	int32_t resolver_pl_interface_d4_1_revolution_counter;
	float resolver_pl_interface_d4_1_position_mech_2pi;
	float resolver_pl_interface_d4_1_position_el_2pi;
	float resolver_pl_interface_d4_1_omega_mech_rad_s;
	float resolver_pl_interface_d4_1_n_mech_rpm;
	float resolver_pl_interface_d4_1_omega_el_rad_s;
	int32_t resolver_pl_interface_d4_2_revolution_counter;
	float resolver_pl_interface_d4_2_position_mech_2pi;
	float resolver_pl_interface_d4_2_position_el_2pi;
	float resolver_pl_interface_d4_2_omega_mech_rad_s;
	float resolver_pl_interface_d4_2_n_mech_rpm;
	float resolver_pl_interface_d4_2_omega_el_rad_s;
	int32_t resolver_pl_interface_d4_3_revolution_counter;
	float resolver_pl_interface_d4_3_position_mech_2pi;
	float resolver_pl_interface_d4_3_position_el_2pi;
	float resolver_pl_interface_d4_3_omega_mech_rad_s;
	float resolver_pl_interface_d4_3_n_mech_rpm;
	float resolver_pl_interface_d4_3_omega_el_rad_s;
	int32_t resolver_pl_interface_d5_1_revolution_counter;
	float resolver_pl_interface_d5_1_position_mech_2pi;
	float resolver_pl_interface_d5_1_position_el_2pi;
	float resolver_pl_interface_d5_1_omega_mech_rad_s;
	float resolver_pl_interface_d5_1_n_mech_rpm;
	float resolver_pl_interface_d5_1_omega_el_rad_s;
	int32_t resolver_pl_interface_d5_2_revolution_counter;
	float resolver_pl_interface_d5_2_position_mech_2pi;
	float resolver_pl_interface_d5_2_position_el_2pi;
	float resolver_pl_interface_d5_2_omega_mech_rad_s;
	float resolver_pl_interface_d5_2_n_mech_rpm;
	float resolver_pl_interface_d5_2_omega_el_rad_s;
	enum uz_pmsm_control_safe_operating_region_violation m1_safe_operating_region_violation;
	enum uz_pmsm_control_safe_operating_region_violation m2_safe_operating_region_violation;
	enum uz_pmsm_control_safe_operating_region_violation m3_safe_operating_region_violation;
	enum uz_pmsm_control_safe_operating_region_violation m4_safe_operating_region_violation;
	struct uz_pmsm_measurement_values m1_measurements;
	struct uz_pmsm_measurement_values m2_measurements;
	struct uz_pmsm_measurement_values m3_measurements;
	struct uz_pmsm_measurement_values m4_measurements;
	float temp_m1_h1;
	float temp_m1_h2;
	float temp_m1_h3;
	float temp_m2_h1;
	float temp_m2_h2;
	float temp_m2_h3;
	float temp_m3_h1;
	float temp_m3_h2;
	float temp_m3_h3;
	float temp_m4_h1;
	float temp_m4_h2;
	float temp_m4_h3;
	/* Project Wizard END: actualValues */
} actualValues;

typedef struct _referenceAndSetValues_ {
/* Project Wizard BEGIN: referenceAndSetValues */
	float pwm_2L_0_halfBridgeDutyCycle_1;
	float pwm_2L_0_halfBridgeDutyCycle_2;
	float pwm_2L_0_halfBridgeDutyCycle_3;
	float pwm_2L_1_halfBridgeDutyCycle_1;
	float pwm_2L_1_halfBridgeDutyCycle_2;
	float pwm_2L_1_halfBridgeDutyCycle_3;
	float pwm_2L_2_halfBridgeDutyCycle_1;
	float pwm_2L_2_halfBridgeDutyCycle_2;
	float pwm_2L_2_halfBridgeDutyCycle_3;
	float pwm_2L_3_halfBridgeDutyCycle_1;
	float pwm_2L_3_halfBridgeDutyCycle_2;
	float pwm_2L_3_halfBridgeDutyCycle_3;
	float pwm_3L_0_halfBridgeDutyCycle_1;
	float pwm_3L_0_halfBridgeDutyCycle_2;
	float pwm_3L_0_halfBridgeDutyCycle_3;
/* Project Wizard END: referenceAndSetValues */
} referenceAndSetValues;

typedef struct{
	uz_mux_axi_t* mux_axi;
	/* Project Wizard BEGIN: objects */
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_0;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_0;
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_1;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_1;
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_2;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_2;
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_3;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_3;
	uz_wavegen_three_phase* three_phase_sine;
	uz_adcLtc2311_t* adc_ltc2311_a1;
	uz_adcLtc2311_t* adc_ltc2311_a2;
	uz_adcLtc2311_t* adc_ltc2311_a3;
	uz_axi_gpio_t* axi_gpio_d1;
	uz_axi_gpio_t* axi_gpio_d2;
	uz_axi_gpio_t* axi_gpio_d3;
	uz_resolverIP_t* resolver_ip_d4_1;
	uz_resolver_pl_interface_t* resolver_pl_interface_d4_1;
	uz_resolverIP_t* resolver_ip_d4_2;
	uz_resolver_pl_interface_t* resolver_pl_interface_d4_2;
	uz_resolverIP_t* resolver_ip_d4_3;
	uz_resolver_pl_interface_t* resolver_pl_interface_d4_3;
	uz_resolverIP_t* resolver_ip_d5_1;
	uz_resolver_pl_interface_t* resolver_pl_interface_d5_1;
	uz_resolverIP_t* resolver_ip_d5_2;
	uz_resolver_pl_interface_t* resolver_pl_interface_d5_2;
	uz_wavegen_three_phase* m1_sine;
	uz_wavegen_three_phase* m2_sine;
	uz_wavegen_three_phase* m3_sine;
	uz_wavegen_three_phase* m4_sine;
	uz_pmsm_control_t *m1_prime_mover_control;
	uz_pmsm_control_t *m2_dut_control;
	uz_pmsm_control_t *m3_prime_mover_control;
	uz_pmsm_control_t *m4_dut_control;
	struct uz_pmsm_measurement_values *m1_measurements;
	struct uz_pmsm_measurement_values *m2_measurements;
	struct uz_pmsm_measurement_values *m3_measurements;
	struct uz_pmsm_measurement_values *m4_measurements;
	struct uz_pmsm_actual_data *m1_actual_data;
	struct uz_pmsm_actual_data *m2_actual_data;
	struct uz_pmsm_actual_data *m3_actual_data;
	struct uz_pmsm_actual_data *m4_actual_data;
	struct uz_pmsm_reference_values *m1_reference_values;
	struct uz_pmsm_reference_values *m2_reference_values;
	struct uz_pmsm_reference_values *m3_reference_values;
	struct uz_pmsm_reference_values *m4_reference_values;
	uz_PWM_duty_freq_detection_t* temp_m1_h1;
	uz_PWM_duty_freq_detection_t* temp_m1_h2;
	uz_PWM_duty_freq_detection_t* temp_m1_h3;
	uz_PWM_duty_freq_detection_t *temp_m2_h1;
	uz_PWM_duty_freq_detection_t *temp_m2_h2;
	uz_PWM_duty_freq_detection_t *temp_m2_h3;
	uz_PWM_duty_freq_detection_t *temp_m3_h1;
	uz_PWM_duty_freq_detection_t *temp_m3_h2;
	uz_PWM_duty_freq_detection_t *temp_m3_h3;
	uz_PWM_duty_freq_detection_t *temp_m4_h1;
	uz_PWM_duty_freq_detection_t *temp_m4_h2;
	uz_PWM_duty_freq_detection_t *temp_m4_h3;
	/* Project Wizard END: objects */
}object_pointers_t;

enum control_mode_t
{
	control_mode_m1_only_foc = 0,
	control_mode_m2_only_foc,
	control_mode_m3_only_foc,
	control_mode_m4_only_foc,
	control_mode_m12_only_foc,
	control_mode_m34_only_foc,
	control_mode_m1234_foc,
	control_mode_manual,
	control_mode_dpt,
	control_mode_m12_rl,     // M1 speed-controlled FOC, M2 controlled by the RL actor (real plant)
	control_mode_rl_swmodel, // RL actor against uz_pmsm_swmodel, all inverters tristated
};

enum dpt_mode_t
{
	dpt_mode_off=0,
	dpt_mode_first_on,
	dpt_mode_during_off,
	dpt_mode_second_on,
	dpt_mode_idle
};

typedef struct _DS_Data_ {
	referenceAndSetValues rasv;
	actualValues av;
	object_pointers_t objects;
	struct uz_3ph_abc_t m1_duty;
	struct uz_3ph_abc_t m2_duty;
	struct uz_3ph_abc_t m3_duty;
	struct uz_3ph_abc_t m4_duty;
	struct uz_3ph_abc_t m1_duty_from_javascope;
	struct uz_3ph_abc_t m2_duty_from_javascope;
	struct uz_3ph_abc_t m3_duty_from_javascope;
	struct uz_3ph_abc_t m4_duty_from_javascope;
	struct uz_3ph_abc_t m1_phase_current;
	struct uz_3ph_abc_t m1_phase_voltage;
	struct uz_3ph_abc_t m2_phase_current;
	struct uz_3ph_abc_t m2_phase_voltage;
	struct uz_3ph_abc_t m3_phase_current;
	struct uz_3ph_abc_t m3_phase_voltage;
	struct uz_3ph_abc_t m4_phase_current;
	struct uz_3ph_abc_t m4_phase_voltage;
	float m1_dc_current;
	float m2_dc_current;
	float m3_dc_current;
	float m4_dc_current;
	float m34_dc_voltage;
	float m12_dc_voltage;
	bool d1_inverter_enable;
	bool d2_inverter_enable;
	bool d3_inverter_enable;
	bool d4_inverter_enable;
	enum control_mode_t control_mode;
	enum dpt_mode_t dpt_mode;
	float sine_amp;
	float sine_frq;
	float m1_prime_mover_n_ref_rpm;
	float m2_dut_n_ref_rpm;
	float m3_prime_mover_n_ref_rpm;
	float m4_dut_n_ref_rpm;
	struct uz_3ph_dq_t m1_prime_mover_i_dq_ref_A;
	struct uz_3ph_dq_t m2_dut_i_dq_ref_A;
	struct uz_3ph_dq_t m3_prime_mover_i_dq_ref_A;
	struct uz_3ph_dq_t m4_dut_i_dq_ref_A;
} DS_Data;

#endif

