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
#include "uz_xcp_transport.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include <stddef.h>
#include <string.h>
#include "xparameters.h" /* XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK */
#include "xipipsu.h"
#include "xtime_l.h" /* XTime_GetTime, COUNTS_PER_USECOND */
#include "uz_xcp_ocm.h"
#include "uz_xcp_frame.h"
#include "../uz_HAL.h"
#include "../../third_party/xcplite/xcplite.h" /* XcpCommand */
#include "../../third_party/xcplite/xcptl.h"   /* XcpTlSendCrm, XcpTlWaitForTransmitQueueEmpty */
#include "../../third_party/xcplite/queue.h"   /* queueInit, queueAcquire, queuePush */

#if XCPTL_MAX_CTO_SIZE != UZ_XCP_MAX_CTO_BYTES
#error "XCPTL_MAX_CTO_SIZE (engine) must be UZ_XCP_MAX_CTO_BYTES (uz_xcp_ocm.h)"
#endif
#if XCPTL_MAX_DTO_SIZE != UZ_XCP_MAX_DTO_BYTES
#error "XCPTL_MAX_DTO_SIZE (xcplib_r5_cfg.h) must be UZ_XCP_MAX_DTO_BYTES (uz_xcp_ocm.h)"
#endif
#if XCPTL_MAX_SEGMENT_SIZE != UZ_XCP_DATAGRAM_MAX_BYTES
#error "XCPTL_MAX_SEGMENT_SIZE (xcplib_r5_cfg.h) must be UZ_XCP_DATAGRAM_MAX_BYTES (uz_xcp_ocm.h)"
#endif
#if XCPTL_TRANSPORT_LAYER_HEADER_SIZE != UZ_XCP_TL_HEADER_BYTES
#error "XCPTL_TRANSPORT_LAYER_HEADER_SIZE (engine) must be UZ_XCP_TL_HEADER_BYTES (uz_xcp_ocm.h)"
#endif

/* DAQ notification: the A53 empties the DAQ ring at every IPI. The ISR
 * signals when UZ_XCP_DAQ_NOTIFY_BYTES were published since the last IPI
 * (sets the size of the A53's bursts; 4 KB = about three full datagrams), or
 * when the oldest unsignalled data is UZ_XCP_DAQ_NOTIFY_US old (sets the
 * latency at low data rates; counted in whole control periods). */
#ifndef UZ_XCP_DAQ_NOTIFY_BYTES
#define UZ_XCP_DAQ_NOTIFY_BYTES 4096U
#endif
#ifndef UZ_XCP_DAQ_NOTIFY_US
#define UZ_XCP_DAQ_NOTIFY_US 1000U
#endif

/* Longest wait for the A53 to take the DAQ data before a DAQ stop or
 * DISCONNECT response (main loop: commands wait meanwhile). */
#define UZ_XCP_TRANSMIT_QUEUE_WAIT_MAX_MS 20U

/* A command runs only if the response ring has room for two maximal
 * responses (the response and an event or SERV_TEXT it may cause). */
#define UZ_XCP_RESPONSE_SPACE_BYTES (2U * (UZ_XCP_TL_HEADER_BYTES + UZ_XCP_MAX_CTO_BYTES))

/* sw/isr.c: one instance for all IPIs. */
extern XIpiPsu IPI_instance;

/* Measurement variables. The XCP master reads them by address (A2L, tools/
 * xcp_test), so they are volatile: the master accesses them without the
 * compiler knowing. static: no other file uses them. They stay at file scope
 * although most are used in one function only (MISRA 8.9): a function-scope
 * static gets a compiler-made symbol name, and the master finds them by name. */
// cppcheck-suppress-begin misra-c2012-8.9
static volatile uint32_t uz_xcp_transport_dto_lost_count = 0U;         /**< DTOs lost because the DAQ ring was full, with the ODTs the engine skips after a refused one: the only R5-side DAQ loss */
static volatile uint32_t uz_xcp_transport_response_count = 0U;         /**< responses and events written to the response ring */
static volatile uint32_t uz_xcp_transport_response_lost_count = 0U;    /**< responses refused by the response ring (must stay 0) */
static volatile uint32_t uz_xcp_transport_command_count = 0U;          /**< command datagrams executed */
static volatile uint32_t uz_xcp_transport_command_wait_count = 0U;     /**< main-loop passes that left a command waiting for room in the response ring */
static volatile uint32_t uz_xcp_transport_command_corrupt_count = 0U;  /**< corrupt command records skipped (must stay 0) */
// cppcheck-suppress-end misra-c2012-8.9

