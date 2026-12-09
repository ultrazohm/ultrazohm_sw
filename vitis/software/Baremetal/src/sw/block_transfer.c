#include "../include/block_transfer.h"
#include "../uz/uz_global_configuration.h"
#if UZ_PT1_REPLAY == 1U
#include <stdint.h>
#include "xil_cache.h"
#include "../uz/uz_HAL.h"
#include "../uz/uz_SystemTime/uz_SystemTime.h"
#include "../uz/uz_block_transfer/uz_block_transfer.h"
#include "../uz/uz_exported_actor/examples/uz_actor_block_targets.h"

static void block_transfer_before_read(const void *address, uint32_t length);
static void block_transfer_after_write(const void *address, uint32_t length);

// Xil_DCacheInvalidateRange masks the interrupts while it runs. A song is many megabytes: in one call that
// would hold up the control interrupt for milliseconds, in pieces of this size for some microseconds each.
#define BLOCK_TRANSFER_CACHE_CHUNK_BYTES 4096U

// The A53 wrote this range: drop what the data cache of the R5 holds of it.
static void block_transfer_before_read(const void *address, uint32_t length)
{
    const uint8_t *start = (const uint8_t *)address;
    uint32_t done = 0U;
    while (done < length)
    {
        const uint32_t remaining = length - done;
        const uint32_t chunk = (remaining < BLOCK_TRANSFER_CACHE_CHUNK_BYTES) ? remaining : BLOCK_TRANSFER_CACHE_CHUNK_BYTES;
        Xil_DCacheInvalidateRange((INTPTR)&start[done], chunk);
        done += chunk;
    }
}

// The R5 wrote this range: write it from the data cache to the memory that the A53 reads.
static void block_transfer_after_write(const void *address, uint32_t length)
{
    Xil_DCacheFlushRange((INTPTR)address, length);
}

void block_transfer_init(void)
{
    // Fixed addresses that both processors use, see uz_block_transfer_shared.h.
    const struct uz_block_transfer_config config = {
        .request = (const volatile struct uz_block_transfer_request *)UZ_BLOCK_TRANSFER_REQUEST_ADDRESS,
        .reply = (volatile struct uz_block_transfer_reply *)UZ_BLOCK_TRANSFER_REPLY_ADDRESS,
        .data = (const uint8_t *)UZ_BLOCK_TRANSFER_DATA_ADDRESS,
        .data_size = UZ_BLOCK_TRANSFER_DATA_SIZE,
        .targets = uz_actor_block_targets(),
        .target_count = UZ_ACTOR_BLOCK_TARGET_COUNT,
        .before_read = block_transfer_before_read,
        .after_write = block_transfer_after_write};
    uz_block_transfer_init(config);
}

void block_transfer_step(void)
{
    uz_block_transfer_step(uz_SystemTime_GetGlobalTimeInSec());
}
#else
void block_transfer_init(void)
{
    // No RL actors in this build: nothing takes blocks.
}

void block_transfer_step(void)
{
}
#endif
