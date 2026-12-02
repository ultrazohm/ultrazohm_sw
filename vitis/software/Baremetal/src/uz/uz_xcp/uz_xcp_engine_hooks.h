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
#ifndef UZ_XCP_ENGINE_HOOKS_H
#define UZ_XCP_ENGINE_HOOKS_H

/**
 * @file uz_xcp_engine_hooks.h
 * @brief Checks of uz_xcp that the XCPlite engine calls while it executes a
 * command. The engine reaches them through the hook macros of its R5
 * configuration (third_party/xcplite/xcplib_r5_cfg.h); nothing else calls
 * them. The other hooks are uz_xcp_memory_write64() (uz_xcp_memory.h) and
 * uz_xcp_transport_add_lost_dtos() (uz_xcp_transport.h).
 */

#include <stdint.h>

/**
 * @brief Checks a write access of the master (hook XCP_MTA_WRITE_CHECK: every
 * DOWNLOAD and SHORT_DOWNLOAD, after the read check has accepted the
 * address). Only the data sections are writable, and nothing with
 * UZ_XCP_READ_ONLY. A refused write is counted in uz_xcp_write_denied_count.
 *
 * @param address First byte
 * @param size Number of bytes
 * @return XCP error code: CRC_CMD_OK or CRC_WRITE_PROTECTED
 */
uint8_t uz_xcp_check_write(uint32_t address, uint8_t size);

/**
 * @brief Checks the selected DAQ lists against the DAQ budget before DAQ
 * starts (hook XCP_DAQ_START_CHECK). A master can ask for more DAQ than the R5
 * can sample in the control ISR; what the worst control cycle could not carry
 * is refused and counted in uz_xcp_daq_refused_count.
 *
 * @return XCP error code: CRC_CMD_OK or CRC_DAQ_CONFIG
 */
uint8_t uz_xcp_check_daq_start(void);

#endif /* UZ_XCP_ENGINE_HOOKS_H */
