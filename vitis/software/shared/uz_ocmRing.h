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
#ifndef UZ_OCMRING_H
#define UZ_OCMRING_H

/**
 * @file uz_ocmRing.h
 * @brief Ring buffer of variable-length records in memory that the R5 and the
 * A53 share (OCM). One producer core, one consumer core, no locks.
 *
 * Both applications compile uz_ocmRing.c (shared folder). Each core creates
 * its own object for a ring (uz_ocmRing_init()), which holds the local state
 * of that core and points at the shared parts:
 *  - the record area, written by the producer only,
 *  - the producer line (one cache line): write position, written by the producer only,
 *  - the consumer line (one cache line): read position, written by the consumer only.
 *
 * A core never writes a line that the other core writes, so cache maintenance
 * is enough for coherence: the producer cleans what it wrote before it
 * publishes the new write position, the consumer invalidates before it reads.
 *
 * A record is a 32-bit header {uint16 payload bytes, uint16 aux} followed by
 * the payload, padded to 4 bytes. In little endian the header is the XCP-on-
 * Ethernet transport layer header [dlc][ctr]. A record never wraps: if the
 * space up to the end of the area is too small, the producer writes a wrap
 * marker and continues at offset 0. The ring is full when the next record
 * would make the write position reach the read position (equal positions
 * mean empty).
 *
 * Producer: uz_ocmRing_start_producer(), then uz_ocmRing_reserve() -> write
 * payload -> ... -> uz_ocmRing_publish().
 * Consumer: uz_ocmRing_start_consumer(), then uz_ocmRing_poll() ->
 * uz_ocmRing_read_next() ... -> uz_ocmRing_release().
 *
 * Start-up: each side starts with its own position equal to the other side's
 * position, i.e. with an empty ring, whichever core comes first. A position
 * that is out of range (OCM content after power-up) is taken as 0.
 */

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Number of rings one application can create (static allocation): the
 * three rings of the XCP exchange (uz_xcp_ocm.h). It is set here and not in
 * uz_global_configuration.h, because the A53 application compiles this module
 * as well.
 */
#ifdef TEST
#define UZ_OCMRING_MAX_INSTANCES 256U
#else
#define UZ_OCMRING_MAX_INSTANCES 3U
#endif

/** Size of one shared position line: the A53 cache line (the R5 uses 32 bytes). */
#define UZ_OCMRING_LINE_BYTES 64U
/** Size of the record header {uint16 payload bytes, uint16 aux}. */
#define UZ_OCMRING_HEADER_BYTES 4U
/** Payload length in the header of a wrap marker. */
#define UZ_OCMRING_WRAP_MARKER 0xFFFFU

/**
 * @brief Object of one core for one ring (local state of that core).
 */
typedef struct uz_ocmRing_t uz_ocmRing_t;

/**
 * @brief One shared position line. Only position is part of the protocol;
 * counter is a diagnostic count its owner publishes with it.
 */
typedef struct
{
    volatile uint32_t position;
    volatile uint32_t counter;
    uint32_t reserved[(UZ_OCMRING_LINE_BYTES / 4U) - 2U];
} uz_ocmRing_line_t;

/**
 * @brief Where a ring lives. All addresses are in memory that both cores map.
 */
typedef struct
{
    uint8_t *records;                 /**< shared record area, 4-byte aligned                     */
    uint32_t size_bytes;              /**< size of the record area, multiple of 4                 */
    uint32_t max_payload_bytes;       /**< largest payload of one record, at most 0xFFFE; such a
                                           record must fit into the record area                   */
    uz_ocmRing_line_t *producer_line; /**< shared, written by the producer                        */
    uz_ocmRing_line_t *consumer_line; /**< shared, written by the consumer                        */
} uz_ocmRing_config_t;

/**
 * @brief One record handed to the consumer by uz_ocmRing_read_next().
 */
typedef struct
{
    const uint8_t *message; /**< header followed by the payload */
    uint16_t payload_bytes; /**< payload length from the header */
    uint16_t aux;           /**< aux field from the header      */
} uz_ocmRing_record_t;

/**
 * @brief Creates the object of the calling core for a ring. No shared memory
 * is touched; call uz_ocmRing_start_producer() or uz_ocmRing_start_consumer()
 * afterwards. Asserts if the configuration is not valid.
 *
 * @param config Location and size of the shared parts
 * @return Pointer to the ring object
 */
uz_ocmRing_t *uz_ocmRing_init(uz_ocmRing_config_t config);

/**
 * @brief Writes the data cache lines of an address range back to memory
 * (clean). R5: CP15 line operations without the interrupt lock of
 * Xil_DCacheFlushRange, so the producer can run in the control ISR. A53: the
 * BSP function.
 *
 * @param start First byte
 * @param bytes Length of the range
 */
