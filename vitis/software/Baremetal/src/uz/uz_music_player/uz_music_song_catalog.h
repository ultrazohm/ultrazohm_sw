/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef UZ_MUSIC_SONG_CATALOG_H
#define UZ_MUSIC_SONG_CATALOG_H

#include <stdint.h>
#include "uz_music_player.h"

/* Songs that are compiled into the firmware. The catalog is empty unless UZ_MUSIC_SONGS_GENERATED is 1
 * in uz_global_configuration.h. Then it holds the songs of uz_music_song_data.inc, which the host tool
 * applications/pt1/music/convert_music.py writes from its manifest: the manifest selects the songs of a
 * build. The generated file and its audio sources are not part of the repository. */

/**
 * @brief Returns the number of songs: those in the firmware, and the song that was loaded at runtime if there
 * is one.
 *
 * @return uint32_t Number of songs; 0 without generated songs and without a loaded one.
 */
uint32_t uz_music_song_catalog_count(void);

/**
 * @brief Returns the number of songs that are compiled into the firmware.
 *
 * A song that is loaded at runtime has this index.
 *
 * @return uint32_t Number of generated songs.
 */
uint32_t uz_music_song_catalog_firmware_count(void);

/**
 * @brief Adds the song that was loaded at runtime to the catalog, as its last song.
 *
 * Call it only while no player uses a song that was loaded before.
 *
 * @param song The song. Its samples have to stay valid until uz_music_song_catalog_clear_loaded_song.
 */
void uz_music_song_catalog_set_loaded_song(struct uz_music_player_song song);

/**
 * @brief Removes the song that was loaded at runtime from the catalog.
 *
 * Call it only while no player uses that song.
 */
void uz_music_song_catalog_clear_loaded_song(void);

/**
 * @brief Returns a song of the catalog.
 *
 * @param index Index of the song in the order of the manifest. Has to be below uz_music_song_catalog_count.
 * @return const struct uz_music_player_song* The song.
 */
const struct uz_music_player_song *uz_music_song_catalog_get(uint32_t index);

#endif // UZ_MUSIC_SONG_CATALOG_H
