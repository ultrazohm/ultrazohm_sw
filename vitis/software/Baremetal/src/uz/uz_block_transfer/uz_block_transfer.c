/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_block_transfer.h"
#include <stddef.h>
#include "../uz_HAL.h"

#define UZ_BLOCK_TRANSFER_CRC_POLYNOMIAL 0xEDB88320U
#define UZ_BLOCK_TRANSFER_CRC_TABLE_SIZE 256U

/* Single-instance module. */
struct uz_block_transfer_t {
	bool is_ready;
	struct uz_block_transfer_config config;
	uint32_t sequence;
	bool active;
	const struct uz_block_transfer_target *target;
	uint32_t length;
	float last_time_s;
	uint32_t crc_table[UZ_BLOCK_TRANSFER_CRC_TABLE_SIZE];
	bool crc_table_ready;
};

static struct uz_block_transfer_t transfer = {.is_ready = false, .sequence = 0U, .active = false, .target = NULL, .length = 0U,
                                               .last_time_s = 0.0f, .crc_table_ready = false};

static void uz_block_transfer_prepare_crc_table(void);
static const struct uz_block_transfer_target *uz_block_transfer_find_target(uint32_t id);
static void uz_block_transfer_drop_block(void);
static enum uz_block_transfer_status uz_block_transfer_begin(const struct uz_block_transfer_request *request, float time_s);
static enum uz_block_transfer_status uz_block_transfer_commit(const struct uz_block_transfer_request *request);
static void uz_block_transfer_write_reply(const struct uz_block_transfer_request *request, enum uz_block_transfer_status status);

static void uz_block_transfer_prepare_crc_table(void) {
	if (!transfer.crc_table_ready) {
		for (uint32_t byte = 0U; byte < UZ_BLOCK_TRANSFER_CRC_TABLE_SIZE; byte++) {
			uint32_t remainder = byte;
			for (uint32_t bit = 0U; bit < 8U; bit++) {
				if ((remainder & 1U) != 0U) {
					remainder = (remainder >> 1U) ^ UZ_BLOCK_TRANSFER_CRC_POLYNOMIAL;
				} else {
					remainder >>= 1U;
				}
			}
			transfer.crc_table[byte] = remainder;
		}
		transfer.crc_table_ready = true;
	}
}

uint32_t uz_block_transfer_crc32(const uint8_t *data, uint32_t length) {
	uz_assert((data != NULL) || (length == 0U));
	uz_block_transfer_prepare_crc_table();
	uint32_t crc = 0xFFFFFFFFU;
	for (uint32_t i = 0U; i < length; i++) {
		crc = (crc >> 8U) ^ transfer.crc_table[(crc ^ (uint32_t)data[i]) & 0xFFU];
	}
	return ~crc;
}

static const struct uz_block_transfer_target *uz_block_transfer_find_target(uint32_t id) {
	const struct uz_block_transfer_target *found = NULL;
	for (uint32_t i = 0U; i < transfer.config.target_count; i++) {
		if (transfer.config.targets[i].id == id) {
			found = &transfer.config.targets[i];
		}
	}
	return found;
}

/* Gives the data area back to the target of a block that does not come. */
static void uz_block_transfer_drop_block(void) {
	if (transfer.active) {
		transfer.target->abort();
		transfer.active = false;
		transfer.target = NULL;
	}
}

static enum uz_block_transfer_status uz_block_transfer_begin(const struct uz_block_transfer_request *request, float time_s) {
	enum uz_block_transfer_status status = UZ_BLOCK_TRANSFER_OK;
	/* A new block replaces one that was begun and never finished. */
	uz_block_transfer_drop_block();
	const struct uz_block_transfer_target *target = uz_block_transfer_find_target(request->target);
	if (target == NULL) {
		status = UZ_BLOCK_TRANSFER_UNKNOWN_TARGET;
	} else if ((request->length == 0U) || (request->length > target->capacity)) {
		status = UZ_BLOCK_TRANSFER_BAD_LENGTH;
	} else {
		status = target->begin(request->length);
	}
	if (status == UZ_BLOCK_TRANSFER_OK) {
		transfer.active = true;
		transfer.target = target;
		transfer.length = request->length;
		transfer.last_time_s = time_s;
	}
	return status;
}

static enum uz_block_transfer_status uz_block_transfer_commit(const struct uz_block_transfer_request *request) {
	enum uz_block_transfer_status status = UZ_BLOCK_TRANSFER_OK;
	if ((!transfer.active) || (request->target != transfer.target->id) || (request->length != transfer.length)) {
		/* Not the block that was begun. */
		uz_block_transfer_drop_block();
		status = UZ_BLOCK_TRANSFER_BAD_HEADER;
	} else {
		const uint8_t *payload = &transfer.config.data[transfer.target->offset];
		if (transfer.config.before_read != NULL) {
			transfer.config.before_read(payload, transfer.length);
		}
		if (uz_block_transfer_crc32(payload, transfer.length) != request->crc32) {
			uz_block_transfer_drop_block();
			status = UZ_BLOCK_TRANSFER_BAD_CRC;
		} else {
			const struct uz_block_transfer_target *target = transfer.target;
			transfer.active = false;
			transfer.target = NULL;
			status = target->commit(payload, transfer.length);
		}
	}
	return status;
}

