#ifdef TEST

#include "unity.h"
#include <math.h>
#include <string.h>
#include "uz_actor_block_targets.h"
#include "uz_actor_pmsm_replay.h"
#include "uz_actor_pt1_replay.h"
#include "uz_music_song_catalog.h"
#include "pmsm_ddpg_config.h"
TEST_SOURCE_FILE("uz_actor_block_targets.c")
TEST_SOURCE_FILE("uz_block_transfer.c")
TEST_SOURCE_FILE("uz_actor_pmsm_replay.c")
TEST_SOURCE_FILE("uz_inclined_sine_jerk_free.c")
TEST_SOURCE_FILE("uz_music_player.c")
TEST_SOURCE_FILE("uz_music_song_catalog.c")
TEST_SOURCE_FILE("uz_actor_pmsm_example.c")
TEST_SOURCE_FILE("uz_actor_pt1_replay.c")
TEST_SOURCE_FILE("uz_actor_pt1_example.c")
TEST_SOURCE_FILE("uz_exported_actor.c")
TEST_SOURCE_FILE("uz_nn.c")
TEST_SOURCE_FILE("uz_nn_layer.c")
TEST_SOURCE_FILE("uz_nn_activation_functions.c")
TEST_SOURCE_FILE("uz_matrix.c")
TEST_SOURCE_FILE("pt1_dqn_config.c")
TEST_SOURCE_FILE("pt1_ddpg_config.c")
TEST_SOURCE_FILE("pmsm_ddpg_config.c")
TEST_SOURCE_FILE("pendulum_ddpg_config.c")
TEST_SOURCE_FILE("uz_pmsm_swmodel.c")
TEST_SOURCE_FILE("uz_PMSM_config.c")
TEST_SOURCE_FILE("uz_integrator.c")

#define PMSM_PARAMETERS 770U /* 9 x 64 + 64 + 64 x 2 + 2 */
#define SONG_FRAMES 500U

static const struct uz_actor_pmsm_replay_signals *const s = &uz_actor_pmsm_replay_signals;
static const struct uz_block_transfer_target *pmsm_target;
static const struct uz_block_transfer_target *song_target;
/* uint32 storage keeps the payloads aligned like the data area. */
static uint32_t parameter_storage[PMSM_PARAMETERS];
static uint32_t song_storage[2U + SONG_FRAMES];
static uint8_t *const parameter_block = (uint8_t *)parameter_storage;
static uint8_t *const song_block = (uint8_t *)song_storage;

static struct uz_actor_pmsm_replay_inputs model_inputs(void) {
	const struct uz_actor_pmsm_replay_inputs inputs = {
	        .plant = UZ_PMSM_REPLAY_PLANT_SWMODEL, .control_state = true, .inverter_enabled = false,
	        .speed_reference_rpm = 0.0f, .current_dq_A = {0.0f, 0.0f}, .current_abc_A = {0.0f, 0.0f, 0.0f},
	        .speed_rpm = 0.0f, .dc_voltage_V = 0.0f};
	return inputs;
}

static void write_parameter(uint32_t layer, uint32_t type, uint32_t index, float value) {
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_LAYER, (float)layer);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TYPE, (float)type);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_INDEX, (float)index);
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_VALUE, value);
}

static float parameter(uint32_t position) {
	return 0.001f * (float)((int32_t)(position % 200U) - 100);
}

static void fill_parameters(void) {
	for (uint32_t i = 0U; i < PMSM_PARAMETERS; i++) {
		const float value = parameter(i);
		memcpy(&parameter_block[4U * i], &value, sizeof(float));
	}
}

/* Two-channel song: channels, frames, then the frames. */
static uint32_t fill_song(uint32_t channels, uint32_t frames) {
	int16_t *samples = (int16_t *)&song_storage[2];
	song_storage[0] = channels;
	song_storage[1] = frames;
	for (uint32_t i = 0U; i < (frames * channels); i++) {
		samples[i] = (int16_t)((int32_t)(37U * i % 20000U) - 10000);
	}
	return UZ_ACTOR_BLOCK_SONG_HEADER_BYTES + (2U * frames * channels);
}

