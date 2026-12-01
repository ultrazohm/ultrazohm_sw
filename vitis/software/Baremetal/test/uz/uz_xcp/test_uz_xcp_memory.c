#ifdef TEST

#include "unity.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "test_assert_with_exception.h"
#include "uz_xcp_memory.h"

#define TOP_OF_ADDRESS_SPACE 0x100000000ULL

static uz_xcp_memory_regions_t readable;
static uz_xcp_memory_regions_t writable;

void setUp(void)
{
    (void)memset(&readable, 0, sizeof(readable));
    (void)memset(&writable, 0, sizeof(writable));
    readable.regions[0].start = 0x1000U;
    readable.regions[0].end = 0x2000U;
    readable.regions[1].start = 0xFFFC0000U;
    readable.regions[1].end = TOP_OF_ADDRESS_SPACE;
    readable.count = 2U;
    writable.regions[0].start = 0x1800U;
    writable.regions[0].end = 0x1900U;
    writable.count = 1U;
    uz_xcp_memory_init(&readable, &writable);
}

void tearDown(void)
{
}

void test_uz_xcp_memory_is_readable_inside_a_region(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0x1100U, 4U));
}

void test_uz_xcp_memory_is_readable_at_the_first_byte_of_a_region(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0x1000U, 1U));
}

void test_uz_xcp_memory_is_readable_up_to_the_last_byte_of_a_region(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0x1FFCU, 4U));
}

void test_uz_xcp_memory_is_readable_covering_a_whole_region(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0x1000U, 0x1000U));
}

void test_uz_xcp_memory_is_not_readable_before_a_region(void)
{
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x0FFCU, 4U));
}

void test_uz_xcp_memory_is_not_readable_after_a_region(void)
{
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x2000U, 1U));
}

void test_uz_xcp_memory_is_not_readable_when_straddling_the_start(void)
{
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x0FFEU, 4U));
}

void test_uz_xcp_memory_is_not_readable_when_straddling_the_end(void)
{
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x1FFEU, 4U));
}

void test_uz_xcp_memory_is_not_readable_across_two_adjacent_regions(void)
{
    readable.regions[2].start = 0x2000U;
    readable.regions[2].end = 0x3000U;
    readable.count = 3U;
    uz_xcp_memory_init(&readable, &writable);

    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0x2000U, 4U));
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x1FFCU, 8U));
}

void test_uz_xcp_memory_size_0_inside_a_region_is_readable(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0x1100U, 0U));
}

void test_uz_xcp_memory_size_0_outside_every_region_is_not_readable(void)
{
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x3000U, 0U));
}

void test_uz_xcp_memory_region_can_end_at_the_top_of_the_address_space(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0xFFFFFFFCU, 4U));
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0xFFFC0000U, 0x40000U));
}

void test_uz_xcp_memory_access_past_the_top_of_the_address_space_does_not_wrap(void)
{
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0xFFFFFFFCU, 8U));
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0xFFFFFFFFU, 0xFFFFFFFFU));
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x1000U, 0xFFFFFFFFU));
}

void test_uz_xcp_memory_nothing_is_readable_without_regions(void)
{
    readable.count = 0U;
    uz_xcp_memory_init(&readable, &writable);

    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0x1100U, 4U));
    TEST_ASSERT_FALSE(uz_xcp_memory_is_readable(0U, 0U));
}

void test_uz_xcp_memory_nothing_is_writable_without_regions(void)
{
    writable.count = 0U;
    uz_xcp_memory_init(&readable, &writable);

    TEST_ASSERT_FALSE(uz_xcp_memory_is_writable(0x1800U, 4U));
}

void test_uz_xcp_memory_is_writable_inside_a_writable_region(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_writable(0x1800U, 4U));
    TEST_ASSERT_TRUE(uz_xcp_memory_is_writable(0x18F8U, 8U));
}

