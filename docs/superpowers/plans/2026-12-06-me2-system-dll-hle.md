# ME2 System DLL HLE Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** ME2 and PhysXCore successfully load and call their observed DirectDraw and NT thread-query dependencies.

**Architecture:** Keep Windows DLL identity in the guest loader and route explicitly implemented exports to the existing HLE dispatcher. Use the runner's graphics and guest-thread data as the backing state, without running Wine's system DLLs inside the recompiled guest.

**Tech Stack:** C, x86 stdcall, adapted runner sources, GNU Make.

**Spec:** [Verified runtime contract](../../../build/startup/dll-recomp/runtime-report.md)

## Global Constraints

- No placeholder exports or fake success. Report unsupported functions as unsupported.
- Preserve existing `RtlUnwind`, PhysXDevice and both production runner modes.
- Keep `game/` and `reference/` unchanged. No Git in this workspace.

## Review Focus

- Module lookup by case-insensitive basename and full guest path; reject unknown exports by name/ordinal.
- Thread query: bad handles, class and buffer size; optional return-length pointer; real guest thread state.
- DirectDraw: COM ABI and ownership, optional outputs, callback cancellation, actual ME2 consumer outputs.
- Capture any still-missing unrelated modules separately; do not turn optional vendor DLL probes into successes.

### Task 1: Resolve ntdll and execute the real PhysXCore thread query

- [x] Add a red fixture that uses the actual guest `LoadLibraryA/W` and `GetProcAddress`; require the query export and execute it with the observed class 0, current-thread pseudo-handle and 28-byte result. Exercise the generated PhysXCore load helper and query consumers independently. Verify LastError/status and stack, guest PID/TID/TEB and length, failures, multiple guest threads, and existing `RtlUnwind` routing. Use a disposable Win32 fixture to establish disputed compatibility details.
- [x] In `source/startup/adapt_runtime.py` and focused compatibility code, provide a module-backed `ntdll.dll` HLE identity and the precise x86 `NtQueryInformationThread` contract. Reuse loader and thread state; route existing `RtlUnwind` to its present handler and verify static import precedence. Expose a reusable path for named HLE module exports in Task 2 without taking on generic Wine runtime work.
- [x] Run the focused fixture and standard/media build and startup tests. Record exact commands and review independently before Task 2. See [Task 1 evidence](../../../build/startup/system-dll-hle/task-1-report.md), including the limit of the static precedence check.
- [x] Reuse the same named-module registry for `dsound.dll`, exposing `DirectSoundCreate`/`DirectSoundCreate8` and ordinals 1/11 to Bink's dynamic loader. Evidence and the audio regression fixture are in [the audio plan](./2026-12-06-me2-audio-output.md).

### Task 2: Resolve DirectDraw and execute the real ME2 video-memory probe

- [ ] Add a red fixture starting with `LoadLibraryW` and both named exports; cover the real ME2 helper, both documented output fields and failure branches, DD7/DD2 interface ownership, optional out parameters and enumeration continuation/cancel.
- [ ] Register a scoped `ddraw.dll` HLE module with `DirectDrawCreateEx` and `DirectDrawEnumerateExA`, backed by meaningful guest adapter data. Keep API behavior consistent with the currently configured graphics backend and state.
- [ ] Build/test both modes, run the focused consumer and media regression checks, compare import audit, and run bounded clean-state startup if feasible to show which calls succeeded and which dependencies remain unresolved. Review independently.
