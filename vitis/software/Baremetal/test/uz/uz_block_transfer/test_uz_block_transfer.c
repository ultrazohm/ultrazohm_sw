#ifdef TEST

#include "unity.h"

#include "uz_block_transfer.h"
#include "test_assert_with_exception.h"
#include <stdbool.h>
#include <string.h>

#define DATA_SIZE 64U
#define TARGET_A 3U
#define TARGET_B 16U

static struct uz_block_transfer_request request;
static struct uz_block_transfer_reply reply;
static uint8_t data[DATA_SIZE];

/* What the targets saw. */
static uint32_t begin_calls[2];
static uint32_t commit_calls[2];
static uint32_t abort_calls[2];
static uint32_t last_length[2];
static const uint8_t *last_data[2];
static enum uz_block_transfer_status begin_result[2];
static enum uz_block_transfer_status commit_result[2];
static uint32_t reads;
static uint32_t writes;

static enum uz_block_transfer_status begin_a(uint32_t length) { begin_calls[0]++; last_length[0] = length; return begin_result[0]; }
static enum uz_block_transfer_status commit_a(const uint8_t *block, uint32_t length) { commit_calls[0]++; last_data[0] = block; last_length[0] = length; return commit_result[0]; }
static void abort_a(void) { abort_calls[0]++; }
static enum uz_block_transfer_status begin_b(uint32_t length) { begin_calls[1]++; last_length[1] = length; return begin_result[1]; }
static enum uz_block_transfer_status commit_b(const uint8_t *block, uint32_t length) { commit_calls[1]++; last_data[1] = block; last_length[1] = length; return commit_result[1]; }
static void abort_b(void) { abort_calls[1]++; }
static void before_read(const void *address, uint32_t length) { (void)address; (void)length; reads++; }
static void after_write(const void *address, uint32_t length) { (void)address; (void)length; writes++; }

static const struct uz_block_transfer_target targets[2] = {
        {.id = TARGET_A, .offset = 0U, .capacity = 16U, .begin = begin_a, .commit = commit_a, .abort = abort_a},
        {.id = TARGET_B, .offset = 16U, .capacity = DATA_SIZE - 16U, .begin = begin_b, .commit = commit_b, .abort = abort_b}};

static struct uz_block_transfer_config config(void) {
	const struct uz_block_transfer_config result = {.request = &request, .reply = &reply, .data = data, .data_size = DATA_SIZE,
	                                                .targets = targets, .target_count = 2U,
	                                                .before_read = before_read, .after_write = after_write};
	return result;
}

/* A request as the A53 writes it; the sequence number last. */
static void send(enum uz_block_transfer_command command, uint32_t target, uint32_t length, uint32_t crc32) {
	request.magic = UZ_BLOCK_TRANSFER_MAGIC;
	request.command = (uint32_t)command;
	request.target = target;
	request.length = length;
	request.crc32 = crc32;
	request.sequence++;
}

static void assert_reply(enum uz_block_transfer_command command, enum uz_block_transfer_status status) {
	TEST_ASSERT_EQUAL_UINT32(UZ_BLOCK_TRANSFER_MAGIC, reply.magic);
	TEST_ASSERT_EQUAL_UINT32(request.sequence, reply.sequence);
	TEST_ASSERT_EQUAL_UINT32((uint32_t)command, reply.command);
	TEST_ASSERT_EQUAL_UINT32((uint32_t)status, reply.status);
}

void setUp(void) {
	static bool initialized = false;
	if (!initialized) {
		/* A request that the A53 wrote before the R5 started is not answered. */
		request.sequence = 41U;
		request.magic = UZ_BLOCK_TRANSFER_MAGIC;
		request.command = (uint32_t)UZ_BLOCK_TRANSFER_COMMAND_BEGIN;
		request.target = TARGET_A;
		request.length = 8U;
		uz_block_transfer_init(config());
		initialized = true;
	}
	/* Drop a block that a test left begun. */
	send(UZ_BLOCK_TRANSFER_COMMAND_ABORT, 0U, 0U, 0U);
	uz_block_transfer_step(0.0f);
	memset(begin_calls, 0, sizeof(begin_calls));
	memset(commit_calls, 0, sizeof(commit_calls));
	memset(abort_calls, 0, sizeof(abort_calls));
	memset(last_length, 0, sizeof(last_length));
	begin_result[0] = UZ_BLOCK_TRANSFER_OK;
	begin_result[1] = UZ_BLOCK_TRANSFER_OK;
	commit_result[0] = UZ_BLOCK_TRANSFER_OK;
	commit_result[1] = UZ_BLOCK_TRANSFER_OK;
	for (uint32_t i = 0U; i < DATA_SIZE; i++) {
		data[i] = (uint8_t)(3U * i + 1U);
	}
	reads = 0U;
	writes = 0U;
}

void tearDown(void) {
}

