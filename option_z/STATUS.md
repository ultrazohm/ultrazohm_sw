# Option Z — XCPlite engine on the R5 (status)

Goal: run XCPlite's **protocol engine on the R5** (the control core) with the A53
as an Ethernet gateway — the `uz_sw_xcp_hedrive_andi` architecture, but with
**MIT XCPlite** instead of the non-redistributable XCP Basic. This gives
**arbitrary-address** measurement + calibration, which the earlier A53-image
approach (a curated eight-signal MEAS image served by an XCPlite copy on the
A53) could not. That A53-hosted path and its plan document
(`XCPLITE_DEMO_PLAN.md`, which also holds the Option Z rationale) were removed
on 2026-11-16; both are in git history up to commit c51d06c.

User documentation: `docs/source/guide/XCP/` (usage, architecture with block
diagrams, diagnostics). This file and its neighbours are the development log.

## Names and files since the refactor (2026-11-27/28)

The XCP code was refactored to the UZ coding standards on `feature/xcp_lite`
(`66a9e8437`..`53b8beb69`; the commit messages have the details). The
entries further down use the names from before. The user documentation
(`docs/source/guide/XCP/`, file table in XCP_architecture) describes the
current code; its pages XCP_performance and XCP_testing summarise the
measurements and test steps of these notes.

| Before | Now |
|--------|-----|
| engine in `Baremetal/src/sw/xcp_engine/` | `Baremetal/src/third_party/xcplite/`, with `README.md` (upstream version, UZ patches, upgrade steps) and `LICENSE` |
| `sw/xcp_engine/xcptl_ocm.c` | `uz/uz_xcp/uz_xcp_transport.c/.h` |
| `sw/xcp_engine/platform_baremetal.c` | `uz/uz_xcp/uz_xcp_platform.c/.h` |
| `xcp_r5.h`: `xcp_r5_init()`, `xcp_r5_event()`, `xcp_r5_background()` | `uz/uz_xcp/uz_xcp.h`: `uz_xcp_init()`, `uz_xcp_trigger_daq_events()` (ISR_Control), `uz_xcp_process_commands()` (main loop) |
| parts of `xcptl_ocm.c` | `uz_xcp_daq.c` (time slices, budget arithmetic), `uz_xcp_memory.c` (read/write gate, 8-byte writes), `uz_xcp_profile.c` (removed 2026-12-02) |
| `shared/uz_ocm_ring.h` (header only) | `shared/uz_ocmRing.c/.h` |
| `shared/ocm_xcp_ring.h` | `shared/uz_xcp_ocm.c/.h` |
| a frame walk on each core | `shared/uz_xcp_frame.c/.h` |
| `FreeRTOS/sw/xcp_gateway/xcp_gateway_a53.c/.h` | `uz_xcp_gateway.c/.h`, `uz_xcp_gateway_profile.c/.h` (profile removed 2026-12-02; gateway counters compacted to words 0..15, A2L/cna under the current names; R5 counters main_loop_gap, daq/response_notify, command_oversize removed) |
| ISR diagnostics inside `sw/isr.c` | `sw/isr_diag.c`, hooks in `isr.c` (`UZ_ISR_DIAG`, default 0); removed 2026-12-02 (user: clutter), `isr_jitter.py` now timing only |
| `XCP_ENGINE_R5_ENABLE` | `UZ_XCP_ENABLE` |
| `XCP_R5_READ_ONLY`, `XCP_R5_PROFILE`, `XCP_R5_DAQ_NOTIFY_BYTES/_US` | `UZ_XCP_READ_ONLY`, `UZ_XCP_PROFILE`, `UZ_XCP_DAQ_NOTIFY_BYTES/_US` |
| `XCP_R5_DAQ_BUDGET_BYTES` | `UZ_XCP_DAQ_BUDGET_BYTES_PER_S` (a data rate, divided by the control rate at start-up) |
| gateway switches `XCP_GW_*` | `UZ_XCP_GATEWAY_*` |

Unchanged: the engine switches in `xcplib_r5_cfg.h` (`XCP_CHECKSUM_MAX_SIZE`,
...; `XCP_R5_ENGINE_ASSERTS` is `UZ_XCP_ENGINE_ASSERTS` since 2026-12-01, see
the next section), `LOGGING_PATH_XCP_R5_GATEWAY` in `FreeRTOS/defines.h`, the
OCM addresses.

Measurement variables (the names in the A2L; `CANape/UZ_XCP/uz.A2L` and the
CANape project still have the old ones and must be generated again):

| Before | Now |
|--------|-----|
| `xcp_r5_cycle_count` | `uz_xcp_control_cycle_count` |
| `xcp_r5_write_denied` | `uz_xcp_write_denied_count` |
| `xcp_r5_sweep_gap_max_us` | `uz_xcp_main_loop_gap_max_us` |
| `xcp_r5_daq_budget_bytes` | `uz_xcp_daq_budget_bytes` |
| `xcp_r5_daq_cycle_bytes` | `uz_xcp_daq_requested_bytes` |
| `xcp_r5_daq_budget_refused` | `uz_xcp_daq_refused_count` |
| `xcp_r5_queue_lost` | `uz_xcp_transport_dto_lost_count` |
| `xcp_r5_cto_sent` | `uz_xcp_transport_response_count` |
| `xcp_r5_cto_dropped` | `uz_xcp_transport_response_lost_count` |
| `xcp_r5_cmd_records` | `uz_xcp_transport_command_count` |
| `xcp_r5_cmd_waits` | `uz_xcp_transport_command_wait_count` |
| `xcp_r5_cmd_oversize_drop` | `uz_xcp_transport_command_oversize_count` |
| `xcp_r5_cmd_ring_bad` | `uz_xcp_transport_command_corrupt_count` |
| `xcp_r5_daq_ipis` | `uz_xcp_transport_daq_notify_count` |
| `xcp_r5_rsp_ipis` | `uz_xcp_transport_response_notify_count` |
| `xcp_r5_prof` | `uz_xcp_profile` |
| `xcp_r5_init_result` | removed |
| `xcp_gw_ring_bad` | `uz_xcp_gateway_ring_resync_count` |
| `xcp_gw_daq_level_max` | `uz_xcp_gateway_daq_level_max_bytes` |
| `xcp_gw_cmd_dropped` | `uz_xcp_gateway_command_dropped_count` |
| `xcp_gw_drain_capped` | `uz_xcp_gateway_drain_capped_count` |
| `xcp_gw_txq_dropped` | `uz_xcp_gateway_daq_queue_dropped_count` |
| `xcp_gw_ctoq_dropped` | `uz_xcp_gateway_response_queue_dropped_count` |
| `xcp_gw_cmd_records` | `uz_xcp_gateway_command_count` |
| `xcp_gw_daq_records` | `uz_xcp_gateway_dto_count` |
| `xcp_gw_tx_malformed_drop` | `uz_xcp_gateway_tx_malformed_count` |
| `xcp_gw_rx_malformed_drop` | `uz_xcp_gateway_rx_malformed_count` |
| `xcp_gw_sendto_err` | `uz_xcp_gateway_sendto_error_count` |
| `xcp_gw_sendto_drop` | `uz_xcp_gateway_sendto_dropped_count` |
| `xcp_gw_ipi_count` | `uz_xcp_gateway_ipi_count` |
| `xcp_gw_txq_level` | `uz_xcp_gateway_daq_queue_level` |
| `xcp_gw_master_lost` | `uz_xcp_gateway_master_lost_count` |
| (new) | `uz_xcp_gateway_daq_queue_dropped_dto_count` (slot 27, `0xFFFFC074`, IMPROVEMENTS 2.12) |
| `xcp_gw_prof_*` | `uz_xcp_gateway_profile_*`: `chain_us` -> `drain_us`, `enq_us` -> `enqueue_us`, `records` -> `segments`, `sendto_n` -> `sendto_calls`, `tx_kb` -> `tx_kib`, the others keep their suffix |

## 2026-12-02: clean-up of the development code, board run

Removed (`899078c42` to `bee24bfc0`): ISR timing diagnostics (`UZ_ISR_DIAG`,
`isr_diag.c/.h`), the time profiles of both processors (`UZ_XCP_PROFILE`,
`UZ_XCP_GATEWAY_PROFILE` with the idle probe task), the R5 counters
`uz_xcp_main_loop_gap_max_us`, `uz_xcp_transport_daq_notify_count`,
`uz_xcp_transport_response_notify_count` and
`uz_xcp_transport_command_oversize_count`, and the test switch
`UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS`. The gateway counters are 16 words without
gaps (`uz_xcp_gateway_daq_queue_dropped_dto_count` at 0xFFFFC044). The A2L and
the CANape configuration use the names `uz_xcp_gateway_*`.

Board run the same afternoon, both applications rebuilt and programmed by the
user. Configuration of the user's working copy, not committed: control
interrupt at 100 kHz, one PWM IP core written in `ISR_Control`.

- `xcp_functional_checks.py`: 41 of 41. The 8-byte write checks now take the
  8-byte aligned address inside the three counters instead of requiring the
  first one to be aligned (the removals had moved them, the checks were
  skipped).
- `xcp_poll.py --stress --stress-bytes 375 --daq-seconds 60`: 306 Mbit/s,
  6,000,061 cycles, no missing or duplicated frame, all loss counters 0,
  DAQ ring at most 14.5 % full, 15 transient `lwip_sendto` failures (retried).
- `isr_jitter.py --seconds 20`: run time 4.06 us median, 4.38 us at the
  99.9th percentile, start delay 0.18 us at the 99th percentile, no sample
  missing.
- CANape: short measurement by the user without issues.

Not run: JavaScope build, pyxcp benchmark, loss test on the A53, long CANape
session, 40 kHz with the default `uz_global_configuration.h`.

## 2026-12-01: second pass against the coding guidelines (`27bb58b35`)

Review of the XCP code against `software_development_guidlines.rst` and
`coding_rules.csv`, and the refactoring that followed. No change of the
protocol, the OCM map or the layout of the measurement structures.

- `uz_ocmRing` is a multiple-instance module as the guidelines describe it:
  opaque `uz_ocmRing_t`, `uz_ocmRing_init(config)` returns the object from a
  static pool (`UZ_OCMRING_MAX_INSTANCES`, 3; set in `uz_ocmRing.h`, because
  the A53 has no `uz_global_configuration.h`). The configuration is checked
  with asserts (before: a size that was no multiple of 4 was rounded down
  silently). An object is producer or consumer, and the functions of the
  other side assert.
- Arguments are checked with `uz_assert` in the interface functions of the
  ring, the frame walker, the transport, the profile, the memory gate and the
  gateway (rule 22). The shared code gets `uz_assert` through
  `shared/uz_shared_HAL.h`. `uz_xcp_trigger_daq_events()` and
  `uz_xcp_process_commands()` assert that `uz_xcp_init()` ran; before they did
  nothing without it.
