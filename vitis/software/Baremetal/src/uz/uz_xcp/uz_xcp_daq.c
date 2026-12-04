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
#include "uz_xcp_daq.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include <stdbool.h>
#include "../uz_HAL.h"

typedef struct
{
    const char *name;
    uint32_t period_ns;
    uint32_t milliseconds;
} uz_xcp_daq_slice_t;

/* The names are the EVENT names of the A2L (CANape/UZ_XCP/uz.A2L, gen_a2l.py). */
static const uz_xcp_daq_slice_t slices[UZ_XCP_DAQ_SLICE_COUNT] = {
    {.name = "daq_1ms", .period_ns = 1000000U, .milliseconds = 1U},
    {.name = "daq_10ms", .period_ns = 10000000U, .milliseconds = 10U},
    {.name = "daq_100ms", .period_ns = 100000000U, .milliseconds = 100U},
    {.name = "daq_1s", .period_ns = 1000000000U, .milliseconds = 1000U},
};

typedef struct
{
    uint32_t cycles_per_ms;
    uint32_t dividers[UZ_XCP_DAQ_SLICE_COUNT];
    uint32_t counters[UZ_XCP_DAQ_SLICE_COUNT];
} uz_xcp_daq_schedule_t;

static uz_xcp_daq_schedule_t schedule = {0};

void uz_xcp_daq_init(uint32_t isr_frequency_Hz)
{
    uz_assert(isr_frequency_Hz > 0U);
    schedule.cycles_per_ms = isr_frequency_Hz / 1000U;
    if (schedule.cycles_per_ms == 0U)
    {
        schedule.cycles_per_ms = 1U;
    }
    for (uint32_t i = 0U; i < UZ_XCP_DAQ_SLICE_COUNT; i++)
    {
        schedule.dividers[i] = slices[i].milliseconds * schedule.cycles_per_ms;
        schedule.counters[i] = i; /* staggered: bounds the DAQ payload of one cycle */
    }
}

uint32_t uz_xcp_daq_advance_slices(void)
{
    uint32_t due = 0U;
    for (uint32_t i = 0U; i < UZ_XCP_DAQ_SLICE_COUNT; i++)
    {
        schedule.counters[i]++;
        if (schedule.counters[i] >= schedule.dividers[i])
        {
            schedule.counters[i] = 0U;
            due |= (1U << i);
        }
    }
    return (due);
}

const char *uz_xcp_daq_get_slice_name(uint32_t slice)
{
    uz_assert(slice < UZ_XCP_DAQ_SLICE_COUNT);
    return (slices[slice].name);
}

uint32_t uz_xcp_daq_get_slice_period_ns(uint32_t slice)
{
    uz_assert(slice < UZ_XCP_DAQ_SLICE_COUNT);
    return (slices[slice].period_ns);
}

uint32_t uz_xcp_daq_get_worst_cycle_bytes(const uz_xcp_daq_load_t *load)
{
    uz_assert_not_NULL(load);
    uint32_t largest_slice_bytes = 0U;
    uint32_t all_slice_bytes = 0U;
    for (uint32_t i = 0U; i < UZ_XCP_DAQ_SLICE_COUNT; i++)
    {
        all_slice_bytes += load->slice_bytes[i];
        if (load->slice_bytes[i] > largest_slice_bytes)
        {
            largest_slice_bytes = load->slice_bytes[i];
        }
    }
    const bool slices_never_coincide = (schedule.cycles_per_ms >= UZ_XCP_DAQ_SLICE_COUNT);
    uint32_t worst_cycle_bytes = load->control_cycle_bytes + all_slice_bytes;
    if (slices_never_coincide)
    {
        worst_cycle_bytes = load->control_cycle_bytes + largest_slice_bytes;
    }
    return (worst_cycle_bytes);
}
#endif /* UZ_XCP_ENABLE */