void uz_ocmRing_clean_cache(const volatile void *start, uint32_t bytes);

/**
 * @brief Discards the data cache lines of an address range, so that the next
 * read comes from memory. On the A53 the BSP function also cleans, which is
 * harmless: a core never holds dirty lines of an area the other core writes.
 *
 * @param start First byte
 * @param bytes Length of the range
 */
void uz_ocmRing_invalidate_cache(const volatile void *start, uint32_t bytes);

/**
 * @brief Space one record takes in the ring: header plus payload padded to 4
 * bytes.
 *
 * @param payload_bytes Payload length
 * @return Bytes of the record
 */
uint32_t uz_ocmRing_get_record_bytes(uint32_t payload_bytes);

/*----------------------------------------------------------------------------
 * Producer
 *--------------------------------------------------------------------------*/

/**
 * @brief Makes the calling core the producer of the ring and starts with an
 * empty ring: write position = the consumer's read position.
 *
 * @param self Pointer to the ring object
 */
void uz_ocmRing_start_producer(uz_ocmRing_t *self);

/**
 * @brief Reserves a record and writes its header. The consumer position is
 * read from shared memory only when the last one seen leaves too little
 * space. The record stays invisible to the consumer until uz_ocmRing_publish().
 *
 * @param self Pointer to the ring object of the producer
 * @param payload_bytes Payload length, 1 ... max_payload_bytes
 * @param aux Value for the aux field of the header
 * @return Payload start (4-byte aligned, payload_bytes rounded up to 4 bytes
 * usable), or NULL if the ring is full or payload_bytes is out of range
 * (counted as dropped)
 */
uint8_t *uz_ocmRing_reserve(uz_ocmRing_t *self, uint32_t payload_bytes, uint16_t aux);

/**
 * @brief Makes every reserved record visible to the consumer: cleans the
 * records from the data cache, then publishes the write position (and the
 * dropped-records counter) in its own line.
 *
 * @param self Pointer to the ring object of the producer
 * @return Number of bytes published (records and wrap markers)
 */
uint32_t uz_ocmRing_publish(uz_ocmRing_t *self);

/**
 * @brief Checks whether the free space holds a record of payload_bytes now.
 * Reads the consumer position. The max_payload_bytes limit is not checked, so
 * a caller can ask for room for several records at once (one record of their
 * total size needs at least as much space as they do).
 *
 * @param self Pointer to the ring object of the producer
 * @param payload_bytes Payload length of the record
 * @return true if a record of payload_bytes fits into the free space
 */
bool uz_ocmRing_has_space_for(uz_ocmRing_t *self, uint32_t payload_bytes);

/**
 * @brief Checks whether the consumer has read everything published. Reads the
 * consumer position.
 *
 * @param self Pointer to the ring object of the producer
 * @return true if nothing published is left unread
 */
bool uz_ocmRing_is_drained(uz_ocmRing_t *self);

/*----------------------------------------------------------------------------
 * Consumer
 *--------------------------------------------------------------------------*/

/**
 * @brief Makes the calling core the consumer of the ring and starts with an
 * empty ring: read position = the producer's write position.
 *
 * @param self Pointer to the ring object
 */
void uz_ocmRing_start_consumer(uz_ocmRing_t *self);

/**
 * @brief Reads the producer position and invalidates the records published
 * since the last poll.
 *
 * @param self Pointer to the ring object of the consumer
 * @return Number of bytes available to read
 */
uint32_t uz_ocmRing_poll(uz_ocmRing_t *self);

/**
 * @brief Takes the next record up to the last poll and advances the local read
 * position. The record bytes stay valid until uz_ocmRing_release(). Corrupt
 * data (impossible length) skips everything up to the last poll and is
 * counted (uz_ocmRing_get_resync_count()).
 *
 * @param self Pointer to the ring object of the consumer
 * @param record The record, valid if true is returned
 * @return true if a record was taken, false if nothing is left
 */
bool uz_ocmRing_read_next(uz_ocmRing_t *self, uz_ocmRing_record_t *record);

/**
 * @brief Checks whether records are left up to the last poll.
 *
 * @param self Pointer to the ring object of the consumer
 * @return true if uz_ocmRing_read_next() would find more without a new poll
 */
bool uz_ocmRing_has_unread(const uz_ocmRing_t *self);

/**
 * @brief Hands the space of the records read so far back to the producer.
 *
 * @param self Pointer to the ring object of the consumer
 */
void uz_ocmRing_release(uz_ocmRing_t *self);

/**
 * @brief Number of times the consumer skipped corrupt data. Must stay 0.
 *
 * @param self Pointer to the ring object of the consumer
 * @return Resynchronisations since the start
 */
uint32_t uz_ocmRing_get_resync_count(const uz_ocmRing_t *self);

#endif /* UZ_OCMRING_H */
