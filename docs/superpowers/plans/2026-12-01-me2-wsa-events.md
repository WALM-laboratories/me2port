# ME2 Winsock event compatibility

**Goal:** Allow the ME2 worker to wait on local Win32 events using the Winsock ABI. No host sockets, network services, or renderer changes.

**Design:** Adapt `hle_thread.c` in the build tree. Register the Winsock event APIs with the no-global-lock flag and reuse the donor's event object and wait implementation. Validate all event handles under the existing object lock before waiting. Alertable waits are out of scope (ME2's observed wait is non-alertable).

- [x] Reproduce missing calls through the runner import registry, then verify manual reset, wait-any/all, errors and zero-timeout polling.
- [x] Rebuild and replay actual startup, distinguishing headless presents from `FIRST_PRESENT`.
- [x] Check the donor's native-window lifetime requirements before integrating a real window separately.

RED: the fixture stopped at missing `WSACreateEvent`. GREEN: 27 runner, 31 Python and 10 startup-session tests passed. Actual ME2 (`build/startup/wsa-confirm.JrDJDb2p/`) passed the former Winsock wait blocker, created D3D9, and ended at missing `IMM32.dll!ImmGetContext`. The GLES report shows zero frames, zero shown; no `FIRST_PRESENT` event. Alertable waits remain unsupported.

Native window boundary: the donor SDL bridge is in `reference/linux/me1_linux.c`, and `reference/runtime/me1_platform.h` requires the display and visual before D3D9 device creation. Pass an owned `Me1Window` to `me1gl_set_window`, keep it alive as long as the renderer can use it, and track drawable pixels on resize. Keep the loader independent and test a successful present to the actual game surface before hiding it; do not hide on window creation or a headless swap. No native window code was added in this Winsock change.

## Optional IME and first headless frames

ME2's startup checks `ImmGetContext`, tries `ImmCreateContext` if absent, and explicitly permits both to return null (`00965E06`–`00965E33`). The runner now reports that no guest IME context is available, without manufacturing a handle or enabling host IME. The fixture failed before the imports were registered and passed afterward: 28 runner, 31 Python and 10 startup-session tests.

Live runs passed IMM32. Two ordinary runs failed on a null guest call at different sites (`build/startup/imm-confirm.NcGb1Aac/` and `build/startup/imm-replay.75h2emet/`); the latter had a virtual dispatch at `008EF558`. Under GDB (`/tmp/opencode/me2-iat-null.yrlbIqbs/`) the original Sleep and QueryPerformanceCounter IAT slots were populated at guest entry, neither watchpoint fired, and the renderer logged over 2,100 headless frames before the diagnostic timeout. This proves offscreen rendering in that run, not stable startup or visible presentation. Do not assume IAT overwrite or suppress a null call. Capture the function-pointer source in a failing run and keep the native window integration and visible-present check separate.
