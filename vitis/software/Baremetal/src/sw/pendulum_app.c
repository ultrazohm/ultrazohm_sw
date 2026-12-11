/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "../uz/uz_global_configuration.h"
#if UZ_PENDULUM == 1U
#include "../include/pendulum_app.h"
#include <math.h>
#include <stddef.h>
#include "../uz/uz_HAL.h"
#include "../uz/uz_CurrentControl/uz_CurrentControl.h"
#include "../uz/uz_Transformation/uz_Transformation.h"
#include "../uz/uz_Space_Vector_Modulation/uz_space_vector_modulation.h"
#include "../uz/uz_encoder_offset_estimation/uz_encoder_offset_estimation.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pendulum.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
#include "../uz/uz_exported_actor/examples/uz_actor_block_targets.h"
#include "../IP_Cores/uz_PWM_SS_2L/uz_PWM_SS_2L.h"
#include "../IP_Cores/uz_inverter_adapter/uz_inverter_adapter.h"

/* A1 LTC2311 channel mapping of the D1 inverter card, as Branch_iemdc_d1 (ADC_A1..A4 = ch0..ch3, ADC_B5..B8 = ch4..ch7).
 * The wizard converts raw/65536 * 10 (software_raw_to_physical_value_factor); these factors give A and V. */
#define PENDULUM_CURRENT_SCALE 12.5f
#define PENDULUM_VOLTAGE_SCALE 12.0f
#define PENDULUM_ADC_I_U adc_ltc2311_a1_ch3 /* ADC_A4 */
#define PENDULUM_ADC_I_V adc_ltc2311_a1_ch2 /* ADC_A3 */
#define PENDULUM_ADC_I_W adc_ltc2311_a1_ch1 /* ADC_A2 */
#define PENDULUM_ADC_I_DC adc_ltc2311_a1_ch4 /* ADC_B5 */
#define PENDULUM_ADC_U_DC adc_ltc2311_a1_ch0 /* ADC_A1 */
#define PENDULUM_CALIBRATION_SAMPLES 5000U   /* 0.5 s of zero-current samples in idle state */
#define PENDULUM_VDC_MIN_V 10.0f             /* below: no FOC (DC link off) */
#define PENDULUM_TS (1.0f / UZ_PENDULUM_ISR_HZ)
#define PENDULUM_TWO_PI 6.28318530717959f

/* PD-Mode 1: offset identification on the bench (motor not coupled) */
#define PENDULUM_OID_SPIN_CURRENT_A 1.5f
#define PENDULUM_OID_SPIN_TIMEOUT_S 5.0f
#define PENDULUM_OID_SETPOINT_CURRENT_A 2.0f
#define PENDULUM_OID_MIN_OMEGA_EL 300.0f     /* rad/s electrical = 955 rpm */

enum pendulum_oid_state {
	PENDULUM_OID_IDLE = 0,
	PENDULUM_OID_ALIGN = 1,
	PENDULUM_OID_SPIN = 2,
	PENDULUM_OID_ESTIMATE = 3,
	PENDULUM_OID_DONE = 4,
	PENDULUM_OID_FAILED = 5
};

struct uz_pendulum pendulum_app;
struct pendulum_app_signals pendulum_app_signals;

static uz_CurrentControl_t *current_control = NULL;
static uz_encoder_offset_estimation_t *offset_estimation = NULL;
static bool initialized = false;
static uint32_t isr_counter = 0U;
static float current_offset[3] = {0.0f, 0.0f, 0.0f};
static float calibration_sum[3] = {0.0f, 0.0f, 0.0f};
static uint32_t calibration_count = 0U;
static bool calibrated = false;
static uz_3ph_dq_t last_voltage = {0};
static float last_run_request = 2.0f;

/* offset identification */
static enum pendulum_oid_state oid_state = PENDULUM_OID_IDLE;
static float oid_time = 0.0f;
static float oid_theta_measured = 0.0f;  /* raw electrical angle, index frame (module input) */
static float oid_offset = 0.0f;          /* offset, index frame (module state) */
static float oid_omega_el = 0.0f;
static float oid_uq = 0.0f;
static float published_offset = 0.0f;
static enum uz_pendulum_mode last_mode = UZ_PENDULUM_MODE_IDLE;

