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
#ifndef UZ_XCP_DAQ_H
#define UZ_XCP_DAQ_H

/**
 * @file uz_xcp_daq.h
 * @brief DAQ rasters of the R5 XCP slave (single-instance module, part of
 * uz_xcp): the time slices daq_1ms ... daq_1s derived from the control-ISR
 * rate, and the DAQ budget, i.e. how many transport bytes the worst control
 * cycle produces.
 *
 * Slice i fires when (cycle + i) is a multiple of its divider. Every divider
 * is a multiple of the cycles per millisecond, so two slices never fire in the
 * same cycle once a millisecond has at least UZ_XCP_DAQ_SLICE_COUNT cycles.
 */

#include <stdint.h>

/** Number of time slices (daq_1ms, daq_10ms, daq_100ms, daq_1s). */
#define UZ_XCP_DAQ_SLICE_COUNT 4U

/**
 * @brief Transport bytes per control cycle of every DAQ event, as the engine
 * reports them (XcpGetDaqEventLoad).
 */
typedef struct
{
    uint32_t control_cycle_bytes;                       /**< DAQ_R5, every control cycle */
    uint32_t slice_bytes[UZ_XCP_DAQ_SLICE_COUNT];       /**< each time slice when it fires */
} uz_xcp_daq_load_t;

/**
 * @brief Derives the slice dividers from the control-ISR rate and restarts the
 * slice counters. A rate below 1 kHz gives one cycle per millisecond (slow but
 * sane rasters). Rates that are not a multiple of 1 kHz make the slices drift
 * (12.5 kHz: "1 ms" = 12 cycles = 0.96 ms); the time stamps stay exact.
 *
 * @param isr_frequency_Hz Rate of ISR_Control, > 0
 */
void uz_xcp_daq_init(uint32_t isr_frequency_Hz);

/**
 * @brief Advances the slice counters by one control cycle.
 *
 * @return Bit i is set if slice i is due in this cycle
 */
uint32_t uz_xcp_daq_advance_slices(void);

/**
 * @brief Name of a time slice, as in the A2L (EVENT name).
 *
 * @param slice 0 ... UZ_XCP_DAQ_SLICE_COUNT - 1
 * @return Name, e.g. "daq_1ms"
 */
const char *uz_xcp_daq_get_slice_name(uint32_t slice);

/**
 * @brief Nominal period of a time slice, for GET_DAQ_EVENT_INFO.
 *
 * @param slice 0 ... UZ_XCP_DAQ_SLICE_COUNT - 1
 * @return Period in ns
 */
uint32_t uz_xcp_daq_get_slice_period_ns(uint32_t slice);

/**
 * @brief Transport bytes of the worst control cycle: DAQ_R5 plus the largest
 * slice if slices never coincide, otherwise plus all slices.
 *
 * @param load Bytes of every event
 * @return Bytes of the worst control cycle
 */
uint32_t uz_xcp_daq_get_worst_cycle_bytes(const uz_xcp_daq_load_t *load);

#endif /* UZ_XCP_DAQ_H */
