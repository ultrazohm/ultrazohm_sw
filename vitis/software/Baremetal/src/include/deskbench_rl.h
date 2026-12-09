#pragma once

#include "../globalData.h"
#include "uz_platform_state_machine.h"

/**
 * @brief Reinforcement-learning current control of the DUT M2.
 *
 * Advances the PMSM episode sequencer by one control interval. In control_mode_m12_rl it drives
 * the M2 inverter with the actor command while an episode runs and keeps it tristated otherwise;
 * in control_mode_rl_swmodel the actor works on the software model and no inverter is touched.
 * A trip of the sequencer requests the platform stop.
 *
 * Call it once per ISR after uz_pmsm_control_sample_duty of M2 (it uses the M2 angle, speed and
 * dq currents of that call) and before the PWM duty cycles are written.
 *
 * @param data Pointer to the global data of the test bench.
 * @param current_state Platform state of this ISR.
 */
void deskbench_rl_update(DS_Data *data, platform_state_t current_state);
