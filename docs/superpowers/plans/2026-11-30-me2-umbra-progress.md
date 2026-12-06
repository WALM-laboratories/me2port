# SDD ledger — plan: docs/superpowers/plans/2026-11-30-me2-umbra.md

- [x] Task 1: generate and wire Umbra; actual attach blocked
- [x] Task 2: observe and record native startup and PhysX gate

Pre-flight: Task 1 supplies the 10-image runner and `umbra` image consumed by Task 2. No Git metadata; retain this ledger in place.

Task 1: Both preparation tests and the runner regressions went RED → GREEN. Native build passed. Verified DLL was recompiled at `[0x12e00000,0x12ecb000)` with 1,947 functions and 127,459 instructions; 20 `pushf` and 20 `popf` occurrences remain unsupported. Generated tables cover all 48 exact imports. Real preflight reported `FILES 10 10` with no `ENTRY`. Original import/export evidence: `ev_e63a905cb8aa8beeb39519e00543d6520ea0440a90813161385bb9c337c25987`, `ev_61e093df6d06122d9fb013d678cc4e1ef96db3049be16f7ced30a4bb9f8fe54c`.

Task 2: `/tmp/opencode/me2-umbra.q7GYNJoo/`: real runner exit 3. All 48 ME2 Umbra IAT entries matched expected guest export addresses in GDB (`iat.log`). Umbra process attach faulted at guest `0x12ea72ec`; original PE `0x100a72ec` is `66 9c` (`pushfw`). The run never emitted `ENTRY`, so neither reaching the original constructor nor creating the PhysX SDK or stepping a scene was observed in this build. The earlier no-Umbra SDK-return proof still stands for that build.

Ruling: stop at the observed attach blocker as specified in Task 2 — implementing operand-size-aware flags instructions is a separate recompiler change — the current full run stops earlier until that work is done.

Final verification: native build, 28 root Python tests, 21 runner tests, SDL media checks, 5 SDL demo tests and 6 startup session tests passed. Runtime attach remains blocked as documented above.

An independent regeneration into `/tmp/opencode/me2-umbra-repro.1J4UsBlo/` matched the staged output byte for byte.

Final read-only review: no Critical or Important findings. The reviewer independently matched all 48 recorded IAT entries to the exact generated guest exports and confirmed the attach fault occurred before `ENTRY`.

Final: minor (deferred): The lazy-load rejection test does not directly cover an eager `DllMain` returning zero. The eager loop checks the return before starting the EXE thread; the real run covers a fault during attach, not a zero return.

Final: minor (deferred): The generator rejects an existing destination at startup, but `rename()` can replace an empty `umbra/` created concurrently before publication. Use a dedicated output directory for each concurrent generation.

## Follow-up: 16-bit flags stack instructions

- [x] Reproduce missing `PUSHF` with a generated-C regression; keep existing `PUSHFD`/`POPFD` exercised.
- [x] Translate `PUSHF`/`POPF` as two-byte stack accesses using the existing modeled flags; leave `reference/` and `game/` untouched.
- [x] Regenerate Umbra and repeat preflight, real startup, test suites and independent review.

The focused regression failed on unsupported `pushf`, then passed for both widths. The regenerated Umbra module has 1,947 functions and zero unsupported instruction occurrences, down from 40. Default runner preflight passed 10/10; `/tmp/opencode/me2-flags.Lf41yzJw/default-runner.log` confirms Umbra `DllMain` returned 1 and genuine PhysX SDK creation. `default-events.tsv` reached `ENTRY` and `D3D9`, then reported missing `d3dx10_39.dll!D3DXMatrixInverse` (exit 3). No completed CPU step was verified. 29 Python tests, 21 runner tests, and SDL media/demo/session checks passed. Independent review reported no critical or important findings.

## Follow-up: D3DXMatrixInverse

- [x] Reproduce the missing import in a test and reuse the donor math thunk under the exact ME2 import name.
- [x] Verify the native build, game startup and review; record the next observed boundary.

RED: exact HLE import unresolved. GREEN: 22 runner tests, including inverse matrix, determinant, in-place with no determinant and singular cases; 29 Python tests and SDL checks passed. Real preflight verified 10/10 images. The 90-second real run went beyond the missing import and timed out (exit 124) after a SEH warning: landing `0x0093df06`, owner `0x0093d790`, no live frame. GDB separately hit `x_D3DXMatrixInverse` and reproduced the warning; the timed debugger run did not capture a backtrace. Cause of the stall and completed CPU simulation remain unverified. Logs: `/tmp/opencode/me2-inverse.ENMXDQjr/`.

Final review: no critical/important findings. Minor deferred: `hle_call` restores guest ESP, so the regression does not assert stdcall stack cleanup directly.

## Follow-up: startup thread snapshots

- [x] Capture all native thread stacks and CPU-time deltas at two points after the first entry to guest `0x0093df06`; keep the existing runner unchanged.
- [x] Distinguish observed activity from an inferred cause; preserve traces for a targeted follow-up.

The first debugger run reached `me2_93df06` from `me2_93d790_b` and logged the earlier SEH warning, but the SIGINT sampler timed out (`/tmp/opencode/me2-stall.OiZNRM2O/`). The second used two owned-inferior SIGSTOP snapshots, about four seconds apart, and explicitly killed the inferior after capture (`/tmp/opencode/me2-stall-samples.f3pjnyWC/gdb.log`). It reached the same landing function, but no SEH warning was logged in that second run before termination. The generated owner contains direct conditional branches to that address, so hitting the function alone does not prove an exception or unwind occurred.

The guest main thread (TID 267085) accumulated 395 user ticks and five system ticks between samples (100 ticks/sec), and was in different ME2 guest functions below the same `0x00499b80 → 0x0049aca0 → 0x0049abf0` stack segment (listed from leaf toward callers). The native runner thread was in `pthread_join`; the observed PhysX worker was in `WaitForSingleObject` in both samples. This is evidence against a process-wide deadlock in the sampled window, not proof of an infinite loop or a causal link to the SEH warning. Next diagnostic: track the inputs and progress of the repeated guest call chain; capture an actual failed SEH frame match separately before changing the unwinder. No CPU physics step is verified.

A bounded entry trace after the same landing recorded one entry into `0x00499b80` (guest return `0x0049ad08`) and no second entry in the following eight-second observation window (`/tmp/opencode/me2-data-progress.vi1bDYFV/gdb.log`). The useful progress counters are likely inside that invocation, not at the outer entry. No independent work units are established yet. The donor already provides `gm_parallel_for`; potential reuse is limited to validated independent inputs and disjoint outputs, not arbitrary concurrent calls into the guest's shared loader state.

The next GDB run captured the exact guest stack pointer on entry to `0x00499b80`. The generated loop back-edge at `0x00499e8d` compares `[esp+0x1c]` (incremented index) against `[esp+0x18]` (bound). While that frame was live, snapshots showed index `10,111 → 36,973` with bound `64,707`. At the third snapshot the main-thread stack was already in another call from `0x0049aca0`, outside that `0x00499b80` invocation; the old stack slots then have no meaning. Process-wide Linux `rchar` rose from 123,348,794 to 247,130,316 bytes and `syscr` from 17,929 to 124,912 across the snapshots. These are logical read counters, not physical disk I/O or a per-function profile. The sampled stage demonstrably advances; this neither proves all startup stages finish nor identifies work that can safely run in parallel. The loop uses virtual calls on shared guest objects, so leave it serial until read/decoding cost and data independence are measured. Evidence and probe: `/tmp/opencode/me2-inner-progress.nRSLP8B7/`; debugger terminated its inferior. No production changes or completed PhysX step.
