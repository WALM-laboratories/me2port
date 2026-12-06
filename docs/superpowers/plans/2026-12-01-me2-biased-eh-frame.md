# ME2 Biased EH Frame Implementation Plan

**Goal:** Resume `0093DF06` inside its live generated owner, without changing guest files or exception semantics.

**Design:** The recompiler recognizes `push ebp; lea ebp,[esp+disp]` in landing owners and supplies the corresponding match key in the existing runtime fields, without changing their ABI. Unlike a global offset or a game-address workaround, this keeps standard and unrecognized prologues on the existing path. The adjusted `entry_esp` is a match key only, not a change to the guest stack.

- [x] Reproduce incorrect longjmp at the old anchor in a generated synthetic owner with the ME2 prologue and the real donor matcher.
- [x] Emit the exact match key, preserving legacy behavior for other owners; verify ordinary, shifted, and wrong-anchor cases.
- [x] Regenerate ME2, rebuild, and verify continued execution at the real landing. Check frame output separately.

No Git repository is present. Leave `game/` and `reference/` untouched.

RED: the shifted case selected the old EBP address and returned 5; the ordinary case passed. GREEN: 31 Python tests, 23 runner tests, 10 startup-session tests, 5 loading-demo tests and the media fixture passed. The loading tests used the existing binaries because a fresh loader build requires an explicit static libwebp archive that is not available in the tested paths.

Independent review found no blocker for the observed owner. The extended fixture checks two live activations of the same shifted owner and runs a generated epilogue, checking restored ESP/EBP and the emptied EH chain. Removing the emitted exact EBP key in memory specifically makes the nested case fail (exit 6). The live run is still needed for end-to-end coverage of CRT indirect dispatch. The recognizer does not prove arbitrary later EBP reassignment safe; the two matching owners in this ME2 image use the initial biased frame for their handlers.

Live verification: regeneration changed only `code_055.c`; `image.bin` was byte-identical. The runner rebuilt successfully. With `ME1_TRACE_EH=1`, `build/startup/eh-confirm.Ad8BGl2m/runner.log:69` confirms `landing 0093df06 in frame of 0093d790 (ebp 003fdc18, esp 003fdb98)`. Startup proceeded to DirectInput mouse initialization, then faulted at the unimplemented `USER32.dll!MonitorFromWindow`; a later fault names `USER32.dll!SetWindowsHookExW`. No Direct3D device creation or `FIRST_PRESENT` was observed; the logged `CreateDevice(GUID_SysMouse)` is DirectInput.
