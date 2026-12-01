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

/*
 * The A53 is a dumb pipe: it moves XCP-on-UDP messages between the master and
 * the OCM rings (shared/uz_xcp_ocm.h); the XCP slave logic runs on the R5.
 *
 *   master --UDP--> receive task --command ring--> R5 main loop: XcpCommand
 *   R5 XcpCommand --response ring--+
 *   R5 XcpEvent ----DAQ ring-------+--> IPI handler --queues--> transmit task --UDP--> master
 *
 * Every ring has one producer and one consumer and every record is written
 * once and read once: a command or a response can neither be lost nor run
 * twice, and DAQ data waits in the ring until it is read (the R5 counts what
 * does not fit, uz_xcp_transport_dto_lost_count).
 *
 * Rules kept from the hedrive hardware campaign (XCP_BOTTLENECK_ANALYSIS.md):
 * - F1: the IPI handler touches ONLY OCM and FreeRTOS queues (...FromISR).
 *   Sockets live in the tasks; never block, delay or print in ISR context.
 * - T1: responses take a dedicated queue; they jump the DAQ backlog and are
 *   never tail-dropped with it (a lost or late response kills the session).
 * - T3: the transport layer counter (CTR) is owned HERE and stamped at
 *   transmission time in transmission order, so reordering (response bypass)
 *   is invisible to the master. Losses are not: a message lost before the
 *   stamp (full DAQ ring on the R5, full queue here) is reported by the next
 *   message in its counter field, and stamping advances the counter by it
 *   (uz_xcp_frame_stamp_counter()), so the master sees a gap of the real size.
 * - B1: messages are batched into one UDP datagram per sendto() (XCP-on-UDP
 *   allows several transport layer messages per datagram): socket calls limit
 *   the throughput, not bytes.
 * - B5 (final form): the DAQ queue is a deep burst absorber with tail-drop on
 *   overflow; no purge (a purge once wiped a parked response).
 *
 * Datagram size UZ_XCP_DATAGRAM_MAX_BYTES (1400), not the 1472 a 1500-byte MTU
 * allows without IP fragmentation (measured 2026-11-27, 40 kHz, one stress
 * list): the A53 sends ~60-70k datagrams/s at most, so one datagram per
 * control cycle passes and two do not, and with MAX_DTO 1024 the datagram size
 * decides whether a full DTO and the rest of its cycle share one. 1400: clean
 * up to 1350 B/cycle (432 Mbit/s). 1472: clean up to 1450 B/cycle
 * (464 Mbit/s), but lwip_sendto took 13 us per datagram from 1464 bytes on
 * instead of 5.9 us up to 1456 bytes (cause not found), so every full
 * datagram costs the A53 twice as much: 7 % idle instead of 34 %.
 */

#include "uz_xcp_gateway.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include "uz_xcp_gateway_profile.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"    /* sys_thread_new */
#include "xil_printf.h"
#include "xlwipconfig.h" /* XLWIP_CONFIG_N_TX_DESC */
#include "uz_xcp_ocm.h"
#include "uz_xcp_frame.h"

/* Command codes the gateway reports on the serial console. */
#define UZ_XCP_GATEWAY_CC_CONNECT 0xFFU
#define UZ_XCP_GATEWAY_CC_DISCONNECT 0xFEU

/* DAQ queue: deep on purpose. It is the burst absorber between the OCM drain
 * in the IPI handler and the UDP send rate, and measurement gaps hurt more
 * than backlog latency. The OCM DAQ ring covers only ~3 ms at 900 B/cycle
 * (40 kHz), this queue covers seconds: hedrive's rig saw ~2 s host receive
 * pauses every few minutes that a 140 ms queue could not absorb. 65536 items
 * of ~1.4 KB = ~92 MB of the 200 MB FreeRTOS heap, ~2 s at 320 Mbit/s. The
 * queue runs empty in steady state, so normal latency is unaffected. UDP has
 * no backpressure: this queue covers ECU-side stalls (lwIP pbuf/ARP, task
 * starvation); receive pauses on the PC must be absorbed by the receiver's
 * socket buffer (xcp_poll.py sets 32 MB). Overflow: tail-drop and count,
 * never purge, never block in the ISR. */
#define UZ_XCP_GATEWAY_DAQ_QUEUE_DEPTH 65536U
/* Responses and events (RES/ERR/EV/SERV) must never wait behind, or be
 * dropped with, the DAQ backlog (hedrive T1). */
#define UZ_XCP_GATEWAY_RESPONSE_QUEUE_DEPTH 16U

/* Bounds the time in the IPI handler: DAQ bytes taken from the ring per IPI.
 * The R5 signals every 4 KB, so the limit only bites when the A53 fell behind;
 * the rest goes with the next IPI (at the latest 1 ms later) and the ring
 * keeps it meanwhile. */
#define UZ_XCP_GATEWAY_DRAIN_MAX_BYTES (32U * 1024U)

/* Transmit buffers: one per datagram, from a ring longer than the TX
 * descriptor ring of the GEM. lwip_sendto() does not copy the payload
 * (LWIP_NETIF_TX_SINGLE_PBUF 0: netbuf_ref), and the GEM driver points its DMA
 * descriptor at it (emacps_sgsend). The DMA reads the buffer when the frame
 * reaches the head of the TX ring, which can be long after lwip_sendto()
 * returned, for example while the link partner pauses the GEM. A single
 * reused buffer then sent the content of a later datagram in all queued
 * frames: repeated and lost datagrams on the wire, with valid checksums (TX
 * checksum offload). CANape reported "invalid counter", backward time stamps,
 * and a command timeout when a response was overwritten (bench 2026-11-23). A
 * queued datagram holds at least one TX descriptor until its transmission
 * completed, so with more buffers than descriptors a buffer comes round again
 * only when its datagram is gone. */
#ifndef XLWIP_CONFIG_N_TX_DESC
#error "xlwipconfig.h must define XLWIP_CONFIG_N_TX_DESC"
#endif
#define UZ_XCP_GATEWAY_TX_BUFFERS ((uint32_t)XLWIP_CONFIG_N_TX_DESC + 1U)

