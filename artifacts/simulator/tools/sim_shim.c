/* Device simulator core (local tool, not part of the firmware): the firmware actor, episode sequencer and
 * weight upload behind a hand-written copy of the relevant ISR/IPC glue, for an end-to-end run of the
 * host trainer through the real ultrazohm_cli service. The real plant is a software model
 * with different parameters plus a first-order prime mover. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
typedef struct sim_ds DS_Data;
#include "javascope.h"
#include "uz_actor_pmsm_replay.h"
#include "uz_actor_pt1_replay.h"
#include "uz_pmsm_swmodel.h"
#include <string.h>
#include "uz_block_transfer.h"
#include "uz_actor_block_targets.h"

enum { IDLE = 0, RUNNING = 1, CONTROL = 2, ERROR_STATE = 3 };
static int platform = IDLE;
static enum uz_actor_pmsm_replay_plant plant = UZ_PMSM_REPLAY_PLANT_NONE;
static bool prime_mover_enable = false; /* send field 7 */
static float speed_reference = 0.0f;
static float ramped_speed_reference = 0.0f;
static float zero = 0.0f;
static float platform_state = 0.0f;
static float *observable[JSO_ENDMARKER];
static float *selected[JS_CHANNELS];
static uz_pmsm_swmodel_t *machine;
static struct uz_pmsm_swmodel_outputs_t machine_output;
static float speed_rpm = 0.0f;
static float theta_el = 0.0f;
static float written_voltage[2] = {0.0f, 0.0f};
static uint64_t isr_count = 0U;
static float trip_scale = 1.0f;
/* Free shaft (control state with the prime mover off): the speed follows the torque of the DUT.
 * Inertia of AM8141 and AM8142 from dut.c and prime_mover.c, without the coupling and the torque sensor;
 * the friction is assumed. Neither is measured. */
static float shaft_inertia_kgm2 = 3.06e-4f;
static float shaft_coulomb_Nm = 0.04f;
static float shaft_viscous_Nms = 4.0e-5f;
/* DC link of the free shaft: the supply holds 48 V from below, a braking DUT charges the capacitance, and the
 * excess decays. Fitted to the free-shaft run F1_real_free_shaft2 of the 4-machine bench (48 to 52 V while braking 1005 to 290 rpm, back within about 0.5 s).
 * With the prime mover the energy circulates between the two inverters. */
#define SIM_DC_SUPPLY_V 48.0f
#define SIM_DC_CAPACITANCE_F 7.0e-3f
#define SIM_DC_DECAY_S 0.25f
#define SIM_DC_ERROR_V 52.0f
#define SIM_SPEED_ERROR_RPM 1500.0f
static float dc_voltage = SIM_DC_SUPPLY_V;

/* Block transfer: the R5 side as in the firmware; this file plays the A53 (sim_block_transfer). */
static struct uz_block_transfer_request block_request;
static struct uz_block_transfer_reply block_reply;
static uint8_t block_data[UZ_BLOCK_TRANSFER_DATA_SIZE];

