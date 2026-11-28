/******************************************************************************
 * Copyright 2024 Eyke Liegmann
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
#include "../include/isr_diag.h"

#if UZ_ISR_DIAG
#include <stdbool.h>
#include "../uz/uz_SystemTime/uz_SystemTime.h"

/* Measurement variable: tools/xcp_test/isr_jitter.py reads it by address and
 * writes pmu_events, hence volatile. */
static volatile uz_isr_diag_t uz_isr_diag = {.pmu_events = UZ_ISR_DIAG_PMU_EVENTS_DEFAULT};

typedef struct
{
    uint32_t entry_cycles;
    uint32_t tic_end_cycles;
    uint32_t sections_start_cycles;
    uint32_t section_end_cycles[UZ_ISR_DIAG_SECTION_COUNT];
    uint32_t pmu_start[UZ_ISR_DIAG_PMU_COUNT];
    bool pmu_valid;
    uint32_t xcp_control_event_cycles;
    uint32_t xcp_slice_cycles;
} uz_isr_diag_cycle_t;

static uz_isr_diag_cycle_t cycle = {0};
static uint32_t pmu_events_applied = 0xFFFFFFFFU; /* programs the PMU events in the first ISR */
static volatile uz_isr_diag_main_phase_t main_phase = UZ_ISR_DIAG_MAIN_OTHER;

static void uz_isr_diag_pmu_select(uint32_t counter);
static uint32_t uz_isr_diag_pmu_read(uint32_t counter);
static void uz_isr_diag_pmu_program(uint32_t events);
static uint16_t uz_isr_diag_saturate_u16(uint32_t value);

/* Cycle counter (every cycle) and event counters 0..2 on. uz_xcp_init()
 * enables the cycle counter as well; both only set bits. */
void uz_isr_diag_init(void)
{
    uint32_t pmcr = 0U;
    __asm__ volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(pmcr));
    pmcr |= 1U;          /* E: counters on */
    pmcr &= ~(1U << 3U); /* D: count every cycle, not every 64th */
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 0" ::"r"(pmcr));
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 1" ::"r"((1UL << 31U) | ((1UL << UZ_ISR_DIAG_PMU_COUNT) - 1UL))); /* PMCNTENSET */
    __asm__ volatile("isb" ::: "memory");
}

void uz_isr_diag_enter(void)
{
    cycle.entry_cycles = uz_isr_diag_read_cycles();
}

void uz_isr_diag_begin_sections(void)
{
    cycle.tic_end_cycles = uz_isr_diag_read_cycles();
    uz_isr_diag.entry_main_phase = (uint8_t)main_phase;
    const uint32_t events = uz_isr_diag.pmu_events;
    cycle.pmu_valid = (events == pmu_events_applied);
    if (!cycle.pmu_valid)
    {
        uz_isr_diag_pmu_program(events);
        pmu_events_applied = events;
    }
    for (uint32_t i = 0U; i < UZ_ISR_DIAG_PMU_COUNT; i++)
    {
        cycle.pmu_start[i] = uz_isr_diag_pmu_read(i);
    }
    cycle.xcp_control_event_cycles = 0U;
    cycle.xcp_slice_cycles = 0U;
    cycle.sections_start_cycles = uz_isr_diag_read_cycles(); /* after the PMU reads */
}

void uz_isr_diag_end_section(uz_isr_diag_section_t section)
{
    cycle.section_end_cycles[section] = uz_isr_diag_read_cycles();
}

/* Publishes this cycle; the DAQ sample of the next cycle carries it. */
void uz_isr_diag_exit(void)
{
    const uint32_t end_cycles = uz_isr_diag_read_cycles();
    volatile uz_isr_diag_record_t *const record = &uz_isr_diag.last;
    record->seq = (uint32_t)uz_SystemTime_GetInterruptCounter();
    record->tic = uz_isr_diag_saturate_u16(cycle.tic_end_cycles - cycle.entry_cycles);
    record->adc = uz_isr_diag_saturate_u16(cycle.section_end_cycles[UZ_ISR_DIAG_SECTION_ADC] - cycle.sections_start_cycles);
    record->encoder = uz_isr_diag_saturate_u16(cycle.section_end_cycles[UZ_ISR_DIAG_SECTION_ENCODER] - cycle.section_end_cycles[UZ_ISR_DIAG_SECTION_ADC]);
    record->pwm = uz_isr_diag_saturate_u16(cycle.section_end_cycles[UZ_ISR_DIAG_SECTION_PWM] - cycle.section_end_cycles[UZ_ISR_DIAG_SECTION_ENCODER]);
    record->xcp = uz_isr_diag_saturate_u16(end_cycles - cycle.section_end_cycles[UZ_ISR_DIAG_SECTION_PWM]);
    record->xcp_base = uz_isr_diag_saturate_u16(cycle.xcp_control_event_cycles);
    record->xcp_slices = uz_isr_diag_saturate_u16(cycle.xcp_slice_cycles);
    record->total = uz_isr_diag_saturate_u16(end_cycles - cycle.entry_cycles);
    for (uint32_t i = 0U; i < UZ_ISR_DIAG_PMU_COUNT; i++)
    {
        uint16_t count = 0xFFFFU;
        if (cycle.pmu_valid)
        {
            count = uz_isr_diag_saturate_u16(uz_isr_diag_pmu_read(i) - cycle.pmu_start[i]);
        }
        record->pmu[i] = count;
    }
}

void uz_isr_diag_set_main_phase(uz_isr_diag_main_phase_t phase)
{
    main_phase = phase;
}

void uz_isr_diag_set_xcp_split(uint32_t control_event_cycles, uint32_t slice_cycles)
{
    cycle.xcp_control_event_cycles = control_event_cycles;
    cycle.xcp_slice_cycles = slice_cycles;
}

static void uz_isr_diag_pmu_select(uint32_t counter)
{
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 5" ::"r"(counter) : "memory"); /* PMSELR */
    __asm__ volatile("isb" ::: "memory");
}

static uint32_t uz_isr_diag_pmu_read(uint32_t counter)
{
    uint32_t count = 0U;
    uz_isr_diag_pmu_select(counter);
    __asm__ volatile("mrc p15, 0, %0, c9, c13, 2" : "=r"(count)::"memory"); /* PMXEVCNTR */
    return (count);
}

static void uz_isr_diag_pmu_program(uint32_t events)
{
    for (uint32_t i = 0U; i < UZ_ISR_DIAG_PMU_COUNT; i++)
    {
        uz_isr_diag_pmu_select(i);
        __asm__ volatile("mcr p15, 0, %0, c9, c13, 1" ::"r"((events >> (8U * i)) & 0xFFU) : "memory"); /* PMXEVTYPER */
    }
    __asm__ volatile("isb" ::: "memory");
}

static uint16_t uz_isr_diag_saturate_u16(uint32_t value)
{
    uint16_t saturated = 0xFFFFU;
    if (value <= 0xFFFFU)
    {
        saturated = (uint16_t)value;
    }
    return (saturated);
}
#endif /* UZ_ISR_DIAG */
