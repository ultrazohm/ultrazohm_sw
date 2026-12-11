/*
 * Copyright Contributors to the UltraZohm project.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uz_music_player.h"
#include <stddef.h>
#include "../uz_HAL.h"

void uz_music_player_init(struct uz_music_player *self, const struct uz_music_player_song *song)
{
    uz_assert_not_NULL(self);
    uz_assert_not_NULL(song);
    uz_assert_not_NULL(song->samples);
    uz_assert(song->frames > 0U);
    uz_assert((song->channels == 1U) || (song->channels == 2U));
    self->song = song;
    self->position = 0U;
    self->is_ready = true;
}

struct uz_music_player_frame uz_music_player_step(struct uz_music_player *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    const struct uz_music_player_song *song = self->song;
    const uint32_t index = self->position * song->channels;
    struct uz_music_player_frame frame = {.direct = (float)song->samples[index] / UZ_MUSIC_PLAYER_FULL_SCALE, .quadrature = 0.0f};
    if (song->channels == 2U)
    {
        frame.quadrature = (float)song->samples[index + 1U] / UZ_MUSIC_PLAYER_FULL_SCALE;
    }
    self->position++;
    if (self->position >= song->frames)
    {
        self->position = 0U;
    }
    return frame;
}

void uz_music_player_set_position(struct uz_music_player *self, uint32_t position)
{
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    uz_assert(position < self->song->frames);
    self->position = position;
}

uint32_t uz_music_player_get_position(const struct uz_music_player *self)
{
    uz_assert_not_NULL(self);
    uz_assert(self->is_ready);
    return self->position;
}
