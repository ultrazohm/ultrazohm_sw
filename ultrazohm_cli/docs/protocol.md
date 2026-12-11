# Current JavaScope protocol and local API v3

## Evidence and scope

Baseline: repository commit `6b04d018fc11898247ef8c4ce3dc6fde7adaecca`.
The adapter targets this firmware, without changing Baremetal or FreeRTOS.

Authoritative sources, relative to the repository root:

- `vitis/software/shared/APU_RPU_shared.h`: shared-memory sample and command structs; `JS_CHANNELS` streaming channels (40 in this checkout).
- `vitis/software/Baremetal/src/include/javascope.h`: observable, slow-data and button enums; commented GUI labels.
- `vitis/software/Baremetal/src/sw/javascope.c`: actual pointer assignments, slow-data rotation, shared memory and IPI.
- `vitis/software/Baremetal/src/sw/ipc_ARM.c`: command dispatch and status bits.
- `vitis/software/Baremetal/src/hw_init/uz_platform_state_machine.c`: enable/stop transitions, physical inputs and LEDs.
- `vitis/software/FreeRTOS/main.h`, `defines.h`, `sw/ethernet.c`, `sw/isr.c`: framing, TCP ownership, queues and command delivery.
- `javascope/src/UZ_GUI/Transmitter.java`, `SendController.java`, `Start.java`: Java encoding, receive geometry, idle replies and command scheduling.
- `JavascopeHeaderParser.java`, `ReceiveController.java`, `ScopeRingBuffer.java`: local names, slow-data decoding, derived time, logging and GUI history.

Other JavaScope components include generated Swing views/forms and image assets, ParameterID extensions for custom firmware, build/NetBeans files, the Dash offline DataViewer and historical HTML/Python experiments, CSV conversion, MATLAB plotting, and lifecheck analysis.
They do not define an additional device wire protocol.
ParameterID names used by the GUI are absent from the current firmware enum; they are not advertised as supported device operations here.

Historical branch references were inspected through available local Git refs:

- `origin/feature/javascope_python`, `299760539fdfe977bd117b0b9ded3e0cebb2ace8`: `uz_scope`, `uz_scope2`, and `uz_scopec`.
  The Python protocol correctly separates column-major frames and command encoding.
  Its client includes ACK pacing and reconnect logic, but its comment that TCP commands must not coalesce reflects the old test server, not a TCP guarantee.
  This implementation handles stream fragmentation and never automatically replays control commands.
- `origin/feature/javascope_more_channels`, `52f3b97147d9b0323046315123211c4cf67e3ab7`: experimental 1000-channel/80-sample geometry and different firmware structs.
  That layout is incompatible with current firmware.
  The channel count here is read from `JS_CHANNELS` of the checkout headers (1..64); the frame layout itself is unchanged.

## Transport

Device: TCP port **1000**, little-endian; no handshake, authentication, protocol version, length prefix, magic, checksum, sequence number, or device schema.
The latest accepted client replaces the previous client.
Never run JavaScope and the ultrazohm-cli process against the same device simultaneously.
A new connection purges queued samples and control commands but does not reset selected signal pointers or send-field values in the R5.

Host to device: exactly **8 bytes per command**, repeated in a TCP byte stream.

| Offset | Type | Meaning |
|---|---|---|
| 0 | uint32 LE | Command ID |
| 4 | IEEE-754 float32 LE | Command value, including observable selection IDs |

Examples: stop is `03 00 00 00 00 00 00 00`; select lifecheck into CH1 is `c9 00 00 00 00 00 40 40`.
The eight-byte all-zero command is a no-op.
Commands can span TCP reads or multiple commands can share one read.

FreeRTOS accumulates trailing bytes and queues all complete commands in a 256-entry queue.
A full queue drops commands with a UART diagnostic only.
The A53 IPI ISR consumes at most one command per invocation and sends an explicit no-op if empty.
R5 reads the response and calls `ipc_Control_func`.
There is no per-command acknowledgment, rejection response or variable readback.
TCP success means bytes were accepted by the host socket, not applied by R5.
Do not blindly retry enable, button or set operations after a timeout.

