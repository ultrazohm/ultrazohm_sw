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
#include "uz_xcp.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include <stdbool.h>
#include <stddef.h>
#include "uz_xcp_daq.h"
#include "uz_xcp_memory.h"
#include "uz_xcp_platform.h"
#include "uz_xcp_profile.h"
#include "uz_xcp_transport.h"
#include "uz_xcp_ocm.h"
#include "../uz_HAL.h"
#include "../uz_SystemTime/uz_SystemTime.h"
#include "../../include/isr.h" /* UZ_PWM_FREQUENCY, Interrupt_ISR_freq_factor */
#include "../../include/isr_diag.h"
#include "../../third_party/xcplite/xcplite.h"

/* Project name and EPK the engine reports (GET_ID). The A2L has no EPK. */
#define UZ_XCP_PROJECT_NAME "UltraZohm_XCP"
#define UZ_XCP_EPK "1.0"

/* Event channel of the control-ISR event; the slices follow in the order of
 * uz_xcp_daq.c. The numbers are fixed in CANape/UZ_XCP/uz.A2L. */
#define UZ_XCP_CONTROL_EVENT_CHANNEL 0U

/* Memory the R5 maps (lscript.ld MEMORY), the only memory the master may read. */
#define UZ_XCP_ATCM_START 0x00000000U
#define UZ_XCP_ATCM_END 0x00010000U
#define UZ_XCP_BTCM_START 0x00020000U
#define UZ_XCP_BTCM_END 0x00030000U
#define UZ_XCP_DDR_START 0x40000000U
#define UZ_XCP_DDR_END 0x47FF0000U
#define UZ_XCP_OCM_START 0xFFFC0000U
#define UZ_XCP_OCM_END 0x100000000ULL

/* DAQ budget: an XCP master can ask for more DAQ than the R5 can sample in the
 * control ISR. At 40 kHz the main loop starved from ~2800 B per cycle, and at
 * 3125 B the STOP command never ran (sweep 2026-11-27). The default, 50 MB/s
 * (400 Mbit/s) spread over the control cycles, is 1250 B per cycle at 40 kHz
 * and 5000 B at 10 kHz: about 5 us of the 25 us at 40 kHz (~1.5 us per cycle +
 * ~0.5 us per further ODT + ~2.2 us per KB), and inside what the A53 carried
 * without loss (1350 B per cycle at 40 kHz). */
#ifndef UZ_XCP_DAQ_BUDGET_BYTES_PER_S
#define UZ_XCP_DAQ_BUDGET_BYTES_PER_S 50000000U
#endif

/* Linker symbols of the data sections (lscript.ld): the writable memory.
 * Only their addresses are used. */
extern uint8_t __data_start;
extern uint8_t __data_end;
extern uint8_t __sdata_start;
extern uint8_t __sdata_end;
extern uint8_t __sbss_start;
extern uint8_t __sbss_end;
extern uint8_t __bss_start__;
extern uint8_t __bss_end__;

/* Measurement variables. The XCP master reads them by address (A2L, tools/
 * xcp_test), so they are volatile: the master accesses them without the
 * compiler knowing. static: no other file uses them. They stay at file scope
 * although most are used in one function only (MISRA 8.9): a function-scope
 * static gets a compiler-made symbol name, and the master finds them by name. */
// cppcheck-suppress-begin misra-c2012-8.9
static volatile uint32_t uz_xcp_control_cycle_count = 0U;  /**< control cycles with DAQ events triggered */
static volatile uint32_t uz_xcp_write_denied_count = 0U;   /**< DOWNLOAD / SHORT_DOWNLOAD refused by the write check */
static volatile uint32_t uz_xcp_main_loop_gap_max_us = 0U; /**< worst gap between two uz_xcp_process_commands() calls, counted in whole control periods */
static volatile uint32_t uz_xcp_daq_budget_bytes = 0U;     /**< DAQ budget per control cycle; writable, a master may raise it */
static volatile uint32_t uz_xcp_daq_requested_bytes = 0U;  /**< worst control cycle of the last DAQ start request */
static volatile uint32_t uz_xcp_daq_refused_count = 0U;    /**< DAQ starts refused with ERR_DAQ_CONFIG */
// cppcheck-suppress-end misra-c2012-8.9

