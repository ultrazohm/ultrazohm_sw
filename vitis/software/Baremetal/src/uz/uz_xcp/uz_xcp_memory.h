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
#ifndef UZ_XCP_MEMORY_H
#define UZ_XCP_MEMORY_H

/**
 * @file uz_xcp_memory.h
 * @brief Memory access gate of the R5 XCP slave (single-instance module, part
 * of uz_xcp). Without it the engine copies from and to any 32-bit address the
 * master sends: a stray address raises a data abort on the control core, and
 * a write with a stale A2L address can overwrite code or the OCM exchange.
 *
 * Readable: the memory the R5 maps. Writable: only the data sections, where
 * every calibratable variable lives; code, constants, exception vectors,
 * stacks, heap and the OCM exchange are not.
 */

#include <stdint.h>
#include <stdbool.h>

/** Most regions of one kind (readable or writable). */
#define UZ_XCP_MEMORY_MAX_REGIONS 4U

/**
 * @brief Address range [start, end). end is 64 bits wide so that a region can
 * reach the top of the 32-bit address space.
 */
typedef struct
{
    uint64_t start;
    uint64_t end;
} uz_xcp_memory_region_t;

/**
 * @brief The regions of one kind.
 */
typedef struct
{
    uz_xcp_memory_region_t regions[UZ_XCP_MEMORY_MAX_REGIONS];
    uint32_t count;
} uz_xcp_memory_regions_t;

/**
 * @brief Sets the readable and the writable regions. Writable regions must
 * also be readable.
 *
 * @param readable Memory the master may read
 * @param writable Memory the master may write
 */
void uz_xcp_memory_init(const uz_xcp_memory_regions_t *readable, const uz_xcp_memory_regions_t *writable);

/**
 * @brief Checks a read access.
 *
 * @param address First byte
 * @param bytes Number of bytes
 * @return true if [address, address + bytes) lies inside one readable region
 */
bool uz_xcp_memory_is_readable(uint32_t address, uint32_t bytes);

/**
 * @brief Checks a write access.
 *
 * @param address First byte
 * @param bytes Number of bytes
 * @return true if [address, address + bytes) lies inside one writable region
 */
bool uz_xcp_memory_is_writable(uint32_t address, uint32_t bytes);

/**
 * @brief Copies 8 bytes with IRQ and FIQ masked. A 64-bit store is two 32-bit
 * accesses on the R5, so without the mask the control ISR could read a double
 * or an int64 with one half new and one half old. Neither pointer needs to be
 * 8-byte aligned.
 *
 * @param destination Target of the write, not NULL
 * @param source The 8 bytes to write, not NULL
 */
void uz_xcp_memory_write64(uint8_t *destination, const uint8_t *source);

#endif /* UZ_XCP_MEMORY_H */
