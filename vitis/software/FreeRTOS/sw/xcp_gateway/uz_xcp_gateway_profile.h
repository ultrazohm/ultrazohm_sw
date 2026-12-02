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
#ifndef UZ_XCP_GATEWAY_PROFILE_H
#define UZ_XCP_GATEWAY_PROFILE_H

/**
 * @file uz_xcp_gateway_profile.h
 * @brief A53 time profile of the XCP gateway (part of uz_xcp_gateway): time in
 * the IPI handler (ring copy, queue copies), in the transmit task and in
 * lwip_sendto, plus an idle probe task at the idle priority. Measured with the
 * A53 system counter and mirrored with the gateway counters (uz_xcp_ocm.h,
 * UZ_XCP_GATEWAY_DIAG_PROFILE_*) for tools/xcp_test/xcp_poll.py --stress.
 * Costs a few counter reads per IPI and per datagram; the probe only uses CPU
 * time nothing else wants.
 *
 * With UZ_XCP_GATEWAY_PROFILE 0 every hook is an empty inline function and the
 * profile slots of the mirror are not written.
 */

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief 1 (default): profile on. 0: off.
 */
#ifndef UZ_XCP_GATEWAY_PROFILE
#define UZ_XCP_GATEWAY_PROFILE 1
#endif

#if UZ_XCP_GATEWAY_PROFILE

/**
 * @brief Reads the A53 system counter (CNTPCT_EL0), the profile time base.
 * The same in every task and ISR.
 *
 * @return Counter ticks
 */
static inline uint64_t uz_xcp_gateway_profile_now(void)
{
    uint64_t ticks = 0U;
    __asm volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(ticks)::"memory");
    return (ticks);
}

/**
 * @brief Starts the one-second maximum windows and the idle probe task. Call
 * once from uz_xcp_gateway_init().
 */
void uz_xcp_gateway_profile_init(void);

/**
 * @brief Counts one DAQ segment handed to the DAQ queue (queued or dropped).
 * IPI handler only.
 */
void uz_xcp_gateway_profile_count_segment(void);

/**
 * @brief Adds one DAQ drain. IPI handler only.
 *
 * @param drain_ticks Whole drain: ring -> segments -> queue
 * @param enqueue_ticks Of it: segments -> queue (FromISR copies)
 */
void uz_xcp_gateway_profile_add_drain(uint64_t drain_ticks, uint64_t enqueue_ticks);

/**
 * @brief Adds one IPI handler run and updates its maximum. IPI handler only.
 *
 * @param start_ticks uz_xcp_gateway_profile_now() at the start of the handler
 */
void uz_xcp_gateway_profile_add_ipi(uint64_t start_ticks);

/**
 * @brief Adds the batching time of one datagram. Transmit task only.
 *
 * @param start_ticks uz_xcp_gateway_profile_now() before the first frame was taken
 */
void uz_xcp_gateway_profile_add_batching(uint64_t start_ticks);

/**
 * @brief Adds one lwip_sendto call and updates its maximum. Transmit task only.
 *
 * @param start_ticks uz_xcp_gateway_profile_now() before the call
 * @param sent true if the datagram was handed to lwIP
 * @param datagram_bytes Size of the datagram
 */
void uz_xcp_gateway_profile_add_sendto(uint64_t start_ticks, bool sent, uint32_t datagram_bytes);

/**
 * @brief Writes the profile slots of the gateway counter mirror (not cleaned
 * from the cache here). IPI handler only.
 *
 * @param mirror The counter mirror at UZ_XCP_OCM_GATEWAY_DIAG_ADDR
 */
void uz_xcp_gateway_profile_publish(volatile uint32_t *mirror);

#else

static inline uint64_t uz_xcp_gateway_profile_now(void)
{
    return (0U);
}

static inline void uz_xcp_gateway_profile_init(void)
{
}

static inline void uz_xcp_gateway_profile_count_segment(void)
{
}

static inline void uz_xcp_gateway_profile_add_drain(uint64_t drain_ticks, uint64_t enqueue_ticks)
{
    (void)drain_ticks;
    (void)enqueue_ticks;
}

static inline void uz_xcp_gateway_profile_add_ipi(uint64_t start_ticks)
{
    (void)start_ticks;
}

static inline void uz_xcp_gateway_profile_add_batching(uint64_t start_ticks)
{
    (void)start_ticks;
}

static inline void uz_xcp_gateway_profile_add_sendto(uint64_t start_ticks, bool sent, uint32_t datagram_bytes)
{
    (void)start_ticks;
    (void)sent;
    (void)datagram_bytes;
}

static inline void uz_xcp_gateway_profile_publish(volatile uint32_t *mirror)
{
    (void)mirror;
}

#endif /* UZ_XCP_GATEWAY_PROFILE */

#endif /* UZ_XCP_GATEWAY_PROFILE_H */
