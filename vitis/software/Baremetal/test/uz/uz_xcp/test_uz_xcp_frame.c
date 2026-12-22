#ifdef TEST

#include "unity.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "test_assert_with_exception.h"
#include "uz_xcp_frame.h"

#define MAX_CTO_BYTES 248U

void setUp(void)
{
}

void tearDown(void)
{
}

void test_uz_xcp_frame_get_dlc_returns_dlc_of_a_complete_frame(void)
{
    const uint8_t bytes[] = {2U, 0U, 0x11U, 0x22U, 0xFFU, 0x00U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    const uint16_t dlc = uz_xcp_frame_get_dlc(&datagram, 0U);

    TEST_ASSERT_EQUAL_UINT16(2U, dlc);
}

void test_uz_xcp_frame_get_dlc_reads_the_dlc_little_endian(void)
{
    uint8_t bytes[4U + 258U] = {0};
    bytes[0] = 0x02U;
    bytes[1] = 0x01U;
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    const uint16_t dlc = uz_xcp_frame_get_dlc(&datagram, 0U);

    TEST_ASSERT_EQUAL_UINT16(258U, dlc);
}

void test_uz_xcp_frame_get_dlc_returns_0_for_dlc_0(void)
{
    const uint8_t bytes[] = {0U, 0U, 0U, 0U, 0xFFU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT16(0U, uz_xcp_frame_get_dlc(&datagram, 0U));
}

void test_uz_xcp_frame_get_dlc_returns_0_for_a_frame_longer_than_the_datagram(void)
{
    const uint8_t bytes[] = {3U, 0U, 0U, 0U, 0xFFU, 0x01U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT16(0U, uz_xcp_frame_get_dlc(&datagram, 0U));
}

void test_uz_xcp_frame_get_dlc_accepts_a_frame_that_ends_exactly_at_the_datagram_end(void)
{
    const uint8_t bytes[] = {2U, 0U, 0U, 0U, 0xFFU, 0x01U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT16(2U, uz_xcp_frame_get_dlc(&datagram, 0U));
}

void test_uz_xcp_frame_get_dlc_returns_0_when_only_part_of_a_header_is_left(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU, 1U, 0U, 0U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT16(0U, uz_xcp_frame_get_dlc(&datagram, 5U));
}

void test_uz_xcp_frame_get_dlc_returns_0_at_and_beyond_the_datagram_end(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT16(0U, uz_xcp_frame_get_dlc(&datagram, 5U));
    TEST_ASSERT_EQUAL_UINT16(0U, uz_xcp_frame_get_dlc(&datagram, 6U));
    TEST_ASSERT_EQUAL_UINT16(0U, uz_xcp_frame_get_dlc(&datagram, 0xFFFFFFFFU));
}

void test_uz_xcp_frame_get_next_offset_skips_header_and_packet(void)
{
    TEST_ASSERT_EQUAL_UINT32(7U, uz_xcp_frame_get_next_offset(0U, 3U));
    TEST_ASSERT_EQUAL_UINT32(10U + 4U + 300U, uz_xcp_frame_get_next_offset(10U, 300U));
}

void test_uz_xcp_frame_get_first_packet_byte_returns_the_byte_after_the_header(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU, 2U, 0U, 0U, 0U, 0xFEU, 0x00U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_HEX8(0xFFU, uz_xcp_frame_get_first_packet_byte(&datagram, 0U));
    TEST_ASSERT_EQUAL_HEX8(0xFEU, uz_xcp_frame_get_first_packet_byte(&datagram, 5U));
}

void test_uz_xcp_frame_walks_several_frames(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU, 3U, 0U, 0U, 0U, 0xAAU, 0xBBU, 0xCCU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    const uint16_t first_dlc = uz_xcp_frame_get_dlc(&datagram, 0U);
    const uint32_t second_offset = uz_xcp_frame_get_next_offset(0U, first_dlc);
    const uint16_t second_dlc = uz_xcp_frame_get_dlc(&datagram, second_offset);
    const uint32_t end_offset = uz_xcp_frame_get_next_offset(second_offset, second_dlc);

    TEST_ASSERT_EQUAL_UINT16(1U, first_dlc);
    TEST_ASSERT_EQUAL_UINT32(5U, second_offset);
    TEST_ASSERT_EQUAL_UINT16(3U, second_dlc);
    TEST_ASSERT_EQUAL_UINT32(sizeof(bytes), end_offset);
    TEST_ASSERT_EQUAL_UINT16(0U, uz_xcp_frame_get_dlc(&datagram, end_offset));
}

void test_uz_xcp_frame_is_valid_chain_accepts_one_frame(void)
{
    const uint8_t bytes[] = {2U, 0U, 0U, 0U, 0xFFU, 0x00U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_TRUE(uz_xcp_frame_is_valid_chain(&datagram, MAX_CTO_BYTES));
}

void test_uz_xcp_frame_is_valid_chain_accepts_several_frames(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU, 3U, 0U, 0U, 0U, 0xAAU, 0xBBU, 0xCCU, 1U, 0U, 0U, 0U, 0xFEU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_TRUE(uz_xcp_frame_is_valid_chain(&datagram, MAX_CTO_BYTES));
}

void test_uz_xcp_frame_is_valid_chain_refuses_an_empty_datagram(void)
{
    const uint8_t bytes[] = {0U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = 0U};

    TEST_ASSERT_FALSE(uz_xcp_frame_is_valid_chain(&datagram, MAX_CTO_BYTES));
}

void test_uz_xcp_frame_is_valid_chain_refuses_a_frame_with_dlc_0(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U, 0U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_FALSE(uz_xcp_frame_is_valid_chain(&datagram, MAX_CTO_BYTES));
}

void test_uz_xcp_frame_is_valid_chain_refuses_a_frame_longer_than_the_datagram(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU, 4U, 0U, 0U, 0U, 0xAAU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_FALSE(uz_xcp_frame_is_valid_chain(&datagram, MAX_CTO_BYTES));
}

void test_uz_xcp_frame_is_valid_chain_refuses_1_to_3_trailing_bytes(void)
{
    const uint8_t bytes[] = {1U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U};
    for (uint32_t trailing = 1U; trailing <= 3U; trailing++)
    {
        const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = 5U + trailing};

        TEST_ASSERT_FALSE_MESSAGE(uz_xcp_frame_is_valid_chain(&datagram, MAX_CTO_BYTES), "trailing bytes accepted");
    }
}

void test_uz_xcp_frame_is_valid_chain_refuses_a_dlc_above_max_dlc(void)
{
    const uint8_t bytes[] = {3U, 0U, 0U, 0U, 0xFFU, 0x01U, 0x02U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_FALSE(uz_xcp_frame_is_valid_chain(&datagram, 2U));
    TEST_ASSERT_TRUE(uz_xcp_frame_is_valid_chain(&datagram, 3U));
}

void test_uz_xcp_frame_is_valid_chain_accepts_a_dlc_above_255(void)
{
    uint8_t bytes[4U + 300U] = {0};
    bytes[0] = (uint8_t)(300U & 0xFFU);
    bytes[1] = (uint8_t)(300U >> 8U);
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_TRUE(uz_xcp_frame_is_valid_chain(&datagram, 1024U));
    TEST_ASSERT_FALSE(uz_xcp_frame_is_valid_chain(&datagram, MAX_CTO_BYTES));
}

void test_uz_xcp_frame_get_counter_reads_the_counter_field_little_endian(void)
{
    const uint8_t bytes[] = {1U, 0U, 0x34U, 0x12U, 0xFFU, 0U, 0U, 0U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT16(0x1234U, uz_xcp_frame_get_counter(&datagram, 0U));
}

void test_uz_xcp_frame_count_lost_messages_counts_each_frame_and_the_losses_it_reports(void)
{
    /* three frames with 4-byte packets (dlc includes the fill): the second
     * reports 5 losses before it */
    const uint8_t bytes[] = {4U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U,
                             4U, 0U, 5U, 0U, 0xFFU, 0x01U, 0U, 0U,
                             4U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT32(3U + 5U, uz_xcp_frame_count_lost_messages(&datagram));
}

void test_uz_xcp_frame_count_lost_messages_of_an_empty_datagram_is_0(void)
{
    const uint8_t bytes[] = {0U};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = 0U};

    TEST_ASSERT_EQUAL_UINT32(0U, uz_xcp_frame_count_lost_messages(&datagram));
}

void test_uz_xcp_frame_count_lost_messages_stops_at_a_malformed_frame(void)
{
    /* one good frame, then a frame longer than the datagram */
    const uint8_t bytes[] = {4U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U,
                             9U, 0U, 0U, 0U, 0xFFU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_UINT32(1U, uz_xcp_frame_count_lost_messages(&datagram));
}

void test_uz_xcp_frame_add_lost_messages_writes_them_into_an_empty_field(void)
{
    uint8_t message[] = {1U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U};

    const uint32_t left = uz_xcp_frame_add_lost_messages(message, 0x1234U);

    TEST_ASSERT_EQUAL_UINT32(0U, left);
    TEST_ASSERT_EQUAL_UINT8(0x34U, message[2]);
    TEST_ASSERT_EQUAL_UINT8(0x12U, message[3]);
    TEST_ASSERT_EQUAL_UINT8(1U, message[0]); /* dlc untouched */
    TEST_ASSERT_EQUAL_UINT8(0xFFU, message[4]);
}

void test_uz_xcp_frame_add_lost_messages_adds_to_what_the_field_reports(void)
{
    uint8_t message[] = {1U, 0U, 10U, 0U, 0xFFU, 0U, 0U, 0U};

    const uint32_t left = uz_xcp_frame_add_lost_messages(message, 7U);

    TEST_ASSERT_EQUAL_UINT32(0U, left);
    TEST_ASSERT_EQUAL_UINT8(17U, message[2]);
    TEST_ASSERT_EQUAL_UINT8(0U, message[3]);
}

void test_uz_xcp_frame_add_lost_messages_stops_at_the_limit_and_returns_the_rest(void)
{
    uint8_t message[] = {1U, 0U, 0x00U, 0x10U, 0xFFU, 0U, 0U, 0U}; /* reports 0x1000 */

    const uint32_t left = uz_xcp_frame_add_lost_messages(message, 100000U);

    TEST_ASSERT_EQUAL_UINT32(100000U - (UZ_XCP_CTR_SKIP_MAX - 0x1000U), left);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)(UZ_XCP_CTR_SKIP_MAX & 0xFFU), message[2]);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)(UZ_XCP_CTR_SKIP_MAX >> 8U), message[3]);
}

void test_uz_xcp_frame_add_lost_messages_to_a_full_field_returns_all_of_them(void)
{
    uint8_t message[] = {1U, 0U, (uint8_t)(UZ_XCP_CTR_SKIP_MAX & 0xFFU), (uint8_t)(UZ_XCP_CTR_SKIP_MAX >> 8U), 0xFFU, 0U, 0U, 0U};

    TEST_ASSERT_EQUAL_UINT32(3U, uz_xcp_frame_add_lost_messages(message, 3U));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)(UZ_XCP_CTR_SKIP_MAX & 0xFFU), message[2]);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)(UZ_XCP_CTR_SKIP_MAX >> 8U), message[3]);
}