/* Bounded send retry (hedrive "bounded sends", UDP flavour): lwip_sendto()
 * fails transiently under burst load (pbuf/TX descriptor exhaustion at 40k
 * datagrams/s; every frame lost on the wire in the first 320 Mbit/s hardware
 * run traced to exactly these failures). The datagram is already CTR-stamped,
 * so dropping it tears a gap into the wire counter; the GEM drains its TX ring
 * in hardware in < 1 ms, so waiting one tick (10 ms at 100 Hz) turns the loss
 * into latency the deep queue absorbs. Bounded so that a persistent failure
 * (master gone, no route) cannot wedge the task: worst ~200 ms, then drop.
 * 20 retries since 2026-12-01: the GEM also stops while it receives PAUSE
 * frames (the PC's USB adapter sends them during stalls of the PC), and the
 * overnight CANape soak lost one datagram to a pause of 126-186 ms with 5
 * retries. The session close after UZ_XCP_GATEWAY_SEND_FAIL_LIMIT dropped
 * datagrams grows with the window: about 4 s instead of 1 s on a dead link. */
#define UZ_XCP_GATEWAY_SEND_RETRY_MAX 20U

/* With both queues empty the transmit task waits for the IPI handler's signal;
 * the timeout only keeps the master-change check alive. */
#define UZ_XCP_GATEWAY_IDLE_WAIT_MS 20U

/* One queued item: transport layer messages ([dlc][ctr][packet])+ for one
 * datagram. */
typedef struct
{
    uint16_t length;
    uint8_t bytes[UZ_XCP_DATAGRAM_MAX_BYTES];
} uz_xcp_gateway_frame_t;

/* The master endpoint. Written by the receive task (and invalidated by the
 * transmit task's supervision); the transmit task copies it in a critical
 * section. */
typedef struct
{
    struct sockaddr_in endpoint;
    volatile bool is_valid;
    volatile uint32_t generation;         /* incremented on every endpoint change */
    volatile TickType_t last_receive_tick; /* last valid datagram from the master   */
} uz_xcp_gateway_master_t;

typedef struct
{
    QueueHandle_t daq_queue;      /* R5 -> master: DAQ segments         */
    QueueHandle_t response_queue; /* R5 -> master: responses and events */
    /* "Frames queued" signal from the IPI handler to the transmit task. A
     * binary semaphore is enough: the task drains both queues completely after
     * every take, and a give that arrives while it is busy just makes the next
     * take return at once. Without it the task could only block on the DAQ
     * queue, so a response on an idle link waited out that timeout. */
    SemaphoreHandle_t transmit_signal;
    int udp_socket;
    uz_xcp_rings_t rings; /* consumer of DAQ and response, producer of command */
    /* The IPI interrupt is enabled long before the gateway starts (network up,
     * DHCP); the IPI handler does nothing until init completed. */
    volatile bool is_ready;
    uz_xcp_gateway_master_t master;
} uz_xcp_gateway_t;

/* State of the transmit task (only that task uses it). */
typedef struct
{
    uint8_t buffers[UZ_XCP_GATEWAY_TX_BUFFERS][UZ_XCP_DATAGRAM_MAX_BYTES];
    uint32_t next_buffer;
    uint32_t master_generation;
    uint32_t failed_sends_in_a_row;
    uint16_t counter; /* transport layer CTR, in transmission order */
    uz_xcp_gateway_frame_t frame;
} uz_xcp_gateway_transmitter_t;

typedef struct
{
    bool has_connect;
    bool has_disconnect;
} uz_xcp_gateway_session_commands_t;

static uz_xcp_gateway_t gateway = {.udp_socket = -1};
/* DAQ segment being packed. IPI handler only (not re-entrant); a segment is
 * too big for an ISR stack. */
static uz_xcp_gateway_frame_t isr_daq_segment = {0};
/* DTOs in isr_daq_segment. */
static uint32_t isr_daq_segment_dtos = 0U;
/* Messages lost before the counter stamp that no queued message reports yet
 * (dropped segments and responses, with the R5 losses they reported). The
 * next queued message carries them in its counter field. IPI handler only. */
static uint32_t isr_unreported_losses = 0U;

/*
 * Measurement variables, mirrored to the OCM at every IPI (see
 * uz_xcp_gateway_publish_diagnostics()) so the master reads them through the
 * R5; tools/xcp_test/gen_a2l.py names the OCM slots like these variables.
 * They stay at file scope although most are used in one function only (MISRA
 * 8.9): the debugger finds them by name.
 */
// cppcheck-suppress-begin misra-c2012-8.9
/** DAQ/response ring resynchronisations after corrupt data (must stay 0) */
static volatile uint32_t uz_xcp_gateway_ring_resync_count = 0U;
/** Fullest the DAQ ring was at a drain, bytes: how close the R5 came to
 * uz_xcp_transport_dto_lost_count */
static volatile uint32_t uz_xcp_gateway_daq_level_max_bytes = 0U;
/** Command datagrams dropped because the command ring was full (the R5 main
 * loop does not take commands; the master retries) */
static volatile uint32_t uz_xcp_gateway_command_dropped_count = 0U;
/** IPIs that left DAQ data in the ring because of
 * UZ_XCP_GATEWAY_DRAIN_MAX_BYTES (latency, not loss) */
static volatile uint32_t uz_xcp_gateway_drain_capped_count = 0U;
/** DAQ queue full: segment tail-dropped */
static volatile uint32_t uz_xcp_gateway_daq_queue_dropped_count = 0U;
/** DTOs in the segments dropped because the DAQ queue was full (the counter
 * above counts segments). The master sees them as a gap in the transport
 * layer counter. */
static volatile uint32_t uz_xcp_gateway_daq_queue_dropped_dto_count = 0U;
/** Response queue full: response dropped (must stay 0) */
static volatile uint32_t uz_xcp_gateway_response_queue_dropped_count = 0U;
/** Command datagrams handed to the R5 */
static volatile uint32_t uz_xcp_gateway_command_count = 0U;
/** DTOs taken from the DAQ ring */
static volatile uint32_t uz_xcp_gateway_dto_count = 0U;
/** Queued items that failed the frame walk on transmit (must stay 0) */
static volatile uint32_t uz_xcp_gateway_tx_malformed_count = 0U;
/** Received datagrams that failed the frame walk (bad dlc chain or a frame
 * larger than UZ_XCP_MAX_CTO_BYTES) and were not forwarded. CANape never sends
 * these; non-zero means a port scanner or a broken client. */
