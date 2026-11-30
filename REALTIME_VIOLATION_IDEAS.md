# Real-time violations on the R5: design sketch (issue #43)

Ideas for discussion. Nothing is implemented. 2026-11-29.

- Base: `develop` 33ed3d095, worktree branch `feature/issue43_realtime_violation`.
- Scope: issue #43 ("SW: catch real-time violation") for every R5 application, and the XCP DAQ lockout on `feature/xcp_lite`.
- Related: #132 "Error handling of the application (e.g., overcurrent)".

Path shorthands used below:

| Shorthand | Means |
|---|---|
| `src/...` | `vitis/software/Baremetal/src/...` on develop |
| `xcp:...` | the file on `origin/feature/xcp_lite` |
| `issue43:...` | the file on `origin/feature/issue43` (prior art, 774564568) |
| `BSP/...` | `C:/Xilinx/Vitis/2022.2/data/embeddedsw/lib/bsp/standalone_v8_0/src/...` |

---

## 0. Short version

- Nothing on the R5 notices when `ISR_Control` leaves the main loop no time.
  The main loop serves the STOP button, the error state, the STOP from the GUI and (with XCP) all XCP commands.
  So all of them die together, and the outputs keep switching.
- Recommendation for a first PR (software only, no Vivado change): a small monitor.
  The main loop increments a counter. The ISR checks it once per cycle. The ISR also times itself with the R5 cycle counter.
  Estimated cost: well below 0.1 µs per cycle (to be measured).
- Reaction in two steps.
  First drop optional load ("shed": e.g. stop XCP sampling) and keep the control running.
  If the main loop does not recover, or the ISR overruns, go to the safe state from ISR context:
  outputs off, error state, user control code skipped. The way out is the STOP button. No reprogramming.
- The R5 cannot detect its own death (hang inside the ISR, data abort).
  Surprise: the AXI Timebase watchdog is already in develop's block design (since 2022), and no software uses it.
  PR 3 uses it without a Vivado change (kicked from the main loop, the A53 reacts).
  PR 4 (Vivado, needs a decision) lets it switch the gate enables off in the PL.
- 100 kHz: the template ISR alone does not fit into 10 µs today.
  It takes about 16 µs at 40 kHz on the XCP bench, 9.8 µs of that in 15 PWM register writes.
  The monitor will report this; the fix (PL memory type) is a separate PR.

---

## 1. How develop behaves today

### 1.1 Control interrupt and main loop

- One PL interrupt drives `ISR_Control` (`src/sw/isr.c:50-76`).
  It is rising-edge, priority 0, and the only interrupt enabled on the R5 GIC (`src/sw/isr.c:142`, `:152`).
- Its rate is `UZ_PWM_FREQUENCY` times a factor, divided by `INTERRUPT_ADC_TO_ISR_RATIO_USER_CHOICE`
  (`src/uz/uz_global_configuration.h:28-34`, `src/include/isr.h:53-68`, `src/main.c:35`). Default 10 kHz.
- `ISR_Control` runs user code only in `control_state` (`src/sw/isr.c:56-60`).
  ADC, encoder, the 15 PWM register writes and JavaScope run in every state (`src/sw/isr.c:52-75`).
- The main loop only calls `ultrazohm_state_machine_step()` (`src/main.c:127-129`).
  That polls the buttons (`src/hw_init/uz_platform_state_machine.c:87`, `:298-324`), runs the states and switches the outputs (`:155-215`).
- A STOP from the JavaScope GUI arrives in the ISR, is only latched there
  (`src/sw/ipc_ARM.c:36-37`, `src/hw_init/uz_platform_state_machine.c:122-128`)
  and is consumed by the main loop (`:326-345`). So the GUI STOP needs the main loop too.
- With XCP, all commands run in the main loop (`uz_xcp_process_commands()`, `xcp:vitis/software/Baremetal/src/uz/uz_xcp/uz_xcp.c:148`), "stop DAQ" included.

### 1.2 What the outputs do when the R5 stops

- Two bits of an AXI GPIO enable the outputs (`src/hw_init/gpio_axi.c:33-34`, `:53-60`):
  bit 0 enables the PWM modules, bit 1 drives the gate-enable pins `D1..D4_OUT_29`
  (`vivado/bd/zusys.tcl:845-850`, `:3353-3354`).
- The GPIO keeps its value. The PWM IP cores keep their duty-cycle registers and keep switching.
  I found no timeout in the PL (docs of `uz_PWM_SS_2L`, block design).
- So if the R5 stops for good, the inverter keeps switching with the last duty cycles.
  Only protection hardware on the adapter cards stops it.
- On carrier board rev05 the front-panel STOP also acts in hardware: the S3C puts the D slots into their safe state
  (`docs/source/hardware/carrier_board/carrier_board_rev05/s3c.rst:105-125`). The R5 does not see that.

### 1.3 Errors today

- `uz_assert` calls `Xil_Assert` (`src/uz/uz_HAL.h:21-26`).
  The UZ callback switches to the error state, which turns the outputs off
  (`src/hw_init/uz_rpu_assert_configuration.c:16-20`, `src/hw_init/uz_platform_state_machine.c:144-153`, `:200-215`).
  Then `Xil_Assert` spins forever (`BSP/common/xil_assert.c:74-86`, `Xil_AssertWait = 1`).
- Assert in the ISR: the R5 is dead afterwards, the outputs are off.
  Assert in the main loop: the ISR keeps running, the main loop is dead.
- Data abort, prefetch abort and undefined instruction: the BSP handlers spin with interrupts masked
  (`BSP/arm/common/xil_exception.c:271-338`). **The outputs stay on.**