void test_uz_xcp_frame_add_lost_messages_with_nothing_lost_leaves_the_field(void)
{
    uint8_t message[] = {1U, 0U, 3U, 0U, 0xFFU, 0U, 0U, 0U};

    TEST_ASSERT_EQUAL_UINT32(0U, uz_xcp_frame_add_lost_messages(message, 0U));
    TEST_ASSERT_EQUAL_UINT8(3U, message[2]);
    TEST_ASSERT_EQUAL_UINT8(0U, message[3]);
}

void test_uz_xcp_frame_stamp_counter_without_losses_stamps_the_counter(void)
{
    uint8_t message[] = {1U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U};

    const uint16_t next = uz_xcp_frame_stamp_counter(message, 0x1234U);

    TEST_ASSERT_EQUAL_UINT16(0x1235U, next);
    TEST_ASSERT_EQUAL_UINT8(0x34U, message[2]);
    TEST_ASSERT_EQUAL_UINT8(0x12U, message[3]);
}

void test_uz_xcp_frame_stamp_counter_skips_the_reported_losses(void)
{
    uint8_t message[] = {1U, 0U, 5U, 0U, 0xFFU, 0U, 0U, 0U};

    const uint16_t next = uz_xcp_frame_stamp_counter(message, 100U);

    TEST_ASSERT_EQUAL_UINT8(105U, message[2]); /* a gap of 5 after counter 99 */
    TEST_ASSERT_EQUAL_UINT8(0U, message[3]);
    TEST_ASSERT_EQUAL_UINT16(106U, next);
}