static volatile uint32_t uz_xcp_gateway_rx_malformed_count = 0U;
/** IPIs handled (A53 liveness) */
static volatile uint32_t uz_xcp_gateway_ipi_count = 0U;
/** Transient lwip_sendto() failures (pbuf or TX descriptor exhaustion under
 * burst load). Retried, so errors alone are pressure, not loss. */
static volatile uint32_t uz_xcp_gateway_sendto_error_count = 0U;
/** Datagrams still failing after the bounded retries. They were CTR-stamped,
 * so each one is a gap in the wire counter and the only ECU-side source of
 * them. Must stay 0. */
static volatile uint32_t uz_xcp_gateway_sendto_dropped_count = 0U;
/** Sessions closed by the gateway because the master became unreachable
 * (uz_xcp_gateway.h) */
static volatile uint32_t uz_xcp_gateway_master_lost_count = 0U;
// cppcheck-suppress-end misra-c2012-8.9

/* IPI handler */
static void uz_xcp_gateway_follow_session(void);
#if UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS > 0U
static bool uz_xcp_gateway_is_daq_paused_for_test(void);
#endif
static uint16_t uz_xcp_gateway_copy_message(uint8_t *destination, const uz_ocmRing_record_t *record);
static bool uz_xcp_gateway_queue_daq_segment(BaseType_t *higher_priority_task_woken);
static bool uz_xcp_gateway_drain_responses(BaseType_t *higher_priority_task_woken);
static bool uz_xcp_gateway_drain_daq(BaseType_t *higher_priority_task_woken);
static void uz_xcp_gateway_publish_diagnostics(void);
/* receive task */
static void uz_xcp_gateway_receive_task(void *argument);
static void uz_xcp_gateway_forward_datagram(const uz_xcp_datagram_t *datagram, const struct sockaddr_in *source);
static bool uz_xcp_gateway_is_master(const struct sockaddr_in *source);
static void uz_xcp_gateway_adopt_master(const struct sockaddr_in *source);
static void uz_xcp_gateway_drop_stale_responses(void);
static bool uz_xcp_gateway_write_command(const uz_xcp_datagram_t *datagram);
static uz_xcp_gateway_session_commands_t uz_xcp_gateway_find_session_commands(const uz_xcp_datagram_t *datagram);
static void uz_xcp_gateway_print_master(const char *what, const struct sockaddr_in *master);
/* transmit task */
static void uz_xcp_gateway_transmit_task(void *argument);
static void uz_xcp_gateway_transmit_next_datagram(uz_xcp_gateway_transmitter_t *self);
static void uz_xcp_gateway_follow_master_change(uz_xcp_gateway_transmitter_t *self);
static bool uz_xcp_gateway_take_frame(uz_xcp_gateway_frame_t *frame);
static QueueHandle_t uz_xcp_gateway_peek_frame(uz_xcp_gateway_frame_t *frame);
static uint32_t uz_xcp_gateway_append_frame(uz_xcp_gateway_transmitter_t *self, uint32_t fill);
static uint32_t uz_xcp_gateway_top_up_datagram(uz_xcp_gateway_transmitter_t *self, uint32_t fill);
static bool uz_xcp_gateway_stamp_counters(uz_xcp_gateway_transmitter_t *self);
static void uz_xcp_gateway_send_datagram(uz_xcp_gateway_transmitter_t *self, uint32_t length, uint64_t batch_start);
static void uz_xcp_gateway_supervise_master(uz_xcp_gateway_transmitter_t *self);
static bool uz_xcp_gateway_master_is_silent(void);
static void uz_xcp_gateway_close_lost_session(const char *reason);
/* init */
static uz_xcp_gateway_status_t uz_xcp_gateway_create_queues(void);
static uz_xcp_gateway_status_t uz_xcp_gateway_open_socket(void);
static uz_xcp_gateway_status_t uz_xcp_gateway_start_tasks(uint32_t thread_stack_size, uint32_t thread_priority);

/*----------------------------------------------------------------------------
 * Public interface
 *--------------------------------------------------------------------------*/

uz_xcp_gateway_status_t uz_xcp_gateway_init(uint32_t thread_stack_size, uint32_t thread_priority)
{
    uz_xcp_gateway_status_t status = uz_xcp_gateway_create_queues();
    if (status == UZ_XCP_GATEWAY_OK)
    {
        status = uz_xcp_gateway_open_socket();
    }
    if (status == UZ_XCP_GATEWAY_OK)
    {
        /* Rings: start empty from wherever the R5 stands (uz_ocmRing.h). */
        uz_xcp_ocm_setup_rings(&gateway.rings);
        uz_ocmRing_consumer_init(&gateway.rings.daq);
        uz_ocmRing_consumer_init(&gateway.rings.response);
        uz_ocmRing_producer_init(&gateway.rings.command);
        status = uz_xcp_gateway_start_tasks(thread_stack_size, thread_priority);
    }
    if (status == UZ_XCP_GATEWAY_OK)
    {
        uz_xcp_gateway_profile_init();
        gateway.is_ready = true; /* from here on the IPI handler may touch the queues and rings */
    }
    return (status);
}

void uz_xcp_gateway_handle_ipi(BaseType_t *higher_priority_task_woken)
{
    if (gateway.is_ready) /* otherwise a pre-init IPI (the R5 boots first); isr.c still clears the status */
    {
        const uint64_t start = uz_xcp_gateway_profile_now();
        uz_xcp_gateway_ipi_count++;
        uz_xcp_gateway_follow_session();
        bool enqueued = uz_xcp_gateway_drain_responses(higher_priority_task_woken);
#if UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS > 0U
        if (uz_xcp_gateway_is_daq_paused_for_test())
        {
            /* test switch: the DAQ ring is left alone */
        }
        else
#endif
            if (uz_xcp_gateway_drain_daq(higher_priority_task_woken))
        {
            enqueued = true;
        }
        if (enqueued)
        {
            (void)xSemaphoreGiveFromISR(gateway.transmit_signal, higher_priority_task_woken); /* wake the transmit task */
        }
        uz_xcp_gateway_publish_diagnostics();
        uz_xcp_gateway_profile_add_ipi(start);
    }
}

