#ifdef TEST

#include "unity.h"
#include <stdint.h>
#include <stdbool.h>
#include "test_assert_with_exception.h"
#include "uz_xcp_daq.h"

#define SLICE_1MS 0U
#define SLICE_10MS 1U
#define SLICE_100MS 2U
#define SLICE_1S 3U

static uint32_t cycles_until_first_fire(uint32_t slice, uint32_t max_cycles);
static uint32_t count_fires(uint32_t slice, uint32_t cycles);
static bool slices_coincide_within(uint32_t cycles);

void setUp(void)
{
    uz_xcp_daq_init(40000U);
}

void tearDown(void)
{
}

void test_uz_xcp_daq_1ms_slice_fires_every_40_cycles_at_40kHz(void)
{
    uz_xcp_daq_init(40000U);
    (void)cycles_until_first_fire(SLICE_1MS, 100U);

    const uint32_t interval = cycles_until_first_fire(SLICE_1MS, 100U);

    TEST_ASSERT_EQUAL_UINT32(40U, interval);
}

void test_uz_xcp_daq_1ms_slice_fires_every_10_cycles_at_10kHz(void)
{
    uz_xcp_daq_init(10000U);
    (void)cycles_until_first_fire(SLICE_1MS, 100U);

    const uint32_t interval = cycles_until_first_fire(SLICE_1MS, 100U);

    TEST_ASSERT_EQUAL_UINT32(10U, interval);
}

void test_uz_xcp_daq_slices_fire_at_their_period_at_40kHz(void)
{
    uz_xcp_daq_init(40000U);

    TEST_ASSERT_EQUAL_UINT32(1000U, count_fires(SLICE_1MS, 40000U));
    uz_xcp_daq_init(40000U);
    TEST_ASSERT_EQUAL_UINT32(100U, count_fires(SLICE_10MS, 40000U));
    uz_xcp_daq_init(40000U);
    TEST_ASSERT_EQUAL_UINT32(10U, count_fires(SLICE_100MS, 40000U));
    uz_xcp_daq_init(40000U);
    TEST_ASSERT_EQUAL_UINT32(1U, count_fires(SLICE_1S, 40000U));
}

void test_uz_xcp_daq_slice_i_first_fires_after_divider_minus_i_cycles(void)
{
    const uint32_t dividers[UZ_XCP_DAQ_SLICE_COUNT] = {40U, 400U, 4000U, 40000U};
    for (uint32_t slice = 0U; slice < UZ_XCP_DAQ_SLICE_COUNT; slice++)
    {
        uz_xcp_daq_init(40000U);

        const uint32_t first = cycles_until_first_fire(slice, 50000U);

        TEST_ASSERT_EQUAL_UINT32(dividers[slice] - slice, first);
    }
}

void test_uz_xcp_daq_no_two_slices_fire_in_the_same_cycle_at_40kHz(void)
{
    uz_xcp_daq_init(40000U);

    TEST_ASSERT_FALSE(slices_coincide_within(40000U));
}

void test_uz_xcp_daq_no_two_slices_fire_in_the_same_cycle_at_10kHz(void)
{
    uz_xcp_daq_init(10000U);

    TEST_ASSERT_FALSE(slices_coincide_within(10000U));
}

void test_uz_xcp_daq_1ms_slice_is_12_cycles_at_12_5kHz(void)
{
    uz_xcp_daq_init(12500U);
    (void)cycles_until_first_fire(SLICE_1MS, 100U);

    const uint32_t interval = cycles_until_first_fire(SLICE_1MS, 100U);

    TEST_ASSERT_EQUAL_UINT32(12U, interval);
}

void test_uz_xcp_daq_below_1kHz_a_millisecond_is_one_cycle(void)
{
    uz_xcp_daq_init(500U);

    TEST_ASSERT_EQUAL_UINT32(10U, count_fires(SLICE_1MS, 10U));
}

void test_uz_xcp_daq_below_4_cycles_per_ms_slices_can_coincide(void)
{
    uz_xcp_daq_init(500U);

    TEST_ASSERT_TRUE(slices_coincide_within(1000U));
}

void test_uz_xcp_daq_restarts_the_slice_counters_on_init(void)
{
    uz_xcp_daq_init(40000U);
    for (uint32_t i = 0U; i < 25U; i++)
    {
        (void)uz_xcp_daq_advance_slices();
    }

    uz_xcp_daq_init(40000U);

    TEST_ASSERT_EQUAL_UINT32(40U, cycles_until_first_fire(SLICE_1MS, 100U));
}

