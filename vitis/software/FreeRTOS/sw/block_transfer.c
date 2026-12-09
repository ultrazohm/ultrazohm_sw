/******************************************************************************
* Copyright Contributors to the UltraZohm project.
* SPDX-License-Identifier: Apache-2.0
******************************************************************************/

// A53 side of the block transfer from the host to the R5, see shared/uz_block_transfer_shared.h.
// A TCP server takes blocks (actor parameters, songs), writes their payload into the data area that
// both processors see, and hands them to the R5 with a request in the shared OCM. The R5 answers in
// the background loop, so nothing of this passes its control interrupt.

#include <stdint.h>
#include <string.h>
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwipopts.h"
#include "FreeRTOS.h"
#include "task.h"
#include "xil_cache.h"
#include "APU_RPU_shared.h"
#include "uz_block_transfer_shared.h"
#include "../main.h"
#include "../uz/uz_HAL.h"

// How long the R5 may take to answer. BEGIN and ABORT are answered within one pass of its background
// loop; COMMIT includes the CRC-32 over the payload, some seconds for a full data area.
#define BLOCK_TRANSFER_REPLY_TIMEOUT_MS 2000U
#define BLOCK_TRANSFER_COMMIT_TIMEOUT_MS 60000U
// Ticks during which the answer of the R5 is looked for without sleeping.
#define BLOCK_TRANSFER_SPIN_TICKS 2U
// The host has to keep sending: a block ends if nothing arrives for this time. Between two blocks the
// connection may stay idle as long as the host likes. The sockets of this lwIP configuration have no
// receive timeout (LWIP_SO_RCVTIMEO is off), so the receive waits in select.
#define BLOCK_TRANSFER_RECEIVE_TIMEOUT_MS 5000U
#define BLOCK_TRANSFER_HEADER_WORDS 4U
// Payload is flushed from the data cache in pieces of this size while it arrives.
#define BLOCK_TRANSFER_RECEIVE_CHUNK_BYTES 65536U
// The R5 drops a begun block that it hears nothing of for UZ_BLOCK_TRANSFER_TIMEOUT_S (30 s). A song
// takes longer than that to arrive, so the R5 is told at this interval that the payload is still coming.
#define BLOCK_TRANSFER_PROGRESS_INTERVAL_MS 5000U

static uint32_t block_transfer_sequence = 0U;

// Receives exactly length bytes; returns 0 if the connection ended, or if nothing arrived for
// BLOCK_TRANSFER_RECEIVE_TIMEOUT_MS before all bytes were there. With wait_forever, the first byte may
// take as long as it likes (the host is between two blocks).
// The task sleeps in select until data is there. It runs at the priority of the JavaScope stream task
// (main.h), so it gets the CPU as soon as that task yields and does not have to stay awake for it.
static int block_transfer_receive(int clientfd, uint8_t *destination, uint32_t length, int wait_forever)
{
	uint32_t received = 0U;
	while (received < length) {
		fd_set readable;
		struct timeval timeout = {.tv_sec = BLOCK_TRANSFER_RECEIVE_TIMEOUT_MS / 1000U, .tv_usec = 0};
		FD_ZERO(&readable);
		FD_SET(clientfd, &readable);
		const int idle = (wait_forever != 0) && (received == 0U);
		const int ready = lwip_select(clientfd + 1, &readable, NULL, NULL, (idle != 0) ? NULL : &timeout);
		if (ready <= 0) {
			// Nothing for the whole timeout, or the socket failed.
			return 0;
		}
		const int nread = lwip_recv(clientfd, destination + received, length - received, 0);
		if (nread <= 0) {
			// The host closed the connection, or the socket failed.
			return 0;
		}
		received += (uint32_t)nread;
	}
	return 1;
}

static int block_transfer_send(int clientfd, const uint8_t *source, uint32_t length)
{
	uint32_t sent = 0U;
	while (sent < length) {
		const int nwritten = lwip_send(clientfd, source + sent, length - sent, 0);
		if (nwritten <= 0) {
			return 0;
		}
		sent += (uint32_t)nwritten;
	}
	return 1;
}

