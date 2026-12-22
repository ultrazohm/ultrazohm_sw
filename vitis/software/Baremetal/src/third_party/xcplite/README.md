# XCPlite engine (third-party code)

XCP protocol layer of the R5 XCP slave, taken from Vector's XCPlite:

- Upstream: <https://github.com/vectorgrp/XCPlite>
- Version: V2.3.4, commit `1ba743f` ("Dev 2.3.4 (#147)", 2026-11-11), files from `src/` and `inc/`
- License: MIT, see `LICENSE` in this folder

This folder is third-party code. It keeps the upstream coding style and is
not checked against the UltraZohm coding rules (the CI static code check
skips `third_party/`). The UltraZohm side of the XCP slave is in
`Baremetal/src/uz/uz_xcp/`; see the XCP pages of the documentation.

## Changes against upstream

Only the R5 configuration is UltraZohm code:

- `xcplib_r5_cfg.h`: all engine options of the R5 and the hooks into `uz_xcp`.

The following upstream files carry small changes, each marked `UZ patch`
(or `UltraZohm` / `UZ:` for the platform selection) in the source:

| File | Change |
| --- | --- |
| `xcplib_cfg.h` | includes `xcplib_r5_cfg.h` at the end |
| `dbg_print.h` | the print function of the messages is `DBG_PRINT_FUNCTION` (default `printf`); the R5 sets `uz_printf` |
| `platform.h` | `SNPRINTF` may be predefined; the R5 uses `uz_xcp_snprintf()` from `uz/uz_xcp` |
| `platform.h` | `_BAREMETAL` platform for the R5 (selected by `ARMR5`): C11 atomics, IRQ-masking mutex |
| `xcpappl.c` | `_BAREMETAL` accepted as a platform, address base 0 like FreeRTOS; the whole file only with `UZ_XCP_ENABLE` (`shared/uz_logging_path.h`) |
| `xcp_cfg.h` | `XCP_ENABLE_DYN_ADDRESSING` only without `OPTION_DISABLE_DYN_ADDRESSING`; `XCP_ENABLE_DAQ_ADDREXT` only without `OPTION_DISABLE_DAQ_ADDREXT` (one address extension per DAQ list) |
| `xcptl_cfg.h` | `XCPTL_MAX_DTO_SIZE` and `XCPTL_MAX_SEGMENT_SIZE` may be predefined |
| `xcplite.c` | range check of every MTA access (`XCP_ENABLE_MTA_RANGE_CHECK`), write check hook `XCP_MTA_WRITE_CHECK`, 8-byte write hook `XCP_WRITE64`, size check and limit of `BUILD_CHECKSUM`, `XcpGetDaqEventLoad()`, the DAQ start hook `XCP_DAQ_START_CHECK` and the hook `XCP_DAQ_LOST` for the ODTs skipped after a refused DTO (an upstream candidate); in the DAQ copy loop no checks per ODT entry and per DAQ list, and entries of 1, 2, 4 or 8 aligned bytes copied with a constant size instead of a `memcpy()` call (both upstream candidates); the whole file only with `UZ_XCP_ENABLE` |
| `xcplite.h` | prototype of `XcpGetDaqEventLoad()` |

All other files are unchanged upstream files.

## Files that are not copied

The folder holds only the upstream files the R5 build reads: `xcplite.c`,
`xcpappl.c` and the headers they include with the options of
`xcplib_r5_cfg.h` (check with the `.d` files of a build). Not copied:

- `util.c`, `queue32.c` and the Ethernet transport sources: not used, the
  queue and the transport layer are in `uz_xcp_transport.c`.
- `xcplib.h`, `a2l.h`, `a2l_writer.h`, `util.h`, `xcpethserver.h`,
  `xcplib_rtos_cfg.h`: the application interface with the A2L generator, and
  the configuration of other platforms. Nothing in the R5 build includes them.
- `cal.h`, `shm.h`, `persistence.h`, `xcpethtl.h`: `xcplite.c` and `xcplite.h`
  include them only with `OPTION_CAL_SEGMENTS`, `OPTION_SHM_MODE`,
  `OPTION_ENABLE_PERSISTENCE` or `XCPTL_ENABLE_MULTICAST`, which are off.
  Whoever switches one of these on has to copy the header from upstream.

## Known issues

- `-Wall` reports nine `-Wformat` warnings in `XcpPrintCmd()`, `XcpPrintRes()`
  and `XcpPrintDaqList()`: `uint32_t` printed with `%u`, which is
  `unsigned long` with newlib. These functions are not linked at
  `OPTION_FIXED_DBG_LEVEL` 1. The fix (`PRIu32` from `<inttypes.h>`)
  belongs upstream.

## Taking over a newer release

1. Copy the files of this folder from the new upstream release (`src/`). If
   the build then misses a header, copy it as well and add it here.
2. Apply the changes of the table again; the `UZ patch` comments in the old
   files show the exact places.
3. Check that the engine only references libc and functions of `uz_xcp`
   (hooks, platform, queue and transport layer; `nm -u` on the objects), and compare the configuration
   (`-dM -E` of `xcplite.c`) with the old one. A new direct call of `printf()`,
   `snprintf()` or `malloc()` would bring the C library's stdio back: the R5
   ELF must not contain `_vfprintf_r` or `_malloc_r`.
4. Run the functional checks and a DAQ stress run on the hardware.