static void upload_parameters(void) {
	fill_parameters();
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, pmsm_target->begin(4U * PMSM_PARAMETERS));
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, pmsm_target->commit(parameter_block, 4U * PMSM_PARAMETERS));
}

void setUp(void) {
	static bool initialized = false;
	if (!initialized) {
		uz_actor_pt1_replay_init(10000.0f);
		uz_actor_pmsm_replay_init(10000.0f);
		const struct uz_block_transfer_target *targets = uz_actor_block_targets();
		for (uint32_t i = 0U; i < UZ_ACTOR_BLOCK_TARGET_COUNT; i++) {
			if (targets[i].id == UZ_BLOCK_TRANSFER_TARGET_ACTOR_PMSM_DDPG) {
				pmsm_target = &targets[i];
			}
			if (targets[i].id == UZ_BLOCK_TRANSFER_TARGET_SONG) {
				song_target = &targets[i];
			}
		}
		initialized = true;
	}
	uz_actor_pmsm_replay_stop();
	(void)uz_actor_pt1_update_hold_for_block(false);
	uz_music_song_catalog_clear_loaded_song();
	uz_actor_pmsm_replay_set_exploration(0.0f);
	uz_actor_pmsm_replay_set_noise_sigma(0.0f);
	uz_actor_pmsm_replay_set_seed(1.0f);
}

void tearDown(void) {
}

void test_targets_use_their_parts_of_the_data_area(void) {
	TEST_ASSERT_NOT_NULL(pmsm_target);
	TEST_ASSERT_NOT_NULL(song_target);
	TEST_ASSERT_EQUAL_UINT32(uz_block_transfer_area_offset(UZ_BLOCK_TRANSFER_TARGET_ACTOR_PMSM_DDPG), pmsm_target->offset);
	TEST_ASSERT_EQUAL_UINT32(uz_block_transfer_area_size(UZ_BLOCK_TRANSFER_TARGET_ACTOR_PMSM_DDPG), pmsm_target->capacity);
	TEST_ASSERT_EQUAL_UINT32(uz_block_transfer_area_offset(UZ_BLOCK_TRANSFER_TARGET_SONG), song_target->offset);
	TEST_ASSERT_EQUAL_UINT32(uz_block_transfer_area_size(UZ_BLOCK_TRANSFER_TARGET_SONG), song_target->capacity);
	/* The song does not overlap the parameters and ends with the data area. */
	TEST_ASSERT_TRUE(song_target->offset >= (pmsm_target->offset + pmsm_target->capacity));
	TEST_ASSERT_EQUAL_UINT32(UZ_BLOCK_TRANSFER_DATA_SIZE, song_target->offset + song_target->capacity);
	TEST_ASSERT_EQUAL_UINT32(PMSM_PARAMETERS, uz_actor_pt1_update_parameter_count(UZ_REPLAY_PMSM_DDPG));
}

void test_parameter_block_replaces_all_parameters_of_the_actor(void) {
	upload_parameters();
	/* Upload order: per layer the weights, then the biases. */
	uint32_t position = 0U;
	for (uint32_t l = 0U; l < pmsm_ddpg_config.layer_count; l++) {
		const struct uz_nn_layer_config *layer = &pmsm_ddpg_config.layers[l];
		for (uint32_t k = 0U; k < layer->length_of_weights; k++) {
			TEST_ASSERT_EQUAL_FLOAT(parameter(position), layer->weights[k]);
			position++;
		}
		for (uint32_t k = 0U; k < layer->length_of_bias; k++) {
			TEST_ASSERT_EQUAL_FLOAT(parameter(position), layer->bias[k]);
			position++;
		}
	}
	TEST_ASSERT_EQUAL_UINT32(PMSM_PARAMETERS, position);
	/* As after an upload through the send fields: ready, not active, status published. */
	TEST_ASSERT_TRUE(uz_actor_pt1_update_parameters_ready(UZ_REPLAY_PMSM_DDPG));
	TEST_ASSERT_FALSE(uz_actor_pt1_update_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)PMSM_PARAMETERS, uz_actor_pt1_update_status.received);
	TEST_ASSERT_EQUAL_FLOAT(3.0f, uz_actor_pt1_update_status.target);
	TEST_ASSERT_EQUAL_FLOAT(0.0f, uz_actor_pt1_update_status.error);
	uz_actor_pmsm_replay_start(3.0f);
	(void)uz_actor_pmsm_replay_step(model_inputs());
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
}

