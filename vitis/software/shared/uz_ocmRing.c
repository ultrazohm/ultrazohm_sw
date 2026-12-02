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
#include "uz_ocmRing.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE /* only the XCP transport uses the ring so far */
#include <stddef.h>
#include "uz_shared_HAL.h"
#if defined(ARMR5)
#include "xpseudo_asm.h" /* mtcp(), dsb(), XREG_CP15_* */
#else
#include "xil_cache.h"
#endif

#if defined(ARMR5)
#define UZ_OCMRING_R5_CACHE_LINE_BYTES 32U
#endif

typedef enum
{
    UZ_OCMRING_SIDE_NONE = 0,
    UZ_OCMRING_SIDE_PRODUCER,
    UZ_OCMRING_SIDE_CONSUMER
} uz_ocmRing_side_t;

struct uz_ocmRing_t
{
    bool is_ready;
    uz_ocmRing_side_t side; /* what the calling core is for this ring */
    uz_ocmRing_config_t config;
    /* producer side */
    uint32_t write_position;     /* the next record goes here               */
    uint32_t published_position; /* write position the consumer can see     */
    uint32_t read_position_seen; /* consumer position at the last check     */
    uint32_t dropped_records;    /* records refused: ring full or too large */
    /* consumer side */
    uint32_t read_position;       /* the next record to read            */
    uint32_t write_position_seen; /* producer position at the last poll */
    uint32_t resync_count;        /* corrupt data skipped               */
};

static uint32_t instance_counter = 0U;
static uz_ocmRing_t instances[UZ_OCMRING_MAX_INSTANCES] = {0};

static uz_ocmRing_t *uz_ocmRing_allocation(void);
static uint32_t uz_ocmRing_sanitize_position(const uz_ocmRing_t *self, uint32_t position);
static uint32_t uz_ocmRing_get_distance(const uz_ocmRing_t *self, uint32_t from, uint32_t to);
static void uz_ocmRing_clean_records(const uz_ocmRing_t *self, uint32_t from, uint32_t to);
static void uz_ocmRing_invalidate_records(const uz_ocmRing_t *self, uint32_t from, uint32_t to);
static void uz_ocmRing_refresh_read_position(uz_ocmRing_t *self);
static uint32_t uz_ocmRing_find_space(const uz_ocmRing_t *self, uint32_t record_bytes, uint32_t read_position);
static void uz_ocmRing_write_header(const uz_ocmRing_t *self, uint32_t position, uint16_t payload_bytes, uint16_t aux);
static uint16_t uz_ocmRing_read_u16(const uint8_t *bytes);
static uint32_t uz_ocmRing_get_readable_bytes(const uz_ocmRing_t *self);

uz_ocmRing_t *uz_ocmRing_init(uz_ocmRing_config_t config)
{
    uz_assert_not_NULL(config.records);
    uz_assert_not_NULL(config.producer_line);
    uz_assert_not_NULL(config.consumer_line);
    uz_assert((config.size_bytes != 0U) && ((config.size_bytes & 3U) == 0U));
    uz_assert((config.max_payload_bytes != 0U) && (config.max_payload_bytes < UZ_OCMRING_WRAP_MARKER));
    uz_assert(uz_ocmRing_get_record_bytes(config.max_payload_bytes) < config.size_bytes);
    uz_ocmRing_t *self = uz_ocmRing_allocation();
    self->config = config;
    return (self);
}

/*----------------------------------------------------------------------------
 * Cache maintenance by address range.
 * R5: CP15 line operations (32-byte lines) without the interrupt lock of
 * Xil_DCacheFlushRange, so the producer can run in the control ISR and the
 * consumer in the main loop without masking interrupts.
 * A53 (and host unit tests): the BSP functions. Xil_DCacheInvalidateRange also
 * cleans, which is harmless here: a core never holds dirty lines of an area
 * the other core writes.
 *--------------------------------------------------------------------------*/
#if defined(ARMR5)
void uz_ocmRing_clean_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t first_line = (uintptr_t)start & ~((uintptr_t)UZ_OCMRING_R5_CACHE_LINE_BYTES - 1U);
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t end = (uintptr_t)start + bytes;
    for (uintptr_t line = first_line; line < end; line += UZ_OCMRING_R5_CACHE_LINE_BYTES)
    {
        mtcp(XREG_CP15_CLEAN_INVAL_DC_LINE_MVA_POC, line);
    }
    dsb(); /* the write-back is complete before anything that follows */
}

