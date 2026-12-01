#ifdef TEST

#include "unity.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "test_assert_with_exception.h"
#include "mock_xil_cache.h"
#include "uz_ocmRing.h"

#define RING_BYTES 64U
#define MAX_PAYLOAD_BYTES 40U

/* Shared parts (as in OCM) and the ring object of each side. Every test gets
 * two new objects (UZ_OCMRING_MAX_INSTANCES is large for the tests). */
static uint8_t records[RING_BYTES];
static uz_ocmRing_line_t producer_line;
static uz_ocmRing_line_t consumer_line;
static uz_ocmRing_t *producer = NULL;
static uz_ocmRing_t *consumer = NULL;

static uz_ocmRing_config_t get_valid_config(void);
static void setup_both_sides(void);
static uint8_t *produce(uint32_t payload_bytes, uint16_t aux, uint8_t fill);
static uint32_t consume_all(void);

void setUp(void)
{
    Xil_DCacheFlushRange_Ignore();
    Xil_DCacheInvalidateRange_Ignore();
    (void)memset(records, 0xA5, sizeof(records));
    (void)memset(&producer_line, 0, sizeof(producer_line));
    (void)memset(&consumer_line, 0, sizeof(consumer_line));
    setup_both_sides();
}

void tearDown(void)
{
}

