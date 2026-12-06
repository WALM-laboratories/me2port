# ME2 PhysX CPU Baseline Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Establish a genuine CPU PhysX path and collect enough data to select one candidate for a Vulkan prototype, or document which evidence is still missing.

**Architecture:** Trace legacy CUDA bootstrap with the exact vendor runtime, using the existing guest module registry and SDK return probe. Add CPU physics measurements at verified scene-step boundaries only after initialization succeeds.

**Tech Stack:** Linux x86-64, C/GCC, Python/Capstone, GNU Make, existing HLE runtime, GDB/REA for bounded runtime observations.

**Spec:** `docs/superpowers/specs/2026-11-30-me2-physx-cpu-baseline-design.md`

## Global Constraints

- Leave `game/` and `reference/` unchanged; no Wine, Windows installer execution, or system CUDA installation.
- No successful fake device, transfer, allocation, kernel launch or physics handle. Report observed CPU mode separately from merely seeing no GPU launches.
- Use exact vendor binaries, record source identity and keep generated content under `build/` or an explicit local staging directory.
- Vulkan implementation, renderer handoff, adaptive scheduling, Android and optimization are out of scope. This workspace has no Git repository.

## Review Focus

- Wrong CUDA DLL or host-binary substitution → identity validation in task 1.
- Accidental successful dispatch without a device → test after discovering the actual boundary in task 2.
- SDK created but CPU scene not demonstrated → runtime gate in task 2.
- Profiling changes simulation results → profile-off/profile-on replay check in task 3.
- Loading/configuration cost mistaken for physics → capture policy and candidate gate in task 3.

---

### Task 1: Inventory and generate the vendor CUDA runtime

**Files:** Modify `tools/physx/prepare.py`, `tests/test_prepare_physx.py`; create `docs/superpowers/plans/2026-11-30-me2-physx-cpu-baseline-progress.md` for evidence and implementation rulings.

**Interfaces:** Add `prepare_cudart(source: Path, images: Path) -> None`; CLI `python3 tools/physx/prepare.py --cudart DLL --images DIR`. Output module `pxcuda`, prefix `pxcuda`, reserved staging base `0x12c00000` (check its actual image interval against all modules and runtime-reserved ranges before using it).

- [ ] **Identify the source.** Inventory `build/physx/9.09.0814/PhysX_9.09.0814_SystemSoftware.exe` with `cabextract -l`. Extract only the `physxcudart_20.dll` member to a fresh `build/` subdirectory, without running the installer. Record SHA-256, PE32 architecture, import/export inventory, and any required entry point. Check that the exports cover the names actually imported by `pxc`, including registration, device information and launch. Do not treat static imports as runtime evidence.
- [ ] **Write test and verify red.** `test_cudart_wrong_digest` supplies an incorrect mock input, asserts `ValueError` mentioning `digest`, and asserts no output directory. `test_cudart_refuses_overwrite` uses the function’s destination-validation path and asserts an existing `pxcuda` marker is preserved. Run `PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p test_prepare_physx.py -v`; expect the missing API first.
- [ ] **Implement and verify green.** Use the observed SHA-256 as the explicit source identity. Reuse `checked_data` and the verified-copy/temp-directory approach of `prepare_cooking`. Run the same tests and the CLI with the genuine input. Record generation results, base, size, unsupported instructions and exports. If the module cannot be generated as validated PE32, preserve the observed error and stop rather than replacing it with a generic CUDA stub.

### Task 2: Verify the native no-GPU path and game SDK return

**Files:** Modify `source/startup/{Makefile,modules.h,modules.c,runner.c,README.md}` and `tests/startup/test_runner.py`; keep any observed driver-boundary adaptation in a new `source/startup/cuda_cpu.c` (only if demonstrated necessary).

**Interfaces:** Stage and register `physxcudart_20.dll` from `images/pxcuda` before import binding for `PhysXCore.dll`. Add it to the preflight and generated build module list. Attach the guest runtime before Core’s first `DllMain` (observe the actual attachment path). Reuse the original SDK-return probe; record driver calls, launch attempts/results and CPU scene construction separately in bounded trace evidence.

