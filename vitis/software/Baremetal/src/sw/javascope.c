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
#include "../include/ipc_ARM.h"
#include "xil_cache.h"
#if UZ_PT1_REPLAY == 1U
#include "../uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pmsm_replay.h"
#endif

// maximum number of while loops in the polling function for the acknowledge flag
#define POLL_FOR_ACK_TIMEOUT_COUNT 1000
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

uint32_t i_fetchDataLifeCheck = 0;
uint32_t js_status_BareToRTOS = 0; // Contains (among other things?) the status of the four "UltraZohm LEDs" (cf. ipc_ARM.c):
                                   //  Bits 3-0: User (3), Error (2), Running (1) and Ready (0)
                                   //  This is probably it?
                                   // Is sent to APU (and PC) by means of javascope_data->status in JavaScope_update (below)

//Initialize the Interrupt structure
extern XIpiPsu IPI_instance; //Interrupt handler -> only instance one -> responsible for ALL interrupts of the IPI!

#if UZ_PT1_REPLAY == 1U
static void JavaScope_initialize_pt1(void);

static void JavaScope_initialize_pt1(void) {
	js_ch_observable[JSO_pt1_actor] = &uz_actor_pt1_replay_signals.actor;
	js_ch_observable[JSO_pt1_time] = &uz_actor_pt1_replay_signals.time;
	js_ch_observable[JSO_pt1_episode] = &uz_actor_pt1_replay_signals.episode;
	js_ch_observable[JSO_pt1_episode_k] = &uz_actor_pt1_replay_signals.episode_k;
	js_ch_observable[JSO_pt1_y] = &uz_actor_pt1_replay_signals.y;
	js_ch_observable[JSO_pt1_reference] = &uz_actor_pt1_replay_signals.reference;
	js_ch_observable[JSO_pt1_error] = &uz_actor_pt1_replay_signals.error;
	js_ch_observable[JSO_pt1_action_value] = &uz_actor_pt1_replay_signals.action_value;
	js_ch_observable[JSO_pt1_reward] = &uz_actor_pt1_replay_signals.reward;
	js_ch_observable[JSO_pt1_action_index] = &uz_actor_pt1_replay_signals.action_index;
	js_ch_observable[JSO_pt1_q_action_minus_1] = &uz_actor_pt1_replay_signals.q_values[0];
	js_ch_observable[JSO_pt1_q_action_0] = &uz_actor_pt1_replay_signals.q_values[1];
	js_ch_observable[JSO_pt1_q_action_plus_1] = &uz_actor_pt1_replay_signals.q_values[2];
#if UZ_PT1_TRAINING == 1U
	js_ch_observable[JSO_pt1_next_y] = &uz_actor_pt1_replay_signals.next_y;
	js_ch_observable[JSO_pt1_epsilon] = &uz_actor_pt1_replay_signals.epsilon;
	js_ch_observable[JSO_pt1_isr_0] = &uz_actor_pt1_replay_signals.isr[0];
	js_ch_observable[JSO_pt1_isr_1] = &uz_actor_pt1_replay_signals.isr[1];
	js_ch_observable[JSO_pt1_isr_2] = &uz_actor_pt1_replay_signals.isr[2];
	js_ch_observable[JSO_pt1_isr_3] = &uz_actor_pt1_replay_signals.isr[3];
	js_ch_observable[JSO_pt1_noise_sigma] = &uz_actor_pt1_replay_signals.noise_sigma;
	js_ch_observable[JSO_pmsm_noise_sigma] = &uz_actor_pmsm_replay_signals.noise_sigma;
	/* Low 16 bits of the ISR counter, shared with the PT1 telemetry. */
	js_ch_observable[JSO_pmsm_isr] = &uz_actor_pt1_replay_signals.isr[0];
#endif
	js_ch_observable[JSO_pt1_done] = &uz_actor_pt1_replay_signals.done;
	js_ch_observable[JSO_nn_update_active] = &uz_actor_pt1_update_status.active;
	js_ch_observable[JSO_nn_update_received] = &uz_actor_pt1_update_status.received;
	js_ch_observable[JSO_nn_update_error] = &uz_actor_pt1_update_status.error;
	js_ch_observable[JSO_nn_update_target] = &uz_actor_pt1_update_status.target;
	js_ch_observable[JSO_nn_update_expected] = &uz_actor_pt1_update_status.expected;
	js_ch_observable[JSO_pmsm_sample] = &uz_actor_pmsm_replay_signals.sample;
	js_ch_observable[JSO_pmsm_action_d] = &uz_actor_pmsm_replay_signals.action[0];
	js_ch_observable[JSO_pmsm_action_q] = &uz_actor_pmsm_replay_signals.action[1];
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
	js_ch_observable[JSO_pmsm_obs_0] = &uz_actor_pmsm_replay_signals.observation[0];
	js_ch_observable[JSO_pmsm_obs_1] = &uz_actor_pmsm_replay_signals.observation[1];
	js_ch_observable[JSO_pmsm_obs_2] = &uz_actor_pmsm_replay_signals.observation[2];
	js_ch_observable[JSO_pmsm_obs_3] = &uz_actor_pmsm_replay_signals.observation[3];
	js_ch_observable[JSO_pmsm_obs_4] = &uz_actor_pmsm_replay_signals.observation[4];
	js_ch_observable[JSO_pmsm_obs_5] = &uz_actor_pmsm_replay_signals.observation[5];
	js_ch_observable[JSO_pmsm_obs_6] = &uz_actor_pmsm_replay_signals.observation[6];
	js_ch_observable[JSO_pmsm_obs_7] = &uz_actor_pmsm_replay_signals.observation[7];
	js_ch_observable[JSO_pmsm_obs_8] = &uz_actor_pmsm_replay_signals.observation[8];
}
#endif