void test_uz_xcp_frame_stamp_counter_wraps_at_16_bits(void)
{
    uint8_t message[] = {1U, 0U, 3U, 0U, 0xFFU, 0U, 0U, 0U};

    const uint16_t next = uz_xcp_frame_stamp_counter(message, 0xFFFEU);

    TEST_ASSERT_EQUAL_UINT8(1U, message[2]); /* 0xFFFE + 3 */
    TEST_ASSERT_EQUAL_UINT8(0U, message[3]);
    TEST_ASSERT_EQUAL_UINT16(2U, next);
}

void test_uz_xcp_frame_largest_report_is_a_forward_step_of_less_than_half_the_counter_range(void)
{
    uint8_t message[] = {1U, 0U, 0U, 0U, 0xFFU, 0U, 0U, 0U};
    (void)uz_xcp_frame_add_lost_messages(message, 0xFFFFFFFFU);

    const uint16_t previous = 0x0100U;
    (void)uz_xcp_frame_stamp_counter(message, (uint16_t)(previous + 1U));
    const uint16_t stamped = (uint16_t)((uint16_t)message[2] | (uint16_t)((uint16_t)message[3] << 8U));

    TEST_ASSERT_TRUE((uint16_t)(stamped - previous) < 0x8000U);
    TEST_ASSERT_EQUAL_UINT16(UZ_XCP_CTR_SKIP_MAX + 1U, (uint16_t)(stamped - previous));
}