/*----------------------------------------------------------------------------
 * Start-up
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_producer_first_starts_at_the_consumer_position(void)
{
    consumer_line.position = 16U;
    producer_line.position = 0x12345678U;

    uz_ocmRing_start_producer(producer);
    uz_ocmRing_start_consumer(consumer);

    TEST_ASSERT_EQUAL_UINT32(16U, producer_line.position);
    TEST_ASSERT_EQUAL_UINT32(16U, consumer_line.position);
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_poll(consumer));
    TEST_ASSERT_EQUAL_PTR(&records[16U + UZ_OCMRING_HEADER_BYTES], uz_ocmRing_reserve(producer, 4U, 0U));
}

void test_uz_ocmRing_consumer_first_starts_at_the_producer_position(void)
{
    producer_line.position = 24U;
    consumer_line.position = 0x12345678U;

    uz_ocmRing_start_consumer(consumer);
    uz_ocmRing_start_producer(producer);

    TEST_ASSERT_EQUAL_UINT32(24U, consumer_line.position);
    TEST_ASSERT_EQUAL_UINT32(24U, producer_line.position);
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_poll(consumer));
    TEST_ASSERT_EQUAL_PTR(&records[24U + UZ_OCMRING_HEADER_BYTES], uz_ocmRing_reserve(producer, 4U, 0U));
}

void test_uz_ocmRing_start_producer_takes_an_out_of_range_position_as_0(void)
{
    consumer_line.position = RING_BYTES;
    producer_line.position = 0x55U;

    uz_ocmRing_start_producer(producer);

    TEST_ASSERT_EQUAL_UINT32(0U, producer_line.position);
}

void test_uz_ocmRing_start_producer_takes_an_unaligned_position_as_0(void)
{
    consumer_line.position = 6U;
    producer_line.position = 0x55U;

    uz_ocmRing_start_producer(producer);

    TEST_ASSERT_EQUAL_UINT32(0U, producer_line.position);
}

void test_uz_ocmRing_start_consumer_takes_an_out_of_range_position_as_0(void)
{
    producer_line.position = 0xFFFFFFF0U;
    consumer_line.position = 0x55U;

    uz_ocmRing_start_consumer(consumer);

    TEST_ASSERT_EQUAL_UINT32(0U, consumer_line.position);
}

void test_uz_ocmRing_start_consumer_takes_an_unaligned_position_as_0(void)
{
    producer_line.position = 10U;
    consumer_line.position = 0x55U;

    uz_ocmRing_start_consumer(consumer);

    TEST_ASSERT_EQUAL_UINT32(0U, consumer_line.position);
}

void test_uz_ocmRing_starts_empty_and_drained(void)
{
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_poll(consumer));
    TEST_ASSERT_FALSE(uz_ocmRing_has_unread(consumer));
    TEST_ASSERT_TRUE(uz_ocmRing_is_drained(producer));
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_publish(producer));
}

/*----------------------------------------------------------------------------
 * Round trip
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_round_trip_delivers_payload_and_aux(void)
{
    const uint8_t data[5] = {1U, 2U, 3U, 4U, 5U};
    uint8_t *const payload = uz_ocmRing_reserve(producer, sizeof(data), 0x1234U);
    TEST_ASSERT_NOT_NULL(payload);
    (void)memcpy(payload, data, sizeof(data));
    (void)uz_ocmRing_publish(producer);

    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    TEST_ASSERT_NOT_EQUAL(0U, uz_ocmRing_poll(consumer));
    const bool found = uz_ocmRing_read_next(consumer, &record);

    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_EQUAL_UINT16(5U, record.payload_bytes);
    TEST_ASSERT_EQUAL_HEX16(0x1234U, record.aux);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(data, &record.message[UZ_OCMRING_HEADER_BYTES], sizeof(data));
}

void test_uz_ocmRing_header_is_the_little_endian_xcp_transport_header(void)
{
    (void)produce(5U, 0x1234U, 0U);

    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);
    (void)uz_ocmRing_read_next(consumer, &record);

    const uint8_t expected_header[4] = {5U, 0U, 0x34U, 0x12U};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_header, record.message, 4U);
}

void test_uz_ocmRing_reserve_pads_records_to_4_bytes(void)
{
    uint8_t *const first = uz_ocmRing_reserve(producer, 5U, 0U);
    uint8_t *const second = uz_ocmRing_reserve(producer, 1U, 0U);

    TEST_ASSERT_EQUAL_PTR(&records[UZ_OCMRING_HEADER_BYTES], first);
    TEST_ASSERT_EQUAL_PTR(&records[(UZ_OCMRING_HEADER_BYTES + 8U) + UZ_OCMRING_HEADER_BYTES], second);
    TEST_ASSERT_EQUAL_UINT32((4U + 8U) + (4U + 4U), uz_ocmRing_publish(producer));
}

void test_uz_ocmRing_poll_reports_the_published_bytes(void)
{
    (void)produce(5U, 0U, 0U);
    (void)produce(8U, 0U, 0U);

    TEST_ASSERT_EQUAL_UINT32((4U + 8U) + (4U + 8U), uz_ocmRing_poll(consumer));
}

void test_uz_ocmRing_records_are_invisible_before_publish(void)
{
    uint8_t *const payload = uz_ocmRing_reserve(producer, 4U, 0U);
    TEST_ASSERT_NOT_NULL(payload);

    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_poll(consumer));
    TEST_ASSERT_FALSE(uz_ocmRing_read_next(consumer, &record));
}

void test_uz_ocmRing_publish_writes_the_write_position_to_the_producer_line(void)
{
    (void)produce(4U, 0U, 0U);

    TEST_ASSERT_EQUAL_UINT32(8U, producer_line.position);
}

void test_uz_ocmRing_release_writes_the_read_position_to_the_consumer_line(void)
{
    (void)produce(4U, 0U, 0U);

    (void)consume_all();

    TEST_ASSERT_EQUAL_UINT32(8U, consumer_line.position);
}

void test_uz_ocmRing_read_next_returns_records_in_order(void)
{
    (void)produce(4U, 1U, 0x11U);
    (void)produce(8U, 2U, 0x22U);
    (void)uz_ocmRing_poll(consumer);
    uz_ocmRing_record_t first = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    uz_ocmRing_record_t second = {.message = NULL, .payload_bytes = 0U, .aux = 0U};

    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &first));
    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &second));

    TEST_ASSERT_EQUAL_HEX16(1U, first.aux);
    TEST_ASSERT_EQUAL_HEX8(0x11U, first.message[UZ_OCMRING_HEADER_BYTES]);
    TEST_ASSERT_EQUAL_HEX16(2U, second.aux);
    TEST_ASSERT_EQUAL_UINT16(8U, second.payload_bytes);
    TEST_ASSERT_EQUAL_HEX8(0x22U, second.message[UZ_OCMRING_HEADER_BYTES]);
}

void test_uz_ocmRing_read_next_sees_only_records_up_to_the_last_poll(void)
{
    (void)produce(4U, 1U, 0U);
    (void)uz_ocmRing_poll(consumer);
    (void)produce(4U, 2U, 0U);
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};

    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_FALSE(uz_ocmRing_read_next(consumer, &record));
    (void)uz_ocmRing_poll(consumer);
    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_HEX16(2U, record.aux);
}

/*----------------------------------------------------------------------------
 * Refused records
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_reserve_refuses_payload_0_and_counts_it(void)
{
    uint8_t *const payload = uz_ocmRing_reserve(producer, 0U, 0U);
    (void)produce(4U, 0U, 0U); /* publishes the counter */

    TEST_ASSERT_NULL(payload);
    TEST_ASSERT_EQUAL_UINT32(1U, producer_line.counter);
}