- Duplicated code removed: one function reserves a response in the R5
  transport (`queueAcquire()` and `XcpTlSendCrm()` had a copy each), one
  function hands an item to a queue in the gateway and reports its losses if
  the queue is full (DAQ segments and responses had a copy each), one pair of
  functions reads and writes the 16-bit fields of the transport layer header.
  `uz_xcp_gateway_drain_daq()` is split (packing the segments is a function of
  its own), the state of the IPI handler is one structure, and the test switch
  `UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS` no longer cuts an `if`/`else` in two.
- `uz_xcp_init()` takes the period of the control ISR
  (`Global_Data.av.isr_samplerate_s`); before, `uz_xcp.c` repeated the
  expression of `main.c` and included `include/isr.h` for it.
- The functions the engine calls are declared once, in headers of `uz_xcp`
  (`uz_xcp_engine_hooks.h` is new), and `xcplib_r5_cfg.h` includes them
  instead of declaring them again with `extern`.
- Comments: history, dates and the labels of the hedrive notes are out of the
  source; the reasons stay, the measurements are in the Sphinx pages. Stale
  comments corrected (`uz_xcp_transport_publish_daq`, "abort() stops the R5",
  "both code paths compile in either mode").
- Not changed on purpose: the brace style (the XCP code has the style of the
  reference module `uz_myIP2`, braces on their own line and four spaces; the
  text of the guidelines asks for K&R and tabs of 8), the ISR diagnostics
  (to be removed after the test phase) and the third-party engine.

| Before | Now |
|--------|-----|
| `uz_ocmRing_setup(&ring, &config)` | `ring = uz_ocmRing_init(config)` |
| `uz_ocmRing_producer_init()`, `uz_ocmRing_consumer_init()` | `uz_ocmRing_start_producer()`, `uz_ocmRing_start_consumer()` |
| `uz_ocmRing_record_bytes()` | `uz_ocmRing_get_record_bytes()` |
| `uz_xcp_ocm_setup_rings(&rings)` | `rings = uz_xcp_ocm_init_rings()` (`uz_xcp_rings_t` holds pointers) |
| `uz_xcp_init(void)` | `uz_xcp_init(float control_isr_period_s)` |
| `XCP_R5_ENGINE_ASSERTS` | `UZ_XCP_ENGINE_ASSERTS` |
| `UZ_XCP_GATEWAY_DIAG_COUNT` | `UZ_XCP_GATEWAY_DIAG_SLOT_COUNT` |
| slot names `..._TXQ_DROPPED`, `..._CTOQ_DROPPED`, `..._CMD_RECORDS`, ... | named like the counters: `..._DAQ_QUEUE_DROPPED_COUNT`, `..._RESPONSE_QUEUE_DROPPED_COUNT`, `..._COMMAND_COUNT`, ... (same slots) |
| `uz_xcp_profile_t`: `cpu_hz`, `event_calls`, `event_cyc(_max)`, `sample_cyc`, `publish_cyc(_max)`, `elapsed_cyc`, `ipis`, `commands`, `isr_ns_all`, `cmd_cyc` | `cpu_frequency_Hz`, `daq_cycle_count`, `daq_cycle_cpu_cycles(_max)`, `sample_cpu_cycles`, `publish_cpu_cycles(_max)`, `elapsed_cpu_cycles`, `daq_notification_count`, `command_count`, `isr_time_ns`, `command_cpu_cycles` (same layout, version 3; `xcp_poll.py` follows) |

Checked without hardware:

- Both applications build in the XCP and in the JavaScope configuration. The
  JavaScope ELFs contain no XCP symbol, and the R5 ELF of the XCP build still
  contains neither `_vfprintf_r` nor `_malloc_r`.
- The XCP files compile without a warning with `-Wall -Wextra -Wconversion
  -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes` on both
  toolchains.
- `ceedling test:all` in the CI image: 1658 tested, 0 failed, 2 ignored
  (1639 before). The 19 new tests cover the configuration and argument checks
  of the ring, the frame walker and the 8-byte write.
- cppcheck with the MISRA addon: no finding of a new kind in the XCP files.
  The findings that came with the asserts are rule 11.9 (`uz_assert_not_NULL`)
  and rule 8.9 (the static pool), as in every UltraZohm module that uses them
  (`uz_piController.c`: 7 x 11.9, 2 x 8.9).
- Size: R5 code +1.7 KB, A53 +2.4 KB, both from the asserts.
- Control ISR: the asserts add about seven compare-and-branch pairs per
  control cycle and five per DTO, estimated 0.05 us per cycle with one DTO.

On the board the same afternoon (40 kHz, bench configuration, `UZ_ISR_DIAG` 0;
N = this code, B = `7095dd971` built in the same worktree; flashed B, N, N, B):

- N: `xcp_functional_checks.py` 41 of 41. `--stress` 938 B per cycle 60 s
  three times and 500 B 30 s twice: every counter value once and in order.
  1200 B accepted, 1300 B refused by the DAQ budget.
- Loss reporting, N: A53 overloaded (`--stress-bytes 1400 --daq-budget 1600`):
  192,529 counter gaps = 192,529 reported by the ECU. R5 ring full (A53 built
  with `UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS` 50): 115,230 = 115,230 at 1200 B and
  57,540 = 57,540 at 938 B. Nothing lost at or after sendto.
- Control ISR, `isr_jitter.py` 30 s, execution time p50 in us:

  | DAQ load on DAQ_R5 | B | B | N | N |
  |--------------------|---|---|---|---|
  | 0 B | 16.46 | 16.46 | 16.49 | 16.50 |
  | 500 B | 18.03 | 18.00 | (failed, see below) | 17.85 |
  | 900 B | 18.83 | 18.83 | 18.67 | 18.70 |

  `xcp_poll.py` profile, uz_xcp part of the ISR: 2.96 / 2.96 (B) and
  2.90 / 2.91 us (N) at 500 B, 3.99 (B) and 4.05 to 4.08 us (N) at 938 B. So
  +0.03 us without DAQ, as estimated, and otherwise differences of both signs
  below 0.2 us, which is code placement.
- A53 unchanged: idle 68.9 % (B) and 68.3 to 68.5 % (N) at 500 B, 39.5 % and
  38.9 to 39.0 % at 938 B.
- One event without an explanation: in the first N run, the recording with
  500 B ended with "no XCP response". After the 30 s of DAQ the line was
  quiet and three SHORT_UPLOAD, 0.5 s each, got no response (the tool ignores
  a timeout of its DAQ stop). Seven seconds later the next recording
  connected and ran. It did not come back: 20 recordings of 10 s and 60 of
  3 s on the same build all passed, and afterwards the board showed 1669
  commands executed, no lost or waiting response, no dropped command, no
  malformed frame, no closed session, main-loop gap at most 125 us. The 10
  retried sendto errors since that flash show that the GEM had stopped
  transmitting now and then (PAUSE frames of the PC adapter, as in the soak
  of 11-30). No Windows event falls into those two seconds. The counters of
  the failed run itself are gone (the board was programmed again before the
  failure was seen), so the cause is open; if it shows again, read the A53
  and R5 counters before anything else.

The board and the ELFs of the main workspace are N (R5 md5 7c645b39...,
A53 23b8ede3...).

## Soak 2026-11-30/12-01: CANape overnight, three counter gaps attributed

CANape measurement by the user from 2026-11-30 21:22, no recorder, 13.5 h when
the counters were read; firmware of the evening of 11-30 (`10c556f27`). One
DTO per control cycle of ~228 B (`Global_Data.aa` 192 B, scalars, 4 B time
stamp), so 6 messages per 1400 B datagram, ~6.7k datagrams/s, ~73 Mbit/s. The
15 A53 counters were polled under their names of the 11-27 A2L (fixed slots,
still valid).

- Symptom: three "Ungültiger Zähler" in 12.4 h: 06:40:11 (6 lost),
  09:43:27.59 (6), 09:43:27.82 (3213). All forward jumps, no timeout, the
  measurement kept running. 3225 messages, 80 ms of the stream.
- The two at 09:43:27 fall into the second of a Remote Desktop reconnect to
  the bench PC (TerminalServices 09:43:25-26, "WDDM-Grafikmodus aktiviert"
  09:43:27). Nothing is logged on the PC at 06:40 (a Lenovo Vantage task
  82 s earlier).
- Counters after the soak (since boot; dto_count 1.945e9 = 40 kHz x 13.5 h,
  so they cover the soak only): sendto_drop 1, sendto_err 144, txq_dropped 0,
  txq_level 3, daq_level_max 7032 B of 114688; ring_resync, cmd_dropped,
  drain_capped, ctoq_dropped, rx/tx_malformed, master_lost all 0; cmd_count
  47203 (the polling), ipi_count 105.6 M (2171/s, 18.4 DTOs per IPI).
- Attribution: 6 of the 3225 messages were the A53's bounded-send drop (one
  datagram after six failed `lwip_sendto` over 50 ms). The other 3219 were
  lost after the A53 handed them to the GEM: USB adapter or PC. The DAQ ring
  never exceeded 7032 B (0.8 ms), so the A53 never stalled and
  `uz_xcp_transport_dto_lost_count` cannot have moved; the A53 queue never
  dropped.
- Why `lwip_sendto` fails at 73 Mbit/s: the GEM stops transmitting while it
  receives PAUSE frames (`XEMACPS_FLOW_CONTROL_OPTION` is in
  `XEMACPS_DEFAULT_OPTIONS`, and `XEmacPs_Reset` writes it into NWCFG). The
  512 TX descriptors cover ~76 ms at this datagram rate; after that every
  retry (one tick, 10 ms) counts an error and six in a row drop the datagram.
  So the 144 errors are 28-138 link stalls of 76-126 ms that the queue
  absorbed, and one stall of 126-186 ms during the RDP reconnect that cost
  one datagram. The 2026-11-23 soak counted 166 + 249 pause frames from the
  same PC adapter.
- PC side: Windows UDP "Empfangsfehler" 0 and adapter discards 0 since boot.
  Neither sees drops inside the Realtek USB GbE adapter (AMD xHCI; driver
  with 37 receive buffers and 6 URBs; EEE, Green Ethernet and flow control
  Rx & Tx on). Lost there: 3219 messages, ~537 datagrams.
