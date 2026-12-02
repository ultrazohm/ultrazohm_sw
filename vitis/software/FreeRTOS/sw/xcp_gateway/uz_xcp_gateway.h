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
#ifndef UZ_XCP_GATEWAY_H
#define UZ_XCP_GATEWAY_H

/**
 * @file uz_xcp_gateway.h
 * @brief A53 (FreeRTOS/lwIP) gateway of the XCP logging path: moves
 * XCP-on-UDP messages between the XCP master (CANape, xcp_poll.py) and the
 * OCM rings to the XCPlite engine on the R5 (shared/uz_xcp_ocm.h). Selected
 * for both processors by UZ_LOGGING_PATH (shared/uz_logging_path.h).
 */

#include <stdint.h>
#include "FreeRTOS.h"

/**
 * @brief UDP port the gateway listens on (CANape and xcp_poll.py connect here;
 * printed by print_xcp_app_header() in sw/ethernet.c).
 */
#ifndef UZ_XCP_GATEWAY_UDP_PORT
#define UZ_XCP_GATEWAY_UDP_PORT 5556U
#endif

/*
 * Master supervision. UDP has no connection: when CANape crashes or the cable
 * is pulled during a measurement, the R5 keeps sampling and the A53 keeps
 * sending to a dead endpoint until the next power cycle. The gateway therefore
 * closes the session itself (it hands an XCP DISCONNECT to the R5 engine,
 * which stops DAQ, and forgets the master endpoint) when
 *  a) UZ_XCP_GATEWAY_SEND_FAIL_LIMIT datagrams in a row could not be sent even
 *     after the bounded retries (link down, no route) - always active, or
 *  b) DAQ data is flowing but the master has sent nothing for
 *     UZ_XCP_GATEWAY_MASTER_TIMEOUT_MS - OFF by default (0): the XCP standard
 *     does not oblige a master to send anything during a pure DAQ
 *     measurement, and xcp_poll.py --stress stays silent for the whole run.
 *     Enable it only for a master known to poll (e.g. CANape with cyclic
 *     GET_DAQ_CLOCK / status polling) and set it well above that period.
 * A later CONNECT from any endpoint starts a normal new session. Counted in
 * uz_xcp_gateway_master_lost_count (mirrored to the XCP master like the other counters).
 */

/**
 * @brief Silence of the master after which the gateway closes the session, in
 * ms. 0 (default): never.
 */
#ifndef UZ_XCP_GATEWAY_MASTER_TIMEOUT_MS
#define UZ_XCP_GATEWAY_MASTER_TIMEOUT_MS 0U
#endif

/**
 * @brief Datagrams in a row that could not be sent after which the gateway
 * closes the session.
 */
#ifndef UZ_XCP_GATEWAY_SEND_FAIL_LIMIT
#define UZ_XCP_GATEWAY_SEND_FAIL_LIMIT 20U
#endif

/**
 * @brief Test switch, keep at 0. Otherwise the gateway leaves the DAQ ring
 * alone for this many milliseconds of every second (FreeRTOS ticks, 10 ms
 * steps): the ring runs full and the R5 loses DTOs, which the master must see
 * as gaps in the transport layer counter (docs: XCP testing).
 */
#ifndef UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS
#define UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS 0U
#endif

/**
 * @brief Result of uz_xcp_gateway_init(). main.c prints the value on the
 * serial console.
 */
typedef enum
{
    UZ_XCP_GATEWAY_OK = 0,
    UZ_XCP_GATEWAY_ERROR_QUEUES = -1,  /**< DAQ queue, response queue or signal not created */
    UZ_XCP_GATEWAY_ERROR_SOCKET = -2,  /**< UDP socket not created                           */
    UZ_XCP_GATEWAY_ERROR_BIND = -3,    /**< UDP port not bound                               */
    UZ_XCP_GATEWAY_ERROR_RX_TASK = -4, /**< receive task not created                         */
    UZ_XCP_GATEWAY_ERROR_TX_TASK = -5  /**< transmit task not created                        */
} uz_xcp_gateway_status_t;

/**
 * @brief Creates the queues, binds the UDP socket on UZ_XCP_GATEWAY_UDP_PORT,
 * attaches to the OCM rings and starts the receive and transmit tasks. Call
 * once the IP address is up. Until it returns UZ_XCP_GATEWAY_OK,
 * uz_xcp_gateway_handle_ipi() does nothing.
 *
 * @param thread_stack_size Stack size of the receive and the transmit task, > 0
 * @param thread_priority Priority of the receive and the transmit task
 * @return UZ_XCP_GATEWAY_OK, or the step that failed (the gateway stays off)
 */
uz_xcp_gateway_status_t uz_xcp_gateway_init(uint32_t thread_stack_size, uint32_t thread_priority);

/**
 * @brief Takes the responses and the DAQ data from the OCM rings into the
 * transmit queues and mirrors the gateway counters to OCM. Call from
 * APU_IPI_ISR (ISR context: touches only OCM and FreeRTOS queues).
 *
 * @param higher_priority_task_woken Set to pdTRUE if a task was woken (for
 * portYIELD_FROM_ISR)
 */
void uz_xcp_gateway_handle_ipi(BaseType_t *higher_priority_task_woken);

#endif /* UZ_XCP_GATEWAY_H */
