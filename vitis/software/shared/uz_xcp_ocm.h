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
#ifndef UZ_XCP_OCM_H
#define UZ_XCP_OCM_H

/**
 * @file uz_xcp_ocm.h
 * @brief XCP logging path: the exchange between the R5 (XCPlite engine) and
 * the A53 (UDP gateway) in OCM banks 2 and 3, and the XCP sizes both cores
 * must agree on.
 *
 * Three rings (uz_ocmRing.h):
 *  - DAQ: R5 control ISR -> A53, XCP DTOs, written by the engine in place
 *  - response: R5 main loop -> A53, command responses and events
 *  - command: A53 receive task -> R5 main loop, command datagrams
 *
 * DAQ and response records are XCP-on-Ethernet transport layer messages as
 * they go on the wire ([dlc][ctr][packet]; the ring header is [dlc][ctr]).
 * The A53 packs them into datagrams and stamps the transport counter in
 * transmission order. A command record is one received UDP datagram (one or
 * more [dlc][ctr][packet] frames).
 *
 * OCM map (banks 2 and 3 = 0xFFFE0000 ... 0xFFFFFFFF, see APU_RPU_shared.h):
 *  - 0xFFFE0000 DAQ records, 112 KB
 *  - 0xFFFFC000 A53 gateway counters (uz_xcp_gateway_diag_slot_t), written by the A53
 *  - 0xFFFFC080 DAQ position lines: producer (R5), consumer (A53)
 *  - 0xFFFFC100 response position lines: producer (R5), consumer (A53)
 *  - 0xFFFFC180 command position lines: producer (A53), consumer (R5)
 *  - 0xFFFFC200 response records, 4 KB
 *  - 0xFFFFD200 command records, 4 KB
 *  - 0xFFFFE200 free up to 0xFFFFFEFF (0xFFFFFF00 is the engine's EPK address)
 *
 * JavaScope uses 0xFFFF0000 instead; the two logging paths are compiled
 * exclusively (uz_logging_path.h). The addresses of the gateway counters are
 * also in CANape/UZ_XCP/uz.A2L (xcp_gw_*), tools/xcp_test/gen_a2l.py and
 * tools/xcp_test/xcp_poll.py: keep them in sync.
 */

#include <stdint.h>
#include "uz_ocmRing.h"

/*----------------------------------------------------------------------------
 * XCP sizes both cores use
 *--------------------------------------------------------------------------*/

/** XCP-on-Ethernet transport layer header [dlc:u16][ctr:u16]. */
#define UZ_XCP_TL_HEADER_BYTES 4U
/** Largest command and response (XCPTL_MAX_CTO_SIZE of the R5 engine). */
#define UZ_XCP_MAX_CTO_BYTES 248U
/** Largest DTO (XCPTL_MAX_DTO_SIZE of the R5 engine, xcplib_r5_cfg.h). */
#define UZ_XCP_MAX_DTO_BYTES 1024U
/**
 * Largest UDP payload the gateway sends and accepts. Below the 1472 bytes a
 * 1500-byte MTU allows without IP fragmentation; why not 1472: see
 * uz_xcp_gateway.c.
 */
#define UZ_XCP_DATAGRAM_MAX_BYTES 1400U
/**
 * Largest loss one message reports in its transport layer counter field.
 * Messages lost before the A53 stamps the counter (full DAQ ring on the R5,
 * full DAQ queue on the A53) are reported by the next message that goes out:
 * its counter field carries their number, and the A53 advances the counter
 * by it before stamping, so the master sees a gap of that size. A field of s
 * makes the counter step by s + 1; up to 0x7FFF the step is unambiguous for a
 * master that judges steps within half the 16-bit range (tools/xcp_test/
 * xcp_poll.py). A larger loss is reported over the following messages.
 */
#define UZ_XCP_CTR_SKIP_MAX 0x7FFEU

/*----------------------------------------------------------------------------
 * OCM map
 *--------------------------------------------------------------------------*/