void test_uz_block_transfer_crc32_is_the_one_of_zlib(void) {
	const uint8_t check[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
	TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, uz_block_transfer_crc32(check, 9U));
	TEST_ASSERT_EQUAL_HEX32(0x00000000U, uz_block_transfer_crc32(NULL, 0U));
	const uint8_t zero[4] = {0U, 0U, 0U, 0U};
	TEST_ASSERT_EQUAL_HEX32(0x2144DF1CU, uz_block_transfer_crc32(zero, 4U));
	TEST_ASSERT_FAIL_ASSERT(uz_block_transfer_crc32(NULL, 1U));
}

void test_uz_block_transfer_answers_nothing_without_a_new_request(void) {
	const uint32_t answered = reply.sequence;
	uz_block_transfer_step(1.0f);
	uz_block_transfer_step(2.0f);
	TEST_ASSERT_EQUAL_UINT32(answered, reply.sequence);
	TEST_ASSERT_EQUAL_UINT32(0U, begin_calls[0] + begin_calls[1] + commit_calls[0] + commit_calls[1]);
	TEST_ASSERT_EQUAL_UINT32(0U, writes);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
}

void test_uz_block_transfer_hands_a_checked_block_to_its_target(void) {
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_B, 40U, 0U);
	uz_block_transfer_step(1.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, UZ_BLOCK_TRANSFER_OK);
	TEST_ASSERT_TRUE(uz_block_transfer_is_active());
	TEST_ASSERT_EQUAL_UINT32(1U, begin_calls[1]);
	TEST_ASSERT_EQUAL_UINT32(40U, last_length[1]);
	TEST_ASSERT_EQUAL_UINT32(0U, begin_calls[0]);
	TEST_ASSERT_EQUAL_UINT32(1U, writes);

	/* The payload of this target is in its part of the data area. */
	send(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, TARGET_B, 40U, uz_block_transfer_crc32(&data[16], 40U));
	reads = 0U;
	uz_block_transfer_step(1.5f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, UZ_BLOCK_TRANSFER_OK);
	TEST_ASSERT_EQUAL_PTR(&data[16], last_data[1]);
	TEST_ASSERT_EQUAL_UINT32(1U, commit_calls[1]);
	TEST_ASSERT_EQUAL_UINT32(40U, last_length[1]);
	TEST_ASSERT_EQUAL_UINT32(0U, abort_calls[1]);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
	/* The request and the payload were made readable before they were read. */
	TEST_ASSERT_EQUAL_UINT32(2U, reads);
}

void test_uz_block_transfer_reports_what_the_target_says(void) {
	begin_result[0] = UZ_BLOCK_TRANSFER_BUSY;
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 8U, 0U);
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, UZ_BLOCK_TRANSFER_BUSY);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
	/* A block that was refused is not aborted: the target never had it. */
	TEST_ASSERT_EQUAL_UINT32(0U, abort_calls[0]);

	begin_result[0] = UZ_BLOCK_TRANSFER_OK;
	commit_result[0] = UZ_BLOCK_TRANSFER_BAD_DATA;
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 8U, 0U);
	uz_block_transfer_step(0.0f);
	send(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, TARGET_A, 8U, uz_block_transfer_crc32(data, 8U));
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, UZ_BLOCK_TRANSFER_BAD_DATA);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
}

void test_uz_block_transfer_refuses_unknown_targets_and_lengths(void) {
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, 99U, 8U, 0U);
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, UZ_BLOCK_TRANSFER_UNKNOWN_TARGET);
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 0U, 0U);
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, UZ_BLOCK_TRANSFER_BAD_LENGTH);
	/* Longer than the part of the data area of the target. */
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 17U, 0U);
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, UZ_BLOCK_TRANSFER_BAD_LENGTH);
	TEST_ASSERT_EQUAL_UINT32(0U, begin_calls[0] + begin_calls[1]);
	/* All of it is a valid length. */
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 16U, 0U);
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, UZ_BLOCK_TRANSFER_OK);
}

void test_uz_block_transfer_drops_a_block_with_a_wrong_crc(void) {
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 16U, 0U);
	uz_block_transfer_step(0.0f);
	const uint32_t crc32 = uz_block_transfer_crc32(data, 16U);
	/* One bit changes on the way. */
	data[5] ^= 0x10U;
	send(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, TARGET_A, 16U, crc32);
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, UZ_BLOCK_TRANSFER_BAD_CRC);
	TEST_ASSERT_EQUAL_UINT32(0U, commit_calls[0]);
	TEST_ASSERT_EQUAL_UINT32(1U, abort_calls[0]);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
}

void test_uz_block_transfer_commits_only_the_block_that_was_begun(void) {
	/* Commit without begin. */
	send(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, TARGET_A, 8U, uz_block_transfer_crc32(data, 8U));
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, UZ_BLOCK_TRANSFER_BAD_HEADER);
	/* Another target or another length than the begun one. */
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 8U, 0U);
	uz_block_transfer_step(0.0f);
	send(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, TARGET_B, 8U, uz_block_transfer_crc32(&data[16], 8U));
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, UZ_BLOCK_TRANSFER_BAD_HEADER);
	TEST_ASSERT_EQUAL_UINT32(1U, abort_calls[0]);
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 8U, 0U);
	uz_block_transfer_step(0.0f);
	send(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, TARGET_A, 12U, uz_block_transfer_crc32(data, 12U));
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, UZ_BLOCK_TRANSFER_BAD_HEADER);
	TEST_ASSERT_EQUAL_UINT32(0U, commit_calls[0] + commit_calls[1]);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
}