void test_parameter_block_of_a_wrong_length_or_with_invalid_values_changes_nothing(void) {
	upload_parameters();
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BAD_LENGTH, pmsm_target->begin((4U * PMSM_PARAMETERS) - 4U));
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BAD_LENGTH, pmsm_target->begin((4U * PMSM_PARAMETERS) + 1U));
	TEST_ASSERT_FALSE(uz_actor_pt1_update_is_active());

	const float before = pmsm_ddpg_config.layers[0].weights[5];
	const float changed = 0.5f;
	const float invalid = NAN;
	memcpy(&parameter_block[4U * 5U], &changed, sizeof(float));
	memcpy(&parameter_block[4U * 700U], &invalid, sizeof(float));
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, pmsm_target->begin(4U * PMSM_PARAMETERS));
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BAD_DATA, pmsm_target->commit(parameter_block, 4U * PMSM_PARAMETERS));
	TEST_ASSERT_EQUAL_FLOAT(before, pmsm_ddpg_config.layers[0].weights[5]);
	TEST_ASSERT_FALSE(uz_actor_pt1_update_is_active());
}

void test_block_is_refused_while_an_episode_or_an_upload_runs_and_holds_the_actors_meanwhile(void) {
	upload_parameters();
	uz_actor_pmsm_replay_start(3.0f);
	(void)uz_actor_pmsm_replay_step(model_inputs());
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BUSY, pmsm_target->begin(4U * PMSM_PARAMETERS));
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BUSY, song_target->begin(fill_song(2U, 10U)));
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	uz_actor_pmsm_replay_stop();

	/* An upload through the send fields is on its way. */
	uz_actor_pt1_update_field(UZ_ACTOR_PT1_UPDATE_FIELD_TARGET, 3.0f);
	uz_actor_pt1_update_begin();
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BUSY, pmsm_target->begin(4U * PMSM_PARAMETERS));
	TEST_ASSERT_TRUE(uz_actor_pt1_update_is_active());
	/* It ends when it is complete; then a block is taken again. */
	for (uint32_t l = 0U; l < pmsm_ddpg_config.layer_count; l++) {
		const struct uz_nn_layer_config *layer = &pmsm_ddpg_config.layers[l];
		for (uint32_t k = 0U; k < layer->length_of_weights; k++) {
			write_parameter(l, 0U, k, 0.0f);
		}
		for (uint32_t k = 0U; k < layer->length_of_bias; k++) {
			write_parameter(l, 1U, k, 0.0f);
		}
	}
	uz_actor_pt1_update_finish();
	TEST_ASSERT_FALSE(uz_actor_pt1_update_is_active());
	upload_parameters();
}