typedef struct
{
    uz_xcp_datagram_t datagram; /* stays valid until the record is released */
    uint32_t offset;            /* next frame                               */
    bool in_progress;
    uint32_t packet_words[UZ_XCP_MAX_CTO_BYTES / sizeof(uint32_t)]; /* the packet the engine runs */
} uz_xcp_transport_command_t;

/* The engine's opaque transmit queue (queue.h) is this transport. */
struct Queue
{
    bool is_ready;
    uz_xcp_rings_t rings;
    volatile bool sampling_daq;   /* set only while the control ISR runs the DAQ events */
    uint32_t unsignalled_bytes;   /* DAQ bytes published since the last notification */
    uint32_t unsignalled_periods; /* control cycles the oldest of them waits */
    uint32_t notify_periods;      /* UZ_XCP_DAQ_NOTIFY_US in control cycles, >= 1 */
    uint32_t daq_lost_pending;    /* DTOs lost since the last DTO that got into the ring (control ISR) */
    uint32_t response_lost_report; /* DTO losses left when DAQ stopped, for the next response (main loop) */
    uz_xcp_transport_command_t command;
};

static struct Queue transport = {0};

static bool uz_xcp_transport_connect(uint8_t mode);
static uint8_t uz_xcp_transport_start_daq(void);
static void uz_xcp_transport_stop_daq(void);
static uint8_t *uz_xcp_transport_reserve_dto(uint16_t size);
static uint8_t *uz_xcp_transport_reserve_response(uint16_t size);
static uint16_t uz_xcp_transport_get_reportable(uint32_t losses);
static void uz_xcp_transport_notify_a53(void);
static uint32_t uz_xcp_transport_get_time_counts(void);
static void uz_xcp_transport_notify_daq(uint32_t published_bytes);
static void uz_xcp_transport_publish_response(void);
static bool uz_xcp_transport_take_next_command_datagram(void);
static bool uz_xcp_transport_execute_frames(void);

void uz_xcp_transport_init(uint32_t isr_frequency_Hz)
{
    uz_assert(isr_frequency_Hz > 0U);
    uz_assert_false(transport.is_ready);
    /* Rounded up, at least one control period. */
    const uint64_t notify_periods = (((uint64_t)UZ_XCP_DAQ_NOTIFY_US * isr_frequency_Hz) + 999999U) / 1000000U;
    transport.notify_periods = (notify_periods > 0U) ? (uint32_t)notify_periods : 1U;
    transport.rings = uz_xcp_ocm_init_rings();
    uz_ocmRing_start_producer(transport.rings.daq);
    uz_ocmRing_start_producer(transport.rings.response);
    uz_ocmRing_start_consumer(transport.rings.command);
    ApplXcpRegisterConnectCallback(uz_xcp_transport_connect);
    ApplXcpRegisterStartDaqCallback(uz_xcp_transport_start_daq);
    ApplXcpRegisterStopDaqCallback(uz_xcp_transport_stop_daq);
    transport.is_ready = true;
}

void uz_xcp_transport_begin_daq_cycle(void)
{
    transport.sampling_daq = true;
}

void uz_xcp_transport_end_daq_cycle(void)
{
    transport.sampling_daq = false;
    uz_xcp_transport_notify_daq(uz_ocmRing_publish(transport.rings.daq));
}