void test_uz_block_transfer_abort_new_begin_and_timeout_give_the_data_area_back(void) {
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 8U, 0U);
	uz_block_transfer_step(0.0f);
	send(UZ_BLOCK_TRANSFER_COMMAND_ABORT, TARGET_A, 0U, 0U);
	uz_block_transfer_step(0.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_ABORT, UZ_BLOCK_TRANSFER_OK);
	TEST_ASSERT_EQUAL_UINT32(1U, abort_calls[0]);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());

	/* A new begin replaces a block that was never finished. */
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 8U, 0U);
	uz_block_transfer_step(10.0f);
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_B, 8U, 0U);
	uz_block_transfer_step(11.0f);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, UZ_BLOCK_TRANSFER_OK);
	TEST_ASSERT_EQUAL_UINT32(2U, abort_calls[0]);
	TEST_ASSERT_EQUAL_UINT32(1U, begin_calls[1]);

	/* Nobody finishes it: after the timeout the target gets the data area back. */
	uz_block_transfer_step(11.0f + UZ_BLOCK_TRANSFER_TIMEOUT_S);
	TEST_ASSERT_TRUE(uz_block_transfer_is_active());
	uz_block_transfer_step(11.1f + UZ_BLOCK_TRANSFER_TIMEOUT_S);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
	TEST_ASSERT_EQUAL_UINT32(1U, abort_calls[1]);
}

void test_uz_block_transfer_progress_keeps_a_slow_block_alive(void) {
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_B, 40U, 0U);
	uz_block_transfer_step(100.0f);
	/* The payload takes longer than the timeout, but the A53 reports that it is arriving. */
	for (uint32_t i = 1U; i <= 5U; i++) {
		const float now_s = 100.0f + ((float)i * 0.8f * UZ_BLOCK_TRANSFER_TIMEOUT_S);
		uz_block_transfer_step(now_s - 0.1f);
		TEST_ASSERT_TRUE(uz_block_transfer_is_active());
		send(UZ_BLOCK_TRANSFER_COMMAND_PROGRESS, TARGET_B, 40U, 0U);
		uz_block_transfer_step(now_s);
		assert_reply(UZ_BLOCK_TRANSFER_COMMAND_PROGRESS, UZ_BLOCK_TRANSFER_OK);
	}
	TEST_ASSERT_EQUAL_UINT32(0U, abort_calls[1]);
	const float end_s = 100.0f + (4.0f * UZ_BLOCK_TRANSFER_TIMEOUT_S) + 1.0f;
	send(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, TARGET_B, 40U, uz_block_transfer_crc32(&data[16], 40U));
	uz_block_transfer_step(end_s);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_COMMIT, UZ_BLOCK_TRANSFER_OK);
	TEST_ASSERT_EQUAL_UINT32(1U, commit_calls[1]);

	/* Progress of a block that was not begun, or of another one, is an error. */
	send(UZ_BLOCK_TRANSFER_COMMAND_PROGRESS, TARGET_B, 40U, 0U);
	uz_block_transfer_step(end_s);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_PROGRESS, UZ_BLOCK_TRANSFER_BAD_HEADER);
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_B, 40U, 0U);
	uz_block_transfer_step(end_s);
	send(UZ_BLOCK_TRANSFER_COMMAND_PROGRESS, TARGET_A, 40U, 0U);
	uz_block_transfer_step(end_s);
	assert_reply(UZ_BLOCK_TRANSFER_COMMAND_PROGRESS, UZ_BLOCK_TRANSFER_BAD_HEADER);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
	TEST_ASSERT_EQUAL_UINT32(1U, abort_calls[1]);
}

void test_uz_block_transfer_refuses_requests_with_a_wrong_magic_or_command(void) {
	send(UZ_BLOCK_TRANSFER_COMMAND_BEGIN, TARGET_A, 8U, 0U);
	request.magic = 0x12345678U;
	uz_block_transfer_step(0.0f);
	TEST_ASSERT_EQUAL_UINT32((uint32_t)UZ_BLOCK_TRANSFER_BAD_HEADER, reply.status);
	TEST_ASSERT_EQUAL_UINT32(request.sequence, reply.sequence);
	TEST_ASSERT_EQUAL_UINT32(0U, begin_calls[0]);
	send((enum uz_block_transfer_command)7, TARGET_A, 8U, 0U);
	uz_block_transfer_step(0.0f);
	TEST_ASSERT_EQUAL_UINT32((uint32_t)UZ_BLOCK_TRANSFER_BAD_HEADER, reply.status);
	TEST_ASSERT_FALSE(uz_block_transfer_is_active());
}

void test_uz_block_transfer_is_initialized_once_with_complete_targets(void) {
	TEST_ASSERT_FAIL_ASSERT(uz_block_transfer_init(config()));
}

#endif // TEST