static void uz_block_transfer_write_reply(const struct uz_block_transfer_request *request, enum uz_block_transfer_status status) {
	volatile struct uz_block_transfer_reply *reply = transfer.config.reply;
	reply->magic = UZ_BLOCK_TRANSFER_MAGIC;
	reply->command = request->command;
	reply->status = (uint32_t)status;
	/* Last: the A53 waits for the sequence number of its request. */
	reply->sequence = request->sequence;
	if (transfer.config.after_write != NULL) {
		transfer.config.after_write((const void *)reply, (uint32_t)sizeof(struct uz_block_transfer_reply));
	}
}

void uz_block_transfer_init(struct uz_block_transfer_config config) {
	uz_assert(!transfer.is_ready);
	uz_assert_not_NULL(config.request);
	uz_assert_not_NULL(config.reply);
	uz_assert_not_NULL(config.data);
	uz_assert(config.data_size > 0U);
	uz_assert_not_NULL(config.targets);
	uz_assert(config.target_count > 0U);
	for (uint32_t i = 0U; i < config.target_count; i++) {
		uz_assert_not_NULL(config.targets[i].begin);
		uz_assert_not_NULL(config.targets[i].commit);
		uz_assert_not_NULL(config.targets[i].abort);
		uz_assert(config.targets[i].capacity > 0U);
		uz_assert(config.targets[i].offset <= config.data_size);
		uz_assert(config.targets[i].capacity <= (config.data_size - config.targets[i].offset));
	}
	transfer.config = config;
	uz_block_transfer_prepare_crc_table();
	if (config.before_read != NULL) {
		config.before_read((const void *)config.request, (uint32_t)sizeof(struct uz_block_transfer_request));
	}
	/* What the A53 wrote before this start, e.g. before a reset of the R5, is not a request. */
	transfer.sequence = config.request->sequence;
	transfer.active = false;
	transfer.target = NULL;
	transfer.is_ready = true;
}

void uz_block_transfer_step(float time_s) {
	uz_assert(transfer.is_ready);
	if (transfer.config.before_read != NULL) {
		transfer.config.before_read((const void *)transfer.config.request, (uint32_t)sizeof(struct uz_block_transfer_request));
	}
	/* One copy: the A53 may write the next request at any time. */
	const struct uz_block_transfer_request request = {
	        .magic = transfer.config.request->magic,   .sequence = transfer.config.request->sequence,
	        .command = transfer.config.request->command, .target = transfer.config.request->target,
	        .length = transfer.config.request->length, .crc32 = transfer.config.request->crc32};
	if (request.sequence != transfer.sequence) {
		enum uz_block_transfer_status status = UZ_BLOCK_TRANSFER_BAD_HEADER;
		transfer.sequence = request.sequence;
		if (request.magic != UZ_BLOCK_TRANSFER_MAGIC) {
			uz_block_transfer_drop_block();
		} else if (request.command == (uint32_t)UZ_BLOCK_TRANSFER_COMMAND_BEGIN) {
			status = uz_block_transfer_begin(&request, time_s);
		} else if (request.command == (uint32_t)UZ_BLOCK_TRANSFER_COMMAND_COMMIT) {
			status = uz_block_transfer_commit(&request);
		} else if (request.command == (uint32_t)UZ_BLOCK_TRANSFER_COMMAND_PROGRESS) {
			/* The payload of the begun block is still arriving: it is not stalled. */
			if (transfer.active && (request.target == transfer.target->id) && (request.length == transfer.length)) {
				transfer.last_time_s = time_s;
				status = UZ_BLOCK_TRANSFER_OK;
			} else {
				uz_block_transfer_drop_block();
			}
		} else if (request.command == (uint32_t)UZ_BLOCK_TRANSFER_COMMAND_ABORT) {
			uz_block_transfer_drop_block();
			status = UZ_BLOCK_TRANSFER_OK;
		} else {
			uz_block_transfer_drop_block();
		}
		uz_block_transfer_write_reply(&request, status);
	} else if (transfer.active && ((time_s - transfer.last_time_s) > UZ_BLOCK_TRANSFER_TIMEOUT_S)) {
		/* The A53 or the host gave up without an abort. */
		uz_block_transfer_drop_block();
	} else {
		/* No new request. */
	}
}

bool uz_block_transfer_is_active(void) {
	return transfer.active;
}