int JavaScope_initialize(DS_Data *data) {
	int Status = 0;
	//Initialize all variables with zero
	for (int j = 0; j < JSO_ENDMARKER; j++) {
		js_ch_observable[j] = &zerovalue;
	}

	for (int j = 0; j < JS_CHANNELS; j++) {
		js_ch_selected[j] = &zerovalue;
	}

	for (int j = 0; j < JSSD_ENDMARKER; j++) {
		js_slowDataArray[j] = &zerovalue;
	}

	// Store every observable signal into the Pointer-Array.
	// With the JavaScope, signals can be displayed simultaneously
	// Changing between the observable signals is possible at runtime in the JavaScope.
	// the addresses in Global_Data do not change during runtime, this can be done in the init
	js_ch_observable[JSO_Speed_rpm] = &data->av.mechanicalRotorSpeed;
	js_ch_observable[JSO_el_Speed_rpm] = &data->av.electricalRotorSpeed;
	js_ch_observable[JSO_ia] = &data->av.I_U;
	js_ch_observable[JSO_ib] = &data->av.I_V;
	js_ch_observable[JSO_ic] = &data->av.I_W;
	js_ch_observable[JSO_ua] = &data->av.U_U;
	js_ch_observable[JSO_ub] = &data->av.U_V;
	js_ch_observable[JSO_uc] = &data->av.U_W;
	js_ch_observable[JSO_iq] = &data->av.I_q;
	js_ch_observable[JSO_id] = &data->av.I_d;
	js_ch_observable[JSO_Theta_el] = &data->av.theta_elec;
	js_ch_observable[JSO_theta_mech] = &data->av.theta_mech;
	js_ch_observable[JSO_ud] = &data->av.U_d;
	js_ch_observable[JSO_uq] = &data->av.U_q;
	js_ch_observable[JSO_ISR_ExecTime_us] = &ISR_execution_time_us;
	js_ch_observable[JSO_lifecheck] = &lifecheck;
	js_ch_observable[JSO_ISR_Period_us] = &ISR_period_us;
#if UZ_PT1_REPLAY == 1U
	JavaScope_initialize_pt1();
#endif

	// Store slow / not-time-critical signals into the SlowData-Array.
	// Will be transferred one after another
	// The array may grow arbitrarily long, the refresh rate of the individual values decreases.
	// Only float is allowed!
	js_slowDataArray[JSSD_FLOAT_u_d] = &(data->av.U_d);
	js_slowDataArray[JSSD_FLOAT_u_q] = &(data->av.U_q);
	js_slowDataArray[JSSD_FLOAT_i_d] = &(data->av.I_d);
	js_slowDataArray[JSSD_FLOAT_i_q] = &(data->av.I_q);
	js_slowDataArray[JSSD_FLOAT_speed] = &(data->av.mechanicalRotorSpeed);
	js_slowDataArray[JSSD_FLOAT_torque] = &(data->av.mechanicalTorqueObserved);
	js_slowDataArray[JSSD_FLOAT_SecondsSinceSystemStart] = &System_UpTime_seconds;
	js_slowDataArray[JSSD_FLOAT_ISR_ExecTime_us] = &ISR_execution_time_us;
	js_slowDataArray[JSSD_FLOAT_ISR_Period_us] = &ISR_period_us;
	js_slowDataArray[JSSD_FLOAT_Milliseconds] = &System_UpTime_ms;

	return Status;
}

