# SDD ledger — plan: docs/superpowers/plans/2026-11-30-me2-physx-cpu-baseline.md

- [x] Task 1: inventory and generate exact CUDA runtime
- [x] Task 2: record actual game SDK return and the remaining software-scene gate
- [x] Task 3: record profiling blocker (no baseline or Vulkan candidate)

Pre-flight: `pxcuda/module.c` and image from Task 1 feed Task 2; Task 3 requires evidence of a usable scene step. No Git repository; keep the ledger in place.

Vendor input: cabinet member `physxcudart_20.dll.8411CAB1_77D8_41F8_B107_07F845725F8D`, SHA-256 `e7b1965ab2ba441c2f4040f6203c10e7d9f02bfbb794a25d2a022d95b6f01c70`, PE32 i386, preferred base `0x10000000`, image size `0x2f000`; statically imports KERNEL32 only (REA `ev_37dcf9df0ae5e3bf4c98b98239898dbe9934dc693366970442fc8bcb63641c93`). Extracted without executing the installer; all work stays under `build/`.

Task 1: complete. Digest/overwrite regressions RED → GREEN; 5 preparation tests pass. Generated `pxcuda` at `[0x12c00000,0x12c2f000)`: 2,068 functions, 50,473 instruction occurrences, zero unsupported; all 28 CUDA imports from Core have matching exports.

Task 2: missing-image/count regressions RED → GREEN; real verify-only checked 9/9 images. A bounded game run in `/tmp/opencode/me2-cpu-cuda.NsS1vW6B/` shows `physxcudart_20.dll` attached, Core bound all 28 CUDA imports, and `[physx] NxCreatePhysicsSDK: SDK created at 01c80780`. It stopped with `missing HLE import umbra.dll!??0Services@LibraryDefs@Umbra@@QAE@XZ`. No driver shim or fabricated return was needed. Separate GDB run `/tmp/opencode/me2-cuda-trace.Jjb9aftf/`: 18 hits on `__cudaRegisterFatBinary`, zero on `cudaConfigureCall` and `cudaLaunch`, before the same Umbra fault (REA `ev_52d145f7edee2d670bf0f3506c0d1a197af54777fc3a6731bbe4784c0e08f29e`, `ev_2171ac875f5a7b25ced4bc29c4a57a9e694960816b33c7c7526137fe640ba33e`). This does not establish software scene selection, a simulation step, or absence of GPU work beyond those observed APIs and that interval.

Task 3: blocked. Game execution stopped on Umbra without a verified software scene or step boundary. No matching scene headers were found in the workspace; the ME1 2.7.2 donor `reference/runtime/main_pxl.c` exercises SDK creation and parameters, not scene stepping, and cannot establish 2.8.0 scene ABI. External search was unavailable (HTTP 402), so no claim is made that exact headers do not exist elsewhere.

Ruling: document the blocker instead of calling a guessed scene ABI or timing SDK startup — no verified simulation interval — this defers CPU timings and candidate selection until the game reaches a scene or a matching SDK scene ABI is validated. Umbra integration is not part of this milestone.

Final verification: 26 root Python tests, 19 runner tests plus native runner build, SDL media checks, 5 SDL demo and 6 startup session tests passed.

Final review: no Critical findings. Both Important findings are addressed in the README and ledger: clean-build CUDA extraction/preparation is documented, and SDK bootstrap is explicitly separated from the unresolved CPU scene gate. Fresh preparation into an empty directory produced byte-identical `pxcuda` output; real `--verify-only` confirmed 9/9 images.

Final: minor (deferred): automated positive-path CUDA generation and binding/attach-order regressions; exact generation and the actual attach order are covered by local verification evidence, not CI fixtures.

Final: Ruling: no driver shim, Umbra integration, scene ABI guess, profiling or Vulkan selection in this pass — no observed driver blocker and no verified scene boundary — profiling stays pending rather than reporting startup measurements as simulation. No Git metadata or integration action; retain this ledger.
