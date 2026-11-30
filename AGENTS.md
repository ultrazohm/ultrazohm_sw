# UltraZohm

Zynq UltraScale+ rapid control prototyping for power electronics and drives: Vivado/Vitis 2022.2, C on the R5 (bare-metal, `vitis/software/Baremetal`) and A53 (FreeRTOS, `vitis/software/FreeRTOS`), VHDL, Sphinx docs (`docs/`), and `ultrazohm_cli/` for building, programming and recording. Developers use Windows and Ubuntu.

## Working with the user

- If the task is unclear, ask before you start, several questions at once if needed, with numbered options and your recommendation first. Know what the user will do with the result (test bench, comparison with the old version, regeneration) and make it work for that, not just compile.
- For large changes, changes across modules, public `uz_*` interfaces, Vivado/IP cores or hardware: inspect first, then propose a plan. Otherwise make the smallest change; report unrelated issues instead of fixing them.
- Challenge requests that look wrong (control design, timing, numerics, units, physical limits) and propose an alternative.
- Reply results first, then the evidence (`file:line`, log line, CSV).

## Making changes

- Reuse before you add: follow the closest existing module, driver, test or docs page.
- Update callers, unit tests, Doxygen and the RST page in the same change. Also test a non-default configuration or boundary case; generators must keep user edits across reruns.
- Avoid duplicates: if several front ends or modules need the same function, they call one shared implementation, and every resource has exactly one owner. Delete obsolete code paths and scripts rather than add new ones next to them. Build only what is needed now.
- Verify yourself: build, run the tests and, once the board is handed over, flash it and check with the CLI, ILAs or memory reads. Hand the user only what you can't check, with the steps and the expected result.
- Separate measured from inferred; give numbers with units, from representative data and hardware.

## Hardware safety

- The board is shared with user and other agents. Use it only after user hands it over.
- A power stage may be connected: `enable-system`, `enable-control`, `button` and `set-variable` need the user's approval for each command. `stop` is always allowed.
- `flash` resets the system and reloads the workspace bitstream.

## Tools

- CLI: `.\uz.ps1 cli prerelease -- <args>` (Linux: `./uz cli prerelease -- <args>`); see `--help` and `ultrazohm_cli/README.md`.
- Xilinx tools are not on PATH. Default install: `C:\Xilinx\<Vitis|Vivado>\2022.2`, `/tools/Xilinx/<Vitis|Vivado>/2022.2`.
- Ceedling unit tests, cppcheck/MISRA and the docs build (`cd docs && make docs`, warnings fail) run in the devcontainer and CI. Use CI's commands and reproduce its failures locally; if you can't, say so. Add no new cppcheck findings.

## Pitfalls

- With the Vitis IDE open on the workspace, steps that need Vitis (first build, added or removed files, `build-clean`, `generate`) fail with `Invalid Workspace`; ask the user to close the IDE.
- Run `generate` only if `vitis/workspace` is missing or broken.
- ISRs: no blocking, delay or print calls; on the A53 use the `*FromISR` APIs. Don't hard-code the ISR rate (configurable, 10–100 kHz): use `Global_Data.av.isr_samplerate_s` or the measured `uz_SystemTime_GetIsrPeriodInUs()`.

## Conventions and git

- Coding rules and style: `docs/source/software/software_development_guidlines/` (sic). There is no formatter config.
- Docs: fit the existing structure; draw Mermaid top-to-bottom.
- Keep edits to `vitis/software/Baremetal/src/uz/uz_global_configuration.h` unstaged unless the task is about that file.
- Don't hand-edit Vivado outputs (`vivado/project/`, `vivado/build.tcl`, `vivado/bd/zusys.tcl`, the XSA): change the design in Vivado and export it as in `docs/source/guide/vivado_framework/vivado_build_tcl.rst`.
- Check `.gitattributes` (Git LFS) before adding a binary.
- Branches and PRs: `docs/source/guide/project_structure/contribution_workflow.rst`. PR titles go verbatim into `CHANGELOG.md`; don't edit that file. Label issue and PR.
