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
#include "uz_xcp_memory.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include <stddef.h>
#include <string.h>
#include "../uz_HAL.h"

typedef struct
{
    uz_xcp_memory_regions_t readable;
    uz_xcp_memory_regions_t writable;
} uz_xcp_memory_t;

static uz_xcp_memory_t gate = {0};

static bool uz_xcp_memory_is_inside(const uz_xcp_memory_regions_t *regions, uint32_t address, uint32_t bytes);
static uint32_t uz_xcp_memory_mask_interrupts(void);
static void uz_xcp_memory_restore_interrupts(uint32_t saved_cpsr);

void uz_xcp_memory_init(const uz_xcp_memory_regions_t *readable, const uz_xcp_memory_regions_t *writable)
{
    uz_assert_not_NULL(readable);
    uz_assert_not_NULL(writable);
    uz_assert(readable->count <= UZ_XCP_MEMORY_MAX_REGIONS);
    uz_assert(writable->count <= UZ_XCP_MEMORY_MAX_REGIONS);
    gate.readable = *readable;
    gate.writable = *writable;
}

bool uz_xcp_memory_is_readable(uint32_t address, uint32_t bytes)
{
    return (uz_xcp_memory_is_inside(&gate.readable, address, bytes));
}

bool uz_xcp_memory_is_writable(uint32_t address, uint32_t bytes)
{
    return (uz_xcp_memory_is_inside(&gate.writable, address, bytes));
}

void uz_xcp_memory_write64(uint8_t *destination, const uint8_t *source)
{
    uz_assert_not_NULL(destination);
    uz_assert_not_NULL(source);
    const uint32_t saved_cpsr = uz_xcp_memory_mask_interrupts();
    (void)memcpy(destination, source, 8U); /* LDRD/STRD would fault on unaligned pointers */
    uz_xcp_memory_restore_interrupts(saved_cpsr);
}

static bool uz_xcp_memory_is_inside(const uz_xcp_memory_regions_t *regions, uint32_t address, uint32_t bytes)
{
    const uint64_t start = (uint64_t)address;
    const uint64_t end = start + (uint64_t)bytes; /* 64 bits: no wrap at the top of the address space */
    bool inside = false;
    for (uint32_t i = 0U; i < regions->count; i++)
    {
        if ((start >= regions->regions[i].start) && (end <= regions->regions[i].end))
        {
            inside = true;
        }
    }
    return (inside);
}

#if defined(ARMR5)
static uint32_t uz_xcp_memory_mask_interrupts(void)
{
    uint32_t cpsr = 0U;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid if" : "=r"(cpsr)::"memory");
    return (cpsr);
}

static void uz_xcp_memory_restore_interrupts(uint32_t saved_cpsr)
{
    __asm__ volatile("msr cpsr_c, %0" ::"r"(saved_cpsr) : "memory");
}
#else
/* Host unit tests: no interrupts to mask. */
static uint32_t uz_xcp_memory_mask_interrupts(void)
{
    return (0U);
}

static void uz_xcp_memory_restore_interrupts(uint32_t saved_cpsr)
{
    (void)saved_cpsr;
}
#endif
#endif /* UZ_XCP_ENABLE */