- No defect in the firmware. Done 2026-12-01 (the user's decision):
  `UZ_XCP_GATEWAY_SEND_RETRY_MAX` 5 -> 20 (200 ms), so that a pause of that
  length costs no datagram; the session close on a dead link grows with it
  from about 1 s to 4 s (`UZ_XCP_GATEWAY_SEND_FAIL_LIMIT` x window). A
  supervision by time since the last successful send would decouple the two
  (not done). Open: (b) Bench PC: PCIe adapter
  instead of the USB one, EEE and Green Ethernet off, more receive buffers,
  no RDP reconnects during a soak. (c) Proof of the pause hypothesis in a
  later soak: GEM "pause frames received" (`XEMACPS_RXPAUSECNT_OFFSET`
  0x164) as a diag slot, or an A/B with flow control off on the PC adapter
  (the GEM is then never paused: sendto_err must stay 0 and every loss shows
  up as an adapter drop).
- PC checks that need no board access: `netstat -s -p udp`,
  `Get-NetAdapterStatistics`, `Get-WinEvent` (System, TerminalServices-*,
  Winlogon, TaskScheduler) around the error times;
  `CANape/UZ_XCP/WriteWindow.log` keeps every CANape message with
  microsecond stamps.

## 2026-11-30: no printf and malloc of the C library on the R5; library audit

The user asked for it after the JavaScope-build fix had shown newlib's
printf family and malloc in the XCP build (IMPROVEMENTS 5).
- Build (bench config, with LA/FC/AX): R5 `.text` 355351 -> 318990 B,
  `.data` 5348 -> 3944 B. No `printf`, `puts`, `snprintf`, `malloc`,
  `_malloc_r`, `_vfprintf_r`, `abort` or `strstr` left; `__assert_func` is
  the new one (calls `xil_printf` and `Xil_Assert`). No new warning; the
  format warnings of the direct `printf` calls in the engine's command trace
  stay, that code is not linked at level 1.
- Unit tests (CI container `2f93599`, the five `uz_xcp` files with
  `test_uz_xcp_snprintf.c`): 385 of 385 passed.
- Board, first build (with `strstr` in `__assert_func`): functional checks
  41/41, stress 938 B 60 s passed. The engine's message came through
  `uz_printf` correctly on the serial console: `[XCP  ] ERROR: DAQ memory
  overflow, 6787 of 6144 Bytes required` (the DAQ table check).
- Board, final build (without `strstr`, 1.2 KB less): functional checks
  41/41, stress 938 B 30 s passed.
- Library audit (linker maps, XCP against JavaScope builds): IMPROVEMENTS 5.
- The final build stays on the board and in the main workspace for the
  user (R5 md5 bd88f780, A53 91167ae3); A is in the scratchpad (bench/A_*.elf).

## Bench run 2026-11-30: LA, FC and AX in the firmware

Requested by the user through session uz-sw-xcp-lite-d7, after its AX bench
on 4471aed80 (AX alone 0.069 us per entry, FC+LA+AX 0.032 us). Ported onto
this branch as UZ patches (IMPROVEMENTS 2.13). Bench config, 40 kHz, 4-byte
ODT entries from `instances_ParaID_OnlineID` (`isr_jitter.py` with
`MAX_ENTRY` 4), 20 s per load, `UZ_ISR_DIAG` 1, A53 unchanged, runs
interleaved new/old/old/new. The two runs of each build agree within 0.01 us.

| ISR_Control p50 (p99), us | 10 | 25 | 50 | 75 | 100 | 150 | per entry |
| --- | --- | --- | --- | --- | --- | --- | --- |
| control (engine of ba5f9ed86) | 18.11 (18.33) | 19.38 (19.61) | 21.56 (21.81) | - | - | - | 0.086 |
| LA + FC + AX | 17.50 (17.79) | 17.92 (18.21) | 18.68 (19.03) | 19.41 (19.70) | 20.12 (20.42) | 21.55 (21.89) | 0.029 |

- XCP section of the ISR at 50 entries: 6.83 -> 3.89 us.
- 150 entries ran (21.55 us of 25 us). The old lockout at about 75 entries
  means an ISR of about 23.7 us; extrapolated, the limit is now at about
  200 to 220 entries (not measured).
- Final build (`UZ_ISR_DIAG` 0): functional checks 41 of 41 (the DAQ tables
  run out after 1020 instead of 765 entries); stress 938 B 60 s PASSED.
- No new compiler warning; one format warning of `xcplite.c` is gone.
- `-dM -E` of both engine files and of the `uz_xcp` files that include the
  engine headers: `XCP_ENABLE_DAQ_ADDREXT` is undefined in all of them
  (`xcplib_r5_cfg.h` always comes before `xcp_cfg.h`).
- Not checked: CANape. `CANape/UZ_XCP/uz.A2L` still says
  `ADDRESS_EXTENSION_FREE` (line 1011); left to the user, then restart
  CANape.
- Board and main workspace back on A afterwards.

## 2026-11-30: JavaScope builds without the XCP code

Every XCP source file compiles only with `UZ_XCP_ENABLE`, which moved to
`shared/uz_logging_path.h` (1 for XCP, and with `TEST` for the unit tests);
`start_xcp_gateway()` in `ethernet.c` only with `LOGGING_PATH_XCP_R5_GATEWAY`
(IMPROVEMENTS 5).
- XCP build (bench config) against the final build of 2026-11-29: same
  section sizes, A53 code identical. On the R5 only 4 assert line numbers
  (`mov`/`movw`) and the order of 7 linker veneers in one 48-byte block
  differ.
- JavaScope build against the one of 2026-11-29: R5 `.text` 264256 ->
  206168 B, `.rodata` -4001 B, `.data` -1500 B, `.bss` -8648 B; A53 code
  -7616 B, data -264 B. No symbol with `xcp` or `ocmRing` is left (R5 173 ->
  0, A53 53 -> 0). Besides 29 KB of XCP symbols the R5 loses 41 KB of the C
  library that only the XCP code used (printf family with float formatting,
  malloc, division helpers). Same warnings, minus the engine's format
  warnings.
- Unit tests with `UZ_LOGGING_PATH_JAVASCOPE` selected (CI container
  `2f93599`, the four `uz_xcp` test files): 325 of 325 passed.
- On the board (JavaScope build, 40 kHz): boots with the JavaScope banner and
  without a mismatch warning. JavaScope check 30 s passed: 1,200,015 samples,
  40000/s, 0 gaps, 0 repeats, period 25.000 us, ISR 15.57 us median (15.68 us
  on 2026-11-29, within the link-order noise), all 17 slow-data IDs, channel
  commands, STOP. Board and main workspace back on A afterwards.

## Bench run 2026-11-29: JavaScope after the OCM change, functional checks in the repo

Branch state `6f32ed0e6` (old OCM names as deprecated aliases) and
`0333fd97e` (functional checks script), 40 kHz bench config, programmed
through the main tree's workspace. The JavaScope variants were built with
`UZ_LOGGING_PATH` set to JavaScope locally (not committed). At the end, A
(`4471aed80` + bench config) went back onto the board and into the main
tree's workspace.

**Functional checks** (`tools/xcp_test/xcp_functional_checks.py`, TEST_PLAN
3f): 41 of 41 on the XCP build. With `UZ_XCP_READ_ONLY 1` and `--read-only`:
38 of 38. `--read-only` against the writable build fails exactly the 4 write
checks (exit 1); an ELF with the old names exits with 2; with the budget
raised to 60000 through XCP the budget check is skipped and 39 of 39 pass.
The read at address 0 is refused by the engine (null MTA pointer), not by
the gate: the ATCM from `0x0` is readable.

**Final build** of the branch state (clean build; .text and .data identical
to the builds tested above): functional checks 41 of 41. `xcp_poll.py
--stress --stress-bytes 938 --daq-seconds 60`: in the first run one
datagram was missing out of 2.4 M with every UZ loss counter at 0 and
`sendto_dropped` 0, so it was lost on the wire or in the PC (exit 2); two
repeats passed with no gap.

**JavaScope** (no hardware run since the OCM map changed on 2026-11-27):
- Boot: the A53 prints `Connect JavaScope GUI to 192.168.1.233:1000`, the
  R5 passes the start-up handshake (now in bank 0), no mismatch warning.
- Test client (session script, speaks the GUI protocol of
  `javascope/test_server.py`: frames of 1324 bytes, commands of 8 bytes),
  channels selected like the GUI: ch1 lifecheck, ch2 ISR period, ch3 ISR
  run time. 10 min: 24,000,285 samples = 40,000 per second, lifecheck +1
  from every sample to the next (0 gaps, 0 repeats; this also checks the new
  `JavaScope_update_lifecheck()`), period 25.000 us (24.72 to 25.27), run
  time 15.68 us median (max 16.63), all 17 slow-data IDs, uptime rising.
  Commands: ch4 switched to lifecheck and back to zero (visible after the
  frames already buffered), STOP harmless, the stream goes on.
- Accelerator mode (`USE_A53_AS_ACCELERATOR_FOR_R5_ISR TRUE`, local): the
  user data goes R5 -> `0xFFFD0000` -> A53 -> `0xFFFD8000` ->
  `Global_Data.av.slowDataCounter` (read over JTAG with the R5 halted for a
  moment, 8 samples: always one behind `js_cnt_slowData`, as the code
  intends; one sample caught the A53 before its answer). JavaScope 30 s
  passed; the ISR waits for the A53: 18.78 us median (+3.1 us), max 22.65 us.
- Logging-path handshake: R5 XCP + A53 JavaScope prints `APU: Warning:
  logging path mismatch - APU built for JavaScope, RPU built for XCP.` and
  the rebuild hint; the other way round `APU built for XCP, RPU built for
  JavaScope`. Both boot.
- The JavaScope build still links the XCP code: on the R5 about 17 KB code
  and 8 KB bss of the engine and `uz/uz_xcp` (no file is guarded by
  `UZ_XCP_ENABLE`), on the A53 6.8 KB of the gateway. Never called
  (IMPROVEMENTS 5). Fixed on 2026-11-30, see above.
- Tool quirks: the Vitis `armr5-none-eabi-gdb.exe` wrapper passes its
  arguments through cmd, so a `&` in `-ex` splits the command (use `-x` with
  a command file). An xsct script that fails between `stop` and `con`
  leaves the R5 halted (`Already stopped` on the next `stop`).

## Bench run 2026-11-27/28: ISR load of the XCP code (variants, not merged)

Question: what do the diagnostics of the XCP code cost in `ISR_Control`, and
does a DAQ ring in the BTCM of R5_0 help? Variants of `4471aed80` (before the
refactor, so the old names) built in a separate worktree (local branch
`test/xcp_isr_load`, not pushed; raw data not kept). 40 kHz, `UZ_ISR_DIAG 1`,
`isr_jitter.py` 30 s per load, `xcp_poll.py --stress` 30 s at 500, 938 and
1200 B per cycle, functional checks. HEAD was flashed five times between the
variants.

**Noise floor first.** The same ELF repeats within +-0.03 us (once 0.12 us
at 0 B). The same code linked in another order (the order of the
`-include src/.../subdir.mk` lines in `Debug/makefile`) moves the ISR median
by up to 0.7 us: 0 to 5.5 I-cache conflict misses per ISR. A difference
below ~0.5 us between two single builds is placement, not code (IMPROVEMENTS
2.16).

ISR_Control at 938 B per cycle, the tools' 240-byte entries:

| Variant | p50 / p99 (us) | vs HEAD (vs best relink) | R5 in the ISR | A53 idle |
|---------|----------------|--------------------------|---------------|----------|
| HEAD | 19.24 / 19.85 | - | 76.0 % | 40.1 % |
| HEAD relinked in 3 other orders | 18.98-19.69 | -0.26 .. +0.45 | | |
| `XCP_R5_PROFILE 0` | 18.95 / 19.49 | -0.29 (-0.03) | n/a | 40.2 % |
| `XCP_R5_ENGINE_ASSERTS 0` | 18.95 / 19.52 | -0.29 (-0.03) | 75.1 % | 40.1 % |
| `XCP_ENABLE_TEST_CHECKS` off | 18.81 / 19.27 | -0.43 (-0.17) | 74.5 % | 40.2 % |
| all three off | 18.63 / 19.19 | -0.61 (-0.35) | n/a | 40.2 % |
| DAQ records in the BTCM | 18.12 / 18.48 | -1.12 (-0.86) | 71.8 % | 39.1 % |

No variant lost data at 500, 938 or 1200 B; all passed the functional checks
(26/26).

**BTCM variant** (two flashes, within 0.01 us of each other under load): the
DAQ ring records at R5 `0x21000` / A53 `0xFFE21000`, 48 KB (`uz_dataMover`
uses the first 48 B at `0x20000`); the R5 skips the cache maintenance for TCM
addresses. The A53 BSP maps `0xFFE00000-0xFFFFFFFF` as one cacheable 2 MB
block, so the A53 keeps its invalidates.

| Load per cycle | HEAD, 5 flashes (p50 / p99, us) | BTCM, 2 flashes |
|---|---|---|
| 0 B | 16.90-16.91 / 17.29-17.31 | 16.64-16.76 / 16.96-17.10 |
| 500 B | 18.16-18.19 / 18.68-18.73 | 17.52-17.53 / 17.87-17.88 |
| 938 B | 19.21-19.26 / 19.81-19.95 | 18.12 / 18.47-18.48 |
| 1100 B | 19.92-19.99 / 20.38-20.61 | 18.83-18.84 / 19.21-19.22 |

- Where it comes from (R5 profile of `xcp_poll.py`): sampling into the ring
  is unchanged (2.46 us at 938 B); the publish drops from 1.18 to 0.19 us at
  938 B and from 1.41 to 0.19 us at 1200 B. The publish cleans the cache
  lines of the ring, which the uncached TCM does not need, so the saving
  grows with the bytes. D-cache misses per ISR 1 instead of 4-6.
- The A53 reads the TCM more slowly: IPI hook 12.5 instead of 11.5 us at
  938 B, A53 idle 39.1 instead of 40.1 %. Same throughput limit (clean up to
  1350 B per cycle, A53 queue overflow from 1400 B).
- The ring is smaller: 48 KB bridge about 1 ms of A53 stall at 1200 B per
  cycle, the 112 KB OCM ring 2.4 ms (computed, not tested).
- Not tested: runs longer than 30 s, lockstep mode, a full ring, CANape.

**Many separate signals** (`isr_jitter.py` with `MAX_ENTRY = 4` instead of
240, i.e. the load split into 4-byte entries; ISR p50 in us):

| Variant | 10 entries | 25 | 50 | 75 | 100 | per entry |
|---|---|---|---|---|---|---|
| HEAD | 17.8 | 19.1 | 21.3 | locked out | - | 0.088 us |
| LA: without the two asserts per entry in the copy loop | 17.4 | 18.4 | 20.1 | 21.7 | 23.2 | 0.065 us |
| FC: aligned 1/2/4/8-byte entries without the memcpy call | 17.7 | 18.7 | 20.3 | 21.7 | 23.1 | 0.059 us |
| FC + LA | 17.3 | 17.8 | 18.8 | 19.8 | 20.6 | 0.037 us |
| BTCM | 17.6 | 18.9 | 21.0 | 23.0 | - | 0.083 us |

- From about 75 separate 4-byte signals on DAQ_R5 at 40 kHz (ISR about
  23.2-23.5 us) the main loop of the R5 locks out: commands time out, STOP
  included, and only reprogramming ends the measurement. The DAQ budget
  counts bytes (75 x 4 B = 300 B of 1250 B) and lets it pass (IMPROVEMENTS
  2.13).
- BTCM survived 75 entries by a hair: the cost per entry is in the sampling,
  which the TCM does not change.
- The tools' 240-byte entries hide this. CANape and pyxcp merge adjacent
  variables into one entry, so it hits scattered scalars.

## Bench run 2026-11-27: lost DTOs as gaps in the transport counter

Refactor build with the loss reporting (code of `d3a75b296`), 40 kHz,
`xcp_poll.py --stress`. The R5 cases ran with an A53 built with
`UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS 50` (the gateway leaves the DAQ ring alone
for 50 ms of every second).

| Case | Run | CTR gaps | ECU loss counters | after sendto |
|---|---|---|---|---|
| A53 queue full, 1400 B per cycle, budget raised to 1600 | 30 s | 167,463 (7.7 %) | 167,463 | 0 |
| A53 queue full, 1800 B per cycle, budget raised to 2000 | 30 s | 242,691 (11.6 %) | 242,691 | 0 |
| R5 ring full, 1200 B per cycle | 30 s | 115,230 (5.0 %) | 115,230 | 0 |
| R5 ring full, 938 B per cycle | 30 s | 57,541 (5.0 %) | 57,541 | 0 |

- Without loss: 938 B per cycle 4 x 60 s (two link orders) and a 300 s soak
  PASSED, budget 1200 B PASSED, functional checks 26/26, Ceedling 1627
  tested, 0 failed.
- One 60 s run of the build before the loss reporting (the code of
  `66a9e8437`) lost 1 frame after sendto (PC or wire); its repeat was clean.
- ISR time: a first A/B showed +0.5 us, but that was placement. The build
  relinked in five orders took 16.12-16.76 us at 0 B and 18.26-18.90 us at
  900 B per cycle, the build before it 16.25 us and 18.28-18.38 us
  (`UZ_ISR_DIAG 0`); two of the relinks were faster than the build without
  the feature.
- Not tested: how CANape reacts to the gaps.

## pyxcp benchmark 2026-11-27 (`tools/xcp_test/xcp_bench_pyxcp.py`)

An independent master for reviews (pyxcp 0.30.5), same build: 300, 936 and
1200 B per cycle for 20 s each gave 800,038, 800,044 and 800,052 samples, all
present (the cycle count steps by 1), no counter gaps, period of
ISR_Control 25.000 us mean; 1300 B was refused by the budget as intended;
SHORT_UPLOAD round trip 0.21 ms median, 0.34 ms p99. The script checks the
raw frames, because the Python decoder of pyxcp cannot keep up with 40,000
samples of 150 values per second.

## Bench run 2026-11-27: throughput limit, datagram size, DAQ budget (feature/ocm_ring)

Ring build, 40 kHz, `UZ_ISR_DIAG 0`, `xcp_poll.py --stress` (one list on
DAQ_R5), 20-30 s per point. Outputs in the session scratchpad
(`canape/sweep40*`, `canape/budget`).

| B/cycle | datagrams/s | delivered | A53 idle | ISR | result |
|---------|-------------|-----------|----------|-----|--------|
| 1250 | 40k (2 DTOs each) | 398 Mbit/s | 38 % | 19.5 us | clean |
| 1350 | 40k (2 DTOs each) | 432 Mbit/s | 34 % | 19.9 us | clean |
| 1400 | 73k (1 DTO each) | 410 Mbit/s | 0.3 % | 19.9 us | `xcp_gw_txq_dropped` |
| 1563-2500 | 63-72k | 434-555 Mbit/s | ~0 % | 20.3-22.5 us | `xcp_gw_txq_dropped` |
| 2813-3125 | ~65k | 370-410 Mbit/s | ~0 % | - | R5 main loop starved |

- The A53 sets the limit: ~11.8 us per datagram + ~3.4 ns per byte (fit
  over the saturated points, within 5 %), so ~60-70k datagrams/s. At 40 kHz
  one datagram per cycle passes and two do not.
- At 3125 B per cycle the STOP command never ran: DAQ kept running, the
  CMD ring held 744 unread bytes, and only reprogramming recovered. This
  led to the DAQ budget.
- 1472-byte datagrams (`88c946107`): 1400 and 1450 B per cycle clean
  (464 Mbit/s), 1460 B dropped as predicted (two datagrams per cycle). But
  `lwip_sendto` took 5.9 us up to 1456-byte datagrams and 13.1 us from 1464
  bytes on (bisected), leaving the A53 7 % idle at 1450 B instead of 34 %.
  Back to 1400 (`2505516ec`).
- DAQ budget (`14ade483d`, 1250 B per cycle at 40 kHz): 1200 B payload
  (1220 B counted) PASSED; 1250 B (1272 B counted, the same on the R5)
  refused with `ERR_DAQ_CONFIG`, `xcp_poll.py` exit 5.
- 8-byte writes (`69ded3fc9`): DOWNLOADs at an aligned and an odd address
  read back correctly. Functional checks 26/26, 938 B per cycle for 60 s
  PASSED with the ISR at 18.15 us (18.25 us the day before).
- Command round trip (`cmd_latency.py`, 400 per point, 0/500/900 B per
  cycle): median 231-277 us, p99 349-550 us, max 404-628 us on a quiet PC.
  A run while Sphinx and Edge were busy on the same PC had maxima of 13.7
  and 23.6 ms, with the R5's worst main-loop gap at 0.9 ms: PC-side delays.

## Bench run 2026-11-26: OCM rings vs. the main-loop exchange (feature/ocm_ring)

Branch `feature/ocm_ring` (local) replaces the XCP_OUT/XCP_IN exchange by
three rings in OCM banks 2+3 (`shared/ocm_xcp_ring.h`, `shared/uz_ocm_ring.h`):
the engine writes the DTOs straight into the DAQ ring in the control ISR,
which publishes them at the end of `xcp_r5_event()`; the main loop only runs
commands. Compared against `bc6da2097` (A) with the same bench config, each
variant flashed twice, interleaved A B B A; the two runs of a variant agree
within 0.05 us. Both builds with `UZ_ISR_DIAG 1` for the ISR times (adds
~0.8 us to every value), without it for throughput and commands. DAQ load:
`isr_jitter.py --load-r5 N --load-symbol instances_ParaID_OnlineID` (DDR),
30 s per point; payload per cycle = 48 B timing/diag + N.

ISR_Control execution time [us], p50 / p99 / p99.9:

| 40 kHz  | A (main-loop copy)    | B (rings)             |
|---------|-----------------------|-----------------------|
| 48 B    | 16.38 / 16.76 / 16.98 | 16.81 / 17.14 / 17.29 |
| 248 B   | 16.81 / 17.54 / 18.01 | 17.34 / 17.77 / 17.99 |
| 548 B   | 17.53 / 18.51 / 18.98 | 18.14 / 18.61 / 18.81 |
| 948 B   | 18.22 / 19.76 / 20.50 | 19.02 / 19.48 / 19.68 |

| 10 kHz  | A                     | B                     |
|---------|-----------------------|-----------------------|
| 48 B    | 16.41 / 16.87 / 17.08 | 16.81 / 17.14 / 17.35 |
| 948 B   | 18.44 / 20.03 / 20.67 | 19.06 / 19.52 / 19.74 |
| 2048 B  | 22.46 / 24.83 / 25.65 | 22.48 / 23.00 / 23.18 |
| 3648 B  | 28.54 / 31.32 / 32.26 | 26.66 / 27.34 / 27.65 |

- B costs 0.4-0.8 us more in the median at up to ~1 KB per cycle: the
  publish (clean of the cycle's records + write position, ~1.3 us/KB plus
  ~0.3 us fixed) moved into the ISR.
- The spread is much smaller: p99.9 - p50 at 948 B is 0.66 us with B and
  2.3 us (40 kHz) / 2.2 us (10 kHz) with A. A's slow cycles are the ones
  that interrupt the main-loop copy (cause 3 of IMPROVEMENTS 2.9); B has
  no such copy. At 2-3.6 KB per cycle (10 kHz) B is as fast or faster in
  the median as well.
- Start delay p99: B 0.18-0.19 us at every load (one run 0.37 us at
  3648 B), A 0.18 us idle rising to 0.50 us at 948 B; max B 0.3-0.9 us,
  A 0.8-1.3 us.

Throughput and R5 budget (`xcp_poll.py --stress`, UZ_ISR_DIAG 0; all runs
PASSED, every transport counter value once, no loss on R5 or A53):

| run                     | A: R5 busy (ISR + exchanges) | B: R5 busy (ISR) | A53 idle A / B |
|-------------------------|------------------------------|------------------|----------------|
| 40 kHz, 500 B, 160 Mbit/s | 66.6 + 9.4 = 76.0 %        | 69.1 %           | 67.2 / 69.2 %  |
| 40 kHz, 938 B, 300 Mbit/s | 69.7 + 16.5 = 86.2 %       | 73.0 %           | 38.1 / 40.0 %  |
| 10 kHz, 3750 B, 300 Mbit/s | 26.2 + 13.4 = 39.6 %      | 26.4 %           | 36.0 / 42.7 %  |

- B's R5 cost per KB: sampling into OCM ~2.6 us, publish 1.24 us; the copy
  of A (3.1 us/KB CPU) and its flush (1.3 us/KB) disappear.
- DAQ ring fill at most 4.6 % (40 kHz, 938 B) and 6.9 % (10 kHz, 3750 B)
  of the 112 KB; the A53 got ~8000 IPIs/s (A: ~6800).
- Command round trip (`cmd_latency.py`, SHORT_UPLOAD, 400 per point,
  median / p99 us): about equal. 40 kHz idle A 222-241 / 389-486,
  B 243-259 / 479-483; 900 B A 260-273 / 381-401, B 232-240 / 300-337.
  10 kHz 3600 B A 216-217 / 292-314, B 213-215 / 319-331. The idle p99
  values scatter by 100 us between runs of the same build (PC side).
- Functional checks 26/26 on B (memory gate incl. the new OCM areas, DAQ
  limits, 30 x connect / DAQ 320 Mbit/s / disconnect).

## Bench run 2026-11-17 (40 kHz control rate, MAX_DTO 248)

The 2026-11-16 series below ran on hardware for the first time, stress tests
only (`xcp_poll.py --stress`, 20-60 s each):
- 100, 250 and 400 B/cycle (up to 128 Mbit/s): no loss anywhere. The
  consumption handshake caught every late IPI read (`xcp_r5_out_held` > 0,
  `xcp_r5_queue_lost` 0).
- 500 B/cycle (160 Mbit/s): borderline, 0 loss in one run, some
  `xcp_r5_queue_lost` in another; 8 % of the A53 reads torn.
- 1000 B/cycle (320 Mbit/s): collapse. About a third of the cycles lost in
  the R5 queue, 61 % of the A53 reads torn, A53 handled only ~3,500 of
  ~10,000 IPIs/s. First guess was the A53 (long reads of an unchanged chain
  discarded by keep sweeps). WRONG, see "chain validation" below: the R5
  main loop is the limit.
- ISR cost of `xcp_r5_event()` (DAQ of `timingR5.isr_execution_time_us`):
  14.2 us ISR without DAQ, about +1 us for the first ODT, +0.6-0.8 us per
  further ODT, about 1 us per KB of data. Cost is per ODT (one DAQ message
  each), not per byte. Hence MAX_DTO 1024 (8baa085), not yet measured.

## Bench run 2026-11-17, MAX_DTO 1024 (commit 8baa085 flashed)

- ISR (DAQ of `timingR5`, entries packed into ODTs like CANape): 15.3 us
  timing only, 15.9 / 16.3 / 17.3 us mean at 250 / 500 / 1000 B per cycle,
  all in one ODT, max 20.1 us; about 2 us per KB. The same 1000 B as six
  ODTs: 18.9 us mean while already losing samples.
- `xcp_poll.py --stress`: 1000 B/cycle (320 Mbit/s) clean for 60 s and for
  300 s (12.0 M cycles at 40,000 Hz, `xcp_r5_queue_lost` 0, net wire loss
  0, `xcp_gw_txq_dropped` 0, 0.55 % of the A53 reads torn and recovered via
  `xcp_r5_out_held`). 1200 B (384 Mbit/s), 1500 B and 2000 B: same collapse
  as before (about 280 Mbit/s delivered, A53 handles only ~2,400-2,900
  IPIs/s, 25-30 % of the cycles lost in the R5 queue).
- So the limit at 40 kHz moved from ~160 to between 320 and 384 Mbit/s.
- CANape with MAX_DTO 1024 not tried yet.

## Bench run 2026-11-17, chain validation (commit c271e7a flashed)

- `xcp_gw_ocm_torn` 0 and `xcp_gw_ocm_skipped_writing` 0 in every run
  (before: ~33,000 discarded reads per 30 s at overload). 1000 B/cycle still
  clean (60 s, 0 loss).
- The overload limit did NOT move: 1200 / 1500 / 2000 B/cycle still deliver
  280-290 Mbit/s with large `xcp_r5_queue_lost`, A53 ~2,400 IPIs/s.
- Root cause, measured by polling `xcp_r5_sweep_count` during the run (after
  resetting `xcp_r5_sweep_gap_max_us` with SET_MTA + DOWNLOAD, which also
  proves the write gate on hardware): the R5 manages 9,986 exchanges/s at
  8 B/cycle, 8,785/s at 1000 B (longest gap 250 us), but only 2,224-2,311/s
  at 1200-1500 B (longest gap 826 us). The main-loop exchange moves about
  40 MB/s (~320 Mbit/s of chain bytes) with the ~30 % of the R5 that the
  40 kHz ISR leaves, whatever the chain size. In overload every rewrite
  sweep is followed by one hold sweep (`xcp_r5_tx_held` = `xcp_r5_out_held`),
  because the next sweep starts at once after a long one, before the A53 has
  read. The A53 is not the bottleneck; the discarded reads were a symptom.
- Commands during overload: ~40 SHORT_UPLOADs per 10 s run, 0 timeouts.
- Levers to raise the ceiling at 40 kHz (none implemented): make the R5 copy
  into XCP_OUT cheaper (non-cacheable MPU mapping of XCP_OUT, or DMA), avoid
  the copy (DAQ queue in OCM, read directly by the A53), or free R5 time in
  the ISR (DAQ queue in TCM, lower control rate). Starting the 100 us
  interval at the end of a sweep would only remove the wasted hold sweeps.

## Bench run 2026-11-17 evening, profile build (93f74de flashed, asserts on)

Functional checks (scratchpad script, all against the live board):
- 24 of 24 passed: writes accepted for .bss/.data, refused with
  ERR_WRITE_PROTECTED (and counted) for .text, .rodata, heap, stack, ATCM,
  BTCM, OCM; reads refused with ERR_ACCESS_DENIED outside R5 memory and
  across the end of R5 DDR; ODT entry 241 B and prescaler 2 refused; DAQ
  tables overflow after 765 entries in one 50-ODT list; oversize (300 B)
  and malformed datagrams leave the session intact; 30 x connect / DAQ
  320 Mbit/s / stop / disconnect without any loss counter moving.
- Address 0 itself is not readable (engine null-pointer check), contrary
  to "TCM readable" in the docs. Harmless, docs to be adjusted.
- Rasters: 40000 / 1000 / 100 / 10 / 1 Hz on events 0..4.

R5 time profile (xcp_poll.py --stress, 20 s each, 40 kHz):

| B/cycle | exchanges/s | copy CPU us/KB | flush CPU us/KB | xcp_r5_event avg (max) | ISR / exchanges / rest of main loop |
|---|---|---|---|---|---|
| 8   | 9201 | (tiny) | (tiny) | 1.23 (1.91) us | 61.9 / 3.0 / 35.1 % |
| 250 | 9337 | 2.52 | 1.82 | 1.66 (2.84) us | 63.7 / 5.8 / 30.5 % |
| 500 | 9286 | 3.03 | 1.54 | 2.10 (3.31) us | 65.7 / 10.5 / 23.8 % |
| 750 | 9279 | 3.11 | 1.61 | 2.59 (4.05) us | 67.7 / 15.5 / 16.8 % |

- The copy and flush cost only ~4.6 us of CPU per KB together (the wall
  time is ~3x that because the ISR interrupts them). At 750 B the R5 still
  idles 17 % of the time. So the ~25 us/KB "ceiling" derived earlier from
  exchange rates was wrong: the overload collapse is probably not CPU but
  the exchange scheduling (a long rewrite exchange is followed at once by a
  keep exchange, then the R5 waits for the next 100 us slot). Needs the
  profile at 1000-1500 B to confirm; the run stopped before that.
- The XCP part of the ISR: ~1.2 us + ~1.8 us per KB of measured data (one
  ODT), the rest of ISR_Control ~14.2 us.

A53 HANG during the 900 B run (~16:42, 5 min after boot):
- DAQ data arrived for the full 20 s, then commands got no answer; no ping,
  no ARP, no packets at all from the board; Ethernet link still up. R5
  alive (XCP_OUT cycle_seq rising, DAQ still running, chains given up after
  the 50-exchange hold since nothing acknowledges).
- A53 #0 "Running" in xsct; halted for inspection (then resumed): stuck in
  xTaskResumeAll() (tasks.c 2244-2260, the xPendingReadyList loop) called
  from xQueueSemaphoreTake() of xcp_gw_tx_task (xSemaphoreTake(gTxSignal)),
  ullCriticalNesting 1, GICC_PMR 0x90 (FreeRTOS critical mask) forever,
  tick frozen at 31462, IPI (ID 67) and tick (ID 68) pending, xYieldPending
  1, uxTopReadyPriority 9 although ready list 3 is empty, gTxSignal holds a
  token that is never taken.
- Ruled out: GIC priorities (IPI/GEM 0xA0, tick 0xF0, mask 0x90), FPU
  context (port saves it in the IRQ entry), EL3 stack (60 KB), tx/idle/
  timer task stack overflow (fill pattern intact), neighbouring buffers
  (only kernel/BSP variables around the kernel lists).
- ROOT CAUSE (confirmed the same evening): the FreeRTOS kernel was built
  WITHOUT the portMEMORY_BARRIER patch
  (tcl_scripts/vitis_patch_UltraZohm_freertos_bsp.tcl). In the workspace
  regeneration of 2026-11-17 13:57, `bsp regenerate` failed on a file held
  by another process (libsrc/standalone_v8_0/src/arm/cortexa9/sleep.c), the
  patch step then found no FreeRTOSConfig.h and only printed a warning, and
  Vitis generated the BSP sources later without the patch
  (vitis/logs/generate_workspace_17-11-2026_13-57-45-08.log). The June
  workspace (July bench, 1 h soak) had the patch.
- Without the barrier, GCC -O2 loads pxTCB and its list containers once,
  before the xPendingReadyList loop of xTaskResumeAll(). With two or more
  tasks in that list, the second pass works on the first TCB again and
  decrements the "list count" through a NULL container (x3 = 0, i.e. the
  u64 at address 0, the first vector-table entry), so
  xPendingReadyList.uxNumberOfItems never reaches 0: endless loop inside the
  critical section. Two pending tasks need two ISRs readying tasks while the
  scheduler is suspended, here the GEM (xemacif_input_thread, prio 3) and
  the IPI (xcp_gw_tx, prio 2), hence load dependent.
- Proof on the hung board (xsct, A53 halted briefly and resumed): pc in the
  loop, x3 = 0 and x0 = TCB of xemacif_input_thread in every sample, the
  pending list holds xcp_gw_tx with count 1; the u64 at 0x0 went from
  0x14000630 (`b _boot`) to 0xFFFFFFB2_CDBF6B90 and kept falling by
  ~26 M/s: 3.3e11 passes = 3.5 h = the time since the hang. The workspace
  tasks.o is identical to a rebuild without the barrier; with the barrier
  (or -fno-strict-aliasing) the loop re-reads the list head on every pass.
- The workspace headers were re-patched the same evening with the project's
  own uz_vitis_patch_freertos_bsp; rebuilt and verified on the board the same
  night (next section).
- The one-socket-from-two-tasks use of lwIP (LWIP_NETCONN_FULLDUPLEX = 0),
  suspected first, is not the cause of this hang (still a design point).
- The board stays hung (state preserved); a single-core A53 restart is
  excluded (known mailbox deadlock), so both apps must be programmed again.

## Bench run 2026-11-17 night, kernel with the barrier (A53 rebuilt, R5 93f74de unchanged)

- Build: FreeRTOSConfig.h re-patched with the project's
  uz_vitis_patch_freertos_bsp, FreeRTOS BSP rebuilt with the Vitis makefiles
  (the IDE held the workspace, so no xsct) and copied into the platform
  export, FreeRTOS app relinked; the Baremetal app was up to date. In the new
  FreeRTOS.elf, xTaskResumeAll/vTaskSuspendAll equal the barrier build, and
  uz_vitis_verify_freertos_bsp (hardening branch on develop) passes.
  Programmed with tcl_scripts/vitis_run_freertos_baremetal_fpga.tcl, the
  script that Run_UltraZohm.launch executes; after the soaks the
  xTaskResumeAll code in A53 memory (JTAG) still matched the new ELF.
- Functional checks: 24 of 24 passed.
- Stress sweep (xcp_poll.py --stress, 20 s each, 40 kHz), no hang at any load:

| B/cycle | payload | lost | exchanges/s | chains kept | KB per rewrite | R5 idle |
|---|---|---|---|---|---|---|
| 250  | 82 Mbit/s  | 0 | 10000 | 0 %  | 1.0  | 31 % |
| 500  | 160 Mbit/s | 0 | 10000 | 0 %  | 2.0  | 24 % |
| 750  | 239 Mbit/s | 0 | 10000 | 0 %  | 3.0  | 17 % |
| 900  | 286 Mbit/s | 0 | 10000 | ~0 % | 3.6  | 15 % |
| 1000 | 318 Mbit/s | 0 | 7178  | 46 % | 10.2 | 12 % |
| 1100 | 273 Mbit/s | R5 queue +178k | 2224 | 50 % | 30.7 | 5 % |
| 1200 | 273 Mbit/s | R5 queue +229k | 2199 | 50 % | 31.0 | 5 % |
| 1500 | 283 Mbit/s | R5 queue +570k, 12 frames after sendto | 2300 | 50 % | 30.8 | 5 % |
| 2000 | 282 Mbit/s | R5 queue +641k | 2280 | 50 % | 30.9 | 5 % |

- The R5 is not short of CPU (12 % idle at 1000 B). From 1000 B/cycle on,
  an exchange takes most of the 100 us slot (85 us on average), and the
  A53's acknowledge often arrives only after the next slot has started
  (kept chains). Each kept chain makes the next one bigger, until from
  1100 B on every rewrite carries a full XCP_OUT (~31 KB, ~390 us per
  exchange instead of 52 us at 900 B). About 1100 such chains per second
  (~35 MB/s) then get through, less than the 318 Mbit/s reached at 1000 B,
  and the R5 DAQ queue overflows. Whether the A53 or the slot grid limits
  is still open (no A53-side timing yet).
- Exchanges at <= 900 B: exactly 10000/s (evening, same R5 build: ~9300/s,
  cause unknown).
- Command round trip (cmd_latency.py, 2000 commands each): median 374 / 338
  / 374 / 816 us at 0 / 500 / 900 / 1000 B/cycle, no timeouts.
- Soak 30 min at 900 B/cycle with back-to-back commands (scratchpad
  soak_cmd_daq.py, the trigger of the hang): 4,874,535 commands (~2700/s),
  median 312 us, p99 ~700 us, max 60 ms; DAQ ~37300 datagrams/s steady, R5
  queue lost +0, 40 kHz throughout. 4 commands got no answer (1 in 1.2 M):
  xcp_gw_in_batches_sent, xcp_r5_in_generations and xcp_r5_cto_sent all grew
  by exactly the same 4,874,583, so single UDP datagrams were lost between
  PC and A53 (either direction), not inside the gateway.
- Overload soak 10 min at 1100 B/cycle with back-to-back commands: no hang;
  327,621 commands, 1 without an answer, DAQ ~30300 datagrams/s, R5 queue
  lost +5.5 M (overload). Command round trip median 1744 us (5x the 900 B
  value): commands are executed only inside the DAQ exchange, and in
  overload one exchange takes ~390 us and every second one is a keep.

## Bench runs 2026-11-17/18 night: A53 profile, transport redesign

All on the board, 40 kHz, R5 and A53 rebuilt with the Vitis makefiles and
programmed with the Run_UltraZohm script. Details and the bottleneck
analysis: IMPROVEMENTS.md 2.4 and 2.5.

- A53 time profile (`d17bdeea`): the A53 idles 38-42 % at 900-1000 B/cycle
  (40k datagrams/s, ~12 us of A53 time per datagram) and 57 % in the
  1100 B overload. It is not the limit.
- Transport redesign (`97ac9f86`): commands decoupled from DAQ, DAQ
  exchanges driven by the A53's acknowledge, 1 ms heartbeat, 128 KB queue.
  24/24 functional checks; 8 B/cycle 960 instead of 9800 IPIs and datagrams
  per second; 1000 B/cycle clean without kept chains (acknowledge ~48 us
  after the IPI); command round trip 238 / 308 / 558 / 590 us at 0 / 500 /
  900 / 1000 B/cycle, 1130 us at 1100 B/cycle (overload). At 500-900
  B/cycle that is slower than before the redesign (374 us at 900 B/cycle);
  fixed the next day, see the next section.
- Soaks with back-to-back commands: 900 B/cycle 10 min, 942,781 commands,
  0 timeouts, R5 queue lost +0. 1000 B/cycle 10 min: the R5 fell behind
  within the first minute and stayed there (queue lost +3.57 M, ~15 %,
  copy ~7.3 us/KB) - the same build ran 30 s clean before. Bistable near the
  limit, see IMPROVEMENTS.md 2.4.
- Found and fixed on the way: with commands offered at once, adopting a
  stale mailbox response at the next IPI swallowed the R5's quick answer to
  the first command of each new session (1 s master timeout); the adoption
  is now synchronous in the rx task. Cutting a DAQ copy short for a command
  lost 23 % of the DAQ data at 1000 B/cycle and was taken out again.
- Tried and reverted: prefetch in the R5 copy, head drop of a stuck
  backlog, at most 10 segments per DAQ exchange - none made the uncached
  copy cheaper (IMPROVEMENTS.md 2.4).
- "ctr gaps" at 500 B/cycle in 4 of 24 runs (71, 48, 34, 2 frames), read
  at the time as reordering in the PC, not loss: the stress tool counted
  them as "arrived late" (net lost 0) and passed. WRONG, see 2026-11-23:
  the board sent some datagrams with the contents of a later one (transmit
  buffer reused under the DMA), and the tool offset the duplicates against
  the gaps. The GEM's frames_txed counter (0xFF0E0108, clear-on-read, read
  over JTAG without halting) against the received count of the PC's
  adapter (a Realtek USB GbE): equal frame for frame in 15 of 16 runs, one
  frame short in one run (1 in ~4.1 M lost between the board and the
  adapter). So every frame was sent, some with the wrong contents. The new
  transport sends ~10 datagrams per burst, which queues more frames in the
  GEM and makes the defect show more often.