/*----------------------------------------------------------------------------
 * IPI handler: responses and DAQ from the rings into the queues
 *--------------------------------------------------------------------------*/

/* Losses of the previous session are not reported in a new one; without a
 * master everything is discarded anyway. */
static void uz_xcp_gateway_follow_session(void)
{
    static uint32_t losses_generation = 0U; /* master generation the losses belong to */
    const uint32_t generation = gateway.master.generation;
    const bool master_valid = gateway.master.is_valid;
    if ((generation != losses_generation) || (!master_valid))
    {
        losses_generation = generation;
        isr_unreported_losses = 0U;
    }
}

#if UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS > 0U
/* Test switch UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS (uz_xcp_gateway.h). */
static bool uz_xcp_gateway_is_daq_paused_for_test(void)
{
    const TickType_t tick = xTaskGetTickCountFromISR();
    return ((tick % pdMS_TO_TICKS(1000U)) < pdMS_TO_TICKS(UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS));
}
#endif

/* Copies one ring record (header + payload = one transport layer message). */
static uint16_t uz_xcp_gateway_copy_message(uint8_t *destination, const uz_ocmRing_record_t *record)
{
    const uint16_t message_bytes = (uint16_t)(UZ_XCP_TL_HEADER_BYTES + record->payload_bytes);
    (void)memcpy(destination, record->message, message_bytes);
    return (message_bytes);
}

static bool uz_xcp_gateway_queue_daq_segment(BaseType_t *higher_priority_task_woken)
{
    bool enqueued = false;
    const bool master_valid = gateway.master.is_valid;
    if ((isr_daq_segment.length != 0U) && master_valid) /* no master yet: drop */
    {
        if (isr_unreported_losses != 0U)
        {
            isr_unreported_losses = uz_xcp_frame_add_lost_messages(&isr_daq_segment.bytes[0], isr_unreported_losses);
        }
        if (xQueueSendToBackFromISR(gateway.daq_queue, &isr_daq_segment, higher_priority_task_woken) == pdTRUE)
        {
            enqueued = true;
        }
        else
        {
            /* The UDP drain stalled for longer than the queue depth covers:
             * tail-drop and count. Never block, delay or print here (hedrive F1).
             * The next queued message reports the dropped DTOs, and the
             * losses they reported themselves. */
            const uz_xcp_datagram_t segment = {.bytes = &isr_daq_segment.bytes[0], .length = isr_daq_segment.length};
            isr_unreported_losses += uz_xcp_frame_count_lost_messages(&segment);
            uz_xcp_gateway_daq_queue_dropped_count++;
            uz_xcp_gateway_daq_queue_dropped_dto_count += isr_daq_segment_dtos;
        }
        uz_xcp_gateway_profile_count_segment();
    }
    isr_daq_segment.length = 0U;
    isr_daq_segment_dtos = 0U;
    return (enqueued);
}

/* Responses first, each one as its own queue item (the transmit task batches). */
static bool uz_xcp_gateway_drain_responses(BaseType_t *higher_priority_task_woken)
{
    static uz_xcp_gateway_frame_t isr_response_frame = {0}; /* too big for an ISR stack */
    bool enqueued = false;
    if (uz_ocmRing_poll(&gateway.rings.response) != 0U)
    {
        uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
        while (uz_ocmRing_read_next(&gateway.rings.response, &record))
        {
            isr_response_frame.length = uz_xcp_gateway_copy_message(&isr_response_frame.bytes[0], &record);
            if (isr_unreported_losses != 0U)
            {
                isr_unreported_losses = uz_xcp_frame_add_lost_messages(&isr_response_frame.bytes[0], isr_unreported_losses);
            }
            if (xQueueSendToBackFromISR(gateway.response_queue, &isr_response_frame, higher_priority_task_woken) == pdTRUE)
            {
                enqueued = true;
            }
            else
            {
                const uz_xcp_datagram_t response = {.bytes = &isr_response_frame.bytes[0], .length = isr_response_frame.length};
                isr_unreported_losses += uz_xcp_frame_count_lost_messages(&response);
                uz_xcp_gateway_response_queue_dropped_count++;
            }
        }
        uz_ocmRing_release(&gateway.rings.response);
    }
    return (enqueued);
}

/* DAQ: packs consecutive DTOs into datagram-sized segments. */
static bool uz_xcp_gateway_drain_daq(BaseType_t *higher_priority_task_woken)
{
    bool enqueued = false;
    const uint32_t available_bytes = uz_ocmRing_poll(&gateway.rings.daq);
    if (available_bytes != 0U)
    {
        if (available_bytes > uz_xcp_gateway_daq_level_max_bytes)
        {
            uz_xcp_gateway_daq_level_max_bytes = available_bytes;
        }
        const uint64_t drain_start = uz_xcp_gateway_profile_now();
        uint64_t enqueue_ticks = 0U;
        uint32_t taken_bytes = 0U;
        uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
        isr_daq_segment.length = 0U;
        isr_daq_segment_dtos = 0U;
        bool has_record = uz_ocmRing_read_next(&gateway.rings.daq, &record);
        while (has_record)
        {
            const uint32_t message_bytes = UZ_XCP_TL_HEADER_BYTES + (uint32_t)record.payload_bytes;
            if (((uint32_t)isr_daq_segment.length + message_bytes) > UZ_XCP_DATAGRAM_MAX_BYTES)
            {
                const uint64_t enqueue_start = uz_xcp_gateway_profile_now();
                if (uz_xcp_gateway_queue_daq_segment(higher_priority_task_woken))
                {
                    enqueued = true;
                }
                enqueue_ticks += uz_xcp_gateway_profile_now() - enqueue_start;
            }
            const uint16_t copied_bytes = uz_xcp_gateway_copy_message(&isr_daq_segment.bytes[isr_daq_segment.length], &record);
            isr_daq_segment.length = (uint16_t)(isr_daq_segment.length + copied_bytes);
            isr_daq_segment_dtos++;
            taken_bytes += uz_ocmRing_record_bytes(record.payload_bytes);
            uz_xcp_gateway_dto_count++;
            has_record = false;
            if (taken_bytes < UZ_XCP_GATEWAY_DRAIN_MAX_BYTES)
            {
                has_record = uz_ocmRing_read_next(&gateway.rings.daq, &record);
            }
        }
        if ((taken_bytes >= UZ_XCP_GATEWAY_DRAIN_MAX_BYTES) && uz_ocmRing_has_unread(&gateway.rings.daq))
        {
            uz_xcp_gateway_drain_capped_count++;
        }
        const uint64_t last_enqueue_start = uz_xcp_gateway_profile_now();
        if (uz_xcp_gateway_queue_daq_segment(higher_priority_task_woken)) /* the last, partly filled segment */
        {
            enqueued = true;
        }
        uz_ocmRing_release(&gateway.rings.daq);
        const uint64_t drain_end = uz_xcp_gateway_profile_now();
        enqueue_ticks += drain_end - last_enqueue_start;
        uz_xcp_gateway_profile_add_drain(drain_end - drain_start, enqueue_ticks);
    }
    return (enqueued);
}

