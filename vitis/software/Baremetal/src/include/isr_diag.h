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
#ifndef ISR_DIAG_H_
#define ISR_DIAG_H_

/**
 * @file isr_diag.h
 * @brief Timing diagnostics of ISR_Control, per control cycle (development
 * tool, off by default).
 *
 * With UZ_ISR_DIAG 1, ISR_Control splits its run time into sections with the
 * R5 cycle counter (2 ns at 500 MHz) and counts up to three CPU events with
 * the performance monitor (PMU) over the ISR. At the end of every ISR the
 * record of that cycle is published in uz_isr_diag.last, so a DAQ list on
 * DAQ_R5 samples the record of the PREVIOUS cycle, the same cycle as
 * timingR5.isr_execution_time_us. uz_isr_diag.entry_main_phase tells what the
 * main loop was doing when the CURRENT cycle's interrupt arrived; it explains
 * a late ISR start. tools/xcp_test/isr_jitter.py records and evaluates these
 * values.
 *
 * The PMU events are selected by uz_isr_diag.pmu_events (byte i = event of
 * counter i, see xpm_counter.h of the BSP); the master may write it while the
 * application runs, the ISR applies a change at its next start. The counts of
 * that one cycle are then invalid (0xFFFF).
 *
 * With UZ_ISR_DIAG 0 every function here is empty and costs nothing.
 */

#include <stdint.h>

/**
 * @brief 1: measure every control cycle. Costs 0.7 to 0.9 us per ISR (bench
 * 2026-11-24, 40 kHz), so the execution time it reports is that much longer
 * than without it. 0: no diagnostics (default).
 */
#ifndef UZ_ISR_DIAG
#define UZ_ISR_DIAG 0
#endif

#define UZ_ISR_DIAG_PMU_COUNT 3U

/**
 * @brief Default PMU events: instruction-cache misses (0x01), data-cache
 * misses (0x03), external memory requests (0x43: cache line fills, uncached
 * and device accesses such as the AXI registers in the PL).
 */
#define UZ_ISR_DIAG_PMU_EVENTS_DEFAULT 0x00430301U

/**
 * @brief What the main loop does (uz_isr_diag.entry_main_phase). Values 1, 3
 * and 4 belonged to the former main-loop exchange; recordings of older
 * firmware may contain them.
 */
typedef enum
{
    UZ_ISR_DIAG_MAIN_OTHER = 0,       /**< state machine, loop, waiting for a command */
    UZ_ISR_DIAG_MAIN_XCP_COMMANDS = 2 /**< uz_xcp_process_commands() executes commands */
} uz_isr_diag_main_phase_t;

/**
 * @brief Sections of ISR_Control between uz_isr_diag_begin_sections() and
 * uz_isr_diag_exit().
 */
typedef enum
{
    UZ_ISR_DIAG_SECTION_ADC = 0, /**< ReadAllADC()                                     */
    UZ_ISR_DIAG_SECTION_ENCODER, /**< update_speed_and_position_of_encoder_on_D5()     */
    UZ_ISR_DIAG_SECTION_PWM,     /**< state machine, control algorithm, duty cycles    */
    UZ_ISR_DIAG_SECTION_COUNT
} uz_isr_diag_section_t;

/**
 * @brief One control cycle, in CPU cycles (2 ns) unless noted. Sections that
 * do not fit 16 bits read 0xFFFF. Read by tools/xcp_test/isr_jitter.py.
 */
