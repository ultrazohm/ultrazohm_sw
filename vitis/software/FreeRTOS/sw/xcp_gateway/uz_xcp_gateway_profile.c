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
#include "uz_xcp_gateway_profile.h"

#include "uz_logging_path.h"
#if UZ_XCP_ENABLE && UZ_XCP_GATEWAY_PROFILE
#include "FreeRTOS.h"
#include "task.h"
#include "xparameters.h" /* XPAR_CPU_CORTEXA53_0_TIMESTAMP_CLK_FREQ */
#include "uz_xcp_ocm.h"  /* UZ_XCP_GATEWAY_DIAG_PROFILE_* */
#include "../../uz/uz_HAL.h"

/* Time base: the system counter CNTPCT_EL0 (33.3 MHz here, 30 ns). */
#define UZ_XCP_GATEWAY_PROFILE_HZ ((uint64_t)XPAR_CPU_CORTEXA53_0_TIMESTAMP_CLK_FREQ)
/* us = ticks * 1e6 / HZ in 32.32 fixed point: no division per IPI. */
#define UZ_XCP_GATEWAY_PROFILE_US_PER_TICK_Q32 ((1000000ULL << 32U) / UZ_XCP_GATEWAY_PROFILE_HZ)
/* Idle probe: a gap of more than ~1 us between two counter reads means the
 * probe was preempted; such a gap is not idle time. */
#define UZ_XCP_GATEWAY_PROFILE_IDLE_GAP_TICKS ((UZ_XCP_GATEWAY_PROFILE_HZ / 1000000U) + 1U)

/* Maximum per one-second window; the mirror shows the last full window (a
 * running maximum could only grow, and the master cannot reset it). */
typedef struct
{
    uint64_t window_start;
    uint64_t current;
    volatile uint64_t last;
} uz_xcp_gateway_profile_max_t;

/* Sums in counter ticks with one writer each. 64-bit loads and stores are
 * single-copy atomic on AArch64, so the IPI handler may mirror what a task
 * writes. Converted to microseconds only for the mirror. */
typedef struct
{
    volatile uint64_t idle_ticks;            /* writer: idle probe task */
    volatile uint64_t ipi_ticks;             /* writer: IPI handler     */
    volatile uint64_t drain_ticks;           /* writer: IPI handler     */
    volatile uint64_t enqueue_ticks;         /* writer: IPI handler     */
    volatile uint32_t segments;              /* writer: IPI handler     */
    uz_xcp_gateway_profile_max_t ipi_max;    /* writer: IPI handler     */
    volatile uint64_t tx_ticks;              /* writer: transmit task   */
    volatile uint64_t sendto_ticks;          /* writer: transmit task   */
    volatile uint32_t sendto_calls;          /* writer: transmit task   */
    volatile uint64_t tx_bytes;              /* writer: transmit task   */
    uz_xcp_gateway_profile_max_t sendto_max; /* writer: transmit task   */
} uz_xcp_gateway_profile_t;

static uz_xcp_gateway_profile_t profile = {0};

static uint32_t uz_xcp_gateway_profile_ticks_to_us(uint64_t ticks);
static void uz_xcp_gateway_profile_update_max(uz_xcp_gateway_profile_max_t *max, uint64_t now, uint64_t duration);
static void uz_xcp_gateway_profile_idle_probe_task(void *argument);

void uz_xcp_gateway_profile_init(void)
{
    profile.ipi_max.window_start = uz_xcp_gateway_profile_now();
    profile.sendto_max.window_start = profile.ipi_max.window_start;
    /* Diagnostics only: without the probe the profile just shows no idle time. */
    (void)xTaskCreate(uz_xcp_gateway_profile_idle_probe_task, "xcp_gw_idle", configMINIMAL_STACK_SIZE, NULL,
                      tskIDLE_PRIORITY, NULL);
}

void uz_xcp_gateway_profile_count_segment(void)
{
    profile.segments++;
}

void uz_xcp_gateway_profile_add_drain(uint64_t drain_ticks, uint64_t enqueue_ticks)
{
    profile.enqueue_ticks += enqueue_ticks;
    profile.drain_ticks += drain_ticks - enqueue_ticks;
}

