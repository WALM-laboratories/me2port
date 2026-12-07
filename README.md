# ME2 port — changed files since the public snapshot

This folder contains **only the files that were modified or added after** the public
repository snapshot:

- Repository: <https://github.com/WALM-laboratories/me2port>
- Baseline commit: `29d1f572a5429930ec4a80bcf2fce267fcc4d266` (`master`, 2026-12-06 17:29:57 UTC)
- Capture criterion: every regular file whose mtime is later than the baseline commit,
  excluding `build/`, `game/`, `.superpowers/` and `__pycache__`.

Paths inside this folder are relative to the repo root, so the folder can be laid over a
fresh checkout:

```sh
# from a fresh clone of WALM-laboratories/me2port
cp -a /path/to/for-laboratories/{docs,reference,source,tests} .
# or: rsync -a --exclude README.md --exclude FILES.txt --exclude MANIFEST.sha256 \
#         /path/to/for-laboratories/ ./
```

Verify the payload with:

```sh
cd for-laboratories && sha256sum -c MANIFEST.sha256
```

> Note: `reference/linux/*`, `source/style/*` and the other donor assets are **not** part of
> this delta. They are older than the baseline commit and were deliberately left out of the
> public source snapshot. `build/` is excluded as generated output (the only hand-edited file
> there is the diagnostic probe `build/startup/desktop-input/probe-919020.py`).

## Inventory (22 files)

### Audio (new)
- `source/startup/audio.c`, `source/startup/audio.h` — SDL2 audio-device adapter feeding the
  existing mixer in `reference/runtime/hle_al.c`; scoped `dsound.dll` HLE exports
  `DirectSoundCreate` / `DirectSoundCreate8` / `#1` / `#11`.
- `tests/startup/fixtures/test_audio_guest.c` — guest-side audio fixture.
- `docs/superpowers/plans/2026-12-06-me2-audio-output.md` — plan / evidence.

### Desktop input (new + modified)
- `source/startup/native_window.c` — native SDL keyboard/mouse routing, focus-loss release,
  modifiers, loader input filtering, relative-mode fallback, resize coordinates.
- `tests/startup/test_native_window.py` — input tests.
- `docs/superpowers/specs/2026-12-06-me2-desktop-input-design.md`,
  `docs/superpowers/plans/2026-12-06-me2-desktop-input.md`.

### Runtime / HLE (modified)
- `reference/runtime/rt.c`, `reference/runtime/rt.h` — dispatch/fault diagnostics, frame and
  memcpy tracing hooks.
- `reference/runtime/hle_seh.c` — guest `STATUS_ACCESS_VIOLATION` for null indirect calls so
  guest `__try/__except` behaves like Windows.
- `reference/runtime/hle_thread.c` — TLS/CreateThread audit fixes; CRITICAL_SECTION owner/tid.
- `reference/runtime/hle_vmem.c` — reservation/commit tracking used by the heap hardening work.
- `reference/runtime/hle.h` — shared declarations.

### Heap hardening (new + modified)
- `source/startup/adapt_runtime.py` — the single allowed runtime-patch entry point: heap
  double-free / out-of-heap / split / size-overflow / `gstrdup`/`gwstrdup` guards, heap
  counters via `[hle] heap:`, `ME2_HEAP_LIVE`/`ME2_HEAP_FREE`, `ME1_HEAP_NOREUSE`, plus the
  current texture row-copy (`me2_4b3410`) diagnostics.
- `tests/startup/test_heap_hardening.py` — 11 regression tests.

### ntdll / DLL integration (modified)
- `source/startup/system_dlls.inc` — scoped `ntdll` HLE registration while preserving
  `RtlUnwind`; `dsound.dll` routing.
- `tests/startup/fixtures/test_ntdll_guest.c` — guest ABI fixture for the ntdll scoped HLE.
- `docs/superpowers/plans/2026-12-06-me2-system-dll-hle.md`.

### Build glue (modified)
- `source/startup/Makefile` — audio objects, per-file instrumentation rules.
- `source/startup/instrument_d3d.py` — `hle_d3d9.c` instrumenter.
- `source/startup/runner.c` — runner wiring for audio/input/diagnostics.

## Evidence / status

Recorded at capture time (see `FILES.txt` and `MANIFEST.sha256` for exact payload):

- `startup-tests.py`: `Ran 57 tests ... OK`.
- `tests/startup`: `Ran 88 tests ... OK (skipped=10)`.
- `tests`: `Ran 32 tests ... OK`.
- `test_heap_hardening.py`: 11 OK.
- Real game: title screen reached; intermittent late crash still under investigation
  (runaway texture row copy writes into `msvcr80` `.text`, corrupting the memcpy jump table).

The baseline commit and this delta are local snapshot evidence, not a redistributable build.