static const uz_PMSM_t pendulum_motor = {
        .R_ph_Ohm = UZ_PENDULUM_R_OHM,
        .Ld_Henry = UZ_PENDULUM_LD_H,
        .Lq_Henry = UZ_PENDULUM_LQ_H,
        .Psi_PM_Vs = UZ_PENDULUM_PSI_PM_VS,
        .polePairs = UZ_PENDULUM_POLE_PAIRS,
        .J_kg_m_squared = UZ_PENDULUM_J_KGM2,
        .I_max_Ampere = UZ_PENDULUM_PHASE_CURRENT_TRIP_A};

static bool pendulum_app_actor_busy(void) {
	return uz_pendulum_rl_is_running(&pendulum_app.rl);
}

static void pendulum_app_release_song(uint32_t index) {
	uz_pendulum_rl_release_song(&pendulum_app.rl, index);
}

void pendulum_app_init(DS_Data *data) {
	(void)data;
	/* Current control for 10 kHz (Branch_iemdc_d1 gains). */
	const struct uz_CurrentControl_config cc_config = {
	        .decoupling_select = linear_decoupling,
	        .config_PMSM = pendulum_motor,
	        .config_id = {.type = UZ_PI_PARALLEL, .Kp = 3.767f, .Ki = 1810.0f, .samplingTime_sec = PENDULUM_TS, .upper_limit = 48.0f, .lower_limit = -48.0f},
	        .config_iq = {.type = UZ_PI_PARALLEL, .Kp = 4.733f, .Ki = 1810.0f, .samplingTime_sec = PENDULUM_TS, .upper_limit = 48.0f, .lower_limit = -48.0f},
	        .Kp_adjustment_flag = false,
	        .max_modulation_index = 0.57735026919f};
	current_control = uz_CurrentControl_init(cc_config);

	const struct uz_encoder_offset_estimation_config oid_config = {
	        .ptr_measured_rotor_angle = &oid_theta_measured,
	        .ptr_offset_angle = &oid_offset,
	        .ptr_actual_omega_el = &oid_omega_el,
	        .ptr_actual_u_q_V = &oid_uq,
	        .setpoint_current = PENDULUM_OID_SETPOINT_CURRENT_A,
	        .min_omega_el = PENDULUM_OID_MIN_OMEGA_EL};
	offset_estimation = uz_encoder_offset_estimation_init(oid_config);

	uz_actor_pendulum_init();
	uz_actor_pt1_update_set_external_busy(pendulum_app_actor_busy);
	uz_actor_block_set_song_release_hook(pendulum_app_release_song);
	uz_pendulum_init(&pendulum_app, PENDULUM_TS, uz_actor_pendulum_act, uz_actor_pendulum_ready, uz_actor_pendulum_reset, NULL);
	published_offset = uz_pendulum_offset_index_frame(&pendulum_app);
	initialized = true;
}

static void pendulum_app_power_off(DS_Data *data) {
	data->rasv.pwm_2L_0_halfBridgeDutyCycle_1 = 0.5f;
	data->rasv.pwm_2L_0_halfBridgeDutyCycle_2 = 0.5f;
	data->rasv.pwm_2L_0_halfBridgeDutyCycle_3 = 0.5f;
	uz_PWM_SS_2L_set_tristate(data->objects.project_wizard_pwm_2l_0, true, true, true);
	uz_inverter_adapter_set_PWM_EN(data->objects.inverter_adapter_d1, false);
	uz_CurrentControl_reset(current_control);
	last_voltage.d = 0.0f;
	last_voltage.q = 0.0f;
}

/* FOC: dq current control at theta_el, SVM with 1.5 Ts angle advance. */
static void pendulum_app_foc(DS_Data *data, uz_3ph_dq_t reference, float theta_el, float omega_el, uz_3ph_abc_t i_abc, float v_dc) {
	const uz_3ph_dq_t i_dq = uz_transformation_3ph_abc_to_dq(i_abc, theta_el);
	const uz_3ph_dq_t v_dq = uz_CurrentControl_sample(current_control, reference, i_dq, v_dc, omega_el);
	const float theta_svm = theta_el + (1.5f * PENDULUM_TS * omega_el);
	const struct uz_DutyCycle_t duty = uz_Space_Vector_Modulation(v_dq, v_dc, theta_svm);
	data->rasv.pwm_2L_0_halfBridgeDutyCycle_1 = duty.DutyCycle_A;
	data->rasv.pwm_2L_0_halfBridgeDutyCycle_2 = duty.DutyCycle_B;
	data->rasv.pwm_2L_0_halfBridgeDutyCycle_3 = duty.DutyCycle_C;
	uz_PWM_SS_2L_set_tristate(data->objects.project_wizard_pwm_2l_0, false, false, false);
	uz_inverter_adapter_set_PWM_EN(data->objects.inverter_adapter_d1, true);
	last_voltage = v_dq;
	pendulum_app_signals.id = i_dq.d;
	pendulum_app_signals.iq = i_dq.q;
	pendulum_app_signals.ud = v_dq.d;
	pendulum_app_signals.uq = v_dq.q;
}