- The docs say the assertion callback "turns the system and the ISR off"
  (`docs/source/software/platform/assertions/assertions.rst:65`). The code only does the first part.

### 1.4 Existing time measurement

- `uz_SystemTime` measures ISR period and run time with an AXI timer in the PL (`src/uz/uz_SystemTime/uz_SystemTime.c:33-71`).
  That costs three PL reads at Tic and three at Toc (`src/uz/uz_SystemTime/uz_AxiTimer64Bit.c:23-32`),
  plus a 64-bit division and double-precision math per ISR (`uz_SystemTime.c:39-42`).
- It measures `ISR_Control` only. The IRQ entry and exit are not included:
  the BSP saves r0-r3, r12, lr, d0-d7, FPSCR and FPEXC (`BSP/arm/cortexr5/gcc/asm_vectors.S:49-69`),
  and `XScuGic_InterruptHandler` reads the GIC acknowledge register and writes end-of-interrupt.
  So "run time < period" does not mean "the main loop gets time".
- The uptime is updated only in the ISR (`uz_SystemTime.c:59-64`).
  If the ISR stops, the main loop has no time base (the ready LED stops blinking).
- The A53 does not supervise the R5.
  It counts IPIs (`vitis/software/FreeRTOS/sw/isr.c:130`) and mirrors the R5 status word to the front-panel LEDs on rev05+
  (`vitis/software/FreeRTOS/main.c:336-356`). Nobody checks either.

### 1.5 Numbers from the XCP bench (`feature/xcp_lite`, 40 kHz)

- Template ISR with XCP logging instead of JavaScope (217 B per cycle on `DAQ_R5`): 16.0 µs p50 (`xcp:option_z/STATUS.md:614-615`).
  The PWM section alone takes 9.8 µs: 15 register writes of about 0.65 µs each,
  because the BSP maps the PL as strongly ordered memory
  (`xcp:option_z/IMPROVEMENTS.md:437-445`, `BSP/arm/cortexr5/platform/ZynqMP/mpu.c:249-251`).
- `ISR_Control` takes 69-73 % of the R5 at 40 kHz with typical DAQ loads (`xcp:docs/source/guide/XCP/XCP_performance.rst:130`).
- About 75 separate 4-byte signals on `DAQ_R5` raise the ISR to 23.2-23.5 µs of 25 µs.
  The main loop locks out, STOP and every XCP command time out, only reprogramming helps.
  The DAQ budget counts bytes and lets it pass (`xcp:option_z/IMPROVEMENTS.md:515-553`, `xcp:option_z/STATUS.md:142-161`).
- Consequence for 100 kHz (10 µs): the template ISR does not fit, before any user code.

---

## 2. Failure modes

One control period `T`, today's behaviour:

```text
fits:        |IRQ in| ISR_Control |IRQ out| main loop ...................... |IRQ in| ISR_Control ...
starvation:  |IRQ in| ISR_Control ................................... |out|in| ISR_Control ...
overrun:     |IRQ in| ISR_Control ........................................|out|in| ISR_Control ...
                                                                    ^ next edge already pending;
                                                                      a third edge during one run is lost
```

| # | Mode | Examples | ISR | Main loop (STOP, error state, XCP commands) | Outputs today | Way out today |
|---|---|---|---|---|---|---|
| F1 | Overrun: ISR plus IRQ entry/exit ≥ T | slow user code; template ISR at 100 kHz | late, edges merge or get lost | starved | switching, control late | reprogram (rev05: S3C STOP) |
| F2 | Starvation: ISR < T, the rest is too short | ISR at 93 % of T | on time | starved or crawling | switching, control fine | reprogram |
| F3 | Main loop hangs | endless loop in user main-loop code; assert in the main loop | runs | dead | assert: off; otherwise on and still controlled | reprogram |
| F4 | ISR hangs or R5 crashes | endless wait in the ISR; data abort; undefined instruction; stack overflow; assert in the ISR | dead | dead | assert: off; **otherwise on, frozen duty cycles** | reprogram |
| F5 | Control interrupt missing | trigger misconfigured, PL counter stopped, interrupt left disabled, long IRQ-masked section | none | runs | **on, frozen duty cycles** | STOP works, but nobody notices |
| F6 | XCP DAQ lockout (F2, caused at run time by the PC) | ≥ ~75 scattered signals at 40 kHz, > 2800 B per cycle | on time | starved | as F2 | reprogram |
| F7 | One long cycle | cold caches at start, a debug print in the ISR | late once | delayed | fine | nothing needed |

Notes:

- F1 and F2 break different things. In F2 the control loop is still on time; only the operator lost STOP.
  In F1 the control timing itself is broken.
- F6 is F2 caused by a measurement setup. Stopping the measurement is a complete fix; turning the inverter off is not needed.
- F4 cannot be detected by the R5 itself.

---

## 3. Detection options

The R5 runs at 500 MHz (`vivado/bd/zusys.tcl:2776`): one cycle is 2 ns.
At 100 kHz the whole period is 10 µs, so the per-cycle cost in the ISR is what matters.
A PL access from the R5 costs about 0.65 µs (XCP bench, writes); the cycle counter costs one instruction.

