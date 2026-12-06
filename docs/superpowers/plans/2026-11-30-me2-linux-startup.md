# ME2 Linux Startup Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the recompiled ME2 bootstrap and connect its genuine startup events to the existing SDL loading screen.

**Architecture:** A native diagnostic runner hosts the generated ME2 module and verified CRT images using the reference runtime ABI. A separate SDL parent starts that runner only after its first paint and consumes bounded progress messages without waiting for the guest. A null D3D9 backend reports API entry, not a visible frame.

**Tech Stack:** Linux x86-64, C11/GCC, GNU Make, SDL2, existing static WebP playback, Python 3.10+ for tests.

**Spec:** `docs/superpowers/specs/2026-11-30-me2-linux-startup-design.md`

## Global Constraints

- Keep `reference/` and `game/` unchanged; no generated C, PE images, or log files in tracked source.
- Reuse the six-second WebP + WAV excerpt; full clip, renderer handoff, launcher redesign and Android are outside this implementation.
- No unsupported import or instruction may be reported as successful. Only a guest-originated event may be reported as ME2 reaching D3D9.
- No FFmpeg or dynamic libwebp in the player. No system package installation without consent. There is no Git repository to initialize or commit.

## Review Focus

- Wrong image paired with generated code → diagnostic before guest entry (`test_crc_mismatch`, task 1).
- Overlapping guest modules → reject before copying images (`test_overlap`, task 1).
- Guest fatal exit/no terminal event → window stays responsive and reports exit (`test_runner_exit_without_event`, task 2).
- Partial event from a child or oversized line → no crash or fabricated success (`test_fragmented_and_oversized_events`, task 2).
- D3D9 creation or non-display `Present` → overlay remains (`test_d3d9_is_not_first_frame`, task 2).

---

### Task 1: Build a diagnostic ME2 bootstrap

**Files:** Create `source/startup/runner.c`, `source/startup/modules.h`, `source/startup/modules.c`, `source/startup/events.h`, `source/startup/events.c`, `source/startup/Makefile`, and `tests/startup/test_runner.py`. If a reference dependency cannot be compiled independently of ME1, keep the minimal adaptation in `source/startup/`, documenting its donor path; never edit the donor.

**Interfaces:** `build/startup/me2-runner --game GAME --images GENERATED --docs STATE --events-fd FD [--verify-only]`. `GENERATED/{me2,crt,cpp}/` each has `module.c`, blocks of generated C and `image.bin`. Module prefixes are `me2`, `crt`, `cpp`. Protocol lines are UTF-8, newline terminated, at most 512 bytes including newline: `M2\tFILES\t<done>\t<total>`, `M2\tLIBS\t<done>\t<total>`, `M2\tENTRY`, `M2\tD3D9`, `M2\tERROR\t<single-line reason>`. Zero total means unknown; no `FIRST_PRESENT` producer on this backend. Keep stderr separate and preserve original diagnostics there.

- [ ] **Write tests.** `test_crc_mismatch`: synthetic module description with flipped bytes in its image; nonzero exit, `M2\tERROR` containing `CRC` and no `ENTRY`. `test_overlap`: synthetic module intervals `[0x400000,0x402000)` and `[0x401000,0x403000)`; nonzero exit mentioning overlap before any module-loaded progress. `test_verify_only_stops_before_entry`: fixture with valid image pairs; success, file counts stay within total, no `ENTRY` or `D3D9`.
- [ ] **Run red:** `make -C source/startup check-runner`; expected missing build target/runner. Compile these tests against synthetic `Module` tables; do not depend on game files for CI.
- [ ] **Build and bind.** Use `reference/runtime/rt.h` ABI, existing `rt_try_load_module`, `rt_expect_image_crc` and `hle_dll_attach`. Explicitly check all module sizes/intervals with widened arithmetic and preflight matching images before guest entry. Link the donor runtime dependencies as needed; do not use the ME1-specific `main_exe.c` entry point. In `--verify-only` do not run DllMain or the EXE. In normal mode set the ME2 command line and separate docs/state root, initialize HLE, attach CRT modules, then emit `ENTRY` just before `rt_call`. Emit `D3D9` only from the actual guest-facing `Direct3DCreate9` handler. Keep null graphics for this rubric; do not fabricate a frame, change the meaning of existing game calls, or replace arbitrary missing imports with success.
- [ ] **Run green:** `make -C source/startup check-runner`; expected synthetic suite passes. Verify that invalid image failures are diagnosed before guest execution.
- [ ] **Build and try the local game.** Reuse `/tmp/opencode/me2-recomp-final.SvlkR4Sw/out` as `GENERATED/me2` through an explicit link/staging path; regenerate only if unavailable. Generate the `crt` and `cpp` modules with `source/recomp/recomp.py` from `game/msvcr80.dll` and `game/msvcp80.dll`. Build with a bounded parallel job count, preserving build logs; confirm a native ELF. Run the real `--verify-only`, then run the normal diagnostic with a timeout, local writable state and separate event/stderr files. Record the highest event actually reached and the first observed blocking call, instruction, image, or build error. Do not treat missing-but-never-called imports as a blocker; if no real D3D9 event, report it as not reached. Do not expand into broad DLL implementation as part of this check.

