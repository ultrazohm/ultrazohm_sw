/******************************************************************************
 * Copyright 2026 Eyke Aufderheide
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 ******************************************************************************/
#ifndef UZ_XCP_FRAME_H
#define UZ_XCP_FRAME_H

/**
 * @file uz_xcp_frame.h
 * @brief XCP-on-Ethernet transport layer frames in a datagram. A datagram
 * carries one or more frames [dlc:u16 LE][ctr:u16 LE][packet: dlc bytes]
 * back to back. Used by the R5 (command datagrams) and the A53 gateway
 * (received datagrams, transmitted segments).
 *
 * The counter field (ctr) is stamped by the A53 when it sends a message. Until
 * then it carries the number of messages lost just before this one (see
 * UZ_XCP_CTR_SKIP_MAX), and stamping advances the counter by that number, so
 * that the master sees every loss as a gap in the counter.
 */

#include <stdint.h>
#include <stdbool.h>
#include "uz_xcp_ocm.h" /* UZ_XCP_TL_HEADER_BYTES */

/**
 * @brief A datagram (or a received command record) to walk through.
 */
typedef struct
{
    const uint8_t *bytes;
    uint32_t length;
} uz_xcp_datagram_t;

/**
 * @brief Length of the frame that starts at offset.
 *
 * @param datagram The datagram
 * @param offset Start of the frame
 * @return dlc of the frame, or 0 if no complete frame with a non-zero dlc
 * starts at offset (end of the datagram, padding or a malformed frame)
 */
uint16_t uz_xcp_frame_get_dlc(const uz_xcp_datagram_t *datagram, uint32_t offset);

/**
 * @brief Offset of the frame that follows a frame.
 *
 * @param offset Start of the frame
 * @param dlc Its dlc
 * @return Start of the next frame
 */
uint32_t uz_xcp_frame_get_next_offset(uint32_t offset, uint16_t dlc);

/**
 * @brief First packet byte of a frame: the command code of a command, the
 * packet identifier of a response or the ODT number of a DTO. The frame must
 * have been checked with uz_xcp_frame_get_dlc().
 *
 * @param datagram The datagram
 * @param offset Start of the frame
 * @return First packet byte
 */
uint8_t uz_xcp_frame_get_first_packet_byte(const uz_xcp_datagram_t *datagram, uint32_t offset);

/**
 * @brief Checks that a datagram is a chain of frames with 1 <= dlc <= max_dlc
 * that ends exactly at the end of the datagram.
 *
 * @param datagram The datagram
 * @param max_dlc Largest dlc accepted
 * @return true if the whole datagram is well-formed
 */
bool uz_xcp_frame_is_valid_chain(const uz_xcp_datagram_t *datagram, uint32_t max_dlc);

/**
 * @brief Counter field of a frame checked with uz_xcp_frame_get_dlc(). Before
 * the A53 stamps it: the messages lost just before this one.
 *
 * @param datagram The datagram
 * @param offset Start of the frame
 * @return Counter field
 */
uint16_t uz_xcp_frame_get_counter(const uz_xcp_datagram_t *datagram, uint32_t offset);

/**
 * @brief Messages a datagram stands for if it is dropped before its counters
 * are stamped: its frames plus the losses their counter fields report. Stops
 * at the first frame uz_xcp_frame_get_dlc() refuses.
 *
 * @param datagram The datagram
 * @return Lost messages to report with a later message
 */
uint32_t uz_xcp_frame_count_lost_messages(const uz_xcp_datagram_t *datagram);

/**
 * @brief Reports lost messages in the counter field of a message that is not
 * stamped yet: adds as many as fit below UZ_XCP_CTR_SKIP_MAX to what the field
 * already reports.
 *
 * @param message Start of the message (transport layer header)
 * @param lost_messages Lost messages not reported yet
 * @return Lost messages that did not fit, for a later message
 */
uint32_t uz_xcp_frame_add_lost_messages(uint8_t *message, uint32_t lost_messages);

/**
 * @brief Stamps the transport layer counter into a message: advances the
 * counter by the losses the field reports, writes it, and returns the counter
 * of the next message.
 *
 * @param message Start of the message (transport layer header)
 * @param counter Counter of this message if nothing was lost before it
 * @return Counter of the next message
 */
uint16_t uz_xcp_frame_stamp_counter(uint8_t *message, uint16_t counter);

#endif /* UZ_XCP_FRAME_H */
