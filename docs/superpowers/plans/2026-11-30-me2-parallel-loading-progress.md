# SDD ledger — plan: docs/superpowers/plans/2026-11-30-me2-parallel-loading.md

- [x] Task 1: verify O0 and record completed pilot plus O2 build blocker (no interleaved pairs).
- [x] Task 2: sample hot stage and assess independent operations.

Pre-flight: Task 1 supplies build identity and the matched guest interval for Task 2. The checkout has no Git metadata; all executables and measurement scripts are isolated in `build/load-bench.GSEG2jpz/`. No production code change or test-driven implementation in this measurement stage.

Host baseline: GCC 13.3.0, CPUs 0–7 in runner affinity, about 10 GiB available RAM and 146 GiB free disk at start. Exact hardware/toolchain and image SHA-256 hashes are in `host.txt` and `images.sha256` within that measurement directory.

Task 1: launched separate O0/O2 builds with two jobs each, 900-second limit per build. Endpoint scripts retain the trial's own GDB, runner, and event logs. The start probe filters by guest main thread and exact guest return PC; the finish probe is bound to the matching native activation.

First build attempt: O0 exited 0 and its real preflight reported `FILES 10 10` without guest execution. O2 exited 124 at the 900-second build limit after producing 104 of 254 guest objects; the compiler jobs were terminated, with no compiler diagnostic identifying a source error. This is a build timeout, not a measured game-load timeout.

Ruling: resume the same isolated O2 build incrementally with `-j4` and an 1800-second limit — reuse completed objects without changing guest compiler flags; the higher job count applies only to the build. O2 preflight and the serial, interleaved timing trials are chained after the build succeeds, so compilation cannot overlap the measurements. No paired timing result yet.

The O2 resume exited 2 after `cc1` was terminated by a signal compiling `me2/code_106.c`; 227/254 guest object files were present after the attempt. The session cgroup reported no OOM events; source of the signal is unconfirmed. The chained comparison did not run.

Ruling: run an O0 endpoint pilot without simultaneous compilation, then test `code_106.o` alone with unchanged O2 flags and a 480-second limit — this distinguishes a valid O0 benchmark from the separate build blocker and records resource usage for that translation unit — if it still cannot build, no O0/O2 comparison is available and profiling must use O0.

Ruling: use bounded GDB stack samples for Task 2 — `perf stat -e task-clock -- true` failed under `perf_event_paranoid=4`; do not alter host security settings — sample coverage will be sparse, not equivalent to a full profiler.

Task 1 outcome: `pilot-O0.M0VDGEE8/gdb.log` confirms the selected invocation on the guest main thread, guest return site `0x0049ad08`, native caller `me2_49aca0` and normal return from that native activation. Monotonic wall time: 28.892 s from `ENTRY` to the selected call, 17.900 s inside it, 46.792 s from `ENTRY` to its return. This is one pilot, not a median or time to playable state. `O2.code106.log` shows the isolated `code_106.c` compilation was terminated; `O2.code106.time` records the 480-second limit and exit 124. There is no O2 binary or runtime sample. The timeout wrapper's resource report is not a measurement of `cc1` itself and is not used to assign a cause. No paired speedup can be calculated.

Task 2 outcome: `profile-O0.POWEnWBn/gdb.log` shows the same loop advancing from 9,516 to 36,973 of 64,707, with two samples in or below `me2_49d430`. The third snapshot does not show `me2_499b80` in the nine captured frames; the sampler did not track its return. A separate 60-second `strace` run (`reads-O0.059PMcJq/reads.log`, timeout 124) found 104,530 single-line completed `read`/`pread64` calls for `RefShaderCache-PC-D3D-SM3.upk` (122,806,969 returned bytes), including 40,304 requests for 1 KiB. Their summed syscall elapsed time was 1.980 s. This is a process-wide, ptrace-perturbed partial count that excludes `unfinished`/`resumed` pairs; it is neither a statement of physical I/O wait nor an exclusive timing for the 17.900 s invocation. Guest `ReadFile` wrapper, decoding and object update times are not individually quantified; no decoder was identified. The file is a useful hotspot investigation target, not yet an independently proven parallel operation.

Candidate not selected: `me2_49d430` (`build/startup/images/me2/code_007.c:46375`) calls indirectly through a shared global object, writes to the previous node and mutates the collection head/count at `[edi]` and `[edi+4]`. It is not safe to place this whole routine on workers. A future candidate needs a separately identified buffer-only operation and an ordering/equivalence test. The trace justifies investigating read granularity and guest processing cost; it does not show that prefetch would improve startup. No production code or default build changed, and no compiler or parallel speedup is claimed.

Independent review: corrected the distinction between a limited stack snapshot and a proved return, clarified syscall coverage, and cited the wall-time log for the compiler timeout. The O0 pilot timing and candidate decision are unchanged.