void test_no_episode_starts_while_a_block_is_on_its_way(void) {
	upload_parameters();
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, pmsm_target->begin(4U * PMSM_PARAMETERS));
	TEST_ASSERT_TRUE(uz_actor_pt1_update_is_active());
	uz_actor_pmsm_replay_start(3.0f);
	(void)uz_actor_pmsm_replay_step(model_inputs());
	TEST_ASSERT_FALSE(uz_actor_pmsm_replay_is_active());
	TEST_ASSERT_EQUAL_FLOAT((float)UZ_PMSM_REPLAY_REJECT_PARAMETERS, s->reject);
	/* The block does not come: the actors are free again, with the parameters they had. */
	pmsm_target->abort();
	TEST_ASSERT_FALSE(uz_actor_pt1_update_is_active());
	uz_actor_pmsm_replay_start(3.0f);
	(void)uz_actor_pmsm_replay_step(model_inputs());
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
}

void test_song_block_becomes_the_last_song_of_the_catalog_and_can_explore(void) {
	const uint32_t firmware_songs = uz_music_song_catalog_firmware_count();
	const uint32_t length = fill_song(2U, SONG_FRAMES);
	const int16_t *samples = (const int16_t *)&song_storage[2];
	upload_parameters();
	TEST_ASSERT_EQUAL_UINT32(firmware_songs, uz_music_song_catalog_count());
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, song_target->begin(length));
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, song_target->commit(song_block, length));
	TEST_ASSERT_FALSE(uz_actor_pt1_update_is_active());
	TEST_ASSERT_EQUAL_UINT32(firmware_songs + 1U, uz_music_song_catalog_count());
	const struct uz_music_player_song *song = uz_music_song_catalog_get(firmware_songs);
	TEST_ASSERT_EQUAL_UINT32(SONG_FRAMES, song->frames);
	TEST_ASSERT_EQUAL_UINT32(2U, song->channels);
	/* Not copied: played from the block. */
	TEST_ASSERT_EQUAL_PTR(samples, song->samples);

	/* Selected like a song of the firmware. */
	uz_actor_pmsm_replay_set_noise_sigma(0.1f);
	uz_actor_pmsm_replay_set_exploration(1000.0f);
	uz_actor_pmsm_replay_set_song_episode_time(1.0f);
	uz_actor_pmsm_replay_start(5.0f);
	(void)uz_actor_pmsm_replay_step(model_inputs());
	TEST_ASSERT_TRUE(uz_actor_pmsm_replay_is_active());
	uz_actor_pmsm_replay_stop();

	/* The next song replaces it: until it is there, the catalog does not offer the old one, and the
	 * selection is gone. */
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, song_target->begin(fill_song(1U, 40U)));
	TEST_ASSERT_EQUAL_UINT32(firmware_songs, uz_music_song_catalog_count());
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, song_target->commit(song_block, UZ_ACTOR_BLOCK_SONG_HEADER_BYTES + 80U));
	TEST_ASSERT_EQUAL_UINT32(40U, uz_music_song_catalog_get(firmware_songs)->frames);
	TEST_ASSERT_EQUAL_UINT32(1U, uz_music_song_catalog_get(firmware_songs)->channels);
}

void test_song_block_with_an_inconsistent_header_is_refused(void) {
	uint32_t length = fill_song(2U, SONG_FRAMES);
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BAD_LENGTH, song_target->begin(UZ_ACTOR_BLOCK_SONG_HEADER_BYTES));
	TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BAD_LENGTH, song_target->begin(length + 1U));
	const uint32_t headers[4][2] = {{3U, SONG_FRAMES}, {0U, SONG_FRAMES}, {2U, SONG_FRAMES + 1U}, {2U, 0U}};
	for (uint32_t i = 0U; i < 4U; i++) {
		length = fill_song(2U, SONG_FRAMES);
		song_storage[0] = headers[i][0];
		song_storage[1] = headers[i][1];
		TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_OK, song_target->begin(length));
		TEST_ASSERT_EQUAL_INT(UZ_BLOCK_TRANSFER_BAD_DATA, song_target->commit(song_block, length));
		TEST_ASSERT_EQUAL_UINT32(uz_music_song_catalog_firmware_count(), uz_music_song_catalog_count());
		TEST_ASSERT_FALSE(uz_actor_pt1_update_is_active());
	}
}

#endif // TEST
