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
	JSO_IM_I_A,
	JSO_IM_I_B,
	JSO_IM_I_C,
	JSO_IM_V_DC,
	JSO_IM_SPEED_RPM,
	JSO_IM_FREQUENCY_HZ,
	JSO_IM_VOLTAGE_V,
	JSO_IM_DUTY_A,
	JSO_IM_DUTY_B,
	JSO_IM_DUTY_C,
	JSO_D3_INPUT_LOOPBACK_UINT32,
	JSO_INVERTER_TEMPERATURE_DEG_C,
	JSO_INVERTER_TEMPERATURE_PWM_DUTY_CYCLE_PERCENT,
	JSO_INVERTER_TEMPERATURE_PWM_FREQUENCY_HZ,
	JSO_IM_CURRENT_OFFSET_A_A,
	JSO_IM_CURRENT_OFFSET_B_A,
	JSO_IM_CURRENT_OFFSET_C_A,
	JSO_IM_CURRENT_OFFSET_PROGRESS_PERCENT,
	JSO_IM_CURRENT_OFFSET_MAX_STDDEV_A,
	JSO_IM_CURRENT_SUM_ERROR_A,
	JSO_IM_CURRENT_OFFSET_VALID,
	JSO_IM_PHASE_CURRENT_SUM_A,
	JSO_IM_PHASE_CURRENT_SUM_VIOLATION,
	JSO_IM_VOLTAGE_VECTOR_SATURATED,
	JSO_IM_OUTPUT_VOLTAGE_VECTOR_V,
	JSO_IM_ROTOR_MECHANICAL_ANGLE_RAD,
	JSO_IM_SPEED_PLL_RPM,
	JSO_HIOKI_PW8001_U4_RAW,
	JSO_HIOKI_PW8001_U5_RAW,
	JSO_HIOKI_PW8001_U6_RAW,
	JSO_IM_DUTY_SUM,
	JSO_HIOKI_PW8001_CAN_CONNECTION_WORKING,
	JSO_IM_U_F_ANGLE_RAD,
	JSO_IM_I_D_A,
	JSO_IM_I_Q_A,
	JSO_IM_I_D_RAW_A,
	JSO_IM_I_Q_RAW_A,
	JSO_IM_ROTOR_FLUX_VS,
	JSO_IM_ROTOR_FLUX_ANGLE_RAD,
	JSO_IM_SLIP_FREQUENCY_HZ,
	JSO_IM_STATOR_FREQUENCY_HZ,
	JSO_IM_KALMAN_INNOVATION_ALPHA_A,
	JSO_IM_KALMAN_INNOVATION_BETA_A,
	JSO_IM_ROTOR_FLUX_VALID,
	JSO_IM_MODE_FLAGS,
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
	JSSD_FLOAT_IM_Speed_RPM,
	JSSD_FLOAT_IM_V_DC,
	JSSD_FLOAT_IM_Slip_Percent,
	JSSD_FLOAT_IM_Frequency_Hz,
	JSSD_FLOAT_IM_Voltage_V,
	JSSD_FLOAT_Inverter_Temperature_DegC,
	JSSD_FLOAT_IM_I_D,
	JSSD_FLOAT_IM_I_Q,
	JSSD_FLOAT_IM_I_D_Raw,
	JSSD_FLOAT_IM_I_Q_Raw,
	JSSD_FLOAT_IM_Flux_Vs,
	JSSD_FLOAT_IM_Flux_Angle_Rad,
	JSSD_FLOAT_IM_Rotor_Electrical_Angle_Rad,
	JSSD_FLOAT_IM_Flux_Rotor_Angle_Difference_Rad,
	JSSD_FLOAT_IM_Rotor_Electrical_Frequency_Hz,
	JSSD_FLOAT_Inverter_Hardware_Overcurrent,
	JSSD_FLOAT_IM_Slip_Frequency_Hz,
	JSSD_FLOAT_IM_Stator_Frequency_Hz,
	JSSD_FLOAT_IM_I_D_Reference_A,
	JSSD_FLOAT_IM_I_Q_Reference_A,
	JSSD_FLOAT_IM_FOC_SOR_Status,
	JSSD_FLOAT_IM_Current_Offset_Valid,
	JSSD_FLOAT_IM_Rotor_Flux_Valid,
	JSSD_FLOAT_IM_Slip_Frequency_Limited,
	JSSD_FLOAT_IM_Flux_Angle_Step_Violation,
	JSSD_FLOAT_IM_Phase_Current_Sum_Violation,
	JSSD_FLOAT_IM_Voltage_Vector_Saturated,
	JSSD_FLOAT_IM_Current_A,
	JSSD_FLOAT_IM_Output_Voltage_Vector_V,
	JSSD_FLOAT_IM_Mode_Flags,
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
	send_field_1,
	send_field_2,
	IM_UF_Frequency,
	send_field_4,
	send_field_5,
	send_field_6,
	send_field_7,
	send_field_8,
	send_field_9,
	send_field_10,
	IM_Kalman_Q_A2_Per_S,
	IM_Kalman_R_A2,
	send_field_13,
	send_field_14,
	send_field_15,
	send_field_16,
	send_field_17,
	IM_Observer_Flux_Minimum,
	send_field_19,
	send_field_20,
	SND_FLD_ENDMARKER


