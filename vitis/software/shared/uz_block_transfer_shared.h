/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_BLOCK_TRANSFER_SHARED_H
#define UZ_BLOCK_TRANSFER_SHARED_H

#include <stdint.h>

/* Block transfer from the host to the R5: the layout that the A53 (FreeRTOS) and the R5 (Baremetal) share.
 *
 * The host sends a block (target, length, CRC-32, payload) to a TCP port of the A53. The A53 asks the R5 with
 * BEGIN whether it takes a block of this target and length, writes the payload into the data area, and hands
 * it over with COMMIT. While a long payload arrives, the A53 sends PROGRESS every few seconds: the R5 drops a
 * begun block that it hears nothing of for UZ_BLOCK_TRANSFER_TIMEOUT_S. The R5 checks the CRC-32 of what it reads and lets the target take the block. Request
 * and reply are two small structs in the shared OCM; the sequence number tells a new request and its reply.
 * The payload never passes the control interrupt of the R5.
 *
 * TCP, all values little-endian:
 *   host -> A53: magic, target, length in bytes, CRC-32 of the payload (4 x uint32), then the payload
 *   A53 -> host: magic, status (2 x uint32, enum uz_block_transfer_status)
 * A connection carries any number of blocks, one after the other. */

#define UZ_BLOCK_TRANSFER_TCP_PORT 1001U
#define UZ_BLOCK_TRANSFER_MAGIC 0x54425A55U /* "UZBT" */

/* Request (A53 writes) and reply (R5 writes) in the OCM banks of the user data, away from their start. */
#define UZ_BLOCK_TRANSFER_REQUEST_ADDRESS 0xFFFE1000U /* MEM_SHARED_START_OCM_BANK_2_APU_TO_RPU + 0x1000 */
#define UZ_BLOCK_TRANSFER_REPLY_ADDRESS 0xFFFD1000U   /* MEM_SHARED_START_OCM_BANK_1_RPU_TO_APU + 0x1000 */

/* Data area: the top 32 MiB of the DDR range that is reserved for the R5 (0x40000000 to 0x47FFFFFF). Neither
 * linker script places anything there: the R5 script ends below it, the A53 script below 0x40000000.
 * Its first part takes the small blocks (actor parameters). The rest takes the song, which stays there while
 * it is played, so that other blocks do not overwrite it. */
#define UZ_BLOCK_TRANSFER_DATA_ADDRESS 0x46000000U
#define UZ_BLOCK_TRANSFER_DATA_SIZE 0x02000000U
#define UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE 0x00010000U

/* Targets of a block. */
#define UZ_BLOCK_TRANSFER_TARGET_ACTOR_DQN 1U       /* Parameters of the PT1 DQN actor, as NN-Target 1 */
#define UZ_BLOCK_TRANSFER_TARGET_ACTOR_DDPG 2U      /* Parameters of the PT1 DDPG actor, as NN-Target 2 */
#define UZ_BLOCK_TRANSFER_TARGET_ACTOR_PMSM_DDPG 3U /* Parameters of the PMSM actor, as NN-Target 3 */
#define UZ_BLOCK_TRANSFER_TARGET_ACTOR_PENDULUM_DDPG 4U /* Parameters of the pendulum actor (6-64-64-1), as NN-Target 4 */
#define UZ_BLOCK_TRANSFER_TARGET_SONG 16U           /* Song of the music player that is loaded at runtime */

/* Part of the data area that the payload of a target is written to: offset and size in bytes. */
static inline uint32_t uz_block_transfer_area_offset(uint32_t target) {
	return (target == UZ_BLOCK_TRANSFER_TARGET_SONG) ? UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE : 0U;
}

static inline uint32_t uz_block_transfer_area_size(uint32_t target) {
	return (target == UZ_BLOCK_TRANSFER_TARGET_SONG) ? (UZ_BLOCK_TRANSFER_DATA_SIZE - UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE)
	                                                 : UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE;
}

enum uz_block_transfer_command {
	UZ_BLOCK_TRANSFER_COMMAND_NONE = 0,
	UZ_BLOCK_TRANSFER_COMMAND_BEGIN = 1,  /* May a block of this target and length come? */
	UZ_BLOCK_TRANSFER_COMMAND_COMMIT = 2, /* The payload is in the data area: check and take it */
	UZ_BLOCK_TRANSFER_COMMAND_ABORT = 3,  /* The payload will not come */
	UZ_BLOCK_TRANSFER_COMMAND_PROGRESS = 4 /* The payload of the begun block is still arriving */
};

enum uz_block_transfer_status {
	UZ_BLOCK_TRANSFER_OK = 0,
	UZ_BLOCK_TRANSFER_BAD_HEADER = 1,     /* Wrong magic or wrong order of the commands */
	UZ_BLOCK_TRANSFER_UNKNOWN_TARGET = 2, /* No such target in this firmware */
	UZ_BLOCK_TRANSFER_BAD_LENGTH = 3,     /* Length does not fit the target or the data area */
	UZ_BLOCK_TRANSFER_BUSY = 4,           /* An episode or another upload is running */
	UZ_BLOCK_TRANSFER_BAD_CRC = 5,        /* The R5 read other data than the host sent */
	UZ_BLOCK_TRANSFER_BAD_DATA = 6,       /* The target refused the content */
	UZ_BLOCK_TRANSFER_NO_REPLY = 7,       /* The R5 did not answer in time (set by the A53) */
	UZ_BLOCK_TRANSFER_RECEIVE_FAILED = 8  /* The payload did not arrive completely (set by the A53) */
};

/* A53 -> R5. The A53 writes the fields and increments sequence last. */
struct uz_block_transfer_request {
	uint32_t magic;
	uint32_t sequence;
	uint32_t command; /* enum uz_block_transfer_command */
	uint32_t target;
	uint32_t length; /* Bytes of the payload */
	uint32_t crc32;  /* Of the payload; valid with COMMIT */
};

/* R5 -> A53. The R5 writes status and command and sets sequence to that of the request last. */
struct uz_block_transfer_reply {
	uint32_t magic;
	uint32_t sequence;
	uint32_t command; /* Command that was answered */
	uint32_t status;  /* enum uz_block_transfer_status */
};

#endif // UZ_BLOCK_TRANSFER_SHARED_H
