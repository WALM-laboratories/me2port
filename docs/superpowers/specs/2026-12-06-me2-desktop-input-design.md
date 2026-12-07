# ME2 desktop input — first playable milestone

## Goal

Use the native ME2 window to pass the title screen, navigate the menu and control the first playable scene with a keyboard and mouse. The ME1 Linux port is the desktop input reference; the original ME2 under Wine is the reference for ME2's guest-visible behavior. Protect `game/` and `reference/`.

## Approaches

- **Use the ME1 input mapping and guest HLE entry points in ME2's existing SDL event loop.** This keeps the ME2 startup view and same-window handoff, and gives both Wayland and X11 the same input path. This is the proposed approach.
- Import the whole ME1 desktop front end. It has more ready-made platform behavior but would replace ME2's existing loading and window lifecycle and couple unrelated changes to the first gameplay milestone.
- Inject or synthesize one key in the guest. Useful as a diagnostic only; it cannot establish a working player-input path.

## Design and verification

- `source/startup/` owns the host bridge. Route physical key press/release to guest virtual keys and DirectInput, and route pointer motion, buttons and wheel through the existing guest entry points. Use frame coordinates for menu pointing and relative motion for gameplay where the guest requests it. Clear forwarded pressed state on focus loss; allow the compositor to retain host shortcuts and avoid global hooks or grabs.
- Run input through the ordinary window loop, including the single-window loading entry point. The loader view should not deliver stale presses when the guest takes over. The first guest present can still be a Bink movie and does not establish that the title is ready.
- Verify which guest window, message queue or polling path consumes the input before changing guest window activation. `hle_ui_key` already updates polling state even without an active window, and the ME2 placement handler can activate the window. An earlier diagnostic did not establish activation as the root cause of failed title input.
- Test real event → guest state delivery, including release on focus change and a positive mouse path. In a bounded real run keep evidence of title → menu → first controllable scene; check the same input behavior on Wayland and X11, labelling uncovered paths. Treat a null guest dispatch as a separate startup failure. Controller support, Android input and performance changes are outside this first desktop step.
