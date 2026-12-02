/******************************************************************************
 * Copyright 2026 Eyke Aufderheide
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
 * See the License for the specific language governing permissions and
 * limitations under the License.
 ******************************************************************************/
#include "uz_xcp_profile.h"

#include "uz_logging_path.h"
#if UZ_XCP_ENABLE && UZ_XCP_PROFILE
#include <stddef.h>
#include "xparameters.h" /* XPAR_CPU_CORTEXR5_0_CPU_CLK_FREQ_HZ */
#include "../uz_HAL.h"
#include "../uz_SystemTime/uz_SystemTime.h"

/* Measurement variable, read by the XCP master by address (tools/xcp_test/
 * xcp_poll.py --stress), hence volatile. */
static volatile uz_xcp_profile_t uz_xcp_profile = {.version = 3U, .cpu_frequency_Hz = XPAR_CPU_CORTEXR5_0_CPU_CLK_FREQ_HZ};

typedef struct
{
    uint32_t last_cycles;            /* end of the previous DAQ cycle              */
    uint32_t last_daq_notifications; /* DAQ notifications after the previous cycle */
    uint32_t daq_notifications_base; /* DAQ notifications at the last reset        */
} uz_xcp_profile_state_t;

static uz_xcp_profile_state_t state = {0};

static void uz_xcp_profile_clear(uint32_t now_cycles);

void uz_xcp_profile_init(void)
{
    state.last_cycles = uz_xcp_platform_read_cpu_cycles();
}

void uz_xcp_profile_begin_daq_cycle(uz_xcp_profile_daq_cycle_t *cycle)
{
    uz_assert_not_NULL(cycle);
    cycle->start_cycles = uz_xcp_platform_read_cpu_cycles();
    if (uz_xcp_profile.reset != 0U)
    {
        uz_xcp_profile_clear(cycle->start_cycles);
    }
}

void uz_xcp_profile_end_daq_cycle(const uz_xcp_profile_daq_cycle_t *cycle, const uz_xcp_transport_daq_cycle_t *transport_cycle)
{
    uz_assert_not_NULL(cycle);
    uz_assert_not_NULL(transport_cycle);
    const uint32_t end_cycles = uz_xcp_platform_read_cpu_cycles();
    const uint32_t cycle_cycles = end_cycles - cycle->start_cycles;
    uz_xcp_profile.daq_cycle_count++;
    uz_xcp_profile.daq_cycle_cpu_cycles += cycle_cycles;
    if (cycle_cycles > uz_xcp_profile.daq_cycle_cpu_cycles_max)
    {
        uz_xcp_profile.daq_cycle_cpu_cycles_max = cycle_cycles;
    }
    uz_xcp_profile.sample_cpu_cycles += cycle->sampled_cycles - cycle->start_cycles;
    if (transport_cycle->published_bytes != 0U)
    {
        uz_xcp_profile.publish_cpu_cycles += transport_cycle->publish_cycles;
        uz_xcp_profile.daq_bytes += transport_cycle->published_bytes;
        if (transport_cycle->publish_cycles > uz_xcp_profile.publish_cpu_cycles_max)
        {
            uz_xcp_profile.publish_cpu_cycles_max = transport_cycle->publish_cycles;
        }
    }
    state.last_daq_notifications = transport_cycle->daq_notifications;
    uz_xcp_profile.daq_notification_count = transport_cycle->daq_notifications - state.daq_notifications_base;
    uz_xcp_profile.elapsed_cpu_cycles += (uint64_t)(end_cycles - state.last_cycles); /* differences: no 8.6 s wrap */
    state.last_cycles = end_cycles;
    /* Run time of the previous ISR_Control (uz_SystemTime Tic/Toc). */
    const float isr_execution_time_ns = uz_SystemTime_GetIsrExectionTimeInUs() * 1000.0f;
    uz_xcp_profile.isr_time_ns += (uint64_t)isr_execution_time_ns;
}

void uz_xcp_profile_add_commands(uint32_t start_cycles, uint32_t commands)
{
    uz_xcp_profile.command_count += commands;
    uz_xcp_profile.command_cpu_cycles += (uint64_t)(uz_xcp_platform_read_cpu_cycles() - start_cycles);
}

static void uz_xcp_profile_clear(uint32_t now_cycles)
{
    uz_xcp_profile.reset = 0U;
    uz_xcp_profile.daq_cycle_count = 0U;
    uz_xcp_profile.daq_cycle_cpu_cycles_max = 0U;
    uz_xcp_profile.publish_cpu_cycles_max = 0U;
    uz_xcp_profile.daq_notification_count = 0U;
    uz_xcp_profile.command_count = 0U;
    uz_xcp_profile.elapsed_cpu_cycles = 0U;
    uz_xcp_profile.daq_cycle_cpu_cycles = 0U;
    uz_xcp_profile.sample_cpu_cycles = 0U;
    uz_xcp_profile.publish_cpu_cycles = 0U;
    uz_xcp_profile.daq_bytes = 0U;
    uz_xcp_profile.isr_time_ns = 0U;
    uz_xcp_profile.command_cpu_cycles = 0U;
    state.last_cycles = now_cycles;
    state.daq_notifications_base = state.last_daq_notifications;
}
#endif /* UZ_XCP_ENABLE && UZ_XCP_PROFILE */