Device to host: `4 + (C + 2) * S * 4` bytes for C = `JS_CHANNELS` and S = `JS_SAMPLES_PER_PACKET`; **2524 bytes** with the checked-in C = 40 and S = 15 (1324 bytes for older 20-channel firmware).
All arrays are column-major, not interleaved rows.

| Byte offset | Type/count | Meaning |
|---|---|---|
| 0 | uint32 | Status of the last sample in the frame |
| 4 | float32[15] | Slow-data content |
| 64 | float32[C][15] | CH1 through CH*C* |
| 64 + 60 C | float32[15] | Slow-data IDs, numerically encoded integers (2464 for C = 40) |

The channel mapping may specify a different samples-per-packet value when that matches `JS_SAMPLES_PER_PACKET` of the deployed firmware.
Its channel count must equal `JS_CHANNELS` of the deployed firmware; generate the mapping from the same checkout that was flashed.
There is no reliable automatic geometry negotiation; a mismatch fails on the slow-ID check.
Invalid slow IDs cause acquisition to fail rather than attempt speculative resynchronization.

The firmware queues up to 1,000,000 samples.
On overflow it purges the backlog and discards any pending transmit buffer; if a partial frame was already sent, this can break framing.
The host can reject implausible slow IDs but cannot prove alignment or detect every gap.
A future firmware header is needed for strong integrity guarantees.
No host-only layer can repair this limitation.

## Commands and meaning

| ID | Name | Current effect |
|---|---|---|
| 0 | GUI_BTN_ZEROVALUE | No-op; also historically called zero ACK |
| 1 | Enable_System | Set one-shot system-enable request |
| 2 | Enable_Control | Set one-shot control-enable request |
| 3 | Stop | Set one-shot stop request |
| 4..23 | Set_Send_Field_1..20 | Write float to `data->av.snd_fld[1..20]` |
| 24 | My_Button_1 | Request error state |
| 25 | My_Button_2 | User LED on |
| 26 | My_Button_3 | User LED off |
| 27..31 | My_Button_4..8 | Empty cases in current firmware |
| 32 | Error_Reset | Empty case in current firmware |
| 33..200 | Appended Set_Send_Field_21.. / My_Button_9.. | Optional firmware extension, see below |
| 201..200+C | Channel selection | Set CH1..*C* pointer using float observable index |
| 65535 | Startup sentinel | Ignored |
| Other | Unknown | Ignored by current default case |

**Error_Reset is 32, not 33.**
Its enum index follows eight buttons after the 20 send fields.
Neither ID performs a reset in the current firmware.

The number of send fields and user buttons is not fixed by the CLI: it counts the `Set_Send_Field_N` and `My_Button_N` entries of `enum gui_button_mapping`.
They must be numbered consecutively from 1; a gap is an error.
IDs are the enum positions, so firmware that needs more appends the new entries after `Error_Reset` to keep the IDs above unchanged.
Every command ID must stay below `JS_SELECT_CHANNEL_FIRST_ID` (201).
The `SND_FLD_*` section must then list exactly one name per send field, and present `SND_LABELS_*` / `MYBUTTONS_LABELS_*` sections exactly one entry per send field / button.
Only buttons 1..8 have feedback bits in the status word.

Enable system transitions idle → running; enable control is accepted only when already in running, after its entry action.
Running state enables power electronics but the running LED indicates **control** state.
Stop takes priority over enables and returns to idle, including from error.
Physical stop/error conditions also participate.
These are requests, not synchronous transitions.
A caller must not infer enable-system completion from a blinking ready LED.

`set_variable(name, value)` resolves only registered writable send fields.
Arbitrary C variable access, memory writes, observable writes and variable readback are unsupported.
Actual send-field meaning depends on application firmware; the supplied channel mapping deliberately uses `send_field_1` etc., not invented speed/torque aliases.
Aliases may be added explicitly to a copied channel mapping.

`set_observable(name, channel)` selects a read-only observable into a **1-based** streaming channel.
It does not set the measured value.
Names accept the exact `JSO_...` identifier or the suffix.
IDs come from the deployed header/channel mapping.
The control API accepts integer channel numbers and resolves observable names to integer firmware IDs.

