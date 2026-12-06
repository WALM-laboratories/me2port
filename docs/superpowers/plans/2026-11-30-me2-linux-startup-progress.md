# SDD ledger — plan: docs/superpowers/plans/2026-11-30-me2-linux-startup.md

- [x] Task 1: diagnostic bootstrap
- [x] Task 2: connect SDL loading window

Pre-flight: Task 1 → Task 2: shared bounded M2 event protocol; no `FIRST_PRESENT` producer or consumer in this milestone.

Ruling: work in place without Git; synthetic checks and local logs replace commit checkpoints. The previously generated ME2 module and six-second media pack are available locally.

Task 1: complete — real modules built into Linux x86-64 ELF. Verify-only confirmed all three images. Both CRT attach calls returned success. Independent diagnostic reached `M2 ENTRY` and then stopped with exit 3: missing `SHELL32.dll!CommandLineToArgvW`. D3D9 not reached. Native log and event transcript: `/tmp/opencode/me2-runner-proof.lXgCAy3C/`.

Task 2: complete — real desktop window run reached guest entry and showed the exact same structured error, with no D3D9 or visible frame. SDL reported first window at 196 ms, first video at 403 ms, successful audio-device setup, and child reaped; this is one run on the current host. Log: `/tmp/opencode/me2-real-start.Cr0o7gsR/me2-runner.JgTVAa.log`.

Final review: permanently excluded loaded images from donor VM free lists and corrected ME2 executable/VFS identity using build-local adaptations. Made spawn source FDs distinct and closed unrelated FDs on exec; parent no longer needs pipe EOF after runner exit. Child shutdown now precedes media worker join. Added tests for VM overlap, executable identity, and exit with a retained pipe. Final suites: 5 runner, 6 session, 5 loading demo, C media checks, 21 root Python tests.

Final: minor (deferred): preflight and donor loader reopen images, with CRC rechecked by the latter; extra UTF-8 validation and a desktop close test distinct from synthetic SDL_QUIT remain useful hardening. Post-error progress is now ignored.

Final: Ruling: stopped at the first observed missing import, as planned — implementing its Windows semantics is the next compatibility change, not part of diagnosing this milestone — no claim that D3D9 or the playable game works.
