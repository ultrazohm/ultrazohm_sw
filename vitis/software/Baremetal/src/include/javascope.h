/******************************************************************************
* Copyright 2021 Eyke Liegmann, Sebastian Wendel, Philipp Löhdefink, Michael Hoerner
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

#ifndef INCLUDE_JAVASCOPE_H_
#define INCLUDE_JAVASCOPE_H_

#include "APU_RPU_shared.h"

// Do not change the first (zero) and last (end) entries.
enum JS_OberservableData {
	JSO_ZEROVALUE=0,
	JSO_ISR_ExecTime_us,
	JSO_ISR_Period_us,
	JSO_lifecheck,
	// Pendulum-on-cart (feature/pendulum26): the first 40 entries are the default channels 1..40
	// (applications/pendulum/CONTRACT.md section 6, set in JavaScope_initialize); the rest are selectable.
	JSO_pd_sample,
	JSO_pd_episode,
	JSO_pd_obs0,
	JSO_pd_obs1,
	JSO_pd_obs2,
	JSO_pd_obs3,
	JSO_pd_obs4,
	JSO_pd_obs5,
	JSO_pd_action,
	JSO_pd_actor,
	JSO_pd_noise,
	JSO_pd_sigma,
	JSO_pd_seq,
	JSO_pd_term,
	JSO_pd_isr,
	JSO_pd_mode,
	JSO_pd_x,
	JSO_pd_x_dot,
	JSO_pd_theta,
	JSO_pd_theta_dot,
	JSO_pd_x_motor,
	JSO_pd_n_motor,
	JSO_pd_iq_ref,
	JSO_pd_iq,
	JSO_pd_id,
	JSO_pd_ud,
	JSO_pd_uq,
	JSO_pd_vdc,
	JSO_pd_ia,
	JSO_pd_ib,
	JSO_pd_ic,
	JSO_pd_theta_el,
	JSO_pd_theta_offset,
	JSO_pd_n_ref,
	JSO_pd_x_ref,
	JSO_nn_update_active,
	JSO_nn_update_received,
	JSO_nn_update_error,
	JSO_nn_update_target,
	JSO_nn_update_expected,
	JSO_pd_idc,
	JSO_pd_index_flags,
	JSO_pd_stop,
	JSO_pd_glitches,
	JSO_pd_offset_id_state,
	JSO_pd_offset_id_progress,
	JSO_pd_calibrated,
	JSO_pd_home_state,
/* Project Wizard BEGIN: javascope_observables */
/* Project Wizard END: javascope_observables */
	JSO_ENDMARKER
};

// slowData Naming Convention: Use JSSD_FLOAT_ as prefix
// Do not change the first (zero) and last (end) entries.
enum JS_SlowData {
	JSSD_ZEROVALUE=0,
	JSSD_FLOAT_SecondsSinceSystemStart,
	JSSD_FLOAT_ISR_ExecTime_us,
	JSSD_FLOAT_ISR_Period_us,
	JSSD_FLOAT_Milliseconds,
	JSSD_FLOAT_Error_Code,
/* Project Wizard BEGIN: javascope_slowdata */
/* Project Wizard END: javascope_slowdata */
	JSSD_ENDMARKER
};

// Determination of Button IDs via enum. When a button in the GUI is pressed,
// the GUI sends an ID and a value. IDs of the buttons are the respective enum
// numbers in the following enum.
// Do not change the first (zero) and last (end) entries.
// Do not change names! They are hard coupled within the GUI!
enum gui_button_mapping {
	GUI_BTN_ZEROVALUE=0,
	Enable_System,
	Enable_Control,
	Stop,
	Set_Send_Field_1,
	Set_Send_Field_2,
	Set_Send_Field_3,
	Set_Send_Field_4,
	Set_Send_Field_5,
	Set_Send_Field_6,
	Set_Send_Field_7,
	Set_Send_Field_8,
	Set_Send_Field_9,
	Set_Send_Field_10,
	Set_Send_Field_11,
	Set_Send_Field_12,
	Set_Send_Field_13,
	Set_Send_Field_14,
	Set_Send_Field_15,
	Set_Send_Field_16,
	Set_Send_Field_17,
	Set_Send_Field_18,
	Set_Send_Field_19,
	Set_Send_Field_20,
	My_Button_1,
	My_Button_2,
	My_Button_3,
	My_Button_4,
	My_Button_5,
	My_Button_6,
	My_Button_7,
	My_Button_8,
	Error_Reset,
	// Extension (as feature/uz_m4inverter_4machines_rl): appended so that the IDs above keep their values.
	// IDs must stay below JS_SELECT_CHANNEL_FIRST_ID (201).
	Set_Send_Field_21,
	Set_Send_Field_22,
	Set_Send_Field_23,
	Set_Send_Field_24,
	Set_Send_Field_25,
	Set_Send_Field_26,
	Set_Send_Field_27,
	Set_Send_Field_28,
	My_Button_9,
	My_Button_10,
	My_Button_11,
	My_Button_12,
	Set_Send_Field_29,
	Set_Send_Field_30,
	Set_Send_Field_31,
	Set_Send_Field_32,
	GUI_BTN_ENDMARKER
};