## Signals and status

Run `ultrazohm_cli channel-mapping` in the checkout for the current numeric enum tables.
Enum membership alone does not imply that a pointer has been assigned.
All fast and slow pointers start at a shared zero value; all selected channels initially point to zero.

Assigned fast IDs: 1..16 and 20.
In particular, `JSO_theta_mech` (4) is assigned, while distinct `JSO_Theta_mech` (21) is not.
IDs 17..19 and 21..28 return zero in the checked-in implementation.
Assigned slow IDs: 1, 2, 3, 5, 8, 9, 10, 11, 12.
Other slow slots, including Error_Code (7) and torque (13), return zero.
Slow IDs rotate once per sample from zero through 16.
Sparse measurements are not simultaneous values; the logger preserves one ID/value pair per sample.

Status bits 0..3: Ready, Running, Error, User LEDs.
Bits 4..11 carry custom button feedback; bit 12 is the external logging trigger.
Develop firmware leaves optional feedback hooks to application code.
The separate firmware-status feature uses `uz_javascope_set_status_bit()` helpers and explicit default clearing.
ParameterID GUI extensions inspect bits 13..19 that current firmware does not set.
With firmware from `feature/baremetal_encode_uz_status`, bits 31:30 encode the explicit platform state: `00` idle, `01` running (system enabled), `10` control (control enabled), `11` error.
There is no validity flag.
Baremetal samples the state when copying status into the outgoing JavaScope data; LED bits retain their existing behavior, including Ready blinking.
JavaScope reads all 32 bits unsigned into a `long`, masks individual indicator bits, and displays all 32 bits in its binary status label.
The new field does not change its indicators.
ultrazohm-cli/Python status exposes `state.platform_state` as `idle`, `running`, `control`, or `error`, alongside the raw `state.status`.
The active channel mapping supplies these labels through `platform_state.values`, indexed by `(status & mask) >> shift` using `platform_state.mask` and `platform_state.shift`.
The default mask is 3221225472 (`0xC0000000`), the shift is 30, and codes 0..3 name the four states.
It is null before the first frame and after disconnection, and always null for legacy header mappings.
For modern firmware while connected it describes the latest received frame, not a command acknowledgment or proof of fresh data.
Status is sampled only once per frame and must not be treated as per-sample transition timing.

`lifecheck` is ISR interrupt counter modulo 1000, not a transport sequence.
`time` is a derived host sample index times a **configured** sample period.
It is not a hardware timestamp and compresses unknown device-side gaps.
Packet arrival rate is not a trustworthy measurement clock.

## Zero ACK policy

JavaScope normally writes one queued command or all-zero command after a frame.
`sendZeroAckCommand=0` suppresses idle zero replies; it does not suppress actual commands.
The current FreeRTOS worker ultrazohm-cli processes receive and transmit independently and **does not require** application zero ACKs.
These are unrelated to TCP ACKs.

API `send_ack(true)` enables one background no-op per complete received frame; `false` disables them.
User commands are sent immediately through a serialized writer regardless of this setting.
Enabling from off also sends one immediate zero to resume a legacy peer that is waiting.
The setting belongs to the persistent ultrazohm-cli process, survives ultrazohm-cli exit and lasts until shutdown.
Default: off for this firmware.

## Versioned local API

ultrazohm-cli and native Python bindings call the same Rust control client.
The local transport is newline-terminated JSON over persistent loopback TCP connections: a client may send any number of requests on one connection, strictly one at a time, and receives each reply before sending the next.
Requests are limited to 64 KiB; JSON replies (including Arrow headers) are limited to 8 MiB.
The ultrazohm-cli process returns `response_too_large` before transmission when a reply exceeds its limit.
No Arrow body is sent after a rejected header, so the persistent connection remains aligned.
Every message is one JSON envelope.
A request names the operation in `op` and its arguments in `args` (omit `args` or pass `{}` for operations without arguments); `id` is chosen by the client and echoed in the reply.
A successful reply carries `ok: true` and the operation's `result`; a failed one carries `ok: false` and `error: {code, message}`.
The DataViewer control API (default endpoint `127.0.0.1:19741`) uses the same envelope with its own `version` (2) and an additional `token`.
API version 4 is required; any other version is rejected with code `unsupported_version` and the connection is closed.
`read_data` replies additionally carry a length-delimited binary Arrow body after the JSON header line, as specified below.
The endpoint is restricted to numeric loopback addresses and has no multi-user authentication.
Local users with access to it can control the attached device; remote/cloud control requires a separate authenticated boundary.