- Engine asserts A/B (XCP_R5_ENGINE_ASSERTS 0 vs 1, same build otherwise):
  xcp_r5_event() 1.21 / 1.99 / 2.85 us vs 1.23 / 2.20 / 3.06 us at
  8 / 500 / 1000 B/cycle, ~0.2 us per control cycle with a DAQ list
  running (~1 % of the 25 us period; R5 reserve 11.3 instead of 10.0 % at
  1000 B). Left on, the Debug default.

## Bench run 2026-11-18: command latency under DAQ load

Five builds on the board (DAQ trigger 8 / 4 / 2 segments, A53 tx task at
priority 2 / 1 / yielding after every datagram), each with `cmd_latency.py`
at 0 / 500 / 900 / 1000 B/cycle, 20 s stress runs at 500 / 900 / 1000 B and
a 2 min soak of back-to-back commands at 900 B. Wireshark (dumpcap) on the
PC's adapter. Analysis and table: IMPROVEMENTS.md 2.6.

- Cause of the slow commands under load: on the A53 a burst of DAQ
  datagrams held incoming commands in lwIP's mailbox (tx task, tcpip thread
  and rx task at equal priority, sendto never blocks); on the R5 a command
  waited for a 184 us DAQ copy.
- Chosen: tx task yields after every datagram, DAQ trigger 4 segments.
  900 B/cycle: back to back 252 instead of 583 us median, 3387 instead of
  1560 commands/s; single commands 271 instead of 544 us. 6800 instead of
  3050 IPIs/s, A53 idle 37 instead of 42 %.