void uz_xcp_transport_execute_commands(void)
{
    const bool has_work = transport.command.in_progress || (uz_ocmRing_poll(transport.rings.command) != 0U);
    if (has_work)
    {
        bool waiting = false;
        bool more_datagrams = true;
        while (more_datagrams && (!waiting))
        {
            if (!transport.command.in_progress)
            {
                transport.command.in_progress = uz_xcp_transport_take_next_command_datagram();
            }
            if (transport.command.in_progress)
            {
                waiting = !uz_xcp_transport_execute_frames();
                if (!waiting)
                {
                    transport.command.in_progress = false;
                    uz_xcp_transport_command_count++;
                    uz_ocmRing_release(transport.rings.command); /* the A53 may reuse the space */
                }
            }
            else
            {
                more_datagrams = false; /* everything up to the last poll is done */
                uz_ocmRing_release(transport.rings.command); /* also the space of corrupt records that were skipped */
            }
        }
        if (waiting)
        {
            uz_xcp_transport_command_wait_count++;
        }
        uz_xcp_transport_command_corrupt_count = uz_ocmRing_get_resync_count(transport.rings.command);
    }
}

/*----------------------------------------------------------------------------
 * Engine transmit queue (queue.h). The engine uses queueAcquire/queuePush for
 * DTOs (control ISR) and for events and SERV_TEXT (command context); the
 * consumer functions belong to the A53.
 *--------------------------------------------------------------------------*/

tQueueHandle queueInit(size_t queue_buffer_size)
{
    (void)queue_buffer_size; /* the rings have fixed sizes (uz_xcp_ocm.h) */
    return (&transport);
}

/* The buffer's handle is the ring the message went into. */
tQueueBuffer queueAcquire(tQueueHandle queue_handle, uint16_t payload_size)
{
    uz_assert(queue_handle == &transport);
    /* Rounded up to XCPTL_PACKET_ALIGNMENT (4): the dlc includes the fill,
     * so the next message in a datagram starts aligned. */
    const uint16_t size = (uint16_t)(((uint32_t)payload_size + 3U) & ~3U);
    tQueueBuffer buffer = {.handle = NULL, .buffer = NULL, .size = 0U};
    uz_ocmRing_t *ring = transport.rings.response;
    uint8_t *payload = NULL;
    if (transport.sampling_daq)
    {
        ring = transport.rings.daq;
        payload = uz_xcp_transport_reserve_dto(size);
    }
    else
    {
        payload = uz_xcp_transport_reserve_response(size);
    }
    if (payload != NULL)
    {
        buffer.handle = ring;
        buffer.buffer = payload;
        buffer.size = size;
    }
    return (buffer);
}

/* DTOs are published once per control cycle (uz_xcp_transport_end_daq_cycle());
 * an event from command context goes out at once. */
void queuePush(tQueueHandle queue_handle, const tQueueBuffer *queue_buffer, bool priority)
{
    uz_assert(queue_handle == &transport);
    uz_assert_not_NULL(queue_buffer);
    (void)priority;
    if (queue_buffer->handle == transport.rings.response)
    {
        uz_xcp_transport_publish_response();
    }
}

/* Engine hook XCP_DAQ_LOST (xcplib_r5_cfg.h), control ISR: after a refused
 * DTO the engine skips the remaining ODTs of that DAQ list for this event. */
void uz_xcp_transport_add_lost_dtos(uint16_t dtos)
{
    uz_xcp_transport_dto_lost_count += dtos;
    transport.daq_lost_pending += dtos;
}

/*----------------------------------------------------------------------------
 * Engine callbacks at CONNECT and at DAQ start and stop (command context, no
 * DAQ event runs at start and stop): every DTO loss is reported in the
 * transport layer counter, within one measurement and one session.
 *--------------------------------------------------------------------------*/

/* Losses of an earlier session are forgotten. */
static bool uz_xcp_transport_connect(uint8_t mode)
{
    (void)mode;
    transport.response_lost_report = 0U;
    return (true);
}

/* Losses not reported yet belong to an earlier measurement and are forgotten. */
static uint8_t uz_xcp_transport_start_daq(void)
{
    transport.daq_lost_pending = 0U;
    transport.response_lost_report = 0U;
    return (CRC_CMD_OK);
}

/* The DTO losses that no DTO has reported yet go into the next response, so
 * that the master sees the losses at the end of a measurement as well. */
static void uz_xcp_transport_stop_daq(void)
{
    transport.response_lost_report += transport.daq_lost_pending;
    transport.daq_lost_pending = 0U;
}