/* Mirrors the gateway counters to their fixed OCM addresses (uz_xcp_ocm.h)
 * so that the XCP master can read them by absolute address. */
static void uz_xcp_gateway_publish_diagnostics(void)
{
    const uintptr_t mirror_address = UZ_XCP_OCM_GATEWAY_DIAG_ADDR;
    // cppcheck-suppress misra-c2012-11.4 //. the counter mirror is at a fixed OCM address
    volatile uint32_t *const mirror = (volatile uint32_t *)mirror_address;
    uz_xcp_gateway_ring_resync_count = uz_ocmRing_get_resync_count(&gateway.rings.daq) + uz_ocmRing_get_resync_count(&gateway.rings.response);
    mirror[UZ_XCP_GATEWAY_DIAG_RING_RESYNCS] = uz_xcp_gateway_ring_resync_count;
    mirror[UZ_XCP_GATEWAY_DIAG_DAQ_LEVEL_MAX] = uz_xcp_gateway_daq_level_max_bytes;
    mirror[UZ_XCP_GATEWAY_DIAG_CMD_DROPPED] = uz_xcp_gateway_command_dropped_count;
    mirror[UZ_XCP_GATEWAY_DIAG_DRAIN_CAPPED] = uz_xcp_gateway_drain_capped_count;
    mirror[UZ_XCP_GATEWAY_DIAG_TXQ_DROPPED] = uz_xcp_gateway_daq_queue_dropped_count;
    mirror[UZ_XCP_GATEWAY_DIAG_CTOQ_DROPPED] = uz_xcp_gateway_response_queue_dropped_count;
    mirror[UZ_XCP_GATEWAY_DIAG_CMD_RECORDS] = uz_xcp_gateway_command_count;
    mirror[UZ_XCP_GATEWAY_DIAG_DAQ_RECORDS] = uz_xcp_gateway_dto_count;
    mirror[UZ_XCP_GATEWAY_DIAG_TX_MALFORMED] = uz_xcp_gateway_tx_malformed_count;
    mirror[UZ_XCP_GATEWAY_DIAG_RX_MALFORMED] = uz_xcp_gateway_rx_malformed_count;
    mirror[UZ_XCP_GATEWAY_DIAG_SENDTO_ERRORS] = uz_xcp_gateway_sendto_error_count;
    mirror[UZ_XCP_GATEWAY_DIAG_SENDTO_DROPPED] = uz_xcp_gateway_sendto_dropped_count;
    mirror[UZ_XCP_GATEWAY_DIAG_IPI_COUNT] = uz_xcp_gateway_ipi_count;
    mirror[UZ_XCP_GATEWAY_DIAG_TXQ_LEVEL] = (uint32_t)uxQueueMessagesWaitingFromISR(gateway.daq_queue);
    mirror[UZ_XCP_GATEWAY_DIAG_MASTER_LOST] = uz_xcp_gateway_master_lost_count;
    uz_xcp_gateway_profile_publish(mirror);
    mirror[UZ_XCP_GATEWAY_DIAG_TXQ_DROPPED_DTOS] = uz_xcp_gateway_daq_queue_dropped_dto_count;
    uz_ocmRing_clean_cache(mirror, 4U * (uint32_t)UZ_XCP_GATEWAY_DIAG_COUNT);
}

/*----------------------------------------------------------------------------
 * Receive task: takes XCP-on-UDP datagrams from the master, remembers the
 * master endpoint and hands each datagram to the R5 at once (command ring;
 * the R5 main loop looks at it on every pass).
 *--------------------------------------------------------------------------*/

static void uz_xcp_gateway_receive_task(void *argument)
{
    static uint8_t receive_buffer[UZ_XCP_DATAGRAM_MAX_BYTES] = {0};
    (void)argument;
    for (;;)
    {
        struct sockaddr_in source = {0};
        socklen_t source_length = (socklen_t)sizeof(source);
        // cppcheck-suppress misra-c2012-11.3 //. the socket API takes a generic socket address
        const ssize_t received = lwip_recvfrom(gateway.udp_socket, receive_buffer, sizeof(receive_buffer), 0, (struct sockaddr *)&source, &source_length);
        if (received > 0)
        {
            const uz_xcp_datagram_t datagram = {.bytes = &receive_buffer[0], .length = (uint32_t)received};
            uz_xcp_gateway_forward_datagram(&datagram, &source);
        }
    }
}

/* Every frame must have 1 <= dlc <= UZ_XCP_MAX_CTO_BYTES and the chain must
 * end exactly at the end of the datagram. The R5 checks the bound again; this
 * keeps junk out of the command ring and from hijacking the master endpoint. */
static void uz_xcp_gateway_forward_datagram(const uz_xcp_datagram_t *datagram, const struct sockaddr_in *source)
{
    if (uz_xcp_frame_is_valid_chain(datagram, UZ_XCP_MAX_CTO_BYTES))
    {
        if (!uz_xcp_gateway_is_master(source))
        {
            uz_xcp_gateway_adopt_master(source);
        }
        gateway.master.last_receive_tick = xTaskGetTickCount(); /* master supervision: it is alive */
        const uz_xcp_gateway_session_commands_t session = uz_xcp_gateway_find_session_commands(datagram);
        (void)uz_xcp_gateway_write_command(datagram); /* ring full: dropped, the master retries */
        /* Printed after the hand-over, so the command does not wait for the
         * console. Whether the R5 accepts the CONNECT shows on the master's side. */
        if (session.has_connect)
        {
            uz_xcp_gateway_print_master("CONNECT from", source);
        }
        if (session.has_disconnect)
        {
            uz_xcp_gateway_print_master("DISCONNECT from", source);
        }
    }
    else
    {
        uz_xcp_gateway_rx_malformed_count++; /* before master adoption: junk must not start a session */
    }
}