static bool pendulum_app_inverter_fault(const DS_Data *data) {
	const struct uz_inverter_adapter_outputs_t *o = &data->av.inverter_adapter_d1;
	/* FAULT and OC are active low. */
	return !(o->FAULT_H1 && o->FAULT_L1 && o->FAULT_H2 && o->FAULT_L2 && o->FAULT_H3 && o->FAULT_L3 && o->OC_H1 && o->OC_L1 && o->OC_H2 &&
	         o->OC_L2 && o->OC_H3 && o->OC_L3);
}

/* PD-Mode 1: align (rough offset) -> spin until the motor index is known -> flux-based estimation (index frame). */
static void pendulum_app_offset_id(DS_Data *data, float omega_el, uz_3ph_abc_t i_abc, float v_dc) {
	const struct uz_pendulum_estimation *est = &pendulum_app.estimation;
	uz_3ph_dq_t reference = {0};
	float theta = 0.0f;
	oid_time += PENDULUM_TS;
	switch (oid_state) {
	case PENDULUM_OID_IDLE:
	case PENDULUM_OID_ALIGN:
		oid_state = PENDULUM_OID_ALIGN;
		reference.d = fminf(1.0f, oid_time / 0.3f) * UZ_PENDULUM_ALIGN_CURRENT_A;
		theta = 0.0f;
		if (oid_time >= UZ_PENDULUM_ALIGN_TIME_S) {
			uz_pendulum_set_offset_boot(&pendulum_app, uz_pendulum_estimation_theta_el_raw(est));
			uz_CurrentControl_reset(current_control);
			oid_state = PENDULUM_OID_SPIN;
			oid_time = 0.0f;
		}
		break;
	case PENDULUM_OID_SPIN:
		reference.q = PENDULUM_OID_SPIN_CURRENT_A;
		theta = uz_pendulum_wrap_2pi(uz_pendulum_estimation_theta_el_raw(est) - pendulum_app.offset_boot);
		if (uz_pendulum_estimation_motor_index_known(est)) {
			oid_offset = uz_pendulum_offset_index_frame(&pendulum_app);
			uz_encoder_offset_estimation_reset_states(offset_estimation);
			uz_CurrentControl_reset(current_control);
			oid_state = PENDULUM_OID_ESTIMATE;
			oid_time = 0.0f;
		} else if (oid_time > PENDULUM_OID_SPIN_TIMEOUT_S) {
			oid_state = PENDULUM_OID_FAILED;
		} else {
			/* spinning */
		}
		break;
	case PENDULUM_OID_ESTIMATE: {
		oid_theta_measured = uz_pendulum_wrap_2pi(uz_pendulum_estimation_theta_el_raw(est) - uz_pendulum_estimation_motor_index_shift_el(est));
		oid_omega_el = omega_el;
		oid_uq = last_voltage.q;
		if (!uz_encoder_offset_estimation_get_finished(offset_estimation)) {
			reference = uz_encoder_offset_estimation_step(offset_estimation);
		} else {
			const struct uz_encoder_offset_estimation_status status = uz_encoder_offset_estimation_get_status(offset_estimation);
			if (status.diagnose == encoderoffset_finished) {
				uz_pendulum_set_offset_index(&pendulum_app, oid_offset);
				oid_state = PENDULUM_OID_DONE;
			} else {
				oid_state = PENDULUM_OID_FAILED;
			}
		}
		pendulum_app_signals.offset_id_progress = uz_encoder_offset_estimation_get_status(offset_estimation).progress;
		theta = uz_pendulum_wrap_2pi(oid_theta_measured - oid_offset);
		break;
	}
	case PENDULUM_OID_DONE:
	case PENDULUM_OID_FAILED:
	default:
		break;
	}
	if ((oid_state == PENDULUM_OID_DONE) || (oid_state == PENDULUM_OID_FAILED)) {
		pendulum_app_power_off(data);
	} else {
		pendulum_app_foc(data, reference, theta, (oid_state == PENDULUM_OID_ALIGN) ? 0.0f : omega_el, i_abc, v_dc);
	}
	pendulum_app_signals.theta_el = theta;
}

