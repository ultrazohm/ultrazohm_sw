/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "../../uz_global_configuration.h"
#if UZ_PT1_REPLAY == 1U
#include "uz_actor_block_targets.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "uz_actor_pmsm_replay.h"
#include "uz_actor_pt1_replay.h"
#include "../../uz_music_player/uz_music_song_catalog.h"

static enum uz_block_transfer_status uz_actor_block_begin_parameters(enum uz_actor_pt1_replay_actor actor, uint32_t length);
static enum uz_block_transfer_status uz_actor_block_commit_parameters(enum uz_actor_pt1_replay_actor actor, const uint8_t *data,
                                                                      uint32_t length);
static enum uz_block_transfer_status uz_actor_block_begin_dqn(uint32_t length);
static enum uz_block_transfer_status uz_actor_block_begin_ddpg(uint32_t length);
static enum uz_block_transfer_status uz_actor_block_begin_pmsm(uint32_t length);
static enum uz_block_transfer_status uz_actor_block_begin_pendulum(uint32_t length);
static enum uz_block_transfer_status uz_actor_block_commit_pendulum(const uint8_t *data, uint32_t length);
static void (*song_release_hook)(uint32_t index) = NULL;

void uz_actor_block_set_song_release_hook(void (*release)(uint32_t index)) {
	song_release_hook = release;
}
static enum uz_block_transfer_status uz_actor_block_commit_dqn(const uint8_t *data, uint32_t length);
static enum uz_block_transfer_status uz_actor_block_commit_ddpg(const uint8_t *data, uint32_t length);
static enum uz_block_transfer_status uz_actor_block_commit_pmsm(const uint8_t *data, uint32_t length);
static enum uz_block_transfer_status uz_actor_block_begin_song(uint32_t length);
static enum uz_block_transfer_status uz_actor_block_commit_song(const uint8_t *data, uint32_t length);
static void uz_actor_block_abort(void);
static uint32_t uz_actor_block_read_uint32(const uint8_t *data);

static enum uz_block_transfer_status uz_actor_block_begin_parameters(enum uz_actor_pt1_replay_actor actor, uint32_t length) {
	enum uz_block_transfer_status status = UZ_BLOCK_TRANSFER_OK;
	const uint32_t count = uz_actor_pt1_update_parameter_count(actor);
	if ((count == 0U) || (length != (count * (uint32_t)sizeof(float)))) {
		status = UZ_BLOCK_TRANSFER_BAD_LENGTH;
	} else if (!uz_actor_pt1_update_hold_for_block(true)) {
		status = UZ_BLOCK_TRANSFER_BUSY;
	} else {
		/* The actors are held until commit or abort. */
	}
	return status;
}

static enum uz_block_transfer_status uz_actor_block_commit_parameters(enum uz_actor_pt1_replay_actor actor, const uint8_t *data,
                                                                      uint32_t length) {
	const bool taken = uz_actor_pt1_update_block(actor, data, length / (uint32_t)sizeof(float));
	(void)uz_actor_pt1_update_hold_for_block(false);
	return taken ? UZ_BLOCK_TRANSFER_OK : UZ_BLOCK_TRANSFER_BAD_DATA;
}

static enum uz_block_transfer_status uz_actor_block_begin_dqn(uint32_t length) {
	return uz_actor_block_begin_parameters(UZ_PT1_REPLAY_DQN, length);
}

static enum uz_block_transfer_status uz_actor_block_begin_ddpg(uint32_t length) {
	return uz_actor_block_begin_parameters(UZ_PT1_REPLAY_DDPG, length);
}

static enum uz_block_transfer_status uz_actor_block_begin_pmsm(uint32_t length) {
	return uz_actor_block_begin_parameters(UZ_REPLAY_PMSM_DDPG, length);
}

static enum uz_block_transfer_status uz_actor_block_begin_pendulum(uint32_t length) {
	return uz_actor_block_begin_parameters(UZ_REPLAY_PENDULUM_DDPG, length);
}
static enum uz_block_transfer_status uz_actor_block_commit_pendulum(const uint8_t *data, uint32_t length) {
	return uz_actor_block_commit_parameters(UZ_REPLAY_PENDULUM_DDPG, data, length);
}
static enum uz_block_transfer_status uz_actor_block_commit_dqn(const uint8_t *data, uint32_t length) {
	return uz_actor_block_commit_parameters(UZ_PT1_REPLAY_DQN, data, length);
}

static enum uz_block_transfer_status uz_actor_block_commit_ddpg(const uint8_t *data, uint32_t length) {
	return uz_actor_block_commit_parameters(UZ_PT1_REPLAY_DDPG, data, length);
}