void uz_ocmRing_invalidate_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t first_line = (uintptr_t)start & ~((uintptr_t)UZ_OCMRING_R5_CACHE_LINE_BYTES - 1U);
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t end = (uintptr_t)start + bytes;
    for (uintptr_t line = first_line; line < end; line += UZ_OCMRING_R5_CACHE_LINE_BYTES)
    {
        mtcp(XREG_CP15_INVAL_DC_LINE_MVA_POC, line);
    }
    dsb();
}
#else
void uz_ocmRing_clean_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    Xil_DCacheFlushRange((INTPTR)(uintptr_t)start, bytes);
}

void uz_ocmRing_invalidate_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    Xil_DCacheInvalidateRange((INTPTR)(uintptr_t)start, bytes);
}
#endif

uint32_t uz_ocmRing_get_record_bytes(uint32_t payload_bytes)
{
    return (UZ_OCMRING_HEADER_BYTES + ((payload_bytes + 3U) & ~3U));
}

/*----------------------------------------------------------------------------
 * Producer
 *--------------------------------------------------------------------------*/

void uz_ocmRing_start_producer(uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    uz_assert(self->side != UZ_OCMRING_SIDE_CONSUMER);
    self->side = UZ_OCMRING_SIDE_PRODUCER;
    uz_ocmRing_refresh_read_position(self);
    self->write_position = self->read_position_seen;
    self->published_position = self->read_position_seen;
    self->config.producer_line->position = self->write_position;
    self->config.producer_line->counter = self->dropped_records;
    uz_ocmRing_clean_cache(self->config.producer_line, (uint32_t)sizeof(uz_ocmRing_line_t));
}

uint8_t *uz_ocmRing_reserve(uz_ocmRing_t *self, uint32_t payload_bytes, uint16_t aux)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_PRODUCER);
    uint8_t *payload = NULL;
    const bool length_valid = (payload_bytes != 0U) && (payload_bytes <= self->config.max_payload_bytes);
    if (length_valid)
    {
        const uint32_t record_bytes = uz_ocmRing_get_record_bytes(payload_bytes);
        uint32_t start = uz_ocmRing_find_space(self, record_bytes, self->read_position_seen);
        if (start == self->config.size_bytes)
        {
            uz_ocmRing_refresh_read_position(self);
            start = uz_ocmRing_find_space(self, record_bytes, self->read_position_seen);
        }
        if (start != self->config.size_bytes)
        {
            if (start != self->write_position)
            {
                /* The tail is a multiple of 4 and not 0 (write_position < size_bytes). */
                uz_ocmRing_write_header(self, self->write_position, (uint16_t)UZ_OCMRING_WRAP_MARKER, 0U);
            }
            uz_ocmRing_write_header(self, start, (uint16_t)payload_bytes, aux);
            self->write_position = start + record_bytes;
            if (self->write_position == self->config.size_bytes)
            {
                self->write_position = 0U;
            }
            payload = &self->config.records[start + UZ_OCMRING_HEADER_BYTES];
        }
    }
    if (payload == NULL)
    {
        self->dropped_records++;
    }
    return (payload);
}

uint32_t uz_ocmRing_publish(uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_PRODUCER);
    const uint32_t published_bytes = uz_ocmRing_get_distance(self, self->published_position, self->write_position);
    if (published_bytes != 0U)
    {
        uz_ocmRing_clean_records(self, self->published_position, self->write_position); /* ends with a barrier */
        self->config.producer_line->position = self->write_position;
        self->config.producer_line->counter = self->dropped_records;
        uz_ocmRing_clean_cache(self->config.producer_line, (uint32_t)sizeof(uz_ocmRing_line_t));
        self->published_position = self->write_position;
    }
    return (published_bytes);
}

bool uz_ocmRing_has_space_for(uz_ocmRing_t *self, uint32_t payload_bytes)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_PRODUCER);
    uz_ocmRing_refresh_read_position(self);
    return (uz_ocmRing_find_space(self, uz_ocmRing_get_record_bytes(payload_bytes), self->read_position_seen) != self->config.size_bytes);
}

