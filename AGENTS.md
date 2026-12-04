# UltraZohm

Zynq UltraScale+ rapid control prototyping for power electronics and drives: Vivado/Vitis 2022.2, C on the R5 (bare-metal, `vitis/software/Baremetal`) and A53 (FreeRTOS, `vitis/software/FreeRTOS`), VHDL, Sphinx docs (`docs/`), and `ultrazohm_cli/` to build, program and record. Developers use Windows and Ubuntu.

## Working with the user

- If something is unclear, ask first: all questions in one message, numbered, options lettered (1a, 1b …), recommended option first and marked "(recommended)".
- Before implementing, list every new concept (module, public function, config define, error scheme, concurrency mechanism) for me to accept or strike.
- After I answer, summarize the plan and wait for my go.
- Challenge requests and rules that look wrong.
- Answer briefly: result first, then evidence (file link, log line, number with unit). Separate measured from inferred; say what you did not build, run or test.
- File references are clickable Markdown links relative to the workspace root: [uz_SystemTime.c:30](vitis/software/Baremetal/src/uz/uz_SystemTime/uz_SystemTime.c#L30), ranges as `#L30-L32`. Check the path exists.

## Making changes

- First read the module's public interface, callers and tests, and follow the closest comparable implementation (units, naming, assertions, configuration); where it breaks the coding rules, the rules win.
- In the same change, update callers, tests, examples, Doxygen and the RST page. Generators must keep user edits across reruns.
- One shared implementation per function, one owner per resource. Use the existing drivers and HAL, also in exception handlers; no raw `Xil_In32`/`Xil_Out32`.
- Delete code and scripts your change makes obsolete, completely: no reserved slots, compatibility readers or dev-only diagnostics, profiling or debug hooks left in production paths. Build only what is needed now.
- Verify through the normal entry point, with checks that could expose the likely mistake (a second configuration, both signs, boundary values) on representative data. Build, run the tests and, once the board is handed over, flash it and check with the CLI, ILAs or memory reads. Leave the user only what you can't check, with the shortest steps and the expected result.
- Debugging: reproduce the reported input, compare expected with observed, and question the test as well as the code (units, signs, boundaries).

## Hardware safety

- The board is shared with the user and other agents: use it only after the user hands it over.
- A power stage may be connected: each `enable-system`, `enable-control`, `button` or `set-variable` needs the user's approval. `stop` is always allowed.
- `flash` resets the system and reloads the workspace bitstream.

## Tools

- CLI: `.\uz.ps1 cli prerelease -- <args>` (Linux: `./uz cli prerelease -- <args>`); see `--help` and `ultrazohm_cli/README.md`.
- Xilinx tools are not on PATH. Default install: `C:\Xilinx\<Vitis|Vivado>\2022.2`, `/tools/Xilinx/<Vitis|Vivado>/2022.2`.
- Ceedling, cppcheck/MISRA and the docs build (`cd docs && make docs`, warnings fail) run in the devcontainer and CI. Use CI's commands, also to reproduce CI failures; say if you can't run them. Add no new cppcheck findings.

## Pitfalls

- With the Vitis IDE open on the workspace, Vitis steps (first build, added or removed files, `build-clean`, `generate`) fail with `Invalid Workspace`; ask the user to close the IDE.
- Run `generate` only if `vitis/workspace` is missing or broken.
- ISRs: no blocking, delay or print calls; on the A53 use the `*FromISR` APIs. Don't hard-code the ISR rate (configurable, typically 10–100 kHz): use `Global_Data.av.isr_samplerate_s` or the measured `uz_SystemTime_GetIsrPeriodInUs()`.

## Conventions and git

- Coding rules and style: `docs/source/software/software_development_guidlines/` (sic); there is no formatter config.
- Docs: fit the existing structure; draw Mermaid top-to-bottom.
- Keep edits to `vitis/software/Baremetal/src/uz/uz_global_configuration.h` unstaged unless the task is about that file.
- Don't hand-edit Vivado outputs (`vivado/project/`, `vivado/build.tcl`, `vivado/bd/zusys.tcl`, the XSA); change the design in Vivado and export it as in `docs/source/guide/vivado_framework/vivado_build_tcl.rst`.
- Check `.gitattributes` (Git LFS) before adding a binary.
- Branches and PRs: `docs/source/guide/project_structure/contribution_workflow.rst`. PR titles go verbatim into `CHANGELOG.md`; don't edit that file. Label issues and PRs. One concept per PR; split independent fixes. In the PR description, don't list routine checks that passed (Ceedling, build, cppcheck, docs build); CI shows them.
