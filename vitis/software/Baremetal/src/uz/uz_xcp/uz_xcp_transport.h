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
#ifndef UZ_XCP_TRANSPORT_H
#define UZ_XCP_TRANSPORT_H

/**
 * @file uz_xcp_transport.h
 * @brief XCP transport layer of the R5 on the OCM rings (single-instance
 * module, part of uz_xcp). It implements the engine's transmit queue
 * (queue.h) and transport layer (xcptl.h) functions:
 *  - while the control ISR samples DAQ (uz_xcp_transport_begin_daq_cycle()
 *    to uz_xcp_transport_end_daq_cycle()), the engine writes its DTOs
 *    straight into the DAQ ring,
 *  - otherwise (command context) responses and events go into the response
 *    ring and are signalled to the A53 at once.
 * Each ring has exactly one producer and one consumer, so nothing is locked.
 *
 * DTOs lost because the DAQ ring is full are reported to the master as a gap
 * in the transport layer counter: the next DTO carries their number in its
 * counter field, and the A53 advances the counter by it (UZ_XCP_CTR_SKIP_MAX).
 */

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Takes over the R5 side of the three rings (empty, whichever core
 * comes first) and sets how often the A53 is told about DAQ data.
 *
 * @param isr_frequency_Hz Rate of ISR_Control, > 0
 */
void uz_xcp_transport_init(uint32_t isr_frequency_Hz);

/**
 * @brief Result of one DAQ cycle.
 */
typedef struct
{
    uint32_t published_bytes;   /**< bytes published in this cycle                   */
    uint32_t publish_cycles;    /**< CPU cycles of the publish (cache clean, position) */
    uint32_t daq_notifications; /**< DAQ notifications sent to the A53 so far          */
} uz_xcp_transport_daq_cycle_t;

/**
 * @brief Starts a DAQ cycle: the engine's queue writes into the DAQ ring until
 * uz_xcp_transport_end_daq_cycle(). Call in the control ISR before the DAQ
 * events.
 */
void uz_xcp_transport_begin_daq_cycle(void);

/**
 * @brief Ends a DAQ cycle: routes the engine's queue back to the response
 * ring, makes the DTOs of this cycle visible to the A53 (one cache clean for
 * all of them) and signals the A53 if enough data, or old enough data, waits
 * (one interrupt per control cycle would cost the A53 too much at 40 kHz).
 *
 * @param cycle Result of this cycle
 */
void uz_xcp_transport_end_daq_cycle(uz_xcp_transport_daq_cycle_t *cycle);

/**
 * @brief Executes the command datagrams the A53 has handed over. A command
 * runs only when the response ring has room for its response; otherwise the
 * datagram waits for the next call.
 *
 * @return Number of commands executed
 */
uint32_t uz_xcp_transport_execute_commands(void);

/**
 * @brief Counts DTOs the engine skipped after the DAQ ring refused a DTO of
 * the same DAQ list (engine hook XCP_DAQ_LOST, control ISR). They are
 * reported to the master like the refused DTO.
 * @param dtos Skipped DTOs
 */
void uz_xcp_transport_add_lost_dtos(uint16_t dtos);

/**
 * @brief DAQ starts (engine callback, no DAQ event runs): losses not reported
 * yet belong to an earlier measurement and are forgotten.
 */
void uz_xcp_transport_start_daq(void);

/**
 * @brief DAQ stopped (engine callback, no DAQ event runs): the DTO losses
 * that no DTO has reported yet are reported by the next response, so that
 * the master sees the losses at the end of a measurement as well.
 */
void uz_xcp_transport_stop_daq(void);

/**
 * @brief A master connects (engine callback): losses of an earlier session
 * are forgotten.
 */
void uz_xcp_transport_connect(void);

#endif /* UZ_XCP_TRANSPORT_H */