| | Option | Catches | ISR cost per cycle | Other cost | Change |
|---|---|---|---|---|---|
| A | Main-loop heartbeat, checked in the ISR | F2, F3, F6; F1 through its effect | ~10 instructions, one cached load: est. < 0.05 µs | main loop: one increment per iteration | software |
| B | ISR run time and gap with the R5 cycle counter (PMCCNTR) | F1 for `ISR_Control`; headroom | two `mrc` + ~10 instructions: est. < 0.05 µs | enable the PMU once | software |
| C | GIC pending bit of the control interrupt at ISR exit | F1, exact (includes IRQ entry/exit) | one read of the RPU GIC: not measured | none | software |
| D | ISR heartbeat, checked in the main loop | F5 | none | main loop: two reads | software |
| E | Exception handlers that turn the outputs off | F4 (aborts, undefined instruction) | none | none | software |
| F | PL watchdog kicked from the main loop (already in the BD) | F2, F3, F4, F6 | none | one AXI read-modify-write per kick (~1.3 µs est.), at most one kick per ms | software; reaction by the A53 or the PL |
| G | PL watchdog kicked from the ISR (prior art) | F1, only if the ISR starts > 1 µs late | one AXI read-modify-write every cycle: ~1.3 µs est., 13 % at 100 kHz | nested interrupts, priority change | not recommended |
| H | PS system watchdog (SWDT) | as F, in steps of ≥ 0.33 ms | none | PS configuration change; a system reset needs PMU firmware and error management | block design (PS) |
| I | A53 watches an R5 heartbeat in OCM, or takes the watchdog interrupt | F4 (and reports everything) | none | an A53 task; OCM address agreed with the XCP OCM map | software, both cores |
| J | Hardware reaction: `wdt_reset` to the gate enables; refresh timeout in each PWM IP | F4; F5 (refresh timeout only) | none | HDL/BD change, every bitstream | PL |

**A. Main-loop heartbeat (the core of the proposal).**
The main loop increments a 32-bit counter once per iteration, inside `ultrazohm_state_machine_step()`.
The ISR compares it with the value of the last cycle: unchanged means `gap++`, changed means `gap = 0`.

- It measures what matters: does the loop that serves STOP run? It does not care why not
  (long ISR, other interrupts, IRQ-masked sections, an endless loop in the main loop).
- It counts control periods, not time. A debugger halt stops ISR and main loop together and never triggers it.
- It needs no knowledge of the IRQ overhead.
- Limit: a main loop that blocks longer than the timeout on purpose also triggers it.
  `uz_printf` of 200 characters at 115200 Bd blocks ~17 ms; `sleep()` blocks seconds.
  So the timeout is generous (proposal: 100 ms). The XCP lockout is permanent, so any timeout catches it,
  and 100 ms of STOP latency is acceptable.

**B. Cycle counter.**
`mrc p15, 0, r, c9, c13, 0` reads PMCCNTR in one instruction, without a bus access (the AXI timer needs three PL reads).
Stamps at entry and exit give two numbers per cycle:
the run time of `ISR_Control` (an overrun if ≥ T), and the free time between two runs (IRQ exit, main loop, IRQ entry).
The minimum free time is a good headroom number for users: "the main loop gets at least 0.6 µs per cycle".
The XCP branch already uses the counter (`xcp:vitis/software/Baremetal/src/include/isr_diag.h`).
The 32-bit counter wraps every 8.6 s; differences modulo 2^32 stay valid.

**C. GIC pending bit.**
The control interrupt is edge-triggered. If the next edge arrives while the ISR runs, the GIC marks it "active and pending".
Reading `GICD_ISPENDR` for `Interrupt_ISR_ID` just before returning says "the next period has already started".
That is exact and includes the entry/exit overhead.
The access pattern is the one of `uz_gic_is_active_id()` (`src/sw/isr.c:200-208`);
`src/include/isr.h:70` already defines the clear-pending address of the control interrupt (unused).
The cost of one RPU GIC read must be measured first. B is enough to start; C is the exact variant.

**D. Reverse heartbeat.**
The main loop checks that the ISR count moved within, e.g., 10 ms.
The time comes from the cycle counter, because the uptime stops with the ISR.
If the count did not move while the outputs are on, the main loop enters the error state. Covers F5; nothing in the ISR.

**E. Exception handlers.**
Register UZ handlers for data abort, prefetch abort and undefined instruction (`Xil_ExceptionRegisterHandler`).
They clear the two enable bits with one direct register write (no driver, no asserts), then spin as today.
This closes the worst part of F4 for free.
Limit: if the abort came from a PL access, the next PL access may abort again.

**F. PL watchdog.**
`uz_system/axi_timebase_wdt_0` is in develop's block design: window mode, base address 0x800D0000,
interrupt on `pl_ps_irq1[0]`, which is GIC ID 136 (`XPS_FPGA8_INT_ID`) on both the RPU and the APU GIC
(`vivado/bd/zusys.tcl:1920-1925`, `:1993`, `:3350`, `:3369`; the exported XSA contains it too).
It came with 1eb1c4f1a (2022-04-07, "adds watchdog IP with interrupt"). No software uses it. `wdt_reset` is unconnected.
Kicked from the main loop, it sees every case where the main loop stops (F2, F3, F4, F6),
including "R5 dead", which nothing on the R5 can see. The reaction must come from something that still runs:

- the R5 itself, if only the main loop starves: the watchdog interrupt with a higher priority than the control interrupt
  is served between two control ISRs, no nesting needed. The control interrupt must move off priority 0 (`src/sw/isr.c:142`),
  because with equal priority the lower ID (the control interrupt) always wins;
- the A53 (the same line reaches the APU GIC);
- the PL (PR 4).

**G. Watchdog kicked in the ISR (prior art).** See section 6. It costs every cycle and catches less.

**H. SWDT.**
The PS watchdogs are disabled in the PS configuration (`vivado/bd/zusys.tcl:3201-3204`).
Their steps are ≥ 0.33 ms (4096 × 8 / 100 MHz; the issue comments say "less than 350 µs").
The student got a system reset working only with PMU firmware and its error management module.
No advantage over F, and it needs a block-design change.

