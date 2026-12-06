import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests/loading'))
from make_fixture import fixture


class StartupSessionTests(unittest.TestCase):
    def run_session(self, body, duration=900):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            assets = root / 'clip'
            fixture(assets)
            runner = root / 'worker'
            runner.write_text(f'#!{sys.executable}\nimport os,time,signal,sys\n'
                              'fd=int(sys.argv[sys.argv.index("--events-fd")+1]); send=lambda b: os.write(fd,b)\n' + body)
            runner.chmod(0o700)
            result = subprocess.run([str(ROOT / 'build/loading/me2-loading-start'), str(assets / 'loading.wpk'),
                                     str(assets / 'loading.wav'), str(ROOT / 'source/style/korataki.otf'),
                                     '--runner', str(runner), '--game', str(root), '--images', str(root),
                                     '--docs', str(root), '--demo-exit-ms', str(duration)],
                                    env=dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy'),
                                    capture_output=True, text=True, timeout=8, check=True)
            return json.loads(result.stdout.splitlines()[-1]), result.stderr

    def test_runner_exit_without_event(self):
        stats, log = self.run_session("send(b'M2\\tENTRY\\n'); sys.exit(23)\n")
        self.assertEqual(stats['entry_reached'], 1)
        self.assertEqual(stats['runner_exit_code'], 23)
        self.assertIn('23', log)
        self.assertEqual(stats['closed_by_window'], 1)

    def test_fragmented_and_oversized_events(self):
        stats, _ = self.run_session("send(b'M2\\tFI'); time.sleep(.08); send(b'LES\\t2\\t3\\n')\n"
                                    "send(b'M2\\tD3D9'+b'x'*700+b'\\n'); time.sleep(3)\n")
        self.assertEqual((stats['files_done'], stats['files_total']), (2, 3))
        self.assertEqual(stats['d3d9_reached'], 0)

    def test_d3d9_is_not_first_frame(self):
        stats, _ = self.run_session("send(b'M2\\tENTRY\\nM2\\tD3D9\\nM2\\tNULL_PRESENT\\n'); time.sleep(3)\n")
        self.assertEqual(stats['d3d9_reached'], 1)
        self.assertEqual(stats['visible_frame'], 0)
        self.assertGreater(stats['video_frames_after_d3d9'], 0)
        self.assertGreater(stats['audio_frames_after_d3d9'], 0)

    def test_quit_reaps_stalled_child(self):
        stats, _ = self.run_session('signal.signal(signal.SIGTERM,signal.SIG_IGN)\n'
                                    "send(b'M2\\tENTRY\\n'); time.sleep(5)\n")
        self.assertEqual(stats['entry_reached'], 1)
        self.assertEqual(stats['child_reaped'], 1)
        self.assertEqual(stats['child_signal'], 9)

    def test_first_present_hides_without_killing_game(self):
        stats, _ = self.run_session("send(b'M2\\tENTRY\\nM2\\tD3D9\\n'); time.sleep(.15)\n"
                                    "send(b'M2\\tFIRST_PRESENT\\nM2\\tFIRST_PRESENT\\n'); time.sleep(.35); sys.exit(0)\n")
        self.assertEqual(stats['visible_frame'], 1)
        self.assertEqual(stats['closed_by_window'], 0)
        self.assertEqual(stats['runner_exit_code'], 0)
        self.assertEqual(stats['child_signal'], 0)

    def test_first_present_before_d3d9_is_ignored(self):
        stats, _ = self.run_session("send(b'M2\\tENTRY\\nM2\\tFIRST_PRESENT\\nM2\\tD3D9\\n'); time.sleep(3)\n")
        self.assertEqual(stats['visible_frame'], 0)
        self.assertEqual(stats['closed_by_window'], 1)

    def test_error_before_first_present_stays_visible(self):
        stats, log = self.run_session("send(b'M2\\tENTRY\\nM2\\tD3D9\\nM2\\tERROR\\tbroken\\nM2\\tFIRST_PRESENT\\n')\n")
        self.assertEqual(stats['visible_frame'], 0)
        self.assertIn('[startup] broken', log)

    def test_queued_error_beyond_first_poll_wins_over_handoff(self):
        stats, log = self.run_session("send(b'M2\\tENTRY\\nM2\\tD3D9\\nM2\\tFIRST_PRESENT\\n' + "
                                      "b'ignored\\n'*600 + b'M2\\tERROR\\tqueued failure\\n'); time.sleep(2)\n")
        self.assertEqual(stats['visible_frame'], 0)
        self.assertIn('[startup] queued failure', log)

    def test_explicit_error_is_not_replaced_by_exit(self):
        stats, log = self.run_session("send(b'M2\\tERROR\\tfirst failure\\n'); sys.exit(1)\n")
        self.assertIn('[startup] first failure', log)
        self.assertNotIn('[startup] Раннер завершился', log)
        self.assertEqual(stats['runner_exit_code'], 1)

    def test_runner_exit_detected_without_pipe_eof(self):
        stats, log = self.run_session("p=os.fork()\nif p==0: time.sleep(1.5); os._exit(0)\n"
                                      "send(b'M2\\tENTRY\\n'); sys.exit(24)\n")
        self.assertEqual(stats['runner_exit_code'], 24)
        self.assertIn('код 24', log)
