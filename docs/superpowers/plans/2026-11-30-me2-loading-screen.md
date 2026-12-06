# ME2 Linux Loading Screen Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Open an SDL2 loading window immediately, then play WebP frames and WAV independently of a simulated game loader.

**Architecture:** A Python offline packer converts an exported frame sequence and WAV to a shared timeline. A C11 media worker feeds bounded frame and audio buffers; the SDL2 main thread draws the window and status and drives the demo lifecycle. The game itself and renderer handoff are not part of this plan.

**Tech Stack:** Linux, C11, SDL2 2.0.18+, static `libwebp` (headers and archive, not SDL_image), reference `stb_truetype`, Python 3.10+ stdlib for the packer and tests.

**Spec:** `docs/superpowers/specs/2026-11-30-me2-loading-screen-design.md`

## Global Constraints

- Keep `reference/`, `source/style/loading.mp4` and `source/style/korataki.otf` unchanged. Do not add generated media or executables to source.
- No FFmpeg, `libav*` or dynamic `libwebp` in the player; no SDL_ttf. The packer accepts already exported media and uses no external codec.
- Korataki 30 px at 1280×720 and 1×; white, top right, right aligned; no outline, panel, or progress bar. Status order: launch, files, libraries, shaders.
- No game/D3D9 integration, launcher redesign or Android work. Do not initialize Git; commit steps apply only if a repo already exists.

## Review Focus

- Truncated or out-of-bounds frame index → `test_bad_index_falls_back` (task 2).
- Loop boundary splits an audio callback → `test_loop_crosses_callback_boundary` (task 2).
- No usable audio device → `test_audio_unavailable_keeps_video` (task 3).
- Exit during a stalled loader or full frame queue → `test_quit_during_stall` (task 3).
- Unknown progress totals → `test_unknown_totals_do_not_invent_percent` (task 3).

---

### Task 1: Offline frame packer and format contract

**Files:** Create `tools/loading/pack.py`, `source/loading/FORMAT.md`, `tests/test_loading_pack.py`.

**Interfaces:** `pack(frame_dir: Path, wav: Path, fps: int, output: Path) -> None`; CLI `python3 tools/loading/pack.py --frames DIR --wav INPUT.wav --fps N --output NEW_DIR`. Produce `loading.wpk` and `loading.wav`.

- [ ] **Write tests.** `test_pack_two_frames`: given two ordered RIFF/WebP fixtures and a 48 kHz stereo 16-bit WAV with two frame durations at 24 fps, assert exact little-endian header `struct.pack('<4sIII', b'M2V1', 24, 2, 0)`, offsets `40` and `40 + len(frame0)`, payload order, and byte-identical WAV. `test_mismatched_duration`: give audio one sample-frame short; assert `ValueError` matching `duration` and no output directory. `test_reject_frame_gap` gives `000000.webp` and `000002.webp`, asserts `ValueError` matching `sequence`.
- [ ] **Run red:** `PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p test_loading_pack.py -v`; expect missing packer.
- [ ] **Implement packer and document disk layout.** Header: magic, FPS, count, reserved zero; each entry has absolute `u64 offset`, `u32 length`, in index order, no padding. Frames named `000000.webp` onward, independent still images. Validate sequential names, RIFF/WebP signature and lengths before output; FPS in 1–60 and divides 48000, count 1–100000, frame length 1–8 MiB. WAV is PCM S16LE stereo 48 kHz, exactly `count * (48000 / fps)` sample frames. Document that the exporter resamples and trims or pads to that boundary; do not silently change audio in packer. Packer refuses an existing output path and copies by streaming.
- [ ] **Run green:** same command, all pass without game or user media. If Git is available, commit these three files as `feat: pack loading screen assets`.

### Task 2: Independent media playback core

**Files:** Create `source/loading/media.h`, `source/loading/media.c`, `source/loading/Makefile`, `tests/loading/test_media.c`, `tests/loading/make_fixture.py`.

**Interfaces:** `Media *media_create(const char *pack, const char *wav);` starts asynchronous preparation; `MediaState media_state(const Media *)` (`MEDIA_BUFFERING`, `MEDIA_READY`, `MEDIA_ERROR`); `bool media_start(Media *, bool request_audio);` starts clock after priming, returns whether SDL audio is active; `bool media_next_frame(Media *, uint64_t now_ns, MediaFrame *out);` returns newest due frame (pixels valid until `media_release_frame(Media *, const MediaFrame *)`); `MediaStats media_stats(const Media *)` exposes `frames_shown`, `frames_dropped`, `audio_underruns` and `audio_frames_consumed`; `void media_cancel(Media *);` is nonblocking; `void media_destroy(Media *);` joins only during shutdown. Expose pure `uint32_t media_frame_index(uint64_t audio_samples, uint32_t fps, uint32_t count)` for 48000 Hz sample positions. The test-only command `python3 tests/loading/make_fixture.py NEW_DIR` invokes the packer for a 24 fps one-frame synthetic clip with exactly 2,000 PCM sample frames, used by both test targets.

