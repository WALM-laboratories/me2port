# ME2 Single-Window Loading Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Show the loading media and then the real ME2 title screen in the same native window.

**Architecture:** The main thread owns SDL and the loading view while a worker initializes and runs the guest. The EGL and Vulkan presenters request a one-way release of the loading renderer before creating their native surfaces; existing successful-swap hooks confirm the first game frame.

**Tech Stack:** C11, pthreads, SDL2, static libwebp, EGL/GLES, Vulkan, Python unittest.

**Spec:** `docs/superpowers/specs/2026-12-04-me2-single-window-loading-design.md`

## Global Constraints

- Окно не скрывается, не пересоздаётся и не заменяется вторым.
- Не нужно ждать конца ролика, если игра уже готова к выводу.
- Не допускается одновременный вывод двух рендереров на одну поверхность.
- Не менять `game/` и `reference/`, не выполнять Git-операции.
- Отдельный демостенд и запуск раннера без заставки остаются доступны. Ввод, меню и исправление нестабильного гостевого запуска вне задачи.

## Review Focus

- Fake/headless draws must neither take the window nor emit `FIRST_PRESENT` (task 1).
- A repeated surface creation after resize must not restart loading or wait for release a second time (task 1).
- Closing during a pending transfer must not leave the process blocked (task 1).
- A damaged media pack must leave status visible and must not prevent a later handoff (task 2).
- A controlled game startup error before transfer must show status until close, rather than disappear (task 2).

### Task 1: Hand over the native drawable exactly once

**Files:** `source/startup/native_window.{c,h}`, `source/startup/instrument_d3d.py`, `source/startup/runner.c` (test-only entry), `tests/startup/test_native_window.py`.

**Interfaces:** Main-thread accessor `SDL_Window *me2_window_sdl(void)`; main-thread `void me2_window_arm_handoff(void (*release)(void *), void *context)`; presenter-thread `bool me2_window_acquire_for_present(void)` returns false if closed before release. Existing `me2_window_poll(int)` services the request and runs `release` before acknowledging it. With no handoff armed, acquisition is an immediate success.

- [ ] Add `test_first_present_reuses_loader_window`: test-runner mode `--test-window-handoff` paints a loading frame, issues a synthetic game draw from a worker, and asserts `D3D9` alone did not release the loader, release ran exactly once on the main thread, SDL window ID and XID are unchanged, and stdout ends with one `M2\tFIRST_PRESENT`. Exercise repeat acquisition and quit with a pending request in the same fixture or separate test modes. Retain the existing headless/real-window comparison.
- [ ] Run `make -C source/startup check-runner` and `ME2_TEST_NATIVE_WINDOW=1 python3 -m unittest discover -s tests/startup -p test_native_window.py -v` on X11 (use `xvfb-run -a` if needed). The new test must fail because the mode/handoff does not yet exist.
- [ ] Implement the mutex/condition-variable handoff in `native_window.c`. Insert the acquisition call via `instrument_d3d.py` before real desktop surface creation in EGL `win_surface` and the Vulkan desktop surface branch. Keep fake/headless paths and post-swap `FIRST_PRESENT` semantics untouched. Do not hold the handoff mutex while destroying SDL resources; cancellation must wake a pending waiter.
- [ ] Rerun the same checks; expect the unchanged headless case and successful same-window X11 fixture. Record results here; no commits.

### Task 2: Play the existing loading media in the runner

**Files:** `source/loading/view.{c,h}` (new), `source/loading/demo.c`, `source/startup/{runner.c,events.c,events.h,Makefile}`, `source/loading/Makefile`, `tests/startup/test_native_window.py`, `source/{loading,startup}/README.md`.

