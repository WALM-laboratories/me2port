from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


CLI = Path(__file__).resolve().parents[1] / 'source/recomp/recomp.py'


def run_cli(source, output, *options):
    return subprocess.run([sys.executable, str(CLI), str(source), str(output), '--prefix', 'me2', *options],
                          capture_output=True, text=True, timeout=10)


class RecompCLITests(unittest.TestCase):
    def test_invalid_options_do_not_create_output(self):
        with tempfile.TemporaryDirectory() as temp:
            source, out = Path(temp) / 'test.exe', Path(temp) / 'out'
            for option, value in (('--chunk', '0'), ('--code-ranges', '1000'),
                                  ('--code-ranges', '2000-1000')):
                with self.subTest(option=option, value=value):
                    result = run_cli(source, out, option, value)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(option, result.stderr)
                    self.assertNotIn('Traceback', result.stderr)
                    self.assertFalse(out.exists())

    def test_unusable_output_parent_is_reported(self):
        from test_me2_pe import pe_header

        with tempfile.TemporaryDirectory() as temp:
            source, parent = Path(temp) / 'test.exe', Path(temp) / 'file'
            source.write_bytes(pe_header())
            parent.write_text('keep')
            result = run_cli(source, parent / 'out')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('output directory', result.stderr)
            self.assertNotIn('Traceback', result.stderr)
            self.assertEqual(parent.read_text(), 'keep')

    def test_bad_pe_does_not_create_output(self):
        with tempfile.TemporaryDirectory() as temp:
            source, output = Path(temp) / 'bad.exe', Path(temp) / 'out'
            source.write_bytes(b'not a PE')
            result = run_cli(source, output)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('PE', result.stderr)
            self.assertNotIn('Traceback', result.stderr)
            self.assertFalse(output.exists())

    def test_nonempty_output_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            source, output = Path(temp) / 'bad.exe', Path(temp) / 'out'
            output.mkdir()
            sentinel = output / 'old'
            sentinel.write_text('old')
            result = run_cli(source, output)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('output directory', result.stderr)
            self.assertEqual(sentinel.read_text(), 'old')