typedef struct
{
    bool is_ready;
    tXcpEventId control_event;
    tXcpEventId slice_events[UZ_XCP_DAQ_SLICE_COUNT];
    uint32_t isr_period_us;
    uint32_t last_isr_count;     /* main loop: ISR count at the previous call */
    bool main_loop_seen;
} uz_xcp_t;

static uz_xcp_t self = {0};

static uint32_t uz_xcp_get_isr_frequency_Hz(void);
static void uz_xcp_init_memory_gate(void);
static void uz_xcp_create_daq_events(uint32_t isr_frequency_Hz);
static void uz_xcp_sample_daq_events(uint64_t cycle_start_ticks);
static void uz_xcp_update_main_loop_health(void);
static uint8_t uz_xcp_check_memory_access(uint8_t extension, uint32_t address, uint8_t size);
static bool uz_xcp_connect(uint8_t mode);
static uint8_t uz_xcp_start_daq(void);
static void uz_xcp_stop_daq(void);

void uz_xcp_init(void)
{
    uz_assert_false(self.is_ready);
    const uint32_t isr_frequency_Hz = uz_xcp_get_isr_frequency_Hz();
    uz_assert(isr_frequency_Hz > 0U);
    self.isr_period_us = 1000000U / isr_frequency_Hz;
    uz_xcp_daq_budget_bytes = UZ_XCP_DAQ_BUDGET_BYTES_PER_S / isr_frequency_Hz;
    uz_xcp_platform_enable_cpu_cycles();
    uz_xcp_init_memory_gate();
    uz_xcp_daq_init(isr_frequency_Hz);
    uz_xcp_transport_init(isr_frequency_Hz);
    ApplXcpSetBaseAddr(NULL); /* XCP address = R5 address */
    ApplXcpRegisterCheckCallback(uz_xcp_check_memory_access);
    ApplXcpRegisterConnectCallback(uz_xcp_connect);
    ApplXcpRegisterStartDaqCallback(uz_xcp_start_daq);
    ApplXcpRegisterStopDaqCallback(uz_xcp_stop_daq);
    const bool engine_ready = XcpInit(UZ_XCP_PROJECT_NAME, UZ_XCP_EPK, XCP_MODE_LOCAL);
    uz_assert(engine_ready);
    XcpStart(queueInit(0U), false);
    uz_xcp_create_daq_events(isr_frequency_Hz);
    uz_xcp_profile_init();
    self.is_ready = true;
}

void uz_xcp_trigger_daq_events(void)
{
    if (self.is_ready)
    {
        uz_xcp_profile_daq_cycle_t profile = {0};
        uz_xcp_profile_begin_daq_cycle(&profile);
        uz_xcp_control_cycle_count++;
        /* Every sample of this cycle carries the cycle's start, the timer value
         * uz_SystemTime_ISR_Tic() latched at ISR entry (the DAQ clock). */
        uz_xcp_sample_daq_events(uz_SystemTime_GetIsrStartTicks());
        uz_xcp_profile_mark_sampled(&profile);
        uz_xcp_transport_daq_cycle_t transport_cycle = {0};
        uz_xcp_transport_end_daq_cycle(&transport_cycle);
        uz_xcp_profile_end_daq_cycle(&profile, &transport_cycle);
    }
}

void uz_xcp_process_commands(void)
{
    if (self.is_ready)
    {
        uz_xcp_update_main_loop_health();
        const uint32_t start_cycles = uz_xcp_platform_read_cpu_cycles();
        const uint32_t executed = uz_xcp_transport_execute_commands();
        if (executed != 0U)
        {
            uz_xcp_profile_add_commands(start_cycles, executed);
        }
    }
}

/*----------------------------------------------------------------------------
 * Engine hooks (xcplib_r5_cfg.h)
 *--------------------------------------------------------------------------*/