// Writes a request for the R5 and waits for its reply. The sequence number is written last: it is what
// tells the R5 that the request is complete, and what the reply is matched with.
static uint32_t block_transfer_ask_r5(uint32_t command, uint32_t target, uint32_t length, uint32_t crc32, uint32_t timeout_ms)
{
	struct uz_block_transfer_request volatile * const request = (struct uz_block_transfer_request *)UZ_BLOCK_TRANSFER_REQUEST_ADDRESS;
	const struct uz_block_transfer_reply volatile * const reply = (const struct uz_block_transfer_reply *)UZ_BLOCK_TRANSFER_REPLY_ADDRESS;

	block_transfer_sequence++;
	request->magic = UZ_BLOCK_TRANSFER_MAGIC;
	request->command = command;
	request->target = target;
	request->length = length;
	request->crc32 = crc32;
	Xil_DCacheFlushRange((INTPTR)request, sizeof(struct uz_block_transfer_request));
	request->sequence = block_transfer_sequence;
	Xil_DCacheFlushRange((INTPTR)request, sizeof(struct uz_block_transfer_request));

	// The R5 answers a small block within a pass of its background loop, far below one tick (10 ms) of
	// this processor: look often at first, so that an upload of actor parameters is not slowed down, and
	// sleep between the looks once the answer takes longer (CRC-32 over a song).
	const TickType_t start = xTaskGetTickCount();
	const TickType_t limit = pdMS_TO_TICKS(timeout_ms) + 1U;
	TickType_t elapsed = 0U;
	while (elapsed <= limit) {
		Xil_DCacheInvalidateRange((INTPTR)reply, sizeof(struct uz_block_transfer_reply));
		if ((reply->magic == UZ_BLOCK_TRANSFER_MAGIC) && (reply->sequence == block_transfer_sequence) && (reply->command == command)) {
			return reply->status;
		}
		if (elapsed < BLOCK_TRANSFER_SPIN_TICKS) {
			taskYIELD();
		} else {
			vTaskDelay(1U);
		}
		elapsed = xTaskGetTickCount() - start;
	}
	return (uint32_t)UZ_BLOCK_TRANSFER_NO_REPLY;
}

// Starts the sequence numbers after the one that the shared memory holds, so that the first request
// after a restart of the A53 is new to an R5 that kept running.
static void block_transfer_resume_sequence(void)
{
	const struct uz_block_transfer_request volatile * const request = (const struct uz_block_transfer_request *)UZ_BLOCK_TRANSFER_REQUEST_ADDRESS;
	Xil_DCacheInvalidateRange((INTPTR)request, sizeof(struct uz_block_transfer_request));
	block_transfer_sequence = request->sequence;
}

// One block: header, payload into the data area, hand-over to the R5. Returns the status for the host;
// *keep_connection is 0 if the byte stream is not at a block boundary any more.
static uint32_t block_transfer_take_block(int clientfd, int *keep_connection)
{
	uint32_t header[BLOCK_TRANSFER_HEADER_WORDS] = {0U};
	*keep_connection = 0;
	if (block_transfer_receive(clientfd, (uint8_t *)header, sizeof(header), 1) == 0) {
		// The host closed the connection between two blocks, or sent no complete header.
		return (uint32_t)UZ_BLOCK_TRANSFER_RECEIVE_FAILED;
	}
	const uint32_t magic = header[0];
	const uint32_t target = header[1];
	const uint32_t length = header[2];
	const uint32_t crc32 = header[3];
	if (magic != UZ_BLOCK_TRANSFER_MAGIC) {
		return (uint32_t)UZ_BLOCK_TRANSFER_BAD_HEADER;
	}
	// The payload has to fit before it is received: nothing is written outside of the part of the data
	// area that belongs to the target. The R5 checks target and length again.
	if ((length == 0U) || (length > uz_block_transfer_area_size(target))) {
		return (uint32_t)UZ_BLOCK_TRANSFER_BAD_LENGTH;
	}
	uint32_t status = block_transfer_ask_r5((uint32_t)UZ_BLOCK_TRANSFER_COMMAND_BEGIN, target, length, 0U, BLOCK_TRANSFER_REPLY_TIMEOUT_MS);
	if (status != (uint32_t)UZ_BLOCK_TRANSFER_OK) {
		// Refused: the payload that the host sends anyway is not read, so the connection ends.
		return status;
	}

	uint8_t * const destination = (uint8_t *)(uintptr_t)(UZ_BLOCK_TRANSFER_DATA_ADDRESS + uz_block_transfer_area_offset(target));
	uint32_t received = 0U;
	TickType_t last_progress = xTaskGetTickCount();
	while (received < length) {
		const uint32_t remaining = length - received;
		const uint32_t chunk = (remaining < BLOCK_TRANSFER_RECEIVE_CHUNK_BYTES) ? remaining : BLOCK_TRANSFER_RECEIVE_CHUNK_BYTES;
		if (block_transfer_receive(clientfd, destination + received, chunk, 0) == 0) {
			(void)block_transfer_ask_r5((uint32_t)UZ_BLOCK_TRANSFER_COMMAND_ABORT, target, length, 0U, BLOCK_TRANSFER_REPLY_TIMEOUT_MS);
			return (uint32_t)UZ_BLOCK_TRANSFER_RECEIVE_FAILED;
		}
		// The R5 reads the memory, not the data cache of the A53.
		Xil_DCacheFlushRange((INTPTR)(destination + received), chunk);
		received += chunk;
		if ((received < length) && ((xTaskGetTickCount() - last_progress) >= pdMS_TO_TICKS(BLOCK_TRANSFER_PROGRESS_INTERVAL_MS))) {
			last_progress = xTaskGetTickCount();
			status = block_transfer_ask_r5((uint32_t)UZ_BLOCK_TRANSFER_COMMAND_PROGRESS, target, length, 0U, BLOCK_TRANSFER_REPLY_TIMEOUT_MS);
			if (status != (uint32_t)UZ_BLOCK_TRANSFER_OK) {
				// The R5 does not hold this block any more.
				return status;
			}
		}
	}

	status = block_transfer_ask_r5((uint32_t)UZ_BLOCK_TRANSFER_COMMAND_COMMIT, target, length, crc32, BLOCK_TRANSFER_COMMIT_TIMEOUT_MS);
	*keep_connection = 1;
	return status;
}