bool uz_ocmRing_is_drained(uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_PRODUCER);
    uz_ocmRing_refresh_read_position(self);
    return (self->read_position_seen == self->published_position);
}

/*----------------------------------------------------------------------------
 * Consumer
 *--------------------------------------------------------------------------*/

void uz_ocmRing_start_consumer(uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    uz_assert(self->side != UZ_OCMRING_SIDE_PRODUCER);
    self->side = UZ_OCMRING_SIDE_CONSUMER;
    uz_ocmRing_invalidate_cache(self->config.producer_line, (uint32_t)sizeof(uz_ocmRing_line_t));
    self->read_position = uz_ocmRing_sanitize_position(self, self->config.producer_line->position);
    self->write_position_seen = self->read_position;
    self->config.consumer_line->position = self->read_position;
    self->config.consumer_line->counter = self->resync_count;
    uz_ocmRing_clean_cache(self->config.consumer_line, (uint32_t)sizeof(uz_ocmRing_line_t));
}

uint32_t uz_ocmRing_poll(uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_CONSUMER);
    uz_ocmRing_invalidate_cache(self->config.producer_line, (uint32_t)sizeof(uz_ocmRing_line_t));
    const uint32_t write_position = self->config.producer_line->position;
    const bool position_valid = (write_position < self->config.size_bytes) && ((write_position & 3U) == 0U);
    uint32_t available_bytes = 0U;
    if (position_valid) /* otherwise it is checked again at the next poll */
    {
        if (write_position != self->write_position_seen)
        {
            uz_ocmRing_invalidate_records(self, self->write_position_seen, write_position);
            self->write_position_seen = write_position;
        }
        available_bytes = uz_ocmRing_get_distance(self, self->read_position, write_position);
    }
    return (available_bytes);
}

bool uz_ocmRing_read_next(uz_ocmRing_t *self, uz_ocmRing_record_t *record)
{
    uz_assert_not_NULL(self);
    uz_assert_not_NULL(record);
    uz_assert(self->side == UZ_OCMRING_SIDE_CONSUMER);
    bool found = false;
    bool corrupt = false;
    bool searching = (self->read_position != self->write_position_seen);
    while (searching)
    {
        const uint8_t *const header = &self->config.records[self->read_position];
        const uint32_t payload_bytes = uz_ocmRing_read_u16(&header[0]);
        if (payload_bytes == UZ_OCMRING_WRAP_MARKER)
        {
            /* A wrap marker cannot lie before the write position. */
            corrupt = (self->read_position < self->write_position_seen);
            self->read_position = 0U;
        }
        else
        {
            const uint32_t record_bytes = uz_ocmRing_get_record_bytes(payload_bytes);
            corrupt = (payload_bytes == 0U) || (payload_bytes > self->config.max_payload_bytes) || (record_bytes > uz_ocmRing_get_readable_bytes(self));
            if (!corrupt)
            {
                record->message = header;
                record->payload_bytes = (uint16_t)payload_bytes;
                record->aux = uz_ocmRing_read_u16(&header[2]);
                self->read_position += record_bytes;
                if (self->read_position == self->config.size_bytes)
                {
                    self->read_position = 0U;
                }
                found = true;
            }
        }
        searching = (!found) && (!corrupt) && (self->read_position != self->write_position_seen);
    }
    if (corrupt)
    {
        self->resync_count++;
        self->read_position = self->write_position_seen;
    }
    return (found);
}

bool uz_ocmRing_has_unread(const uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_CONSUMER);
    return (self->read_position != self->write_position_seen);
}

void uz_ocmRing_release(uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_CONSUMER);
    self->config.consumer_line->position = self->read_position;
    self->config.consumer_line->counter = self->resync_count;
    uz_ocmRing_clean_cache(self->config.consumer_line, (uint32_t)sizeof(uz_ocmRing_line_t));
}

uint32_t uz_ocmRing_get_resync_count(const uz_ocmRing_t *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->side == UZ_OCMRING_SIDE_CONSUMER);
    return (self->resync_count);
}

/*----------------------------------------------------------------------------
 * Internal
 *--------------------------------------------------------------------------*/

static uz_ocmRing_t *uz_ocmRing_allocation(void)
{
    uz_assert(instance_counter < UZ_OCMRING_MAX_INSTANCES);
    uz_ocmRing_t *self = &instances[instance_counter];
    uz_assert_false(self->is_ready);
    instance_counter++;
    self->is_ready = true;
    return (self);
}

