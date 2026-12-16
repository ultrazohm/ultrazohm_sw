/******************************************************************************
* Copyright 2021 Eyke Liegmann, Sebastian Wendel, Philipp Löhdefink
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
*******************************************************************************/

#include "../main.h"
#include "../defines.h"
#include "../include/javascope.h"
#include "../include/project_wizard_visualization.h"
#include "../include/ipc_ARM.h"
#include "xil_cache.h"
#include "../include/uz_platform_state_machine.h"
#if UZ_PT1_REPLAY == 1U
#include "../uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pmsm_replay.h"
#endif

// maximum number of while loops in the polling function for the acknowledge flag
#define POLL_FOR_ACK_TIMEOUT_COUNT	1000
// define the size of the cache to flush
#define CACHE_FLUSH_SIZE_RPU_TO_APU sizeof(*rpu_to_apu_user_data)
#define CACHE_FLUSH_SIZE_APU_TO_RPU sizeof(*apu_to_rpu_user_data)
uint32_t cache_size_to_flush = 0U;
//Variables for JavaScope
static float zerovalue = 0.0;
static float *js_slowDataArray[JSSD_ENDMARKER];
float *js_ch_observable[JSO_ENDMARKER];
float *js_ch_selected[JS_CHANNELS];

static float lifecheck;
static float dut_Kp_iq_V_per_A;
static float displayed_dut_torque_Nm;
static float ISR_execution_time_us;
static float ISR_period_us;
static float System_UpTime_seconds;
static float System_UpTime_ms;
static float platform_state; // platform_state_t as float: 0 idle, 1 running, 2 control, 3 error

uint32_t pollErrorCnt = 0U;

uint32_t i_fetchDataLifeCheck=0;
uint32_t js_status_BareToRTOS=0;				// Contains (among other things?) the status of the four "UltraZohm LEDs" (cf. ipc_ARM.c):
												//  Bits 3-0: User (3), Error (2), Running (1) and Ready (0)
												//  This is probably it?
												// Is sent to APU (and PC) by means of javascope_data->status in JavaScope_update (below)

//Initialize the Interrupt structure
extern XIpiPsu IPI_instance;  	//Interrupt handler -> only instance one -> responsible for ALL interrupts of the IPI!


#if UZ_PT1_REPLAY == 1U
static void JavaScope_initialize_rl(void);

