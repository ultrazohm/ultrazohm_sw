/******************************************************************************
* Copyright 2021 Sebastian Wendel, Eyke Liegmann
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
* See the License for the specific language governing permissions and limitations under the License.
******************************************************************************/

#ifndef DEFINES_H_
#define DEFINES_H_

#include "xparameters.h"


//==============================================================================================================================================================

// Platform parameters
#define PLATFORM_EMAC_BASEADDR XPAR_XEMACPS_0_BASEADDR
#define PLATFORM_ZYNQMP

// Parameter definitions
#define INTERRUPT_ID_SCUG 					XPAR_PSU_ACPU_GIC_DEVICE_ID			/* SCUGIC device that Interrupt is connected to */
#define INTERRUPT_ID_IPI 					XPAR_XIPIPSU_0_DEVICE_ID			/* IPI device that Interrupt is connected to */

// JavaScope network packet size: number of samples batched per TCP packet.
#define JS_SAMPLES_PER_PACKET 15

//==============================================================================================================================================================
// Logging path: either JavaScope (TCP) or XCP (UDP).
//
// Selected for BOTH processors by UZ_LOGGING_PATH in
// vitis/software/shared/uz_logging_path.h; do not edit the values here.
//   LOGGING_PATH_JAVASCOPE      -- JavaScope TCP server
//   LOGGING_PATH_XCP_R5_GATEWAY -- XCP: UDP <-> OCM gateway to the XCPlite
//                                  engine on the R5 (sw/xcp_gateway)
// They select the server that main.c starts and the branch of APU_IPI_ISR in
// sw/isr.c. The gateway code itself compiles only in an XCP build
// (UZ_XCP_ENABLE).
//==============================================================================================================================================================
#include "uz_logging_path.h"
#define LOGGING_PATH_JAVASCOPE      (UZ_LOGGING_PATH == UZ_LOGGING_PATH_JAVASCOPE)
#define LOGGING_PATH_XCP_R5_GATEWAY (UZ_LOGGING_PATH == UZ_LOGGING_PATH_XCP)

#if (LOGGING_PATH_JAVASCOPE + LOGGING_PATH_XCP_R5_GATEWAY) != 1
#error "defines.h: exactly one LOGGING_PATH_* must be 1"
#endif


#endif /* DEFINES_H_ */