- [ ] **Write tests.** `test_clock_at_frame_boundary`: at 24 fps and 2 frames, assert indices `0,0,1,0` at sample positions `0,1999,2000,4000`. `test_bad_index_falls_back`: give an index entry ending one byte beyond file, wait with a finite timeout and assert `MEDIA_ERROR`, with no frame published. `test_loop_crosses_callback_boundary`: use fixture with a 48,000 Hz WAV period of 2,000 sample frames and 512-frame callbacks; verify the audio producer repeats the same sample pattern across the 2,000 boundary and the video clock wraps there. Run through the actual buffer-fill path with SDL dummy audio or a private C test entry point, not sleeps as the source of expected sample positions. Include a successful decode test using a bundled tiny synthetic WebP fixture created from known pixels, never the user clip.
- [ ] **Run red:** `make -C source/loading check-media`; expect absent build target/API before implementation.
- [ ] **Implement media API and build target.** `WEBP_CFLAGS` and `WEBP_ARCHIVE` overridable; link the archive directly, with a clear missing-archive diagnostic. One worker checks file sizes and index before reads, validates image dimensions up to 1920×1080, and decodes into three preallocated RGBA slots; publish only complete frames. Audio uses a bounded SPSC PCM ring (8192 stereo frames; prime at least 2048), with worker reads before media start and a nonblocking real-time consumer. The worker prioritizes audio refill before another frame decode. Validate WAV via bounded RIFF chunk walk and PCM invariants; do not load full WAV. Both channels share one period; at real or missing-audio clock use the same index rule. Late video frames can be skipped; report underruns as inserted silence buffers, not inferred audible glitches. Shutdown signals cancellation before any join; do not hold a renderer- or callback-visible lock on I/O.
- [ ] **Run green:** `make -C source/loading check-media WEBP_ARCHIVE=/absolute/path/libwebp.a` (or default archive if installed); expect all media tests pass. If Git is available, commit task files as `feat: add asynchronous WebP and WAV playback`.

### Task 3: SDL2 window and stress demonstration

**Files:** Create `source/loading/demo.c`, `source/loading/status.h`, `source/loading/status.c`, `source/loading/README.md`, `tests/loading/test_demo.py`; extend `source/loading/Makefile`.

**Interfaces:** Executable `build/loading/me2-loading-demo PACK WAV FONT [--stress] [--no-audio] [--demo-exit-ms N]`; `loading_status_format(char *out, size_t capacity, const LoadingStatus *snapshot)` formats newline-delimited text. `LoadingStatus` has phase, file done/total, library done/total, shader created/compiled/cached and failure text. Zero total means unknown. Stdout metric record includes `first_window_ms`, `first_video_ms`, `max_event_gap_ms`, `frames_dropped`, `audio_underruns`, `audio_frames_consumed`, `iterations_during_stall`, `exit_while_stalled`, and `audio_active`.

- [ ] **Write tests.** `test_unknown_totals_do_not_invent_percent` asserts line order `Готовность запуска`, `Файлы`, `Библиотеки`, then `Шейдеры`, with no `%` before a determinate total. `test_audio_unavailable_keeps_video`: run with an unavailable SDL audio driver and generated valid assets; assert `audio_active == 0` and a reported first video frame. `test_quit_during_stall`: start first status paint, then activate the two-second simulated loader stall, trigger a synthetic SDL quit via `--demo-exit-ms 1200`, and assert `exit_while_stalled == 1` and `iterations_during_stall > 0` (use a generous subprocess timeout plus these lifecycle metrics; no tight scheduler threshold). With SDL dummy audio on this run also assert `audio_active == 1` and `audio_frames_consumed > 0`. `test_missing_asset_keeps_window_responsive` supplies a missing pack, asserts a status-only fallback in the log and a clean user-requested exit.
- [ ] **Run red:** `make -C source/loading check-demo`; expect missing executable/status interfaces.
- [ ] **Implement window and checks.** SDL paints initial status before starting media preparation and simulated loading; SDL receives events and uploads video on the main thread. Use `stb_truetype` and `source/style/korataki.otf`, rasterized at 30 px at 1280×720, top/right margins 3%/2.5% from the mockup. Cache rendered text by snapshot and viewport size, use cover fit, do not render a bar. Simulate two-second stall and modest CPU load without holding status locks. Publish status atomically or use try-lock with last snapshot. The demo labels simulated data and supports a simulated first-present event (stops both audio and video), plus an error state (stops playback but the window stays). Cancel work promptly on quit. In the stress test the simulated worker is cooperatively cancellable even while waiting.
- [ ] **Run green:** `make -C source/loading check WEBP_ARCHIVE=/absolute/path/libwebp.a`; expect media + demo suite green, with dummy SDL video/audio only for automated integration. Run the packer test command and existing `PYTHONPATH=source/recomp python3 -m unittest discover -s tests -v`.
- [ ] **Document and exercise the real clip.** Export a short excerpt of `loading.mp4` at 24 fps into still frames and 48 kHz stereo PCM WAV using a local editor/export tool. Convert exported stills to WebP offline if needed (e.g. `cwebp`; not a player dependency). Compare size and normal/`--stress` playback metrics on the same host. Record window/audio behavior on actual devices only when available; otherwise report the precise display, audio or asset-prep blocker. Inspect `readelf -d build/loading/me2-loading-demo` for no `libwebp` or `libav*` NEEDED entries (check `ldd` as well). No installation via package manager without approval; prefer an explicitly supplied static archive and matching headers. Document how to build and run the demo without FFmpeg.
- [ ] **Checkpoint:** if Git is available, commit source, docs and synthetic tests as `feat: show ME2 loading video in SDL window`; never stage generated packs or executables.
