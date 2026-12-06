# ME2 Linux Recompilation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Generate C from the local ME2 PE32 executable with reproducible output and explicit relocation and import diagnostics.

**Architecture:** Copy the four Python modules used by the ME1 translator into `source/recomp/`. Isolate ME2 PE validation and layout selection from instruction translation, and report delay-load imports without binding them eagerly.

**Tech Stack:** Linux, Python 3.10+, Capstone 5.0.7, stdlib `unittest`.

**Spec:** `docs/superpowers/specs/2026-11-30-me2-linux-recomp-design.md`

## Global Constraints

- Leave `reference/` and `game/` unchanged. Do not add proprietary binaries or generated artifacts to source control.
- Keep the ME1 instruction emitter and exception analysis; do not use ME1 address seeds.
- Never silently skip an invalid relocation table. Limit the known nonstandard layout to the verified EXE SHA-256.
- No runtime DLL binding changes, C compilation, graphics, gameplay execution, or Android work in this milestone.
- This workspace is not a Git repository. Do not initialize one; commit checkpoints apply only if execution is in an existing repository.

## Review Focus

- Wrong architecture with a plausible header → `test_reject_wrong_machine` (task 1).
- Structurally valid relocation with a target four-byte write past the mapped image → `test_reject_target_overrun` (task 1).
- Nonzero bytes after a terminator in the profiled section → `test_reject_nonzero_tail` (task 1).
- Same filename, different bytes and invalid directory → `test_wrong_digest_keeps_declared_directory` (task 1).
- Delay descriptors without a terminator inside the declared size → `test_reject_unterminated_delay_directory` (task 2).

---

### Task 1: Bounded PE32 and relocation reader

**Files:** Create `source/recomp/{recomp,pefile_min,ehscan,fpsse}.py` from the respective `reference/tools/` files (retain provenance and notices); modify the copied `pefile_min.py` only. Test: `tests/test_me2_pe.py`.

**Interfaces:** Preserve `PE(path, rebase=None, code_ranges=None)` and `pe.relocs` / `pe.reloc_set` (HIGHLOW RVAs). Export `PEFormatError(ValueError)`, `require_i386_pe32(data: bytes) -> None`, `decode_relocs(image: bytes, rva: int, size: int) -> list[int]`, and `reloc_bounds(digest: str, declared: tuple[int, int], sections: list[Section]) -> tuple[int, int]` from the copied loader. Expose `pe.reloc_source` as `section:.reloc` or `directory`.

- [ ] **Write synthetic tests.** Build headers with `struct.pack_into`; no Windows compiler or game file. Use the following test names and assertions (`block(page, *words)` packs an eight-byte header and little-endian 16-bit entries; `mapped(blob)` places `blob` at RVA `0x2000` in an image of `0x3000` bytes, with zeros elsewhere):

```python
def test_decode_highlow_and_absolute(self):
    data = block(0x1000, 0x3010, 0x0000)
    self.assertEqual(decode_relocs(mapped(data), 0x2000, len(data)), [0x1010])

def test_reject_truncated_block(self):
    data = block(0x1000, 0x3010, 0x0000)
    with self.assertRaisesRegex(PEFormatError, 'relocation block'):
        decode_relocs(mapped(data), 0x2000, len(data) - 2)

def test_reject_target_overrun(self):
    with self.assertRaisesRegex(PEFormatError, 'relocation target'):
        decode_relocs(mapped(block(0x2000, 0x3fff, 0)), 0x2000, 12)

def test_reject_nonzero_tail(self):
    data = block(0x1000, 0x3010, 0) + bytes(8) + b'\x01'
    with self.assertRaisesRegex(PEFormatError, 'relocation padding'):
        decode_relocs(mapped(data), 0x2000, len(data))
```

  Add `test_reject_wrong_machine`: start with a valid synthetic i386 header, replace Machine with `0x8664` while retaining magic `0x10b`, and assert `PEFormatError` matching `i386 PE32`. Add `test_wrong_digest_keeps_declared_directory`: with a `.reloc` section present, assert `reloc_bounds('0' * 64, (0xe01078, 0x18), sections) == (0xe01078, 0x18)` and that a malformed block at the returned range fails. Add `test_profile_uses_bounded_section`: use the exact profile digest and section values below; assert returned bounds `(0xee7000, 0x1418fe)` and assert a missing or mismatched `.reloc` section raises `PEFormatError`.