- Final build: 24/24 functional checks; 10 min back to back at 900 B/cycle
  (2.03 M commands) and at 1000 B/cycle (1.96 M commands): 0 timeouts,
  worst 1.9 / 2.1 ms, R5 queue lost +0. 1000 B/cycle no longer tips into
  the slow copy within a minute. 1100 / 1200 B/cycle are still overload.
- Rare lost responses (3 of 8000 in one `cmd_latency.py` run, 0 of 4 M in
  the soaks), not reproduced in a captured run. Explained 2026-11-23: most
  likely responses in datagrams that went out with other contents.

## Bench run 2026-11-18 afternoon: pacing on the control ISR count (`eda40099` flashed)

Three builds, each flashed and then tested with the same set as above
(`cmd_latency.py`, 20 s stress at 500 / 900 / 1000 B/cycle, 2 min soak):
- the previous build as a control;
- one look at XCP_IN per control period;
- the chosen pacing: a look on every main-loop pass, at most one exchange
  per control period.

Analysis and table: IMPROVEMENTS.md 2.7.

- Chosen build: 24/24 functional checks, DAQ unchanged, command round trip
  within the bench noise of the old pacing. The one-look variant was 5-15 us
  slower at 500-900 B/cycle.
- The old pacing never looked every 5 us at 40 kHz: the main loop only runs
  in the ~8 us between two control ISRs.