/*----------------------------------------------------------------------------
 * Engine transport layer (xcptl.h)
 *--------------------------------------------------------------------------*/

/* Command response (XcpCommand, main loop). Room for it was checked before
 * the command ran (uz_xcp_transport_execute_frames()). */
void XcpTlSendCrm(const uint8_t *data, uint8_t size)
{
    uz_assert_not_NULL(data);
    uint8_t *const payload = uz_xcp_transport_reserve_response(size);
    if (payload != NULL)
    {
        (void)memcpy(payload, data, size);
        uz_xcp_transport_publish_response();
    }
}

/* Called by the engine before the response to a DAQ stop or DISCONNECT.
 * Everything the ISR reserved is published at the end of its cycle; signal
 * the A53 and wait until it has taken the data out of the DAQ ring, at most
 * UZ_XCP_TRANSMIT_QUEUE_WAIT_MAX_MS. The A53 takes a limited amount per IPI
 * and the ISR no longer signals it, so it is signalled again every
 * UZ_XCP_DAQ_NOTIFY_US until the ring is empty.
 * The last DTOs are then in the A53's DAQ queue, not yet on the wire, and the
 * A53 sends responses before waiting DAQ data: the response can reach the
 * master before the last DTOs. */
bool XcpTlWaitForTransmitQueueEmpty(uint16_t timeout_ms)
{
    uint32_t wait_ms = timeout_ms;
    if (wait_ms > UZ_XCP_TRANSMIT_QUEUE_WAIT_MAX_MS)
    {
        wait_ms = UZ_XCP_TRANSMIT_QUEUE_WAIT_MAX_MS;
    }
    const uint32_t wait_counts = wait_ms * 1000U * COUNTS_PER_USECOND;
    const uint32_t notify_counts = UZ_XCP_DAQ_NOTIFY_US * COUNTS_PER_USECOND;
    const uint32_t start_counts = uz_xcp_transport_get_time_counts();
    uint32_t notified_counts = start_counts;
    uz_xcp_transport_notify_a53();
    bool drained = uz_ocmRing_is_drained(transport.rings.daq);
    bool timed_out = false;
    while ((!drained) && (!timed_out))
    {
        const uint32_t now_counts = uz_xcp_transport_get_time_counts();
        timed_out = ((now_counts - start_counts) >= wait_counts);
        if ((now_counts - notified_counts) >= notify_counts)
        {
            uz_xcp_transport_notify_a53();
            notified_counts = now_counts;
        }
        drained = uz_ocmRing_is_drained(transport.rings.daq);
    }
    return (drained);
}

/*----------------------------------------------------------------------------
 * Internal
 *--------------------------------------------------------------------------*/

/* Room for one DTO in the DAQ ring (control ISR). The record header is the
 * transport layer header: its counter field reports the DTOs lost before this
 * one, the A53 stamps the counter. */
static uint8_t *uz_xcp_transport_reserve_dto(uint16_t size)
{
    const uint32_t lost = transport.daq_lost_pending;
    const uint16_t reported = uz_xcp_transport_get_reportable(lost);
    uint8_t *const payload = uz_ocmRing_reserve(transport.rings.daq, size, reported);
    if (payload == NULL)
    {
        uz_xcp_transport_dto_lost_count++;
        transport.daq_lost_pending = lost + 1U;
    }
    else
    {
        transport.daq_lost_pending = lost - reported; /* a larger loss goes on with the next DTOs */
    }
    return (payload);
}

/* Room for one response or event in the response ring (command context). Its
 * counter field reports the DTO losses left from the end of a measurement
 * (uz_xcp_transport_stop_daq()). */
static uint8_t *uz_xcp_transport_reserve_response(uint16_t size)
{
    const uint16_t reported = uz_xcp_transport_get_reportable(transport.response_lost_report);
    uint8_t *const payload = uz_ocmRing_reserve(transport.rings.response, size, reported);
    if (payload == NULL)
    {
        uz_xcp_transport_response_lost_count++;
    }
    else
    {
        transport.response_lost_report -= reported;
    }
    return (payload);
}

