# ME2 First Window Presentation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Play the full loading clip and hide it only when a real game frame is successfully submitted for window presentation.

**Architecture:** Add a one-shot event from the donor renderer's real Linux window paths. Keep child supervision independent of SDL window visibility.

**Tech Stack:** SDL2, EGL/GLES, Vulkan, C11, Python unittest, GNU Make, offline FFmpeg/WebP packaging.

**Spec:** `docs/superpowers/specs/2026-11-30-me2-first-present-design.md`

## Global Constraints

- Linux first. No runtime FFmpeg, no edits to `game/` or `reference/`, no fake visible frame, and no work on pre-device startup blockers in this milestone.

## Review Focus

- Never switch on creation of D3D9, guest `Present`, an offscreen path, or a failed window presentation.
- Ignore duplicate or out-of-order events and do not hide a pending startup error.
- Hiding the overlay must not terminate or orphan the owned game process.
- Preserve sane manual close behavior and report child failure before handoff.
- Clearly distinguish a simulated protocol event from a verified real game frame.

### Task 1: Real presentation event

**Files:** `source/startup/{events.c,events.h,instrument_d3d.py,Makefile}` and `tests/startup/test_runner.py`.

- [ ] Test that calling `startup_first_present(void)` twice on a runner event pipe emits exactly one `M2\tFIRST_PRESENT\n`. Run `make -C source/startup check-runner` before adding the implementation; expect a missing handler.
- [ ] Implement the one-shot event and build-local hooks for the Linux real window path: call after successful `eglSwapBuffers` on the window surface, and after `VK_SUCCESS` / `VK_SUBOPTIMAL_KHR` from real-window `vkQueuePresentKHR`. Verify anchors fail on a donor mismatch and Make tracks donor-header dependencies. No hook in `CreateDevice`, HLE `Present`, offscreen rendering, or null paths.
- [ ] Rerun runner tests and native build; verify real `--verify-only` emits no `FIRST_PRESENT`.

### Task 2: SDL handoff and full clip

**Files:** `source/startup/{child.c,child.h}`, `source/loading/{demo.c,README.md}`, `tests/startup/test_session.py`.

- [ ] Add process-fixture cases: `ENTRY` and `D3D9` keep video running; `FIRST_PRESENT` before `D3D9` does not hide; `FIRST_PRESENT` after `D3D9` hides once and the child remains alive until its normal exit; errors before handoff remain visible. Run `make -C source/loading check-startup` with configured `WEBP_ARCHIVE`/`WEBP_CFLAGS`; expect the real-frame fixture to fail before implementation.
- [ ] Track `first_present` on the child protocol. In the SDL loop stop audio/video and hide (do not close/terminate) the loader window once, continue draining/reaping until the game exits, and keep the existing manual close behavior before handoff. Replace the constant `visible_frame=0` diagnostic with the observed transition.
- [ ] Package all video frames as 1280×720 WebP at 24 fps with matching 48 kHz stereo S16LE PCM WAV under `build/loading/full/` (offline FFmpeg only). Verify header frame count, duration and sample count; smoke-test the full package in the SDL launcher. Document the launch command.
- [ ] Run root Python, runner and SDL checks. Run a bounded real game smoke; if it never presents, report handoff as tested with fixtures but not with a real ME2 frame. Preserve logs.
