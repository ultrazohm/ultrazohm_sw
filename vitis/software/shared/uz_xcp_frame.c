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
#include "uz_xcp_frame.h"

uint16_t uz_xcp_frame_get_dlc(const uz_xcp_datagram_t *datagram, uint32_t offset)
{
    uint16_t frame_dlc = 0U;
    const bool header_inside = (offset < datagram->length) && ((datagram->length - offset) >= UZ_XCP_TL_HEADER_BYTES);
    if (header_inside)
    {
        const uint16_t dlc = (uint16_t)((uint16_t)datagram->bytes[offset] | (uint16_t)((uint16_t)datagram->bytes[offset + 1U] << 8U));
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
    return (datagram->bytes[offset + UZ_XCP_TL_HEADER_BYTES]);
}

bool uz_xcp_frame_is_valid_chain(const uz_xcp_datagram_t *datagram, uint32_t max_dlc)
{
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
