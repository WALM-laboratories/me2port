# Mass Effect 2 Linux Port — Agent Entry Point

## Project Goal
Port Mass Effect 2 to Linux using a static recompiler (PE32→C→Linux x86-64), then to Android.
Immediate milestone: a visible ME2 frame after the full loading screen, stable startup, and handoff.

## Current State (as of 2026-12-04)

### What Works
- **First visible ME2 frame captured**: `build/startup/table-provenance/frame1.png` (513,347 bytes) and `frame2.png` (513,743 bytes), 800×600, window `0xe00002`. Both show the real title screen: MASS EFFECT 2 logo, "Нажмите любую клавишу", BioWare and EA marks, legal text. Captured by `capture.sh`, which loops the diagnostic runner until `FIRST_PRESENT` and grabs the native window with `xwd`.
- **Real render throughput measured**: `run43` reached `FIRST_PRESENT` and rendered 3,240+ frames at ~51 fps — 461 draws/frame, 498,161 primitives/frame, 1,635 objects, 7.6 ms/frame GPU.
- **Reproducible PE32→C recompilation**: 71,702 ME2 functions, 3,317,848 instruction occurrences, 5 unsupported (`aas`×4, `pfrcp`×1). Regenerated image matches saved SHA-256; real preflight 10/10.
- **Startup compatibility fixes**: command-line parsing, integer resources, processor info, D3DX SDK check `(32,39)`, matrix inverse (`d3dx10_39.dll!D3DXMatrixInverse`).
- **Real PhysX 2.8.0 integration**: `NxCreatePhysicsSDK` returns valid handle; all 28 Core CUDA imports and 48 Umbra imports verified.
- **Full loader media**: 8,651 WebP frames (1280×720/24 fps, 360.458 s), 17.3M stereo PCM pairs (48 kHz). SDL playback tested past `D3D9`.
- **Loader window & handoff protocol**: `FIRST_PRESENT` detection, hide-without-killing supervision implemented and tested.
- **Wine/DXVK baseline verified**: Working 1920×1080 title screen captured; byte-for-byte package match.
- **C++ exception landing fixed**: Recompiler emits exact biased-EBP key; nested regression and `ME1_TRACE_EH=1` confirmed.
- **Virtual monitor, guest-only Win-key hook, `Get/SetWindowPlacement`**: Real ME2 passes these and creates `IDirect3DDevice9` at 800×600 with GLES uploads.
- **X11 `--window` mode**: EGL + presenter attach to native window; synthetic clear/present emits `FIRST_PRESENT` only with real window.
- **Test suites passing**: 28 runner, 31 Python, 10 startup-session, native smoke test.

### Retired Theory: Allocator Corruption (do not re-investigate)

The `run21.log` chain — wrapped free-block counter `0xB8EA4073`, block address outside its pool page, `memcpy` with `length=0` at `009DD49A`, published slot 0 zero, read at `008EF55A` — was an **artifact of that diagnostic build**. It does not reproduce:

- Runs 22–48 report `result_outside_descriptor_page=0` and `zero_length_with_nonzero_source=0`.
- Pool-liveness tracking reports `stale_pool_uses=0` across 3,696–3,789 created and 1,368–1,450 released pools.
- Only three guest instructions write the free-block counter `[pool+4]`: `009DD331` (create), `009DD341` (decrement), `009DD5A5` (reset to 1). A stray store is impossible, so the counter cannot be corrupted by unrelated code.
- The liveness detector itself is unreliable: `tag4` reported `stale_pool_uses=2` with `pool=e37a7e3f` and `pool=ad5d18fa`, which are garbage heads, not pool bases (page-collision false positives).

### The Real Blocker: Null Virtual Dispatch

**Symptom**: `Guest fault at 00000000: dispatch: no function at target` at varying return addresses — `004EB588`, `00919208`, `009D5D3A`, `008EF55A`, `0093F8EC`, `00495C96`. `FIRST_PRESENT` is intermittent: `run43` and capture attempts 1–2 succeeded, but the regression test gives at best 1/3.

**Shape**: every faulting site is `call edx` where `edx` is a zero vtable slot:
- `004EB586`: `edx = [[obj]+0x150]`
- `00919206`: `edx = [[obj]+0x10]`
- `009D5D38`: `edx = [[obj]+0x4c]`

