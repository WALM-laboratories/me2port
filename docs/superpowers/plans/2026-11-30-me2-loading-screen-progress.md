# SDD ledger — plan: docs/superpowers/plans/2026-11-30-me2-loading-screen.md

- [x] Task 1: media packer
- [x] Task 2: playback core
- [x] Task 3: SDL2 window and stress demonstration

Pre-flight: Task 1 → Task 2: M2V1 timeline and validated PCM; Task 1/2 → Task 3: shared fixture, media API and build target.

Ruling: no Git or worktree, so keep the ledger in the workspace; no commit-based rollback. Extract Ubuntu libwebp-dev into `/tmp/opencode/me2-webp-sdk` without installing system packages; explicit build flags point to this SDK.

Task 1: complete — four offline packer tests RED→GREEN.

Task 2: complete — missing target RED; real 1×1 decode, invalid index and PCM wrap tested GREEN using the extracted static archive. Initial fixture was replaced with a verified 1×1 encoding after RIFF-length validation rejected it.

Task 3: complete — missing demo target RED; dummy SDL checks GREEN; actual window/audio-device runs with a six-second user-clip excerpt. Clip path `/tmp/opencode/me2-loading-clip.F5Yk1N/packed`; 5,139,178 bytes of WebP and 1,152,044 bytes of WAV. Final runs used actual SDL drivers, not dummy, and reported 0 frame skips and 0 audio underruns in both modes. First video was 394 ms normally / 380 ms under stress, max event iteration gap (including audio device setup) 186 / 192 ms, 405 loop iterations during the simulated stall. No audio hardware measurement or visual inspection claim. `readelf`/`ldd` showed no dynamic libwebp or libav dependencies.

Final review: no Critical findings. Fixed live-loop media join, audio clock quantum estimation, mismatched RIFF/PCM validators and font trust boundary. RED→GREEN for audio clock and cancellation, PCM metadata and partial sample frame, and unapproved font tests. Final suite: 21 root Python tests, 5 dummy SDL demo tests, and C media checks. README written; balanced SDL audio references and documented ownership.

Ruling: used existing GStreamer and Pillow to export a short real clip locally (GStreamer's installed MP4 decoder uses libav) — no ffmpeg command and no runtime codec dependency — a reproducible no-libav conversion requires exporting frames and WAV from another editor; full asset remains unconverted.

Final: Ruling: real-display/audio, the demo clip, and linker inventory were verified by the executor rather than the reviewer — measurement is SDL-side, not physical audio; no claim about game integration, renderer handoff, or other desktops.

Final: minor (deferred): deterministic barrier with a deliberately stalled media worker and multiple audio samples during the same stall, and repeated SDL caller-reference test. Current tests cover cancellation/PCM clock directly, and actual stress run plus the dummy exit check cover the demo behavior on this host.
