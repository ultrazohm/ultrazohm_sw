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

#pragma once
#ifdef __cplusplus
extern "C" {
#endif

// ========== Include Files =========================================================================
#include "lwip/sockets.h"
#include "defines.h"
#include "APU_RPU_shared.h"						// JS_CHANNELS for NetworkSendStruct

#include "xparameters.h"								//SW: Include for the implemented IP-Blocks from the PL
#include "xstatus.h"
#include "xscugic.h"									//Include for Interrupt handler (necessary for all interrupts)
#include "xipipsu.h"									//Include for Interrupt handler (necessary for all IPI interrupts)
#include "xbasic_types.h" 								//Include for Datatypes
#include "math.h"										//Include for math operations
#include "include/uz_apu_assert_configuration.h"
#include "uz/uz_HAL.h"

// ========== Threads =========================================================================
#define THREAD_STACKSIZE 1024
#define THREAD_PRIO_I2CIO                   1U
#define THREAD_PRIO_CAN                     1U
#define THREAD_PRIO_DEFAULT                 2U
#define THREAD_PRIO_MAIN                    THREAD_PRIO_DEFAULT
#define THREAD_PRIO_NETWORK_BRINGUP         THREAD_PRIO_DEFAULT
#define THREAD_PRIO_JAVASCOPE_SOCKET_MANAGER THREAD_PRIO_DEFAULT
// The JavaScope stream task does not block while a client is connected and it has little to send: it
// loops and yields. A yield only lets tasks of the same priority run, so a task below it gets the CPU
// just in the moments in which the send buffer of the stream is full. The block transfer and the lwIP
// thread that handles its packets therefore run at the priority of the stream and take turns with it.
// Measured before this: 0.33 MB/s with a JavaScope client connected, 4.25 MB/s without one.
#define THREAD_PRIO_BLOCK_TRANSFER          THREAD_PRIO_JAVASCOPE_STREAM
#define THREAD_PRIO_LWIP_WITH_BLOCK_TRANSFER THREAD_PRIO_JAVASCOPE_STREAM
#define THREAD_PRIO_JAVASCOPE_STREAM         3U
#define THREAD_PRIO_XEMACIF_INPUT           3U

// Period (in ms) of the endless loop in i2cio_thread()
#define I2CIO_THREAD_TIMER_MS	(50U)

// ========== JavaScope-Ethernet =========================================================================
// Period (in ms) of the endless loop in network_bringup_thread()
#define NETWORK_LOOPPERIOD_MS	(500U)

#define TCPPACKETSIZE 1460 // Maximum TCP packet size. Default: 1460. Jumbo frames would allow up to 8960.
#define TCPPORT 1000	   // JavaScope TCP service port
#define NETWORK_SEND_FIELD_SIZE JS_SAMPLES_PER_PACKET
// IP address, netmask, and gateway are configured in main.c.

// ========== JavaScope-Queue =========================================================================
// 50 s at 10 kHz; with 40 channels one element is 172 bytes (86 MB of the 200 MB FreeRTOS heap).
#define JS_QUEUE_SIZE_ELEMENTS  	500000
#define JS_QUEUE_RECEIVE_TICKS2WAIT 0U  // Non-blocking: the JavaScope stream task polls queue depth before dequeuing, so a timeout is not needed
#define JS_CONTROL_QUEUE_SIZE_ELEMENTS 256U


// ========== Definitions =========================================================================
#define OUTPUT_PIN							1 								//This Pin is an Output
#define INPUT_PIN							0 								//This Pin is an Input

#define ENABLE_PIN							1 								//This Pin is enabled
#define DISABLE_PIN							0 								//This Pin is disabled

#define PUSHBUTTONS_CHANNEL 				1								/* GPIO port for PushButtons */
#define LED_CHANNEL 						1								/* GPIO port for LEDs */
#define GPIO_CHANNEL 						1								/* GPIO port for GPIOs */

// ========== Structures =========================================================================

typedef struct		// One JavaScope TCP frame: status, batched slow data, JS_CHANNELS sampled channels, slow-data IDs.
{
	uint32_t status;
	float slowDataContent[NETWORK_SEND_FIELD_SIZE];
	float val[JS_CHANNELS][NETWORK_SEND_FIELD_SIZE]; // channel-major: CH1 samples, CH2 samples, ...
	float slowDataID[NETWORK_SEND_FIELD_SIZE];
} NetworkSendStruct;


// ========== Functions and Threads ======================================================================
int main_thread();
void print_javascope_app_header(ip_addr_t *ip);
void javascope_socket_manager_thread(void *p);
void block_transfer_thread(void *p);
void lwip_init();


#ifdef __cplusplus
}
#endif