/* A position read from shared memory; anything that is not one becomes 0. */
static uint32_t uz_ocmRing_sanitize_position(const uz_ocmRing_t *self, uint32_t position)
{
    uint32_t sanitized = 0U;
    if ((position < self->config.size_bytes) && ((position & 3U) == 0U))
    {
        sanitized = position;
    }
    return (sanitized);
}

/* Bytes from one position to another, going forward around the ring. */
static uint32_t uz_ocmRing_get_distance(const uz_ocmRing_t *self, uint32_t from, uint32_t to)
{
    uint32_t distance = to - from;
    if (to < from)
    {
        distance = (self->config.size_bytes - from) + to;
    }
    return (distance);
}

static void uz_ocmRing_clean_records(const uz_ocmRing_t *self, uint32_t from, uint32_t to)
{
    if (from < to)
    {
        uz_ocmRing_clean_cache(&self->config.records[from], to - from);
    }
    else if (from > to)
    {
        uz_ocmRing_clean_cache(&self->config.records[from], self->config.size_bytes - from);
        uz_ocmRing_clean_cache(&self->config.records[0], to);
    }
    else
    {
        /* nothing between the positions */
    }
}

static void uz_ocmRing_invalidate_records(const uz_ocmRing_t *self, uint32_t from, uint32_t to)
{
    if (from < to)
    {
        uz_ocmRing_invalidate_cache(&self->config.records[from], to - from);
    }
    else if (from > to)
    {
        uz_ocmRing_invalidate_cache(&self->config.records[from], self->config.size_bytes - from);
        uz_ocmRing_invalidate_cache(&self->config.records[0], to);
    }
    else
    {
        /* nothing between the positions */
    }
}

static void uz_ocmRing_refresh_read_position(uz_ocmRing_t *self)
{
    uz_ocmRing_invalidate_cache(self->config.consumer_line, (uint32_t)sizeof(uz_ocmRing_line_t));
    self->read_position_seen = uz_ocmRing_sanitize_position(self, self->config.consumer_line->position);
}

/* Where a record of record_bytes can start: at the write position, or at 0
 * after a wrap, without the write position reaching read_position. Returns
 * size_bytes if it does not fit. */
static uint32_t uz_ocmRing_find_space(const uz_ocmRing_t *self, uint32_t record_bytes, uint32_t read_position)
{
    const uint32_t write_position = self->write_position;
    uint32_t start = self->config.size_bytes;
    if (write_position >= read_position)
    {
        const uint32_t tail_bytes = self->config.size_bytes - write_position;
        const bool fits_in_tail = (tail_bytes > record_bytes) || ((tail_bytes == record_bytes) && (read_position != 0U));
        if (fits_in_tail)
        {
            start = write_position;
        }
        else if (record_bytes < read_position)
        {
            start = 0U; /* wrap: the tail is skipped */
        }
        else
        {
            /* full */
        }
    }
    else if (record_bytes < (read_position - write_position))
    {
        start = write_position;
    }
    else
    {
        /* full */
    }
    return (start);
}

static void uz_ocmRing_write_header(const uz_ocmRing_t *self, uint32_t position, uint16_t payload_bytes, uint16_t aux)
{
    uint8_t *const header = &self->config.records[position];
    header[0] = (uint8_t)(payload_bytes & 0xFFU);
    header[1] = (uint8_t)(payload_bytes >> 8U);
    header[2] = (uint8_t)(aux & 0xFFU);
    header[3] = (uint8_t)(aux >> 8U);
}

static uint16_t uz_ocmRing_read_u16(const uint8_t *bytes)
{
    return ((uint16_t)((uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << 8U)));
}

/* Bytes between the read position and the end of what the last poll saw; up to
 * the end of the record area if the producer has wrapped. */
static uint32_t uz_ocmRing_get_readable_bytes(const uz_ocmRing_t *self)
{
    uint32_t readable_bytes = self->config.size_bytes - self->read_position;
    if (self->write_position_seen >= self->read_position)
    {
        readable_bytes = self->write_position_seen - self->read_position;
    }
    return (readable_bytes);
}
#endif /* UZ_XCP_ENABLE */
