# Option Z — test plan (XCPlite engine on the R5)

Option Z ran on hardware on 2026-07-10/11 (bring-up and a 1 h soak at
325 Mbit/s, see `STATUS.md`). The changes of 2026-11-16 (engine V2.3.4, OCM
layout v3 with the consumption handshake, master supervision, write gate) have
run on hardware since 2026-11-17 (bench runs in `STATUS.md`). After a change
to the exchange, repeat tests 1 to 4 with both apps flashed. Test incrementally:
each step isolates one layer so a failure points at a specific place. If you get
stuck, the **fallback** (bottom) returns you to JavaScope.

> **2026-11-28: new names.** The refactor of 2026-11-27/28 renamed files,
> functions, switches and measurement variables (map in `STATUS.md`, "Names
> and files since the refactor"); the steps below still use the old names.
> The current step-by-step procedure is `docs/source/guide/XCP/XCP_testing.rst`.
> Added since: Test 3d, Test 3e and "Measuring the ISR cost of a change".

> **2026-07-04 hardening pass (pre-hardware audit).** A code audit of the whole
> untested path found and fixed 8 defects before this test plan was ever run:
> (1) A53 boot crash — IPI ISR ran up to ~7.5 s before the gateway queues
> existed (`gGwReady` guard added); (2) size-chain corruption — MAX_DTO 1024 /
> segment 7968 vs the 255-byte FIFO record cap (R5 now MTU 284 → segment 252,
> CTO/DTO 248/248, matching `gen_a2l.py`); (3) DAQ data never left the queue —
> `queuePop(flush=false)` never returns a lone open segment (now `flush=true`
> per cycle); (4) duplicate command execution on a delayed IPI (R5 now zeroes
> the XCP_IN chain head after consuming it); (5) **R5 data abort from the
> network** — no memory access check; any bad address in SHORT_UPLOAD/DOWNLOAD/
> DAQ killed the control core (allow-list added: ATCM/BTCM/DDR/OCM only, else
> ERR_ACCESS_DENIED); (6) CTO reserve 256 < max CRM record 260 and XCP_IN too
> small (now reserve 512, XCP_IN 1024); (7) IPI status cleared *after* handling
> → lost cycles (now cleared first); (8) failed init crashed the ISR instead of
> disabling XCP (`gQueue` guards + `xcp_r5_init_result` latch).
> New diagnostics: `xcp_r5_init_result`, `xcp_r5_cycle_count`,
> `xcp_r5_tx_oversize_drop` (all readable via JTAG or `--watch`).
> Remaining gaps and the improvement backlog: see `option_z/IMPROVEMENTS.md`.

> **2026-07-09 CP7: hedrive hardware lessons ported.** The sibling project
> `uz_sw_xcp_hedrive_andi` spent weeks of hardware debugging on the SAME
> OCM-exchange architecture (`XCP_BOTTLENECK_ANALYSIS.md`, esp. T8 + pcap
> addendum); its fixes are now ported: (1) **seqlock on XCP_OUT** — the A53
> stages records in the IPI ISR and commits only if the R5 didn't rewrite the
> window mid-read (torn frames never reach the network); (2) **CTO mailbox
> with acknowledge** — command responses persist across cycle rewrites until
> the A53 acks (a lost response = master timeout = dead session, the T8
> failure); (3) **XCP_IN generation handshake** — the A53 rewrites the current
> command batch every IPI until the R5 acks execution (a lost command was the
> T8-pcap-proven session killer; replaces the old consume-zeroing race);
> (4) **A53 owns the transport CTR**, stamped at transmission time (hedrive
> T3 — producer-side counters show gaps/reordering to CANape); (5) **dedicated
> CTO queue** — responses jump the DAQ backlog and are never tail-dropped
> (T1); (6) **UDP TX batching** — up to ~1400 B of TL frames per `sendto`
> (B1); (7) **deep DAQ queue** (64 → 262144 records ≈ 68 MB, tail-drop, no
> purge — B5 final form, hedrive's multi-second-stall sizing).
> **OCM layout changed: rebuild and reflash BOTH ELFs together.**

## Configuration (what's active)

| Flag | File | Value | Meaning |
|------|------|-------|---------|
| `UZ_LOGGING_PATH` | `shared/uz_logging_path.h` | **`UZ_LOGGING_PATH_XCP`** | the one switch for both cores |
| `XCP_ENGINE_R5_ENABLE` | `Baremetal/src/defines.h` | derived: 1 | R5 runs the XCPlite engine |
| `LOGGING_PATH_XCP_R5_GATEWAY` | `FreeRTOS/defines.h` | derived: 1 | A53 runs the UDP⇄OCM gateway |
| `LOGGING_PATH_JAVASCOPE` | `FreeRTOS/defines.h` | derived: 0 | (off) |

Data path: `CANape/xcp_poll ⇄ UDP:5556 ⇄ A53 rx/tx tasks ⇄ queues ⇄ APU_IPI_ISR
⇄ OCM FIFO ⇄ R5 XcpCommand/XcpEvent` (engine, identity addressing). OCM regions:
`XCP_IN 0xFFFFC000` (A53→R5, 1 KB), `XCP_OUT 0xFFFF4000` (R5→A53, 32 KB).

## Build & flash

1. Build **both** apps (Vitis IDE rebuilds the makefiles and auto-compiles the
   new `xcp_engine/` and `xcp_gateway/` folders; the Baremetal app already
   passes `-DARMR5`). Do not reuse ELF files of an older build: the OCM
   layout changed on 2026-11-16, and an old image on one core cannot talk to
   a new one on the other.
2. Flash **both** `Baremetal.elf` (R5) and `FreeRTOS.elf` (A53).

## Test 1 — both cores boot (serial console, 115200)

Expect the R5 banner (`Welcome to the UltraZohm`, `RPU: Build Date…`) and the
A53 line:
```
APU: XCPlite slave (UDP) at 192.168.1.233:5556
```
- ✅ both appear → cores up, `xcp_r5_init` didn't assert, gateway init ran.
- ❌ no A53 line / hang → A53 gateway init failed (socket/bind) or a mode flag is
  wrong. ❌ R5 silent → `xcp_r5_init` (queueInit malloc, XcpInit) faulted; check
  the R5 heap size in the linker script.

> Note: the R5 engine runs with debug prints **off** (no XCP chatter on R5
> serial) — that's intentional (no stdout retarget in the control ISR).

## Test 2 — connectivity (no CANape)

```
python tools/xcp_test/xcp_poll.py --ip 192.168.1.233
```
The default is **connect-only**: CONNECT, print `MAX_CTO=248 MAX_DTO=248`,
exit.

- ✅ `CONNECTED` → the whole path works: UDP → gateway → OCM → R5 engine →
  CONNECT response → OCM → gateway → UDP. This is the big one.
- ❌ `no XCP response` (timeout) → the command isn't completing the round trip.
  See **Debugging** below.

## Test 3 — arbitrary R5 measurement (the Option Z payoff)

Read any R5 variable **by name** from the R5 ELF (no curated struct):
```
python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 ^
  --watch xcp_r5_cycle_count:u32 --watch xcp_r5_init_result:i32
```
(`--elf` defaults to the workspace `Baremetal.elf`, the R5 image.)
`xcp_r5_cycle_count` increments every control
cycle — if it climbs, the R5 engine is alive; `xcp_r5_init_result` must be 0.
Pick further variables that move, e.g. a `Global_Data.av.*` address
(get it from `armr5-none-eabi-nm Baremetal.elf`) once currents flow.

- ✅ values read back and update → arbitrary addressing through the full stack
  works. **Option Z is proven.**
- ❌ `CONNECTED` but reads time out → SHORT_UPLOAD path issue (address handling
  on the R5, or DTO/CRM framing). See Debugging.
- ❌ `ERR_ACCESS_DENIED` (0x24) → the address is outside the R5 allow-list
  (ATCM/BTCM/DDR/OCM, `xcp_r5_check_memory` in `xcptl_ocm.c`; checked at
  SET_MTA, per DAQ entry at DAQ start, and on every UPLOAD/DOWNLOAD/
  BUILD_CHECKSUM access with its size) — by design.
- ❌ A complete struct cannot be added to a window / CANape creates a one-byte
  object for it → the A2L needs `TYPEDEF_STRUCTURE` + `INSTANCE` blocks for
  that type (CANape's own ELF import gives up on the UltraZohm unions and
  pointer members). `uz.A2L` carries them for `Global_Data` and its members;
  for other structs generate with
  `python tools/xcp_test/dwarf_structs.py --elf <Baremetal.elf> <symbol.path>`
  and paste the blocks into the A2L (IMPROVEMENTS §4c). Also check that
  `MAX_ODT_ENTRY_SIZE_DAQ` is 0xF0 (240) — 248 never fits an ODT.

## Test 3b — DAQ smoke test (streams like CANape, without CANape)

```
python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --daq
```
Sets up a real dynamic DAQ list (1 list / 1 ODT / 1 entry, timestamped, event 0
= `DAQ_R5`) on `xcp_r5_cycle_count` and streams it for 3 s.

- ✅ `DAQ OK: N samples … (~F Hz)` with F ≈ the control frequency → the entire
  DAQ path (XcpEvent → queue → OCM → gateway → UDP) is proven; CANape will work.
- Add `--daq-event 1|2|3|4` to run the same test on the derived rasters
  `daq_1ms` / `daq_10ms` / `daq_100ms` / `daq_1s` (CP12). Expected F: 1000,
  100, 10 and 1 Hz — the fastest check that the ISR dividers are right.
- ❌ commands OK but `no DTOs received` → DAQ transmit path: check
  `ocm_xcp_w_dropped` / `xcp_r5_tx_oversize_drop` on the R5 and `gMasterValid`
  on the A53 (JTAG).

## Test 3c — throughput stress (the CP7 payoff; hedrive reference 160 Mbit/s)

```
python tools/xcp_test/xcp_poll.py --ip 192.168.1.233 --stress --daq-seconds 30
```
Builds one wide DAQ list (default 2000 B/cycle in 9 ODTs, reading the unused
JavaScope OCM bank at `0xFFFF0000`) on event 0 at the control rate — at 10 kHz
that is **160 Mbit/s of DAQ payload**, the rate the hedrive rig sustains.
Scale with `--stress-bytes` (the 32 KB OCM window carries ~30 KB per 100 µs
sweep, so Ethernet and the A53 are the practical limit, not the OCM) or thin
it out with a slower raster (`--daq-event 1..4`). The R5 engine has no DAQ
prescaler (`XCP_ENABLE_DAQ_PRESCALER` is off): `--prescaler` values above 1
are refused with ERR_OUT_OF_RANGE.

The report verifies the CP7 mechanisms directly:
- **frames/datagram** ≫ 1 → the gateway TX batching works (B1);
- **ctr missing = 0 and ctr duplicated = 0** → every frame the A53 stamped
  arrived exactly once (send drop, wire, PC-side rx). The check follows
  every counter value: a value that never arrives is missing, one that
  arrives twice is duplicated, one that arrives after a later one is late.
  The A53 stamps the CTR at transmission time, so a drop BEFORE that point
  (R5 queue, OCM overwrite, A53 DAQ queue) never shows up here — those are
  in the counter deltas below;
- **event cycles ~ control rate** (from ODT0 target timestamps);
- **R5 and A53 counter deltas** (`ocm_xcp_w_dropped`, `xcp_r5_queue_lost`,
  `xcp_gw_txq_dropped`, … read via SHORT_UPLOAD before/after, the A53 ones
  through the OCM mirror) — the "must stay 0" set is flagged.

Exit code: 0 = every counter value arrived once (late frames are listed but
pass), 2 = frames missing or duplicated (then check the A53 counters in the
report — `xcp_gw_sendto_drop`/`xcp_gw_sendto_err` attribute missing frames:
>0 = ECU lwIP; 0 = wire/PC receive path).
Escalation sequence for a soak: `--stress --daq-seconds 600`, then
`--stress-bytes 4000 --daq-seconds 600`, then overnight.

**Interpreting the counter check**: the board sends every datagram through
one tx task and one GEM queue, in counter order. Duplicated frames are a
board defect. Until 2026-11-23 (`8fe168bf3`) the gateway reused its
transmit buffer while the GEM DMA still read it (lwIP sends zero-copy), so
datagrams queued in the GEM went out with the contents of a later one: the
later contents twice, the earlier ones never. Pause frames from the PC's
adapter queue datagrams and set it off. Until that date this report offset
the backward steps against the gaps ("late, not lost") and so reported
these losses as reordering in the PC; the July baseline (CP9, 60 s @
320 Mbit/s: ~128 "net lost" + 193 "late" frames) and CANape's "Ungültiger
Zähler" warnings were most likely this defect, not the PC NIC. A 10 min
capture after the fix showed no late frames; on a direct link they could
only come from the PC's receive path. CANape logs every counter step other
than +1 as "Ungültiger Zähler", late frames included.

## Test 3d — lost DTOs as counter gaps (2026-11-27)

Every DTO lost in the ECU must show as a gap in the transport counter, as
many as the ECU loss counters say (IMPROVEMENTS 2.12).

1. A53 queue overflow: `python xcp_poll.py --ip <ip> --stress --stress-bytes 1400
   --stress-base 0xFFFC1000 --daq-seconds 30 --daq-budget 1600` (two datagrams
   per cycle are more than the A53 sends). Expected: exit 3 and
   `counter gaps N = N reported by the ECU + 0 lost at or after sendto`.
2. R5 ring overflow: build the A53 with `UZ_XCP_GATEWAY_TEST_DAQ_PAUSE_MS 50`
   (`uz_xcp_gateway.h`), flash, run the same with `--stress-bytes 1200` and
   without `--daq-budget`: about 5 % lost, same expectation. Set the switch
   back to 0 afterwards.
3. A run without loss (938 B, 60 s) must still pass with exit 0.

## Test 3e — benchmark with pyxcp (for pull requests, 2026-11-27)

`pip install pyxcp` (tested with 0.30.5), then
`python tools/xcp_test/xcp_bench_pyxcp.py --ip <ip> --loads 300 938 1200 --seconds 20`.
An independent master: CONNECT, command round trips, DAQ per load with the
cycle count (must step by 1) and every counter value once; a load above the
budget is reported as refused. Exit 0 passed, 1 no connection or setup
failed, 2 loss in the ECU or a failed check, 3 loss after the ECU. Expected
at 40 kHz: 800,000 samples per 20 s and load, no gaps, period 25.000 us.

## Test 3f — functional checks (in the repo since 2026-11-29)

`python tools/xcp_test/xcp_functional_checks.py --ip <ip>` (CANape closed).
The former scratchpad checks (fc.py, 26 checks, and w64.py) as one script:
writes accepted/refused and counted, reads refused (address 0 included),
8-byte writes aligned and unaligned, ODT entry 240/241 B, prescaler 2,
DAQ table overflow (765 entries), DAQ budget refusal (new), malformed
datagrams counted on the A53 (new), 30 reconnect cycles with DAQ, then no
loss counter of the R5 or the A53 moved (A53 counters new). Expected: 41 of
41, exit 0. `--read-only` for an R5 built with `UZ_XCP_READ_ONLY 1`: 38 of
38. Exit 1 a check failed, 2 no connection or the ELF does not match.

## Measuring the ISR cost of a change (2026-11-28)

- The same ELF flashed again repeats within +-0.03 us; the same code in
  another link order moves the ISR time by up to 0.7 us. Relink the baseline
  and the change in a few orders (reorder the `-include src/.../subdir.mk`
  lines in `Debug/makefile`, delete the ELF, make) and interleave the flashes
  (A B B A ...). Below ~0.5 us between two single builds the difference is
  placement (IMPROVEMENTS 2.16).
- `isr_jitter.py` and `xcp_poll.py --stress` use ODT entries of 240 bytes, so
  they show the cost per byte. For the cost per signal, set
  `isr_jitter.MAX_ENTRY = 4` (a small wrapper that imports `isr_jitter`, sets
  it and calls `main()`) and go up in steps: from about 75 entries at 40 kHz
  the R5 locks out, and only reprogramming helps (IMPROVEMENTS 2.13).
- The test tools take the symbols from the workspace ELF: copy the flashed
  ELF there before measuring.
- Keep the PC quiet: no docs builds, browsers or other sessions on the bench
  while measuring.

## Test 4 — CANape (optional)

```
python tools/xcp_test/gen_a2l.py --elf vitis/workspace/Baremetal/Debug/Baremetal.elf ^
  --symbols "xcp_r5_cycle_count:u32,xcp_r5_init_result:i32" --ip 192.168.1.233 ^
  --out UltraZohm_XCP_R5.a2l
```
Attach to a CANape XCP/UDP device at `192.168.1.233:5556`, measure, and try DAQ
on the `DAQ_R5` event. The generated A2L (and the ready-made project in
`CANape/UZ_XCP/uz.A2L`) declares all five rasters — `DAQ_R5` (control-ISR
rate) and the derived `daq_1ms` / `daq_10ms` / `daq_100ms` / `daq_1s` on event
channels 1..4 — so each signal can be assigned to the raster it needs.

## Debugging

Inspect these via the JTAG debugger (the R5 keeps stats):
- **Engine health globals** (`xcp_engine/xcptl_ocm.c`): `xcp_r5_init_result`
  (0 = ok, -1 queueInit, -2 XcpInit, -3 event, -4 event channel numbering
  differs from the A2L, 0x7FFFFFFF = init never ran) and
  `xcp_r5_cycle_count` (must climb at the control rate). If init failed, the
  engine self-disables (`gQueue == NULL` guards) instead of crashing the ISR.
- **OCM FIFO counters** (`vitis/software/Baremetal/src/sw/xcp_engine/ocm_xcp_fifo.c`):
  `ocm_xcp_w_dropped` (write region full) and `ocm_xcp_r_overrun` (bad
  length / past region). Non-zero → framing or sizing problem. Also
  `xcp_r5_tx_oversize_drop` (popped segment > 255 B — must stay 0; the R5
  config bounds segments to 252 B).
- **Exchange-protocol counters (CP7, the hedrive validation set).** R5
  (`xcptl_ocm.c`): `xcp_r5_cto_sent` (responses handed to the mailbox),
  `xcp_r5_cto_dropped` (pending-FIFO overflow — must stay 0),
  `xcp_r5_in_generations` (command batches executed), `xcp_r5_in_resumed`
  (batches suspended because the 4-deep response FIFO was full and resumed
  next sweep — bursts cost latency, never a response),
  `xcp_r5_cmd_oversize_drop` (command frame with dlc > 248 refused before
  the engine — must stay 0, the gateway filters these too),
  `xcp_r5_tx_held` (sweeps that filled XCP_OUT with backlog left over — the
  next segment waited in the queue and went out first in the next sweep;
  backlog, not loss, so `ocm_xcp_w_dropped` on the R5 now stays 0 and
  steady growth here is the early warning before `xcp_r5_queue_lost`),
  `xcp_r5_out_held` (sweeps that kept the previous XCP_OUT chain in place
  because the A53 had not acknowledged it yet — the consumption handshake
  at work; latency, not loss) and `xcp_r5_out_overwritten` (chain given up
  after 50 held sweeps = gateway not running; must stay 0 while connected).
  With the handshake `xcp_r5_queue_lost` is THE ECU-side DAQ loss counter
  in front of the A53 queues. A53
  (`xcp_gateway_a53.c`; since 2026-11-16 every A53 counter is mirrored each
  IPI into the XCP_IN header spare words at `0xFFFFC008 + 4·slot` — slot
  table in `ocm_xcp_fifo.h` — and readable over XCP: `xcp_gw_*`
  MEASUREMENTs in `uz.A2L` at those fixed addresses, deltas printed by
  `xcp_poll.py --stress`; plus `xcp_gw_ipi_count` (A53 liveness) and the
  gauge `xcp_gw_txq_level` (DAQ backlog waiting for UDP)):
  `xcp_gw_ocm_skipped_writing` (header copy unusable this IPI, R5
  mid-sweep; mailbox and command ack are taken next IPI, the DAQ chain is
  read anyway), `xcp_gw_ocm_torn` (DAQ chain rewritten during the read,
  detected by the chain number since 2026-11-17; should be rare),
  `xcp_gw_ocm_cycles_missed` (R5 sweeps between two header copies; these
  three are IPI-latency indicators, not DAQ gaps — the R5 re-offers the
  chain, see `xcp_r5_out_held`),
  `xcp_gw_ocm_capped` (per-IPI drain cap hit), `xcp_gw_txq_dropped` (UDP
  drain slower than DAQ production — plain overload), `xcp_gw_ctoq_dropped` +
  `xcp_gw_tx_malformed_drop` (both must stay 0), `xcp_gw_rx_malformed_drop`
  (datagram with a broken TL-frame chain or a frame > 248 B dropped on
  receive — CANape never sends these; non-zero = scanner / broken client),
  `xcp_gw_in_batches_sent` /
  `xcp_gw_in_retry_cycles` (command handshake at work; retries > 0 are
  normal under load, they are exactly the cycles that would have LOST the
  command before CP7), `xcp_gw_sendto_err` (transient lwip_sendto failures —
  retried since CP9, so this alone is pressure, not loss; the first
  320 Mbit/s run measured 74 = exactly its 318 lost frames),
  `xcp_gw_sendto_drop` (batch still failing after the bounded retries — the
  only ECU-side source of wire counter gaps; wire gaps with this at 0 are
  wire/PC-side loss, not the ECU; must stay 0),
  `xcp_gw_master_lost` (sessions the gateway closed itself: 20 datagrams in
  a row unsendable, or — only if `XCP_GATEWAY_MASTER_TIMEOUT_MS` is set —
  the master silent for that long while DAQ was streaming. The gateway
  injects an XCP DISCONNECT for the R5, so DAQ stops instead of streaming
  to a dead endpoint; reconnect as usual).
- **R5 ISR budget**: since CP11 only `xcp_r5_event()` (the DAQ sampling copy)
  runs in `ISR_Control`; the exchange sweep (`xcp_r5_background()` →
  `xcp_r5_poll()` + IPI) runs in the main loop. The ISR cost has not been
  re-measured since the move (expected: near the non-XCP baseline idle,
  about +5 µs per KB measured per cycle). Compare
  `timingR5.isr_execution_time_us` (static in `uz_SystemTime.c`, readable
  over XCP) with and without a running measurement. A large
  `xcp_r5_sweep_gap_max_us` means the main loop is blocked.
- **IPI fires**: the A53 `APU_IPI_ISR` (gateway branch) must run once per R5
  sweep (every 100 µs).
  Breakpoint `xcp_gateway_a53_on_ipi`. If never hit, the R5 `XIpiPsu_TriggerIpi`
  isn't reaching the A53 (mask/registration).
- **Master learned**: the A53 `tx_task` drops frames until `gMasterValid` is set
  by the first received datagram (`gMaster`). So a CONNECT must arrive before any
  response can be sent back — `xcp_poll`/CANape do CONNECT first, so this is
  fine, but verify `gMasterValid==1` after connecting.
- **Cache coherency**: the FIFO uses `Xil_DCacheFlushRange`/`InvalidateRange`
  around the sweep. If reads look stale/torn, check the OCM region is mapped the
  same way the JavaScope bank (`MEM_SHARED_START_OCM_BANK_3_JAVASCOPE`) is.
- **Endianness/framing**: a TL frame is `[dlc:u16 LE][ctr:u16 LE][packet]`; the
  FIFO prepends a `u32` length. The A53 forwards the TL frame verbatim as the UDP
  payload. If CANape rejects responses, dump the bytes.

### Known residual risks (accepted for bring-up)

- **DAQ frames of a missed sweep (resolved 2026-11-16, on hardware since
  2026-11-17)**: until then the R5 rewound the XCP_OUT chain every sweep, so
  the DAQ frames of a sweep no IPI read were lost (943 of 36.6 M cycles in
  the 1 h soak). Now the R5 keeps an unacknowledged chain in place
  (consumption handshake): a late, torn or skipped IPI read costs latency,
  not data. Only a gateway that stays silent for 5 ms loses chains
  (`xcp_r5_out_overwritten`; until 2026-11-18 the limit was 50 sweeps).
- **ISR budget**: the exchange moved to the main loop in CP11 (see
  Debugging above); the remaining ISR cost of `xcp_r5_event()` is still to
  be measured.
- **DAQ rate**: event 0 fires at the full control rate. Since CP7 the gateway
  batches records into ~1400-byte datagrams and buffers seconds of backlog
  (262144 records); if UDP drain still can't keep up, `xcp_gw_txq_dropped`
  climbs — move signals to a slower raster (`daq_1ms` … `daq_1s`) or reduce
  the measurement; the engine has no DAQ prescaler.
- **UDP session boundaries are heuristic**: a "new master" is detected by a
  changed IP:port. If CANape reconnects from the SAME endpoint, a stale
  parked response could be forwarded into the new session (hedrive's TCP
  adapter had real connection boundaries; UDP does not). Harmless in
  practice — masters ignore unsolicited responses before a request.

## Fallback to JavaScope

If Option Z misbehaves and you want the hardware-proven logger back, set
`UZ_LOGGING_PATH` to `UZ_LOGGING_PATH_JAVASCOPE` in
`vitis/software/shared/uz_logging_path.h` (one define for both cores).

Rebuild + reflash both apps → JavaScope (TCP) runs exactly as on `develop`.
If only one app was rebuilt or flashed, the A53 prints
`APU: Warning: logging path mismatch` on the serial console at network-up.
These are independent compile-time modes; both build green. The earlier
A53-hosted XCPlite server with the curated eight-signal MEAS image
(`LOGGING_PATH_XCP_LITE`, "Phases 0/1/3") was removed on 2026-11-16; it is in
git history up to commit c51d06c if ever needed.
