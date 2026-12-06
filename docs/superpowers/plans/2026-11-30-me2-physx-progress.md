# SDD ledger — plan: docs/superpowers/plans/2026-11-30-me2-physx.md

- [x] Task 1: generate the official PhysX pair
- [x] Task 2: bind and observe actual physics initialization (first blocker recorded; SDK creation not reached)

Pre-flight: Task 1 → Task 2: generated `pxl` and `pxc` module tables, image CRCs, and fixed guest layout.

Ruling: workspace has no Git; work in place and retain verification evidence here instead of worktree checkpoints.

Task 1: complete. Both preparation tests GREEN; official loader/core generated 274/10225 functions respectively with zero unsupported instructions in the discovered code. Validated staged ranges `[0x10000000,0x10012000)` and `[0x12000000,0x1243d000)`.

Task 2 first smoke `/tmp/opencode/me2-physx-proof.6vgPAHP9`: all five images validated, D3D9 reached, loader attached, then requested `v2.8.0\PhysXCooking.dll`; ExitProcess(1), no observed SDK result. Installer MSI `File` table maps the `NxCooking.dll.7ED65BD8…` cabinet member to installed `PhysXCooking.dll` (2.8.0.24).

Ruling: add the observed official Cooking module from the same NVIDIA package as a third generated PhysX module, and correct the donor registry prefix — this is a required dependency now proven by the smoke test — the game-shipped `NxCooking.dll` remains untouched and must not be aliased to a different build.

Task 2 evidence `/tmp/opencode/me2-physx-cooking.cYrzYy6B/`: verify-only and real run checked 6/6 images; D3D9 reached. Official loader and versioned Cooking were requested and both DLL attach calls returned 1. Vendor Cooking generated 1306 functions with 0 unsupported instruction occurrences. Real execution stopped at `PhysXExtensions.dll!NxCreateExtension`, before observing an SDK return.

Final review: no Critical findings. Reproduced and fixed three Important findings: validate vendor Cooking digest before generating, preserve failed DLL attach state on subsequent LoadLibrary requests, and reject images overlapping runtime-reserved regions. Fresh suites: 17 runner tests and 24 root Python tests pass; reviewed build reproduces the same real first blocker in `/tmp/opencode/me2-physx-reviewed.30SMyLAP/`. New checksum-gated Cooking output is byte-identical to the one used by the runner. Existing SDL demo and startup tests passed before the final runner-only fixes.

Final: minors deferred — versioned module path matching still inherits donor basename semantics; probe synthetic coverage uses the wrapped callback directly (real SDK call remains unreached).
