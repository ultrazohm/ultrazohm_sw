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
/* Project Wizard BEGIN: javascope_observables */
	JSO_ADC_A1_CH0,
	JSO_ADC_A1_CH1,
	JSO_ADC_A1_CH2,
	JSO_ADC_A1_CH3,
	JSO_ADC_A1_CH4,
	JSO_ADC_A1_CH5,
	JSO_ADC_A1_CH6,
	JSO_ADC_A1_CH7,
	JSO_ADC_A2_CH0,
	JSO_ADC_A2_CH1,
	JSO_ADC_A2_CH2,
	JSO_ADC_A2_CH3,
	JSO_ADC_A2_CH4,
	JSO_ADC_A2_CH5,
	JSO_ADC_A2_CH6,
	JSO_ADC_A2_CH7,
	JSO_ADC_A3_CH0,
	JSO_ADC_A3_CH1,
	JSO_ADC_A3_CH2,
	JSO_ADC_A3_CH3,
	JSO_ADC_A3_CH4,
	JSO_ADC_A3_CH5,
	JSO_ADC_A3_CH6,
	JSO_ADC_A3_CH7,
	JSO_RESOLVER_PL_D4_CH1_POS_MECH_2PI,
	JSO_RESOLVER_PL_D4_CH1_POS_EL_2PI,
	JSO_RESOLVER_PL_D4_CH1_OMEGA_MECH_RAD_S,
	JSO_RESOLVER_PL_D4_CH1_N_MECH_RPM,
	JSO_RESOLVER_PL_D4_CH1_OMEGA_EL_RAD_S,
	JSO_RESOLVER_PL_D4_CH1_REVOLUTION_COUNTER,
	JSO_RESOLVER_PL_D4_CH2_POS_MECH_2PI,
	JSO_RESOLVER_PL_D4_CH2_POS_EL_2PI,
	JSO_RESOLVER_PL_D4_CH2_OMEGA_MECH_RAD_S,
	JSO_RESOLVER_PL_D4_CH2_N_MECH_RPM,
	JSO_RESOLVER_PL_D4_CH2_OMEGA_EL_RAD_S,
	JSO_RESOLVER_PL_D4_CH2_REVOLUTION_COUNTER,
	JSO_RESOLVER_PL_D4_CH3_POS_MECH_2PI,
	JSO_RESOLVER_PL_D4_CH3_POS_EL_2PI,
	JSO_RESOLVER_PL_D4_CH3_OMEGA_MECH_RAD_S,
	JSO_RESOLVER_PL_D4_CH3_N_MECH_RPM,
	JSO_RESOLVER_PL_D4_CH3_OMEGA_EL_RAD_S,
	JSO_RESOLVER_PL_D4_CH3_REVOLUTION_COUNTER,