// Weight-upload feedback and the signals of the PMSM episode sequencer.
static void JavaScope_initialize_rl(void) {
	js_ch_observable[JSO_nn_update_active] = &uz_actor_pt1_update_status.active;
	js_ch_observable[JSO_nn_update_received] = &uz_actor_pt1_update_status.received;
	js_ch_observable[JSO_nn_update_error] = &uz_actor_pt1_update_status.error;
	js_ch_observable[JSO_nn_update_target] = &uz_actor_pt1_update_status.target;
	js_ch_observable[JSO_nn_update_expected] = &uz_actor_pt1_update_status.expected;
	js_ch_observable[JSO_pmsm_sample] = &uz_actor_pmsm_replay_signals.sample;
	js_ch_observable[JSO_pmsm_obs_0] = &uz_actor_pmsm_replay_signals.observation[0];
	js_ch_observable[JSO_pmsm_obs_1] = &uz_actor_pmsm_replay_signals.observation[1];
	js_ch_observable[JSO_pmsm_obs_2] = &uz_actor_pmsm_replay_signals.observation[2];
	js_ch_observable[JSO_pmsm_obs_3] = &uz_actor_pmsm_replay_signals.observation[3];
	js_ch_observable[JSO_pmsm_obs_4] = &uz_actor_pmsm_replay_signals.observation[4];
	js_ch_observable[JSO_pmsm_obs_5] = &uz_actor_pmsm_replay_signals.observation[5];
	js_ch_observable[JSO_pmsm_obs_6] = &uz_actor_pmsm_replay_signals.observation[6];
	js_ch_observable[JSO_pmsm_obs_7] = &uz_actor_pmsm_replay_signals.observation[7];
	js_ch_observable[JSO_pmsm_obs_8] = &uz_actor_pmsm_replay_signals.observation[8];
	js_ch_observable[JSO_pmsm_action_d] = &uz_actor_pmsm_replay_signals.action[0];
	js_ch_observable[JSO_pmsm_action_q] = &uz_actor_pmsm_replay_signals.action[1];
	js_ch_observable[JSO_pmsm_noise_sigma] = &uz_actor_pmsm_replay_signals.noise_sigma;
	/* Low 16 bits of the ISR counter (written in the ISR). */
	js_ch_observable[JSO_pmsm_isr] = &uz_actor_pt1_replay_signals.isr[0];
	js_ch_observable[JSO_pmsm_mode] = &uz_actor_pmsm_replay_signals.mode;
	js_ch_observable[JSO_pmsm_id_ref] = &uz_actor_pmsm_replay_signals.reference_A[0];
	js_ch_observable[JSO_pmsm_iq_ref] = &uz_actor_pmsm_replay_signals.reference_A[1];
	js_ch_observable[JSO_pmsm_id] = &uz_actor_pmsm_replay_signals.current_A[0];
	js_ch_observable[JSO_pmsm_iq] = &uz_actor_pmsm_replay_signals.current_A[1];
	js_ch_observable[JSO_pmsm_vd] = &uz_actor_pmsm_replay_signals.applied_voltage_V[0];
	js_ch_observable[JSO_pmsm_vq] = &uz_actor_pmsm_replay_signals.applied_voltage_V[1];
	js_ch_observable[JSO_pmsm_vd_cmd] = &uz_actor_pmsm_replay_signals.command_V[0];
	js_ch_observable[JSO_pmsm_vq_cmd] = &uz_actor_pmsm_replay_signals.command_V[1];
	js_ch_observable[JSO_pmsm_saturated] = &uz_actor_pmsm_replay_signals.saturated;
	js_ch_observable[JSO_pmsm_speed_rpm] = &uz_actor_pmsm_replay_signals.speed_rpm;
	js_ch_observable[JSO_pmsm_episode_step] = &uz_actor_pmsm_replay_signals.episode_step;
	js_ch_observable[JSO_pmsm_terminated] = &uz_actor_pmsm_replay_signals.terminated;
	js_ch_observable[JSO_pmsm_ia] = &uz_actor_pmsm_replay_signals.current_abc_A[0];
	js_ch_observable[JSO_pmsm_ib] = &uz_actor_pmsm_replay_signals.current_abc_A[1];
	js_ch_observable[JSO_pmsm_ic] = &uz_actor_pmsm_replay_signals.current_abc_A[2];
	js_ch_observable[JSO_pmsm_v_dc] = &uz_actor_pmsm_replay_signals.dc_voltage_V;
	js_ch_observable[JSO_pmsm_plant] = &uz_actor_pmsm_replay_signals.plant;
	js_ch_observable[JSO_pmsm_state] = &uz_actor_pmsm_replay_signals.state;
	js_ch_observable[JSO_pmsm_reject] = &uz_actor_pmsm_replay_signals.reject;
}
#endif

