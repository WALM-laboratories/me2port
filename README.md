# Mass Effect 2 Linux port — source snapshot for patch contributors

## Start here

This is the x86 PE-to-C port of a specific 32-bit Mass Effect 2 build. The archive has the full generated **C source** of `MassEffect2.exe` and 15 DLL modules, as well as the editable recompiler, Linux runner, donor runtime, tests, and observed traces. It does not contain Windows EXE/DLL binaries, guest `image.bin` files, saves or game assets. The generated tree stays at its real project-relative path, `build/startup/images/`. `MANIFEST.sha256` records the exact snapshot for patching.

| Area | Open first |
|---|---|
| Architecture and prior decisions | [`INPUT.md`](INPUT.md), [`source/startup/README.md`](source/startup/README.md) |
| Editable Linux runner, HLE and loader | `source/startup/runner.c`, `modules.c`, `adapt_runtime.py`, `system_dlls.inc`, `ntdll_compat.inc`, and the related `.inc` files |
| Guest C generation | [`source/recomp/README.md`](source/recomp/README.md), `source/recomp/recomp.py`, `fpsse.py`, `ehscan.py`, `pefile_min.py` |
| Graphics/audio/runtime implementation | `reference/runtime/hle_d3d9.c`, `hle_d3d9_vk.h`, `hle_d3d9_gl.h`, `hle_al.c`, `hle_sys.c`, `hle_thread.c`, and `source/startup/instrument_d3d.py` |
| Generated EXE/DLL symbol and import map | [`MODULES.tsv`](MODULES.tsv), then `build/startup/images/<prefix>/{module.c,funcs.h,imports.json,code_*.c}` |
| Test entry points | `tests/`, `source/startup/Makefile`, and `source/loading/Makefile` |

`reference/` is the donor baseline. The port normally makes donor adaptations in `source/startup/`, and changes x86 translation in `source/recomp/`. Do not patch emitted `code_*.c` for the real fix: use it to identify the guest instruction, then patch its owning layer. `BUILD` artifacts and source paths in retained diagnostics refer to the original host; use equivalent paths in the extracted tree. `handoff-evidence/` contains relocated standalone logs from the private fixtures.

## Where work stands

### Highest priority: intermittent late null call

The media runner reached `FIRST_PRESENT` and showed **801 frames** via Vulkan, then exited 3. The first guest return on the fault stack is `00919208`, so the instruction is `00919206: call edx`. At the call, `EDX=0`, `EAX=0x300`, `ECX=0x1a3ef91c` and `EDI=0x133f5280`. The generated code for `00919020` does `object = [EDI+0x1c]`, `ECX = object+0x11c`, `EAX = [ECX]`, `EDX = [EAX+0x10]`; this implies `object=0x1a3ef800` for that run. It does not establish who wrote `0x300` or whether the object was still valid.

- [`build/startup/resumed-present.FGFh0C/game.log`](build/startup/resumed-present.FGFh0C/game.log), lines 179–199: complete fault register/stack and presentation report.
- [`build/startup/resumed-vsync.Ixyuj5/game.log`](build/startup/resumed-vsync.Ixyuj5/game.log): a separate run loads `ntdll.dll`, shows 796 frames, then faults at **`0093FAF3`** (return `0093FAF5`). That instruction calls the value loaded from `[ECX+0x120]`; do not conflate it with the vtable path above.
- [`build/startup/resumed-dual-call.PGQmpa/game.log`](build/startup/resumed-dual-call.PGQmpa/game.log): diagnostic run reached at least frame 861 and the late D3D9 probe without logging either fault before the deadline. It does not close either crash.
- `code_052.c`: `008F7DC2` is an earlier dispatch in the call chain. `code_054.c`: `00919020` and `00919206`. `code_055.c`: `0093FAE0` and `0093FAF3`. `build/startup/dispatch-919206/build_probe.py` is an earlier scratch instrumentation recipe; do not copy it into production or assume its old WebP path exists.
- [`build/startup/resumed-lldb.lbpbwT/lldb.log`](build/startup/resumed-lldb.lbpbwT/lldb.log): snapshots show initialization progressed between 38 and 50 seconds. [`build/startup/wine-title-coverage/README.md`](build/startup/wine-title-coverage/README.md): original reaches the title under Wine; the sampled trace does not cover every call and is not a matched observation of either failing leaf.

