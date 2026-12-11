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
#include "../include/javascope_status.h"
#if UZ_PENDULUM == 1U
#include "../include/pendulum_app.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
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


#if UZ_PENDULUM == 1U
// Pendulum signals (applications/pendulum/CONTRACT.md section 6) and the default channel layout 1..40.
static void JavaScope_initialize_pendulum(void) {
	struct uz_pendulum_rl_signals *rl = &pendulum_app.rl.signals;
	struct uz_pendulum_signals *pd = &pendulum_app.signals;
	struct pendulum_app_signals *hw = &pendulum_app_signals;
	js_ch_observable[JSO_pd_sample] = &rl->sample;
	js_ch_observable[JSO_pd_episode] = &rl->episode;
	js_ch_observable[JSO_pd_obs0] = &rl->obs[0];
	js_ch_observable[JSO_pd_obs1] = &rl->obs[1];
	js_ch_observable[JSO_pd_obs2] = &rl->obs[2];
	js_ch_observable[JSO_pd_obs3] = &rl->obs[3];
	js_ch_observable[JSO_pd_obs4] = &rl->obs[4];
	js_ch_observable[JSO_pd_obs5] = &rl->obs[5];
	js_ch_observable[JSO_pd_action] = &rl->action;
	js_ch_observable[JSO_pd_actor] = &rl->actor;
	js_ch_observable[JSO_pd_noise] = &rl->noise;
	js_ch_observable[JSO_pd_sigma] = &rl->sigma;
	js_ch_observable[JSO_pd_seq] = &rl->seq;
	js_ch_observable[JSO_pd_term] = &rl->term;
	js_ch_observable[JSO_pd_isr] = &hw->isr;
	js_ch_observable[JSO_pd_mode] = &pd->mode;
	js_ch_observable[JSO_pd_x] = &pd->x;
	js_ch_observable[JSO_pd_x_dot] = &pd->x_dot;
	js_ch_observable[JSO_pd_theta] = &pd->theta;
	js_ch_observable[JSO_pd_theta_dot] = &pd->theta_dot;
	js_ch_observable[JSO_pd_x_motor] = &pd->x_motor;
	js_ch_observable[JSO_pd_n_motor] = &pd->n_motor;
	js_ch_observable[JSO_pd_iq_ref] = &pd->iq_ref;
	js_ch_observable[JSO_pd_iq] = &hw->iq;
	js_ch_observable[JSO_pd_id] = &hw->id;
	js_ch_observable[JSO_pd_ud] = &hw->ud;
	js_ch_observable[JSO_pd_uq] = &hw->uq;
	js_ch_observable[JSO_pd_vdc] = &hw->vdc;
	js_ch_observable[JSO_pd_ia] = &hw->ia;
	js_ch_observable[JSO_pd_ib] = &hw->ib;
	js_ch_observable[JSO_pd_ic] = &hw->ic;
	js_ch_observable[JSO_pd_theta_el] = &hw->theta_el;
	js_ch_observable[JSO_pd_theta_offset] = &hw->theta_offset;
	js_ch_observable[JSO_pd_n_ref] = &pd->n_ref;
	js_ch_observable[JSO_pd_x_ref] = &pd->x_ref;
	js_ch_observable[JSO_nn_update_active] = &uz_actor_pt1_update_status.active;
	js_ch_observable[JSO_nn_update_received] = &uz_actor_pt1_update_status.received;
	js_ch_observable[JSO_nn_update_error] = &uz_actor_pt1_update_status.error;
	js_ch_observable[JSO_nn_update_target] = &uz_actor_pt1_update_status.target;
	js_ch_observable[JSO_nn_update_expected] = &uz_actor_pt1_update_status.expected;
	js_ch_observable[JSO_pd_idc] = &hw->idc;
	js_ch_observable[JSO_pd_index_flags] = &pd->index_flags;
	js_ch_observable[JSO_pd_stop] = &pd->stop;
	js_ch_observable[JSO_pd_glitches] = &pd->glitches;
	js_ch_observable[JSO_pd_offset_id_state] = &hw->offset_id_state;
	js_ch_observable[JSO_pd_offset_id_progress] = &hw->offset_id_progress;
	js_ch_observable[JSO_pd_calibrated] = &hw->calibrated;
	js_ch_observable[JSO_pd_home_state] = &pd->home_state;
	// Default channels: JSO_pd_sample .. JSO_nn_update_expected in contract order on channels 1..40.
	_Static_assert((JSO_nn_update_expected - JSO_pd_sample + 1) == JS_CHANNELS, "pendulum channel layout needs JS_CHANNELS 40");
	for (int j = 0; j < JS_CHANNELS; j++) {
		js_ch_selected[j] = js_ch_observable[JSO_pd_sample + j];
	}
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
/* Project Wizard BEGIN: javascope_observable_pointers */
/* Project Wizard END: javascope_observable_pointers */
#if UZ_PENDULUM == 1U
	JavaScope_initialize_pendulum();
#endif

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

	// write data to shared memory
	for(int j=0; j<JS_CHANNELS; j++){
		javascope_data->scope_ch[j] = *js_ch_selected[j];
	}
	javascope_data->slowDataID 		= js_cnt_slowData;
	javascope_data->slowDataContent = *js_slowDataArray[js_cnt_slowData];
	// The platform state goes into bits 31:30 of the status word (ultrazohm_cli: status()['state']['platform_state']).
	javascope_data->status = uz_javascope_set_platform_state(js_status_BareToRTOS, ultrazohm_state_machine_get_state());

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
