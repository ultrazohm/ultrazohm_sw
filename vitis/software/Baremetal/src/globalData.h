#ifndef GLOBAL_DATA_H
#define GLOBAL_DATA_H

#include <stdbool.h>
#include <stdint.h>
#include "uz/uz_pos_to_speed_pll/uz_pos_to_speed_pll.h"
#include "IP_Cores/uz_PWM_SS_2L/uz_PWM_SS_2L.h"
#include "IP_Cores/uz_interlockDeadtime2L/uz_interlockDeadtime2L.h"
#include "IP_Cores/uz_mux_axi/uz_mux_axi.h"
#include "IP_Cores/uz_pmsmmodel/uz_pmsmModel.h"
#include "uz/uz_pmsm_control/uz_pmsm_control.h"
#include "../src/uz/uz_signals/uz_signals.h"
// Project Wizard adapter slot headers
#include "include/a1_adapter_init.h"
#include "include/a2_adapter_init.h"
#include "include/a3_adapter_init.h"
#include "include/d1_adapter_init.h"
#include "include/d2_adapter_init.h"
#include "include/d3_adapter_init.h"
#include "include/d4_adapter_init.h"
#include "include/d5_adapter_init.h"

enum dut_backend {
    DUT_BACKEND_CIL = 0,
    DUT_BACKEND_DESKBENCH = 1,
    DUT_BACKEND_DUTY_CYCLE = 2,
    DUT_BACKEND_RL_REAL = 3 /* RL actor drives the real DUT; prime mover on request. */
};
enum prime_mover_duty_phase {
    PRIME_MOVER_DUTY_NONE = 0, PRIME_MOVER_DUTY_A, PRIME_MOVER_DUTY_B, PRIME_MOVER_DUTY_C
};

typedef struct _actualValues_ {
	float pwm_frequency_hz;
	float isr_samplerate_s;
	uint32_t  heartbeatframe_content;
	float snd_fld[33]; // index 0 unused; send fields 1..32 (see javascope.h)
	uint32_t slowDataCounter;
	struct uz_pmsmModel_inputs_t pmsm_cil_inputs;
	struct uz_pmsmModel_outputs_t pmsm_cil_outputs;
	struct uz_pmsm_measurement_values dut_measurements;
	uz_3ph_dq_t dut_measured_currents_dq_A; /* Controller feedback from the active DUT backend. */
	float dut_speed_rpm;
	float dut_shaft_torque_Nm; /* Offset-compensated Burster measurement. */
	float dut_torque_Nm; /* Estimated electromagnetic torque, not a shaft-sensor reading. */
	uz_3ph_dq_t dut_reference_currents_dq_A;
	uz_3ph_dq_t dut_reference_voltages_dq_V;
	float dut_theta_el_rad;
	struct uz_pmsm_actual_data prime_mover_actual;
	uz_3ph_dq_t prime_mover_ref_i_dq_in_A;
	uz_3ph_dq_t prime_mover_ref_v_dq_in_V;
	struct uz_pmsm_measurement_values prime_mover_measurements;
	enum dut_backend dut_backend;
	float dut_backend_code;
	bool deskbench_inputs_ready;
	bool prime_mover_duty_active;
	bool rl_prime_mover_active; /* Prime mover drives the shaft in the RL backend. */
	float deskbench_inputs_ready_code;
	enum uz_pmsm_control_safe_operating_region_violation prime_mover_violation;
	enum uz_pmsm_control_safe_operating_region_violation dut_violation;
	float dut_violation_code; /* JavaScope transports floats, not enum storage. */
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
	struct uz_inverter_adapter_outputs_t inverter_adapter_d1;
	struct uz_inverter_adapter_outputs_t inverter_adapter_d2;
	uint32_t ssi_encoder_d4_1_position_raw_single_turn;
	uint32_t ssi_encoder_d4_1_position_raw_multi_turn;
	uint32_t ssi_encoder_d4_1_position_multi_turn;
	float ssi_encoder_d4_1_position_mech_si_single_turn;
	float ssi_encoder_d4_1_position_el_si_single_turn;
	float ssi_encoder_d4_1_speed_mech_si;
	float ssi_encoder_d4_1_speed_el_si;
	float ssi_encoder_d4_1_speed_mech_rpm;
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
	float speed_ref_rpm_prime_mover;
	enum dut_backend requested_dut_backend;
	bool rl_prime_mover_enable; /* Send field 7: prime mover on (true) or free shaft in the RL backend. */
	float prime_mover_duty_cycle_ref; /* Pending send-field 4 setting, in [0, 1]. */
	float prime_mover_duty_cycle_applied; /* Snapshot taken by a phase-button press. */
	enum prime_mover_duty_phase prime_mover_duty_phase;

	uz_3ph_dq_t dut_current_reference_A;
	float pmsm_cil_dc_link_voltage_V;
	bool dut_acknowledge_error; /* One-shot acknowledgement for both controllers, outside control_state. */
	float ramped_speed_ref_rpm_prime_mover;
} referenceAndSetValues;

typedef struct{
	uz_mux_axi_t* mux_axi;
	uz_pmsmModel_t *pmsm_cil;
	uz_pmsm_control_t *dut;
	uz_pmsm_control_t *prime_mover;
	uz_ramp_t *speed_ref_ramp_prime_mover;
	uz_pos_to_speed_pll_t *dut_speed_pll;
	uz_pos_to_speed_pll_t *prime_mover_speed_pll;
	/* Project Wizard BEGIN: objects */
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_0;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_0;
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_1;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_1;
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_2;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_2;
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_3;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_3;
	uz_adcLtc2311_t* adc_ltc2311_a1;
	uz_adcLtc2311_t* adc_ltc2311_a2;
	uz_adcLtc2311_t* adc_ltc2311_a3;
	uz_inverter_adapter_t* inverter_adapter_d1;
	uz_inverter_adapter_t* inverter_adapter_d2;
	uz_ssi_interface_t* ssi_encoder_d4_1;
	uz_resolverIP_t* resolver_ip_d5_1;
	uz_resolver_pl_interface_t* resolver_pl_interface_d5_1;
	uz_resolverIP_t* resolver_ip_d5_2;
	uz_resolver_pl_interface_t* resolver_pl_interface_d5_2;
/* Project Wizard END: objects */
}object_pointers_t;

typedef struct _DS_Data_ {
	referenceAndSetValues rasv;
	actualValues av;
	object_pointers_t objects;
} DS_Data;

#endif