**I. A53.**
Needs the A53 alive and an OCM address agreed with the XCP OCM map.
Useful to report "R5 not responding" on the A53 UART and to the PC, and as the actor for F.
With Linux on the A53 (planned ~2027) this becomes a driver; the PL path (J) does not depend on the A53 OS.

**J. Hardware reaction.**
The strongest option: outputs off without any software.
It costs a block-design change and a rebuild of every bitstream variant; forks with their own block design must port it.

---

## 4. Reactions

### 4.1 Policy: shed first, then trip

| Event | Reaction |
|---|---|
| The main loop made no progress for `TIMEOUT` (A) | **Shed**: call the registered shed hooks (ISR context, they only set flags). Control keeps running. Latch a warning. |
| Still no progress `GRACE` later | **Trip**, reason "main loop starved" |
| `N` consecutive overruns (B or C) | **Trip** at once, reason "ISR overrun": the control timing itself is broken |
| No control interrupt while the outputs are on (D) | error state, from the main loop |
| Single overruns, single long cycles | count only |

Why two levels: in F2 and F6 the control loop is fine; only optional load starves the main loop.
Stopping that load fixes the problem without stopping the experiment. If no hook helps, the safe state follows.
The monitor runs in every state, because XCP measurements also run in idle.

### 4.2 Safe state from ISR context (trip)

1. Outputs off now: clear GPIO bits 0 and 1 (`uz_axigpio_disable_pwm_and_power_electronics()`, two PL accesses, ~1.3 µs, once).
2. A new ISR-safe error request in the state machine stores the reason in a volatile word.
   `ultrazohm_state_machine_get_state()` and `ultrazohm_state_machine_is_control_state()` report `error_state` while it is pending.
   So the ISR template stops calling the user's control code from the next cycle on (`src/sw/isr.c:56-60`),
   without any change to users' `isr.c` files. The main loop does the real transition (`error_entry()`, LEDs) at its next step.
3. Call the shed hooks, if that has not happened yet.
4. Do **not** use `ultrazohm_state_machine_set_error()` for this. It runs the whole state-machine step in the caller's context
   (`src/hw_init/uz_platform_state_machine.c:152`), i.e. in the ISR, racing the main loop (see 9.2).
5. Close a race: enabling and disabling the outputs is a read-modify-write of the GPIO register (`XGpio_DiscreteSet/Clear`).
   If the ISR clears the bits between the main loop's read and write, the main loop writes them back.
   Mask interrupts around the two accesses in `src/hw_init/gpio_axi.c` (only on state changes, ~1.3 µs).

### 4.3 Shedding load

- **XCP** (`feature/xcp_lite`): the glue registers a hook that sets a flag.
  `uz_xcp_trigger_daq_events()` returns at once while it is set, so the ISR drops back to ~16 µs at 40 kHz.
  The main loop, now alive again, stops the DAQ lists in the engine and tells the master why:
  SERV_TEXT through `XcpPrint()` (enabled in `xcp:vitis/software/Baremetal/src/third_party/xcplite/xcp_cfg.h:351`),
  maybe `EVC_DAQ_OVERLOAD` (`.../xcplite/xcp.h:175`). The flag is cleared when the master starts DAQ again.
  The engine's `XcpStopDaq()` is static (`.../xcplite/xcplite.c:1581`). Options: `XcpDisconnect()` (public, `:2006`),
  `XcpEventEnable(event, false)` (public with `XCP_ENABLE_DAQ_CONTROL`, `:1982`), or an upstream PR for a public "stop all DAQ".
  How CANape shows each of these must be tried on the bench.
- **User code**: skipped through the state (4.2).
  Users with optional heavy work in the ISR (parameter identification, NN inference) can register their own hook.
- **Not shed: JavaScope.** It is the reporting path (GUI error code, LED mirroring on rev05+), and its cost is fixed.
- **Stage 2, only if the main loop still does not move after a trip.**
  That happens when the platform part of the ISR alone does not fit, e.g. the template at 100 kHz. Then throttle the ISR:
  - Option 1: the ISR disables its own interrupt in the GIC after each run, and the main loop enables it again after each iteration.
    ISR and main loop alternate; the edge stays pending in the GIC meanwhile.
  - Option 2: `uz_mux_axi_set_n_th_interrupt(..., 255)` (`src/IP_Cores/uz_mux_axi/uz_mux_axi.c:61-66`).
    Open: does this also throttle with `INTERRUPT_ISR_TRIGGER_ON_ADC_DATA_READY = 1`?
  - STOP undoes both.

### 4.4 Reporting

- One status struct with a fixed symbol name (`uz_realtime_monitor_status`):
  state, reason, counters (sheds, trips, overruns), longest run time, shortest free time, longest main-loop gap.
  XCP measures it by name; JavaScope can show selected fields.
- JavaScope already has the pieces:
  an "error code" field fed by `JSSD_FLOAT_Error_Code` (`src/include/javascope.h:65`, `javascope/src/UZ_GUI/ReceiveController.java:2824-2885`)
  and an "Error Reset" button whose R5 side is empty (`src/sw/ipc_ARM.c:300-302`).
  The docs tell users to use both (`docs/source/guide/gui/javascope.rst:225-228`).
  Proposal: platform codes in a reserved range; a shed shows as a latched warning; Error Reset clears the latch.
- A UART line from the main loop when the monitor state changes. Never print from the ISR: one line takes milliseconds at 115200 Bd.
- The ISR-safe error request also sets the error-LED state and the status bit.
  Then the error shows even if the main loop never runs again
  (on rev05+ the A53 mirrors the status word that JavaScope sends from the ISR).