/* XCP_MTA_WRITE_CHECK: every DOWNLOAD / SHORT_DOWNLOAD, after the read check
 * has accepted the address. */
uint8_t uz_xcp_check_write(uint32_t address, uint8_t size)
{
#if UZ_XCP_READ_ONLY
    const bool writable = false;
    (void)address;
    (void)size;
#else
    const bool writable = uz_xcp_memory_is_writable(address, size);
#endif
    uint8_t result = CRC_CMD_OK;
    if (!writable)
    {
        uz_xcp_write_denied_count++;
        result = CRC_WRITE_PROTECTED;
    }
    return (result);
}

/* XCP_DAQ_START_CHECK: before DAQ starts, refuse what the worst control cycle
 * could not carry. */
uint8_t uz_xcp_check_daq_start(void)
{
    uz_xcp_daq_load_t load = {.control_cycle_bytes = XcpGetDaqEventLoad(self.control_event, NULL)};
    for (uint32_t i = 0U; i < UZ_XCP_DAQ_SLICE_COUNT; i++)
    {
        load.slice_bytes[i] = XcpGetDaqEventLoad(self.slice_events[i], NULL);
    }
    const uint32_t worst_cycle_bytes = uz_xcp_daq_get_worst_cycle_bytes(&load);
    uz_xcp_daq_requested_bytes = worst_cycle_bytes;
    uint8_t result = CRC_CMD_OK;
    if (worst_cycle_bytes > uz_xcp_daq_budget_bytes)
    {
        uz_xcp_daq_refused_count++;
        result = CRC_DAQ_CONFIG;
    }
    return (result);
}

/*----------------------------------------------------------------------------
 * Internal
 *--------------------------------------------------------------------------*/

/* Same expression as Global_Data.av.isr_samplerate_s in main.c. */
static uint32_t uz_xcp_get_isr_frequency_Hz(void)
{
    return ((uint32_t)((UZ_PWM_FREQUENCY * Interrupt_ISR_freq_factor) / INTERRUPT_ADC_TO_ISR_RATIO_USER_CHOICE));
}

static void uz_xcp_init_memory_gate(void)
{
    const uz_xcp_memory_regions_t readable = {
        .regions = {{.start = UZ_XCP_ATCM_START, .end = UZ_XCP_ATCM_END},
                    {.start = UZ_XCP_BTCM_START, .end = UZ_XCP_BTCM_END},
                    {.start = UZ_XCP_DDR_START, .end = UZ_XCP_DDR_END},
                    {.start = UZ_XCP_OCM_START, .end = UZ_XCP_OCM_END}},
        .count = 4U};
    // cppcheck-suppress misra-c2012-11.4 //. the gate compares addresses with the linker's section bounds
    const uz_xcp_memory_regions_t writable = {
        .regions = {{.start = (uintptr_t)&__data_start, .end = (uintptr_t)&__data_end},
                    {.start = (uintptr_t)&__sdata_start, .end = (uintptr_t)&__sdata_end},
                    {.start = (uintptr_t)&__sbss_start, .end = (uintptr_t)&__sbss_end},
                    {.start = (uintptr_t)&__bss_start__, .end = (uintptr_t)&__bss_end__}},
        .count = 4U};
    uz_xcp_memory_init(&readable, &writable);
}

/* Event channels follow the creation order and the A2L has them fixed: a
 * shifted number would move every signal to another raster, so it asserts. */
static void uz_xcp_create_daq_events(uint32_t isr_frequency_Hz)
{
    self.control_event = XcpCreateEvent("DAQ_R5", 1000000000U / isr_frequency_Hz, 0U);
    uz_assert(self.control_event == UZ_XCP_CONTROL_EVENT_CHANNEL);
    for (uint32_t i = 0U; i < UZ_XCP_DAQ_SLICE_COUNT; i++)
    {
        self.slice_events[i] = XcpCreateEvent(uz_xcp_daq_get_slice_name(i), uz_xcp_daq_get_slice_period_ns(i), 0U);
        uz_assert(self.slice_events[i] == (UZ_XCP_CONTROL_EVENT_CHANNEL + 1U + i));
    }
}

