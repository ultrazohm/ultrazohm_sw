/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_ACTOR_BLOCK_TARGETS_H
#define UZ_ACTOR_BLOCK_TARGETS_H

#include <stdint.h>
#include "../../uz_block_transfer/uz_block_transfer.h"

/* Consumers of the block transfer from the host (uz_block_transfer):
 *
 * - UZ_BLOCK_TRANSFER_TARGET_ACTOR_DQN / _DDPG / _PMSM_DDPG / _PENDULUM_DDPG: all parameters of an actor as float32, in the
 *   order of the upload through the send fields (per layer the weights, then the biases).
 * - UZ_BLOCK_TRANSFER_TARGET_SONG: a song for the music player. Payload: channels (uint32, 1 or 2), frames
 *   (uint32), then frames * channels int16 samples. The song is not copied: it is played from the data area
 *   and becomes the last song of uz_music_song_catalog.
 *
 * While a block is on its way, no episode starts (uz_actor_pt1_update_hold_for_block), and a block is refused
 * with UZ_BLOCK_TRANSFER_BUSY while an episode or an upload through the send fields runs. */

#define UZ_ACTOR_BLOCK_TARGET_COUNT 5U
#define UZ_ACTOR_BLOCK_SONG_HEADER_BYTES 8U /**< channels and frames in front of the samples of a song */

/**
 * @brief Returns the targets for uz_block_transfer_init.
 *
 * @return const struct uz_block_transfer_target* UZ_ACTOR_BLOCK_TARGET_COUNT targets.
 */
const struct uz_block_transfer_target *uz_actor_block_targets(void);

/**
 * @brief Optional hook that is called before a new song overwrites the loaded one (the pendulum sequencer
 * releases it). NULL removes the hook.
 */
void uz_actor_block_set_song_release_hook(void (*release)(uint32_t index));

#endif // UZ_ACTOR_BLOCK_TARGETS_H