void test_uz_ocmRing_reserve_refuses_payload_above_max_and_counts_it(void)
{
    uint8_t *const payload = uz_ocmRing_reserve(producer, MAX_PAYLOAD_BYTES + 1U, 0U);
    (void)produce(4U, 0U, 0U);

    TEST_ASSERT_NULL(payload);
    TEST_ASSERT_EQUAL_UINT32(1U, producer_line.counter);
}

void test_uz_ocmRing_reserve_accepts_payload_of_max(void)
{
    TEST_ASSERT_NOT_NULL(uz_ocmRing_reserve(producer, MAX_PAYLOAD_BYTES, 0U));
}

/*----------------------------------------------------------------------------
 * Full ring
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_write_position_never_reaches_the_read_position(void)
{
    /* 16-byte records in a 64-byte ring: the fourth would close the ring. */
    TEST_ASSERT_NOT_NULL(uz_ocmRing_reserve(producer, 12U, 0U));
    TEST_ASSERT_NOT_NULL(uz_ocmRing_reserve(producer, 12U, 0U));
    TEST_ASSERT_NOT_NULL(uz_ocmRing_reserve(producer, 12U, 0U));

    uint8_t *const fourth = uz_ocmRing_reserve(producer, 12U, 0U);

    TEST_ASSERT_NULL(fourth);
}

void test_uz_ocmRing_full_ring_counts_the_refused_record(void)
{
    for (uint32_t i = 0U; i < 3U; i++)
    {
        (void)uz_ocmRing_reserve(producer, 12U, 0U);
    }
    (void)uz_ocmRing_reserve(producer, 12U, 0U);

    (void)uz_ocmRing_publish(producer);

    TEST_ASSERT_EQUAL_UINT32(1U, producer_line.counter);
}

void test_uz_ocmRing_full_ring_has_space_again_after_release(void)
{
    for (uint32_t i = 0U; i < 3U; i++)
    {
        (void)produce(12U, (uint16_t)i, 0U);
    }
    TEST_ASSERT_FALSE(uz_ocmRing_has_space_for(producer, 12U));
    TEST_ASSERT_NULL(uz_ocmRing_reserve(producer, 12U, 0U));

    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);
    (void)uz_ocmRing_read_next(consumer, &record);
    uz_ocmRing_release(consumer);

    TEST_ASSERT_TRUE(uz_ocmRing_has_space_for(producer, 12U));
    TEST_ASSERT_NOT_NULL(uz_ocmRing_reserve(producer, 12U, 0U));
}

void test_uz_ocmRing_reserve_reads_the_consumer_position_when_short_of_space(void)
{
    for (uint32_t i = 0U; i < 3U; i++)
    {
        (void)produce(12U, (uint16_t)i, 0U);
    }
    (void)consume_all();

    /* No has_space_for() call: reserve must refresh the consumer position itself. */
    TEST_ASSERT_NOT_NULL(uz_ocmRing_reserve(producer, 12U, 0U));
}

void test_uz_ocmRing_has_space_for_a_record_that_fills_all_but_4_bytes(void)
{
    /* 60-byte record in an empty 64-byte ring: the write position stops 4 bytes short. */
    TEST_ASSERT_TRUE(uz_ocmRing_has_space_for(producer, 56U));
}

