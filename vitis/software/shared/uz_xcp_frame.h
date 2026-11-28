/******************************************************************************
 * Copyright 2024 Eyke Liegmann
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

#endif /* UZ_XCP_FRAME_H */
