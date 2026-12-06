# ME2 USER32 startup compatibility

**Goal:** Use the runner's configurable virtual monitor and acknowledge ME2's guest keyboard-hook registration without touching Linux Super or the desktop input stream.

**Design:** Add a ME2-only adapter to the donor USER32 build. Use the existing screen geometry shared with Direct3D, without claiming native multi-monitor or Android display integration. Return guest-only tokens for ME2's low-level keyboard hook; unhook and chain termination are local bookkeeping only. Do not install a host listener, call the guest hook, or alter the donor message queue. Keep `game/` and `reference/` untouched.

- [x] Reproduce missing APIs through the runner's actual import registry; test configurable geometry, monitor defaults, and the guest hook token lifecycle.
- [x] Implement monitor queries and guest-only hook registration; rerun tests.
- [x] Rebuild and run ME2; distinguish DirectInput from Direct3D device creation and report the first remaining fault.

RED: the monitor and hook calls were missing. GREEN: 25 runner, 31 Python, and 10 startup-session tests passed. Monitor geometry was tested at 1280×720, 1080×2400, and 2560×1440. No native input hook is installed; there is no real Android or multi-monitor query yet.

Live replay (`build/startup/user32-confirm.WmbrsmSw/`): the previous USER32 faults are absent, ME2 resumed at the fixed exception landing and initialized the DirectInput mouse. The first new fault is `USER32.dll!GetWindowPlacement`. No D3D device or `FIRST_PRESENT` was observed.

## Normal window placement

ME2 calls `GetWindowPlacement` with a 44-byte `WINDOWPLACEMENT`, replaces the rectangle, clears flags, sets `SW_SHOWNORMAL`, and immediately calls `SetWindowPlacement` (`00954AA4` / `00954AE5`). Implement the pair together, backed by the existing guest window, rather than acknowledge setters without moving it. This scope does not add native window ownership, minimized/maximized restore state, or host window moves.

- [x] Reproduce the missing pair with a fixture that reads, changes, applies, and re-reads a guest window rectangle.
- [x] Implement normal placement and reject malformed input without modifying the window.
- [x] Rebuild and replay startup; report whether Direct3D device creation or presentation is observed.

RED: the round-trip fixture stopped on the missing `GetWindowPlacement`. GREEN: 26 runner, 31 Python and 10 startup-session tests passed. Actual ME2 (`build/startup/placement-confirm.I6TcSm5L/runner.log:73–98`) created an `IDirect3DDevice9` at 800×600 and uploaded textures through the GLES backend, which initialized in surfaceless mode. Zero frames were presented; the first new runtime fault was `WS2_32.dll!WSAWaitForMultipleEvents` on a worker thread. Neither `game/` nor `reference/` was changed.