void test_uz_ocmRing_has_no_space_for_a_record_of_the_ring_size(void)
{
    TEST_ASSERT_FALSE(uz_ocmRing_has_space_for(producer, RING_BYTES - UZ_OCMRING_HEADER_BYTES));
}

void test_uz_ocmRing_has_space_for_ignores_the_record_length_limit(void)
{
    /* Documented: only the free space counts, so a caller can ask for room
     * for several records (the transport asks for two maximal responses). */
    const bool has_space = uz_ocmRing_has_space_for(producer, MAX_PAYLOAD_BYTES + 4U);
    uint8_t *const payload = uz_ocmRing_reserve(producer, MAX_PAYLOAD_BYTES + 4U, 0U);

    TEST_ASSERT_NULL(payload);
    TEST_ASSERT_TRUE(has_space);
}

/*----------------------------------------------------------------------------
 * Wrap
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_wraps_with_a_marker_and_delivers_the_record(void)
{
    /* Two 24-byte records, consumed: both positions at 48. The next 24-byte
     * record does not fit the 16-byte tail and goes to 0. */
    (void)produce(20U, 1U, 0U);
    (void)produce(20U, 2U, 0U);
    (void)consume_all();

    uint8_t *const payload = produce(20U, 3U, 0x33U);

    TEST_ASSERT_EQUAL_PTR(&records[UZ_OCMRING_HEADER_BYTES], payload);
    const uint8_t wrap_marker[2] = {0xFFU, 0xFFU};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(wrap_marker, &records[48], 2U);
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    TEST_ASSERT_EQUAL_UINT32(16U + 24U, uz_ocmRing_poll(consumer));
    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_HEX16(3U, record.aux);
    TEST_ASSERT_EQUAL_PTR(&records[0], record.message);
    TEST_ASSERT_FALSE(uz_ocmRing_has_unread(consumer));
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_get_resync_count(consumer));
}

void test_uz_ocmRing_record_that_fills_the_tail_exactly_needs_no_wrap_when_read_position_is_not_0(void)
{
    (void)produce(4U, 1U, 0U); /* 8 bytes at 0 */
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);
    (void)uz_ocmRing_read_next(consumer, &record);
    uz_ocmRing_release(consumer);                   /* read position 8 */
    (void)produce(28U, 2U, 0U);                      /* 32 bytes at 8: write position 40 */

    uint8_t *const payload = produce(20U, 3U, 0x33U); /* 24 bytes = the tail */

    TEST_ASSERT_EQUAL_PTR(&records[40U + UZ_OCMRING_HEADER_BYTES], payload);
    TEST_ASSERT_EQUAL_UINT32(0U, producer_line.position);
    TEST_ASSERT_EQUAL_UINT32(32U + 24U, uz_ocmRing_poll(consumer));
    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_HEX16(2U, record.aux);
    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_HEX16(3U, record.aux);
    TEST_ASSERT_FALSE(uz_ocmRing_has_unread(consumer));
}

void test_uz_ocmRing_record_that_fills_the_tail_exactly_is_refused_when_read_position_is_0(void)
{
    (void)produce(36U, 1U, 0U); /* 40 bytes at 0, not read: read position 0 */

    uint8_t *const payload = uz_ocmRing_reserve(producer, 20U, 2U); /* 24 bytes = the tail */

    TEST_ASSERT_NULL(payload);
}

void test_uz_ocmRing_record_that_fills_the_tail_exactly_fits_once_the_read_position_moved(void)
{
    (void)produce(36U, 1U, 0U); /* 40 bytes at 0 */
    (void)consume_all();        /* read position 40 */

    uint8_t *const payload = uz_ocmRing_reserve(producer, 20U, 2U);

    TEST_ASSERT_EQUAL_PTR(&records[40U + UZ_OCMRING_HEADER_BYTES], payload);
}

