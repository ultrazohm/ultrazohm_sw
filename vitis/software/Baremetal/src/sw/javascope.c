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
static float ISR_execution_time_us;
static float ISR_period_us;
static float System_UpTime_seconds;
static float System_UpTime_ms;

uint32_t pollErrorCnt = 0U;

uint32_t i_fetchDataLifeCheck=0;
uint32_t js_status_BareToRTOS=0;				// Contains (among other things?) the status of the four "UltraZohm LEDs" (cf. ipc_ARM.c):
												//  Bits 3-0: User (3), Error (2), Running (1) and Ready (0)
												//  This is probably it?
												// Is sent to APU (and PC) by means of javascope_data->status in JavaScope_update (below)

//Initialize the Interrupt structure
extern XIpiPsu IPI_instance;  	//Interrupt handler -> only instance one -> responsible for ALL interrupts of the IPI!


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
/* Project Wizard BEGIN: javascope_observable_pointers */
	js_ch_observable[JSO_ADC_A1_CH0] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch0;
	js_ch_observable[JSO_ADC_A1_CH1] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch1;
	js_ch_observable[JSO_ADC_A1_CH2] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch2;
	js_ch_observable[JSO_ADC_A1_CH3] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch3;
	js_ch_observable[JSO_ADC_A1_CH4] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch4;
	js_ch_observable[JSO_ADC_A1_CH5] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch5;
	js_ch_observable[JSO_ADC_A1_CH6] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch6;
	js_ch_observable[JSO_ADC_A1_CH7] = &project_wizard_visualization_data.viz_adc_ltc2311_a1_ch7;
	js_ch_observable[JSO_ADC_A2_CH0] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch0;
	js_ch_observable[JSO_ADC_A2_CH1] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch1;
	js_ch_observable[JSO_ADC_A2_CH2] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch2;
	js_ch_observable[JSO_ADC_A2_CH3] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch3;
	js_ch_observable[JSO_ADC_A2_CH4] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch4;
	js_ch_observable[JSO_ADC_A2_CH5] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch5;
	js_ch_observable[JSO_ADC_A2_CH6] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch6;
	js_ch_observable[JSO_ADC_A2_CH7] = &project_wizard_visualization_data.viz_adc_ltc2311_a2_ch7;
	js_ch_observable[JSO_ADC_A3_CH0] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch0;
	js_ch_observable[JSO_ADC_A3_CH1] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch1;
	js_ch_observable[JSO_ADC_A3_CH2] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch2;
	js_ch_observable[JSO_ADC_A3_CH3] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch3;
	js_ch_observable[JSO_ADC_A3_CH4] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch4;
	js_ch_observable[JSO_ADC_A3_CH5] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch5;
	js_ch_observable[JSO_ADC_A3_CH6] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch6;
	js_ch_observable[JSO_ADC_A3_CH7] = &project_wizard_visualization_data.viz_adc_ltc2311_a3_ch7;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH1_POS_MECH_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_1_position_mech_2pi;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH1_POS_EL_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_1_position_el_2pi;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH1_OMEGA_MECH_RAD_S] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_1_omega_mech_rad_s;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH1_N_MECH_RPM] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_1_n_mech_rpm;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH1_OMEGA_EL_RAD_S] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_1_omega_el_rad_s;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH1_REVOLUTION_COUNTER] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_1_revolution_counter;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH2_POS_MECH_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_2_position_mech_2pi;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH2_POS_EL_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_2_position_el_2pi;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH2_OMEGA_MECH_RAD_S] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_2_omega_mech_rad_s;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH2_N_MECH_RPM] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_2_n_mech_rpm;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH2_OMEGA_EL_RAD_S] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_2_omega_el_rad_s;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH2_REVOLUTION_COUNTER] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_2_revolution_counter;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH3_POS_MECH_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_3_position_mech_2pi;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH3_POS_EL_2PI] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_3_position_el_2pi;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH3_OMEGA_MECH_RAD_S] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_3_omega_mech_rad_s;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH3_N_MECH_RPM] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_3_n_mech_rpm;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH3_OMEGA_EL_RAD_S] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_3_omega_el_rad_s;
	js_ch_observable[JSO_RESOLVER_PL_D4_CH3_REVOLUTION_COUNTER] = &project_wizard_visualization_data.viz_resolver_pl_interface_d4_3_revolution_counter;