static void block_transfer_serve(int clientfd)
{
	int keep_connection = 1;
	while (keep_connection != 0) {
		const uint32_t status = block_transfer_take_block(clientfd, &keep_connection);
		if ((keep_connection == 0) && (status == (uint32_t)UZ_BLOCK_TRANSFER_RECEIVE_FAILED)) {
			// Nobody is there to read a reply.
			break;
		}
		const uint32_t reply[2] = {UZ_BLOCK_TRANSFER_MAGIC, status};
		if (block_transfer_send(clientfd, (const uint8_t *)reply, sizeof(reply)) == 0) {
			break;
		}
		if (status != (uint32_t)UZ_BLOCK_TRANSFER_OK) {
			uz_printf("APU: Block transfer ended with status %lu\r\n", (unsigned long)status);
		}
	}
	lwip_close(clientfd);
}

// Runs in the lwIP thread (tcpip_callback): gives that thread the priority of the JavaScope stream
// task. Both priorities belong together: with the lwIP thread alone raised, the packets of the stream
// would be handled so promptly that its send buffer never fills, it would never block, and a block
// transfer task below it would get no CPU time at all.
static void block_transfer_raise_lwip_priority(void *unused)
{
	(void)unused;
	vTaskPrioritySet(NULL, THREAD_PRIO_LWIP_WITH_BLOCK_TRANSFER);
}

/*---------------------------------------------------------------------------*
 *  block_transfer_thread
 *      Listens on UZ_BLOCK_TRANSFER_TCP_PORT and serves one host at a time.
 *---------------------------------------------------------------------------*/
void block_transfer_thread(void *p)
{
	(void)p;
	struct sockaddr_in address, remote;
	int size = sizeof(remote);
	const int sock = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (sock < 0) {
		return;
	}
	address.sin_family = AF_INET;
	address.sin_port = htons(UZ_BLOCK_TRANSFER_TCP_PORT);
	address.sin_addr.s_addr = INADDR_ANY;
	if (lwip_bind(sock, (struct sockaddr *)&address, sizeof(address)) < 0) {
		return;
	}
	lwip_listen(sock, 1);
	if (tcpip_callback(block_transfer_raise_lwip_priority, NULL) != ERR_OK) {
		uz_printf("APU: Block transfer could not raise the priority of the lwIP thread; transfers stay slow while JavaScope is connected\r\n");
	}
	block_transfer_resume_sequence();
	uz_printf("APU: Block transfer on TCP port %u\r\n", (unsigned int)UZ_BLOCK_TRANSFER_TCP_PORT);

	while (1) {
		const int clientfd = lwip_accept(sock, (struct sockaddr *)&remote, (socklen_t *)&size);
		if (clientfd > 0) {
			block_transfer_serve(clientfd);
		}
	}
}
