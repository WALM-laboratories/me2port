"""Opt-in local generation tests: ME2_GAME=game TMPDIR=/tmp/opencode python3 ..."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
PREPARE = ROOT / 'tools/startup/prepare_compat_dlls.py'
GAME = Path(os.environ.get('ME2_GAME', ROOT / 'game')).resolve()
TEMP = Path(os.environ.get('TMPDIR', '/tmp/opencode'))


class TestCompatPreparation(unittest.TestCase):
    def run_prepare(self, images, *extra, game=GAME):
        return subprocess.run([sys.executable, '-B', str(PREPARE), '--game', str(game),
                               '--images', str(images), *map(str, extra)],
                              capture_output=True, text=True, timeout=90)

    def test_build_and_refuse_overwrite(self):
        with tempfile.TemporaryDirectory(dir=TEMP) as temp:
            images = Path(temp) / 'images'
            result = self.run_prepare(images)
            self.assertEqual(result.returncode, 0, result.stderr)
            for prefix, base, size, counts in (
                ('nvtt', 0x13400000, 0x33000, (78, 0)),
                ('binkw32', 0x13500000, 0x37000, (91, 19)),
                ('cudart', 0x13600000, 0x29000, (73, 0)),
            ):
                out = images / prefix
                self.assertEqual((out / 'image.bin').stat().st_size, size)
                self.assertIn(f'{prefix}_base = 0x{base:x}u', (out / 'module.c').read_text())
                imports = json.loads((out / 'imports.json').read_text())
                self.assertEqual((len(imports['regular']), len(imports['delay'])), counts)
                self.assertTrue(all(base <= row[0] < base + size for rows in imports.values() for row in rows))
                self.assertTrue(list(out.glob('code_*.c')))
                self.assertFalse(list(out.glob('*.dll')))
            original = (images / 'nvtt' / 'image.bin').read_bytes()
            result = self.run_prepare(images)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('already exists', result.stderr)
            self.assertEqual((images / 'nvtt' / 'image.bin').read_bytes(), original)

    def test_conflicting_existing_span_leaves_no_output(self):
        with tempfile.TemporaryDirectory(dir=TEMP) as temp:
            root = Path(temp)
            occupied = root / 'occupied' / 'other'
            occupied.mkdir(parents=True)
            (occupied / 'module.c').write_text(
                'const uint32_t other_base = 0x133ff000u, other_entry = 0x133ff000u;\n'
                'const uint32_t other_image_size = 0x2000u;\n')
            images = root / 'images'
            result = self.run_prepare(images, '--occupied-images', occupied.parent)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('overlap', result.stderr)
            self.assertFalse(images.exists())

    def test_wrong_input_never_publishes_any_module(self):
        with tempfile.TemporaryDirectory(dir=TEMP) as temp:
            root = Path(temp)
            binaries = root / 'game' / 'Binaries'
            binaries.mkdir(parents=True)
            for name in ('nvtt.dll', 'binkw32.dll'):
                (binaries / name).symlink_to(GAME / 'Binaries' / name)
            (binaries / 'cudart.dll').write_bytes(b'Not the bundled runtime')
            images = root / 'images'
            result = self.run_prepare(images, game=binaries.parent)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('digest', result.stderr)
            self.assertFalse(images.exists())


if __name__ == '__main__':
    unittest.main()