static enum uz_block_transfer_status uz_actor_block_commit_pmsm(const uint8_t *data, uint32_t length) {
	return uz_actor_block_commit_parameters(UZ_REPLAY_PMSM_DDPG, data, length);
}

static enum uz_block_transfer_status uz_actor_block_begin_song(uint32_t length) {
	enum uz_block_transfer_status status = UZ_BLOCK_TRANSFER_OK;
	/* At least the header and one frame of one channel; int16 samples. */
	if ((length < (UZ_ACTOR_BLOCK_SONG_HEADER_BYTES + 2U)) || ((length % 2U) != 0U)) {
		status = UZ_BLOCK_TRANSFER_BAD_LENGTH;
	} else if (!uz_actor_pt1_update_hold_for_block(true)) {
		status = UZ_BLOCK_TRANSFER_BUSY;
	} else {
		/* The A53 overwrites the song that was loaded before: nobody may play it any more. */
		uz_actor_pmsm_replay_release_song(uz_music_song_catalog_firmware_count());
		if (song_release_hook != NULL) {
			song_release_hook(uz_music_song_catalog_firmware_count());
		}
		uz_music_song_catalog_clear_loaded_song();
	}
	return status;
}

static uint32_t uz_actor_block_read_uint32(const uint8_t *data) {
	uint32_t value = 0U;
	(void)memcpy(&value, data, sizeof(uint32_t));
	return value;
}

static enum uz_block_transfer_status uz_actor_block_commit_song(const uint8_t *data, uint32_t length) {
	enum uz_block_transfer_status status = UZ_BLOCK_TRANSFER_BAD_DATA;
	const uint32_t channels = uz_actor_block_read_uint32(data);
	const uint32_t frames = uz_actor_block_read_uint32(&data[4]);
	const uint32_t sample_bytes = length - UZ_ACTOR_BLOCK_SONG_HEADER_BYTES;
	const bool channels_valid = (channels == 1U) || (channels == 2U);
	/* The data area and the header are multiples of 4 bytes, so the samples are aligned for int16. */
	const bool aligned = (((uintptr_t)data) % 4U) == 0U;
	if (channels_valid && aligned && (frames > 0U) && (frames == (sample_bytes / (2U * channels))) &&
	    ((sample_bytes % (2U * channels)) == 0U)) {
		const struct uz_music_player_song song = {
		        /* The payload is raw memory that the host filled with int16 samples. */
		        .samples = (const int16_t *)(const void *)&data[UZ_ACTOR_BLOCK_SONG_HEADER_BYTES],
		        .frames = frames,
		        .channels = channels};
		uz_music_song_catalog_set_loaded_song(song);
		status = UZ_BLOCK_TRANSFER_OK;
	}
	(void)uz_actor_pt1_update_hold_for_block(false);
	return status;
}

static void uz_actor_block_abort(void) {
	(void)uz_actor_pt1_update_hold_for_block(false);
}

const struct uz_block_transfer_target *uz_actor_block_targets(void) {
	static const struct uz_block_transfer_target targets[UZ_ACTOR_BLOCK_TARGET_COUNT] = {
	        {.id = UZ_BLOCK_TRANSFER_TARGET_ACTOR_DQN, .offset = 0U, .capacity = UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE,
	         .begin = uz_actor_block_begin_dqn, .commit = uz_actor_block_commit_dqn, .abort = uz_actor_block_abort},
	        {.id = UZ_BLOCK_TRANSFER_TARGET_ACTOR_DDPG, .offset = 0U, .capacity = UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE,
	         .begin = uz_actor_block_begin_ddpg, .commit = uz_actor_block_commit_ddpg, .abort = uz_actor_block_abort},
	        {.id = UZ_BLOCK_TRANSFER_TARGET_ACTOR_PMSM_DDPG, .offset = 0U, .capacity = UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE,
	         .begin = uz_actor_block_begin_pmsm, .commit = uz_actor_block_commit_pmsm, .abort = uz_actor_block_abort},
	        {.id = UZ_BLOCK_TRANSFER_TARGET_ACTOR_PENDULUM_DDPG, .offset = 0U, .capacity = UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE,
	         .begin = uz_actor_block_begin_pendulum, .commit = uz_actor_block_commit_pendulum, .abort = uz_actor_block_abort},
	        {.id = UZ_BLOCK_TRANSFER_TARGET_SONG, .offset = UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE,
	         .capacity = UZ_BLOCK_TRANSFER_DATA_SIZE - UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE,
	         .begin = uz_actor_block_begin_song, .commit = uz_actor_block_commit_song, .abort = uz_actor_block_abort}};
	return targets;
}
#endif
