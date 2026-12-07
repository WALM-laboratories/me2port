# ME2 Desktop Input Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans for inline implementation and independent review.

**Goal:** Deliver keyboard and mouse events to the game in the native ME2 window.

**Architecture:** Route window-owned SDL events through the existing guest UI and DirectInput bridge. Keep focus, pressed input and mouse mode on the SDL event thread; reuse the current loading-window handoff.

**Tech Stack:** C, SDL2, existing ME1 HLE interfaces.

**Spec:** [ME2 desktop input](../specs/2026-12-06-me2-desktop-input-design.md)

## Global Constraints

- Protect `game/` and `reference/`; no Git operations in this workspace.
- Preserve existing native window creation, handoff and close behavior.
- Verify real title/menu/gameplay separately from the input fixture and from startup-video presents.

## Review Focus

- Focus loss while keys or buttons are held; both left and right modifier keys held together.
- Stale events from the loader or another window, including release and repeat.
- Menu pointing in a letterboxed or high-DPI window and mouse look on focus/mode transitions.
- Neither a missing active guest window nor failure to enable relative mode may break normal SDL polling.

### Task 1: Route window input to the guest

**Files:** `source/startup/native_window.c`, `source/startup/runner.c` (test CLI), `tests/startup/test_native_window.py`.

**Interfaces:** Keep `int me2_window_poll(int timeout_ms)` unchanged. Consume existing `hle_ui_key`, `hle_ui_pointer`, `hle_ui_mouse_button`, `hle_ui_mouse_rel`, `hle_ui_wheel`, and `hle_ui_cursor`.

- [x] Add `--test-window-input` to drive events through the normal poll function with a real native window. Assert Space and left button set the corresponding Win32 async key down bits; losing focus clears both; a key from a different window and a held-key repeat after restoring focus leave state untouched. Assert the generic Shift state stays down until both Shift keys are released. Exercise suppression before loader handoff.
- [x] Build and run the fixture on X11. Expected RED: Space does not become pressed.
- [x] Add desktop key mapping from the ME1 donor, window/focus filtering, press tracking, relative motion for hidden guest cursor, and absolute pointing via the current renderer's frame geometry. With no valid viewport, use logical window dimensions. Route clicks and wheel and release prior presses on focus loss. Gate initial game input at the window handoff.
- [x] Rebuild and run the focused fixture on X11 and Wayland, existing native handoff tests, both production builds, and startup regressions. Independently review input ownership, fallback, and mode transitions.
- [x] Run the Vulkan media runner with an isolated game copy and state. Record whether the original title, menu, and gameplay can be reached and whether real input was sent; diagnose startup separately if earlier stages fail. The title/menu/gameplay acceptance milestone remains blocked by guest startup faults.

## Execution evidence

- The workspace is not a Git repository. The test/production rebuilds and evidence are isolated in `build/startup/desktop-input/`; the real runs reuse the isolated, writable game copy at `build/startup/me2-resume.dsiKCk/game`.
- RED `input-red.log`: Space missing in all four real-window fixture variants. RED `review-red.log`, `mouse-mode-red.log`, and `resize-red.log`: queued loader input leaked, mouse routing used a rejected mode, and the guest center moved after host resize before the next present.
- GREEN `native-final.log`: ten native window tests passed, including X11 and Wayland input, immediate DirectInput and Win32 async state, handoff queue filtering, rejected relative mode and same-batch focus recovery, and a real EGL viewport followed by resize. `startup-final.log`: 57 passed; `build-final.log` and `media-final.log`: both runners built, focused DLL and media tests passed.
- Ruling: preserve Win32 messages queued before a focus transition, in their original order, and release the held state. The SDL loader queue is cleared separately before game input is enabled. The keyboard focus event fixture checks polling and DirectInput; it does not assert per-frame guest message dequeue timing.
- `game-x11.XN30eV/game.log`: before the review fixes, real X11 Space/Enter presses and releases reached the HLE. Vulkan presented 677 startup-video frames and hit `004e5ed5` before verified title/menu. An earlier input-free X11 diagnostic failed with the same return PC and same guest object pointer. The targeted follow-up uses `probe-4e5ed5.py` against the reviewed-fix runtime.
- `dispatch-x11.WDoWmj/game.log`: after the fixes, Vulkan presented 712 startup-video frames. The first 12 recorded dispatches at `004e5ed5` succeeded; the eventual fault was at `00919206`, with a guest vptr value `0x300` at `1a55f91c` and a zero call target. That does not resolve `004e5ed5` or prove a shared cause. At `00919206`, the selected base `1a55f800` was loaded from `[05ad5270+0x1c]`; it differs from the original owner `180aaf00` (`EBX-0x11c`). The next useful evidence is who publishes that alternate owner and what the allocation contains then.
- `top-level.log`: all 32 top-level tests passed.
- `owner-x11.IubPBt/game.log`: `probe-4e5ed5.py --owner` recorded normal vptr replacement on observed objects, but did not hit the failing `00919206` branch. It instead reproduced `0093faf3`: `ECX=18061500`, `[ECX+0x120]=0`, with 654 frames shown. Generated code copies possible callback values through `008f76fe`, `008f7727`, `008f825b` and `0093f97b`; correlate those stores and their sources against the object involved in the fault before changing any callback behavior. The `004e5ed5` and `0093faf3` paths both involve a vtable `+0x148` call elsewhere in the observed code family, but shared object identity or cause is not established.
- `/tmp/opencode/me2-long-audio/game.log` (2026-12-06, sound enabled): Bink loaded `DSOUND.DLL`, created primary and 106496-byte secondary buffers, and `Play`ed them; the mixer reported 25.9 s DirectSound / 82.8 s total mixed. The run reached 192 shown frames and then faulted at `00919206` with `eax=00000300 ecx=1a3df91c edx=00000000 edi=05ab5280`, stack return `00919208` — the same zero-dispatch family as `dispatch-x11.WDoWmj`. The audio output itself is verified separately in [the audio plan](./2026-12-06-me2-audio-output.md).