**Interfaces:** `LoadingView *loading_view_open(SDL_Window *, const char *wpk, const char *wav, const char *font)`; `void loading_view_tick(LoadingView *, const LoadingStatus *)`; `void loading_view_close(LoadingView *)` releases playback/paint resources, never the `SDL_Window`. Runner opt-in: `--window --loading-wpk PATH --loading-wav PATH --loading-font PATH`; all three paths required together. An optional `void startup_set_observer(void (*observer)(const char *, void *), void *context)` forwards the existing protocol lines to the combined runner even without an external fd. Existing `--events-fd` behavior stays unchanged.

- [ ] Add fixture tests: `test_loading_invalid_media_keeps_status` checks a status-only frame and subsequent successful handoff with an invalid WPK; `test_loading_preflight_error_stays_visible` checks that missing images produce a visible error status and do not close the window before a synthetic close event. Keep existing session/runner and standalone-demo tests unmodified in behavior.
- [ ] Run the new fixture tests and verify they fail before implementation.
- [ ] Extract the shared loading view from `demo.c`; use its existing `media.c` and status formatting. In combined mode use a software SDL renderer so the loading view does not retain an EGL/Vulkan surface. Register the observer before starting the worker and copy status/error data across a mutex; SDL updates remain on the main thread. Run preflight/module attach/guest entry in the worker in combined mode, but preserve legacy option behavior and the guest stack size. On controlled pre-handoff failure retain the error view until exit by the user. Reuse the existing generated font build rule and libwebp settings. Document the direct combined launch command with full media.
- [ ] Run `make -C source/loading check check-startup`, `make -C source/startup check-runner all`, and the X11 suite from task 1. Check that the normal runner and demo still build and the new fixtures pass.
- [ ] With Wayland and the existing SPIR-V library, run the real combined mode using `ME1_RENDERER=vulkan`, `ME1_SPV_LIB`, and `build/loading/full/loading.{wpk,wav}`. Capture a visible loading frame and a real title frame from the same window and correlate native identity with `FIRST_PRESENT`. Report build, fixtures, and real-window evidence separately; if the known guest fault or environment blocks the real test, report it as unverified. No commits.

## Execution record

- [x] Built the combined runner locally; no Git/worktree operations. Task 1's handoff is consumed directly by task 2. Runner tests: 28 passed; native tests: 7 passed, including Wayland/GLES and Wayland/Vulkan with a synthetic frame, X11/GLES, cancel, fake presentation, bad media, and an initialization error. Loading media fixture, 5 demo tests, 10 session tests and 31 Python tests also passed.
- [x] Reviewed by a separate agent. Fixed premature handoff on a fake backend and blocked opens of nonregular media files; added regression checks. Fixed fixed-path font header generation with a caller-specific `BUILD`.
- Ruling: defer native-surface binding until the first valid backbuffer on a capable desktop presenter, not device creation — a presenter can create its surface before the game submits a frame. A failed first native presentation is still distinct from a successful `FIRST_PRESENT`.
- Ruling: Wayland loads through `wl_shm` and X11 through a software SDL renderer — an SDL EGL-backed loading view can recreate a Wayland surface or leave EGL ownership behind at handoff. The software Wayland path adds a `wayland-client` dependency and requires CPU copies. The native regression checks one toplevel and a successful Vulkan presentation on the same surface.
- Ruling: the view is built from `demo.c` as a separate object to share the existing text and paint functions; the standalone demo retains its original playback/metrics loop. Unifying those loops later would reduce duplication, but risks changing the demo's diagnostics in this change.
- Ruling: validated errors returned by the host startup code stay in the window; guest paths that terminate the entire process remain process exits. Intercepting guest `ExitProcess` would change runtime semantics outside this handoff. The window can still disappear on those paths.
- [ ] Real Wayland/Vulkan title-frame proof: `build/startup/single-window.iuGNsk/{log,events}` records one Wayland toplevel and repeated buffer commits with the full package. The guest hit the known `dispatch: no function at target` fault before any real frame or handoff. The synthetic window tests do not establish that the real title screen was reached.