void test_uz_ocmRing_wrap_is_refused_when_the_record_would_reach_the_read_position(void)
{
    (void)produce(20U, 1U, 0U); /* 24 bytes at 0 */
    (void)produce(20U, 2U, 0U); /* 24 bytes at 24: write position 48 */
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);
    (void)uz_ocmRing_read_next(consumer, &record);
    uz_ocmRing_release(consumer); /* read position 24 */

    /* 24 bytes after a wrap would end exactly at the read position. */
    uint8_t *const payload = uz_ocmRing_reserve(producer, 20U, 3U);

    TEST_ASSERT_NULL(payload);
    TEST_ASSERT_NOT_NULL(uz_ocmRing_reserve(producer, 16U, 3U)); /* 20 bytes do fit */
}

void test_uz_ocmRing_keeps_order_over_many_wraps(void)
{
    uint16_t expected_aux = 0U;
    uint16_t produced_aux = 0U;
    for (uint32_t round = 0U; round < 50U; round++)
    {
        /* <= 24 bytes: an empty 64-byte ring takes such a record at any position. */
        const uint32_t payload_bytes = 1U + ((round * 7U) % 24U);
        (void)produce(payload_bytes, produced_aux, (uint8_t)round);
        produced_aux++;
        uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
        (void)uz_ocmRing_poll(consumer);
        TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
        TEST_ASSERT_EQUAL_HEX16(expected_aux, record.aux);
        TEST_ASSERT_EQUAL_UINT16(payload_bytes, record.payload_bytes);
        TEST_ASSERT_EACH_EQUAL_HEX8((uint8_t)round, &record.message[UZ_OCMRING_HEADER_BYTES], payload_bytes);
        uz_ocmRing_release(consumer);
        expected_aux++;
    }
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_get_resync_count(consumer));
}

/*----------------------------------------------------------------------------
 * Drained, unread
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_is_not_drained_before_the_consumer_released(void)
{
    (void)produce(4U, 0U, 0U);
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);
    (void)uz_ocmRing_read_next(consumer, &record);

    TEST_ASSERT_FALSE(uz_ocmRing_is_drained(producer));
}

void test_uz_ocmRing_is_drained_after_the_consumer_released_everything(void)
{
    (void)produce(4U, 0U, 0U);
    (void)produce(4U, 0U, 0U);

    (void)consume_all();

    TEST_ASSERT_TRUE(uz_ocmRing_is_drained(producer));
}

void test_uz_ocmRing_is_drained_ignores_unpublished_records(void)
{
    (void)uz_ocmRing_reserve(producer, 4U, 0U);

    TEST_ASSERT_TRUE(uz_ocmRing_is_drained(producer));
}

void test_uz_ocmRing_has_unread_until_the_last_polled_record_is_read(void)
{
    (void)produce(4U, 0U, 0U);
    (void)produce(4U, 0U, 0U);
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);

    (void)uz_ocmRing_read_next(consumer, &record);
    TEST_ASSERT_TRUE(uz_ocmRing_has_unread(consumer));
    (void)uz_ocmRing_read_next(consumer, &record);
    TEST_ASSERT_FALSE(uz_ocmRing_has_unread(consumer));
}

/*----------------------------------------------------------------------------
 * Corrupt data and invalid positions
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_length_above_max_is_skipped_up_to_the_polled_write_position(void)
{
    (void)produce(4U, 0U, 0U);
    (void)produce(4U, 0U, 0U);
    records[0] = (uint8_t)(MAX_PAYLOAD_BYTES + 1U); /* corrupt the first header */
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);

    const bool found = uz_ocmRing_read_next(consumer, &record);
    uz_ocmRing_release(consumer);

    TEST_ASSERT_FALSE(found);
    TEST_ASSERT_EQUAL_UINT32(1U, uz_ocmRing_get_resync_count(consumer));
    TEST_ASSERT_FALSE(uz_ocmRing_has_unread(consumer));
    TEST_ASSERT_EQUAL_UINT32(16U, consumer_line.position);
    TEST_ASSERT_EQUAL_UINT32(1U, consumer_line.counter);
}