/* Project Wizard END: javascope_observable_pointers */
	js_ch_observable[JSO_DQN_PT1_EVAL_PROFILE_EPISODE] = &data->av.dqn_pt1_eval_profile_episode;
	js_ch_observable[JSO_DESKBENCH_DUT_I_A_A] = &data->av.deskbench_dut_i_a_A;
	js_ch_observable[JSO_DESKBENCH_DUT_I_B_A] = &data->av.deskbench_dut_i_b_A;
	js_ch_observable[JSO_DESKBENCH_DUT_I_C_A] = &data->av.deskbench_dut_i_c_A;
	js_ch_observable[JSO_DESKBENCH_DUT_I_D_A] = &data->av.deskbench_dut_i_d_A;
	js_ch_observable[JSO_DESKBENCH_DUT_I_Q_A] = &data->av.deskbench_dut_i_q_A;
	js_ch_observable[JSO_DESKBENCH_DUT_V_DC_V] = &data->av.deskbench_dut_v_dc_V;
	js_ch_observable[JSO_DESKBENCH_DUT_V_D_V] = &data->av.deskbench_dut_v_d_V;
	js_ch_observable[JSO_DESKBENCH_DUT_V_Q_V] = &data->av.deskbench_dut_v_q_V;
	js_ch_observable[JSO_DESKBENCH_DUT_SPEED_RPM] = &data->av.deskbench_dut_speed_rpm;
	js_ch_observable[JSO_DESKBENCH_DUT_THETA_EL_RAD] = &data->av.deskbench_dut_theta_el_rad;
	js_ch_observable[JSO_DESKBENCH_DUT_MEAN_TEMP_DEGC] = &data->av.deskbench_dut_mean_temp_degC;
	js_ch_observable[JSO_DESKBENCH_DUT_PMSM_MODEL_I_D_A] = &data->av.deskbench_dut_pmsm_model_i_d_A;
	js_ch_observable[JSO_DESKBENCH_DUT_PMSM_MODEL_I_Q_A] = &data->av.deskbench_dut_pmsm_model_i_q_A;
	js_ch_observable[JSO_DESKBENCH_DUT_PMSM_MODEL_TORQUE_NM] = &data->av.deskbench_dut_pmsm_model_torque_Nm;
	js_ch_observable[JSO_DESKBENCH_DUT_PMSM_MODEL_OMEGA_MECH_RAD_S] = &data->av.deskbench_dut_pmsm_model_omega_mech_rad_s;
	js_ch_observable[JSO_DESKBENCH_DUT_I_D_REF_A] = &data->rasv.deskbench_dut_i_dq_ref_A.d;
	js_ch_observable[JSO_DESKBENCH_DUT_I_Q_REF_A] = &data->rasv.deskbench_dut_i_dq_ref_A.q;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_I_A_A] = &data->av.deskbench_prime_mover_i_a_A;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_I_B_A] = &data->av.deskbench_prime_mover_i_b_A;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_I_C_A] = &data->av.deskbench_prime_mover_i_c_A;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_I_D_A] = &data->av.deskbench_prime_mover_i_d_A;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_I_Q_A] = &data->av.deskbench_prime_mover_i_q_A;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_V_DC_V] = &data->av.deskbench_prime_mover_v_dc_V;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_V_D_V] = &data->av.deskbench_prime_mover_v_d_V;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_V_Q_V] = &data->av.deskbench_prime_mover_v_q_V;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_SPEED_RPM] = &data->av.deskbench_prime_mover_speed_rpm;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_THETA_EL_RAD] = &data->av.deskbench_prime_mover_theta_el_rad;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_MEAN_TEMP_DEGC] = &data->av.deskbench_prime_mover_mean_temp_degC;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_N_REF_RPM] = &data->rasv.deskbench_prime_mover_n_ref_rpm;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_N_REF_RPM_FILTERED] = &data->rasv.deskbench_prime_mover_n_ref_rpm_filtered;
	js_ch_observable[JSO_DESKBENCH_PRIME_MOVER_M_REF_NM] = &data->rasv.deskbench_prime_mover_M_ref_Nm;
	js_ch_observable[JSO_D3_INPUT_LOOPBACK_UINT32] = &data->av.d3_input_loopback_uint32;

	js_ch_observable[JSO_DQN_PT1_JAVASCOPE_SETPOINT] = &data->av.dqn_pt1_javascope_setpoint;

	js_ch_observable[JSO_RL_DONE_FLAG] = &data->av.RL_done_flag;
	js_ch_observable[JSO_RL_OBS0_PT1STATE] = &data->av.RL_obs0_PT1state;
	js_ch_observable[JSO_RL_OBS1_PT1REF] = &data->av.RL_obs1_PT1ref;
	js_ch_observable[JSO_RL_ACT0_PT1INPUT] = &data->av.RL_act0_PT1input;
	js_ch_observable[JSO_RL_REWARD] = &data->av.RL_reward;

	js_ch_observable[JSO_RL_PMSM_OBS0_I_D] = &data->av.RL_obs[0];
	js_ch_observable[JSO_RL_PMSM_OBS1_I_Q] = &data->av.RL_obs[1];
	js_ch_observable[JSO_RL_PMSM_OBS2_I_S] = &data->av.RL_obs[2];
	js_ch_observable[JSO_RL_PMSM_OBS3_U_D_PREV] = &data->av.RL_obs[3];
	js_ch_observable[JSO_RL_PMSM_OBS4_U_Q_PREV] = &data->av.RL_obs[4];
	js_ch_observable[JSO_RL_PMSM_OBS5_OMEGA] = &data->av.RL_obs[5];
	js_ch_observable[JSO_RL_PMSM_OBS6_U_DC] = &data->av.RL_obs[6];
	js_ch_observable[JSO_RL_PMSM_OBS7_I_D_REF] = &data->av.RL_obs[7];
	js_ch_observable[JSO_RL_PMSM_OBS8_I_Q_REF] = &data->av.RL_obs[8];
	js_ch_observable[JSO_RL_PMSM_ACT0_U_D] = &data->av.RL_act[0];
	js_ch_observable[JSO_RL_PMSM_ACT1_U_Q] = &data->av.RL_act[1];

	js_ch_observable[JSO_RL_ACTIVATE_LEARNING] = &data->rasv.RL_activate_learning;
	js_ch_observable[JSO_RL_TRAINING_COMPLETION] = &data->rasv.RL_training_completion;
	js_ch_observable[JSO_RL_LAYER_IDX] = &data->rasv.RL_layer_idx;
	js_ch_observable[JSO_RL_PARAM_IDX] = &data->rasv.RL_param_idx;
	js_ch_observable[JSO_RL_PARAM_VALUE] = &data->rasv.RL_param_value;
	js_ch_observable[JSO_RL_ALLOW_UPDATE] = &data->rasv.RL_allow_update;

	// Store slow / not-time-critical signals into the SlowData-Array.
	// Will be transferred one after another
	// The array may grow arbitrarily long, the refresh rate of the individual values decreases.
	// Only float is allowed!
	js_slowDataArray[JSSD_FLOAT_SecondsSinceSystemStart]= &System_UpTime_seconds;
	js_slowDataArray[JSSD_FLOAT_ISR_ExecTime_us] 		= &ISR_execution_time_us;
	js_slowDataArray[JSSD_FLOAT_ISR_Period_us] 			= &ISR_period_us;
	js_slowDataArray[JSSD_FLOAT_Milliseconds]			= &System_UpTime_ms;
/* Project Wizard BEGIN: javascope_slowdata_pointers */
/* Project Wizard END: javascope_slowdata_pointers */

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

	if (data->av.dqn_pt1_eval_profile_episode > 0.0f) {
		js_status_BareToRTOS |= (1U << 4);
	} else {
		js_status_BareToRTOS &= ~(1U << 4);
	}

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
