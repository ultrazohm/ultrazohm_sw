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
#ifndef UZ_XCP_PLATFORM_H
#define UZ_XCP_PLATFORM_H

/**
 * @file uz_xcp_platform.h
 * @brief R5 CPU cycle counter (PMU PMCCNTR, 2 ns at 500 MHz) for the time-outs
 * and the profile of uz_xcp. It wraps every ~8.6 s, so only differences are
 * meaningful. uz_xcp_platform.c also implements the platform functions the
 * XCPlite engine needs (mutex, clock).
 */

#include <stdint.h>

/**
 * @brief Starts the cycle counter (counts every CPU cycle).
 */
void uz_xcp_platform_enable_cpu_cycles(void);

/**
 * @brief CPU cycles per microsecond.
 *
 * @return Cycles per microsecond
 */
uint32_t uz_xcp_platform_get_cpu_cycles_per_us(void);

/**
 * @brief Reads the cycle counter. The memory clobber keeps the compiler from
 * moving it across the measured code.
 *
 * @return Current count
 */
static inline uint32_t uz_xcp_platform_read_cpu_cycles(void)
{
    uint32_t cycles = 0U;
#if defined(ARMR5)
    __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(cycles)::"memory");
#endif
    return (cycles);
}

#endif /* UZ_XCP_PLATFORM_H */
