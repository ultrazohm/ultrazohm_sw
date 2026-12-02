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
#ifndef UZ_XCP_PROFILE_H
#define UZ_XCP_PROFILE_H

/**
 * @file uz_xcp_profile.h
 * @brief Transport profile of the R5 XCP slave (UZ_XCP_PROFILE, uz_xcp.h):
 * CPU time of the DAQ sampling and publishing in the control ISR and of the
 * command execution in the main loop. The sums are in uz_xcp_profile, which the
 * XCP master reads (tools/xcp_test/xcp_poll.py --stress). With UZ_XCP_PROFILE
 * 0 every function here is empty.
 */

#include <stdint.h>
#include "uz_xcp.h" /* UZ_XCP_PROFILE */
#include "uz_xcp_platform.h"
#include "uz_xcp_transport.h"

/**
 * @brief Layout of uz_xcp_profile, version 3, 88 bytes, little endian.
 * *_cpu_cycles are R5 CPU cycles (cpu_frequency_Hz per second), isr_time_ns
 * comes from uz_SystemTime. All values count from the last reset: the master
 * writes 1 to reset, the next control cycle clears everything.
 * tools/xcp_test/xcp_poll.py (PROF_FMT, PROF_FIELDS) reads this layout: keep
 * both in sync.
 */
typedef struct
{
    uint32_t version;                  /**<  0  3                                              */
    uint32_t cpu_frequency_Hz;         /**<  4  R5 clock                                       */
    uint32_t reset;                    /**<  8  write 1 to clear                               */
    uint32_t daq_cycle_count;          /**< 12  DAQ cycles = control cycles                    */
    uint32_t daq_cycle_cpu_cycles_max; /**< 16  longest DAQ cycle                              */
    uint32_t publish_cpu_cycles_max;   /**< 20  longest publish of one cycle's DTOs            */
    uint32_t daq_notification_count;   /**< 24  DAQ notifications (IPIs) from the control ISR  */
    uint32_t command_count;            /**< 28  commands executed                              */
    uint64_t elapsed_cpu_cycles;       /**< 32  wall time covered                              */
    uint64_t daq_cycle_cpu_cycles;     /**< 40  time in the DAQ cycle, the XCP part of the ISR */
    uint64_t sample_cpu_cycles;        /**< 48  of it: the DAQ events, DTOs into the ring      */
    uint64_t publish_cpu_cycles;       /**< 56  of it: cache clean + write position            */
    uint64_t daq_bytes;                /**< 64  bytes published into the DAQ ring              */
    uint64_t isr_time_ns;              /**< 72  all control-ISR time                           */
    uint64_t command_cpu_cycles;       /**< 80  main loop: command execution, wall             */
} uz_xcp_profile_t;

_Static_assert(sizeof(uz_xcp_profile_t) == 88U, "uz_xcp_profile_t layout changed (xcp_poll.py PROF_FMT)");
_Static_assert(__builtin_offsetof(uz_xcp_profile_t, elapsed_cpu_cycles) == 32U, "uz_xcp_profile_t layout changed (xcp_poll.py PROF_FMT)");

/**
 * @brief Time stamps of one DAQ cycle (control ISR).
 */
typedef struct
{
    uint32_t start_cycles;   /**< before the DAQ events */
    uint32_t sampled_cycles; /**< after the DAQ events  */
} uz_xcp_profile_daq_cycle_t;

#if UZ_XCP_PROFILE

/**
 * @brief Starts the profile (sets the time base).
 */
void uz_xcp_profile_init(void);

/**
 * @brief Stamps the start of a DAQ cycle and clears the sums if the master
 * asked for it.
 *
 * @param cycle Time stamps of this cycle
 */
void uz_xcp_profile_begin_daq_cycle(uz_xcp_profile_daq_cycle_t *cycle);

/**
 * @brief Stamps the end of the DAQ events.
 *
 * @param cycle Time stamps of this cycle
 */
static inline void uz_xcp_profile_mark_sampled(uz_xcp_profile_daq_cycle_t *cycle)
{
    cycle->sampled_cycles = uz_xcp_platform_read_cpu_cycles();
}

/**
 * @brief Adds a DAQ cycle to the sums.
 *
 * @param cycle Time stamps of this cycle
 * @param transport_cycle Publish result of this cycle
 */
void uz_xcp_profile_end_daq_cycle(const uz_xcp_profile_daq_cycle_t *cycle, const uz_xcp_transport_daq_cycle_t *transport_cycle);

/**
 * @brief Adds a main-loop pass that executed commands.
 *
 * @param start_cycles Cycle count when the pass started
 * @param commands Commands executed in the pass
 */
void uz_xcp_profile_add_commands(uint32_t start_cycles, uint32_t commands);

#else

static inline void uz_xcp_profile_init(void)
{
}

static inline void uz_xcp_profile_begin_daq_cycle(uz_xcp_profile_daq_cycle_t *cycle)
{
    (void)cycle;
}

static inline void uz_xcp_profile_mark_sampled(uz_xcp_profile_daq_cycle_t *cycle)
{
    (void)cycle;
}

static inline void uz_xcp_profile_end_daq_cycle(const uz_xcp_profile_daq_cycle_t *cycle, const uz_xcp_transport_daq_cycle_t *transport_cycle)
{
    (void)cycle;
    (void)transport_cycle;
}

static inline void uz_xcp_profile_add_commands(uint32_t start_cycles, uint32_t commands)
{
    (void)start_cycles;
    (void)commands;
}

#endif /* UZ_XCP_PROFILE */

#endif /* UZ_XCP_PROFILE_H */
