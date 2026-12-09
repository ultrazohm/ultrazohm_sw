/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_MUSIC_PLAYER_H
#define UZ_MUSIC_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

/* Plays a song that is stored as PCM in the firmware, one frame per call. The player only hands out
 * the samples, scaled to -1 ... 1. What they drive is up to the caller: the d-axis voltage of a machine
 * (direct channel alone) or the exploration signal of a controller (both channels).
 *
 * A frame has one or two channels. The second channel is the first one with every frequency shifted
 * by a quarter period (quadrature, computed by the converter on the host). The pair is a vector that
 * rotates with the momentary pitch of the song and has its momentary loudness as length. */

#define UZ_MUSIC_PLAYER_FULL_SCALE 32768.0f /**< Sample value that corresponds to 1 */

/**
 * @brief A song: interleaved signed 16-bit PCM at the rate the player is called with.
 */
struct uz_music_player_song {
	const int16_t *samples; /**< frames * channels samples, the channels of a frame next to each other */
	uint32_t frames;        /**< Number of frames, at least 1 */
	uint32_t channels;      /**< 1 (direct) or 2 (direct, quadrature) */
};

/**
 * @brief One frame, scaled to -1 ... 1.
 */
struct uz_music_player_frame {
	float direct;     /**< The song */
	float quadrature; /**< The song shifted by a quarter period; 0 for a song with one channel */
};

/**
 * @brief Data of a player. The caller owns it; uz_music_player_init has to be called first.
 */
struct uz_music_player {
	bool is_ready;
	const struct uz_music_player_song *song;
	uint32_t position;
};

/**
 * @brief Initializes a player at the start of a song.
 *
 * @param self Player to initialize.
 * @param song Song to play. It has to stay valid while the player is used.
 */
void uz_music_player_init(struct uz_music_player *self, const struct uz_music_player_song *song);

/**
 * @brief Returns the frame at the playback position and moves on by one frame.
 *
 * After the last frame the song starts again. Call it once per control interval.
 *
 * @param self Initialized player.
 * @return struct uz_music_player_frame Frame at the position before the call.
 */
struct uz_music_player_frame uz_music_player_step(struct uz_music_player *self);

/**
 * @brief Sets the playback position.
 *
 * @param self Initialized player.
 * @param position Frame that the next uz_music_player_step returns. Has to be below the number of frames.
 */
void uz_music_player_set_position(struct uz_music_player *self, uint32_t position);

/**
 * @brief Returns the playback position.
 *
 * @param self Initialized player.
 * @return uint32_t Frame that the next uz_music_player_step returns.
 */
uint32_t uz_music_player_get_position(const struct uz_music_player *self);

#endif // UZ_MUSIC_PLAYER_H