```json
{"version":4,"id":7,"op":"set_variable","args":{"name":"send_field_1","value":12.5}}
```

Success: `{"version":4,"id":7,"ok":true,"result":{"outcome":"sent_unconfirmed","logging":{...}}}` for wire commands, or outcome `applied_locally` for local operations such as `connect`, ACK policy and logging control (`shutdown` replies with `shutdown_requested`, `deferred`, `service_id` and the `outcome` of its device Stop).
Errors: `{"version":4,"id":7,"ok":false,"error":{"code":"not_connected","message":"..."}}`; failures without a more specific code use `operation_failed`.
The ultrazohm-cli exits nonzero and Python raises `RuntimeError` with the same `code` attribute; Python methods return the reply's `result`.

Every command that reaches execution is appended to `commands.jsonl` with the `command` (operation name and arguments, as `{"op": ..., ...}`) and an `outcome`: `sent_unconfirmed` (with the `wire` command), `applied_locally`, `rejected` (with `error` and `code`; nothing was written to the device), or `write_failed` (with `error`; the socket write failed after validation, so the device state is unknown).
Reads are not audited, and requests canceled by Stop before execution never reach the audit.

Error codes:

| Code | Meaning |
|---|---|
| `cursor_expired` | A `since` cursor belongs to another run/source/generation or its position left the retained range; restart without a cursor |
| `canceled_by_stop` | A queued device command was superseded by Stop before execution |
| `not_connected` | The operation needs a device connection |
| `busy` | Too many concurrent data queries or clients; retry later |
| `shutting_down` | The ultrazohm-cli process is shutting down |
| `session_replaced` | A queued command's acquisition session was replaced (flash) before execution |
| `unknown_job` | The firmware job is unknown or no longer retained |
| `unsupported_version` | The request uses another API version |
| `response_too_large` | The reply exceeds the 8 MiB limit; request a smaller page |
| `operation_failed` | Any other failure; see `message` |

The Python client also sets a code for requests that got no reply, so callers never need to match error text:

| Code | Meaning |
|---|---|
| `connection_refused` | No ultrazohm-cli process listens at the endpoint (stopped or not yet started) |
| `timeout` | The ultrazohm-cli process did not reply in time |
| `transport` | Any other socket failure, for example a connection closed mid-reply |

Status returns counters, last status word, ACK policy, terminal error, `software_version` (also in `run.json` and `ultrazohm_cli --version`) and `logging.fast` / `logging.slow` with phase, Parquet path and recording error.
It also reports `configuration_revision`, which changes whenever the catalog or the requested observables may have changed (new session, connect, `set_observable`): pollers refresh `catalog` and `observables` only when it differs, so steady-state polling is a single `status` request.
`firmware_available` is re-evaluated at most every five seconds and after each firmware job.
Operations: firmware, jobs, job, connect, status, catalog, observables, recordings_page, data_info, read_data, stop, enable_system, enable_control, set_variable, set_observable, button, send_ack, start_logging, stop_logging, pause_logging, resume_logging, shutdown, owned_shutdown.
The four logging operations take an optional `stream` field (`"fast"`, the default, or `"slow"`).
Error_Reset is not an operation because its firmware case is empty; the ultrazohm-cli `error-reset` command explains this locally.
Unknown operations/fields and unsupported versions fail without sending bytes.

Each connection is served by its own worker; commands from all connections execute sequentially on the ultrazohm-cli process owner, which wakes as soon as a request is queued.
There are at most 64 connected clients (an excess connection receives a `busy` error and is closed) and four concurrent data queries.
Idle connections stay open until the client or ultrazohm-cli process closes them; a request that has started must complete within two seconds.
Clients drop a connection after any transport error and reconnect on the next request; only read-only operations (status, catalog, observables, recordings, recordings_page, data_info, read_data) are retried automatically, never device commands.