void test_uz_ocmRing_length_0_is_corrupt(void)
{
    (void)produce(4U, 0U, 0U);
    records[0] = 0U;
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);

    TEST_ASSERT_FALSE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_UINT32(1U, uz_ocmRing_get_resync_count(consumer));
}

void test_uz_ocmRing_record_longer_than_the_published_bytes_is_corrupt(void)
{
    (void)produce(4U, 0U, 0U); /* 8 bytes published */
    records[0] = 12U;          /* claims 16 bytes */
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);

    TEST_ASSERT_FALSE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_UINT32(1U, uz_ocmRing_get_resync_count(consumer));
}

void test_uz_ocmRing_wrap_marker_before_the_write_position_is_corrupt(void)
{
    (void)produce(4U, 0U, 0U);
    (void)produce(4U, 0U, 0U);
    records[0] = 0xFFU; /* wrap marker at 0, write position 16 */
    records[1] = 0xFFU;
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);

    const bool found = uz_ocmRing_read_next(consumer, &record);
    uz_ocmRing_release(consumer);

    TEST_ASSERT_FALSE(found);
    TEST_ASSERT_EQUAL_UINT32(1U, uz_ocmRing_get_resync_count(consumer));
    TEST_ASSERT_EQUAL_UINT32(16U, consumer_line.position);
}

void test_uz_ocmRing_records_after_a_resync_are_read_normally(void)
{
    (void)produce(4U, 1U, 0U);
    records[0] = 0U;
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);
    (void)uz_ocmRing_read_next(consumer, &record);
    uz_ocmRing_release(consumer);

    (void)produce(4U, 2U, 0U);
    (void)uz_ocmRing_poll(consumer);

    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_HEX16(2U, record.aux);
}

void test_uz_ocmRing_poll_ignores_an_out_of_range_producer_position(void)
{
    (void)produce(4U, 0U, 0U);
    (void)uz_ocmRing_poll(consumer);
    producer_line.position = RING_BYTES;

    const uint32_t available = uz_ocmRing_poll(consumer);

    TEST_ASSERT_EQUAL_UINT32(0U, available);
}

void test_uz_ocmRing_poll_ignores_an_unaligned_producer_position(void)
{
    (void)produce(4U, 0U, 0U);
    producer_line.position = 6U;

    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_poll(consumer));
}

void test_uz_ocmRing_poll_with_an_invalid_position_keeps_the_last_valid_one(void)
{
    (void)produce(4U, 1U, 0U);
    (void)uz_ocmRing_poll(consumer);
    producer_line.position = 6U;
    (void)uz_ocmRing_poll(consumer);
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};

    TEST_ASSERT_TRUE(uz_ocmRing_read_next(consumer, &record));
    TEST_ASSERT_EQUAL_HEX16(1U, record.aux);
    TEST_ASSERT_EQUAL_UINT32(0U, uz_ocmRing_get_resync_count(consumer));
}

/*----------------------------------------------------------------------------
 * Configuration and argument checks
 *--------------------------------------------------------------------------*/

void test_uz_ocmRing_init_returns_a_new_object_for_every_call(void)
{
    uz_ocmRing_t *const first = uz_ocmRing_init(get_valid_config());
    uz_ocmRing_t *const second = uz_ocmRing_init(get_valid_config());

    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NOT_NULL(second);
    TEST_ASSERT_TRUE(first != second);
}