- XCP: SERV_TEXT or event, see 4.3.

### 4.5 Recovery

- After a shed: nothing to do. The master starts a smaller measurement. Error Reset clears the warning.
- After a trip: error state, then STOP (front panel or GUI), then idle
  (existing transition, `src/hw_init/uz_platform_state_machine.c:217-223`). `idle_entry()` re-arms the monitor.
  If the cause is still there, it trips again.
- The platform ISR alone is too long: stage 2 keeps STOP alive; fix the configuration and rebuild.
- Main loop dead (F3) or R5 dead (F4): no way out without reprogramming.
  But the outputs are off, and the GUI (F3) or the A53/PL (F4, PRs 3-4) report why.

Ownership rule: the ISR owns the monitor state. The main loop writes only two words, the heartbeat and a re-arm request,
which the ISR carries out at its next check. No locks are needed.

---

## 5. Software only, or PL changes?

- Software alone (PR 1 and 1b) covers F1, F2, F3, F5, F6 and the crash part of F4 (option E).
- Only the "R5 dead" part of F4 needs something outside the R5.
  The watchdog that the 2022 work wanted is already in every develop bitstream.
  With its interrupt going to the A53, no Vivado change is needed (PR 3).
- A reaction in the PL (PR 4) needs the block design:
  route `wdt_reset` (latched) into `uz_system/uz_enable` and AND it with GPIO bits 0 and 1 after the slices (`vivado/bd/zusys.tcl:820-850`).
  - The change is reviewable as a text diff in `vivado/bd/zusys.tcl`
    (workflow in `docs/source/guide/vivado_framework/vivado_build_tcl.rst:44-68`); the prior art changed the `.bd` file, which git shows as binary.
  - But every bitstream variant must be rebuilt and the XSA exported again, and forks with their own block design must port it.
  - Gain: outputs off even if both cores are dead, independent of the A53 OS (FreeRTOS now, Linux later).
  - Workflow change: halting the R5 at a breakpoint while the outputs are on would switch them off after the window.
    Arguably correct (today a halted R5 leaves the inverter switching with frozen duty cycles), but users will notice.
    Start the watchdog only in running/control state, and check in PG128 whether the IP can be stopped again
    (`C_WDT_ENABLE_ONCE = 1` in the XSA).
- Long term, not now: a refresh timeout in each PWM IP (outputs off if no new duty cycle for k carrier periods),
  and a SoM heartbeat to the S3C on rev05+ boards (the retrofit docs mention "MIO-based SoM watchdogs",
  `docs/source/hardware/carrier_board/retrofit_options/i2cssds2c.rst:37`).

---

## 6. Prior art: `origin/feature/issue43` (774564568, 2022-04-05)

What it does:

- Adds the AXI Timebase WDT (window mode) to the block design, a driver `issue43:vitis/software/Baremetal/src/IP_Cores/uz_watchdog/`,
  Ceedling tests and `issue43:docs/source/mpsoc/ip_cores/uz_watchdog/uz_watchdog.rst`.
- Kicks the watchdog at the start of every ISR (`issue43:.../sw/isr.c:70`),
  enables nested interrupts for the whole ISR (`:67`, `:93`),
  lowers the control interrupt to priority 15 and changes the binary point (`:282`, `:299`).
- Window = control period + 1 µs. On expiry, `watchdog_assertion` calls `uz_assert(0)` in the watchdog interrupt;
  `watchdog_debug_mode` counts and restarts (`issue43:.../uz_watchdog.c:92-131`).

Reusable:

- The hardware: already in develop (1eb1c4f1a).
- The window-mode init sequence (`uz_watchdog_write_init_values_to_registers()`) and the docs of the FCR/SBC/BSS registers.
- The Ceedling approach for Xilinx drivers that are not in the repository: a fake header in `test/support` (advice in the issue comments).
- The knowledge that GIC preemption works with `Xil_EnableNestedInterrupts()` (issue comments).

Not reusable. Probable reasons why it was not merged (my reading; nothing is documented):

- It does not catch the symptom of #43. The kick sits at ISR start, so a starved main loop is invisible.
  Even an overrun is caught only if an ISR starts more than 1 µs late.
  An ISR of T + 0.5 µs runs back-to-back forever, kicks every T + 0.5 µs and is never caught.
- It costs every cycle. In window mode `XWdtTb_RestartWdt` is a read-modify-write over AXI (driver wdttb_v5_5).
  At the PL access cost measured on the XCP bench that is ~1.3 µs, 13 % of a 100 kHz period.
- It changes interrupt behaviour for every user (nesting, priorities).
- Its reaction is not recoverable: `uz_assert(0)` spins forever inside the watchdog interrupt.
  `counter_value += 0xFF000000` (`issue43:.../uz_watchdog.c:185`) puts the hardware reset point about 42 s after the interrupt.
- Its `isr.c` predates develop's rewrite of `Rpu_GicInit`; it no longer applies.
  The hardware part reached develop separately, the software part stayed on the branch when the student's project ended.

---

## 7. Recommendation

### PR 1: monitor, to develop (software only, small)

1. New module `src/uz/uz_realtime_monitor/`: a pure core (counters, thresholds, decisions; no hardware access, Ceedling-testable)
   and a thin R5 glue (cycle counter, hooks, callbacks).
2. Hooks:
   - heartbeat in `ultrazohm_state_machine_step()`;
   - ISR entry/exit stamps. Recommended: call them from `uz_SystemTime_ISR_Tic()` and `uz_SystemTime_ISR_Toc()`,
     which every `isr.c` calls first and last (`src/sw/isr.c:52`, `:75`). Then forks with their own `isr.c` get the monitor
     when they merge, without conflicts. Alternative: explicit calls in the template `isr.c` (cleaner layering,
     but old copies of `isr.c` stay unprotected).
