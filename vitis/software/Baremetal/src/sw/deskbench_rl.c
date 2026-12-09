#include "../include/deskbench_rl.h"
#include "../uz/uz_global_configuration.h"
#if UZ_PT1_REPLAY == 1U
#include <stdbool.h>
#include <stdint.h>
#include "../uz/uz_HAL.h"
#include "../uz/uz_SystemTime/uz_SystemTime.h"
#include "../uz/uz_Space_Vector_Modulation/uz_space_vector_modulation.h"
#include "../uz/uz_Transformation/uz_Transformation.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pmsm_replay.h"
#include "../IP_Cores/uz_PWM_SS_2L/uz_PWM_SS_2L.h"

#define DESKBENCH_RL_ISR_COUNTER_LIMBS 4U
#define DESKBENCH_RL_BITS_PER_LIMB 16U
// M1 and M2 are coupled face to face: the DUT turns against the prime mover.
#define DESKBENCH_RL_DUT_SPEED_PER_PRIME_MOVER_SPEED (-1.0f)

static enum uz_actor_pmsm_replay_plant deskbench_rl_get_plant(enum control_mode_t control_mode);
static float deskbench_rl_get_dut_speed_reference_rpm(const DS_Data *data, enum uz_actor_pmsm_replay_plant plant);
static struct uz_actor_pmsm_replay_inputs deskbench_rl_read_inputs(const DS_Data *data, bool is_control_state);
static void deskbench_rl_drive_dut(DS_Data *data, struct uz_actor_pmsm_replay_outputs outputs);
static void deskbench_rl_publish_isr_counter(void);

void deskbench_rl_update(DS_Data *data, platform_state_t current_state)
{
    uz_assert_not_NULL(data);
    const bool is_control_state = (current_state == control_state);
    const struct uz_actor_pmsm_replay_inputs inputs = deskbench_rl_read_inputs(data, is_control_state);
    const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(inputs);
    if ((inputs.plant == UZ_PMSM_REPLAY_PLANT_REAL) && is_control_state)
    {
        deskbench_rl_drive_dut(data, outputs);
    }
    if (outputs.stop_platform)
    {
        // Overcurrent, phase-current sum or DC-link undervoltage: normal platform stop.
        ultrazohm_state_machine_set_stop(true);
    }
    deskbench_rl_publish_isr_counter();
}

static enum uz_actor_pmsm_replay_plant deskbench_rl_get_plant(enum control_mode_t control_mode)
{
    enum uz_actor_pmsm_replay_plant plant = UZ_PMSM_REPLAY_PLANT_NONE;
    if (control_mode == control_mode_m12_rl)
    {
        plant = UZ_PMSM_REPLAY_PLANT_REAL;
    }
    else if (control_mode == control_mode_rl_swmodel)
    {
        plant = UZ_PMSM_REPLAY_PLANT_SWMODEL;
    }
    else
    {
        // The FOC, manual and double-pulse modes do not use the actor.
    }
    return plant;
}

// Speed the DUT has when the prime mover follows its reference. The software model has no
// prime mover: there the reference is the speed of the model itself.
static float deskbench_rl_get_dut_speed_reference_rpm(const DS_Data *data, enum uz_actor_pmsm_replay_plant plant)
{
    float speed_reference_rpm = data->m1_prime_mover_n_ref_rpm;
    if (plant == UZ_PMSM_REPLAY_PLANT_REAL)
    {
        speed_reference_rpm = DESKBENCH_RL_DUT_SPEED_PER_PRIME_MOVER_SPEED * data->m1_prime_mover_n_ref_rpm;
    }
    return speed_reference_rpm;
}

static struct uz_actor_pmsm_replay_inputs deskbench_rl_read_inputs(const DS_Data *data, bool is_control_state)
{
    const struct uz_pmsm_actual_data *m2_actual_data = data->objects.m2_actual_data;
    const enum uz_actor_pmsm_replay_plant plant = deskbench_rl_get_plant(data->control_mode);
    const struct uz_actor_pmsm_replay_inputs inputs = {
        .plant = plant,
        .control_state = is_control_state,
        .inverter_enabled = data->d2_inverter_enable,
        .prime_mover_enabled = data->d1_inverter_enable,
        .speed_reference_rpm = deskbench_rl_get_dut_speed_reference_rpm(data, plant),
        .current_dq_A = {m2_actual_data->i_dq_in_A.d, m2_actual_data->i_dq_in_A.q},
        .current_abc_A = {data->av.m2_measurements.i_abc_in_A.a, data->av.m2_measurements.i_abc_in_A.b, data->av.m2_measurements.i_abc_in_A.c},
        .speed_rpm = m2_actual_data->speed_in_rpm,
        .dc_voltage_V = data->av.m2_measurements.v_dc_in_V};
    return inputs;
}

static void deskbench_rl_drive_dut(DS_Data *data, struct uz_actor_pmsm_replay_outputs outputs)
{
    // The DUT is off by tristate, never by duty cycle 0: the duty cycle of the disabled M2 FOC
    // controller is 0 (low side on), which short-circuits the machine while the prime mover turns it.
    // In the ISR that detects a trip, release_pwm is already false, so the block is tristated here.
    const bool tristate = !outputs.release_pwm;
    uz_PWM_SS_2L_set_tristate(data->objects.project_wizard_pwm_2l_1, tristate, tristate, tristate);
    if (outputs.command_valid)
    {
        // Same actuation as FOC: measured DC-link voltage and delay-compensated angle. The duty cycle
        // written in this ISR switches in the next PWM period, which is the one-step delay of the
        // actor. The sequencer issues no command below its minimum DC-link voltage.
        const uz_3ph_dq_t voltage_dq_V = {.d = outputs.voltage_dq_V[0], .q = outputs.voltage_dq_V[1], .zero = 0.0f};
        const struct uz_DutyCycle_t duty_cycle = uz_Space_Vector_Modulation(voltage_dq_V, data->av.m2_measurements.v_dc_in_V, data->objects.m2_actual_data->theta_el_advanced);
        data->rasv.pwm_2L_1_halfBridgeDutyCycle_1 = duty_cycle.DutyCycle_A;
        data->rasv.pwm_2L_1_halfBridgeDutyCycle_2 = duty_cycle.DutyCycle_B;
        data->rasv.pwm_2L_1_halfBridgeDutyCycle_3 = duty_cycle.DutyCycle_C;
    }
}

static void deskbench_rl_publish_isr_counter(void)
{
    // ISR number as 16-bit limbs that are exact in float; the host uses it to prove that the
    // recording of an episode has no missing ISR.
    const uint64_t isr_count = uz_SystemTime_GetInterruptCounter();
    const uint64_t limb_mask = 0xffffU;
    for (uint32_t i = 0U; i < DESKBENCH_RL_ISR_COUNTER_LIMBS; i++)
    {
        const uint32_t shift = DESKBENCH_RL_BITS_PER_LIMB * i;
        const uint64_t limb = (isr_count >> shift) & limb_mask;
        uz_actor_pt1_replay_signals.isr[i] = (float)limb;
    }
}
#endif