**Good first contribution:** a small diagnostic patch that distinguishes an invalid object selected by the caller, a valid object whose field was overwritten, and a guest memory/translation mismatch. Capture actual loaded values, writer PC, thread, and lifetime where possible. If proposing a production fix, cite the first divergent value and include a regression. Do not skip a call or invent a return value to make the crash disappear.

### DLLs and remaining integration

- `PhysXDevice.dll`: registered from its generated guest image; real game load logged at `13700000`, process attach succeeded, and the headless fixture executes its PhysXCore consumer paths. Vendor-driver branches are unverified.
- `ntdll.dll`: the source snapshot contains the scoped Linux HLE implementation for `NtQueryInformationThread` and preserves `RtlUnwind`. The private fixture executes both generated PhysXCore consumers in both build modes. Latest fix round adds deterministic checks for a cancellation while inside DLL detach and nested attach. The **latest fix round was tested privately; independent re-review and a fresh full-game run of that revision were not recorded at packaging time**. See [`build/startup/system-dll-hle/task-1-report.md`](build/startup/system-dll-hle/task-1-report.md) and `handoff-evidence/ntdll/`.
- `ddraw.dll`: generated Wine DLL is supplied as C for reference only. The standalone attach fails at `ucrtbase!calloc`. ME2 uses `DirectDrawCreateEx`, the DD7/DD2 VRAM queries, and checks for `DirectDrawEnumerateExA`. The [runtime contract](build/startup/dll-recomp/runtime-report.md) gives the measured caller ABI, output offsets, rounding, fallback paths, and tests for a scoped HLE implementation. For the shipped PhysXCore priority field, use the Task 1 report's correction to `+0x14` over the earlier report's inference.
- `dsound.dll`: Bink asks dynamically for `DirectSoundCreate`; Wine resolves the named export, while the port's loader returns zero. The audio implementation exists in `reference/runtime/hle_al.c`; the gap is dynamic routing. Prove a real Bink consumer and meaningful buffer behavior before claiming sound support.
- `NVCPL.dll`, `ATIMGPUD.dll`, and `AgPerfMon.dll`: the matched Wine startup also returns zero for these optional probes. Do not replace them with fake handles.

## Returning a patch

1. Send one focused unified diff as a `.patch` file, with paths relative to this archive root (`a/source/...`, `b/source/...`, `a/tests/...`, `b/tests/...` for Git-style diffs). No enclosing ZIP folder, absolute paths, generated C churn, compiled files, or `game/` changes.
2. Provide a short note: reproduction, evidence for the cause, changed behavior, and exact tests actually run. Clearly label tests requiring local game files or GPU access. A small diagnostic-only patch is useful when a cause is still unknown.
3. Check applicability with `git apply --check /path/change.patch` from a fresh extraction. Compatible non-Git unified diffs can be checked with `patch --dry-run -p1 < /path/change.patch` using `a/` and `b/` prefixes. Do not apply a web-generated patch blindly; the local maintainer reviews it and runs the fixtures.

### Runnable checks and requirements

- Source-only recompiler tests: Python 3.10+, Capstone 5.0.7 and a C compiler. From the archive root:
  ```sh
  PYTHONPATH=source/recomp PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'test_*.py' -v
  ```
- Synthetic runner tests (no game images): `make -C source/startup -j4 check-runner`. Native build requires GCC-compatible C compiler, GNU Make, pkg-config, SDL2, X11, Wayland client, and libwebp development files. Provide `WEBP_ARCHIVE=/path/to/libwebp.a WEBP_CFLAGS=-I/path/to/include` if needed. The packaged font is a build input.
- Actual guest checks: supply the matching `image.bin` files alongside the archived module C, or regenerate from the original PE build per `source/startup/README.md` and `source/recomp/README.md`. `make -C source/startup -j4 all media-compat check-ntdll check-physxdevice` then uses the real module images; `check-physxdevice` also uses the local game tree. Full launches and media fixture verification use the matching local game data and loading media. None of those inputs, other than the generated C and font, is in this source bundle.
- `sha256sum -c MANIFEST.sha256` verifies the archive payload after extraction. This is a local snapshot, not a Git checkout and not a redistributable game build.