3. Checks: A (heartbeat), B (run time, free time, overrun count), D (control interrupt missing).
   C as an option once its cost is measured.
4. Reactions as in 4.1-4.5: ISR-safe error request with the `get_state` override, shed-hook registry, re-arm in `idle_entry()`.
5. Reporting: status struct, UART line, JavaScope error code and Error Reset (if agreed, see question 5).
6. Close the GPIO read-modify-write race (4.2), because the trip relies on it.
7. Defaults for all switches in the module header (`#ifndef`), so users' own copies of `uz_global_configuration.h` keep building.

### PR 1b: small independent fixes (to develop)

- `ultrazohm_state_machine_set_error()` from ISR context (9.2): route it through the ISR-safe request.
  This also stops the heartbeat from being counted from ISR context.
- Exception handlers that turn the outputs off (option E).
- Stage 2 throttle (4.3), if wanted.

### PR 2: XCP glue (`feature/xcp_lite`, after develop is merged into it)

- The shed hook and the message to the master (4.3).
- Keep the byte budget and add the entry-counting budget (`xcp:option_z/IMPROVEMENTS.md:548-553`),
  so such setups are refused before they start. Prevention and detection complement each other.
- Replace `uz_xcp_main_loop_gap_max_us` (`xcp:.../uz_xcp/uz_xcp.c:79`, `:270-289`) by the monitor's gap.

### PR 3: "R5 dead", software only, with the existing PL watchdog

- R5 driver for `axi_timebase_wdt_0`, starting from the prior-art init.
  Kick from the main loop, at most once per ms. Window e.g. 500 ms: the outer layer reacts later than the R5's own monitor (100 ms + 100 ms).
- R5: watchdog interrupt (ID 136) above the control interrupt: a second path for F2 and F3.
- A53: enables ID 136 on its GIC. Its handler turns the outputs off (GPIO bits), prints "R5 not responding"
  and reports through JavaScope/XCP. It acts only if the R5 did not handle the interrupt first.

### PR 4: reaction in the PL (needs a decision)

- `wdt_reset` (latched) AND-ed into the gate enables (section 5). Rebuild every variant.

### Separate, but needed for 100 kHz

- The PL as Device instead of strongly ordered memory in the R5 MPU (the 9.8 µs of PWM writes).
  `xcp:option_z/IMPROVEMENTS.md:437-445` lists the risk: drivers that rely on write completion or ordering.
- `uz_SystemTime` on the cycle counter, instead of six AXI timer reads, a 64-bit division and double math per ISR.
- XCP engine cost per ODT entry (FC + LA, `xcp:option_z/IMPROVEMENTS.md:515-547`).

### Configuration switches

In `src/uz/uz_global_configuration.h`, with the same defaults in the module header:

```c
#define UZ_REALTIME_MONITOR_ENABLE               1U   // 0: no checks, no cost
#define UZ_REALTIME_MONITOR_MAIN_LOOP_TIMEOUT_MS 100U // no main-loop iteration for this long: shed load
#define UZ_REALTIME_MONITOR_GRACE_MS             100U // still none this much later: safe state
#define UZ_REALTIME_MONITOR_OVERRUN_TRIP_COUNT   3U   // consecutive ISR overruns: safe state; 0: count only
#define UZ_REALTIME_MONITOR_ISR_MISSING_MS       10U  // no control interrupt while the outputs are on: error state
#define UZ_REALTIME_MONITOR_TEST_HOOKS           0U   // 1: writable busy-wait in ISR_Control for bench tests
```

Detection times with these defaults: an overrun trips after 3 periods (30 µs at 100 kHz, 75 µs at 40 kHz);
starvation sheds after 100 ms and trips 100 ms later.

### Code sketch

Excerpts from a sketch that compiles with `armr5-none-eabi-gcc -Wall -Wextra -Wconversion -fsyntax-only`;
the decision logic was also checked against a small Python mirror (shed once at the timeout, trip at timeout + grace,
no second shed after a recovery, trip on N consecutive overruns only, heartbeat wrap-around).
Names are placeholders.

Decision core (pure C, no hardware access; statistics left out):

```c
uz_rtm_action_t uz_rtm_evaluate(uz_rtm_t *self, uint32_t heartbeat, uint32_t exec_cycles, uint32_t free_cycles)
{
    uz_rtm_action_t action = UZ_RTM_ACTION_NONE;
    /* statistics: longest run, shortest free time (left out here) */
    (void)free_cycles;
    if (exec_cycles >= self->config.period_cycles) { /* ISR_Control alone took a full period */
        self->status.overrun_count++;
        self->overrun_run++;
    } else {
        self->overrun_run = 0U;
    }
    if (heartbeat != self->last_heartbeat) { /* the main loop moved */
        self->last_heartbeat = heartbeat;
        self->armed = true;
        self->gap = 0U;
    } else if (self->armed) {
        self->gap++; /* one more control period without the main loop */
    } else {
        /* before the first main-loop iteration: no checks */
    }
    if (self->status.state != (uint32_t)UZ_RTM_STATE_TRIPPED) {
        if ((self->config.overrun_trip_count != 0U) && (self->overrun_run >= self->config.overrun_trip_count)) {
            action = uz_rtm_trip(self, UZ_RTM_REASON_ISR_OVERRUN);
        } else if (self->gap >= (self->config.starve_limit + self->config.grace)) {
            action = uz_rtm_trip(self, UZ_RTM_REASON_MAIN_LOOP_STARVED); /* shedding did not help */
        } else if ((self->gap >= self->config.starve_limit) && (self->status.state == (uint32_t)UZ_RTM_STATE_OK)) {
            self->status.state = (uint32_t)UZ_RTM_STATE_SHED;
            self->status.reason = (uint32_t)UZ_RTM_REASON_MAIN_LOOP_STARVED;
            self->status.shed_count++;
            action = UZ_RTM_ACTION_SHED;
        } else {
            /* fine */
        }
    }
    return (action);
}
```