typedef struct
{
    uint32_t seq;        /**< low word of the ISR count of this cycle */
    uint16_t tic;        /**< ISR_Control entry -> after uz_SystemTime_ISR_Tic() */
    uint16_t adc;        /**< ReadAllADC() */
    uint16_t encoder;    /**< update_speed_and_position_of_encoder_on_D5() */
    uint16_t pwm;        /**< state machine, control algorithm, duty cycles */
    uint16_t xcp;        /**< logging: lifecheck + uz_xcp_trigger_daq_events() (or JavaScope_update()) */
    uint16_t xcp_base;   /**< part of xcp: the DAQ_R5 event */
    uint16_t xcp_slices; /**< part of xcp: the time-slice events daq_1ms ... daq_1s */
    uint16_t total;      /**< ISR_Control entry -> before uz_SystemTime_ISR_Toc() */
    uint16_t pmu[UZ_ISR_DIAG_PMU_COUNT]; /**< event counts after Tic ... before Toc */
    uint16_t reserved;
} uz_isr_diag_record_t;

/**
 * @brief Measurement interface (symbol uz_isr_diag).
 */
typedef struct
{
    uz_isr_diag_record_t last; /**< the previous control cycle, complete */
    uint8_t entry_main_phase;  /**< main loop when this cycle's interrupt arrived */
    uint8_t reserved[3];
    uint32_t pmu_events;       /**< WRITABLE: PMU event of counter i in byte i */
} uz_isr_diag_t;

_Static_assert(sizeof(uz_isr_diag_record_t) == 28U, "uz_isr_diag_record_t layout changed (isr_jitter.py)");
_Static_assert(sizeof(uz_isr_diag_t) == 36U, "uz_isr_diag_t layout changed (isr_jitter.py)");

#if UZ_ISR_DIAG

/**
 * @brief Starts the cycle counter and the PMU event counters. Call once
 * before the control ISR is enabled.
 */
void uz_isr_diag_init(void);

/**
 * @brief Stamps the ISR entry. First call in ISR_Control, right before
 * uz_SystemTime_ISR_Tic().
 */
void uz_isr_diag_enter(void);

/**
 * @brief Stamps the end of uz_SystemTime_ISR_Tic() and starts the PMU counts.
 * Call right after uz_SystemTime_ISR_Tic().
 */
void uz_isr_diag_begin_sections(void);

/**
 * @brief Stamps the end of a section.
 *
 * @param section The section that just ended
 */
void uz_isr_diag_end_section(uz_isr_diag_section_t section);

/**
 * @brief Publishes the record of this cycle. Last call in ISR_Control, right
 * before uz_SystemTime_ISR_Toc().
 */
void uz_isr_diag_exit(void);

/**
 * @brief Tells the diagnostics what the main loop does now.
 *
 * @param phase What the main loop does
 */
void uz_isr_diag_set_main_phase(uz_isr_diag_main_phase_t phase);

/**
 * @brief Splits the logging section of this cycle (uz_xcp).
 *
 * @param control_event_cycles Cycles of the DAQ_R5 event
 * @param slice_cycles Cycles of the time-slice events
 */
void uz_isr_diag_set_xcp_split(uint32_t control_event_cycles, uint32_t slice_cycles);

/**
 * @brief Reads the R5 cycle counter (PMCCNTR). The memory clobber keeps the
 * compiler from moving it across the measured code.
 *
 * @return Current count
 */
static inline uint32_t uz_isr_diag_read_cycles(void)
{
    uint32_t cycles = 0U;
    __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(cycles)::"memory");
    return (cycles);
}

#else

static inline void uz_isr_diag_init(void)
{
}

static inline void uz_isr_diag_enter(void)
{
}

static inline void uz_isr_diag_begin_sections(void)
{
}

static inline void uz_isr_diag_end_section(uz_isr_diag_section_t section)
{
    (void)section;
}

static inline void uz_isr_diag_exit(void)
{
}

static inline void uz_isr_diag_set_main_phase(uz_isr_diag_main_phase_t phase)
{
    (void)phase;
}

static inline void uz_isr_diag_set_xcp_split(uint32_t control_event_cycles, uint32_t slice_cycles)
{
    (void)control_event_cycles;
    (void)slice_cycles;
}

static inline uint32_t uz_isr_diag_read_cycles(void)
{
    return (0U);
}

#endif /* UZ_ISR_DIAG */

#endif /* ISR_DIAG_H_ */
