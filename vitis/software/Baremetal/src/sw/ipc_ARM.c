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
#include <math.h>
#include "../main.h"
#include "../include/ipc_ARM.h"
#include "../include/uz_platform_state_machine.h"
#include "../include/deskbench.h"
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
    static uint32_t previous_msg_id;
    bool fresh_command = msgId != previous_msg_id;
    previous_msg_id = msgId;
    // The command ID is a pulse, not the float payload. Sample every IPC poll
    // so a held/replayed button command cannot restart a completed sequence.
    bool experiment_allowed = ultrazohm_state_machine_get_state() == control_state &&
        data->av.dut_violation == uz_pmsm_control_no_violation &&
        (data->av.dut_backend == DUT_BACKEND_CIL ||
         (data->av.dut_backend == DUT_BACKEND_DESKBENCH && data->av.deskbench_inputs_ready &&
          data->av.prime_mover_violation == uz_pmsm_control_no_violation));
    experiment_manager_button3(msgId == My_Button_3, experiment_allowed);
    experiment_manager_button4(msgId == My_Button_4, experiment_allowed);

	// HANDLE RECEIVED MESSAGE
	if (msgId != 0)
	{
		// GENERAL VARIABLES
		switch (msgId)
		{

		case (Stop): // Stop
            experiment_manager_abort(&data->rasv.dut_current_reference_A.q);
            deskbench_cancel_prime_mover_duty_cycle(data);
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
		data->rasv.speed_ref_rpm_prime_mover = value;
			break;

		case (Set_Send_Field_2):
		data->av.snd_fld[2] = value;
		data->rasv.dut_current_reference_A.d = value;
			break;

		case (Set_Send_Field_3):
        if (!experiment_manager_owns_iq()) {
            data->av.snd_fld[3] = value;
            data->rasv.dut_current_reference_A.q = value;
        }
			break;

        case (Set_Send_Field_4):
            deskbench_set_prime_mover_duty_cycle(data, value);
            break;

        case (Set_Send_Field_5):
            data->av.snd_fld[5] = value;
            break;
        case (Set_Send_Field_6):
            if (!experiment_manager_owns_iq() && dut_set_Kp_iq(data->objects.dut, value)) {
                data->av.snd_fld[6] = value;
            }
            break;

		case (Set_Send_Field_7): // RL-PM-Enable
			deskbench_set_rl_prime_mover_enable(data, value);
			break;

		case (Set_Send_Field_8): // RL-No-Jump
			data->av.snd_fld[8] = value;
#if UZ_PT1_REPLAY == 1U
			/* 1: the current references of the episodes follow the inclined sine instead of steps. */
			uz_actor_pmsm_replay_set_no_jump(value);
#endif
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
            if (ultrazohm_state_machine_get_state() == idle_state)
                data->rasv.requested_dut_backend = DUT_BACKEND_CIL;
			break;

		case (My_Button_2):
            if (ultrazohm_state_machine_get_state() == idle_state)
                data->rasv.requested_dut_backend = DUT_BACKEND_DESKBENCH;
			break;

		case (My_Button_3):
            // Request/edge handling is above the command switch.
			break;

		case (My_Button_4):

			break;

		case (My_Button_5):
            if (ultrazohm_state_machine_get_state() == idle_state)
                data->rasv.requested_dut_backend = DUT_BACKEND_DUTY_CYCLE;
			break;

		case (My_Button_6):
            if (fresh_command)
                deskbench_apply_prime_mover_duty_cycle(data, ultrazohm_state_machine_get_state(), PRIME_MOVER_DUTY_A);
			break;

		case (My_Button_7):
            if (fresh_command)
                deskbench_apply_prime_mover_duty_cycle(data, ultrazohm_state_machine_get_state(), PRIME_MOVER_DUTY_B);
			break;

		case (My_Button_8):
            if (fresh_command)
                deskbench_apply_prime_mover_duty_cycle(data, ultrazohm_state_machine_get_state(), PRIME_MOVER_DUTY_C);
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
            if (ultrazohm_state_machine_get_state() == idle_state)
                data->rasv.requested_dut_backend = DUT_BACKEND_RL_REAL;
#endif
			break;

		case (My_Button_10): // nn_begin
#if UZ_PT1_REPLAY == 1U
			/* The network is in use while an episode runs: refuse the upload instead of stopping the episode. */
			if (!uz_actor_pmsm_replay_is_active())
			{
				uz_actor_pt1_update_begin();
			}
#endif
			break;

		case (My_Button_11): // nn_finish
#if UZ_PT1_REPLAY == 1U
			uz_actor_pt1_update_finish();
#endif
			break;

		case (Error_Reset):
			data->rasv.dut_acknowledge_error = true;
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

	platform_state_t current_state = ultrazohm_state_machine_get_state();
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

	// Bits 4/5: active DUT backend, refreshed in JavaScope_update after deskbench_step.

	/* Bit 6 - My_Button_3 */
	// js_status_BareToRTOS &= ~(1 << 6);

	/* Bit 7 - My_Button_4 */
	// js_status_BareToRTOS &= ~(1 << 7);

	/* Bit 8 - My_Button_5 */
	// js_status_BareToRTOS &= ~(1 << 8);

	/* Bit 9 - My_Button_6 */
	// js_status_BareToRTOS &= ~(1 << 9);

	/* Bit 10 - My_Button_7 */
	// js_status_BareToRTOS &= ~(1 << 10);

	/* Bit 11 - My_Button_8 */
	// js_status_BareToRTOS &= ~(1 << 11);

	/* Bit 12 - trigger ext. logging */
	// if (your condition == true) {
	//	js_status_BareToRTOS |= (1 << 12);
	// } else {
	//	js_status_BareToRTOS &= ~(1 << 12);
	// }

	/* Bit 13 - prime mover active in the RL backend, written in JavaScope_update */

}
