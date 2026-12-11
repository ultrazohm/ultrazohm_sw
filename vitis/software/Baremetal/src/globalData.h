#ifndef GLOBAL_DATA_H
#define GLOBAL_DATA_H

#include <stdbool.h>
#include <stdint.h>
#include "IP_Cores/uz_PWM_SS_2L/uz_PWM_SS_2L.h"
#include "IP_Cores/uz_interlockDeadtime2L/uz_interlockDeadtime2L.h"
#include "IP_Cores/uz_mux_axi/uz_mux_axi.h"
// Project Wizard adapter slot headers
#include "include/a1_adapter_init.h"
#include "include/a2_adapter_init.h"
#include "include/a3_adapter_init.h"
#include "include/d1_adapter_init.h"
#include "include/d2_adapter_init.h"
#include "include/d3_adapter_init.h"
#include "include/d4_adapter_init.h"
#include "include/d5_adapter_init.h"

typedef struct _actualValues_ {
	float pwm_frequency_hz;
	float isr_samplerate_s;
	uint32_t  heartbeatframe_content;
	float snd_fld[33]; // index 0 unused; send fields 1..32 (see javascope.h)
	uint32_t slowDataCounter;
	/* Project Wizard BEGIN: actualValues */
	float adc_ltc2311_a1_ch0;
	float adc_ltc2311_a1_ch1;
	float adc_ltc2311_a1_ch2;
	float adc_ltc2311_a1_ch3;
	float adc_ltc2311_a1_ch4;
	float adc_ltc2311_a1_ch5;
	float adc_ltc2311_a1_ch6;
	float adc_ltc2311_a1_ch7;
	struct uz_inverter_adapter_outputs_t inverter_adapter_d1;
	float incremental_encoder_d4_1_theta_el;
	float incremental_encoder_d4_1_omega_mech;
	float incremental_encoder_d4_1_omega_mech_ma_n4;
	uint32_t incremental_encoder_d4_1_position;
	uint32_t incremental_encoder_d4_1_position_w_offset;
	uint32_t incremental_encoder_d4_1_index_found;
	float incremental_encoder_d4_2_theta_el;
	float incremental_encoder_d4_2_omega_mech;
	float incremental_encoder_d4_2_omega_mech_ma_n4;
	uint32_t incremental_encoder_d4_2_position;
	uint32_t incremental_encoder_d4_2_position_w_offset;
	uint32_t incremental_encoder_d4_2_index_found;
	float incremental_encoder_d4_3_theta_el;
	float incremental_encoder_d4_3_omega_mech;
	float incremental_encoder_d4_3_omega_mech_ma_n4;
	uint32_t incremental_encoder_d4_3_position;
	uint32_t incremental_encoder_d4_3_position_w_offset;
	uint32_t incremental_encoder_d4_3_index_found;
/* Project Wizard END: actualValues */
} actualValues;

typedef struct _referenceAndSetValues_ {
/* Project Wizard BEGIN: referenceAndSetValues */
	float pwm_2L_0_halfBridgeDutyCycle_1;
	float pwm_2L_0_halfBridgeDutyCycle_2;
	float pwm_2L_0_halfBridgeDutyCycle_3;
/* Project Wizard END: referenceAndSetValues */
} referenceAndSetValues;

typedef struct{
	uz_mux_axi_t* mux_axi;
	/* Project Wizard BEGIN: objects */
	uz_PWM_SS_2L_t* project_wizard_pwm_2l_0;
	uz_interlockDeadtime2L_handle project_wizard_deadtime_2l_0;
	uz_adcLtc2311_t* adc_ltc2311_a1;
	uz_inverter_adapter_t* inverter_adapter_d1;
	uz_incrementalEncoder_t* incremental_encoder_d4_1;
	uz_incrementalEncoder_t* incremental_encoder_d4_2;
	uz_incrementalEncoder_t* incremental_encoder_d4_3;
/* Project Wizard END: objects */
}object_pointers_t;

typedef struct _DS_Data_ {
	referenceAndSetValues rasv;
	actualValues av;
	object_pointers_t objects;
} DS_Data;

#endif

