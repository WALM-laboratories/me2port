import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from make_fixture import fixture

ROOT = Path(__file__).resolve().parents[2]
DEMO = ROOT / 'build/loading/me2-loading-demo'


class DemoTests(unittest.TestCase):
    def run_demo(self, *args, driver='dummy', missing=False):
        with tempfile.TemporaryDirectory() as temp:
            assets = Path(temp) / 'clip'
            fixture(assets)
            result = subprocess.run([str(DEMO), str(assets / ('missing' if missing else 'loading.wpk')),
                                     str(assets / 'loading.wav'), str(ROOT / 'source/style/korataki.otf'), *args],
                                    env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER=driver),
                                    capture_output=True, text=True, check=True, timeout=10)
        return json.loads(result.stdout.splitlines()[-1]), result.stderr

    def test_unknown_totals_do_not_invent_percent(self):
        stats, log = self.run_demo('--demo-exit-ms', '200')
        self.assertEqual(stats['status_font_px'], 25)
        start = log.index('Готовность запуска')
        lines = log[start:].splitlines()[:4]
        self.assertEqual([line.split(':')[0] for line in lines], ['Готовность запуска', 'Файлы', 'Библиотеки', 'Шейдеры'])
        self.assertNotIn('%', ''.join(lines))

    def test_audio_unavailable_keeps_video(self):
        stats, _ = self.run_demo('--demo-exit-ms', '500', driver='not-a-driver')
        self.assertEqual(stats['audio_active'], 0)
        self.assertIsNotNone(stats['first_video_ms'])

    def test_quit_during_stall(self):
        stats, _ = self.run_demo('--stress', '--demo-exit-ms', '1200')
        self.assertEqual(stats['exit_while_stalled'], 1)
        self.assertGreater(stats['iterations_during_stall'], 0)
        self.assertEqual(stats['audio_active'], 1)
        self.assertGreater(stats['audio_frames_consumed'], 0)

    def test_missing_asset_keeps_window_responsive(self):
        stats, log = self.run_demo('--demo-exit-ms', '450', missing=True)
        self.assertIn('status-only fallback', log)
        self.assertIsNone(stats['first_video_ms'])

    def test_unapproved_font_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            font = Path(temp) / 'other.otf'
            bundled = (ROOT / 'source/style/korataki.otf').read_bytes()
            font.write_bytes(bundled[:-1] + bytes((bundled[-1] ^ 1,)))
            env = dict(os.environ, SDL_VIDEODRIVER='dummy')
            for candidate in (font, font.with_name('missing.otf')):
                result = subprocess.run([str(DEMO), 'none', 'none', str(candidate), '--demo-exit-ms', '100'],
                                        env=env, capture_output=True, text=True, timeout=3)
                self.assertEqual(result.returncode, 1)
                self.assertIn('Korataki', result.stderr)
