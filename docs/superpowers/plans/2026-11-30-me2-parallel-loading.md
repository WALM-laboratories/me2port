# ME2 Parallel Loading Measurement Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Establish a real startup timing baseline and identify one candidate for parallel loading, or record why none is justified.

**Architecture:** Compare separate native builds using identical guest inputs; time one verified guest interval and collect separate diagnostic samples. Report the strongest candidate only after checking its data and state boundaries.

**Tech Stack:** Linux x86-64, GNU Make, GCC, GDB, Linux per-thread accounting, and the ME1 donor GearMass pool for a future prototype.

**Spec:** `docs/superpowers/specs/2026-11-30-me2-parallel-loading-design.md`

## Global Constraints

- Do not edit `game/`, `reference/`, or the default runner configuration. No guest scheduling changes, I/O prefetch, PhysX or renderer changes in this measurement task.
- No Git metadata; keep evidence under `/tmp/opencode/` or `build/`, and retain conclusions in `docs/`.

## Review Focus

- Mixing flags in one build directory invalidates the comparison; verify separate outputs and the actual compiler command lines.
- A timeout or a different caller is not a completed sample; log the stop reason and do not count it in the median.
- Diagnostic traps and stack sampling can alter timing; keep detailed probes out of the paired timing runs.
- Process-wide logical bytes read are not a measurement of I/O wait; report scope and unknown time separately.
- Repeated items are not necessarily independent; require evidence of read/write boundaries and order before proposing a parallel implementation.

### Task 1: Isolate the compiler and workload baselines

**Files:** Create `docs/superpowers/plans/2026-11-30-me2-parallel-loading-progress.md`. Store build/timing commands and logs with the local artifacts, not in `reference/`.

**Produces:** Completed paired timing samples, or an explicit build or runtime blocker, for guest function `0x00499b80` when called from guest return site `0x0049ad08`.

- [ ] Record toolchain, CPU affinity, image hashes, and available disk/RAM. Build both modes with `make -C source/startup -j2 BUILD="$out" IMAGES="$PWD/build/startup/images" GENOPT="$opt" all`: `$out` must be a different absolute `build/` directory for each of `-O0` and `-O2`. Bound builds and record any limit rather than replacing the default runner. Run each binary with `--verify-only`; expect `FILES 10 10` and no `ENTRY`.
- [ ] In an owned GDB run, record monotonic elapsed time from guest `ENTRY` and separately for the selected `me2_499b80` invocation. Verify guest return address `0x0049ad08` at entry and stop the interval on return from that same native activation; verify the guest main thread and same call site in both builds. Use only these endpoint probes for timing. If the invocation never returns or the builds diverge, retain the verified milestones and label the interval incomplete.
- [ ] Run at least three interleaved runs per mode against the same game/images and fresh docs directories (same affinity, warmed cache; do not drop system caches). Bound each run to 180 seconds. Report samples, median, range, and failures separately; do not report a speedup for an unmatched or unfinished stage. Keep total startup separate: a completed invocation is not a visible frame.

### Task 2: Attribute cost and inspect independence

**Files:** Update the progress ledger from Task 1. Use the faster comparable build for profiling; if no comparison is possible use the verified build and state why.

- [ ] Run a separate bounded capture with stack sampling on the guest main thread (e.g. `perf` when permitted, otherwise capped GDB snapshots). For the `ReadFile` path, observe call count, request sizes and wall time separately from CPU samples; retain layer boundaries so synchronous call time is not assumed to be disk wait. Separate read, candidate compute, object updates and unattributed time where evidence allows; do not label a function a decoder based on proximity alone.
- [ ] For at most one measured hot operation, trace its caller and inputs/outputs. Check whether blocks have independent immutable inputs, disjoint destinations, and no guest file cursor, allocation, TLS, callbacks or object mutations shared across workers. Identify the serial commit point if one exists. If those conditions cannot be established, report `candidate not selected` with the missing evidence. If I/O dominates, recommend measuring prefetch separately; do not add it here.
- [ ] Publish paired times and a short profile summary in the ledger. If there is a candidate, give the exact operation/address, buffer boundaries, order/equivalence checks and the measurements required for the next GearMass prototype (one worker versus several on the same optimized build, including queue, copy and join time). Confirm no parallel speedup is claimed for compiler-only changes.
