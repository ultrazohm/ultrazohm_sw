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
#include "uz_xcp_ocm.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE

uz_xcp_rings_t uz_xcp_ocm_init_rings(void)
{
    // cppcheck-suppress misra-c2012-11.4 //. the rings are at fixed OCM addresses
    const uz_ocmRing_config_t daq = {.records = (uint8_t *)UZ_XCP_OCM_DAQ_RECORDS_ADDR,
                                     .size_bytes = UZ_XCP_OCM_DAQ_RECORDS_BYTES,
                                     .max_payload_bytes = UZ_XCP_MAX_DTO_BYTES,
                                     .producer_line = (uz_ocmRing_line_t *)UZ_XCP_OCM_DAQ_PRODUCER_LINE_ADDR,
                                     .consumer_line = (uz_ocmRing_line_t *)UZ_XCP_OCM_DAQ_CONSUMER_LINE_ADDR};
    // cppcheck-suppress misra-c2012-11.4 //. the rings are at fixed OCM addresses
    const uz_ocmRing_config_t response = {.records = (uint8_t *)UZ_XCP_OCM_RESPONSE_RECORDS_ADDR,
                                          .size_bytes = UZ_XCP_OCM_RESPONSE_RECORDS_BYTES,
                                          .max_payload_bytes = UZ_XCP_MAX_CTO_BYTES,
                                          .producer_line = (uz_ocmRing_line_t *)UZ_XCP_OCM_RESPONSE_PRODUCER_LINE_ADDR,
                                          .consumer_line = (uz_ocmRing_line_t *)UZ_XCP_OCM_RESPONSE_CONSUMER_LINE_ADDR};
    // cppcheck-suppress misra-c2012-11.4 //. the rings are at fixed OCM addresses
    const uz_ocmRing_config_t command = {.records = (uint8_t *)UZ_XCP_OCM_COMMAND_RECORDS_ADDR,
                                         .size_bytes = UZ_XCP_OCM_COMMAND_RECORDS_BYTES,
                                         .max_payload_bytes = UZ_XCP_DATAGRAM_MAX_BYTES,
                                         .producer_line = (uz_ocmRing_line_t *)UZ_XCP_OCM_COMMAND_PRODUCER_LINE_ADDR,
                                         .consumer_line = (uz_ocmRing_line_t *)UZ_XCP_OCM_COMMAND_CONSUMER_LINE_ADDR};
    const uz_xcp_rings_t rings = {.daq = uz_ocmRing_init(daq), .response = uz_ocmRing_init(response), .command = uz_ocmRing_init(command)};
    return (rings);
}
#endif /* UZ_XCP_ENABLE */
