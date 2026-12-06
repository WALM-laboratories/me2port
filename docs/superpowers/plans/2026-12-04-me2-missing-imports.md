# ME2 Missing Imports Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Deliver working implementations for all 96 confirmed missing ME2 IAT imports in one update, including the dependencies needed to call them.

**Architecture:** Freeze the current production import inventory and measure the final inventory at the same loader boundary. Put each compatibility group in a local adapter or a validated PE32 guest module; exercise its exported behavior through guest ABI fixtures before the combined acceptance run.

**Tech Stack:** C11, POSIX/Linux, PE32→C recompiler, Python unittest, existing HLE runtime and graphics toolchain.

**Spec:** `docs/superpowers/specs/2026-12-04-me2-missing-imports-design.md`

## Global Constraints

- One update and one combined acceptance gate, not separate releases or approvals per library.
- `game/` and `reference/` remain unchanged; no Git operations. Keep original DLLs read-only, write generated images under `build/`.
- Scope: ordinary IAT imports and the dependencies needed to implement them. Record but do not count delay-load and dynamic `GetProcAddress` gaps as resolved.
- No placeholder exports or fake successes; test behavior, ABI and resource ownership. Use loopback for network tests and guest-only state for changes to local time and affinity.
- `FIRST_PRESENT` is a separate regression measurement, not a substitute for import coverage.

## Review Focus

- A missing last module or a new transitive import must fail the inventory gate (tasks 1 and 6).
- Guest handles, pointers, affinity masks, console records and `OVERLAPPED` are PE32 values, not host structs (tasks 2 and 3).
- A thread exit, stale handle or failed callback must not leave a queued message, socket operation or context attached to a reused object (task 3).
- A relocatable DLL with the correct export names can still fail initialization, callbacks or ownership tests (tasks 4 and 5).
- A host-only limit or absent backend must not be hidden by a fake success (tasks 2, 4 and 5).

### Task 1: Freeze and audit the production inventory

**Files:** `source/startup/{runner.c,events.c,events.h,adapt_runtime.py}`, new `tests/startup/{missing-imports-baseline.txt,test_import_audit.py}`.

**Interfaces:** `me2-runner --audit-imports --game GAME --images IMAGES --docs STATE --events-fd FD` loads and registers every manifest module, stops before guest entry and DLL attachment, and lists missing imports through `ME1_LIST_MISSING=1`. The event `M2\tIMPORT_AUDIT\tMODULES\n` certifies that all expected images were loaded; `MODULES` is the loaded count in decimal. Baseline keys are lowercased DLL name plus original symbol or `#ordinal`.

- [ ] Freeze the 96 unique rows from `/tmp/opencode/me2-import-baseline.fCgtMO/current.txt`, independently reproducible from `build/startup/table-provenance/iat.log`; map each key to exactly one task below.
- [ ] Add runner and parser fixtures: a one-module inventory with the wrong count is rejected; a duplicate request contributes one key; a novel transitive key is reported; `ENTRY` is absent from a successful audit. Run `python3 -m unittest discover -s tests/startup -p test_import_audit.py -v`; expect the new CLI/audit tests to fail.
- [ ] Factor module loading from guest attachment without changing normal startup order. Emit the completion event only after the final successful load. Keep the current HLE resolver authoritative for each row and record the exact runner and image hashes with the integration audit.
- [ ] Rerun the tests and a real audit; expect all existing modules and exactly the frozen 96 keys before any compatibility changes. If an install has extra modules, require its own audit evidence rather than accepting a shortened list.

### Task 2: Kernel and miscellaneous system APIs (31 keys)

**Files:** `source/startup/{adapt_runtime.py,Makefile}`, new `source/startup/{kernel_compat.inc,system_compat.inc}`, `tests/startup/test_import_audit.py`, test-only dispatch in `source/startup/runner.c`.

**Interfaces:** Register all 25 `KERNEL32.dll` keys, `_getdrives`, `Netbios`, `ReportFault`, `InternetGetConnectedState`, `CryptProtectData` and `CryptUnprotectData`. Use `void handler(CPU *)` with per-export argument count and the existing shared guest handle, memory and last-error interfaces. CRT `_getdrives` uses cdecl guest calling conventions.

- [ ] Write `test_kernel_compat` to verify: pipe bytes survive `PeekNamedPipe` and then read back; invalid handles fail; protection changes report the old protection and restore it; affinity round-trips within the virtual mask; guest time change leaves host time unmodified; console peek preserves records and UTF-16 read consumes the correct count. Add table cases for date/locale, path/volume, memory, heap, code page, beep/debug/fatal status. Invoke fatal behavior in a fixture subprocess. Add `test_system_compat`: declared guest drive mask, no-adapter NCB behavior, connectivity flags, diagnostic report status, and protect/unprotect with entropy mismatch and tamper rejection. Run the new tests and expect missing HLE/behavior failures.
- [ ] Implement the adapters in the owning HLE translation units. Share one descriptor table with file operations; use virtual-memory metadata and its readers for protection, not raw host-pointer `mprotect`; wire console operations to the guest console state. For local DPAPI-style persistence use an established authenticated crypto backend and a private per-user key, with guest `LocalFree` ownership of outputs; test persisted data in a separate runner invocation. Record unsupported flags or absent devices according to the real API contract, not as success.
- [ ] Rerun `make -C source/startup check-runner` and the audit. Expect all 31 rows gone, including both crypto APIs; keep successful ABI and negative cases in the test suite.

### Task 3: USER32, IMM32 and Winsock (32 keys)

**Files:** `source/startup/{adapt_runtime.py,user32_compat.inc,winsock_events.inc,Makefile}`, new `source/startup/{imm32_compat.inc,winsock_compat.inc}`, test-only dispatch in `source/startup/runner.c` and `tests/startup/test_import_audit.py`.