/* The engine writes the DTOs of every running DAQ list on an event straight
 * into the DAQ ring. An event without a running list costs only a check. */
static void uz_xcp_sample_daq_events(uint64_t cycle_start_ticks)
{
    const uint32_t diag_start = uz_isr_diag_read_cycles();
    uz_xcp_transport_begin_daq_cycle();
    XcpEventAt(self.control_event, cycle_start_ticks);
    const uint32_t diag_control_event = uz_isr_diag_read_cycles();
    const uint32_t due_slices = uz_xcp_daq_advance_slices();
    for (uint32_t i = 0U; i < UZ_XCP_DAQ_SLICE_COUNT; i++)
    {
        if ((due_slices & (1U << i)) != 0U)
        {
            XcpEventAt(self.slice_events[i], cycle_start_ticks);
        }
    }
    uz_isr_diag_set_xcp_split(diag_control_event - diag_start, uz_isr_diag_read_cycles() - diag_control_event);
}

/* Once per control period: measure the main-loop gap, and drop the cached copy
 * of the A53 gateway counters. The A53 rewrites them at every IPI and the
 * master reads them through this core, which would otherwise keep serving its
 * cached copy. This core never writes them, so invalidating loses nothing. */
static void uz_xcp_update_main_loop_health(void)
{
    /* Low word: one load cannot tear against the ISR's 64-bit increment, and
     * differences modulo 2^32 stay valid. */
    const uint32_t isr_count = (uint32_t)uz_SystemTime_GetInterruptCounter();
    if (self.main_loop_seen)
    {
        const uint32_t gap_us = (isr_count - self.last_isr_count) * self.isr_period_us;
        if (gap_us > uz_xcp_main_loop_gap_max_us)
        {
            uz_xcp_main_loop_gap_max_us = gap_us;
        }
    }
    if (isr_count != self.last_isr_count)
    {
        // cppcheck-suppress misra-c2012-11.6 //. the gateway counters are at a fixed OCM address
        uz_ocmRing_invalidate_cache((const volatile void *)UZ_XCP_OCM_GATEWAY_DIAG_BASE, 8U + (4U * (uint32_t)UZ_XCP_GATEWAY_DIAG_COUNT));
    }
    self.last_isr_count = isr_count;
    self.main_loop_seen = true; /* the boot-to-first-call gap is not a loop-health signal */
}

/* Read gate (ApplXcpRegisterCheckCallback): SET_MTA, every DAQ entry at DAQ
 * start, and every MTA access (XCP_ENABLE_MTA_RANGE_CHECK). Only absolute
 * addressing maps to R5 memory: ext 0 (ABS, the A2L's mode) and 0xFE (PTR,
 * what SET_MTA converts ABS into). Every other extension must be refused here
 * for DAQ entries, or the engine would index its base-pointer array with it
 * inside ISR_Control. */
static uint8_t uz_xcp_check_memory_access(uint8_t extension, uint32_t address, uint8_t size)
{
    const uint8_t extension_absolute = XCP_ADDR_EXT_ABS;
    const uint8_t extension_pointer = XCP_ADDR_EXT_PTR;
    const bool absolute = (extension == extension_absolute) || (extension == extension_pointer);
    uint8_t result = CRC_ACCESS_DENIED;
    if (absolute && uz_xcp_memory_is_readable(address, size))
    {
        result = CRC_CMD_OK;
    }
    return (result);
}

/* Engine callbacks at CONNECT and at DAQ start and stop (command context, no
 * DAQ event runs at start and stop): the transport reports every DTO loss in
 * the transport layer counter, within one measurement and one session. */
static bool uz_xcp_connect(uint8_t mode)
{
    (void)mode;
    uz_xcp_transport_connect();
    return (true);
}

static uint8_t uz_xcp_start_daq(void)
{
    uz_xcp_transport_start_daq();
    return (CRC_CMD_OK);
}

static void uz_xcp_stop_daq(void)
{
    uz_xcp_transport_stop_daq();
}
#endif /* UZ_XCP_ENABLE */