void sim_init(void) {
	uz_actor_pt1_replay_init(10000.0f);
	uz_actor_pmsm_replay_init(10000.0f);
	const struct uz_block_transfer_config block_config = {
	        .request = &block_request, .reply = &block_reply, .data = block_data, .data_size = UZ_BLOCK_TRANSFER_DATA_SIZE,
	        .targets = uz_actor_block_targets(), .target_count = UZ_ACTOR_BLOCK_TARGET_COUNT,
	        .before_read = NULL, .after_write = NULL};
	uz_block_transfer_init(block_config);
	const struct uz_pmsm_swmodel_config_t config = {
	        .sample_time = 1.0f / 40000.0f,
	        .pmsm_parameters = {.R_ph_Ohm = 0.56f, .Ld_Henry = 0.002f, .Lq_Henry = 0.002f, .Psi_PM_Vs = 0.042f,
	                            .polePairs = 4.0f, .J_kg_m_squared = 1.0f, .I_max_Ampere = 12.0f},
	        .integration_method = uz_pmsm_swmodel_heun,
	        .integrator_state = uz_pmsm_swmodel_integrator_state_current,
	        .simulate_mechanical_system = false};
	machine = uz_pmsm_swmodel_init(config);
	for (int i = 0; i < JSO_ENDMARKER; ++i) { observable[i] = &zero; }
	for (int i = 0; i < JS_CHANNELS; ++i) { selected[i] = &zero; }
	struct uz_actor_pmsm_replay_signals *s = &uz_actor_pmsm_replay_signals;
	observable[JSO_platform_state] = &platform_state;
	observable[JSO_nn_update_active] = &uz_actor_pt1_update_status.active;
	observable[JSO_nn_update_received] = &uz_actor_pt1_update_status.received;
	observable[JSO_nn_update_error] = &uz_actor_pt1_update_status.error;
	observable[JSO_nn_update_target] = &uz_actor_pt1_update_status.target;
	observable[JSO_nn_update_expected] = &uz_actor_pt1_update_status.expected;
	observable[JSO_pmsm_sample] = &s->sample;
	for (int i = 0; i < 9; ++i) { observable[JSO_pmsm_obs_0 + i] = &s->observation[i]; }
	observable[JSO_pmsm_action_d] = &s->action[0];
	observable[JSO_pmsm_action_q] = &s->action[1];
	observable[JSO_pmsm_noise_sigma] = &s->noise_sigma;
	observable[JSO_pmsm_isr] = &uz_actor_pt1_replay_signals.isr[0];
	observable[JSO_pmsm_mode] = &s->mode;
	observable[JSO_pmsm_id_ref] = &s->reference_A[0];
	observable[JSO_pmsm_iq_ref] = &s->reference_A[1];
	observable[JSO_pmsm_id] = &s->current_A[0];
	observable[JSO_pmsm_iq] = &s->current_A[1];
	observable[JSO_pmsm_vd] = &s->applied_voltage_V[0];
	observable[JSO_pmsm_vq] = &s->applied_voltage_V[1];
	observable[JSO_pmsm_vd_cmd] = &s->command_V[0];
	observable[JSO_pmsm_vq_cmd] = &s->command_V[1];
	observable[JSO_pmsm_saturated] = &s->saturated;
	observable[JSO_pmsm_speed_rpm] = &s->speed_rpm;
	observable[JSO_pmsm_episode_step] = &s->episode_step;
	observable[JSO_pmsm_terminated] = &s->terminated;
	observable[JSO_pmsm_ia] = &s->current_abc_A[0];
	observable[JSO_pmsm_ib] = &s->current_abc_A[1];
	observable[JSO_pmsm_ic] = &s->current_abc_A[2];
	observable[JSO_pmsm_v_dc] = &s->dc_voltage_V;
	observable[JSO_pmsm_plant] = &s->plant;
	observable[JSO_pmsm_state] = &s->state;
	observable[JSO_pmsm_reject] = &s->reject;
}

/* Inertia, Coulomb and viscous friction of the free shaft. */
void sim_set_free_shaft(float inertia_kgm2, float coulomb_Nm, float viscous_Nms) {
	shaft_inertia_kgm2 = inertia_kgm2;
	shaft_coulomb_Nm = coulomb_Nm;
	shaft_viscous_Nms = viscous_Nms;
}

/* One substep of the shaft: torque balance with friction; friction holds a shaft at rest. */
static void sim_shaft_step(float torque_Nm, float step_s) {
	const float rpm_per_rad_s = 60.0f / 6.2831853f;
	float omega = speed_rpm / rpm_per_rad_s;
	const float friction_Nm = shaft_coulomb_Nm + (shaft_viscous_Nms * fabsf(omega));
	const float before = omega;
	if (omega != 0.0f) {
		omega += step_s * (torque_Nm - copysignf(friction_Nm, omega)) / shaft_inertia_kgm2;
		if (((before > 0.0f) != (omega > 0.0f)) && (fabsf(torque_Nm) <= shaft_coulomb_Nm)) { omega = 0.0f; }
	} else if (fabsf(torque_Nm) > shaft_coulomb_Nm) {
		omega = step_s * (torque_Nm - copysignf(shaft_coulomb_Nm, torque_Nm)) / shaft_inertia_kgm2;
	} else {
		omega = 0.0f;
	}
	speed_rpm = omega * rpm_per_rad_s;
}

static uint32_t sim_block_request(enum uz_block_transfer_command command, uint32_t target, uint32_t length, uint32_t crc32) {
	block_request.magic = UZ_BLOCK_TRANSFER_MAGIC;
	block_request.command = (uint32_t)command;
	block_request.target = target;
	block_request.length = length;
	block_request.crc32 = crc32;
	block_request.sequence++;
	uz_block_transfer_step((float)isr_count * 1.0e-4f);
	return (block_reply.sequence == block_request.sequence) ? block_reply.status : (uint32_t)UZ_BLOCK_TRANSFER_NO_REPLY;
}

