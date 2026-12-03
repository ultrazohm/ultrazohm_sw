#ifdef TEST

#include "unity.h"
#include "test_assert_with_exception.h"
#include "uz_SystemTime.h"
#include "mock_uz_AxiTimer64Bit.h"

#define TIMER_TICKS_PER_US 100.0f // the system timer counts with 100 MHz
#define TRIP_CYCLES 10            // consecutive long cycles until the check reports

// uz_SystemTime is a single instance that keeps its state between the tests, so the timer never runs backwards
static uint64_t isr_start_ticks = 0U;

// Runs one cycle of ISR_Control. Returns the result of the check in this cycle, which rates the execution time of the cycle before.
static bool run_isr_cycle(float isr_period_us, float execution_time_us)
{
    uz_AxiTimer64Bit_ReadValue64Bit_ExpectAndReturn(isr_start_ticks);
    uz_SystemTime_ISR_Tic();
    bool starves = uz_SystemTime_IsrStarvesMainLoop(isr_period_us * 1.0e-6f);
    uz_AxiTimer64Bit_ReadValue64Bit_ExpectAndReturn(isr_start_ticks + (uint64_t)(execution_time_us * TIMER_TICKS_PER_US));
    uz_SystemTime_ISR_Toc();
    // The next interrupt is taken one period later, or right after this cycle if it ran longer than the period
    if (execution_time_us > isr_period_us)
    {
        isr_start_ticks += (uint64_t)(execution_time_us * TIMER_TICKS_PER_US);
    }
    else
    {
        isr_start_ticks += (uint64_t)(isr_period_us * TIMER_TICKS_PER_US);
    }
    return starves;
}

void setUp(void)
{
    uz_AxiTimer64Bit_init_Expect();
    uz_SystemTime_init();
    // Two short cycles: the check of the second one rates the first one and restarts the count
    run_isr_cycle(100.0f, 10.0f);
    run_isr_cycle(100.0f, 10.0f);
}

void tearDown(void)
{
}

// The main loop needs UZ_ISR_MIN_MAIN_LOOP_TIME_US = 2.5 us: at 10 kHz ISR_Control may take 97.5 us of the 100 us
void test_uz_SystemTime_IsrStarvesMainLoop_false_if_isr_leaves_enough_time(void)
{
    for (int i = 0; i < 50; i++)
    {
        TEST_ASSERT_FALSE(run_isr_cycle(100.0f, 97.0f));
    }
}

void test_uz_SystemTime_IsrStarvesMainLoop_true_after_ten_consecutive_long_cycles(void)
{
    for (int i = 0; i < TRIP_CYCLES; i++)
    {
        TEST_ASSERT_FALSE(run_isr_cycle(100.0f, 98.0f));
    }
    TEST_ASSERT_TRUE(run_isr_cycle(100.0f, 98.0f));
    uz_SystemTime_PrintIsrStarvation();
}

void test_uz_SystemTime_IsrStarvesMainLoop_one_short_cycle_restarts_the_count(void)
{
    for (int repetition = 0; repetition < 3; repetition++)
    {
        for (int i = 0; i < (TRIP_CYCLES - 1); i++)
        {
            TEST_ASSERT_FALSE(run_isr_cycle(100.0f, 98.0f));
        }
        TEST_ASSERT_FALSE(run_isr_cycle(100.0f, 97.0f));
    }
}

void test_uz_SystemTime_IsrStarvesMainLoop_stays_true_until_one_short_cycle(void)
{
    for (int i = 0; i < TRIP_CYCLES; i++)
    {
        run_isr_cycle(100.0f, 98.0f);
    }
    TEST_ASSERT_TRUE(run_isr_cycle(100.0f, 98.0f));
    TEST_ASSERT_TRUE(run_isr_cycle(100.0f, 98.0f));
    TEST_ASSERT_TRUE(run_isr_cycle(100.0f, 10.0f)); // rates the long cycle before
    TEST_ASSERT_FALSE(run_isr_cycle(100.0f, 10.0f));
}

void test_uz_SystemTime_IsrStarvesMainLoop_true_if_isr_runs_longer_than_period(void)
{
    for (int i = 0; i < TRIP_CYCLES; i++)
    {
        TEST_ASSERT_FALSE(run_isr_cycle(100.0f, 110.0f));
    }
    TEST_ASSERT_TRUE(run_isr_cycle(100.0f, 110.0f));
}

// 40 kHz: ISR_Control may take 22.5 us of the 25 us
void test_uz_SystemTime_IsrStarvesMainLoop_uses_the_given_period(void)
{
    for (int i = 0; i < 50; i++)
    {
        TEST_ASSERT_FALSE(run_isr_cycle(25.0f, 22.0f));
    }
    for (int i = 0; i < TRIP_CYCLES; i++)
    {
        TEST_ASSERT_FALSE(run_isr_cycle(25.0f, 23.0f));
    }
    TEST_ASSERT_TRUE(run_isr_cycle(25.0f, 23.0f));
}

void test_uz_SystemTime_IsrStarvesMainLoop_asserts_if_period_is_not_positive(void)
{
    TEST_ASSERT_FAIL_ASSERT(uz_SystemTime_IsrStarvesMainLoop(0.0f));
    TEST_ASSERT_FAIL_ASSERT(uz_SystemTime_IsrStarvesMainLoop(-100.0e-6f));
}

#endif // TEST