- [ ] **Run red:** from repo root, `PYTHONPATH=source/recomp python3 -m unittest discover -s tests -p test_me2_pe.py -v`. Expect failure on missing validation interface after copying the reference sources.
- [ ] **Implement the interfaces.** Check DOS/PE signatures, i386 `0x014c`, PE32 `0x10b`, optional-header and section table extents, and file/image bounds of section copies before parsing. Read raw input as a PE file, not via the ME1 file-length heuristic for already-mapped images. Reject a half-empty or out-of-bounds relocation directory. For each block check page alignment, minimum size 8, DWORD alignment, and declared range before reading entries. Skip type 0, accept type 3 only, check all four bytes of each target, and reject other types. Only an entirely zero suffix is padding; never stop successfully at a bad header with nonzero trailing bytes. Allow `(0, 0)` for an absent directory at the preferred base, but reject rebasing without relocations.
- [ ] **Select the build profile in `PE._relocs()`.** Match SHA-256 `b7d894d8fefedd246639a6a6263dcf6a73e95a90508e1b22855768c50d7eaa44`, declared relocation directory `(0xe01078, 0x18)`, and an exact `.reloc` section with RVA `0xee7000`, virtual size `0x1418fe`, raw offset `0xe65000` and raw size `0x142000`. Any profile mismatch after a digest match is an error; other digests use only their declared directory. In the verified artifact, `0x10e05c` section bytes contain 3,261 blocks, the remaining 211,106 virtual bytes are zero, and 538,261 entries are HIGHLOW. Use these facts as a check, not a substitute for parsing.
- [ ] **Run green:** rerun the unittest command; all tests pass. Open the local EXE through `PE` without loading the translator; expect `section:.reloc` and 538,261 HIGHLOW entries.
- [ ] **Checkpoint:** if Git is available for the workspace, commit only the copied modules and test as `feat: validate ME2 PE relocations`.

### Task 2: Report delay-load imports and generate twice

**Files:** Modify `source/recomp/pefile_min.py`, `source/recomp/recomp.py`, `tests/test_me2_pe.py`; create `tests/test_me2_recomp_cli.py` and `source/recomp/README.md`.

**Interfaces:** Add `decode_delay_imports(image: bytes, rva: int, size: int, base: int) -> list[tuple[int, str, str]]`, returning `(iat_va, dll, name)` with ordinal names as `#N`. `PE.delay_imports` is separate from `PE.imports`. CLI: `python3 source/recomp/recomp.py INPUT OUTDIR --prefix me2`, with a new or empty `OUTDIR`. Successful output adds `imports.json` with `regular` and `delay` arrays of `[iat_va, dll, name]` and prints relocation source/count, regular and delay counts, and the existing function/instruction/unsupported/EH summary.

- [ ] **Write failing tests.** Add `test_delay_named_and_ordinal` with an RVA-mode descriptor for `foo.dll`, IAT at RVA `0x2100`, INT naming `Bar`, ordinal 7 and a zero thunk, followed by a zero descriptor; assert `[(0x402100, 'foo.dll', 'Bar'), (0x402104, 'foo.dll', '#7')]` at base `0x400000`. In `test_reject_unterminated_delay_directory` use the same first descriptor but pass directory size `32`; assert `PEFormatError` matching `delay import terminator`. In `test_bad_pe_does_not_create_output`, invoke the CLI on a temporary file `b'not a PE'`; assert nonzero exit, stderr contains `PE`, stderr lacks `Traceback`, and the output path does not exist. In `test_nonempty_output_is_rejected`, pass a nonempty temp output directory with sentinel `old` and assert nonzero exit, stderr contains `output directory`, and sentinel content is unchanged.
- [ ] **Run red:** `PYTHONPATH=source/recomp python3 -m unittest discover -s tests -v`. Expect failure on the missing delay API and CLI checks.
- [ ] **Implement delay inventory.** Walk bounded 32-byte descriptors from directory index 13. Require an all-zero terminator inside the directory, support `Attributes == 1` (RVA mode of the tested build), and report other modes as unsupported. Bound IAT/INT reads and NUL-terminated names to the mapped image and reject missing required pointers. Leave the translator's IAT map and generated runtime `module.c` regular-import-only.
- [ ] **Update the CLI and usage.** Reject nonempty output before reading input, validate PE before writing output, and convert expected input/PE errors to a one-line stderr message and nonzero status. Preserve generator statistics and normal outputs (`funcs.h`, `module.c`, `code_*.c`, `image.bin`). Write deterministic `imports.json` in descriptor/thunk order. Document dependencies, output, the exact-build profile, and what the coverage counts do not establish.
- [ ] **Run green:** rerun the unittest command; all tests pass without game files.
- [ ] **Verify locally twice:** run `python3 source/recomp/recomp.py game/Binaries/MassEffect2.exe "$OUT" --prefix me2` twice with two distinct fresh directories under `/tmp/opencode`, then compare with `diff -qr "$OUT1" "$OUT2"`. Expect identical files, generated C and image, 538,261 HIGHLOW entries, 588 regular imports and 8 delayed imports (`d3d10.dll`, `dxgi.dll`, `PhysXLoader.dll`). Record observed function and unsupported counts, without treating the earlier relocation-free run as a baseline or requiring zero unsupported instructions.
- [ ] **Checkpoint:** if Git is available for the workspace, commit source, tests and usage docs as `feat: generate ME2 C and report delay imports`. Do not stage local game or generated files.