int JavaScope_initialize(DS_Data* data)
{
	int Status = 0;
	//Initialize all variables with zero
	for (int j=0; j<JSO_ENDMARKER; j++){
		js_ch_observable[j] = &zerovalue;
	}

	for(int j=0; j<JS_CHANNELS; j++){
		js_ch_selected[j] = &zerovalue;
	}

	for (int j=0; j<JSSD_ENDMARKER; j++){
		js_slowDataArray[j] = &zerovalue;
	}

	// Store every observable signal into the Pointer-Array.
	// With the JavaScope, signals can be displayed simultaneously
	// Changing between the observable signals is possible at runtime in the JavaScope.
	// the addresses in Global_Data do not change during runtime, this can be done in the init
	js_ch_observable[JSO_ISR_ExecTime_us] 		= &ISR_execution_time_us;
	js_ch_observable[JSO_lifecheck]   			= &lifecheck;
	js_ch_observable[JSO_ISR_Period_us]			= &ISR_period_us;
	js_ch_observable[JSO_platform_state]		= &platform_state;
#if UZ_PT1_REPLAY == 1U
	JavaScope_initialize_rl();
#endif
/* Project Wizard BEGIN: javascope_observable_pointers */
	js_ch_observable[JSO_ADC_A1_CH0] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch0;
	js_ch_observable[JSO_ADC_A1_CH1] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch1;
	js_ch_observable[JSO_ADC_A1_CH2] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch2;
	js_ch_observable[JSO_ADC_A1_CH3] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch3;
	js_ch_observable[JSO_ADC_A1_CH4] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch4;
	js_ch_observable[JSO_ADC_A1_CH5] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch5;
	js_ch_observable[JSO_ADC_A1_CH6] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch6;
	js_ch_observable[JSO_ADC_A1_CH7] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch7;
	js_ch_observable[JSO_SSI_D4_CH1_POS_MECH_ST] = &project_wizard_visualization_data.viz_ssi_encoder_d4_1_position_mech_si_single_turn;
	js_ch_observable[JSO_SSI_D4_CH1_POS_EL_ST] = &project_wizard_visualization_data.viz_ssi_encoder_d4_1_position_el_si_single_turn;
	js_ch_observable[JSO_RESOLVER_PL_D5_CH1_POS_MECH_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d5_1_position_mech_2pi;
	js_ch_observable[JSO_RESOLVER_PL_D5_CH1_POS_EL_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d5_1_position_el_2pi;
/* Project Wizard END: javascope_observable_pointers */
	js_ch_observable[JSO_id_ref_dut] = &data->av.dut_reference_currents_dq_A.d;
	js_ch_observable[JSO_iq_ref_dut] = &data->av.dut_reference_currents_dq_A.q;
	js_ch_observable[JSO_vd_ref_dut] = &data->av.dut_reference_voltages_dq_V.d;
	js_ch_observable[JSO_vq_ref_dut] = &data->av.dut_reference_voltages_dq_V.q;
	js_ch_observable[JSO_dut_theta_el_rad] = &data->av.dut_theta_el_rad;
	js_ch_observable[JSO_id_dut] = &data->av.dut_measured_currents_dq_A.d;
	js_ch_observable[JSO_dut_speed_rpm] = &data->av.dut_speed_rpm;
	js_ch_observable[JSO_iq_dut] = &data->av.dut_measured_currents_dq_A.q;
	js_ch_observable[JSO_torque_pmsm_cil] = &project_wizard_visualization_data.viz_torque_pmsm_cil;
	js_ch_observable[JSO_omega_mech_1_s_pmsm_cil] = &project_wizard_visualization_data.viz_omega_mech_1_s_cil;
	js_ch_observable[JSO_dut_violation] = &data->av.dut_violation_code;
	js_ch_observable[JSO_dut_i_a_A] = &data->av.dut_measurements.i_abc_in_A.a;
	js_ch_observable[JSO_dut_i_b_A] = &data->av.dut_measurements.i_abc_in_A.b;
	js_ch_observable[JSO_dut_i_c_A] = &data->av.dut_measurements.i_abc_in_A.c;
	js_ch_observable[JSO_dut_v_a_V] = &data->av.dut_measurements.v_abc_in_V.a;
	js_ch_observable[JSO_dut_v_b_V] = &data->av.dut_measurements.v_abc_in_V.b;
	js_ch_observable[JSO_dut_v_c_V] = &data->av.dut_measurements.v_abc_in_V.c;
	js_ch_observable[JSO_dut_v_dc_V] = &data->av.dut_measurements.v_dc_in_V;
	js_ch_observable[JSO_torque_dut] = &data->av.dut_shaft_torque_Nm;
	js_ch_observable[JSO_dut_i_dc_A] = &data->av.dut_measurements.i_dc_in_A;
	js_ch_observable[JSO_dut_omega_mech_rad_per_sec] = &data->av.dut_measurements.omega_mech_rad_per_sec;
	js_ch_observable[JSO_dut_theta_mech_rad] = &data->av.dut_measurements.theta_mech;

	js_ch_observable[JSO_dut_backend] = &data->av.dut_backend_code;
	js_ch_observable[JSO_deskbench_inputs_ready] = &data->av.deskbench_inputs_ready_code;

	js_ch_observable[JSO_i_a_A_pm] = &data->av.prime_mover_measurements.i_abc_in_A.a;
	js_ch_observable[JSO_i_b_A_pm] = &data->av.prime_mover_measurements.i_abc_in_A.b;
	js_ch_observable[JSO_i_c_A_pm] = &data->av.prime_mover_measurements.i_abc_in_A.c;
	js_ch_observable[JSO_id_pm] = &data->av.prime_mover_actual.i_dq_in_A.d;
	js_ch_observable[JSO_id_ref_pm] = &data->av.prime_mover_ref_i_dq_in_A.d;
	js_ch_observable[JSO_vd_pm] = &data->av.prime_mover_actual.v_dq_in_V.d;
	js_ch_observable[JSO_vd_ref_pm] = &data->av.prime_mover_ref_v_dq_in_V.d;
	js_ch_observable[JSO_iq_pm] = &data->av.prime_mover_actual.i_dq_in_A.q;
	js_ch_observable[JSO_iq_ref_pm] = &data->av.prime_mover_ref_i_dq_in_A.q;
	js_ch_observable[JSO_vq_pm] = &data->av.prime_mover_actual.v_dq_in_V.q;
	js_ch_observable[JSO_vq_ref_pm] = &data->av.prime_mover_ref_v_dq_in_V.q;
	js_ch_observable[JSO_speed_rpm_pm] = &data->av.prime_mover_actual.speed_in_rpm;
	js_ch_observable[JSO_theta_mech_rad_pm] = &data->av.prime_mover_measurements.theta_mech;
	js_ch_observable[JSO_theta_el_rad_pm] = &data->av.prime_mover_actual.theta_el;

    experiment_scope_t *experiment = experiment_manager_get_scope();
    js_ch_observable[JSO_experiment_active] = &experiment->experiment_active;
    js_ch_observable[JSO_experiment_status] = &experiment->experiment_status;
    js_ch_observable[JSO_experiment_id] = &experiment->experiment_id;
    js_ch_observable[JSO_iq_step_state] = &experiment->iq_step_state;
    js_ch_observable[JSO_iq_step_measurement_id] = &experiment->iq_step_measurement_id;
    js_ch_observable[JSO_iq_step_kp_active] = &experiment->iq_step_kp_active;
    js_ch_observable[JSO_iq_step_reference] = &experiment->iq_step_reference;
    js_ch_observable[JSO_experiment_sample] = &experiment->experiment_sample;
    js_ch_observable[JSO_iq_sweep_state] = &experiment->iq_sweep_state;
    js_ch_observable[JSO_iq_sweep_frequency_id] = &experiment->iq_sweep_frequency_id;
    js_ch_observable[JSO_iq_sweep_frequency_hz] = &experiment->iq_sweep_frequency_hz;
    js_ch_observable[JSO_iq_sweep_reference] = &experiment->iq_sweep_reference;
    js_ch_observable[JSO_iq_sweep_phase_rad] = &experiment->iq_sweep_phase_rad;
    js_ch_observable[JSO_iq_sweep_measurement_active] = &experiment->iq_sweep_measurement_active;


	// Store slow / not-time-critical signals into the SlowData-Array.
	// Will be transferred one after another
	// The array may grow arbitrarily long, the refresh rate of the individual values decreases.
	// Only float is allowed!
	js_slowDataArray[JSSD_FLOAT_SecondsSinceSystemStart]= &System_UpTime_seconds;
	js_slowDataArray[JSSD_FLOAT_ISR_ExecTime_us] 		= &ISR_execution_time_us;
	js_slowDataArray[JSSD_FLOAT_ISR_Period_us] 			= &ISR_period_us;
	js_slowDataArray[JSSD_FLOAT_Milliseconds]			= &System_UpTime_ms;
/* Project Wizard BEGIN: javascope_slowdata_pointers */
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_CHIP_TEMP_H1] = &project_wizard_visualization_data.viz_inverter_adapter_d1_chip_temp_h1;
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_CHIP_TEMP_L1] = &project_wizard_visualization_data.viz_inverter_adapter_d1_chip_temp_l1;
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_CHIP_TEMP_H2] = &project_wizard_visualization_data.viz_inverter_adapter_d1_chip_temp_h2;
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_CHIP_TEMP_L2] = &project_wizard_visualization_data.viz_inverter_adapter_d1_chip_temp_l2;
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_CHIP_TEMP_H3] = &project_wizard_visualization_data.viz_inverter_adapter_d1_chip_temp_h3;
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_CHIP_TEMP_L3] = &project_wizard_visualization_data.viz_inverter_adapter_d1_chip_temp_l3;
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_OC] = &project_wizard_visualization_data.viz_inverter_adapter_d1_oc;
	js_slowDataArray[JSSD_FLOAT_INVERTER_ADAPTER_D1_FAULT] = &project_wizard_visualization_data.viz_inverter_adapter_d1_fault;