void uz_xcp_gateway_profile_add_ipi(uint64_t start_ticks)
{
    const uint64_t end_ticks = uz_xcp_gateway_profile_now();
    profile.ipi_ticks += end_ticks - start_ticks;
    uz_xcp_gateway_profile_update_max(&profile.ipi_max, end_ticks, end_ticks - start_ticks);
}

void uz_xcp_gateway_profile_add_batching(uint64_t start_ticks)
{
    profile.tx_ticks += uz_xcp_gateway_profile_now() - start_ticks;
}

void uz_xcp_gateway_profile_add_sendto(uint64_t start_ticks, bool sent, uint32_t datagram_bytes)
{
    const uint64_t end_ticks = uz_xcp_gateway_profile_now();
    const uint64_t duration = end_ticks - start_ticks;
    profile.sendto_ticks += duration;
    profile.tx_ticks += duration;
    profile.sendto_calls++;
    uz_xcp_gateway_profile_update_max(&profile.sendto_max, end_ticks, duration);
    if (sent)
    {
        profile.tx_bytes += datagram_bytes;
    }
}

void uz_xcp_gateway_profile_publish(volatile uint32_t *mirror)
{
    uz_assert_not_NULL(mirror);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_NOW_US] = uz_xcp_gateway_profile_ticks_to_us(uz_xcp_gateway_profile_now());
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_IDLE_US] = uz_xcp_gateway_profile_ticks_to_us(profile.idle_ticks);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_IPI_US] = uz_xcp_gateway_profile_ticks_to_us(profile.ipi_ticks);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_IPI_MAX_US] = uz_xcp_gateway_profile_ticks_to_us(profile.ipi_max.last);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_DRAIN_US] = uz_xcp_gateway_profile_ticks_to_us(profile.drain_ticks);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_ENQUEUE_US] = uz_xcp_gateway_profile_ticks_to_us(profile.enqueue_ticks);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_SEGMENT_COUNT] = profile.segments;
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_TX_US] = uz_xcp_gateway_profile_ticks_to_us(profile.tx_ticks);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_SENDTO_US] = uz_xcp_gateway_profile_ticks_to_us(profile.sendto_ticks);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_SENDTO_CALL_COUNT] = profile.sendto_calls;
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_TX_KIB] = (uint32_t)(profile.tx_bytes >> 10U);
    mirror[UZ_XCP_GATEWAY_DIAG_PROFILE_SENDTO_MAX_US] = uz_xcp_gateway_profile_ticks_to_us(profile.sendto_max.last);
}

/* ticks * US_PER_TICK_Q32 >> 32, split into the upper and the lower 32 bits
 * of ticks so that no product exceeds 64 bits (US_PER_TICK_Q32 < 2^28). The
 * result wraps after ~71 min; the master uses differences over a run. */
static uint32_t uz_xcp_gateway_profile_ticks_to_us(uint64_t ticks)
{
    const uint64_t upper = ticks >> 32U;
    const uint64_t lower = ticks & 0xFFFFFFFFULL;
    const uint64_t microseconds = (upper * UZ_XCP_GATEWAY_PROFILE_US_PER_TICK_Q32) +
                                  ((lower * UZ_XCP_GATEWAY_PROFILE_US_PER_TICK_Q32) >> 32U);
    return ((uint32_t)microseconds);
}

static void uz_xcp_gateway_profile_update_max(uz_xcp_gateway_profile_max_t *max, uint64_t now, uint64_t duration)
{
    if ((now - max->window_start) >= UZ_XCP_GATEWAY_PROFILE_HZ)
    {
        max->last = max->current;
        max->current = 0U;
        max->window_start = now;
    }
    if (duration > max->current)
    {
        max->current = duration;
    }
}

/* Runs at the idle priority (the FreeRTOS idle task yields to it,
 * configIDLE_SHOULD_YIELD): only when no task and no interrupt wants the CPU.
 * Sums the time between back-to-back counter reads. */
static void uz_xcp_gateway_profile_idle_probe_task(void *argument)
{
    (void)argument;
    uint64_t last = uz_xcp_gateway_profile_now();
    for (;;)
    {
        const uint64_t now = uz_xcp_gateway_profile_now();
        const uint64_t gap = now - last;
        if (gap <= UZ_XCP_GATEWAY_PROFILE_IDLE_GAP_TICKS)
        {
            profile.idle_ticks += gap;
        }
        last = now;
    }
}

#endif /* UZ_XCP_ENABLE && UZ_XCP_GATEWAY_PROFILE */