static bool uz_xcp_gateway_is_master(const struct sockaddr_in *source)
{
    const bool master_valid = gateway.master.is_valid;
    return (master_valid && (source->sin_addr.s_addr == gateway.master.endpoint.sin_addr.s_addr) &&
            (source->sin_port == gateway.master.endpoint.sin_port));
}

/* A new master endpoint is a new session: fresh CTR sequence and no stale DAQ
 * backlog (transmit task, via the generation), no stale response (dropped
 * here, before the new master's first command reaches the R5). Critical
 * section: the transmit task copies the endpoint. */
static void uz_xcp_gateway_adopt_master(const struct sockaddr_in *source)
{
    taskENTER_CRITICAL();
    gateway.master.endpoint = *source;
    gateway.master.is_valid = true;
    gateway.master.generation++;
    taskEXIT_CRITICAL();
    uz_xcp_gateway_drop_stale_responses();
}

/* Responses still in the response ring belong to the previous master: drop
 * them so that the new session does not see an answer to a command it never
 * sent. The critical section keeps the IPI handler (the other user of the
 * same local ring state) out. */
static void uz_xcp_gateway_drop_stale_responses(void)
{
    taskENTER_CRITICAL();
    if (uz_ocmRing_poll(&gateway.rings.response) != 0U)
    {
        uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
        while (uz_ocmRing_read_next(&gateway.rings.response, &record))
        {
            /* discard */
        }
        uz_ocmRing_release(&gateway.rings.response);
    }
    taskEXIT_CRITICAL();
}

/* Hands one command datagram to the R5. Task context; the critical section
 * keeps the receive and transmit tasks (both may write) and the IPI handler
 * out. Returns false when the ring is full. */
static bool uz_xcp_gateway_write_command(const uz_xcp_datagram_t *datagram)
{
    bool written = false;
    taskENTER_CRITICAL();
    uint8_t *const payload = uz_ocmRing_reserve(&gateway.rings.command, datagram->length, 0U);
    if (payload != NULL)
    {
        (void)memcpy(payload, datagram->bytes, datagram->length);
        (void)uz_ocmRing_publish(&gateway.rings.command);
        uz_xcp_gateway_command_count++;
        written = true;
    }
    else
    {
        uz_xcp_gateway_command_dropped_count++;
    }
    taskEXIT_CRITICAL();
    return (written);
}

/* CONNECT and DISCONNECT in a datagram already checked with
 * uz_xcp_frame_is_valid_chain(). */
static uz_xcp_gateway_session_commands_t uz_xcp_gateway_find_session_commands(const uz_xcp_datagram_t *datagram)
{
    uz_xcp_gateway_session_commands_t session = {.has_connect = false, .has_disconnect = false};
    uint32_t offset = 0U;
    uint16_t dlc = uz_xcp_frame_get_dlc(datagram, offset);
    while (dlc != 0U)
    {
        const uint8_t command = uz_xcp_frame_get_first_packet_byte(datagram, offset);
        if (command == UZ_XCP_GATEWAY_CC_CONNECT)
        {
            session.has_connect = true;
        }
        else if (command == UZ_XCP_GATEWAY_CC_DISCONNECT)
        {
            session.has_disconnect = true;
        }
        else
        {
            /* not a session command */
        }
        offset = uz_xcp_frame_get_next_offset(offset, dlc);
        dlc = uz_xcp_frame_get_dlc(datagram, offset);
    }
    return (session);
}

/* Session lines on the serial console: CONNECT and DISCONNECT from the
 * master, and a session the gateway closes itself (master supervision). Task
 * context only, never inside a critical section. A CONNECT or DISCONNECT line
 * fits the 64-byte UART TX FIFO, so the receive task does not wait for the
 * wire; the longer supervision line waits ~2 ms in the transmit task, once per
 * closed session. */
static void uz_xcp_gateway_print_master(const char *what, const struct sockaddr_in *master)
{
    const uint32_t address = lwip_ntohl(master->sin_addr.s_addr);
    const uint32_t octet_1 = (address >> 24U) & 0xFFU;
    const uint32_t octet_2 = (address >> 16U) & 0xFFU;
    const uint32_t octet_3 = (address >> 8U) & 0xFFU;
    const uint32_t octet_4 = address & 0xFFU;
    const uint16_t port = lwip_ntohs(master->sin_port);
    xil_printf("APU: XCP %s %d.%d.%d.%d:%d\r\n", what, (int)octet_1, (int)octet_2, (int)octet_3, (int)octet_4, (int)port);
}

/*----------------------------------------------------------------------------
 * Transmit task: batches the queued messages into one UDP datagram and sends
 * it to the master. Responses first (they jump the DAQ backlog, hedrive T1);
 * the CTR is stamped here, at transmission time, in transmission order
 * (hedrive T3: a producer-side counter becomes wrong on reordering and drops,
 * and CANape reports "Ungueltiger Zaehler").
 *--------------------------------------------------------------------------*/

static void uz_xcp_gateway_transmit_task(void *argument)
{
    static uz_xcp_gateway_transmitter_t transmitter = {0};
    (void)argument;
    for (;;)
    {
        uz_xcp_gateway_transmit_next_datagram(&transmitter);
    }
}

