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
#ifndef UZ_XCP_H
#define UZ_XCP_H

/**
 * @file uz_xcp.h
 * @brief XCP slave on the R5: the XCPlite engine (third_party/xcplite) measures and
 * calibrates R5 memory; the A53 forwards XCP-on-UDP between the master
 * (CANape, xcp_poll.py) and the OCM rings (shared/uz_xcp_ocm.h).
 *
 * Selected for both processors by UZ_LOGGING_PATH (shared/uz_logging_path.h).
 *
 * DAQ events (event channel numbers as declared in CANape/UZ_XCP/uz.A2L):
 * 0 DAQ_R5 at the control-ISR rate, 1 daq_1ms, 2 daq_10ms, 3 daq_100ms,
 * 4 daq_1s.
 */

/**
 * @brief Measurement-only build. 0 (default): the master may write R5
 * variables, but only inside the data sections (.data, .sdata, .sbss, .bss).
 * 1: every write is refused with ERR_WRITE_PROTECTED. Refused writes are
 * counted in uz_xcp_write_denied_count.
 */
#ifndef UZ_XCP_READ_ONLY
#define UZ_XCP_READ_ONLY 0
#endif

/**
 * @brief Transport profile. 1 (default): uz_xcp_trigger_daq_events() and the
 * command execution are timed with the CPU cycle counter, the sums are in
 * uz_xcp_profile (tools/xcp_test/xcp_poll.py --stress prints them). Costs a few
 * cycle counter reads per control cycle. 0: no profile.
 */
#ifndef UZ_XCP_PROFILE
#define UZ_XCP_PROFILE 1
#endif

/**
 * @brief Initializes the XCP engine, the OCM rings and the DAQ events. Call
 * once after uz_SystemTime is initialized and before the control ISR is
 * enabled. Asserts if the engine cannot be set up.
 *
 * @param control_isr_period_s Period of ISR_Control in seconds
 * (Global_Data.av.isr_samplerate_s): sets the rate of the DAQ event DAQ_R5,
 * the time slices and the DAQ budget per control cycle
 */
void uz_xcp_init(float control_isr_period_s);

/**
 * @brief Samples every running DAQ list of the control-ISR event and of the
 * time slices that are due, publishes the DTOs to the A53 and signals it when
 * enough data waits. Call from ISR_Control, once per control cycle, after
 * uz_xcp_init().
 */
void uz_xcp_trigger_daq_events(void);

/**
 * @brief Executes the commands the A53 has handed over; their responses go out
 * at once. Call from the main loop, every iteration, after uz_xcp_init().
 */
void uz_xcp_process_commands(void);

#endif /* UZ_XCP_H */