R5 glue (ISR and main-loop hooks):

```c
volatile uint32_t uz_realtime_monitor_heartbeat = 0U; /* written by the main loop only */
static volatile bool rearm_request = false;           /* written by the main loop only */

void uz_realtime_monitor_main_loop_tick(void) /* once per iteration, in ultrazohm_state_machine_step() */
{
    uz_realtime_monitor_heartbeat++;
}

void uz_realtime_monitor_isr_enter(void) /* first in ISR_Control, or inside uz_SystemTime_ISR_Tic() */
{
    entry_cycles = uz_rtm_read_cycles(); /* mrc p15, 0, r, c9, c13, 0 (PMCCNTR) */
}

void uz_realtime_monitor_isr_exit(void) /* last before uz_SystemTime_ISR_Toc(), or inside it */
{
    const uint32_t exit_cycles = uz_rtm_read_cycles();
    if (rearm_request) { /* the ISR owns the monitor state, the main loop only asks */
        uz_rtm_rearm(&monitor);
        rearm_request = false;
    }
    const uint32_t state_before = monitor.status.state;
    const uz_rtm_action_t action = uz_rtm_evaluate(&monitor, uz_realtime_monitor_heartbeat,
                                                   exit_cycles - entry_cycles, entry_cycles - previous_exit_cycles);
    previous_exit_cycles = exit_cycles;
    if (action == UZ_RTM_ACTION_TRIP) {
        ultrazohm_state_machine_request_error_from_isr(monitor.status.reason); /* outputs off in this cycle */
    }
    if ((action != UZ_RTM_ACTION_NONE) && (state_before == (uint32_t)UZ_RTM_STATE_OK)) {
        for (uint32_t i = 0U; i < shed_hook_count; i++) { /* first reaction: drop optional load, once */
            shed_hooks[i]((uz_rtm_reason_t)monitor.status.reason);
        }
    }
    uz_realtime_monitor_status = monitor.status; /* publish for XCP and JavaScope */
}
```

State machine, ISR-safe error request (`src/hw_init/uz_platform_state_machine.c`):

```c
static volatile uint32_t isr_error_request = 0U; /* reason code; written in ISR context */

void ultrazohm_state_machine_request_error_from_isr(uint32_t reason) /* ISR-safe: does not run the state machine */
{
    uz_axigpio_disable_pwm_and_power_electronics(); /* outputs off now (read-modify-write, see 4.2) */
    isr_error_request = reason;
}

platform_state_t ultrazohm_state_machine_get_state(void) /* same for ultrazohm_state_machine_is_control_state() */
{
    platform_state_t state = ultrazohm_state.current_state;
    if (isr_error_request != 0U) {
        state = error_state; /* ISR_Control skips the control algorithm from the next cycle on (isr.c:56-60) */
    }
    return (state);
}

void ultrazohm_state_machine_step(void)
{
    uz_realtime_monitor_main_loop_tick();
    if (isr_error_request != 0U) {
        if (ultrazohm_state.current_state != error_state) {
            ultrazohm_state_machine_switch_to_state(error_state); /* error_entry() follows as today */
        }
        isr_error_request = 0U;
    }
    /* ... existing code: switch over the states, poll_buttons(), update_state_machine_inputs() ... */
}
```

ISR cost of PR 1: two `mrc`, one load of the heartbeat, a struct copy of 32 bytes and ~20 more instructions
on data that stays in the D-cache (or in TCM): estimated 0.03-0.06 µs per cycle.
It must be measured: `isr_jitter.py` A/B on the XCP bench with several relinks
(the link order alone moves the ISR by up to 0.7 µs, `xcp:option_z/IMPROVEMENTS.md`, section 2.16),
or by timing the hook itself with the cycle counter.

### Tests

Ceedling (`vitis/software/Baremetal/test/uz/uz_realtime_monitor/test_uz_realtime_monitor.c`), pure core:

- no action before the first heartbeat (init phase);
- gap counting and the maximum gap;
- exactly one shed at the timeout, one trip at timeout + grace;
- after a shed and a recovery the latch stays; a new starvation trips without a second shed;
- N consecutive overruns trip, an interrupted run does not, N = 0 never trips;
- heartbeat wrap 0xFFFFFFFF → 0 counts as progress; cycle-counter wrap;
- ms → periods rounding at 10, 40 and 100 kHz; re-arm.

Glue and state machine, with fakes for the GPIO and LED facades:
outputs off before the shed hooks run; `get_state()` reports the error at once; `step()` switches to `error_state`;
STOP returns to idle and re-arms. The state machine has no Ceedling tests today, so this needs a small test harness.

On hardware (develop first, then `feature/xcp_lite`):

1. Busy-wait load in `ISR_Control` (`UZ_REALTIME_MONITOR_TEST_HOOKS`, cycle-counter loop;
   set the load through the debugger, an XCP write or a JavaScope button):
   - 50 % of T: no event;
   - 97 % of T, not sheddable: shed, then trip after the grace time;
   - 97 % of T, sheddable (the test load registers itself as a hook): shed only, the control continues;
   - 110 % of T: trip after 3 cycles.

   Measure the detection time and the time until the outputs are off (scope on a gate pin).
   Check that STOP works, the GUI shows the code, the UART line appears, and the system can be enabled again.