static void uz_xcp_gateway_transmit_next_datagram(uz_xcp_gateway_transmitter_t *self)
{
    uz_xcp_gateway_follow_master_change(self);
    const uint64_t batch_start = uz_xcp_gateway_profile_now();
    if (uz_xcp_gateway_take_frame(&self->frame))
    {
        uint32_t fill = uz_xcp_gateway_append_frame(self, 0U);
        fill = uz_xcp_gateway_top_up_datagram(self, fill);
        const bool master_valid = gateway.master.is_valid;
        if ((fill != 0U) && master_valid) /* otherwise nothing valid to send, or no master yet (DAQ before CONNECT) */
        {
            uz_xcp_gateway_send_datagram(self, fill, batch_start);
            uz_xcp_gateway_supervise_master(self);
            /* Lets lwIP's tcpip thread and the receive task run between
             * datagrams. They run at this task's priority, FreeRTOS does not
             * preempt between equal priorities, and with
             * LWIP_TCPIP_CORE_LOCKING lwip_sendto never blocks: without the
             * yield, a command arriving during a burst of DAQ datagrams waited
             * in lwIP's mailbox until the whole burst was sent. Bench
             * 2026-11-18, 900 B/cycle, 13-datagram bursts: commands back to
             * back 583 us median at equal priority, 317 us with this task one
             * priority lower. The yield does the same (4-segment trigger: 252
             * vs 251 us) for about 2 % of the A53, and keeps this task above
             * the application's priority-1 tasks (polled I2C, CAN), next to
             * which the lower priority showed rare delays of 5-29 ms. */
            taskYIELD();
        }
    }
    else
    {
        /* Both queues empty: wait for the IPI handler's signal, so that a
         * response on an idle link goes out at once. */
        (void)xSemaphoreTake(gateway.transmit_signal, pdMS_TO_TICKS(UZ_XCP_GATEWAY_IDLE_WAIT_MS));
    }
}

/* A new session: the queued DAQ backlog belongs to the old one. The response
 * queue is NOT reset: it may already hold the response to the new master's
 * first command. */
static void uz_xcp_gateway_follow_master_change(uz_xcp_gateway_transmitter_t *self)
{
    const uint32_t generation = gateway.master.generation;
    if (self->master_generation != generation)
    {
        self->master_generation = generation;
        (void)xQueueReset(gateway.daq_queue);
        self->counter = 0U;
        self->failed_sends_in_a_row = 0U;
    }
}

/* Responses first. */
static bool uz_xcp_gateway_take_frame(uz_xcp_gateway_frame_t *frame)
{
    bool taken = (xQueueReceive(gateway.response_queue, frame, 0U) == pdTRUE);
    if (!taken)
    {
        taken = (xQueueReceive(gateway.daq_queue, frame, 0U) == pdTRUE);
    }
    return (taken);
}

/* The queue whose next frame goes into the datagram next (responses first),
 * or NULL if both are empty. */
static QueueHandle_t uz_xcp_gateway_peek_frame(uz_xcp_gateway_frame_t *frame)
{
    QueueHandle_t queue = NULL;
    if (xQueuePeek(gateway.response_queue, frame, 0U) == pdTRUE)
    {
        queue = gateway.response_queue;
    }
    else if (xQueuePeek(gateway.daq_queue, frame, 0U) == pdTRUE)
    {
        queue = gateway.daq_queue;
    }
    else
    {
        /* both empty */
    }
    return (queue);
}

/* Appends self->frame to the datagram being built, if its frames are intact. */
static uint32_t uz_xcp_gateway_append_frame(uz_xcp_gateway_transmitter_t *self, uint32_t fill)
{
    uint32_t new_fill = fill;
    if (uz_xcp_gateway_stamp_counters(self))
    {
        (void)memcpy(&self->buffers[self->next_buffer][fill], &self->frame.bytes[0], self->frame.length);
        new_fill = fill + self->frame.length;
    }
    return (new_fill);
}

/* Fills the datagram without blocking; responses keep priority. */
static uint32_t uz_xcp_gateway_top_up_datagram(uz_xcp_gateway_transmitter_t *self, uint32_t fill)
{
    uint32_t new_fill = fill;
    bool fits = true;
    while (fits)
    {
        const QueueHandle_t queue = uz_xcp_gateway_peek_frame(&self->frame);
        fits = (queue != NULL) && ((new_fill + self->frame.length) <= UZ_XCP_DATAGRAM_MAX_BYTES);
        if (fits)
        {
            (void)xQueueReceive(queue, &self->frame, 0U); /* single consumer: the item just peeked */
            new_fill = uz_xcp_gateway_append_frame(self, new_fill);
        }
    }
    return (new_fill);
}

/* Stamps the transmission-order counter into every frame of self->frame,
 * advanced by the losses each frame reports (gap on the wire). An item whose
 * frames do not chain up exactly is counted and dropped: impossible unless
 * memory is corrupt. */
static bool uz_xcp_gateway_stamp_counters(uz_xcp_gateway_transmitter_t *self)
{
    const uz_xcp_datagram_t item = {.bytes = &self->frame.bytes[0], .length = self->frame.length};
    const bool valid = uz_xcp_frame_is_valid_chain(&item, UZ_XCP_DATAGRAM_MAX_BYTES);
    if (valid)
    {
        uint32_t offset = 0U;
        uint16_t dlc = uz_xcp_frame_get_dlc(&item, offset);
        while (dlc != 0U)
        {
            self->counter = uz_xcp_frame_stamp_counter(&self->frame.bytes[offset], self->counter);
            offset = uz_xcp_frame_get_next_offset(offset, dlc);
            dlc = uz_xcp_frame_get_dlc(&item, offset);
        }
    }
    else
    {
        uz_xcp_gateway_tx_malformed_count++;
    }
    return (valid);
}

static void uz_xcp_gateway_send_datagram(uz_xcp_gateway_transmitter_t *self, uint32_t length, uint64_t batch_start)
{
    struct sockaddr_in destination = {0};
    taskENTER_CRITICAL();
    destination = gateway.master.endpoint; /* consistent copy against a concurrent endpoint change */
    taskEXIT_CRITICAL();
    uz_xcp_gateway_profile_add_batching(batch_start);
    ssize_t sent = -1;
    uint32_t attempt = 0U;
    bool done = false;
    while (!done)
    {
        if (attempt != 0U)
        {
            vTaskDelay(1U); /* one tick: the GEM drains its TX ring in hardware */
        }
        const uint64_t send_start = uz_xcp_gateway_profile_now();
        // cppcheck-suppress misra-c2012-11.3 //. the socket API takes a generic socket address
        sent = lwip_sendto(gateway.udp_socket, &self->buffers[self->next_buffer][0], length, 0, (struct sockaddr *)&destination, (socklen_t)sizeof(destination));
        uz_xcp_gateway_profile_add_sendto(send_start, (sent >= 0), length);
        if (sent >= 0)
        {
            done = true;
        }
        else
        {
            uz_xcp_gateway_sendto_error_count++;
            attempt++;
            done = (attempt > UZ_XCP_GATEWAY_SEND_RETRY_MAX);
        }
    }
    if (sent < 0)
    {
        uz_xcp_gateway_sendto_dropped_count++; /* stamped frames lost: a gap in the wire counter */
        self->failed_sends_in_a_row++;
    }
    else
    {
        /* Queued: the DMA may read this buffer until the frame is sent. A
         * failed send left no descriptor on it, so it is used again. */
        self->next_buffer = (self->next_buffer + 1U) % UZ_XCP_GATEWAY_TX_BUFFERS;
        self->failed_sends_in_a_row = 0U;
    }
}

