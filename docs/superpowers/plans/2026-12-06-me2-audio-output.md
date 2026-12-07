# ME2 Desktop Audio Output Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans for inline implementation and independent review.

**Goal:** Route ME2's Bink/DirectSound and OpenAL audio through the shared software mixer to a real desktop device instead of the null sink.

**Architecture:** Keep the existing OpenAL/DirectSound HLE mixer in `reference/runtime/hle_al.c`. Install the same SDL2 output device that ME1 uses (`reference/linux/me1_linux.c`) as `hle_al_out_open`/`hle_al_out_start` from a runner-side adapter. Expose `dsound.dll` through the scoped system HLE module registry so Bink's runtime `LoadLibraryA("DSOUND.DLL")` and `GetProcAddress("DirectSoundCreate")` path resolves to the existing mixer.

**Tech Stack:** C, SDL2 audio, existing loader/HLE registry, GNU Make.

**Spec:** [ME2 desktop input](../specs/2026-12-06-me2-desktop-input-design.md)

## Global Constraints

- No placeholder device or fake mixing: the chosen device is the SDL2 backend that actually opens; without one, keep the existing null sink.
- Do not change the mixer's guest-visible semantics, format handling, or buffer ownership.
- Preserve the `ntdll.dll` module, `RtlUnwind`, PhysXDevice and both production runner modes.
- Keep `game/` and `reference/` unchanged. No Git in this workspace.
- `ME2_AUDIO=0` and the existing `ME1_DSOUND=0` remain explicit opt-outs.

## Review Focus

- Device open happens once, from the guest's first `alcOpenDevice`/`DirectSoundCreate`; callbacks use the mixer's declared stereo s16 contract.
- No deadlock between the guest HLE lock and the SDL audio thread; silent periods do not monopolize the callback.
- Module lookup by name still rejects unregistered DLLs and preserves the `DSOUND.DLL` module handle ≥ `0x20` expected by Bink.
- Shutdown closes the device and does not leave a thread pulling guest memory.

### Task 1: Install the SDL2 device from the ME2 runner

**Files:** `source/startup/audio.c`, `source/startup/audio.h`, `source/startup/runner.c`, `source/startup/Makefile`.

- [x] Add the runner-side adapter that calls `SDL_InitSubSystem(SDL_INIT_AUDIO)`, opens stereo s16 at the mixer rate, pulls `hle_al_render` from the callback, and starts the device. Report the actual driver and rate on stderr; fall back to the mixer's null sink when no device opens.
- [x] Install the hooks from `prepare_guest`, before guest entry, so both the plain window and the combined loading paths use the same output. Honor `ME2_AUDIO=0`.
- [x] Add the focused fixture (`tests/startup/fixtures/test_audio_guest.c`, `make check-audio`) that drives real `LoadLibraryA`, `GetProcAddress`, `DirectSoundCreate`, a secondary buffer, lock/fill/unlock, play, and cursor advance on `SDL_AUDIODRIVER=dummy`, then opens the OpenAL device through the module.

### Task 2: Expose DSOUND.DLL through the scoped system modules

**Files:** `source/startup/system_dlls.inc`.

- [x] Register `dsound.dll` alongside `ntdll.dll`; resolve `DirectSoundCreate`, `DirectSoundCreate8`, ordinal 1 and ordinal 11 to the existing `hle_al.c` implementations. Keep the module a process-lifetime HLE image without a guest `DllMain`.
- [x] Rebuild both runners and confirm the dynamic Bink path resolves: `LoadLibraryA("DSOUND.DLL") -> 77fe0000`, then `[dsound] DirectSoundCreate -> ...`.

## Execution evidence

- `build/startup/desktop-input/audio-verify.log`: `check-audio` passed. The fixture reports `[me2] audio: SDL2 dummy, 48000 Hz`, `[al] output: SDL2 dummy 48000 Hz stereo s16`, two `DirectSoundCreate` calls, a play cursor of 4096, and a nonzero OpenAL device.
- `build/startup/desktop-input/audio-runner-build.log`: `all media-compat media-fixtures` rebuilt the plain runner, media runner, and both Task 5 fixtures with the adapter.
- `/tmp/opencode/me2-audio-run.gNi2nm/game.log`: real X11 run. `LoadLibraryA("DSOUND.DLL") -> 77fe0000`; `[me2] audio: SDL2 pulseaudio, 48000 Hz`; `[dsound] DirectSoundCreate -> 202386b0 (software buffers on the SDL2 pulseaudio mixer, 48000 Hz)`.
- `/tmp/opencode/me2-long-audio/game.log`: real Vulkan/GLES run with `ME1_GL=1`. Bink created a primary and a 106496-byte secondary buffer (2 channels, 16-bit, 44.1 kHz), called `Play` 21 times across both movie audio devices, and the mixer reported `25.9 s mixed` for DirectSound and `82.8 s mixed` overall. The run reached 192 shown frames, then hit the known zero-dispatch fault at `00919206` (`eax=00000300 ecx=1a3df91c edx=00000000 edi=05ab5280`, stack return `00919208`). That fault is the same crash family under separate investigation; it is not an audio-path failure.
- `me2-gl-audio.gb6cQf`: control run without the GPU backend stopped after `CreateWindowExW`/`CreateThread` in the null renderer. With `ME1_GL=1` the same audio build continued through DirectInput, `CreateDevice`, and presentation, so the earlier stall is the pre-existing null-backend path, not the audio adapter.
- Ruling: audio device ownership stays in the runner adapter; the mixer remains the single implementation of OpenAL/DirectSound semantics and the null sink remains the no-device fallback. No global timer or guest-visible state was added.