#define UZ_XCP_OCM_DAQ_RECORDS_ADDR 0xFFFE0000U
#define UZ_XCP_OCM_DAQ_RECORDS_BYTES 0x1C000U /* 112 KB: ~3 ms at 900 B per 25 us */
#define UZ_XCP_OCM_GATEWAY_DIAG_BASE 0xFFFFC000U
#define UZ_XCP_OCM_DAQ_PRODUCER_LINE_ADDR 0xFFFFC080U
#define UZ_XCP_OCM_DAQ_CONSUMER_LINE_ADDR 0xFFFFC0C0U
#define UZ_XCP_OCM_RESPONSE_PRODUCER_LINE_ADDR 0xFFFFC100U
#define UZ_XCP_OCM_RESPONSE_CONSUMER_LINE_ADDR 0xFFFFC140U
#define UZ_XCP_OCM_COMMAND_PRODUCER_LINE_ADDR 0xFFFFC180U
#define UZ_XCP_OCM_COMMAND_CONSUMER_LINE_ADDR 0xFFFFC1C0U
#define UZ_XCP_OCM_RESPONSE_RECORDS_ADDR 0xFFFFC200U
#define UZ_XCP_OCM_RESPONSE_RECORDS_BYTES 0x1000U
#define UZ_XCP_OCM_COMMAND_RECORDS_ADDR 0xFFFFD200U
#define UZ_XCP_OCM_COMMAND_RECORDS_BYTES 0x1000U
#define UZ_XCP_OCM_EPK_ADDR 0xFFFFFF00U

#if (UZ_XCP_OCM_DAQ_RECORDS_ADDR + UZ_XCP_OCM_DAQ_RECORDS_BYTES) > UZ_XCP_OCM_GATEWAY_DIAG_BASE
#error "uz_xcp_ocm.h: the DAQ records overlap the gateway counters"
#endif
#if (UZ_XCP_OCM_COMMAND_RECORDS_ADDR + UZ_XCP_OCM_COMMAND_RECORDS_BYTES) > UZ_XCP_OCM_EPK_ADDR
#error "uz_xcp_ocm.h: the command records reach the EPK address"
#endif
#if (UZ_XCP_TL_HEADER_BYTES + UZ_XCP_MAX_DTO_BYTES) > UZ_XCP_DATAGRAM_MAX_BYTES
#error "uz_xcp_ocm.h: a datagram must hold the largest DTO"
#endif
#if UZ_XCP_TL_HEADER_BYTES != UZ_OCMRING_HEADER_BYTES
#error "uz_xcp_ocm.h: the ring header must be the XCP transport layer header"
#endif

/*----------------------------------------------------------------------------
 * A53 gateway counters, written by the A53 at every IPI. The XCP master reads
 * them by absolute address through the R5 engine (OCM is readable). Words 0
 * and 1 of UZ_XCP_OCM_GATEWAY_DIAG_BASE are reserved.
 *--------------------------------------------------------------------------*/

#define UZ_XCP_OCM_GATEWAY_DIAG_ADDR (UZ_XCP_OCM_GATEWAY_DIAG_BASE + 8U)

/**
 * @brief Word index of each counter at UZ_XCP_OCM_GATEWAY_DIAG_ADDR. The
 * order is part of the A2L and the test tools; append only.
 */