/* One block as the A53 hands it to the R5; returns the status that the host gets. */
uint32_t sim_block_transfer(uint32_t target, const uint8_t *payload, uint32_t length, uint32_t crc32) {
	if ((length == 0U) || (length > uz_block_transfer_area_size(target))) {
		return (uint32_t)UZ_BLOCK_TRANSFER_BAD_LENGTH;
	}
	uint32_t status = sim_block_request(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, target, length, 0U);
	if (status == (uint32_t)UZ_BLOCK_TRANSFER_OK) {
		memcpy(&block_data[uz_block_transfer_area_offset(target)], payload, length);
		status = sim_block_request(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, target, length, crc32);
	}
	return status;
}

/* Scales the simulated machine current seen by the sequencer; > 1 provokes trips. */
void sim_set_trip_scale(float scale) { trip_scale = scale; }

/* As clear_references in deskbench.c. */
static void sim_platform_stop(void) {
	platform = IDLE;
	prime_mover_enable = false;
	speed_reference = 0.0f;
}

static void sim_command(uint32_t id, float value) {
	switch (id) {
	case Stop:
		uz_actor_pt1_replay_stop();
		uz_actor_pmsm_replay_stop();
		sim_platform_stop();
		break;
	case Enable_System:
		if (platform == IDLE) { platform = RUNNING; }
		break;
	case Enable_Control:
		if (platform == RUNNING) { platform = CONTROL; }
		break;
	case Set_Send_Field_1: speed_reference = value; break;
	case Set_Send_Field_7: prime_mover_enable = (value > 0.0f); break;
	case Set_Send_Field_8: uz_actor_pmsm_replay_set_no_jump(value); break;
	case Set_Send_Field_21: uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_LAYER, value); break;
	case Set_Send_Field_22: uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TYPE, value); break;
	case Set_Send_Field_23: uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_INDEX, value); break;
	case Set_Send_Field_24: uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_VALUE, value); break;
	case Set_Send_Field_25: uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, value); break;
	case Set_Send_Field_26: uz_actor_pmsm_replay_set_noise_sigma(value); break;
	case Set_Send_Field_27: uz_actor_pmsm_replay_start(value); break;
	case Set_Send_Field_28: uz_actor_pmsm_replay_set_seed(value); break;
	case Set_Send_Field_29: uz_actor_pmsm_replay_set_reference_limit(value); break;
	case Set_Send_Field_30: uz_actor_pmsm_replay_set_exploration(value); break;
	case Set_Send_Field_31: uz_actor_pmsm_replay_set_integral_gain(value); break;
	case Set_Send_Field_32: uz_actor_pmsm_replay_set_song_episode_time(value); break;
	case My_Button_9:
		if (platform == IDLE) { plant = UZ_PMSM_REPLAY_PLANT_REAL; }
		break;
	case My_Button_10:
		if (!uz_actor_pmsm_replay_is_active()) { uz_actor_pt1_update_begin(); }
		break;
	case My_Button_11: uz_actor_pt1_update_finish(); break;
	default:
		if ((id >= JS_SELECT_CHANNEL_FIRST_ID) && (id < (JS_SELECT_CHANNEL_FIRST_ID + JS_CHANNELS)) && (value >= 0.0f) &&
		    (value < (float)JSO_ENDMARKER)) {
			selected[id - JS_SELECT_CHANNEL_FIRST_ID] = observable[(uint32_t)value];
		}
		break;
	}
}