void test_uz_xcp_daq_slice_names_match_the_a2l(void)
{
    TEST_ASSERT_EQUAL_STRING("daq_1ms", uz_xcp_daq_get_slice_name(SLICE_1MS));
    TEST_ASSERT_EQUAL_STRING("daq_10ms", uz_xcp_daq_get_slice_name(SLICE_10MS));
    TEST_ASSERT_EQUAL_STRING("daq_100ms", uz_xcp_daq_get_slice_name(SLICE_100MS));
    TEST_ASSERT_EQUAL_STRING("daq_1s", uz_xcp_daq_get_slice_name(SLICE_1S));
}

void test_uz_xcp_daq_slice_periods_in_ns(void)
{
    TEST_ASSERT_EQUAL_UINT32(1000000U, uz_xcp_daq_get_slice_period_ns(SLICE_1MS));
    TEST_ASSERT_EQUAL_UINT32(10000000U, uz_xcp_daq_get_slice_period_ns(SLICE_10MS));
    TEST_ASSERT_EQUAL_UINT32(100000000U, uz_xcp_daq_get_slice_period_ns(SLICE_100MS));
    TEST_ASSERT_EQUAL_UINT32(1000000000U, uz_xcp_daq_get_slice_period_ns(SLICE_1S));
}

void test_uz_xcp_daq_worst_cycle_counts_only_the_largest_slice_when_slices_never_coincide(void)
{
    uz_xcp_daq_init(40000U);
    const uz_xcp_daq_load_t load = {.control_cycle_bytes = 100U, .slice_bytes = {10U, 50U, 20U, 30U}};

    TEST_ASSERT_EQUAL_UINT32(150U, uz_xcp_daq_get_worst_cycle_bytes(&load));
}

void test_uz_xcp_daq_worst_cycle_counts_the_largest_slice_at_4_cycles_per_ms(void)
{
    uz_xcp_daq_init(4000U);
    const uz_xcp_daq_load_t load = {.control_cycle_bytes = 100U, .slice_bytes = {10U, 50U, 20U, 30U}};

    TEST_ASSERT_EQUAL_UINT32(150U, uz_xcp_daq_get_worst_cycle_bytes(&load));
}

void test_uz_xcp_daq_worst_cycle_counts_all_slices_below_4_cycles_per_ms(void)
{
    uz_xcp_daq_init(3000U);
    const uz_xcp_daq_load_t load = {.control_cycle_bytes = 100U, .slice_bytes = {10U, 50U, 20U, 30U}};

    TEST_ASSERT_EQUAL_UINT32(210U, uz_xcp_daq_get_worst_cycle_bytes(&load));
}

void test_uz_xcp_daq_worst_cycle_without_slices_is_the_control_cycle(void)
{
    const uz_xcp_daq_load_t load = {.control_cycle_bytes = 1250U, .slice_bytes = {0U, 0U, 0U, 0U}};

    TEST_ASSERT_EQUAL_UINT32(1250U, uz_xcp_daq_get_worst_cycle_bytes(&load));
}

void test_uz_xcp_daq_init_asserts_on_frequency_0(void)
{
    TEST_ASSERT_FAIL_ASSERT(uz_xcp_daq_init(0U));
}

void test_uz_xcp_daq_get_slice_name_asserts_on_index_out_of_range(void)
{
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_daq_get_slice_name(UZ_XCP_DAQ_SLICE_COUNT));
}

void test_uz_xcp_daq_get_slice_period_asserts_on_index_out_of_range(void)
{
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_daq_get_slice_period_ns(UZ_XCP_DAQ_SLICE_COUNT));
}

void test_uz_xcp_daq_get_worst_cycle_bytes_asserts_on_null(void)
{
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_daq_get_worst_cycle_bytes(NULL));
}

/* Cycles until the slice is due (1 = in the next cycle), 0 if not within max_cycles. */
static uint32_t cycles_until_first_fire(uint32_t slice, uint32_t max_cycles)
{
    uint32_t fired_after = 0U;
    for (uint32_t cycle = 1U; (cycle <= max_cycles) && (fired_after == 0U); cycle++)
    {
        if ((uz_xcp_daq_advance_slices() & (1U << slice)) != 0U)
        {
            fired_after = cycle;
        }
    }
    return (fired_after);
}

static uint32_t count_fires(uint32_t slice, uint32_t cycles)
{
    uint32_t fires = 0U;
    for (uint32_t cycle = 0U; cycle < cycles; cycle++)
    {
        if ((uz_xcp_daq_advance_slices() & (1U << slice)) != 0U)
        {
            fires++;
        }
    }
    return (fires);
}

static bool slices_coincide_within(uint32_t cycles)
{
    bool coincide = false;
    for (uint32_t cycle = 0U; cycle < cycles; cycle++)
    {
        const uint32_t due = uz_xcp_daq_advance_slices();
        if ((due & (due - 1U)) != 0U)
        {
            coincide = true;
        }
    }
    return (coincide);
}

#endif // TEST
