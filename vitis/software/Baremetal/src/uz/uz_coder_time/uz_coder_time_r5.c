#include "coder_posix_time.h"
#include "../uz_SystemTime/uz_AxiTimer64Bit.h"

int coderInitTimeFunctions(double *frequency)
{
    /* uz_SystemTime_init() starts the shared counter before model initialization. */
    *frequency = UZ_AXI_TIMER_CLOCK_FREQ;
    return 0;
}

int coderTimeClockGettimeMonotonic(coderTimespec *timestamp, double frequency)
{
    /* The R5 timer frequency is fixed by the hardware design. */
    (void)frequency;
    const uint64_t ticks = uz_AxiTimer64Bit_ReadValue64Bit();
    const uint64_t remaining_ticks = ticks % UZ_AXI_TIMER_CLOCK_FREQ;
    timestamp->tv_sec = (double)(ticks / UZ_AXI_TIMER_CLOCK_FREQ);
    timestamp->tv_nsec = (double)((remaining_ticks * UINT64_C(1000000000)) / UZ_AXI_TIMER_CLOCK_FREQ);
    return 0;
}