typedef enum
{
    UZ_XCP_GATEWAY_DIAG_RING_RESYNC_COUNT = 0,        /**< DAQ/response ring: corrupt data skipped   */
    UZ_XCP_GATEWAY_DIAG_DAQ_LEVEL_MAX_BYTES,          /**< fullest DAQ ring seen at a drain          */
    UZ_XCP_GATEWAY_DIAG_COMMAND_DROPPED_COUNT,        /**< command ring full: datagram lost          */
    UZ_XCP_GATEWAY_DIAG_DRAIN_CAPPED_COUNT,           /**< per-IPI drain limit hit (rest later)      */
    UZ_XCP_GATEWAY_DIAG_DAQ_QUEUE_DROPPED_COUNT,      /**< DAQ queue full: segment dropped           */
    UZ_XCP_GATEWAY_DIAG_RESPONSE_QUEUE_DROPPED_COUNT, /**< response queue full: response dropped     */
    UZ_XCP_GATEWAY_DIAG_COMMAND_COUNT,                /**< command datagrams handed to the R5        */
    UZ_XCP_GATEWAY_DIAG_DTO_COUNT,                    /**< DTOs taken from the DAQ ring              */
    UZ_XCP_GATEWAY_DIAG_TX_MALFORMED_COUNT,           /**< frame walk failed on transmit             */
    UZ_XCP_GATEWAY_DIAG_RX_MALFORMED_COUNT,           /**< frame walk failed on receive              */
    UZ_XCP_GATEWAY_DIAG_SENDTO_ERROR_COUNT,           /**< transient lwip_sendto failures            */
    UZ_XCP_GATEWAY_DIAG_SENDTO_DROPPED_COUNT,         /**< datagram dropped after the retries        */
    UZ_XCP_GATEWAY_DIAG_IPI_COUNT,                    /**< IPIs handled (A53 liveness)               */
    UZ_XCP_GATEWAY_DIAG_DAQ_QUEUE_LEVEL,              /**< DAQ queue fill (gauge)                    */
    UZ_XCP_GATEWAY_DIAG_MASTER_LOST_COUNT,            /**< sessions closed by the gateway            */
    /* A53 time profile (UZ_XCP_GATEWAY_PROFILE; 0 when off): microsecond sums of
     * the A53 system counter that wrap after ~71 min, so the master uses
     * differences over a run. Read by tools/xcp_test/xcp_poll.py --stress only,
     * not part of the A2L. */
    UZ_XCP_GATEWAY_DIAG_PROFILE_NOW_US,            /**< A53 time base                      */
    UZ_XCP_GATEWAY_DIAG_PROFILE_IDLE_US,           /**< CPU time left to the idle probe    */
    UZ_XCP_GATEWAY_DIAG_PROFILE_IPI_US,            /**< in the IPI handler                 */
    UZ_XCP_GATEWAY_DIAG_PROFILE_IPI_MAX_US,        /**< longest IPI handler, last second   */
    UZ_XCP_GATEWAY_DIAG_PROFILE_DRAIN_US,          /**< DAQ ring -> segments copy          */
    UZ_XCP_GATEWAY_DIAG_PROFILE_ENQUEUE_US,        /**< segments -> queue (FromISR copies) */
    UZ_XCP_GATEWAY_DIAG_PROFILE_SEGMENT_COUNT,     /**< segments queued                    */
    UZ_XCP_GATEWAY_DIAG_PROFILE_TX_US,             /**< transmit task: batching + sendto   */
    UZ_XCP_GATEWAY_DIAG_PROFILE_SENDTO_US,         /**< inside lwip_sendto                 */
    UZ_XCP_GATEWAY_DIAG_PROFILE_SENDTO_CALL_COUNT, /**< lwip_sendto calls                  */
    UZ_XCP_GATEWAY_DIAG_PROFILE_TX_KIB,            /**< datagram bytes handed to lwIP, KiB */
    UZ_XCP_GATEWAY_DIAG_PROFILE_SENDTO_MAX_US,     /**< longest sendto, last second        */
    /* Counters appended after the profile (append only). */
    UZ_XCP_GATEWAY_DIAG_DAQ_QUEUE_DROPPED_DTO_COUNT, /**< DTOs in the dropped DAQ segments */
    UZ_XCP_GATEWAY_DIAG_SLOT_COUNT
} uz_xcp_gateway_diag_slot_t;

_Static_assert((UZ_XCP_OCM_GATEWAY_DIAG_ADDR + (4U * (uint32_t)UZ_XCP_GATEWAY_DIAG_SLOT_COUNT)) <= UZ_XCP_OCM_DAQ_PRODUCER_LINE_ADDR,
               "uz_xcp_ocm.h: the gateway counters overlap the ring position lines");

/*----------------------------------------------------------------------------
 * The three rings
 *--------------------------------------------------------------------------*/

/**
 * @brief The rings as one core sees them (ring objects of that core).
 */
typedef struct
{
    uz_ocmRing_t *daq;      /**< R5 control ISR -> A53 */
    uz_ocmRing_t *response; /**< R5 main loop -> A53   */
    uz_ocmRing_t *command;  /**< A53 -> R5 main loop   */
} uz_xcp_rings_t;

/**
 * @brief Creates the ring objects of the calling core for the three rings at
 * their OCM addresses. No shared memory is touched; each core then starts its
 * side of every ring (uz_ocmRing_start_producer(), uz_ocmRing_start_consumer()).
 * Call once.
 *
 * @return The three rings
 */
uz_xcp_rings_t uz_xcp_ocm_init_rings(void);

#endif /* UZ_XCP_OCM_H */
