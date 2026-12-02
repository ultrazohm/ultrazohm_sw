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

/* Platform functions of the XCPlite engine for the bare-metal R5. Replaces
 * the engine's platform.c (threads, sockets, OS mutexes): the only concurrency
 * on the R5 is the control ISR against the main loop, so a mutex is an IRQ
 * critical section. The names are the engine's (platform.h). */

#include "uz_xcp_platform.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include <stdbool.h>
#include "xparameters.h" /* XPAR_CPU_CORTEXR5_0_CPU_CLK_FREQ_HZ, XPAR_UZ_SYSTEM_TIMER_UPTIME_64BIT_CLOCK_FREQ_HZ */
#include "../../third_party/xcplite/platform.h"
#include "../uz_SystemTime/uz_AxiTimer64Bit.h"
#include <assert.h> /* __assert_func */
#include "xil_assert.h"
#include "../uz_HAL.h" /* uz_printf */

#if CLOCK_TICKS_PER_S != XPAR_UZ_SYSTEM_TIMER_UPTIME_64BIT_CLOCK_FREQ_HZ
#error "CLOCK_TICKS_PER_S (xcplib_r5_cfg.h) must be the frequency of the uz_SystemTime timer"
#endif

#define UZ_XCP_PLATFORM_CPSR_IRQ_DISABLED 0x80U

typedef struct
{
    uint32_t nesting;
    bool irq_was_disabled; /* at the outermost lock */
} uz_xcp_platform_critical_section_t;

static volatile uz_xcp_platform_critical_section_t critical_section = {0};

void uz_xcp_platform_enable_cpu_cycles(void)
{
    uint32_t pmcr = 0U;
    __asm__ volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(pmcr));
    pmcr |= 1U;          /* E: counters on */
    pmcr &= ~(1U << 3U); /* D: count every cycle, not every 64th */
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 0" ::"r"(pmcr));
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 1" ::"r"(1UL << 31U)); /* PMCNTENSET: cycle counter */
}

uint32_t uz_xcp_platform_get_cpu_cycles_per_us(void)
{
    const uint32_t cpu_clock_Hz = XPAR_CPU_CORTEXR5_0_CPU_CLK_FREQ_HZ;
    return (cpu_clock_Hz / 1000000U);
}

/*----------------------------------------------------------------------------
 * Engine platform functions (platform.h)
 *--------------------------------------------------------------------------*/

void platformMutexLock(MUTEX *m)
{
    (void)m;
    uint32_t cpsr = 0U;
    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr)::"memory");
    __asm__ volatile("cpsid i" ::: "memory");
    if (critical_section.nesting == 0U)
    {
        critical_section.irq_was_disabled = ((cpsr & UZ_XCP_PLATFORM_CPSR_IRQ_DISABLED) != 0U);
    }
    critical_section.nesting++;
}

void platformMutexUnlock(MUTEX *m)
{
    (void)m;
    if (critical_section.nesting > 0U)
    {
        critical_section.nesting--;
        if ((critical_section.nesting == 0U) && (!critical_section.irq_was_disabled))
        {
            __asm__ volatile("cpsie i" ::: "memory");
        }
    }
}

void mutexInit(MUTEX *m, bool recursive, uint32_t spinCount)
{
    (void)recursive;
    (void)spinCount;
    if (m != NULL)
    {
        *m = 0U; /* unused: the critical section is global */
    }
}

void mutexDestroy(MUTEX *m)
{
    (void)m;
}

bool clockInit(void)
{
    return (true); /* uz_SystemTime is initialized by the application */
}

/* The live timer value (10 ns ticks): GET_DAQ_CLOCK and the DAQ start read
 * it. DAQ samples carry the start of their control ISR instead (XcpEventAt). */
uint64_t clockGet(void)
{
    return (uz_AxiTimer64Bit_ReadValue64Bit());
}

/* assert() of the engine. The C library's __assert_func() prints with
 * fiprintf() (stdio, which allocates with malloc) and calls abort(), which
 * ends in an endless loop with the outputs still switched on. This one prints
 * the failed check with uz_printf and goes to Xil_Assert(), the path of
 * uz_assert(): the assert callback of the R5 prints file and line and sets
 * the error state, then Xil_Assert() waits. It replaces the C library's
 * function for the whole R5 application of an XCP build. */
// cppcheck-suppress misra-c2012-21.2 //. replaces the C library's assert handler on purpose
void __assert_func(const char *file, int line, const char *func, const char *failedexpr)
{
    uz_printf("\r\n RPU: XCP engine check failed: %s in %s\r\n", (failedexpr != NULL) ? failedexpr : "?",
              (func != NULL) ? func : "?");
    Xil_Assert((file != NULL) ? file : "?", line);
    for (;;)
    {
        /* __assert_func() must not return */
    }
}
#endif /* UZ_XCP_ENABLE */