A complete, validated `stop` request cancels the device commands still queued (enable_system, enable_control, set_variable, set_observable, button and earlier stop) and becomes the next command to execute, ahead of everything still queued.
Queued reads, logging control and shutdown keep their order behind it.
Canceled callers receive `ok:false` with code `canceled_by_stop`.
An already executing command finishes first.
Requests completed after Stop enter the queue normally.
Stop is therefore a cancellation boundary for device commands, not a persistent interlock against new enable commands.
Do not automatically retry canceled commands.
The GUI also cancels its own pending commands and terminates its managed measurement script before sending Stop on a separate connection; independently launched scripts remain responsible for handling cancellation.

`stop` affects the device; `shutdown` requests acquisition shutdown; the logger drains, merges Parquet segments and optionally exports CSV before the ultrazohm-cli process exits.
A recording whose writer or export fails enters phase `failed` with its error; acquisition, device control and the other stream continue.
Errors remain attached to each recording even after logging restarts, and any failed recording makes the ultrazohm-cli process exit unsuccessfully with the `end` section of `run.json` reporting the failure.
Shutdown sends device Stop before finalization.
Loss of the client connection is not an emergency stop.
No automatic reconnect/replay occurs; a new ultrazohm-cli process run starts new metadata and new log files.

## Explicit recording control

Connection alone does not log.
`start_logging` starts fast data; `{"op":"start_logging","stream":"slow"}` starts slow data.
Each requires the session output directory configured at startup.
Matching stop operations detach their stream and finalize in the background.
Replies include current logging states.
Wait for `complete`; `shutdown` / Python `close()` waits for all finalizers.
Files are numbered on each restart, never appended or overwritten.
Fast and slow starts/stops are independent.

`set_observable` fails locally with "setting observable is not possible when logging is active; stop fast and slow logging first" whenever either stream is recording or paused.
No device command is sent.
`set_variable` and ordinary device control remain allowed.
Stopping the device is independent of stopping acquisition or either logger.

## Channel assignment query

`{"version":4,"id":1,"op":"observables"}` returns `channels`, an ordered array of one object per streaming channel with `channel` (1..C, C = `JS_CHANNELS` of the firmware), `name`, `id`, and `state`.
Known entries use the canonical name and ID from the active channel mapping with state `sent_unconfirmed`.
Untouched channels have null name/ID and state `unknown`.
The reply includes `source: "service_requested_assignments"` and `device_readback: false`.
It reads only ultrazohm-cli process state; there is no legacy firmware readback command.
Each connection applies the runtime profile's initial channels before becoming ready; unspecified channels start unknown.
Only successful socket writes for accepted selections update it, never rejected requests.

## Configuration files and startup selection

`--profile` loads runtime `schema_version: 1`, name, configured sample period, and `initial_channels` (1-based channel keys to observable names).
`--channel-mapping` loads firmware `api_version: 1`, mapping name, repository name/commit, channel count, samples per packet, numeric ID maps, the `javascope` presentation metadata, `legacy_javascope_header`, and a `platform_state` object (null for legacy firmware headers). All of these fields are required.
Its mask must select two adjacent bits at shift 0..30, and its `values` object must name all four codes (`"0"` through `"3"`) with nonempty strings.
Invalid mappings are rejected before device access.
Both flags also exist as Python constructor arguments `profile` and `channel_mapping`.
The standard profile is embedded; firmware mappings are generated from checkout headers when omitted.
Outside the checkout, use `--repo PATH` to select a firmware checkout or `--channel-mapping PATH` to use a saved mapping.

