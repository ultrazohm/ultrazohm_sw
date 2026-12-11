/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_music_song_catalog.h"
#include <stdbool.h>
#include <stddef.h>
#include "../uz_HAL.h"
#include "../uz_global_configuration.h"

#if UZ_MUSIC_SONGS_GENERATED == 1U
/* Defines UZ_MUSIC_SONG_COUNT (at least 1) and uz_music_songs[UZ_MUSIC_SONG_COUNT]. */
#include "uz_music_song_data.inc"
#else
#define UZ_MUSIC_SONG_COUNT 0U
#endif

/* Song that was loaded at runtime; the last song of the catalog while it is there. */
static struct uz_music_player_song loaded_song = {.samples = NULL, .frames = 0U, .channels = 0U};
static bool loaded_song_is_set = false;

uint32_t uz_music_song_catalog_firmware_count(void)
{
    return UZ_MUSIC_SONG_COUNT;
}

uint32_t uz_music_song_catalog_count(void)
{
    return UZ_MUSIC_SONG_COUNT + (loaded_song_is_set ? 1U : 0U);
}

const struct uz_music_player_song *uz_music_song_catalog_get(uint32_t index)
{
    const struct uz_music_player_song *song = &loaded_song;
    uz_assert(index < uz_music_song_catalog_count());
#if UZ_MUSIC_SONGS_GENERATED == 1U
    if (index < UZ_MUSIC_SONG_COUNT)
    {
        song = &uz_music_songs[index];
    }
#endif
    return song;
}

void uz_music_song_catalog_set_loaded_song(struct uz_music_player_song song)
{
    uz_assert_not_NULL(song.samples);
    uz_assert(song.frames > 0U);
    uz_assert((song.channels == 1U) || (song.channels == 2U));
    loaded_song = song;
    loaded_song_is_set = true;
}

void uz_music_song_catalog_clear_loaded_song(void)
{
    loaded_song_is_set = false;
}
