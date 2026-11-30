# UltraZohm

Zynq UltraScale+ rapid control prototyping platform for power electronics and drives: Vivado/Vitis 2022.2, C (R5 bare-metal in `vitis/software/Baremetal`, A53 FreeRTOS in `vitis/software/FreeRTOS`), VHDL, Sphinx docs in `docs/`, and `ultrazohm-cli` in `ultrazohm_cli/` for building, programming and data acquisition. Developers use Windows or Linux (Ubuntu).

## Working with the user

- Agree a plan before large changes or any work on hardware. Ask about scope before changes that span modules, change a public `uz_*` interface, touch Vivado/IP cores or affect hardware; otherwise make the smallest change and mention unrelated issues instead of fixing them.
- Challenge the engineering: if a request looks wrong (control design, timing budget, numerics, units, physical limits), say so and propose an alternative first.
- Separate what you built, ran or measured from what you inferred; give numbers with units; say when a step was skipped or a tool was missing.
- Reply results first, then the evidence (`file:line`, log line, CSV). Keep it short; ask one question at a time.

## Hardware safety

- The board is shared: program it, talk to it or read its ILAs only after the user hands it over.
- A power stage may be connected: send `enable-system`, `enable-control`, `button` or `set-variable` only after the user approves that command. `stop` is always allowed.
- `flash` resets the system and reloads the workspace bitstream. If the user loaded another bitstream (for example an ILA build), ask first.

## Tools

- Run the CLI as `.\uz.ps1 cli prerelease -- <args>` (Linux: `./uz cli prerelease -- <args>`); see `--help` and `ultrazohm_cli/README.md`. To change the CLI itself, see the Development section there.
- Xilinx tools are not on PATH. Default install folders: `C:\Xilinx\<Vitis|Vivado>\2022.2` (Windows), `/tools/Xilinx/<Vitis|Vivado>/2022.2` (Linux). If the CLI can't find XSCT, ask the user.
- Unit tests (Ceedling), cppcheck/MISRA and the docs build (`cd docs && make docs`, warnings fail) run in the devcontainer and in CI. If you can't run them locally, say so. Add no new cppcheck findings in files you change.

## Pitfalls

- Windows PowerShell: don't redirect stderr of `.\uz.ps1` (`2>$null`, `2>&1`), the launcher then exits 1 although the command ran. Quote comma lists: `'a,b'`.
- After deleting a source file, use `build-clean`: `build` doesn't relink, so the deleted code stays in the ELF.
- While the Vitis IDE has the workspace open, steps that need Vitis (first build, added or removed files, `build-clean`, `generate`) fail with `Invalid Workspace`; ask the user to close the IDE.
- `generate` only when `vitis/workspace` is missing or broken, or after a new XSA; empty it first with `git clean -fdX vitis/workspace`.
- If a CLI service is running (the DataViewer starts one), drop `--local` so jobs run in that service.
- The A53 FreeRTOS BSP needs the `portMEMORY_BARRIER` patch (`tcl_scripts/vitis_patch_UltraZohm_freertos_bsp.tcl`). Regenerating the BSP in the IDE drops it.
- ISR code: no blocking, delay or print calls; in A53 FreeRTOS ISRs use the `*FromISR` APIs. The ISR frequency is configurable (10–100 kHz typical): derive timing from `uz_global_configuration.h`, don't hard-code it.

## Conventions and git

- Coding rules: `docs/source/software/software_development_guidlines/` (sic). No formatter: K&R, braces on every control statement, tabs.
- Docs: fit into the existing structure, draw Mermaid top-to-bottom.
- Leave edits to `vitis/software/Baremetal/src/uz/uz_global_configuration.h` unstaged unless the task is about that file.
- Don't edit generated files: `vivado/_build.tcl`, `vivado/build.tcl`, `vivado/bd/_zusys.tcl`, `vivado/bd/zusys.tcl`, `vivado/project/**`, `vitis/vivado_exported_xsa/zusys_wrapper.xsa`.
- Check `.gitattributes` (Git LFS) before adding a binary.
- Branching and PRs: `docs/source/guide/project_structure/contribution_workflow.rst`. PR titles go verbatim into `CHANGELOG.md`; don't edit that file.
