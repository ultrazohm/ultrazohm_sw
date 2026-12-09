# Slow host-to-board transfers: TCP settings of the FreeRTOS BSP

Status 2026-12-09. Describes why large blocks sent from the host to the A53 arrive at only
about 0.3 MB/s while a JavaScope client is connected, and what would change that. Despite the
file name, the cause is not in the BSP settings. Nothing in the BSP was changed.

## Symptom

The block transfer (`applications/pt1/block_transfer.py`, TCP port 1001 on the A53,
`vitis/software/FreeRTOS/sw/block_transfer.c`) works and its checksum passes, but it is slow
for large payloads:

| Measured on the bench | Result |
|---|---|
| 1.2 MB (30 s of song), receive loop that only yields | 3.9 s, 0.31 MB/s |
| 1.2 MB, receive loop that sleeps in `select` | 5.3 s, 0.23 MB/s |
| 11.1 MB (song of 4.6 minutes), during a training run | 35.8 s, 0.31 MB/s |
| 3,080 bytes (770 actor parameters), yielding loop | 34 ms per upload |
| 3,080 bytes, `select` loop | 42 ms per upload |

Of the 5.3 s in the second row, 5.06 s were spent sending and 0.26 s waiting for the reply
that includes the CRC-32 pass on the R5. The time is in the network path, not in the R5.

All of these were measured with the service connected to port 1000 of the board.

## Settings involved

From the generated BSP
(`vitis/workspace/UltraZohm/psu_cortexa53_0/FreeRTOS_domain/bsp/psu_cortexa53_0/include/`):

| Setting | Value | Meaning here |
|---|---|---|
| `TCP_WND` | 2048 | Receive window: bytes the host may send before the board has to acknowledge and reopen it |
| `TCP_MSS` | 1460 | Largest segment; the window is 1.4 segments |
| `TCP_SND_BUF` | 8192 | Send buffer (board to host), not the limit here |
| `PBUF_POOL_SIZE`, `PBUF_POOL_BUFSIZE` | 256, 1700 | Receive buffers of the stack |
| `MEM_SIZE` | 131072 | Heap of lwIP |
| `LWIP_SO_RCVTIMEO` | not set (off) | Sockets have no receive timeout |
| `configTICK_RATE_HZ` | 100 | Scheduler tick of 10 ms; `pdMS_TO_TICKS(1)` is 0 |
| `TCPIP_THREAD_PRIO`, `DEFAULT_THREAD_PRIO` | 2 | Same priority as the application threads |

The lwIP values are the defaults of the Xilinx `lwip211` library. The BSP is configured in
`tcl_scripts/vitis_configure_UltraZohm_bsp_settings.tcl`, which sets the socket API, DHCP and
the FreeRTOS heap, but none of the TCP sizes.

## Cause

The first explanation, one scheduler tick per 2 kB window, was wrong. The receive path of the
lwIP sources in the BSP has no tick-quantised wait: every step is event-driven, and the board
announces the window again as soon as the application has read (`tcp_recved` runs in the
calling thread, `LWIP_TCPIP_CORE_LOCKING` is 1).

The delay comes from the JavaScope stream task (`javascope_stream_thread` in
`vitis/software/FreeRTOS/sw/ethernet.c`, priority 3). While a client is connected to port 1000
and fewer than 15 samples are queued, it does not block: it loops with `taskYIELD()`. The lwIP
thread and the block transfer task have priority 2, so they only run when the stream task
blocks, which is when its send buffer is full, every 3 to 5 ms. Every 2 kB window needs one
turn of the lwIP thread and one of the block transfer task.

Confirmed on the bench with the same 1.2 MB block:

| JavaScope client on port 1000 | Time | Rate |
|---|---|---|
| none connected | 0.28 s (0.17 s sending) | 4.25 MB/s |
| service connected | 3.61 s (3.41 s sending) | 0.33 MB/s |

So the 2048-byte window is not what limits the transfer today: without the stream it already
carries about 7 MB/s while sending.

## What was tried in our own code

- A receive loop that sleeps in `select` until data arrives: slower (rows 2 and 5 of the first
  table), because it needs one more wake-up per window while the stream task holds the CPU.
- The current loop looks for data without sleeping and yields; between two blocks it sleeps
  in `select`.

## Fix

The block transfer task and the lwIP thread now run at the priority of the JavaScope stream
task, so they take turns with it instead of waiting for it to block
(`THREAD_PRIO_BLOCK_TRANSFER`, `THREAD_PRIO_LWIP_WITH_BLOCK_TRANSFER` in
`vitis/software/FreeRTOS/main.h`; the lwIP thread is raised at start-up in
`sw/block_transfer.c`). The receive loop sleeps in `select`.

Measured on the bench after a flash, with the service connected to port 1000:

| | Before | After |
|---|---|---|
| 1.2 MB (30 s of song) | 3.6 s, 0.33 MB/s | 0.29 s, 4.18 MB/s |
| 770 actor parameters | 34 ms | 1.4 ms (1.2 to 1.8 ms) |

Still to be confirmed: that the JavaScope stream loses no samples with the changed
priorities. A training run checks this, because the trainer refuses a recording with a
missing control step.

## Options without a BSP change

From the investigation of the sources; the rates are estimates, not measurements.

| Option | Expected | Touches |
|---|---|---|
| Raise the lwIP thread and the block transfer task to priority 3 and let the receive loop sleep | 3 to 8 MB/s with the stream running | Block transfer code and one priority change at start-up; the stream then shares the CPU with them |
| Let the JavaScope stream task sleep while it has nothing to send | the same, and it frees the A53 in general | The JavaScope stream code |
| Load songs before a client connects to port 1000 | 4.25 MB/s, measured | Order of the steps in the trainer |

Raising only the lwIP thread would make it worse: the stream task would then never fill its
send buffer, never block, and leave no time for the block transfer task.

A larger TCP window in the BSP settings is not needed for this.

## Practical consequence today

- Actor parameters: 1.4 ms per upload, against 1.9 s through the send fields.
- Songs: about 4 MB/s, so under 3 s for a song of 11 MB.
