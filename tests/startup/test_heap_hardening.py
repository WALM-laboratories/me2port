"""The ME2 heap adapter must keep applying to the donor and keep its guards.

These run without game images: they adapt the donor source and check both that
every anchor still matches and that the adapted source still compiles.
"""
import shutil
import subprocess
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
ADAPT = ROOT / 'source/startup/adapt_runtime.py'
DONOR = ROOT / 'reference/runtime/hle_win32.c'
INCLUDES = ('-I', str(ROOT / 'reference/runtime'),
            '-I', str(ROOT / 'reference/runtime/khr'),
            '-I', str(ROOT / 'reference/settings'),
            '-I', str(ROOT / 'source/startup'))


class HeapHardeningTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._work = TemporaryDirectory()
        cls.generated = Path(cls._work.name) / 'hle_win32.c'
        cls.result = subprocess.run(
            [sys.executable, str(ADAPT), str(DONOR), str(cls.generated)],
            capture_output=True, text=True, timeout=60)
        cls.text = cls.generated.read_text() if cls.generated.exists() else ''

    @classmethod
    def tearDownClass(cls):
        cls._work.cleanup()

    def test_every_donor_anchor_still_matches(self):
        """A donor update that moves the heap must fail loudly, not silently."""
        self.assertEqual(self.result.returncode, 0,
                         f'{self.result.stdout}\n{self.result.stderr}')
        self.assertNotIn('donor anchor changed', self.result.stderr)

    def test_donor_free_is_gone(self):
        """The unguarded donor free must not survive into the build."""
        self.assertIn('b->p = p; b->size = rd32(p - 16);', DONOR.read_text(),
                      'donor no longer has the free this patch replaces')
        self.assertNotIn('b->p = p; b->size = rd32(p - 16);', self.text)

    def test_double_free_is_detected(self):
        self.assertIn('ME2_HEAP_FREE', self.text)
        self.assertIn('double free ignored', self.text)

    def test_free_outside_the_heap_is_rejected(self):
        self.assertIn('me2_heap_block', self.text)
        self.assertIn('outside the guest heap', self.text)

    def test_oversized_blocks_are_split(self):
        self.assertIn('ME2_HEAP_SPLIT_MIN', self.text)

    def test_size_overflow_cannot_round_to_zero(self):
        self.assertIn('size > HEAP_HI - HEAP_LO', self.text)

    def test_exhaustion_is_reported(self):
        self.assertIn('HeapAlloc returns NULL', self.text)

    def test_string_helpers_check_allocation_failure(self):
        for helper in ('gstrdup', 'gwstrdup'):
            with self.subTest(helper=helper):
                start = self.text.index(f'{helper}(const char* s)')
                body = self.text[start:start + 400]
                self.assertIn('if (!p) return 0;', body)

    def test_zero_size_allocation_still_returns_a_block(self):
        """Windows HeapAlloc(h, 0, 0) returns a usable pointer; keep that."""
        self.assertIn('if (!need) need = 16;', self.text)

    def test_warnings_are_bounded(self):
        """A corrupt guest must not fill the log on an 800-frame run."""
        self.assertIn('ME2_HEAP_MAX_WARN', self.text)
        self.assertIn('further heap warnings suppressed', self.text)

    def test_adapted_source_compiles(self):
        """Only meaningful where the donor itself compiles, so a missing
        toolchain or header cannot be mistaken for a defect in this change."""
        cc = shutil.which('cc') or shutil.which('gcc')
        if not cc:
            self.skipTest('no C compiler')
        flags = [cc, '-fsyntax-only', '-fwrapv', '-fno-strict-aliasing', *INCLUDES]
        donor = subprocess.run([*flags, str(DONOR)],
                               capture_output=True, text=True, timeout=120)
        if donor.returncode != 0:
            self.skipTest(f'donor does not compile here: {donor.stderr.splitlines()[:3]}')
        adapted = subprocess.run([*flags, str(self.generated)],
                                 capture_output=True, text=True, timeout=120)
        self.assertEqual(adapted.returncode, 0, adapted.stderr)


if __name__ == '__main__':
    unittest.main()