/* Project Wizard END: javascope_observables */
	JSO_DQN_PT1_JAVASCOPE_SETPOINT,
	JSO_DQN_PT1_EVAL_PROFILE_EPISODE,
	JSO_DESKBENCH_DUT_I_A_A,
	JSO_DESKBENCH_DUT_I_B_A,
	JSO_DESKBENCH_DUT_I_C_A,
	JSO_DESKBENCH_DUT_I_D_A,
	JSO_DESKBENCH_DUT_I_Q_A,
	JSO_DESKBENCH_DUT_V_DC_V,
	JSO_DESKBENCH_DUT_V_D_V,
	JSO_DESKBENCH_DUT_V_Q_V,
	JSO_DESKBENCH_DUT_SPEED_RPM,
	JSO_DESKBENCH_DUT_THETA_EL_RAD,
	JSO_DESKBENCH_DUT_MEAN_TEMP_DEGC,
	JSO_DESKBENCH_DUT_PMSM_MODEL_I_D_A,
	JSO_DESKBENCH_DUT_PMSM_MODEL_I_Q_A,
	JSO_DESKBENCH_DUT_PMSM_MODEL_TORQUE_NM,
	JSO_DESKBENCH_DUT_PMSM_MODEL_OMEGA_MECH_RAD_S,
	JSO_DESKBENCH_DUT_I_D_REF_A,
	JSO_DESKBENCH_DUT_I_Q_REF_A,
	JSO_DESKBENCH_PRIME_MOVER_I_A_A,
	JSO_DESKBENCH_PRIME_MOVER_I_B_A,
	JSO_DESKBENCH_PRIME_MOVER_I_C_A,
	JSO_DESKBENCH_PRIME_MOVER_I_D_A,
	JSO_DESKBENCH_PRIME_MOVER_I_Q_A,
	JSO_DESKBENCH_PRIME_MOVER_V_DC_V,
	JSO_DESKBENCH_PRIME_MOVER_V_D_V,
	JSO_DESKBENCH_PRIME_MOVER_V_Q_V,
	JSO_DESKBENCH_PRIME_MOVER_SPEED_RPM,
	JSO_DESKBENCH_PRIME_MOVER_THETA_EL_RAD,
	JSO_DESKBENCH_PRIME_MOVER_MEAN_TEMP_DEGC,
	JSO_DESKBENCH_PRIME_MOVER_N_REF_RPM,
	JSO_DESKBENCH_PRIME_MOVER_N_REF_RPM_FILTERED,
	JSO_DESKBENCH_PRIME_MOVER_M_REF_NM,
	JSO_D3_INPUT_LOOPBACK_UINT32,
/* Reinforcement Learning I/O */
	JSO_RL_DONE_FLAG,
	JSO_RL_OBS0_PT1STATE,
	JSO_RL_OBS1_PT1REF,
	JSO_RL_ACT0_PT1INPUT,
	JSO_RL_REWARD,

/* Reinforcement Learning I/O - PMSM current control */
	JSO_RL_PMSM_OBS0_I_D,
	JSO_RL_PMSM_OBS1_I_Q,
	JSO_RL_PMSM_OBS2_I_S,
	JSO_RL_PMSM_OBS3_U_D_PREV,
	JSO_RL_PMSM_OBS4_U_Q_PREV,
	JSO_RL_PMSM_OBS5_OMEGA,
	JSO_RL_PMSM_OBS6_U_DC,
	JSO_RL_PMSM_OBS7_I_D_REF,
	JSO_RL_PMSM_OBS8_I_Q_REF,
	JSO_RL_PMSM_ACT0_U_D,
	JSO_RL_PMSM_ACT1_U_Q,

	JSO_RL_ACTIVATE_LEARNING,
	JSO_RL_TRAINING_COMPLETION,
	JSO_RL_LAYER_IDX,
	JSO_RL_PARAM_IDX,
	JSO_RL_PARAM_VALUE,
	JSO_RL_ALLOW_UPDATE,
	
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
	GUI_BTN_ENDMARKER
};


/* Visualization Config for GUI*/
// LEAVE IT COMMENTED OUT AS IT IS, the plain text below is parsed by the GUI!
// Change entries according to your needs.
/*
// Description (printed text) for the send_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	SND_FLD_ZEROVALUE=0,
	dqn_pt1_javascope_setpoint,
	deskbench_prime_mover_n_ref_rpm,
	deskbench_dut_i_q_ref_A,
	deskbench_dut_i_d_ref_A,
	d1_theta_m_offset,
	d2_theta_m_offset,
	send_field_7,
	send_field_8,
	send_field_9,
	send_field_10,
	send_field_11,
	send_field_12,
	send_field_13,
	send_field_14,
	send_field_15,
	RL_training_completion,
	RL_layer_idx,
	RL_param_idx,
	RL_param_value,
	RL_allow_update,
	SND_FLD_ENDMARKER


// Physical unit label (printed text) for the send_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	SND_LABELS_ZEROVALUE=0,
	-,
	rpm,
	A,
	A,
	rad,
	rad,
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
	PT1_Eval_Profile,
	MyButton2,
	MyButton3,
	MyButton4,
	MyButton5,
	MyButton6,
	StartLearning,
	StopLearning,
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