/*----------------------------------------------------------------------------
 * Argument checks
 *--------------------------------------------------------------------------*/

void test_uz_xcp_frame_functions_assert_on_NULL(void)
{
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_get_dlc(NULL, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_get_first_packet_byte(NULL, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_is_valid_chain(NULL, 8U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_get_counter(NULL, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_count_lost_messages(NULL));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_add_lost_messages(NULL, 1U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_stamp_counter(NULL, 0U));
}

void test_uz_xcp_frame_get_dlc_asserts_on_a_datagram_without_bytes(void)
{
    const uz_xcp_datagram_t datagram = {.bytes = NULL, .length = 8U};

    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_get_dlc(&datagram, 0U));
}

void test_uz_xcp_frame_get_first_packet_byte_asserts_behind_the_datagram(void)
{
    const uint8_t bytes[5] = {0x01U, 0x00U, 0x00U, 0x00U, 0xFFU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_HEX8(0xFFU, uz_xcp_frame_get_first_packet_byte(&datagram, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_get_first_packet_byte(&datagram, 1U));
}

void test_uz_xcp_frame_get_counter_asserts_if_the_header_is_not_inside_the_datagram(void)
{
    const uint8_t bytes[5] = {0x01U, 0x00U, 0x34U, 0x12U, 0xFFU};
    const uz_xcp_datagram_t datagram = {.bytes = bytes, .length = sizeof(bytes)};

    TEST_ASSERT_EQUAL_HEX16(0x1234U, uz_xcp_frame_get_counter(&datagram, 0U));
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_frame_get_counter(&datagram, 2U));
}

#endif // TEST