/* Project Wizard END: javascope_slowdata_pointers */
	js_slowDataArray[JSSD_FLOAT_chip_temp_h1_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_chip_temp_h1;
	js_slowDataArray[JSSD_FLOAT_chip_temp_l1_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_chip_temp_l1;
	js_slowDataArray[JSSD_FLOAT_chip_temp_h2_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_chip_temp_h2;
	js_slowDataArray[JSSD_FLOAT_chip_temp_l2_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_chip_temp_l2;
	js_slowDataArray[JSSD_FLOAT_chip_temp_h3_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_chip_temp_h3;
	js_slowDataArray[JSSD_FLOAT_chip_temp_l3_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_chip_temp_l3;
	js_slowDataArray[JSSD_FLOAT_oc_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_oc;
	js_slowDataArray[JSSD_FLOAT_fault_pm] = &project_wizard_visualization_data.viz_inverter_adapter_d2_fault;
    js_slowDataArray[JSSD_FLOAT_speed_dut] = &data->av.dut_speed_rpm;
    js_slowDataArray[JSSD_FLOAT_id_dut] = &data->av.dut_measured_currents_dq_A.d;
    js_slowDataArray[JSSD_FLOAT_iq_dut] = &data->av.dut_measured_currents_dq_A.q;
    js_slowDataArray[JSSD_FLOAT_torque_dut] = &displayed_dut_torque_Nm;
    js_slowDataArray[JSSD_FLOAT_Kp_iq_dut] = &dut_Kp_iq_V_per_A;
	js_slowDataArray[JSSD_FLOAT_dut_violation] = &data->av.dut_violation_code;
	js_slowDataArray[JSSD_FLOAT_dut_backend] = &data->av.dut_backend_code;
	js_slowDataArray[JSSD_FLOAT_deskbench_inputs_ready] = &data->av.deskbench_inputs_ready_code;

	return Status;
}


void JavaScope_update(DS_Data* data){

	// create pointer of type struct javascope_data_t named javascope_data located at MEM_SHARED_START_OCM_BANK_3_JAVASCOPE
	struct javascope_data_t volatile * const javascope_data = (struct javascope_data_t*)MEM_SHARED_START_OCM_BANK_3_JAVASCOPE;
	struct APU_to_RPU_t Received_Data_from_A53 = {0};
	// create pointers to user data variables located in OCM Bank 1 and 2
	struct RPU_to_APU_user_data_t volatile * const rpu_to_apu_user_data = (struct RPU_to_APU_user_data_t*)MEM_SHARED_START_OCM_BANK_1_RPU_TO_APU;
	struct APU_to_RPU_user_data_t volatile * const apu_to_rpu_user_data = (struct APU_to_RPU_user_data_t*)MEM_SHARED_START_OCM_BANK_2_APU_TO_RPU;
	static int js_cnt_slowData=0;
	int status = XST_SUCCESS;

#if (USE_A53_AS_ACCELERATOR_FOR_R5_ISR == TRUE)
	// write data to a53 in shared memory and flush cache
	rpu_to_apu_user_data->slowDataCounter = js_cnt_slowData; //just an example
	// add further data...

	Xil_DCacheFlushRange(MEM_SHARED_START_OCM_BANK_1_RPU_TO_APU, CACHE_FLUSH_SIZE_RPU_TO_APU);
#endif

	// Refresh variables since the init function sets the javascope to point to a address, but the variables are never refreshed
	lifecheck 				= uz_SystemTime_GetInterruptCounter() % 1000;
	ISR_execution_time_us	= uz_SystemTime_GetIsrExectionTimeInUs();
	ISR_period_us			= uz_SystemTime_GetIsrPeriodInUs();
	System_UpTime_seconds   = uz_SystemTime_GetUptimeInSec();
	System_UpTime_ms		= uz_SystemTime_GetUptimeInMs();
    dut_Kp_iq_V_per_A = dut_get_Kp_iq();
    displayed_dut_torque_Nm = (data->av.dut_backend == DUT_BACKEND_CIL)
        ? data->av.pmsm_cil_outputs.torque_Nm
        : data->av.dut_shaft_torque_Nm;
	data->av.dut_violation_code = (float)data->av.dut_violation;
	data->av.dut_backend_code = (float)data->av.dut_backend;
	data->av.deskbench_inputs_ready_code = data->av.deskbench_inputs_ready ? 1.0f : 0.0f;

    js_status_BareToRTOS &= ~((1U << 6) | (1U << 7));
    if (experiment_manager_is_running()) {
        unsigned bit = experiment_manager_get_scope()->experiment_id == (float)EXPERIMENT_IQ_SWEEP ? 7U : 6U;
        js_status_BareToRTOS |= (1U << bit);
    }

    // ACT indicators represent the backend actually applied by deskbench_step.
    js_status_BareToRTOS &= ~((1U << 4) | (1U << 5) | (1U << 8) |
                             (1U << 9) | (1U << 10) | (1U << 11) | (1U << 13));
    if (data->av.dut_backend == DUT_BACKEND_CIL)
        js_status_BareToRTOS |= (1U << 4);
    else if (data->av.dut_backend == DUT_BACKEND_DESKBENCH)
        js_status_BareToRTOS |= (1U << 5);
    else if (data->av.dut_backend == DUT_BACKEND_DUTY_CYCLE)
    {
        js_status_BareToRTOS |= (1U << 8);
        if (data->av.prime_mover_duty_active)
        {
            switch (data->rasv.prime_mover_duty_phase)
            {
            case PRIME_MOVER_DUTY_A: js_status_BareToRTOS |= (1U << 9); break;
            case PRIME_MOVER_DUTY_B: js_status_BareToRTOS |= (1U << 10); break;
            case PRIME_MOVER_DUTY_C: js_status_BareToRTOS |= (1U << 11); break;
            default: break;
            }
        }
    }
    // Bit 13: feedback of send field 7 for the host training (pmsm_bench.py).
    if (data->av.rl_prime_mover_active)
        js_status_BareToRTOS |= (1U << 13);
	platform_state			= (float)ultrazohm_state_machine_get_state();

	// write data to shared memory
	for(int j=0; j<JS_CHANNELS; j++){
		javascope_data->scope_ch[j] = *js_ch_selected[j];
	}
	javascope_data->slowDataID 		= js_cnt_slowData;
	javascope_data->slowDataContent = *js_slowDataArray[js_cnt_slowData];
	javascope_data->status 			= js_status_BareToRTOS;

	// flush data cache of shared memory region to make sure shared memory is updated
	Xil_DCacheFlushRange(MEM_SHARED_START_OCM_BANK_3_JAVASCOPE, JAVASCOPE_DATA_SIZE);

	//Send an interrupt to APU
	status = XIpiPsu_TriggerIpi(&IPI_instance,XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK);
	if(status != (u32)XST_SUCCESS) {
		xil_printf("RPU: IPI Trigger failed\r\n");
	}

#if (USE_A53_AS_ACCELERATOR_FOR_R5_ISR == TRUE)
	//Poll Acknowledgment of IPI
	status = XIpiPsu_PollForAck(&IPI_instance, XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK, POLL_FOR_ACK_TIMEOUT_COUNT);
	if(status != (u32)XST_SUCCESS) {
		pollErrorCnt++;
	}
#endif

	u32 ControlData_length = sizeof(Received_Data_from_A53)/sizeof(float); // XIpiPsu_WriteMessage expects number of 32bit values as message length

	//Afterwards the acknowledge a message from the APU can be read/checked, if a53 is enabled for external calculations of the r5 we wait for the acknowledge flag,
	//if not, we don't do it in order to guarantee that the control-ISR never waits and always runs! -> This is due to the Polling of the acknowledge flag.
	status = XIpiPsu_ReadMessage(&IPI_instance, XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK, (u32*)(&Received_Data_from_A53), ControlData_length, XIPIPSU_BUF_TYPE_RESP);

	if(status != (u32)XST_SUCCESS) {
		xil_printf("RPU: IPI reading from A53 failed\r\n");
	}

	js_cnt_slowData++;
	if (js_cnt_slowData >= JSSD_ENDMARKER){
		js_cnt_slowData = 0;
	}

	i_fetchDataLifeCheck++; //LiveCheck
	if(i_fetchDataLifeCheck > 10000){
		i_fetchDataLifeCheck =0;
	}

#if (USE_A53_AS_ACCELERATOR_FOR_R5_ISR == TRUE)
	//invalidate cache and read data from a53 shared memory
	Xil_DCacheInvalidateRange(MEM_SHARED_START_OCM_BANK_2_APU_TO_RPU, CACHE_FLUSH_SIZE_APU_TO_RPU);
	// get data from apu_to_rpu_user_data struct and use it
	 data->av.slowDataCounter = apu_to_rpu_user_data->slowDataCounter; //just an example
#endif

	ipc_Control_func(Received_Data_from_A53.id, Received_Data_from_A53.value, data);

}
