/******************************************************************************
 * Copyright 2021 Sebastian Wendel, Philipp Löhdefink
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

#include <string.h>
#include "../main.h"
#include "../include/ipc_ARM.h"
#include "../include/uz_platform_state_machine.h"
#include "../uz/uz_Transformation/uz_Transformation.h"
#if UZ_PT1_REPLAY == 1U
#include "../uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pmsm_replay.h"
#endif

#include <stdbool.h>

extern float *js_ch_observable[JSO_ENDMARKER];
extern float *js_ch_selected[JS_CHANNELS];

extern uint32_t js_status_BareToRTOS;


void ipc_Control_func(uint32_t msgId, float value, DS_Data *data)
{
	// HANDLE RECEIVED MESSAGE
	platform_state_t current_state = ultrazohm_state_machine_get_state();
	if (msgId != 0)
	{
		// GENERAL VARIABLES
		switch (msgId)
		{

		case (Stop): // Stop
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_replay_stop();
			uz_actor_pmsm_replay_stop();
#endif
			ultrazohm_state_machine_set_stop(true);
			break;
		case (Enable_System): // ConverterEnable
			ultrazohm_state_machine_set_enable_system(true);
			break;

		case (Enable_Control): // ControlEnable
			ultrazohm_state_machine_set_enable_control(true);

			break;

		case (Set_Send_Field_1):
		data->av.snd_fld[1] = value;
			break;

		case (Set_Send_Field_2):
		data->av.snd_fld[2] = value;
			break;

		case (Set_Send_Field_3):
		data->av.snd_fld[3] = value;
			break;

		case (Set_Send_Field_4):
		data->av.snd_fld[4] = value;
			break;

		case (Set_Send_Field_5):
		data->av.snd_fld[5] = value;
			break;

		case (Set_Send_Field_6):
		data->av.snd_fld[6] = value;
			break;

		case (Set_Send_Field_7):
		data->av.snd_fld[7] = value;
			break;

		case (Set_Send_Field_8):
		data->av.snd_fld[8] = value;
			break;

		case (Set_Send_Field_9):
		data->av.snd_fld[9] = value;
			break;

		case (Set_Send_Field_10):
		data->av.snd_fld[10] = value;
			break;

		case (Set_Send_Field_11):
		data->av.snd_fld[11] = value;
			break;

		case (Set_Send_Field_12):
		data->av.snd_fld[12] = value;
			break;

		case (Set_Send_Field_13):
		data->av.snd_fld[13] = value;
			break;

		case (Set_Send_Field_14):
		data->av.snd_fld[14] = value;
			break;

		case (Set_Send_Field_15):
		data->av.snd_fld[15] = value;
			break;

		case (Set_Send_Field_16):
		data->av.snd_fld[16] = value;
			break;

		case (Set_Send_Field_17):
		data->av.snd_fld[17] = value;
			break;

		case (Set_Send_Field_18):
		data->av.snd_fld[18] = value;
			break;

		case (Set_Send_Field_19):
		data->av.snd_fld[19] = value;
			break;

		case (Set_Send_Field_20):
		data->av.snd_fld[20] = value;
			break;

		case (My_Button_1):
			data->d1_inverter_enable = !data->d1_inverter_enable;
			break;

		case (My_Button_2):
			data->d2_inverter_enable = !data->d2_inverter_enable;
			break;

		case (My_Button_3):
			data->d3_inverter_enable = !data->d3_inverter_enable;
			break;
			
			case (My_Button_4):
			data->d4_inverter_enable = !data->d4_inverter_enable;

			break;

		case (My_Button_5):
			if(current_state==idle_state){
				data->control_mode=control_mode_manual;
			}
			break;
			
			case (My_Button_6):
				if (current_state == idle_state)
				{
					data->control_mode = control_mode_m12_only_foc;
				}
			break;
			
			case (My_Button_7):
				if (current_state == idle_state)
				{
					data->control_mode = control_mode_m34_only_foc;
				}
			 break;

		case (My_Button_8):
			if (current_state == idle_state)
			{
				data->control_mode = control_mode_m1234_foc;
			}
			break;

		case (Set_Send_Field_21): // NN-Layer
			data->av.snd_fld[21] = value;
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_LAYER, value);
#endif
			break;

		case (Set_Send_Field_22): // NN-Type
			data->av.snd_fld[22] = value;
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TYPE, value);
#endif
			break;

		case (Set_Send_Field_23): // NN-Index
			data->av.snd_fld[23] = value;
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_INDEX, value);
#endif
			break;

		case (Set_Send_Field_24): // NN-Value
			data->av.snd_fld[24] = value;
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_VALUE, value);
#endif
			break;

		case (Set_Send_Field_25): // NN-Target
			data->av.snd_fld[25] = value;
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, value);
#endif
			break;

		case (Set_Send_Field_26): // DDPG-Noise
			data->av.snd_fld[26] = value;
#if UZ_PT1_TRAINING == 1U
			uz_actor_pmsm_replay_set_noise_sigma(value);
#endif
			break;

		case (Set_Send_Field_27): // PMSM-Run
			data->av.snd_fld[27] = value;
#if UZ_PT1_REPLAY == 1U
			/* 1 short training, 2 short evaluation, 3 sweep training, 4 sweep evaluation, 5 sweep warm-up, 0 abort. */
			uz_actor_pmsm_replay_start(value);
#endif
			break;

		case (Set_Send_Field_28): // RL-Seed
			data->av.snd_fld[28] = value;
#if UZ_PT1_REPLAY == 1U
			uz_actor_pmsm_replay_set_seed(value);
#endif
			break;

		case (Set_Send_Field_29): // RL-Ref-Limit
			data->av.snd_fld[29] = value;