/* Visualization Config for GUI*/
// LEAVE IT COMMENTED OUT AS IT IS, the plain text below is parsed by the GUI!
// Change entries according to your needs.
/*
// Description (printed text) for the send_fields top to bottom
// Do not change the first (zero) and last (end) entries.

// This branch has 32 send fields and 12 buttons (Set_Send_Field_21..32, My_Button_9..12).
// The Java JavaScope GUI only knows 20 and 8; use ultrazohm_cli / ultrazohm_dataviewer.
	SND_FLD_ZEROVALUE=0,
	PD-Mode,
	PD-x-Ref,
	PD-n-Ref,
	PD-Iq-Max,
	PD-Kp-Pos,
	PD-K-Angle,
	PD-Offset,
	PD-Home-Iq,
	send_field_9,
	send_field_10,
	send_field_11,
	send_field_12,
	send_field_13,
	send_field_14,
	send_field_15,
	send_field_16,
	send_field_17,
	send_field_18,
	send_field_19,
	send_field_20,
	NN-Layer,
	NN-Type,
	NN-Index,
	NN-Value,
	NN-Target,
	DDPG-Noise,
	PD-Run,
	RL-Seed,
	PD-Episode-Steps,
	RL-Explore,
	send_field_31,
	RL-Song-Time,
	SND_FLD_ENDMARKER


// Physical unit label (printed text) for the send_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	SND_LABELS_ZEROVALUE=0,
	-,
	m,
	rpm,
	A,
	1/s,
	m/s,
	rad,
	A,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	s,
	SND_LABELS_ENDMARKER


// Description (printed text) for the receive_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	RCV_FLD_ZEROVALUE=0,
	SecondsSinceSystemStart,
	ISR_ExecTime,
	ISR_PeriodTime,
	MillisecondsTimer,
	receive_field_5,
	receive_field_6,
	receive_field_7,
	receive_field_8,
	receive_field_9,
	receive_field_10,
	receive_field_11,
	receive_field_12,
	receive_field_13,
	receive_field_14,
	receive_field_15,
	receive_field_16,
	receive_field_17,
	receive_field_18,
	receive_field_19,
	receive_field_20,
	RCV_FLD_ENDMARKER


// Physical unit label (printed text) for the receive_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	RCV_LABELS_ZEROVALUE=0,
	s,
	us,
	us,
	ms,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	RCV_LABELS_ENDMARKER

// Physical unit label (printed text) for the MyButtons top to bottom
// Do not change the first (zero) and last (end) entries.

	MYBUTTONS_LABELS_ZEROVALUE=0,
	zero_x,
	zero_theta,
	MyButton3,
	MyButton4,
	MyButton5,
	MyButton6,
	MyButton7,
	MyButton8,
	pd_start,
	pd_abort,
	nn_begin,
	nn_finish,
	MYBUTTONS_LABELS_ENDMARKER


// Slow Data values that are displayed in the receive_fields top to bottom
// Do not change the first (zero) and last (end) entries.
// Make sure that the signal names below are also present in the JS_SlowData enum!
//Set the line to JSSD_FLOAT_ZEROVALUE if no value should be transmitted

	SLOWDAT_DISPLAY_ZEROVALUE=0,
	JSSD_FLOAT_SecondsSinceSystemStart,
	JSSD_FLOAT_ISR_ExecTime_us,
	JSSD_FLOAT_ISR_Period_us,
	JSSD_FLOAT_Milliseconds,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_ZEROVALUE,
	JSSD_FLOAT_Error_Code,
	SLOWDAT_DISPLAY_ENDMARKER
*/


int JavaScope_initialize(DS_Data* data);
void JavaScope_update(DS_Data* data);

#endif /* INCLUDE_JAVASCOPE_H_ */