void test_uz_ocmRing_init_asserts_without_a_record_area(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.records = NULL;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_asserts_without_a_producer_line(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.producer_line = NULL;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_asserts_without_a_consumer_line(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.consumer_line = NULL;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_asserts_on_size_0(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.size_bytes = 0U;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_asserts_on_a_size_that_is_not_a_multiple_of_4(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.size_bytes = RING_BYTES - 2U;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_asserts_on_max_payload_0(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.max_payload_bytes = 0U;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_asserts_on_a_max_payload_that_is_the_wrap_marker(void)
{
    static uint8_t large_records[0x20000U];
    uz_ocmRing_config_t config = get_valid_config();
    config.records = large_records;
    config.size_bytes = sizeof(large_records);
    config.max_payload_bytes = UZ_OCMRING_WRAP_MARKER;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_asserts_if_the_largest_record_fills_the_whole_area(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.max_payload_bytes = RING_BYTES - UZ_OCMRING_HEADER_BYTES;

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_init(config));
}

void test_uz_ocmRing_init_accepts_the_largest_record_that_leaves_4_bytes(void)
{
    uz_ocmRing_config_t config = get_valid_config();
    config.max_payload_bytes = RING_BYTES - UZ_OCMRING_HEADER_BYTES - 4U;

    TEST_ASSERT_NOT_NULL(uz_ocmRing_init(config));
}

void test_uz_ocmRing_functions_assert_on_NULL(void)
{
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};

    TEST_ASSERT_FAIL_ASSERT(uz_ocmRing_start_producer(NULL));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_reserve(NULL, 4U, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_publish(NULL));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_has_space_for(NULL, 4U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_is_drained(NULL));
    TEST_ASSERT_FAIL_ASSERT(uz_ocmRing_start_consumer(NULL));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_poll(NULL));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_read_next(NULL, &record));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_read_next(consumer, NULL));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_has_unread(NULL));
    TEST_ASSERT_FAIL_ASSERT(uz_ocmRing_release(NULL));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_get_resync_count(NULL));
}

void test_uz_ocmRing_producer_functions_assert_on_the_object_of_the_consumer(void)
{
    TEST_ASSERT_FAIL_ASSERT(uz_ocmRing_start_producer(consumer));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_reserve(consumer, 4U, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_publish(consumer));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_has_space_for(consumer, 4U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_is_drained(consumer));
}

void test_uz_ocmRing_consumer_functions_assert_on_the_object_of_the_producer(void)
{
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};

    TEST_ASSERT_FAIL_ASSERT(uz_ocmRing_start_consumer(producer));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_poll(producer));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_read_next(producer, &record));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_has_unread(producer));
    TEST_ASSERT_FAIL_ASSERT(uz_ocmRing_release(producer));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_get_resync_count(producer));
}

void test_uz_ocmRing_functions_assert_before_a_side_is_started(void)
{
    uz_ocmRing_t *const ring = uz_ocmRing_init(get_valid_config());

    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_reserve(ring, 4U, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_publish(ring));
    TEST_ASSERT_FAIL_ASSERT((void)uz_ocmRing_poll(ring));
    TEST_ASSERT_FAIL_ASSERT(uz_ocmRing_release(ring));
}

/*----------------------------------------------------------------------------
 * Helpers
 *--------------------------------------------------------------------------*/

static uz_ocmRing_config_t get_valid_config(void)
{
    const uz_ocmRing_config_t config = {.records = records,
                                        .size_bytes = RING_BYTES,
                                        .max_payload_bytes = MAX_PAYLOAD_BYTES,
                                        .producer_line = &producer_line,
                                        .consumer_line = &consumer_line};
    return (config);
}

static void setup_both_sides(void)
{
    producer = uz_ocmRing_init(get_valid_config());
    consumer = uz_ocmRing_init(get_valid_config());
    uz_ocmRing_start_producer(producer);
    uz_ocmRing_start_consumer(consumer);
}

/* Reserve, fill and publish one record. */
static uint8_t *produce(uint32_t payload_bytes, uint16_t aux, uint8_t fill)
{
    uint8_t *const payload = uz_ocmRing_reserve(producer, payload_bytes, aux);
    TEST_ASSERT_NOT_NULL_MESSAGE(payload, "produce: ring full");
    (void)memset(payload, fill, payload_bytes);
    (void)uz_ocmRing_publish(producer);
    return (payload);
}

/* Poll, read every record and release; returns the number of records. */
static uint32_t consume_all(void)
{
    uint32_t count = 0U;
    uz_ocmRing_record_t record = {.message = NULL, .payload_bytes = 0U, .aux = 0U};
    (void)uz_ocmRing_poll(consumer);
    while (uz_ocmRing_read_next(consumer, &record))
    {
        count++;
    }
    uz_ocmRing_release(consumer);
    return (count);
}

#endif // TEST