#if UZ_PT1_TRAINING == 1U
			uz_actor_pmsm_replay_set_reference_limit(value);
#endif
			break;

		case (Set_Send_Field_30): // RL-Explore
			data->av.snd_fld[30] = value;
#if UZ_PT1_TRAINING == 1U
			/* 0 Gaussian noise, 1..3 melody in the low, middle or high octave, 4 + n song n of the catalog. */
			uz_actor_pmsm_replay_set_exploration(value);
#endif
			break;

		case (Set_Send_Field_31): // RL-Int-Gain
			data->av.snd_fld[31] = value;
#if UZ_PT1_REPLAY == 1U
			/* 1 sum of the normalized error (IEMDC), 1e-4 its time integral, 0 integrators off. */
			uz_actor_pmsm_replay_set_integral_gain(value);
#endif
			break;

		case (Set_Send_Field_32): // RL-Song-Time
			data->av.snd_fld[32] = value;
#if UZ_PT1_TRAINING == 1U
			/* Length in seconds of a training episode of run mode 5 that explores with a song. */
			uz_actor_pmsm_replay_set_song_episode_time(value);
#endif
			break;

		case (My_Button_9): // rl_real
#if UZ_PT1_REPLAY == 1U
			if (current_state == idle_state)
			{
				data->control_mode = control_mode_m12_rl;
			}
#endif
			break;

		case (My_Button_10): // rl_swmodel
#if UZ_PT1_REPLAY == 1U
			if (current_state == idle_state)
			{
				data->control_mode = control_mode_rl_swmodel;
			}
#endif
			break;

		case (My_Button_11): // nn_begin
#if UZ_PT1_REPLAY == 1U
			/* The network is in use while an episode runs: refuse the upload instead of stopping the episode. */
			if (!uz_actor_pmsm_replay_is_active())
			{
				uz_actor_pt1_update_begin();
			}
#endif
			break;

		case (My_Button_12): // nn_finish
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_update_finish();
#endif
			break;

		case (Error_Reset):

			break;

		case (0xFFFF):
			// this is triggered if the IPI message buffer is read without being written once before (i.e. at startup)
			break;

		default:
			// SELECT_DATA_CH1..JS_CHANNELS: IDs 201..200+JS_CHANNELS select a 1-based streaming channel.
			if ((msgId >= JS_SELECT_CHANNEL_FIRST_ID) && (msgId < (JS_SELECT_CHANNEL_FIRST_ID + JS_CHANNELS)))
			{
				if ((value >= 0.0f) && (value < (float)JSO_ENDMARKER))
				{
					const uint32_t channel = msgId - JS_SELECT_CHANNEL_FIRST_ID;
					const uint32_t observable = (uint32_t)value;
					js_ch_selected[channel] = js_ch_observable[observable];
				}
			}
			break;		  // Default just breaks since now a lot of unused control worlds are sent from the javascope->a53 which are never handled here.
			uz_assert(0); // unknown command -> throw error
		}
	}


	// Feedback bits for controlling the status indicators in the GUI
	/* Bit 0 - Ready LED */
	if (ultrazohm_state_get_led_ready()) {
	js_status_BareToRTOS |= 1 << 0;
	} else {
		js_status_BareToRTOS &= ~(1 << 0);
	}

	/* Bit 1 - Running LED */
	if (ultrazohm_state_get_led_running()) {
	js_status_BareToRTOS |= 1 << 1;
	} else {
		js_status_BareToRTOS &= ~(1 << 1);
	}

	/* Bit 2 - Error LED */
	if (ultrazohm_state_get_led_error()) {
		js_status_BareToRTOS |= 1 << 2;
		} else {
			js_status_BareToRTOS &= ~(1 << 2);
		}

	/* Bit 3 - User LED */
	if (ultrazohm_state_get_led_user()) {
		js_status_BareToRTOS |= 1 << 3;
		} else {
			js_status_BareToRTOS &= ~(1 << 3);
		}

	/* Bit 4 - My_Button_1 */
		if (data->d1_inverter_enable == true)
		{
			js_status_BareToRTOS |= (1 << 4);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 4);
		}

	/* Bit 5 - My_Button_2 */
		if (data->d2_inverter_enable == true)
		{
			js_status_BareToRTOS |= (1 << 5);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 5);
		}

	/* Bit 6 - My_Button_3 */
		if (data->d3_inverter_enable == true)
		{
			js_status_BareToRTOS |= (1 << 6);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 6);
		}

	/* Bit 7 - My_Button_4 */
		if (data->d4_inverter_enable == true)
		{
			js_status_BareToRTOS |= (1 << 7);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 7);
		}

	/* Bit 8 - My_Button_5 */
		if (data->control_mode == control_mode_manual)
		{
			js_status_BareToRTOS |= (1 << 8);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 8);
		}
	/* Bit 9 - My_Button_6 */
		if (data->control_mode == control_mode_m12_only_foc)
		{
			js_status_BareToRTOS |= (1 << 9);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 9);
		}
	/* Bit 10 - My_Button_7 */
		if (data->control_mode == control_mode_m34_only_foc)
		{
			js_status_BareToRTOS |= (1 << 10);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 10);
		}
	/* Bit 11 - My_Button_8 */
		if (data->control_mode == control_mode_m1234_foc)
		{
			js_status_BareToRTOS |= (1 << 11);
		}
		else
		{
			js_status_BareToRTOS &= ~(1 << 11);
		}
	/* Bit 12 - trigger ext. logging */
	// if (your condition == true) {
	//	js_status_BareToRTOS |= (1 << 12);
	// } else {
	//	js_status_BareToRTOS &= ~(1 << 12);
	// }

}
