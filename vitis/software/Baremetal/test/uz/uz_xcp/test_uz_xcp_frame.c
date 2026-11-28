#ifdef TEST

#include "unity.h"
#include <stdint.h>
#include <stdbool.h>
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

#endif // TEST