- The afternoon bench showed, on every build including the control, A53
  acknowledges of ~300 us in 13 of 20 measurements, 0-6 lost responses per
  soak and tips into overload at 1000 B/cycle in some runs. Another agent
  session was using the board at the time; see the re-test of 2026-11-19.
  The lost responses were most likely the transmit-buffer defect found on
  2026-11-23.

## Bench re-test 2026-11-19: pacing builds on a quiet bench (`eda40099`)

The three builds of the day before again, with nothing else on the board,
each freshly flashed, in an interleaved order. Each run: functional checks,
`cmd_latency.py`, 20 s stress at 500 / 900 / 1000 B/cycle, a 2 min soak and
40 short DAQ runs at 1000 B/cycle. Then 10 min soaks of back-to-back
commands at 900 B/cycle (old, chosen, one-look, chosen, old) and 20 s
stress runs at 8 / 500 B/cycle. The test tools take symbol addresses from
the workspace ELF, so each build's ELF was put there for its runs.
Analysis and tables: IMPROVEMENTS.md 2.7.

- Single commands: the chosen pacing is as fast as the old one under DAQ
  load and a few microseconds faster idle. DAQ throughput is the same on
  all builds.
- Open, costs of the chosen pacing: the control ISR is 0.2-0.5 us longer
  at 500 B/cycle in 6 of 8 runs, and in all 3 of its 10 min soaks it fell
  into a slower state (control ISR ~0.6 us longer), once tipping into the
  slow copy (1.9 M records lost). The old pacing and the one-look variant
  did neither.