The standard profile proposes 20 named observables for slots 1–20.
Names resolve against the selected firmware mapping, and unavailable built-in defaults are skipped.
All channel/name pairs are validated before device access.
Connection initialization emits their ordinary 201..220 wire commands in channel order before accepting API commands.
Successful writes populate `observables`, increment command counters, and appear as `initial_channels` events in the audit.
No enable or logging operation is implicit.
Writes remain unconfirmed; there is no device-side mapping acknowledgment or guaranteed backlog-clearing delay.
A custom empty initial map opts out, and partial maps leave other slots untouched.
Repository provenance is user-supplied mapping metadata, not device discovery.

## Connection lifecycle

Without `serve --device IP:PORT`, the control endpoint starts offline.
The request `{"version":4,"id":1,"op":"connect","args":{"ip":"192.168.1.233","port":1000}}` opens the device connection and applies configured initial observables.
ultrazohm-cli and Python helpers supply these defaults; the JSON operation requires both fields.
IP must be numeric IPv4/IPv6 and port must be 1..65535.
A failed attempt returns an error and leaves the ultrazohm-cli process available for another attempt.
Connecting again while already connected is rejected.
After a successful connection, transport failure retains the existing behavior: terminate acquisition and finalize logs.

`status.state.connected` indicates transport connection state; `state.device` is null until connected and then retains the device address.
Before connecting, `observables` reports unknown assignments, and device commands and logging starts are rejected.
ACK policy can be configured offline and takes effect on connection.
The ultrazohm-cli process reserves the output directory at startup, even offline.
`run.json` contains the optional startup device; later connection requests are in `commands.jsonl`, and the `end` section of `run.json` includes the final device address.
Sample time starts with acquisition, excluding time spent waiting offline.

## Generating a mapping from firmware headers

`create-json-from-javascope-h` reads the repository's `javascope.h` enum sections and commented visualization configuration, `javascope_status.h` platform-state masks/codes, and the shared/FreeRTOS packet-size constants.
It emits the same channel-mapping schema consumed by `--channel-mapping` and Python `channel_mapping`.
By default the output is `artifacts/channel_mappings/javascope.json` beneath the repository root; `--repo` and `--output` override discovery and destination.
Unsupported expressions and ambiguous names are errors.
Existing output is not touched on parse/validation failure.
See the README for supported header syntax.

### JavaScope presentation metadata in mapping JSON

Generated mappings also contain an optional `javascope` object.
Existing `observables`, `slow_signals`, `commands`, and `variables` retain their names and numeric IDs.
Presentation metadata references those identifiers, not command numbers copied into labels:

| Member | Header source | Representation |
| --- | --- | --- |
| `send_fields` | `SND_FLD_*`, `SND_LABELS_*` | One ordered object per `Set_Send_Field_N` command (20 in the standard firmware): `slot` (1–N), `command` (`Set_Send_Field_N`), `label`, `unit` |
| `buttons` | `MYBUTTONS_LABELS_*` | One ordered object per `My_Button_N` command (8 in the standard firmware): `slot` (1–N), `command` (`My_Button_N`), `label` |
| `receive_fields` | `RCV_FLD_*`, `RCV_LABELS_*`, `SLOWDAT_DISPLAY_*` | 20 ordered objects: `slot` (1–20), `label`, `unit`, `signal` (canonical `JSSD_*` identifier) |
| `unused_slow_data_display` | Historical 21st `SLOWDAT_DISPLAY_*` entry | Optional array retaining the extra signal that JavaScope ignores |
| `slow_signal_types` | `JSSD_*` identifiers | Map from each identifier to `float32` or `uint32` |

For example, a receive field can be represented as:

```json
{"slot": 1, "label": "MotorSpeed", "unit": "RPM", "signal": "JSSD_FLOAT_speed"}
```

The zero/end section markers are excluded from display slots.
Text follows JavaScope's `COMPACT_TEXT` rules: inline comments and whitespace are removed, as are trailing commas/semicolons and `=0`.
Duplicate display captions are allowed; send-field names still must be unique because they are also variable names.
Units such as `-` are preserved verbatim after normalization.

Slow display references are resolved using JavaScope's normalization (removing `JSSD_`, `FLOAT_`, and `INT_`).
This resolves the historical `JSSD_FLOAT_ZEROVALUE` display entry to `JSSD_ZEROVALUE`.
Unknown or ambiguous references are errors.
Identifiers containing `FLOAT_` select float32 bit interpretation; other slow values are unsigned 32-bit words, matching JavaScope.
These are interpretation hints only; this metadata does not change acquisition or the existing slow-data API's value representation.