**Chain traced end to end** (event kinds 27–32 in `trace.c`):
1. Allocator `00940B50` (called at `004EB429`) returns the pointer. It computes alignment as `edi = (ecx + eax - 1) & ~(ecx - 1)`.
2. `004EB45D` (`mov [edx+esi*4], ebx`) stores it into the array at base `17f27200`.
3. `004EB501` loads it back.
4. `004EB586` calls `[[obj]+0x150]` and faults.

Captured stores: `0e948ace`, `0e948a2e`, `0e94894e`, `0e94886e`, `0e94878e`, `0e9486ae`, `0e9485ce`, `0e9484ee`, `0e94840e` at indices 70–331, stride `0xe0`, all with low two bits `0b10`. The value is deterministic — it appears in `run18`, `run23`, `run35` and `cap1`.

**Root cause chain, confirmed 2026-12-04** (event kinds 36–50 in `trace.c`):
1. `dispatch_call(c, 0x009DCAF0)` reaches the wrapper and `e->fn(c)` returns **nonzero** (`[disp] stage=2 eax=0146fff0`), so `dispatch_call` does not lose `eax`.
2. The wrapper `009DCAF0` itself returns 0 in ~1000 of 1.87M calls per run (`wrap_zero=1004`, `1502`). Its epilogue is `009DCB53 mov edi,eax` → `009DCB5B mov eax,edi` → `ret 0xc`, so the value it returns is exactly what the inner call produced.
3. The inner call at `009DCB50` returns 0: `[table-alloc2] result=00000000 pc=009dcb52`.
4. That inner allocator `009DD420` returns 0 on the zero-size path: `009DD52A` → `009DD534 xor eax,eax` → `ret 0xc`, reached when its size argument is 0 (`[table-zerolen] size=00000000 heap=20008190`).
5. The wrapper is entered with a zero first argument: `[table-enter] this=20000e50 a1=00000000 a2=00000018 a3=00000008`.
6. The call sites that pass that zero are `0040696F`, `00694D9E`, `008F8CE0`, `00690D51` (`[table-nullarg]`), i.e. ordinary "allocate 0 bytes" calls, not the `0093E69E` site.