static void sim_isr(float *channels) {
	const bool control = (platform == CONTROL);
	const bool real = (plant == UZ_PMSM_REPLAY_PLANT_REAL);
	const bool prime_mover_active = control && real && prime_mover_enable;
	const bool free_shaft = control && real && (!prime_mover_active);
	/* Prime mover: speed-controlled in control state, coasting otherwise. */
	if (free_shaft) {
		/* The shaft is advanced with the machine below. */
	} else if (prime_mover_active) {
		/* The DUT turns against the prime mover (face-to-face coupling). Ramp of speed_ref_ramp.c, 1000 rpm/s. */
		ramped_speed_reference += fminf(fmaxf(speed_reference - ramped_speed_reference, -0.1f), 0.1f);
		speed_rpm += 0.004f * (-ramped_speed_reference - speed_rpm);
	} else {
		speed_rpm *= 0.9995f;
	}
	if (!prime_mover_active) { ramped_speed_reference = -speed_rpm; }
	theta_el = fmodf(theta_el + (speed_rpm * 4.0f * 6.2831853f / 60.0f) * 1.0e-4f, 6.2831853f);
	const float id = trip_scale * machine_output.i_dq_A.d;
	const float iq = trip_scale * machine_output.i_dq_A.q;
	const struct uz_actor_pmsm_replay_inputs inputs = {
	        .plant = plant, .control_state = control, .inverter_enabled = control && real, .prime_mover_enabled = prime_mover_active,
	        .speed_reference_rpm = -speed_reference, .current_dq_A = {id, iq},
	        .current_abc_A = {(id * cosf(theta_el)) - (iq * sinf(theta_el)),
	                          (id * cosf(theta_el - 2.0943951f)) - (iq * sinf(theta_el - 2.0943951f)),
	                          (id * cosf(theta_el + 2.0943951f)) - (iq * sinf(theta_el + 2.0943951f))},
	        .speed_rpm = speed_rpm, .dc_voltage_V = dc_voltage};
	const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(inputs);
	if (real && control && outputs.release_pwm) {
		/* The duty cycle written in the previous ISR switches during this interval. */
		const struct uz_pmsm_swmodel_inputs_t machine_inputs = {
		        .v_dq_V = {.d = written_voltage[0], .q = written_voltage[1], .zero = 0.0f},
		        .omega_mech_1_s = speed_rpm * 6.2831853f / 60.0f, .load_torque = 0.0f};
		if (free_shaft) {
			for (int i = 0; i < 4; ++i) {
				struct uz_pmsm_swmodel_inputs_t substep = machine_inputs;
				substep.omega_mech_1_s = speed_rpm * 6.2831853f / 60.0f;
				machine_output = uz_pmsm_swmodel_step(machine, substep);
				sim_shaft_step(machine_output.torque_Nm, 1.0f / 40000.0f);
				/* Electrical power of the DUT; negative while it brakes. */
				const float power_W = 1.5f * ((written_voltage[0] * machine_output.i_dq_A.d) + (written_voltage[1] * machine_output.i_dq_A.q));
				dc_voltage -= (1.0f / 40000.0f) * power_W / (SIM_DC_CAPACITANCE_F * dc_voltage);
			}
		} else {
			for (int i = 0; i < 4; ++i) { machine_output = uz_pmsm_swmodel_step(machine, machine_inputs); }
		}
	} else {
		if (free_shaft) { sim_shaft_step(0.0f, 1.0e-4f); }
		/* Tristate: the current is gone within a few hundred microseconds. */
		uz_pmsm_swmodel_reset(machine);
		machine_output.i_dq_A.d = 0.0f;
		machine_output.i_dq_A.q = 0.0f;
	}
	dc_voltage = fmaxf(SIM_DC_SUPPLY_V, dc_voltage - (1.0e-4f * (dc_voltage - SIM_DC_SUPPLY_V) / SIM_DC_DECAY_S));
	if (!free_shaft) { dc_voltage = SIM_DC_SUPPLY_V; }
	/* Safe operating region of the bench: error state, as on the hardware. */
	if (control && real && ((dc_voltage > SIM_DC_ERROR_V) || (fabsf(speed_rpm) > SIM_SPEED_ERROR_RPM))) {
		uz_actor_pmsm_replay_stop();
		platform = ERROR_STATE;
	}
	if (outputs.command_valid) {
		written_voltage[0] = outputs.voltage_dq_V[0];
		written_voltage[1] = outputs.voltage_dq_V[1];
	}
	if (outputs.stop_platform) { sim_platform_stop(); }
	++isr_count;
	for (uint32_t i = 0U; i < 4U; ++i) {
		uz_actor_pt1_replay_signals.isr[i] = (float)((isr_count >> (16U * i)) & 0xffffU);
	}
	platform_state = (float)platform;
	for (int i = 0; i < JS_CHANNELS; ++i) { channels[i] = *selected[i]; }
}

/* One TCP frame: `samples` ISRs; like the firmware, each ISR consumes at most one host command.
 * channels is [samples][JS_CHANNELS]; returns the status word of the last ISR. */
uint32_t sim_packet(float *channels, int samples, const uint32_t *ids, const float *values, int commands, int *consumed) {
	int used = 0;
	for (int k = 0; k < samples; ++k) {
		if (used < commands) {
			sim_command(ids[used], values[used]);
			++used;
		}
		sim_isr(&channels[k * JS_CHANNELS]);
	}
	*consumed = used;
	uint32_t status = 0U;
	status |= (platform == IDLE) ? 1U : 0U;
	status |= ((platform == RUNNING) || (platform == CONTROL)) ? 2U : 0U;
	status |= (platform == ERROR_STATE) ? 4U : 0U;
	status |= ((platform == CONTROL) && (plant == UZ_PMSM_REPLAY_PLANT_REAL) && prime_mover_enable) ? (1U << 13) : 0U;
	return status;
}
