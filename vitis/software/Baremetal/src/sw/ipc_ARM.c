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
#include "../include/javascope_status.h"
#if UZ_PENDULUM == 1U
#include "../include/pendulum_app.h"
#endif
#include <stdbool.h>

extern float *js_ch_observable[JSO_ENDMARKER];
extern float *js_ch_selected[JS_CHANNELS];

extern uint32_t js_status_BareToRTOS;

#if UZ_PENDULUM == 1U
#define IPC_SEND_FIELD(field, value) pendulum_app_send_field((field), (value))
#define IPC_BUTTON(button) pendulum_app_button((button))
#else
#define IPC_SEND_FIELD(field, value) ((void)(field), (void)(value))
#define IPC_BUTTON(button) ((void)(button))
#endif

void ipc_Control_func(uint32_t msgId, float value, DS_Data *data)
{
	// HANDLE RECEIVED MESSAGE
	if (msgId != 0)
	{
		// GENERAL VARIABLES
		switch (msgId)
		{

		case (Stop): // Stop
			ultrazohm_state_machine_set_stop(true);
#if UZ_PENDULUM == 1U
			pendulum_app_stop();
#endif
			break;
		case (Enable_System): // ConverterEnable
			ultrazohm_state_machine_set_enable_system(true);
			break;

		case (Enable_Control): // ControlEnable
			ultrazohm_state_machine_set_enable_control(true);

			break;

		case (Set_Send_Field_1):
			data->av.snd_fld[1] = value;
			IPC_SEND_FIELD(1U, value);
			break;

		case (Set_Send_Field_2):
			data->av.snd_fld[2] = value;
			IPC_SEND_FIELD(2U, value);
			break;

		case (Set_Send_Field_3):
			data->av.snd_fld[3] = value;
			IPC_SEND_FIELD(3U, value);
			break;

		case (Set_Send_Field_4):
			data->av.snd_fld[4] = value;
			IPC_SEND_FIELD(4U, value);
			break;

		case (Set_Send_Field_5):
			data->av.snd_fld[5] = value;
			IPC_SEND_FIELD(5U, value);
			break;

		case (Set_Send_Field_6):
			data->av.snd_fld[6] = value;
			IPC_SEND_FIELD(6U, value);
			break;

		case (Set_Send_Field_7):
			data->av.snd_fld[7] = value;
			IPC_SEND_FIELD(7U, value);
			break;

		case (Set_Send_Field_8):
			data->av.snd_fld[8] = value;
			IPC_SEND_FIELD(8U, value);
			break;

		case (Set_Send_Field_9):
			data->av.snd_fld[9] = value;
			IPC_SEND_FIELD(9U, value);
			break;

		case (Set_Send_Field_10):
			data->av.snd_fld[10] = value;
			IPC_SEND_FIELD(10U, value);
			break;

		case (Set_Send_Field_11):
			data->av.snd_fld[11] = value;
			IPC_SEND_FIELD(11U, value);
			break;

		case (Set_Send_Field_12):
			data->av.snd_fld[12] = value;
			IPC_SEND_FIELD(12U, value);
			break;

		case (Set_Send_Field_13):
			data->av.snd_fld[13] = value;
			IPC_SEND_FIELD(13U, value);
			break;

		case (Set_Send_Field_14):
			data->av.snd_fld[14] = value;
			IPC_SEND_FIELD(14U, value);
			break;

		case (Set_Send_Field_15):
			data->av.snd_fld[15] = value;
			IPC_SEND_FIELD(15U, value);
			break;

		case (Set_Send_Field_16):
			data->av.snd_fld[16] = value;
			IPC_SEND_FIELD(16U, value);
			break;

		case (Set_Send_Field_17):
			data->av.snd_fld[17] = value;
			IPC_SEND_FIELD(17U, value);
			break;

		case (Set_Send_Field_18):
			data->av.snd_fld[18] = value;
			IPC_SEND_FIELD(18U, value);
			break;

		case (Set_Send_Field_19):
			data->av.snd_fld[19] = value;
			IPC_SEND_FIELD(19U, value);
			break;

		case (Set_Send_Field_20):
			data->av.snd_fld[20] = value;
			IPC_SEND_FIELD(20U, value);
			break;

		case (My_Button_1):
			IPC_BUTTON(1U);
			break;

		case (My_Button_2):
			IPC_BUTTON(2U);
			break;

		case (My_Button_3):
			IPC_BUTTON(3U);
			break;

		case (My_Button_4):
			IPC_BUTTON(4U);
			break;

		case (My_Button_5):
			IPC_BUTTON(5U);
			break;

		case (My_Button_6):
			IPC_BUTTON(6U);
			break;

		case (My_Button_7):
			IPC_BUTTON(7U);
			break;

		case (My_Button_8):
			IPC_BUTTON(8U);
			break;

		case (Error_Reset):

			break;

		case (Set_Send_Field_21):
			data->av.snd_fld[21] = value;
			IPC_SEND_FIELD(21U, value);
			break;

		case (Set_Send_Field_22):
			data->av.snd_fld[22] = value;
			IPC_SEND_FIELD(22U, value);
			break;

		case (Set_Send_Field_23):
			data->av.snd_fld[23] = value;
			IPC_SEND_FIELD(23U, value);
			break;

		case (Set_Send_Field_24):
			data->av.snd_fld[24] = value;
			IPC_SEND_FIELD(24U, value);
			break;

		case (Set_Send_Field_25):
			data->av.snd_fld[25] = value;
			IPC_SEND_FIELD(25U, value);
			break;

		case (Set_Send_Field_26):
			data->av.snd_fld[26] = value;
			IPC_SEND_FIELD(26U, value);
			break;

		case (Set_Send_Field_27):
			data->av.snd_fld[27] = value;
			IPC_SEND_FIELD(27U, value);
			break;

		case (Set_Send_Field_28):
			data->av.snd_fld[28] = value;
			IPC_SEND_FIELD(28U, value);
			break;

		case (Set_Send_Field_29):
			data->av.snd_fld[29] = value;
			IPC_SEND_FIELD(29U, value);
			break;

		case (Set_Send_Field_30):
			data->av.snd_fld[30] = value;
			IPC_SEND_FIELD(30U, value);
			break;

		case (Set_Send_Field_31):
			data->av.snd_fld[31] = value;
			IPC_SEND_FIELD(31U, value);
			break;

		case (Set_Send_Field_32):
			data->av.snd_fld[32] = value;
			IPC_SEND_FIELD(32U, value);
			break;

		case (My_Button_9):
			IPC_BUTTON(9U);
			break;

		case (My_Button_10):
			IPC_BUTTON(10U);
			break;

		case (My_Button_11):
			IPC_BUTTON(11U);
			break;

		case (My_Button_12):
			IPC_BUTTON(12U);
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
					js_ch_selected[msgId - JS_SELECT_CHANNEL_FIRST_ID] = js_ch_observable[(uint32_t)value];
				}
			}
			break; // Other unused control words sent from the javascope->a53 are not handled here.
		}
	}

	// Feedback for the GUI indicators, including the current Ready blink level.
	js_status_BareToRTOS = uz_javascope_set_status_bit(js_status_BareToRTOS, JAVASCOPE_STATUS_LED_READY, ultrazohm_state_get_led_ready());
	js_status_BareToRTOS = uz_javascope_set_status_bit(js_status_BareToRTOS, JAVASCOPE_STATUS_LED_RUNNING, ultrazohm_state_get_led_running());
	js_status_BareToRTOS = uz_javascope_set_status_bit(js_status_BareToRTOS, JAVASCOPE_STATUS_LED_ERROR, ultrazohm_state_get_led_error());
	js_status_BareToRTOS = uz_javascope_set_status_bit(js_status_BareToRTOS, JAVASCOPE_STATUS_LED_USER, ultrazohm_state_get_led_user());
	// Optional feedback hooks (inactive). The platform state is added in JavaScope_update (bits 31:30).
	js_status_BareToRTOS = uz_javascope_set_status_bit(js_status_BareToRTOS, JAVASCOPE_STATUS_BUTTON_1, false);
	js_status_BareToRTOS = uz_javascope_set_status_bit(js_status_BareToRTOS, JAVASCOPE_STATUS_LOGGING_TRIGGER, false);
}
