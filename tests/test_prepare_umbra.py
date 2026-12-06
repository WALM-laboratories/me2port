from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]


class PrepareUmbraTests(unittest.TestCase):
    def check_rejected(self, dll_exists, diagnostic):
        with TemporaryDirectory() as work:
            source = Path(work) / 'umbra.dll'
            images = Path(work) / 'images'
            if dll_exists:
                source.write_bytes(b'wrong Umbra')
            result = subprocess.run([sys.executable, str(ROOT / 'tools/prepare_umbra.py'),
                                     '--dll', str(source), '--images', str(images)],
                                    capture_output=True, text=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(diagnostic, result.stderr)
            self.assertIn(str(source), result.stderr)
            self.assertFalse(images.exists())

    def test_wrong_digest_does_not_create_output(self):
        self.check_rejected(True, 'digest')

    def test_missing_dll_does_not_create_output(self):
        self.check_rejected(False, 'No such file or directory')