- [ ] **Write test and verify red.** Add `test_cuda_image_required` (missing `pxcuda/image.bin`, no `ENTRY`, clear error), and update verify-only to expect nine validated images and no attach or `ENTRY`. Run `make -C source/startup check-runner`; expect old eight-image fixture behavior before implementing.
- [ ] **Bind the verified runtime.** Implement module order and verification; rerun `make -C source/startup -j3 check-runner all`. Run the real `--verify-only` and a normal run bounded by 90 seconds, with stdout/stderr/events separated and a fresh docs directory. Observe whether the old registration fault is gone, whether the guest SDK call returns, and whether the vendor runtime attempts device discovery or actual launches. Use an owned GDB session for the exact guest boundary if logs do not distinguish these.
- [ ] **Adapt only the observed blocker.** If an unsupported driver query blocks the no-device branch, record its name, arguments, calling convention and status semantics before coding. Add a failing test for that specific query’s failure contract and a negative test confirming any reached GPU work API cannot return success in this mode. Re-run the synthetic checks and real bounded run. This task does not authorize an unobserved CUDA ABI or broad stub table. Stop and report if the vendor runtime cannot reach a real CPU path without replacing an unverified interface.
- [ ] **Record the game gate.** The successful runtime result must distinguish vendor DLL attachment, non-null `NxCreatePhysicsSDK` from actual ME2, and software scene evidence. If later graphics blocks access to a scene, document that blocker; continue with the explicitly synthetic fixture only if the CPU SDK is usable.

### Task 3: Produce a CPU baseline and choose one candidate if justified

**Files:** Create `source/startup/physx_profile.{c,h}`, `tools/physx/compare_profile.py`, `tests/test_physx_profile.py`, and `docs/physx/cpu-baseline.md` only if task 2 exposes a valid simulation boundary; otherwise add a blocked result to the progress ledger and README instead.

**Interfaces:** Opt-in `ME2_PHYSX_PROFILE=1` logs one bounded CSV sample per verified completed scene step: `step,scene_kind,wall_ns,cpu_ns,bodies,contacts`. `scene_kind` is `game` or `synthetic`; unknown metrics remain blank. Time both simulation submission and results acquisition as one interval, and record per-thread or aggregate CPU accounting method in the report. `python3 tools/physx/compare_profile.py CAPTURE.csv` prints count, median and p95 after explicitly discarding a requested warm-up sample count (`--warmup N`, default `0`).

- [ ] **Write test and verify red.** `test_warmup_does_not_count` feeds controlled sample times `[1000,10,20,30]` with `--warmup 1` and expects count `3`, median `20`, nearest-rank p95 `30`. `test_scene_kinds_are_not_combined` feeds mixed `scene_kind` and expects a clear error. `test_bounded_opt_in_capture` verifies no profile without opt-in and a finite number of records; `test_profile_does_not_change_replay` compares results of the same scene inputs with instrumentation off and on on the same host. Run the new suite before adding the corresponding code.
- [ ] **Collect representative timing.** Locate actual simulation synchronization in the selected SDK, not `Direct3DCreate9`, `DllMain` or registration. If gameplay is blocked after SDK creation, use a controlled CPU scene (fixed initial inputs, timestep, warm-up, and step count) through validated SDK interfaces; preserve its identity and don't label it gameplay. Use at least three measured runs per scene and report timing, host and build. Use sampled CPU call stacks or existing low-overhead hooks to locate a specific operation behind the cost; total scene time alone is not enough.
- [ ] **Verify and document.** Run the root unit suite, `make -C source/startup check-runner` and existing SDL startup checks. If hotspots are attributable and their state boundary is clear, name one candidate and specify equivalence criteria and transfer cost to measure in a future Vulkan prototype. Otherwise state `candidate not selected` and why. Never claim GPU acceleration or switching at this milestone.
