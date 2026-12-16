#include "../include/deskbench_rl.h"
#include "../uz/uz_global_configuration.h"
#if UZ_PT1_REPLAY == 1U
#include <stdint.h>
#include "../include/uz_platform_state_machine.h"
#include "../uz/uz_HAL.h"
#include "../uz/uz_SystemTime/uz_SystemTime.h"
#include "../uz/uz_Space_Vector_Modulation/uz_space_vector_modulation.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pt1_replay.h"
#include "../uz/uz_exported_actor/examples/uz_actor_pmsm_replay.h"

#define DESKBENCH_RL_ISR_COUNTER_LIMBS 4U
#define DESKBENCH_RL_BITS_PER_LIMB 16U
// The machines are coupled face to face: the DUT turns against the prime mover.
#define DESKBENCH_RL_DUT_SPEED_PER_PRIME_MOVER_SPEED (-1.0f)

static struct uz_actor_pmsm_replay_inputs deskbench_rl_read_inputs(const DS_Data *data, bool dut_enabled);
static void deskbench_rl_publish_isr_counter(void);

struct deskbench_rl_command deskbench_rl_step(const DS_Data *data, bool dut_enabled)
{
    uz_assert_not_NULL(data);
    // The DUT is off by tristate in the same ISR that detects a trip: release_pwm is already false then.
    const struct uz_actor_pmsm_replay_outputs outputs = uz_actor_pmsm_replay_step(deskbench_rl_read_inputs(data, dut_enabled));
    struct deskbench_rl_command command = {
        .duty_cycle = {.DutyCycle_A = 0.5f, .DutyCycle_B = 0.5f, .DutyCycle_C = 0.5f},
        .release_pwm = outputs.release_pwm};
    if (outputs.command_valid)
    {
        // Same actuation as FOC: measured DC-link voltage and delay-compensated angle. The duty cycle
        // written in this ISR switches in the next PWM period, which is the one-step delay of the
        // actor. The sequencer issues no command below its minimum DC-link voltage.
        const uz_3ph_dq_t voltage_dq_V = {.d = outputs.voltage_dq_V[0], .q = outputs.voltage_dq_V[1], .zero = 0.0f};
        command.duty_cycle = uz_Space_Vector_Modulation(voltage_dq_V, data->av.dut_measurements.v_dc_in_V,
                                                        uz_pmsm_control_get_actual_data(data->objects.dut)->theta_el_advanced);
    }
    if (outputs.stop_platform)
    {
        // Overcurrent, phase-current sum, DC-link over- or undervoltage: normal platform stop.
        ultrazohm_state_machine_set_stop(true);
    }
    deskbench_rl_publish_isr_counter();
    return command;
}

static struct uz_actor_pmsm_replay_inputs deskbench_rl_read_inputs(const DS_Data *data, bool dut_enabled)
{
    const struct uz_pmsm_actual_data *dut = uz_pmsm_control_get_actual_data(data->objects.dut);
    const struct uz_pmsm_measurement_values *measurements = &data->av.dut_measurements;
    const struct uz_actor_pmsm_replay_inputs inputs = {
        .plant = (data->av.dut_backend == DUT_BACKEND_RL_REAL) ? UZ_PMSM_REPLAY_PLANT_REAL : UZ_PMSM_REPLAY_PLANT_NONE,
        .control_state = dut_enabled,
        .inverter_enabled = dut_enabled,
        .prime_mover_enabled = data->av.rl_prime_mover_active,
        // The end value of the speed ramp: an episode starts when the shaft has reached it.
        .speed_reference_rpm = DESKBENCH_RL_DUT_SPEED_PER_PRIME_MOVER_SPEED * data->rasv.speed_ref_rpm_prime_mover,
        .current_dq_A = {dut->i_dq_in_A.d, dut->i_dq_in_A.q},
        .current_abc_A = {measurements->i_abc_in_A.a, measurements->i_abc_in_A.b, measurements->i_abc_in_A.c},
        .speed_rpm = dut->speed_in_rpm,
        .dc_voltage_V = measurements->v_dc_in_V};
    return inputs;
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