- The ~300 us A53 acknowledges are older than the change and remain, rarely
  (4 of 32 measurements).

## Bench run 2026-11-24: control-ISR jitter (`6dd56602d` flashed)

40 kHz, `tools/xcp_test/isr_jitter.py`, 10 s per run, the load of the
CANape configuration in use: 217 B/cycle on `DAQ_R5` and 23 diagnostic
counters (92 B in 9 pieces) on `daq_1ms`. Sections, PMU counts and the
main-loop phase come from `UZ_ISR_DIAG 1` (`fe3e2fdd1`). Analysis:
IMPROVEMENTS.md 2.9.

- Execution time p50 15.99 us, p99 18.2 us without the diagnostics; with
  them 0.7-0.9 us more. The PWM section alone takes 9.8 us.
- The spike once per ms (+2.2 us) is the `daq_1ms` event. With an empty
  `daq_1ms` list +0.3 us, with 92 B in one piece +1.3 us.
- The smaller bumps (2 cycles later and around the middle of the ms) are
  ISRs that interrupt the main loop's DAQ copy: 19-26 % of those are slow,
  < 1 % otherwise, with about twice the D-cache misses and +340 LSU stall
  cycles. A DAQ exchange starts at 4 segments (~5.6 KB), here every 20-24
  cycles.
- Period jitter: `Xil_DCacheFlushRange` masked interrupts while the main
  loop flushed the DAQ chain (55 % of the ISRs hitting the flush were late,
  up to 2 us). Fixed by `6dd56602d`: start delay p99 0.88 -> 0.29 us, max
  1.71 -> 1.06 us.
- Loads: 48 B/cycle gives exec p99 16.8 us and start delay p99 0.18 us;
  648 B/cycle gives exec p99 20.0 us.

## Bench run 2026-11-23: repeated and lost datagrams (`8fe168bf3` flashed)

CANape session at 40 kHz, the first build with the CONNECT print and
`lifecheck` (`837bb0178`, `212dff767`). Analysis: IMPROVEMENTS.md 2.8.

- Symptom: "Ungültiger Zähler" in bursts, then a response timeout that
  stopped the measurement, and 46,420 backward timestamps.
- Cause: the A53 reused its transmit buffer while the GEM DMA still read it
  (lwIP sends zero-copy). Datagrams queued in the GEM, for example behind a
  pause frame from the PC's USB adapter, went out with the contents of a
  later one. Present since CP7 (2026-07-10).
- Fix: one transmit buffer per TX descriptor, plus one (513, 718 KB).
- Verified: 10 min capture with 1.72 M datagrams, nothing repeated or lost,
  while the GEM received 166 pause frames; gateway loss counters 0; CANape
  1.5 h without a warning (the GEM received 249 more pause frames in the
  rest of that soak).
- `xcp_poll.py --stress` with the new counter check: 500 B/cycle for 20 s
  (800,012 frames) and 900 B/cycle for 60 s (2,400,035 frames, 289 Mbit/s)
  passed, nothing missing, duplicated or late, all loss counters 0. Capture
  of the 900 B run: 2,400,121 board datagrams, the same as the GEM's
  frames_txed, consecutive IP IDs, no repeats. Only 2 pause frames in that
  run, so the soak above is the test of the fix under pause frames.
- DAQ timestamps (on hardware since 2026-11-23: `xcp_poll.py --stress`
  reads a tick of 1e-08 s; CANape after a restart, see below). A CANape recording of
  `lifecheck` on `DAQ_R5` (190 s, 7.6 M samples, none missing) had steps of
  23-27 us instead of 25 us. The control period itself is exact: the
  board's timestamps add up to 25 us per sample. They were the ISR start
  truncated to whole microseconds, so a few ns of interrupt latency near a
  microsecond boundary showed as +1 us (5.55 % of the samples, a share that
  changes with every boot), +2 us for 0.05 %. Now every sample of a cycle
  carries the ISR start in 10 ns ticks of the AXI timer (`XcpEventAt`), and
  `GET_DAQ_CLOCK` reads the timer live instead of the last ISR start.
  CANape still converts to PC time (-17.35 ppm in that recording, wandering
  by up to 135 us around the line).
  A CANape that had loaded the A2L before the change kept 1 us ticks:
  receive buffer overflows from 23 s on, then a command timeout. A restart
  of CANape fixed it (2026-11-24).
- Withdrawn: "reordering in the PC" (2026-11-17/18 and July) and the PC as
  the source of the rare lost responses. `xcp_poll.py` hid the defect by
  offsetting duplicates against gaps; it now checks every counter value
  (`a285f569d`).

## Changes after the July hardware run (2026-11-16/17)

Syntax-checked with the Vitis toolchains; the 2026-11-16 part ran in the
bench run above. Rebuild and flash both applications, then rerun TEST_PLAN
tests 1 to 4.

- engine upgraded to upstream XCPlite V2.3.4, review fix series
- A53-hosted XCPlite server removed; JavaScope and Option Z remain, selected
  by one define in `vitis/software/shared/uz_logging_path.h` (mismatch warning
  on the A53 console)
- OCM layout changed: consumption handshake on the XCP_OUT chain (DAQ
  survives a late IPI read), XCP_OUT now 32 KB at `0xFFFF4000`, XCP_IN header
  128 bytes, gateway counters mirrored into the XCP_IN header
- gateway closes the session when the master is unreachable
- write gate for calibration (data sections only), `XCP_R5_READ_ONLY`
- A2L: structures for `Global_Data`, ODT entry size 240, T1 5000 ms
- 2026-11-17, bench-tested (stress tests only, see above): MAX_DTO 1024
  (was 248), OCM chain records up to 1400 B (`OCM_XCP_RECORD_MAX`, 16-bit
  lengths), gateway DAQ queue 65536 x 1.4 KB; `xcp_poll.py --stress` packs
  ODTs up to MAX_DTO
- 2026-11-17, bench-tested (stress tests): the DAQ chain is validated by
  its own `chain_seq` (0 while rewritten, published after the chain bytes)
  instead of the seqlock, so a long A53 read of a kept chain is no longer
  thrown away (ocm_xcp_fifo.c mechanism 5). Discarded reads went to 0; the
  overload limit did not move (R5-bound, see above). Counter meanings:
  `xcp_gw_ocm_skipped_writing` = header copy unusable, `xcp_gw_ocm_torn` =
  chain really rewritten mid-read
- 2026-11-17, on hardware since that evening (profile build 93f74de): R5
  time profile `xcp_r5_prof` (PMU cycle
  counter: exchange phases refresh/commands/copy/flush with the ISR time
  inside them, the XCP part of the ISR, the R5 time split); printed by
  `xcp_poll.py --stress`. Switch `XCP_R5_PROFILE` (xcp_r5.h, default 1)
- 2026-11-17, measured 2026-11-17/18 (asserts A/B above):
  `XCP_R5_ENGINE_ASSERTS` (xcplib_r5_cfg.h,
  default 1 = upstream asserts active in the Debug build) to measure and
  optionally drop the engine asserts in the ISR path