Entirely absent optional display sections yield `null` captions, units, or signal assignments.
`SND_FLD_*` remains required for the variable mapping.
Present sections require unique, correctly ordered markers and the documented entry count.
The slow display section accepts 20 or the historical 21 entries.
Unlike JavaScope's UI fallbacks for malformed sections, generation fails rather than silently substituting labels or signals.

Readers require `javascope` and validate it against the command/variable/slow-signal tables.
The runtime profile and ultrazohm-cli process catalog expose this metadata.
The DataViewer uses button captions in its Control pane, falling back to User N when absent.
Metadata does not establish device readback.
Generation requires no device connection.

## Range queries and recording backend handles

The local API adds `recordings_page`, `data_info` and `read_data`.
`data_info` takes `source: {"stream":"fast"|"slow", "recording":null|positive_integer}`.
Null selects the recent RAM ring; a number selects a recording, including pending data and older indexed chunks.
`recordings_page` lists the sources of this acquisition session page by page, including recordings whose initialization failed.
The ultrazohm-cli `recordings` command and Python `Client.recordings()` collect all pages.
Raw clients send `{"op":"recordings_page","args":{"cursor":null,"limit":100}}` and pass each `next_cursor` unchanged until it is null.
Limits must be 1..1000; pages also obey a byte budget.
The first page fixes the recording membership; recordings created later are included in the next listing.
Metadata within each page reflects its read time.
A cursor belongs to one acquisition session and fails with `cursor_expired` after session replacement.
Their metadata includes an `error` string; one failed recording does not prevent listing or reading the others.

```json
{"version":4,"id":2,"op":"read_data","args":{"query":{"source":{"stream":"fast","recording":1},"selection":{"kind":"range","start":100,"stop":200},"channels":["JSO_lifecheck"]}}}
```

Selection alternatives are `{"kind":"tail","count":500}` and `{"kind":"since","cursor":null,"limit":10000}`.
Range positions are absolute sample positions, half-open (acquisition positions for live data, contiguous recorded-row positions for recordings).
A since response returns an opaque cursor containing run/source/generation identity and the next position.
Supply that object unchanged on the next since call.
Expired or mismatched cursors fail with code `cursor_expired`.
A source with no samples returns an empty page and an unset cursor position.

Success returns a JSON reply whose `result` has `info`, `cursor`, actual `start`/`stop`, `rows`, `arrow_bytes`, and `mapping_confirmed:false`, followed by exactly that many bytes of Arrow IPC.
The 128 MiB body cap and ordinary JSON-only errors apply.
`info` contains available accepted range, `persisted_stop`, `complete`, schema/layout, and nominal sample period.
Pending data is part of a recording's available range before flush.
Read failures return an error without terminating acquisition.
Recording metadata remains available before backend initialization completes; sample queries require an initialized backend.
`error`, when present, retains the recording's failure.
`complete` describes backend completion; an export can fail after the backend has completed, in which case the metadata also has `error`.

Slow range queries preserve one original slow ID/value update per received sample; wide slow Parquet/CSV exports are a distinct derived representation.
Durable `*.recording.json` handles identify the backend, schema, ordered immutable chunks (one merged file after a completed recording) and successfully committed ranges.
They remain readable independently of ultrazohm-cli process finalization and require no device connection.
`status` reports a recording's `handle` once its index file exists, shortly after logging starts; until then it is null.

### ultrazohm-cli process catalog

`catalog` returns `{profile, device_readback: false}`.
`profile` contains the validated firmware mapping and runtime settings loaded by this ultrazohm-cli process: observable, slow-signal, variable and command names/IDs, channel geometry, initial assignments, nominal sample period and platform-state decoding.
Native DataViewers use it to populate selectors instead of maintaining a second mapping.
It is ultrazohm-cli process configuration, not firmware readback.
Python: `Client.catalog()`; ultrazohm-cli: `ultrazohm_cli catalog`.

