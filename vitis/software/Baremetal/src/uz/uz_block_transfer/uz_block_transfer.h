/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_BLOCK_TRANSFER_H
#define UZ_BLOCK_TRANSFER_H

#include <stdbool.h>
#include <stdint.h>
#include "../../../../shared/uz_block_transfer_shared.h"

/* R5 side of the block transfer from the host (see uz_block_transfer_shared.h): answers the requests of the
 * A53, checks the CRC-32 of a block and hands it to its target. It runs in the background loop, never in the
 * control interrupt. Memory and targets are given by the caller, so the module has no hardware dependency. */

#define UZ_BLOCK_TRANSFER_TIMEOUT_S 30.0f /**< A begun block is dropped if neither PROGRESS nor COMMIT comes for this time */

/**
 * @brief A consumer of blocks.
 */
struct uz_block_transfer_target {
	uint32_t id;       /**< Target id of the request, UZ_BLOCK_TRANSFER_TARGET_... */
	uint32_t offset;   /**< Start of the part of the data area that the A53 writes the payload of this target to */
	uint32_t capacity; /**< Size of that part in bytes: the longest payload */
	/** Asked at BEGIN: is a block of this length taken now? After UZ_BLOCK_TRANSFER_OK the target must not use
	 * the data area until commit or abort is called. */
	enum uz_block_transfer_status (*begin)(uint32_t length);
	/** Takes a block whose CRC-32 was checked. data is in the part of the data area of this target and stays
	 * unchanged until the next begin of a target that uses the same part. */
	enum uz_block_transfer_status (*commit)(const uint8_t *data, uint32_t length);
	/** The block that was begun will not come. */
	void (*abort)(void);
};

/**
 * @brief Memory and targets of the block transfer.
 */
struct uz_block_transfer_config {
	const volatile struct uz_block_transfer_request *request; /**< Written by the A53 */
	volatile struct uz_block_transfer_reply *reply;           /**< Written by the R5 */
	const uint8_t *data;                                      /**< Data area */
	uint32_t data_size;                                       /**< Size of the data area in bytes */
	const struct uz_block_transfer_target *targets;           /**< Targets of this firmware */
	uint32_t target_count;                                    /**< Number of targets, at least 1 */
	/** Makes a range that the other processor wrote readable (cache invalidation). May be NULL. */
	void (*before_read)(const void *address, uint32_t length);
	/** Makes a range that this processor wrote visible to the other one (cache flush). May be NULL. */
	void (*after_write)(const void *address, uint32_t length);
};

/**
 * @brief Initializes the block transfer. Requests that are older than this call are not answered.
 *
 * @param config Memory and targets. The pointed-to objects have to stay valid.
 */
void uz_block_transfer_init(struct uz_block_transfer_config config);

/**
 * @brief Answers a new request of the A53, if there is one. Call it from the background loop.
 *
 * @param time_s Monotonic time in seconds, for the timeout of a begun block.
 */
void uz_block_transfer_step(float time_s);

/**
 * @brief Tells whether a block was begun and is neither committed nor aborted.
 *
 * @return true while the data area belongs to a block that is on its way.
 */
bool uz_block_transfer_is_active(void);

/**
 * @brief CRC-32 (IEEE 802.3, as zlib) of a byte range.
 *
 * @param data Bytes. May be NULL if length is 0.
 * @param length Number of bytes.
 * @return uint32_t CRC-32.
 */
uint32_t uz_block_transfer_crc32(const uint8_t *data, uint32_t length);

#endif // UZ_BLOCK_TRANSFER_H