**Interfaces:** Register all eight USER32/IMM32 keys and all 24 WS2_32/WSOCK32 keys from the frozen baseline. Share guest socket state between named and ordinal aliases and the existing WSA event functions; share window/message queue and guest input-context state with existing handlers. Correct prerequisite stubs (`WSAStartup`, socket open/close, `ImmCreateContext`, `ImmGetContext`) where behavioral tests depend on them.

- [ ] Add `test_window_and_ime_compat`: title updates only its owning window, text follows the guest ANSI code page, posting to a live thread reaches that queue, invalid IDs fail, context association returns the previous context, and destroyed context is unusable. Add `test_winsock_loopback`: TCP and UDP echo, named/ordinal alias equivalence, select and resolver guest layouts, byte order, ioctl, pending-to-completed receive, and close waking pending work without completing against a recycled handle. Run tests and expect unresolved/placeholder failures.
- [ ] Implement using virtual window/queue/IME objects and POSIX sockets behind guest handles; no host IME/window hooks. Use stable PE32 structure layouts, thread-local Winsock error mapping and completion/event semantics; fixture tests use loopback only.
- [ ] Rerun `make -C source/startup check-runner` and the audit. Expect all 32 rows gone, with the old Winsock event regressions still passing.

### Task 4: D3DX9 and D3DX10 (7 keys)

**Files:** `source/startup/{instrument_d3d.py,modules.c,Makefile}`, new `source/startup/d3dx_compat.inc`, `tests/startup/test_import_audit.py` and new graphics fixture sources under `tests/startup/fixtures/`.

**Interfaces:** The four D3DX9 keys and three D3DX10 keys use the Windows x86 signatures and guest COM buffer/reflection vtables. A guest module, if selected, provides the exact named exports via the normal loader; an HLE backend provides equivalent outputs through the existing `CPU *` call path.

- [ ] Add `test_d3dx_compat`: compile one valid and one invalid shader, preprocess macros/includes via guest callback, disassemble known bytecode, exercise `D3DXDebugMute` old-state return, probe D3DX10 version match/mismatch, compile from counted bytes and reflect a known input and constant. Assert diagnostics and bounds on errors and that `Release` frees the output at refcount zero. Expect the new fixtures to fail before the adapters are wired.
- [ ] Prove the existing `game/d3dx9_39.dll` can be loaded at a non-overlapping guest base: validate relocation, transitive imports and the compile/disassemble fixtures. Do not select it just because the exports exist. Probe a compatible local D3DX10 compiler/reflection backend against the same fixtures, including the PE32 COM ABI. If none works, record the exact capability gap and do not add an external dependency without approval.
- [ ] Wire the verified routes into the loader/adapters. Rerun the D3DX fixtures and audit: expect all seven rows gone and no new missing dependency row. Preserve existing D3DX9 handshake and matrix tests.

### Task 5: NVTT and Bink (26 keys)

**Files:** `source/startup/{modules.c,adapt_runtime.py,Makefile}`, new `tools/startup/prepare_compat_dlls.py` if using the PE32 path, `tests/startup/test_import_audit.py`, new media/texture fixture sources under `tests/startup/fixtures/`.

**Interfaces:** 25 existing decorated NVTT names retain x86 `thiscall`; Bink exposes `_BinkSetPan@12` as x86 stdcall. Verified implementations may use guest DLLs recompiled outside `game/`; test via game-style guest calls, not native C++ objects passed directly to PE32 callers.

- [ ] Add `test_nvtt_compat`: create/destroy all four objects, build an input with mipmaps and selected compression format, validate DDS output/pixels and callback byte counts, exercise error callback with invalid layout. Add `test_bink_pan`: open a real local fixture to obtain a valid guest handle, set pan and verify the audio routing/state, then close; invalid handles do not alter another object. Run the tests and expect failures on the existing inventory and Bink stub.
- [ ] Prove the `nvtt.dll` and `binkw32.dll` routes with a non-overlapping relocation, complete transitive audit, correct initialization and export/ABI fixtures. Verify the NVTT CPU path and CUDA selection on supported/unsupported systems without reporting fake acceleration. If the guest DLL routes fail, choose validated compatible backends with explicit ABI adapters; do not pretend a null Bink handle has pan state.
- [ ] Wire the working modules/adapters; rerun the tests and audit. Expect all 26 rows gone, no new unresolved transitive import and valid ownership across callback tests.

### Task 6: One combined acceptance run

**Files:** `tests/startup/test_import_audit.py`, `source/startup/README.md`, this plan's execution record.

**Interfaces:** Consumes tasks 1–5, including the audit completion event, frozen sorted keys, fixtures and the pinned module set. The acceptance result records resolved/verified counts separately from the game run.

- [ ] Add `test_production_import_acceptance`: fail for any unresolved key (including new transitive ones), missing image or missing behavioral fixture. Prove the gate detects a deliberately incomplete audit fixture without modifying production files.
- [ ] Run `make -C source/startup all check-runner`, `make -C source/loading check check-startup`, `PYTHONPATH=source/recomp python3 -m unittest discover -s tests -v`, the native window tests and the production audit with the same images used for the compatibility run. Expected: all tests green, zero unresolved IAT keys, all 96 behavioral cases covered; report failures by name rather than declaring completion.
- [ ] Run `RUNNER=build/startup/me2-runner ATTEMPTS=3 MIN_CLEAN=2 bash tests/startup/first-present.sh` independently; report first frames, fault count and timeout outcomes separately. Update the startup README with dependencies and the audit invocation. No commits or Git operations.