### Task 2: Replace simulated status with real runner events

**Files:** Create `source/startup/child.h`, `source/startup/child.c`, `tests/startup/test_session.py`, `source/startup/README.md`; modify `source/loading/demo.c` and `source/loading/Makefile` to expose a separately named production-facing startup mode without changing demo behavior. Reuse `LoadingStatus`, `Media` and the approved visual layout.

**Interfaces:** `build/loading/me2-loading-start PACK WAV FONT --runner EXEC --game GAME --images GENERATED --docs STATE`; no loading simulation in this mode. Child status parser updates a `LoadingStatus` snapshot and observations (`entry_reached`, `d3d9_reached`, terminal error); stderr is retained under the supplied state directory. Never derive state from arbitrary stderr lines. Exit on window close terminates/reaps only the owned child. Fixed protocol is as in task 1.

- [ ] **Write tests.** Python `test_runner_exit_without_event` uses a synthetic worker which writes `ENTRY` then exits 23; assert reason with exit code and window still processes requested close. `test_fragmented_and_oversized_events` splits one valid `FILES` line across writes and follows it by an oversized line containing `D3D9`; assert valid update and no D3D9 observation. `test_d3d9_is_not_first_frame` sends D3D9 and an unrecognized null-present line then waits; assert D3D9 is separately noted, video keeps rendering and audio continues. `test_quit_reaps_stalled_child` closes during a synthetic child delay; assert the owned child is reaped and no unrelated PID is signalled. Tests can use a test-only timed close and SDL dummy; record transitions/metrics in structured output rather than matching incidental stderr.
- [ ] **Run red:** `make -C source/loading check-startup`; expected missing target/startup executable.
- [ ] **Implement parent.** Open and paint the SDL window first, then use `posix_spawn` with a pipe and separate stderr redirection. Set only the parent's read end nonblocking. Parse incrementally with bounded work per frame; discard an oversized line through its newline. Use `waitpid(..., WNOHANG)` while the window lives; on close signal the owned process and use a bounded TERM-to-KILL shutdown, then reap. Checked process status becomes a durable status message. Preserve concise renderer-independent counters, explicit unknown totals, and the original demo path. On `D3D9` record the milestone but neither stop media nor signal a first visible frame. On error stop playback without joining the media worker in the live event loop; keep the window and reason visible.
- [ ] **Run green:** `make -C source/loading check check-startup` with the same explicit `WEBP_ARCHIVE` and `WEBP_CFLAGS` as the prior stage; also run `make -C source/startup check-runner` and `PYTHONPATH=source/recomp python3 -m unittest discover -s tests -v`. Confirm all applicable tests pass; note any unavailable environment prerequisite.
- [ ] **Smoke-test and document.** Run the resulting startup window with the real runner and `/tmp/opencode/me2-loading-clip.F5Yk1N/packed/{loading.wpk,loading.wav}` on the local desktop, or say precisely which build/input condition prevents it. Record observed window, entry, D3D9 and visible-frame state separately. Document rerun commands and log location in `source/startup/README.md`. Keep the full clip and real renderer handoff for follow-up.