void test_uz_xcp_memory_readable_memory_is_not_writable(void)
{
    TEST_ASSERT_TRUE(uz_xcp_memory_is_readable(0x1100U, 4U));
    TEST_ASSERT_FALSE(uz_xcp_memory_is_writable(0x1100U, 4U));
}

void test_uz_xcp_memory_is_not_writable_when_straddling_a_writable_region(void)
{
    TEST_ASSERT_FALSE(uz_xcp_memory_is_writable(0x17FCU, 8U));
    TEST_ASSERT_FALSE(uz_xcp_memory_is_writable(0x18FCU, 8U));
}

void test_uz_xcp_memory_uses_the_regions_of_the_last_init(void)
{
    writable.regions[0].start = 0x1C00U;
    writable.regions[0].end = 0x1D00U;
    uz_xcp_memory_init(&readable, &writable);

    TEST_ASSERT_FALSE(uz_xcp_memory_is_writable(0x1800U, 4U));
    TEST_ASSERT_TRUE(uz_xcp_memory_is_writable(0x1C00U, 4U));
}

void test_uz_xcp_memory_init_copies_the_regions(void)
{
    writable.regions[0].start = 0U;
    writable.regions[0].end = 0U;

    TEST_ASSERT_TRUE(uz_xcp_memory_is_writable(0x1800U, 4U));
}

void test_uz_xcp_memory_init_accepts_the_maximum_number_of_regions(void)
{
    readable.count = UZ_XCP_MEMORY_MAX_REGIONS;
    writable.count = UZ_XCP_MEMORY_MAX_REGIONS;

    TEST_ASSERT_PASS_ASSERT(uz_xcp_memory_init(&readable, &writable));
}

void test_uz_xcp_memory_init_asserts_on_null_readable(void)
{
    TEST_ASSERT_FAIL_ASSERT(uz_xcp_memory_init(NULL, &writable));
}

void test_uz_xcp_memory_init_asserts_on_null_writable(void)
{
    TEST_ASSERT_FAIL_ASSERT(uz_xcp_memory_init(&readable, NULL));
}

void test_uz_xcp_memory_init_asserts_on_too_many_readable_regions(void)
{
    readable.count = UZ_XCP_MEMORY_MAX_REGIONS + 1U;

    TEST_ASSERT_FAIL_ASSERT(uz_xcp_memory_init(&readable, &writable));
}

void test_uz_xcp_memory_init_asserts_on_too_many_writable_regions(void)
{
    writable.count = UZ_XCP_MEMORY_MAX_REGIONS + 1U;

    TEST_ASSERT_FAIL_ASSERT(uz_xcp_memory_init(&readable, &writable));
}

void test_uz_xcp_memory_write64_copies_8_bytes_between_unaligned_pointers(void)
{
    uint8_t source[12];
    uint8_t destination[16];
    for (uint32_t i = 0U; i < sizeof(source); i++)
    {
        source[i] = (uint8_t)(0x10U + i);
    }
    (void)memset(destination, 0xEE, sizeof(destination));

    uz_xcp_memory_write64(&destination[3], &source[1]);

    TEST_ASSERT_EQUAL_UINT8_ARRAY(&source[1], &destination[3], 8U);
}

void test_uz_xcp_memory_write64_leaves_the_neighbouring_bytes_alone(void)
{
    const uint8_t source[8] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    uint8_t destination[16];
    (void)memset(destination, 0xEE, sizeof(destination));

    uz_xcp_memory_write64(&destination[3], source);

    TEST_ASSERT_EACH_EQUAL_HEX8(0xEEU, &destination[0], 3U);
    TEST_ASSERT_EACH_EQUAL_HEX8(0xEEU, &destination[11], 5U);
}

void test_uz_xcp_memory_write64_asserts_on_NULL(void)
{
    const uint8_t source[8] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    uint8_t destination[8] = {0};

    TEST_ASSERT_FAIL_ASSERT(uz_xcp_memory_write64(NULL, source));
    TEST_ASSERT_FAIL_ASSERT(uz_xcp_memory_write64(destination, NULL));
}

#endif // TEST
