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
#ifndef UZ_SHARED_HAL_H
#define UZ_SHARED_HAL_H

/**
 * @file uz_shared_HAL.h
 * @brief What the code in the shared folder takes from the application it is
 * built into: uz_HAL.h (uz_assert, uz_printf) and the data cache maintenance
 * for memory that both processors access. Both applications compile the
 * shared code, and each one has its own uz_HAL.h; this header takes the one of
 * the application that is being built. The unit tests build the shared code
 * with the Baremetal application.
 */

#include <stdint.h>
#if defined(ARMR5) || defined(TEST)
#include "../Baremetal/src/uz/uz_HAL.h"
#else
#include "../FreeRTOS/uz/uz_HAL.h"
#endif
#if defined(ARMR5)
#include "xpseudo_asm.h" /* mtcp(), dsb(), XREG_CP15_* */
#else
#include "xil_cache.h"
#endif

#if defined(ARMR5)
#define UZ_SHARED_HAL_R5_CACHE_LINE_BYTES 32U

/**
 * @brief Writes the data cache lines of an address range back to memory
 * (clean). R5: CP15 line operations without the interrupt lock of
 * Xil_DCacheFlushRange, so the control ISR can call it and the main loop does
 * not mask interrupts with it. A53 and unit tests: the BSP function.
 *
 * @param start First byte
 * @param bytes Length of the range
 */
static inline void uz_shared_HAL_clean_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t first_line = (uintptr_t)start & ~((uintptr_t)UZ_SHARED_HAL_R5_CACHE_LINE_BYTES - 1U);
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t end = (uintptr_t)start + bytes;
    for (uintptr_t line = first_line; line < end; line += UZ_SHARED_HAL_R5_CACHE_LINE_BYTES)
    {
        mtcp(XREG_CP15_CLEAN_INVAL_DC_LINE_MVA_POC, line);
    }
    dsb(); /* the write-back is complete before anything that follows */
}

/**
 * @brief Discards the data cache lines of an address range, so that the next
 * read comes from memory. On the A53 the BSP function also cleans, which is
 * harmless for memory that the calling processor does not write.
 *
 * @param start First byte
 * @param bytes Length of the range
 */
static inline void uz_shared_HAL_invalidate_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t first_line = (uintptr_t)start & ~((uintptr_t)UZ_SHARED_HAL_R5_CACHE_LINE_BYTES - 1U);
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    const uintptr_t end = (uintptr_t)start + bytes;
    for (uintptr_t line = first_line; line < end; line += UZ_SHARED_HAL_R5_CACHE_LINE_BYTES)
    {
        mtcp(XREG_CP15_INVAL_DC_LINE_MVA_POC, line);
    }
    dsb();
}
#else
static inline void uz_shared_HAL_clean_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    Xil_DCacheFlushRange((INTPTR)(uintptr_t)start, bytes);
}

static inline void uz_shared_HAL_invalidate_cache(const volatile void *start, uint32_t bytes)
{
    // cppcheck-suppress misra-c2012-11.6 //. cache maintenance works on addresses
    Xil_DCacheInvalidateRange((INTPTR)(uintptr_t)start, bytes);
}
#endif

#endif /* UZ_SHARED_HAL_H */