void JavaScope_update(DS_Data *data) {

	// create pointer of type struct javascope_data_t named javascope_data located at MEM_SHARED_START_OCM_BANK_3_JAVASCOPE
	struct javascope_data_t volatile *const javascope_data = (struct javascope_data_t *)MEM_SHARED_START_OCM_BANK_3_JAVASCOPE;
	struct APU_to_RPU_t Received_Data_from_A53 = {0};
	// create pointers to user data variables located in OCM Bank 1 and 2
	struct RPU_to_APU_user_data_t volatile *const rpu_to_apu_user_data = (struct RPU_to_APU_user_data_t *)MEM_SHARED_START_OCM_BANK_1_RPU_TO_APU;
	struct APU_to_RPU_user_data_t volatile *const apu_to_rpu_user_data = (struct APU_to_RPU_user_data_t *)MEM_SHARED_START_OCM_BANK_2_APU_TO_RPU;
	static int js_cnt_slowData = 0;
	int status = XST_SUCCESS;

#if (USE_A53_AS_ACCELERATOR_FOR_R5_ISR == TRUE)
	// write data to a53 in shared memory and flush cache
	rpu_to_apu_user_data->slowDataCounter = js_cnt_slowData; //just an example
	// add further data...

	Xil_DCacheFlushRange(MEM_SHARED_START_OCM_BANK_1_RPU_TO_APU, CACHE_FLUSH_SIZE_RPU_TO_APU);
#endif

	// Refresh variables since the init function sets the javascope to point to a address, but the variables are never refreshed
	lifecheck = uz_SystemTime_GetInterruptCounter() % 1000;
	ISR_execution_time_us = uz_SystemTime_GetIsrExectionTimeInUs();
	ISR_period_us = uz_SystemTime_GetIsrPeriodInUs();
	System_UpTime_seconds = uz_SystemTime_GetUptimeInSec();
	System_UpTime_ms = uz_SystemTime_GetUptimeInMs();

	// write data to shared memory
	for (int j = 0; j < JS_CHANNELS; j++) {
		javascope_data->scope_ch[j] = *js_ch_selected[j];
	}
	javascope_data->slowDataID = js_cnt_slowData;
	javascope_data->slowDataContent = *js_slowDataArray[js_cnt_slowData];
	javascope_data->status = js_status_BareToRTOS;

	// flush data cache of shared memory region to make sure shared memory is updated
	Xil_DCacheFlushRange(MEM_SHARED_START_OCM_BANK_3_JAVASCOPE, JAVASCOPE_DATA_SIZE);

	//Send an interrupt to APU
	status = XIpiPsu_TriggerIpi(&IPI_instance, XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK);
	if (status != (u32)XST_SUCCESS) {
		xil_printf("RPU: IPI Trigger failed\r\n");
	}

#if (USE_A53_AS_ACCELERATOR_FOR_R5_ISR == TRUE)
	//Poll Acknowledgment of IPI
	status = XIpiPsu_PollForAck(&IPI_instance, XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK, POLL_FOR_ACK_TIMEOUT_COUNT);
	if (status != (u32)XST_SUCCESS) {
		pollErrorCnt++;
	}
#endif

	u32 ControlData_length = sizeof(Received_Data_from_A53) / sizeof(float); // XIpiPsu_WriteMessage expects number of 32bit values as message length

	//Afterwards the acknowledge a message from the APU can be read/checked, if a53 is enabled for external calculations of the r5 we wait for the acknowledge flag,
	//if not, we don't do it in order to guarantee that the control-ISR never waits and always runs! -> This is due to the Polling of the acknowledge flag.
	status = XIpiPsu_ReadMessage(&IPI_instance, XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK, (u32 *)(&Received_Data_from_A53), ControlData_length, XIPIPSU_BUF_TYPE_RESP);

	if (status != (u32)XST_SUCCESS) {
		xil_printf("RPU: IPI reading from A53 failed\r\n");
	}

	js_cnt_slowData++;
	if (js_cnt_slowData >= JSSD_ENDMARKER) {
		js_cnt_slowData = 0;
	}

	i_fetchDataLifeCheck++; //LiveCheck
	if (i_fetchDataLifeCheck > 10000) {
		i_fetchDataLifeCheck = 0;
	}

#if (USE_A53_AS_ACCELERATOR_FOR_R5_ISR == TRUE)
	//invalidate cache and read data from a53 shared memory
	Xil_DCacheInvalidateRange(MEM_SHARED_START_OCM_BANK_2_APU_TO_RPU, CACHE_FLUSH_SIZE_APU_TO_RPU);
	// get data from apu_to_rpu_user_data struct and use it
	data->av.slowDataCounter = apu_to_rpu_user_data->slowDataCounter; //just an example
#endif

	ipc_Control_func(Received_Data_from_A53.id, Received_Data_from_A53.value, data);
}