void pendulum_app_isr(DS_Data *data, platform_state_t state) {
	if (!initialized) {
		return;
	}
	isr_counter = (isr_counter + 1U) & 0xFFFFU;
	pendulum_app_signals.isr = (float)isr_counter;

	/* Measurements */
	const float i_u = PENDULUM_CURRENT_SCALE * data->av.PENDULUM_ADC_I_U;
	const float i_v = PENDULUM_CURRENT_SCALE * data->av.PENDULUM_ADC_I_V;
	const float i_w = PENDULUM_CURRENT_SCALE * data->av.PENDULUM_ADC_I_W;
	const float v_dc = PENDULUM_VOLTAGE_SCALE * data->av.PENDULUM_ADC_U_DC;
	if (!calibrated && (state == idle_state)) {
		/* Zero-current offsets with the power stage off. */
		calibration_sum[0] += i_u;
		calibration_sum[1] += i_v;
		calibration_sum[2] += i_w;
		calibration_count++;
		if (calibration_count >= PENDULUM_CALIBRATION_SAMPLES) {
			for (uint32_t i = 0U; i < 3U; i++) {
				current_offset[i] = calibration_sum[i] / (float)calibration_count;
			}
			calibrated = true;
		}
	}
	const uz_3ph_abc_t i_abc = {.a = i_u - current_offset[0], .b = i_v - current_offset[1], .c = i_w - current_offset[2]};
	pendulum_app_signals.ia = i_abc.a;
	pendulum_app_signals.ib = i_abc.b;
	pendulum_app_signals.ic = i_abc.c;
	pendulum_app_signals.vdc = v_dc;
	pendulum_app_signals.idc = PENDULUM_CURRENT_SCALE * data->av.PENDULUM_ADC_I_DC;
	pendulum_app_signals.calibrated = calibrated ? 1.0f : 0.0f;

	struct uz_pendulum_inputs in = {
	        .raw = {.motor_count = data->av.incremental_encoder_d4_1_position,
	                .cart_count = data->av.incremental_encoder_d4_2_position,
	                .pendulum_count = data->av.incremental_encoder_d4_3_position,
	                .motor_index = (data->av.incremental_encoder_d4_1_index_found != 0U),
	                .cart_index = (data->av.incremental_encoder_d4_2_index_found != 0U),
	                .pendulum_index = (data->av.incremental_encoder_d4_3_index_found != 0U)},
	        .i_abc = {i_abc.a, i_abc.b, i_abc.c},
	        .v_dc = v_dc,
	        .power_on = (state == control_state) && calibrated && (v_dc > PENDULUM_VDC_MIN_V)};

	/* Offset identification restarts whenever PD-Mode 1 is entered. */
	if ((pendulum_app.mode == UZ_PENDULUM_MODE_OFFSET_ID) && (last_mode != UZ_PENDULUM_MODE_OFFSET_ID)) {
		oid_state = PENDULUM_OID_IDLE;
		oid_time = 0.0f;
	}
	last_mode = pendulum_app.mode;

	const struct uz_pendulum_outputs out = uz_pendulum_update(&pendulum_app, &in);
	enum uz_pendulum_stop_code stop = out.stop;
	if ((out.drive != UZ_PENDULUM_DRIVE_OFF) && (state == control_state) && pendulum_app_inverter_fault(data)) {
		stop = UZ_PENDULUM_STOP_OVERCURRENT;
	}
	if (stop != UZ_PENDULUM_STOP_NONE) {
		ultrazohm_state_machine_set_stop(true);
	}

	const float omega_el = UZ_PENDULUM_MOTOR_ELEC_DIR * UZ_PENDULUM_POLE_PAIRS * pendulum_app.estimation.state.n_motor_rpm * (PENDULUM_TWO_PI / 60.0f);
	if ((state != control_state) || (stop != UZ_PENDULUM_STOP_NONE) || !in.power_on) {
		pendulum_app_power_off(data);
		pendulum_app_signals.theta_el = out.theta_el;
	} else {
		switch (out.drive) {
		case UZ_PENDULUM_DRIVE_CURRENT: {
			const uz_3ph_dq_t reference = {.d = out.id_ref, .q = out.iq_ref, .zero = 0.0f};
			pendulum_app_foc(data, reference, out.theta_el, omega_el, i_abc, v_dc);
			pendulum_app_signals.theta_el = out.theta_el;
			break;
		}
		case UZ_PENDULUM_DRIVE_ALIGN: {
			const uz_3ph_dq_t reference = {.d = out.id_ref, .q = 0.0f, .zero = 0.0f};
			pendulum_app_foc(data, reference, 0.0f, 0.0f, i_abc, v_dc);
			pendulum_app_signals.theta_el = 0.0f;
			break;
		}
		case UZ_PENDULUM_DRIVE_OFFSET_ID:
			pendulum_app_offset_id(data, omega_el, i_abc, v_dc);
			break;
		case UZ_PENDULUM_DRIVE_OFF:
		default:
			pendulum_app_power_off(data);
			pendulum_app_signals.theta_el = out.theta_el;
			break;
		}
	}
	if (out.drive == UZ_PENDULUM_DRIVE_OFF) {
		pendulum_app_signals.id = 0.0f;
		pendulum_app_signals.iq = 0.0f;
		pendulum_app_signals.ud = 0.0f;
		pendulum_app_signals.uq = 0.0f;
	}
	/* The published offset changes only when the identification has finished (the host detects completion by the change). */
	if ((pendulum_app.mode != UZ_PENDULUM_MODE_OFFSET_ID) || (oid_state == PENDULUM_OID_DONE)) {
		published_offset = uz_pendulum_offset_index_frame(&pendulum_app);
	}
	pendulum_app_signals.theta_offset = published_offset;
	pendulum_app_signals.offset_id_state = (float)oid_state;
}