// Physical unit label (printed text) for the send_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	SND_LABELS_ZEROVALUE=0,
	-,
	-,
	Hz,
	-,
	-,
	-,
	-,
	-,
	-,
	-,
	A2_per_s,
	A2,
	-,
	-,
	-,
	-,
	-,
	Vs,
	-,
	-,
	SND_LABELS_ENDMARKER


// Description (printed text) for the receive_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	RCV_FLD_ZEROVALUE=0,
	IM_V_DC,
	IM_Current_A,
	IM_Inverter_Temperature,
	Inverter_Hardware_Overcurrent,
	IM_UF_Frequency_Output,
	IM_Output_Voltage_Vector,
	IM_Speed,
	IM_Rotor_Flux,
	IM_I_D,
	IM_I_Q,
	IM_Slip_Frequency,
	IM_Slip,
	IM_Rotor_Flux_Valid,
	IM_Voltage_Vector_Saturated,
	IM_SOR_Status,
	IM_Mode_Flags_1Obs_2Kal_4PLL,
	Unused_Receive_17,
	Unused_Receive_18,
	Unused_Receive_19,
	Unused_Receive_20,
	RCV_FLD_ENDMARKER


// Physical unit label (printed text) for the receive_fields top to bottom
// Do not change the first (zero) and last (end) entries.

	RCV_LABELS_ZEROVALUE=0,
	V,
	A,
	degC,
	bool,
	Hz,
	V,
	rpm,
	Vs,
	A,
	A,
	Hz,
	percent,
	bool,
	bool,
	code,
	bits,
	-,
	-,
	-,
	-,
	RCV_LABELS_ENDMARKER

// Physical unit label (printed text) for the MyButtons top to bottom
// Do not change the first (zero) and last (end) entries.

	MYBUTTONS_LABELS_ZEROVALUE=0,
	Observer_PLL_Speed,
	Enable_UF_Observer,
	IM_Kalman_Filter,
	Unused_4,
	Enable_Trajectories,
	Unused_6,
	Unused_7,
	Unused_8,
	MYBUTTONS_LABELS_ENDMARKER


// Slow Data values that are displayed in the receive_fields top to bottom
// Do not change the first (zero) and last (end) entries.
// Make sure that the signal names below are also present in the JS_SlowData enum!
//Set the line to JSSD_FLOAT_ZEROVALUE if no value should be transmitted

	SLOWDAT_DISPLAY_ZEROVALUE=0,
	JSSD_FLOAT_IM_V_DC,
	JSSD_FLOAT_IM_Current_A,
	JSSD_FLOAT_Inverter_Temperature_DegC,
	JSSD_FLOAT_Inverter_Hardware_Overcurrent,
	JSSD_FLOAT_IM_Frequency_Hz,
	JSSD_FLOAT_IM_Output_Voltage_Vector_V,
	JSSD_FLOAT_IM_Speed_RPM,
	JSSD_FLOAT_IM_Flux_Vs,
	JSSD_FLOAT_IM_I_D,
	JSSD_FLOAT_IM_I_Q,
	JSSD_FLOAT_IM_Slip_Frequency_Hz,
	JSSD_FLOAT_IM_Slip_Percent,
	JSSD_FLOAT_IM_Rotor_Flux_Valid,
	JSSD_FLOAT_IM_Voltage_Vector_Saturated,
	JSSD_FLOAT_IM_FOC_SOR_Status,
	JSSD_FLOAT_IM_Mode_Flags,
	JSSD_ZEROVALUE,
	JSSD_ZEROVALUE,
	JSSD_ZEROVALUE,
	JSSD_ZEROVALUE,
	SLOWDAT_DISPLAY_ENDMARKER
*/


int JavaScope_initialize(DS_Data* data);
void JavaScope_update(DS_Data* data);

#endif /* INCLUDE_JAVASCOPE_H_ */
