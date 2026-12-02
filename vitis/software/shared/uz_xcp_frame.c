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
#include "uz_xcp_frame.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include <stddef.h>
#include "uz_shared_HAL.h"

/* Offset of the counter field in the transport layer header [dlc][ctr]. */
#define UZ_XCP_FRAME_COUNTER_OFFSET 2U

static uint16_t uz_xcp_frame_read_u16(const uint8_t *bytes);
static void uz_xcp_frame_write_u16(uint8_t *bytes, uint16_t value);

uint16_t uz_xcp_frame_get_dlc(const uz_xcp_datagram_t *datagram, uint32_t offset)
{
    uz_assert_not_NULL(datagram);
    uz_assert_not_NULL(datagram->bytes);
    uint16_t frame_dlc = 0U;
    const bool header_inside = (offset < datagram->length) && ((datagram->length - offset) >= UZ_XCP_TL_HEADER_BYTES);
    if (header_inside)
    {
        const uint16_t dlc = uz_xcp_frame_read_u16(&datagram->bytes[offset]);
        if ((uint32_t)dlc <= (datagram->length - offset - UZ_XCP_TL_HEADER_BYTES))
        {
            frame_dlc = dlc;
        }
    }
    return (frame_dlc);
}

uint32_t uz_xcp_frame_get_next_offset(uint32_t offset, uint16_t dlc)
{
    return (offset + UZ_XCP_TL_HEADER_BYTES + (uint32_t)dlc);
}

uint8_t uz_xcp_frame_get_first_packet_byte(const uz_xcp_datagram_t *datagram, uint32_t offset)
{
    uz_assert_not_NULL(datagram);
    uz_assert_not_NULL(datagram->bytes);
    uz_assert((offset + UZ_XCP_TL_HEADER_BYTES) < datagram->length);
    return (datagram->bytes[offset + UZ_XCP_TL_HEADER_BYTES]);
}

bool uz_xcp_frame_is_valid_chain(const uz_xcp_datagram_t *datagram, uint32_t max_dlc)
{
    uz_assert_not_NULL(datagram);
    uint32_t offset = 0U;
    bool valid = (datagram->length != 0U);
    while (valid && (offset != datagram->length))
    {
        const uint16_t dlc = uz_xcp_frame_get_dlc(datagram, offset);
        valid = (dlc != 0U) && ((uint32_t)dlc <= max_dlc);
        offset = uz_xcp_frame_get_next_offset(offset, dlc);
    }
    return (valid);
}

uint16_t uz_xcp_frame_get_counter(const uz_xcp_datagram_t *datagram, uint32_t offset)
{
    uz_assert_not_NULL(datagram);
    uz_assert_not_NULL(datagram->bytes);
    uz_assert((offset + UZ_XCP_TL_HEADER_BYTES) <= datagram->length);
    return (uz_xcp_frame_read_u16(&datagram->bytes[offset + UZ_XCP_FRAME_COUNTER_OFFSET]));
}

uint32_t uz_xcp_frame_count_lost_messages(const uz_xcp_datagram_t *datagram)
{
    uint32_t lost_messages = 0U;
    uint32_t offset = 0U;
    uint16_t dlc = uz_xcp_frame_get_dlc(datagram, offset);
    while (dlc != 0U)
    {
        lost_messages += 1U + (uint32_t)uz_xcp_frame_get_counter(datagram, offset);
        offset = uz_xcp_frame_get_next_offset(offset, dlc);
        dlc = uz_xcp_frame_get_dlc(datagram, offset);
    }
    return (lost_messages);
}

uint32_t uz_xcp_frame_add_lost_messages(uint8_t *message, uint32_t lost_messages)
{
    uz_assert_not_NULL(message);
    const uint16_t reported = uz_xcp_frame_read_u16(&message[UZ_XCP_FRAME_COUNTER_OFFSET]);
    uint32_t added = 0U;
    if (reported < UZ_XCP_CTR_SKIP_MAX)
    {
        added = UZ_XCP_CTR_SKIP_MAX - (uint32_t)reported;
        if (lost_messages < added)
        {
            added = lost_messages;
        }
    }
    uz_xcp_frame_write_u16(&message[UZ_XCP_FRAME_COUNTER_OFFSET], (uint16_t)((uint32_t)reported + added));
    return (lost_messages - added);
}

uint16_t uz_xcp_frame_stamp_counter(uint8_t *message, uint16_t counter)
{
    uz_assert_not_NULL(message);
    const uint16_t reported = uz_xcp_frame_read_u16(&message[UZ_XCP_FRAME_COUNTER_OFFSET]);
    const uint16_t stamped = (uint16_t)(counter + reported);
    uz_xcp_frame_write_u16(&message[UZ_XCP_FRAME_COUNTER_OFFSET], stamped);
    return ((uint16_t)(stamped + 1U));
}

/* The fields of the transport layer header are little endian. */
static uint16_t uz_xcp_frame_read_u16(const uint8_t *bytes)
{
    return ((uint16_t)((uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << 8U)));
}

static void uz_xcp_frame_write_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value & 0xFFU);
    bytes[1] = (uint8_t)(value >> 8U);
}
#endif /* UZ_XCP_ENABLE */