/* Losses one message can report in its counter field; a larger loss goes on
 * with the next messages (UZ_XCP_CTR_SKIP_MAX). */
static uint16_t uz_xcp_transport_get_reportable(uint32_t losses)
{
    uint16_t reportable = (uint16_t)UZ_XCP_CTR_SKIP_MAX;
    if (losses < UZ_XCP_CTR_SKIP_MAX)
    {
        reportable = (uint16_t)losses;
    }
    return (reportable);
}

static void uz_xcp_transport_notify_a53(void)
{
    (void)XIpiPsu_TriggerIpi(&IPI_instance, XPAR_XIPIPS_TARGET_PSU_CORTEXA53_0_CH0_MASK);
}

/* Free-running counter of the BSP sleep functions (PS timer: no access to the
 * PL from the main loop). It wraps, so only differences are meaningful. */
static uint32_t uz_xcp_transport_get_time_counts(void)
{
    XTime counts = 0U;
    XTime_GetTime(&counts);
    return ((uint32_t)counts);
}

static void uz_xcp_transport_notify_daq(uint32_t published_bytes)
{
    transport.unsignalled_bytes += published_bytes;
    /* While DTOs are lost the ring is full and nothing new is published, but
     * the A53 empties the ring only when it is notified: keep notifying it at
     * the pace for old data until a DTO gets into the ring again. */
    if ((transport.unsignalled_bytes != 0U) || (transport.daq_lost_pending != 0U))
    {
        transport.unsignalled_periods++;
        const bool enough_data = (transport.unsignalled_bytes >= UZ_XCP_DAQ_NOTIFY_BYTES);
        const bool old_data = (transport.unsignalled_periods >= transport.notify_periods);
        if (enough_data || old_data)
        {
            uz_xcp_transport_notify_a53();
            transport.unsignalled_bytes = 0U;
            transport.unsignalled_periods = 0U;
        }
    }
}

static void uz_xcp_transport_publish_response(void)
{
    (void)uz_ocmRing_publish(transport.rings.response);
    uz_xcp_transport_response_count++;
    uz_xcp_transport_notify_a53();
}

/* One command record is one UDP datagram with one or more frames (e.g.
 * CANape block-mode bursts). */
static bool uz_xcp_transport_take_next_command_datagram(void)
{
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    const bool found = uz_ocmRing_read_next(transport.rings.command, &record);
    if (found)
    {
        transport.command.datagram.bytes = &record.message[UZ_OCMRING_HEADER_BYTES];
        transport.command.datagram.length = record.payload_bytes;
        transport.command.offset = 0U;
    }
    return (found);
}

/* Executes the frames of the current datagram. Padding or a malformed frame
 * ends the datagram. Returns false if a frame has to wait for room in the
 * response ring (the datagram resumes there at the next call). */
static bool uz_xcp_transport_execute_frames(void)
{
    bool has_room = true;
    uint16_t dlc = uz_xcp_frame_get_dlc(&transport.command.datagram, transport.command.offset);
    while ((dlc != 0U) && has_room)
    {
        has_room = uz_ocmRing_has_space_for(transport.rings.response, UZ_XCP_RESPONSE_SPACE_BYTES);
        if (has_room)
        {
            /* A longer frame is skipped: the engine asserts cmdLen <= MAX_CTO
             * (upstream xcpethtl.c checks it too). The gateway does not pass one on. */
            if (dlc <= UZ_XCP_MAX_CTO_BYTES)
            {
                /* The engine reads the packet as words, but a frame can start at
                 * any byte of the datagram: the engine gets a word-aligned copy. */
                const uint8_t *const packet = &transport.command.datagram.bytes[transport.command.offset + UZ_XCP_TL_HEADER_BYTES];
                (void)memcpy(transport.command.packet_words, packet, dlc);
                (void)XcpCommand(transport.command.packet_words, (uint8_t)dlc);
            }
            transport.command.offset = uz_xcp_frame_get_next_offset(transport.command.offset, dlc);
            dlc = uz_xcp_frame_get_dlc(&transport.command.datagram, transport.command.offset);
        }
    }
    return (has_room);
}
#endif /* UZ_XCP_ENABLE */