void pendulum_app_send_field(uint32_t field, float value) {
	const bool power_on = (ultrazohm_state_machine_get_state() == control_state);
	switch (field) {
	case 1U:
		(void)uz_pendulum_set_mode(&pendulum_app, value);
		break;
	case 2U:
		uz_pendulum_set_x_ref(&pendulum_app, value);
		break;
	case 3U:
		uz_pendulum_set_n_ref(&pendulum_app, value);
		break;
	case 4U:
		uz_pendulum_rl_set_iq_max(&pendulum_app.rl, value);
		break;
	case 5U:
		uz_pendulum_set_catch_kp_pos(&pendulum_app, value);
		break;
	case 6U:
		uz_pendulum_set_catch_k_angle(&pendulum_app, value);
		break;
	case 7U:
		uz_pendulum_set_offset_index(&pendulum_app, value);
		break;
	case 8U:
		uz_pendulum_set_home_current(&pendulum_app, value);
		break;
	case 21U:
		uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_LAYER, value);
		break;
	case 22U:
		uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TYPE, value);
		break;
	case 23U:
		uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_INDEX, value);
		break;
	case 24U:
		uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_VALUE, value);
		break;
	case 25U:
		uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, value);
		break;
	case 26U:
		uz_pendulum_rl_set_noise_sigma(&pendulum_app.rl, value);
		break;
	case 27U:
		if ((value >= 1.0f) && (value <= 3.0f)) {
			last_run_request = value;
		}
		(void)uz_pendulum_request_run(&pendulum_app, value, power_on);
		break;
	case 28U:
		uz_pendulum_rl_set_seed(&pendulum_app.rl, value);
		break;
	case 29U:
		uz_pendulum_rl_set_episode_steps(&pendulum_app.rl, value);
		break;
	case 30U:
		uz_pendulum_rl_set_exploration(&pendulum_app.rl, value);
		break;
	default:
		/* spare fields, RL-Song-Time (32) is not used by the pendulum (episode length = PD-Episode-Steps) */
		break;
	}
}

void pendulum_app_button(uint32_t button) {
	const bool power_on = (ultrazohm_state_machine_get_state() == control_state);
	switch (button) {
	case 1U:
		(void)uz_pendulum_set_x_zero(&pendulum_app);
		break;
	case 2U:
		(void)uz_pendulum_set_theta_hanging(&pendulum_app);
		break;
	case 9U:
		(void)uz_pendulum_request_run(&pendulum_app, last_run_request, power_on);
		break;
	case 10U:
		uz_pendulum_rl_abort(&pendulum_app.rl, UZ_PENDULUM_TERM_ABORTED);
		break;
	case 11U:
		/* The actor is in use while an episode runs: refuse the upload instead of stopping the episode. */
		if (!uz_pendulum_rl_is_running(&pendulum_app.rl)) {
			uz_actor_pt1_update_begin();
		}
		break;
	case 12U:
		uz_actor_pt1_update_finish();
		break;
	default:
		break;
	}
}

void pendulum_app_stop(void) {
	uz_pendulum_rl_abort(&pendulum_app.rl, UZ_PENDULUM_TERM_ABORTED);
}
#endif