/* Master supervision (uz_xcp_gateway.h): nothing has been sendable for a
 * while, or (if enabled) the master has been silent too long while data is
 * streaming. */
static void uz_xcp_gateway_supervise_master(uz_xcp_gateway_transmitter_t *self)
{
    const char *lost_reason = NULL;
    if (self->failed_sends_in_a_row >= UZ_XCP_GATEWAY_SEND_FAIL_LIMIT)
    {
        lost_reason = "session closed, sends to the master keep failing:";
    }
    // cppcheck-suppress knownConditionTrueFalse //. always false unless UZ_XCP_GATEWAY_MASTER_TIMEOUT_MS is set
    if (uz_xcp_gateway_master_is_silent())
    {
        lost_reason = "session closed, master silent too long:";
    }
    const bool master_valid = gateway.master.is_valid;
    if ((lost_reason != NULL) && master_valid)
    {
        self->failed_sends_in_a_row = 0U;
        uz_xcp_gateway_close_lost_session(lost_reason);
    }
}

static bool uz_xcp_gateway_master_is_silent(void)
{
    bool silent = false;
#if UZ_XCP_GATEWAY_MASTER_TIMEOUT_MS > 0U
    silent = ((TickType_t)(xTaskGetTickCount() - gateway.master.last_receive_tick) > pdMS_TO_TICKS(UZ_XCP_GATEWAY_MASTER_TIMEOUT_MS));
#endif
    return (silent);
}

/* Closes the session from the gateway side. The R5 engine is told with a
 * regular XCP DISCONNECT through the command ring; it stops DAQ and answers,
 * and that answer is not sent because the endpoint is forgotten first.
 * Transmit task only. */
static void uz_xcp_gateway_close_lost_session(const char *reason)
{
    static const uint8_t disconnect_frame[UZ_XCP_TL_HEADER_BYTES + 1U] = {0x01U, 0x00U, 0x00U, 0x00U, UZ_XCP_GATEWAY_CC_DISCONNECT};
    const uz_xcp_datagram_t disconnect = {.bytes = &disconnect_frame[0], .length = (uint32_t)sizeof(disconnect_frame)};
    struct sockaddr_in master = {0};
    taskENTER_CRITICAL();
    master = gateway.master.endpoint;
    gateway.master.is_valid = false; /* the IPI handler drops DAQ, the transmit task sends nothing */
    taskEXIT_CRITICAL();
    uz_xcp_gateway_master_lost_count++;
    (void)uz_xcp_gateway_write_command(&disconnect);
    (void)xQueueReset(gateway.daq_queue); /* the backlog has no receiver any more */
    uz_xcp_gateway_print_master(reason, &master);
}

/*----------------------------------------------------------------------------
 * Init
 *--------------------------------------------------------------------------*/

static uz_xcp_gateway_status_t uz_xcp_gateway_create_queues(void)
{
    uz_xcp_gateway_status_t status = UZ_XCP_GATEWAY_OK;
    gateway.daq_queue = xQueueCreate(UZ_XCP_GATEWAY_DAQ_QUEUE_DEPTH, sizeof(uz_xcp_gateway_frame_t));
    gateway.response_queue = xQueueCreate(UZ_XCP_GATEWAY_RESPONSE_QUEUE_DEPTH, sizeof(uz_xcp_gateway_frame_t));
    gateway.transmit_signal = xSemaphoreCreateBinary();
    if ((gateway.daq_queue == NULL) || (gateway.response_queue == NULL) || (gateway.transmit_signal == NULL))
    {
        status = UZ_XCP_GATEWAY_ERROR_QUEUES;
    }
    return (status);
}

static uz_xcp_gateway_status_t uz_xcp_gateway_open_socket(void)
{
    uz_xcp_gateway_status_t status = UZ_XCP_GATEWAY_OK;
    gateway.udp_socket = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (gateway.udp_socket < 0)
    {
        status = UZ_XCP_GATEWAY_ERROR_SOCKET;
    }
    else
    {
        struct sockaddr_in address = {0};
        address.sin_family = AF_INET;
        address.sin_port = lwip_htons(UZ_XCP_GATEWAY_UDP_PORT);
        address.sin_addr.s_addr = lwip_htonl(INADDR_ANY);
        // cppcheck-suppress misra-c2012-11.3 //. the socket API takes a generic socket address
        if (lwip_bind(gateway.udp_socket, (struct sockaddr *)&address, (socklen_t)sizeof(address)) < 0)
        {
            (void)lwip_close(gateway.udp_socket);
            gateway.udp_socket = -1;
            status = UZ_XCP_GATEWAY_ERROR_BIND;
        }
    }
    return (status);
}

static uz_xcp_gateway_status_t uz_xcp_gateway_start_tasks(uint32_t thread_stack_size, uint32_t thread_priority)
{
    uz_xcp_gateway_status_t status = UZ_XCP_GATEWAY_OK;
    if (sys_thread_new("xcp_gw_rx", uz_xcp_gateway_receive_task, NULL, (int)thread_stack_size, (int)thread_priority) == NULL)
    {
        status = UZ_XCP_GATEWAY_ERROR_RX_TASK;
    }
    else if (sys_thread_new("xcp_gw_tx", uz_xcp_gateway_transmit_task, NULL, (int)thread_stack_size, (int)thread_priority) == NULL)
    {
        status = UZ_XCP_GATEWAY_ERROR_TX_TASK;
    }
    else
    {
        /* both tasks run */
    }
    return (status);
}
#endif /* UZ_XCP_ENABLE */
