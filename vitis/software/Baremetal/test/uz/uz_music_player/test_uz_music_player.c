#ifdef TEST

#include "unity.h"

#include "uz_music_player.h"
#include "test_assert_with_exception.h"
#include <stddef.h>

static const int16_t mono_samples[4] = {0, 16384, -32768, 32767};
static const struct uz_music_player_song mono = {.samples = mono_samples, .frames = 4U, .channels = 1U};
static const int16_t stereo_samples[6] = {16384, -16384, 0, 8192, -8192, 32767};
static const struct uz_music_player_song stereo = {.samples = stereo_samples, .frames = 3U, .channels = 2U};

void setUp(void)
{
}

void tearDown(void)
{
}

void test_uz_music_player_plays_a_song_with_one_channel_and_starts_again(void)
{
    struct uz_music_player player = {0};
    uz_music_player_init(&player, &mono);
    const float expected[4] = {0.0f, 0.5f, -1.0f, 32767.0f / 32768.0f};
    for (int repetition = 0; repetition < 2; repetition++)
    {
        for (int frame = 0; frame < 4; frame++)
        {
            TEST_ASSERT_EQUAL_UINT32((uint32_t)frame, uz_music_player_get_position(&player));
            const struct uz_music_player_frame sample = uz_music_player_step(&player);
            TEST_ASSERT_EQUAL_FLOAT(expected[frame], sample.direct);
            TEST_ASSERT_EQUAL_FLOAT(0.0f, sample.quadrature);
        }
    }
}

void test_uz_music_player_plays_both_channels_of_a_frame(void)
{
    struct uz_music_player player = {0};
    uz_music_player_init(&player, &stereo);
    struct uz_music_player_frame sample = uz_music_player_step(&player);
    TEST_ASSERT_EQUAL_FLOAT(0.5f, sample.direct);
    TEST_ASSERT_EQUAL_FLOAT(-0.5f, sample.quadrature);
    sample = uz_music_player_step(&player);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, sample.direct);
    TEST_ASSERT_EQUAL_FLOAT(0.25f, sample.quadrature);
    sample = uz_music_player_step(&player);
    TEST_ASSERT_EQUAL_FLOAT(-0.25f, sample.direct);
    TEST_ASSERT_EQUAL_FLOAT(32767.0f / 32768.0f, sample.quadrature);
    sample = uz_music_player_step(&player);
    TEST_ASSERT_EQUAL_FLOAT(0.5f, sample.direct);
}

void test_uz_music_player_continues_from_a_set_position(void)
{
    struct uz_music_player player = {0};
    uz_music_player_init(&player, &mono);
    uz_music_player_set_position(&player, 3U);
    TEST_ASSERT_EQUAL_FLOAT(32767.0f / 32768.0f, uz_music_player_step(&player).direct);
    TEST_ASSERT_EQUAL_UINT32(0U, uz_music_player_get_position(&player));
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_set_position(&player, 4U));
    /* A new song starts at its beginning. */
    uz_music_player_set_position(&player, 2U);
    uz_music_player_init(&player, &stereo);
    TEST_ASSERT_EQUAL_UINT32(0U, uz_music_player_get_position(&player));
}

void test_uz_music_player_refuses_invalid_songs_and_players(void)
{
    struct uz_music_player player = {0};
    const struct uz_music_player_song no_samples = {.samples = NULL, .frames = 4U, .channels = 1U};
    const struct uz_music_player_song no_frames = {.samples = mono_samples, .frames = 0U, .channels = 1U};
    const struct uz_music_player_song three_channels = {.samples = stereo_samples, .frames = 2U, .channels = 3U};
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_init(NULL, &mono));
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_init(&player, NULL));
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_init(&player, &no_samples));
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_init(&player, &no_frames));
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_init(&player, &three_channels));
    /* Not initialized. */
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_step(&player));
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_get_position(&player));
    TEST_ASSERT_FAIL_ASSERT(uz_music_player_step(NULL));
}

#endif // TEST