2. Endless loop in the main loop (test button): trip, outputs off, the GUI shows the code.
3. Data abort or `udf` (test button): outputs off (option E).
4. The XCP case on `feature/xcp_lite` with PR 1 merged: `isr_jitter.py` with 4-byte entries
   (`MAX_ENTRY = 4`, method of `xcp:option_z/STATUS.md:142-161`), 75 and 100 entries at 40 kHz.
   Expected: shed within the timeout, a message in CANape or pyxcp, STOP and commands work, no reprogramming.
5. False-trip soak: 30 min each at 10 kHz and 40 kHz, JavaScope and normal XCP loads, enable/disable cycles,
   a debugger halt and resume, prints in the main loop. Expected: no event. Record minimum free time, maximum run time, maximum gap.
6. ISR cost A/B (above).

### Docs to touch

- New page `docs/source/software/platform/realtime_monitor/realtime_monitor.rst`, and its entry in the toctree of
  `docs/source/software/platform/software_platform.rst:5-15`.
- `docs/source/guide/rpu_software/r5_statemachine.rst`: a new error source, recovery with STOP, error codes (and `r5_statemachine_table.csv`).
- `docs/source/guide/rpu_software/interrupts/interrupts.rst`: the time budget per period; what happens on an overrun.
- `docs/source/software/platform/global_configuration/global_configuration.rst`: the new switches.
- `docs/source/software/platform/SystemTime/SystemTime.rst`: the run time excludes IRQ entry and exit.
- `docs/source/software/platform/assertions/assertions.rst:65-68`: correct the statement; mention the exception handlers.
- `docs/source/guide/gui/javascope.rst:225-228`: platform error codes and Error Reset.
- `CHANGELOG.md`.
- On `feature/xcp_lite`: `docs/source/guide/XCP/XCP_usage.rst:218`, `XCP_performance.rst:86-90` and `:182`
  (the lockout now recovers), and the budget section of the architecture page.

---

## 8. Open questions

1. Pure starvation (F2, F6): shed first and keep controlling (proposal), or go to the safe state at once?
2. Defaults: timeout 100 ms, grace 100 ms, 3 consecutive overruns, "interrupt missing" after 10 ms? On by default (proposal: yes)?
3. Hook location: inside `uz_SystemTime_ISR_Tic/Toc()` (reaches every fork; proposal), or explicit calls in the template `isr.c`?
4. A trip while idle (outputs already off): error state too? Proposal: yes for overruns; no for a starvation that shedding fixed.
5. May the platform use `JSSD_FLOAT_Error_Code` (users may already use it), and with which code range?
   What should Error Reset do: clear a latched warning only, or also leave the error state (today only STOP does)?
6. Who reacts when the R5 is dead: the A53 (PR 3; FreeRTOS now, Linux ~2027), the PL (PR 4, block design), or both?
   Is "breakpoint while the outputs are on → outputs off" acceptable?
7. 100 kHz: the PL memory-type change first, or accept that the monitor trips with the template ISR at 100 kHz until then?
8. #132 proposes a `uz_error_handling` module: `set_error(code)` callable from the ISR, outputs off, later a PL error IP core.
   Should the ISR-safe error request of PR 1 be shaped as the first piece of it (API and code enum)?
9. Fix `ultrazohm_state_machine_set_error()` (9.2) in PR 1, or separately (PR 1b, proposal)?
10. Stage 2 throttle: in PR 1b, or only when someone needs it?

---

## 9. Found on the way

1. **The AXI Timebase WDT is already in develop's block design** (1eb1c4f1a, 2022-04-07), window mode, interrupt on
   `pl_ps_irq1` (ID 136). No software uses it; `wdt_reset` is unconnected. The exported XSA confirms both.
2. **`ultrazohm_state_machine_set_error()` runs the state-machine step in the caller's context**
   (`src/hw_init/uz_platform_state_machine.c:152`). Callers: the assert callback (`src/hw_init/uz_rpu_assert_configuration.c:19`)
   and JavaScope `My_Button_1` (`src/sw/ipc_ARM.c:268-269`), which runs in the ISR (`src/sw/javascope.c:187`).
   That races with the main loop's step. Worse: if the ISR hits the window between `switch_to_state()` (sets `event_handled = false`)
   and the next `*_entry()`, the `uz_assert(event_handled)` at `:355` fails. The assert callback then calls `set_error()` again,
   which asserts again: an unbounded recursion until the stack overflows.
3. The GPIO read-modify-write race between ISR and main loop (4.2). It already matters today through the `My_Button_1` path.
4. Aborts and undefined instructions leave the outputs on; assertions turn them off (1.3). A crash is less safe than an assert.
5. The JavaScope GUI has an error-code field and an Error Reset button, but the R5 side is not wired:
   `JSSD_FLOAT_Error_Code` points to zero, and `Error_Reset` is empty (`src/sw/ipc_ARM.c:300-302`).
6. The docs overstate the assertion callback (`docs/source/software/platform/assertions/assertions.rst:65`).
7. The template ISR does not fit a 10 µs period (1.5).
8. `uz_SystemTime` costs six PL reads, a 64-bit division and double math in every ISR; its uptime stops when the ISR stops.
9. The GUI STOP also needs the main loop (latched in the ISR, consumed in the main loop).
10. On rev05 the hardware STOP acts through the S3C even when the R5 starves. The R5 state machine then disagrees with the hardware;
    `docs/source/hardware/carrier_board/carrier_board_rev05/s3c.rst:107-113` already warns about such mismatches.
11. `src/include/isr.h:70` defines the clear-pending address of the control interrupt; nothing uses it.