## HARDWARE VALIDATED (2026-07-10/11)

First hardware bring-up succeeded and the endurance soak is passed:
**1 hour @ 325.7 Mbit/s** (4000 B/cycle, 10 kHz, 622 million TL frames,
149 GB) with the session alive and responsive throughout — zero R5-side
drops over 36.6 M control cycles, command/response handshake perfect
(65/65 generations, 0 CTO drops), net wire loss 0.00055 %, attributed at the
time to the lab PC's NIC receive path; most likely the transmit-buffer
defect found on 2026-11-23 (see TEST_PLAN "Interpreting the counter check").
That is 2x the sibling hedrive rig's reference rate, which historically
died randomly within 5 min–2 h — the CP7 exchange protocol holds.

A53 gateway counters after the soak (JTAG) — the CP7/CP9 mechanisms at work:
`sendto_drop 0` / `txq_dropped 0` (nothing ECU-side ever lost),
`sendto_err 17` (transient lwIP stumbles across 146 M datagrams, every one
recovered by the CP9 bounded retry), `ocm_torn 10` + `ocm_skipped 10`
(seqlock caught 20 R5/A53 write-read collisions — each would have been
corrupt wire data pre-CP7), `ocm_cycles_missed 943` (0.0026 % of cycles:
IPI latency > 100 µs; pure DAQ gaps at that time, closed by the consumption
handshake of 2026-11-16 — pre-CP7 any such cycle carrying
a command response killed the session, the hedrive T8 random-death cause).

R5 ISR budget measured (IMPROVEMENTS §1.1): with the sweep in the ISR,
~10 µs engine base + ~10 µs per KB of DAQ payload per cycle — too much for
the 100 kHz ISR target, so CP11 moved the exchange sweep to the main loop
(`xcp_r5_background()`, paced at 100 µs; only the XcpEvent sampling copy
stays in the ISR). Re-measure `isr_execution_time_us` after rebuild:
expected near the non-XCP baseline at idle, ~+5 µs/KB while streaming.
**Transport validated for use (1 h soak).** Open since then: the ISR-cost
re-measurement after the CP11 split, and a hardware run of the 2026-11-16
changes (see the top of this file).

## DAQ rasters (CP12, 2026-08-03)

The slave offers the hedrive set of measurement rasters, all served from
`ISR_Control` (`xcp_r5_event()`): event channel 0 `DAQ_R5` at the control-ISR
rate (now *declared* at its real period instead of a hardcoded 1 ms) plus the
derived slices 1 `daq_1ms`, 2 `daq_10ms`, 3 `daq_100ms`, 4 `daq_1s`. Dividers
come from `UZ_PWM_FREQUENCY` and the trigger factor, so they follow a PWM
frequency change (40 kHz on the test bench → 40 control cycles per ms; the
repository default of 10 kHz → 10); the counters are
staggered so no two slices fire in the same cycle. Channel numbers are the
creation order and are mirrored in `CANape/UZ_XCP/uz.A2L`; `xcp_r5_init()`
refuses to run (`xcp_r5_init_result = -4`) if the numbering ever shifts.
Test without CANape: `xcp_poll.py --daq --daq-event 1..4`.

## Code-complete & compile-verified (2026-06-17)

The full Option Z stack is written and compiles/links for both toolchains.
What remains is Vitis assembly + on-hardware bring-up (see "Integration").

| Milestone | State |
|-----------|-------|
| Z1 engine on armr5 | ✅ engine (`xcplite/queue32/util/xcpappl`) compiles unchanged for armr5 + `_BAREMETAL` platform branch — upstream **V2.3.4** since 2026-11-16 (was V2.1.0; see IMPROVEMENTS §4b; on hardware since 2026-11-17) |
| Z2 R5 transport | ✅ `xcptl_ocm.c` (engine TL + `xcp_r5_init/event/background/poll`) + `ocm_xcp_fifo.c` — R5 stack links to **only `uz_SystemTime`** (~36 KB) |
| Z3 A53 gateway | ✅ `xcp_gateway_a53.c` (UDP ⇄ OCM, IPI-ISR + 2 tasks) — compiles against the A53 BSP, no unexpected unresolved syms |
| Z1b Vitis wiring | ✅ integrated in-tree and brought up on hardware (2026-07-10), see "Integration" below |
| Z4 arbitrary A2L | ✅ `gen_a2l.py`, `dwarf_structs.py`, `xcp_poll.py --watch/--daq`; CANape project in `CANape/UZ_XCP` |

Verified with `armr5-none-eabi-gcc` / `aarch64-none-elf-gcc` 11.2.0.

## Files (in-tree — these are what the Vitis projects link and build)

> Out of date: this section and the next three (data path, integration,
> standalone verify) describe the code before the OCM rings (2026-11-26) and
> the refactor (2026-11-27/28). See "Names and files since the refactor" at
> the top and the file table in `docs/source/guide/XCP/XCP_architecture.rst`.

> The `option_z/{shared,r5_engine,a53_gateway}` reference copies were removed
> on 2026-07-04 — they were unbuilt duplicates that had to be hand-synced. The
> single source of truth is `vitis/software/` (only docs remain in `option_z/`).

```
vitis/software/Baremetal/src/sw/xcp_engine/ocm_xcp_fifo.{c,h}
                            OCM FIFO, one impl for both cores (ARMR5 selects
                            side); second compile-copy for the A53 lives in
                            FreeRTOS/sw/xcp_gateway/ (keep byte-identical!).
                            Adapted from the hardware-proven hedrive
                            RPU_APU_exchange (sweep model + CTO reserve + bounds).
vitis/software/Baremetal/src/sw/xcp_engine/platform_baremetal.c
                            R5 platform backend (mutex = IRQ critical section,
                            clock = uz_SystemTime).
vitis/software/Baremetal/src/sw/xcp_engine/xcptl_ocm.c
                            R5 XCP transport + driving API (XcpTl* + xcp_r5_init/
                            event/background/poll/tx_pump), memory access check
                            and write gate. Replaces xcpethtl.c on the R5.
vitis/software/Baremetal/src/sw/xcp_engine/xcplib_r5_cfg.h
                            R5 config: no sockets, queue32, OPTION_CAL_SEGMENTS off
                            (direct addressing), 1 us clock, segment 252 / DTO 248
                            (OCM record cap), ODT entry 240, no DAQ prescaler,
                            no A2L gen/persistence.
vitis/software/FreeRTOS/sw/xcp_gateway/xcp_gateway_a53.c
                            A53 UDP<->OCM gateway: xcp_gateway_a53_init() +
                            xcp_gateway_a53_on_ipi() + rx/tx tasks.
```

## Data path

```
CANape --UDP:5556--> rx_task --rxq--> APU_IPI_ISR --> XCP_IN  --> R5 XcpCommand
R5 XcpEvent/CRM ----> XCP_OUT --> APU_IPI_ISR --txq--> tx_task --UDP--> CANape
```
The R5 triggers the IPI once per exchange sweep: since CP11 from the main loop
(`xcp_r5_background()`, every 100 µs), before that once per control cycle from
the ISR. The A53 IPI ISR touches only OCM + FreeRTOS queues (sockets live in
the tasks — hedrive F1). Frame = `[dlc:u16][ctr:u16][packet]` (= the XCP-on-UDP datagram payload).

Since CP7 (2026-07-09) the exchange carries the full hedrive T8 protocol:
XCP_OUT is seqlock-guarded (torn reads discarded on the A53), command
responses ride an acknowledged CTO mailbox (never lost to a cycle rewrite),
commands ride a generation handshake on XCP_IN (rewritten every IPI until the
R5 acks execution), the A53 owns the wire CTR (stamped at transmission time),
CTO frames take a dedicated queue past the deep (262144-record ≈ 68 MB,
hedrive stall-bridging sizing) DAQ backlog, and the tx task batches records
into ~1400-byte datagrams (one `sendto` for many frames). See
`option_z/TEST_PLAN.md` (CP7 blockquote) for the counter set. Since
2026-11-16 the DAQ chain is acknowledged as well (consumption handshake,
IMPROVEMENTS §2.1), so a late IPI read no longer loses measurement data.

## Integration — DONE (2026-06-17, hardened 2026-07-04)

All of the following is integrated in-tree and builds green; see
`option_z/TEST_PLAN.md` for the bring-up sequence and the 2026-07-04 hardening:

**R5 (Baremetal):** engine + glue live in `Baremetal/src/sw/xcp_engine/`
(gated by `XCP_ENGINE_R5_ENABLE` in `Baremetal/src/defines.h`, derived from
`UZ_LOGGING_PATH` in `shared/uz_logging_path.h`):
`xcp_r5_init("UltraZohm_XCP","1.0")` in `main.c` (init_interrupts state);
`xcp_r5_event()` in `ISR_Control` (`Baremetal/src/sw/isr.c`);
`xcp_r5_background()` + `XIpiPsu_TriggerIpi(...)` in the main loop of `main.c`
(infinite_loop state, since CP11). `platform.h` auto-selects `_BAREMETAL` on ARMR5.

**A53 (FreeRTOS):** gateway lives in `FreeRTOS/sw/xcp_gateway/` (gated by
`LOGGING_PATH_XCP_R5_GATEWAY` in `FreeRTOS/defines.h`, derived from the same
`UZ_LOGGING_PATH`, XOR with JAVASCOPE): `xcp_gateway_a53_init(...)` from
`main.c` after the IP is up;
`xcp_gateway_a53_on_ipi(&woken)` in `APU_IPI_ISR` (`FreeRTOS/sw/isr.c`).

**Z4 — arbitrary A2L/measurement:** `tools/xcp_test/gen_a2l.py --symbols` emits
MEASUREMENTs from R5 `Baremetal.elf` symbols; `xcp_poll.py --watch/--daq` reads/
streams any R5 variable, no curated struct.

## Standalone verify (no hardware)

```bash
# R5 side (in vitis/software/Baremetal/src/sw/xcp_engine/)
ARMR5="armr5-none-eabi-gcc -mcpu=cortex-r5 -mfloat-abi=hard -mfpu=vfpv3-d16 -DARMR5 -O2 -c -I<shared> -I<R5 BSP>"
$ARMR5 xcplite.c queue32.c util.c xcpappl.c platform_baremetal.c xcptl_ocm.c ocm_xcp_fifo.c
armr5-none-eabi-nm *.o | awk '$1=="U"{print $2}' | sort -u   # only uz_SystemTime + libc

# A53 gateway (in vitis/software/FreeRTOS/sw/xcp_gateway/)
aarch64-none-elf-gcc -O2 -c -I<A53 BSP> xcp_gateway_a53.c ocm_xcp_fifo.c
```