### Unified shutdown

`shutdown` sends device Stop when connected, then ends acquisition, finalizes all active recordings, and exits the ultrazohm-cli process.
The reply acknowledges acceptance, not completed finalization.
Process exit and the `end` section of `run.json` report completion/failure.
Ctrl-C, interactive EOF, and embedded `Acquisition.close()` use the same cleanup sequence.
A Stop transmission failure is recorded; logging still finalizes.

### Paused recordings

`pause_logging` and `resume_logging` transition a stream (default fast) between `recording` and `paused`; `"stream":"slow"` affects only slow logging.
Invalid transitions return an error.
Pausing keeps the recording handle open and skips future frames at a frame boundary; accepted frames still drain normally.
Stop/shutdown also finalize paused recordings.
The schema cannot change while paused.
Live acquisition is unaffected.

Recording ranges/cursors address contiguous recorded rows (first position remains anchored at the first accepted acquisition position).
Live ranges address acquisition samples.
Data info and durable recording info include `position_basis` (`recorded_samples` or `acquisition_samples`); durable handles without it are rejected.
Timestamps retain omitted intervals.

### Legacy JavaScope headers

When `javascope_status.h` is absent, mapping generation sets `"legacy_javascope_header": true` and `"platform_state": null`.
Commands, streaming, and logging remain available; ultrazohm-cli process status returns `state.platform_state: null`, shown as **unavailable** by the DataViewer.
The raw status word is retained.
An existing but invalid status header is an error, not a legacy fallback.
Modern mappings set the marker to `false` and include the state mask and codes.

This describes the headers used to generate the mapping, not detected firmware capabilities.
Always generate from headers matching the programmed firmware.

## Firmware jobs (API v3)

`firmware` accepts `action` (`generate`, `build`, `build-clean`, or `flash`), `request_id`, optional numeric `device` address:port, and `no_reconnect` (default false).
It returns a `job` with `id`, `request_id`, `action`, `phase`, `state`, and `result`.
Identical requests with a retained request ID return the existing job; conflicting reuse fails.
`jobs` lists retained jobs.
`job` accepts `id` and a byte `offset` (default zero), and returns `job`, `log`, and `next_offset`.
Poll until the job is complete and the log is drained.
Job states are `running`, `succeeded`, and `failed`; completed results include `ok` and an error on failure.

The ultrazohm-cli process remains reachable while flash replaces its acquisition session.
Status exposes `service_id`, `session_id`, `device_target`, `repository`, `firmware_available`, `active_job`, `configuration_valid`, `lifecycle`, and `shutting_down`.
Queued session mutations can fail with `session_replaced`; clients must refresh their catalog and cursors.
Flash runs separate `build` and `programming` stages under one workspace lock.
The ultrazohm-cli process checks the captured headers after building and again after programming.
A build failure never starts programming or sends commands using the proposed mapping; the old connected session already received Stop before the build.
After successful programming with unchanged headers, cleanup can use the captured new mapping even if session reconstruction fails.
A partial programming failure or changed headers leaves the running firmware unknown: the job fails explicitly and no network Stop is guessed.
Inspect the hardware and retry programming with verified inputs.
Shutdown waits for programming and, when its mapping is known, bounded Stop delivery.

### Process ownership guard

A launcher supplies a unique `serve --launch-id ID` and verifies that status reports that ID as `service_id` before treating the process as owned.
Without a supplied ID, the ultrazohm-cli process generates its own identifier.
IDs distinguish ultrazohm-cli process lifetimes; they are not authentication credentials.

Automatic owner cleanup sends `{"op":"owned_shutdown","service_id":"ID"}`.
The ultrazohm-cli process compares the expected ID before setting shutdown flags or sending Stop.
A mismatch fails without shutdown side effects.
Explicit operator shutdown continues to use `{"op":"shutdown"}` for both attached and owned ultrazohm-cli processes.

Shutdown replies include `service_id`, identifying the ultrazohm-cli process that accepted the request.
Clients must match this identity before using an owned process exit to confirm finalization.
Both ordinary and guarded shutdown requests survive acquisition session replacement.
