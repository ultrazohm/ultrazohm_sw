#pragma once

#include <stdbool.h>
#include "../globalData.h"

/** What the RL actor wants from the DUT inverter in this ISR. */
struct deskbench_rl_command
{
    struct uz_DutyCycle_t duty_cycle; /**< Duty cycles of the DUT, 0.5 without a valid command */
    bool release_pwm;                 /**< true: the PWM of the DUT switches. false: tristate */
};

/**
 * @brief Reinforcement-learning current control of the DUT (backend DUT_BACKEND_RL_REAL).
 *
 * Advances the PMSM episode sequencer by one control interval and returns the command of the actor
 * for the DUT inverter; deskbench_step applies it. A trip of the sequencer requests the platform stop.
 *
 * Called once per ISR by deskbench_step, after uz_pmsm_control_sample_duty of both machines: it uses
 * the DUT angle, speed and dq currents of that call.
 *
 * @param data Pointer to the global data of the test bench.
 * @param dut_enabled The RL backend is active, the platform is in control state and both machines are
 *                    inside their safe operating area. false ends a running episode.
 * @return struct deskbench_rl_command Command for the DUT inverter.
 */
struct deskbench_rl_command deskbench_rl_step(const DS_Data *data, bool dut_enabled);