So the NULL published at `0x129ba2c` is a genuine zero-size allocation result, not a lost register. On Windows `HeapAlloc(h, 0, 0)` returns a valid pointer; the guest allocator here returns NULL, the caller stores it, and a later consumer indexes it and faults. The open question is whether size 0 is what the real game passes (in which case the allocator's zero-size contract must be emulated) or whether an earlier emulation step turns a nonzero size into 0.

**Hypotheses already tested and rejected**:
- *Tagged pointer* (`obj & ~3` is the real object): probe added on every bad store, but `bad_array_stores=0` in `tag1`–`tag7`, so no value was captured. Still open, not confirmed.
- *Alignment*: `ME2_ALIGN_MASK=1` masks the stored pointer to 4-byte alignment at `004EB45D`. Result 1/3, identical to the unmasked 0/2, and `null_vtable_slots=1` still fires at `009D5D38`. Masking does not fix the failures.

**Second failure mode at `009D5D38`**: `tag7` captured `esi=05b086a0`, `obj=[esi+8]=00000000`, so `edx=[[0]+0x4c]=0`. The object is valid; its field at `+8` is null. Stack: `esp=20c6b818`, `ret0=0`, `ret1=0`, `ret2=20c6b838`, tid 4176 — a worker thread, caller frame not recoverable from the pushed arguments.

**Third failure mode at `008EF55A`** — deterministic, and the strongest lead. `test1`/`test2` on the **production** runner fault with identical registers (`esi=17ef78c0`, `eax=0`, `ecx=0x11c`, `ebp=f0000200`), and the index hook reports `base=1a400000 index=0 count=4815 value=00000000`. The read at `008ef542` takes the index from `[esi+0x38]`, and the call chain is `edi=[table+index*4]` → `eax=[edi+0x1c]` → `edx=[eax+0x11c]` → `eax=[edx+0x10]` → `call eax`.

**Root cause narrowed to a NULL table publication (2026-12-03)**. Hooks on every publication site of `0x129ba2c` (`0093E6A3` ×2 copies, `0093A73F`, `008EF76D`) show `rebuilds_nonzero=0` across 19–37 rebuilds per run: **every rebuild publishes NULL as the table base**. The fill loop at `0093E705` does run and does visit index 0 with a nonzero value (`fill_index0=17–21`, `fill_visits≈82,700`), so the earlier "slot 0 is never filled" hypothesis is **disproven** — the loop walks the old array and destroys entries via `00934F10`, it does not populate the new table.

The allocation chain is now named and cleared:
1. `0093E69E` / `008EF76B` call the virtual slot `+8` of the object at `[0x126B6C4]`.
2. That target is `009DCAF0` (vtable `01153DA8`), a critical-section wrapper: `EnterCriticalSection` → virtual call at `009DCB50` → `LeaveCriticalSection`.
3. The inner call at `009DCB50` targets `009DD420` and returns **nonzero** pointers (`0146fff0`, `0147ffc0`, `04046548`, `181ed3c0`), so the allocator is healthy.
4. The wrapper is genuinely entered: the entry hook at `009DCAF7` counts `entries=1,874,118` per run, and the tail dump shows `k=40` → `k=37` → `k=38` with nonzero results.
5. The wrapper returns the pointer correctly: `009DCB53` saves it in `edi`, `009DCB5B` does `mov eax, edi`, and `009DCB6E` is `ret 0xc`. Hooks at `009DCB5D` and `009DCB6E` show `eax=edi≠0` on every one of the 20 sampled calls (`1966e900`, `1a0e45e0`, `181e7ec0`, …). **`eax` is not lost.**
6. The publication at `008EF76D` is **nonzero** in presenting runs (`published=1a27c800`, `1a1bc400`, `17f90000`, `1a1d9600`, `1a7fd800`). The earlier `rebuilds_nonzero=0` was a **counter bug**: `trace.c` tested `a` (the `new_base` argument, always 0) instead of `v` (the published value). Fixed on 2026-12-03.
7. The `0093E69E` call site (kind 39) is **not exercised at all** in presenting runs — the wrapper is reached only through `008EF76B`. So the old `[table-ret] value=00000000` observation came from a non-presenting path and does not explain the fault.

So the NULL publication theory is **retired too**: publications are nonzero, the wrapper returns nonzero, and `rb31`/`rb32`/`rb34`/`rb35` present. The remaining defect is the zero vtable slot on a specific object (`004EB586`, `[obj+0x150]`), which fires only in some runs.

**Null object field at `009D5D38`** — `arg4` captured `caller=bcb3686a arg=053586ac field_m4=00000000 field_mc=01153ad8` (event kind 33, hook at `009d5cf4`). The function computes `esi = arg - 0xc`, so the null field is `[arg-4]`; the object header at `053586a0` holds `01153ad8` at `+0` and flags at `+0xc`. The faulting thread is 4176, a worker.

**Measured stability threshold (2026-12-02)**:

| Runner | Attempts | `FIRST_PRESENT` | Faults |
|--------|----------|-----------------|--------|
| `build/startup/me2-runner` (production) | 3 | **0/3** | 2 × `008EF55A`, 1 timeout |
| `slot-pool-runner` (diagnostic) | 3 | **1/3** | 2 × null dispatch |
| `slot-pool-runner` with rebuild hooks | 10 | **2/10** (`rb6`, `rb8`) | null dispatch at varying sites |
| `slot-pool-runner` with ring buffer | 6 | **3/6** (`rb31`, `rb32`, `rb34`) | `004EB586` |
| `slot-pool-runner` + wrap/slot150/watch hooks | 1 | **1/1** (`rb35`, 5640 frames) | none |
| `slot-pool-runner` + object dump, `TIMEOUT=300` | 2 | **2/2** | 0 faults |
| `slot-pool-runner` + object dump, `TIMEOUT=300` | 3 | **0/3** | `008F1A3F`, `00919208` |
| `slot-pool-runner` + `pool_live` check, `TIMEOUT=300` | 3 | **0/3** | `008EF55A` |
| `tests/startup/first-present.sh`, `TIMEOUT=300` | 3 | **2/3** | 0 faults; attempt 3 killed in startup |

The production runner faults too, so the null dispatch is a real defect, not an instrumentation artifact. `FIRST_PRESENT` is reachable (`run43`, capture attempts 1–2, `rb6`, `rb8`, `rb31`, `rb32`, `rb34`, `rb35`) but not reliable. The regression threshold to beat was **3/3 with zero guest faults**; it was **not reached** — the best clean series is 2/2, and the same binary then produced 0/3, so the defect is timing-dependent, not fixed.

**Accepted bar (2026-12-04, user decision)**: the port does not chase 3/3 on this null dispatch. `tests/startup/first-present.sh` keeps the strict default (`MIN_CLEAN=ATTEMPTS`) but the accepted bar is `ATTEMPTS=3 MIN_CLEAN=2`: at least 2 of 3 attempts reach `FIRST_PRESENT` with zero guest faults. The remaining zero-size `HeapAlloc(h,0,0)` path in `009DD420`/`009DD52A` is documented but not fixed; work continues on the visible frame (shader output) instead.

### Other Open Blockers
- No verified CPU PhysX simulation step or profile.
- No selected Vulkan operation, adaptive scheduling, or Android port.
- No paired `-O2` speedup measurement (build time exceeded limits).
- Diagnostic `--window` not wired into loader; no gameplay input routing or graceful guest shutdown from close button.
- Native Wayland, Android display sizing, multi-monitor support open.

## Repository Layout (Key Paths)

```
/home/webmast/me2-port/
├── game/                     # Original game tree (read-only, only PhysXLoader.dll + PhysXCore.dll added in Binaries/)
├── reference/                # Donor ME1 platform bridge, runtime headers
├── source/
│   ├── startup/              # Runner, SDL/X11 native_window.c, event protocol, child supervision, HLE adapters
│   ├── loading/              # Loader (video/audio), handoff logic
│   └── recomp/               # Static recompiler (recomp.py)
├── build/
│   ├── startup/
│   │   ├── me2-runner        # Main production runner
│   │   ├── images/me2/       # 10 stable guest C images (code_*.c, funcs.h)
│   │   └── table-provenance/ # Diagnostic build: build.py, trace.c, capture.sh,
│   │                         # slot-pool-runner, run*.log, tag*.log, frame*.png
│   └── loading/full/         # Verified loading.wpk + loading.wav
├── tests/startup/            # first-present.sh regression, native window tests
├── tools/physx/prepare.py    # PhysX DLL extraction + CUDA runtime recompile
├── docs/superpowers/plans/   # Dated investigation notes
└── INPUT.md                  # This file
```

## How to Reproduce

### Capture a real frame
```bash
cd /home/webmast/me2-port
ATTEMPTS=8 bash build/startup/table-provenance/capture.sh
# Loops until FIRST_PRESENT, then saves frame<N>.png from window 0xe00002.
```

### Measure milestone stability
```bash
cd /home/webmast/me2-port
# Diagnostic build (instrumented, ~3x slower):
ATTEMPTS=3 TIMEOUT=240 bash tests/startup/first-present.sh
# Production runner:
RUNNER=build/startup/me2-runner ATTEMPTS=3 TIMEOUT=240 bash tests/startup/first-present.sh
# PASS = FIRST_PRESENT reached; reports guest faults per attempt.
# Measured 2026-12-03/04: production 0/3, diagnostic best clean series 2/2 then 0/3.
# Accepted bar since 2026-12-04: ATTEMPTS=3 MIN_CLEAN=2 (2 of 3 clean). Strict 3/3 is not pursued.
```

### Single diagnostic run
```bash
cd /home/webmast/me2-port
w=build/startup/table-provenance
mkdir -p "$w/docsXX"
ulimit -c 0
ME1_GL=1 timeout -k 5s 240s "$w/slot-pool-runner" --window \
  --game "$PWD/game" --images "$PWD/build/startup/images" \
  --docs "$w/docsXX" --events-fd 3 3>"$w/runXX.events" >"$w/runXX.log" 2>&1
# Look for: [table-vtable] obj=... vtable=00000000
#           [table-array] store ... value=... tag_target=...
#           [table-call]  obj=... field1c=... slotbase=...
#           [table-stack] pc=... ret0=... ret1=... ret2=...
#           [table-stale] stale_pool_uses=... null_vtable_slots=... bad_array_stores=...
```

The `slot-pool-runner` is a **diagnostic-only build** (adds tracing via `tbl`/`tblcopy`/`tblstack` calls). It does **not** modify the main runner or game tree. Instrumentation slows the runner roughly 3×, so allow 240 s or more.

## Next Discriminating Step (No Production Changes)

Three items were worked on 2026-12-03/04; results:

1. **Where `eax` is lost between the wrapper return and `0093E6A3` — answered: nowhere.** Hooks at `009DCB5D` (after `LeaveCriticalSection`) and `009DCB6E` (`ret 0xc`) show `eax=edi≠0` on all 20 sampled calls (`1966e900`, `1a0e45e0`, `181e7ec0`, ...). The wrapper's epilogue is `009DCB53 mov edi,eax` → `009DCB5B mov eax,edi` → `009DCB6E ret 0xc`, so `eax` survives. The old `[table-ret] value=00000000` came from `0093E69E`, which is **never executed** in presenting runs; the wrapper is reached only via `008EF76B`. The `rebuilds_nonzero=0` figure was a counter bug (`trace.c` tested `a` = `new_base`, always 0, instead of `v` = published value); fixed, and publications are nonzero (`1a27c800`, `1a1bc400`, `17f90000`, `1a1d9600`, `1a7fd800`).

2. **The zero `[obj+0x150]` slot — the slot is not zeroed, the vtable pointer itself is garbage.** New hooks: kind 43 reads `[obj+0x150]` at `004EB57D`, kind 27 fires at the call `004EB586`, kind 44 watches every `wr32` of a `0xC000xxxx` value and records the last `dispatch_call` target. Captured at fault:
   - `obj=1878F3C0 vtable=C000919C slot=00000000 f34=93193591` — `C000919C` is outside the guest image, outside the HLE heap (`0x20000000–0x30000000`) and outside every VirtualAlloc range (`[0x00800000,0x10000000)`, `[0x12400000,0x20000000)`, `[0x30000000,0x78000000)`), so it is not a vtable at all.
   - The object body is packed bitmap-like data (`249bb66d 02528688 28029025 501292a4 ...`), not pointers.
   - `00919206` mode: `obj=1A31F91C vtable=00000300 slot=00000000` — again a garbage vtable (`0x300`), read from `[obj+0x11c]`.
   - `pool_live=1` for the faulting object's page, so it is **not** a page-level use-after-free.
   - No store of `0xC000xxxx` was ever observed (kind 44 count 0), so the garbage vtable is never written by a watched 32-bit store — it is either uninitialized heap or written by a non-`wr32` path.

3. **`tests/startup/first-present.sh` to 3/3 with zero faults — not reached, and no longer required.** Best clean series 2/2; the same binary then gave 0/3 (`008F1A3F`, `00919208`, `008EF55A`). No fix was applied. On 2026-12-04 the accepted bar was set to `MIN_CLEAN=2` of 3; the zero-size allocator path stays documented as a known defect.

**Correction (2026-12-04, later)**: the `rebuilds_nonzero` counter was "fixed" in the wrong direction. Kind 34 records `a` = the value being published (`c->eax`) and `v` = the old content at `0x129ba2c`, so `if (a)` was correct all along. Restored: publications at `0093E6A3` are **zero** (`rebuilds_nonzero=0`), and the original NULL-publication finding stands. The print now labels them `new=` / `old=`.

**The `0093E69E` site does fire.** In a faulting run the log shows `[table-alloc] target=009dcaf0 ... pc=0093e69e`, then `[table-ret] value=00000000 pc=0093e6a0`, then `[table-rebuild] new=00000000 old=05ab6d20`. So the wrapper is called from `0093E69E` after all, and the caller sees `eax=0` while the wrapper's own `009DCB6E` hook reports nonzero (`187058b0`, `1a33f640`). The earlier "`eax` is not lost" conclusion sampled only the tail of kind 41/42 and did not correlate per call. A per-thread `lastwrap` correlation was added (`tblret39`, printed as `lastwrap=`), but the runs that would exercise it stalled at `Direct3DCreate9` with zero faults, so the correlation is still unmeasured.

**The faulting container is not `me2_4eb890`'s `this`.** A full dump of the `this` hash at fault (`rb36`, fault at `009D5D3A`) shows exactly one entry: `obj=02cd7e00 caller=007f53f0`, `total=1`. The container in `004EB586` is an element of the array `[ebx]` (`004EB4FF mov eax,[ebx]` → `004EB501 mov esi,[eax+edi*4]`), and the vtable-address histogram shows no vtable store ever lands in the heap, so those elements were never constructed.

Next step: the faulting objects are live but unconstructed — their vtable field holds leftover heap bytes. Instrument object construction (the store that should write the vtable at `[obj+0]`) for the specific objects `1878F3C0` / `1A31F900`, and check whether the constructor runs on a different address or not at all. That distinguishes "constructor never ran" from "constructor ran on a stale copy".

## Progress 2026-12-04 (later): Wayland + Vulkan, menu unreachable

### Wayland + Vulkan renderer works
- `ME1_RENDERER=vulkan` with `ME1_SPV_LIB=build/startup/table-provenance/libme1spv.so` opens a native Wayland window (`[me2] native Wayland window 800x600`) and selects the real GPU: `[vk] Vulkan renderer: AMD Radeon Vega 8 Graphics (RADV RAVEN), Vulkan 1.4.318`. Without `ME1_SPV_LIB` it falls back to GLES.
- `q1.log`: `FIRST_PRESENT` held for 150 s, 2820 frames, 461 draws/frame, 498k prims/frame, ~45 fps, GPU 11.9 ms/frame, zero faults.
- Dumped splash frames are clean, no black artifacts: `frames-menu6/frame_000090.png`, `frames-menu6/frame_001755.png`, `frames-iat2/frame_003330.png`, `frames-c3/frame_003330.png` (all show the title screen with "Нажмите любую клавишу").
- The IAT is intact at present time — the null dispatch is not a zeroed import slot. New `[table-iat]` dump in `trace.c` (`iat_dump`, printed from `tblpresent` and `tblfault`) shows `00eef1dc: f0000d10` (KERNEL32!Sleep thunk) and `00eef184: f0000200` (QueryPerformanceCounter thunk) both resolved.
- `ME1_LIST_MISSING=1` run (`iat.log`): 108 imports without HLE, none of them `Sleep` or `QueryPerformanceCounter`.

### Menu is unreachable: input never reaches the game
- The game creates its only window with style `0x00ca0000` (no `WS_VISIBLE`) and calls `ShowWindow(hwnd, 2)` = `SW_SHOWMINIMIZED`. `reference/runtime/hle_exe.c` sets `g_active` only when `w->visible && !w->parent` at creation, and its `ShowWindow` branch skips `cmd == 2`. So `g_active` stays 0, `win_get(g_active)` is NULL, and `hle_ui_key` / `hle_ui_mouse_button` queue no window message at all.
- Measured over 3300 frames: `DispatchMessageW` called **0** times, `PeekMessageW` 259 times. The game polls `GetKeyState` (`0xeef5c4`, sites `009641A9` and `0096756D`) and DirectInput, never a queued message.
- Autokey lives only in the diagnostic build: `build.py` patches `native_window.c` (`me2_window_poll`) to honour `ME2_AUTOKEY_MS`, `ME2_AUTOKEY_HOLD_MS`, `ME2_AUTOKEY_CLICK` and call `hle_ui_key(0x20, 0x39, ...)`. It fires and traces `[ui] key vk 20 dik 39 down`, but the splash never advances.
- Series results: `046ddad3` 3/3 attempts faulted at `008f1a3f` right after the press; `53807529` 4/4 faulted at `008f1a3f`/`004e6061`; `eaf86167` (1.5 s hold) 1 attempt survived 150 s but stayed on the splash; `f0da1470` (hold + mouse click) attempt 3 survived with 75 frames / 55 presents and frame 3330, 45 s after the press, is still the splash.
- Conclusion: reaching the menu needs a one-line change in `reference/runtime/hle_exe.c` (set `g_active` for `SW_SHOWMINIMIZED`, or queue messages without a window). **Not applied** — `reference/` is off limits without explicit consent; the question was put to the user.

### Shader-artifact candidate (unverified, blocked by the menu)
- `reference/runtime/sm3_glsl.c:47` defaults `sm3_float_emu = 1`, while `reference/CHANGES_v1.1.md` and `reference/docs/GUIDE.md:512` document `ME1_FLOAT_EMU=2` as the Linux default ("лечит чёрные/белые точки"; `0 * inf` NaN spots). `ARCHITECTURE_full.md:427` says `2` is needed or UE3 shaders give NaN spots and black pixels.
- The Vulkan log confirms the effective value: `[vk] D3D9 float emulation 1 (ME1_FLOAT_EMU)`. Env override is parsed in `hle_d3d9_vk.h:2576` and `hle_d3d9_gl.h:510` (0–2).
- No `ME1_FLOAT_EMU=2` comparison has been run against menu frames yet, because the menu cannot be reached. Secondary candidates: `ME1_TEX_BC=1|0` (DXT path, `hle_d3d9_vk.h:578`), `ME1_INVARIANT`, `ME1_OCCLUSION`.

### Next step
1. Get consent, then set `g_active` for `SW_SHOWMINIMIZED` in `reference/runtime/hle_exe.c` (one line).
2. Re-run the Vulkan+Wayland series with autokey and dump frames; confirm the main menu appears.
3. Compare menu frames with `ME1_FLOAT_EMU=1` (current default) vs `=2`, then `ME1_TEX_BC=1` if artifacts persist.

## Constraints & Rules
- **Preserve `game/` and `reference/`** — only approved additions are `PhysXLoader.dll` and `PhysXCore.dll` in `game/Binaries/`.
- **Never fake SDK handles or GPU work** — measure transfer/wait costs, switch only at safe simulation boundaries.
- **Parallelize only proven independent loading work** — preserve result order and shared guest state.
- **Diagnostic approach**: trace object provenance in a separate build using addresses from the current run; print buffered history only at a null dispatch.
- **No Git operations** — changes are local only.
- **Keep Linux Win/Super functional** — ME2 must get guest-only keyboard-hook registration without host hook or input grab.

## Key Scripts for Agents

| Task | Command |
|------|---------|
| Build diagnostic runner | `cd build/startup/table-provenance && python3 build.py` |
| Capture a real frame | `ATTEMPTS=8 bash build/startup/table-provenance/capture.sh` |
| Milestone regression | `ATTEMPTS=3 TIMEOUT=240 bash tests/startup/first-present.sh` (add `RUNNER=build/startup/me2-runner` for production) |
| Run headless diagnostic | `ME1_GL=1 timeout 240s ./slot-pool-runner --game ../../game --images ../../images --docs docsXX` |
| Run windowed diagnostic | Add `--window` to above |
| Run Wayland + Vulkan diagnostic | `ME1_RENDERER=vulkan ME1_SPV_LIB=$PWD/build/startup/table-provenance/libme1spv.so ./slot-pool-runner --window ...` |
| Rebuild the SPIR-V host library | `cd reference && sh tools/build_spv_host.sh /home/webmast/me2-port/build/startup/table-provenance/libme1spv.so` |
| Alignment experiment | Prefix with `ME2_ALIGN_MASK=1` |
| Native window smoke test | `ME2_TEST_NATIVE_WINDOW=1 python3 -m unittest discover -s tests/startup -p test_native_window.py -v` |
| PhysX DLL prep | `python3 tools/physx/prepare.py --cudart DLL --images build/startup/images` |

## Contacts / References
- Working Wine comparator: `/home/webmast/Загрузки/MassEffect_Trilogy_Linux/MassEffect2_Linux/MassEffect2/`
- Wine catch/continuation log: `/tmp/opencode/me2-wine-trace.7Avs1GCq/wine-direct.log`
- ME1 donor bridge: `reference/linux/me1_linux.c`, contract in `reference/runtime/me1_platform.h`
- Investigation journal: `build/startup/table-provenance/check.md`
