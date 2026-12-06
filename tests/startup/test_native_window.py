import os
from pathlib import Path
import subprocess
import tempfile
import unittest


@unittest.skipUnless(os.environ.get('ME2_TEST_NATIVE_WINDOW') == '1', 'requires X11 display and GLES')
class NativeWindowTest(unittest.TestCase):
    def test_close_cancels_pending_handoff(self):
        runner = Path(__file__).resolve().parents[2] / 'build/startup/test-runner'
        result = subprocess.run([runner, '--test-window-cancel-handoff'], capture_output=True,
                                text=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_loading_preflight_error_stays_visible(self):
        root = Path(__file__).resolve().parents[2]
        env = dict(os.environ, WAYLAND_DEBUG='client')
        with tempfile.TemporaryDirectory() as state:
            result = subprocess.run([root / 'build/startup/test-runner', '--window', '--game',
                                     state, '--images', state, '--docs', state,
                                     '--loading-wpk', state + '/missing.wpk', '--loading-wav',
                                     state + '/missing.wav', '--loading-font',
                                     root / 'source/style/korataki.otf', '--test-close-after-error'],
                                    env=env, capture_output=True, text=True, timeout=15)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn('image.bin', result.stderr)
        self.assertIn('loading error displayed', result.stderr)
        if 'native Wayland window' in result.stderr:
            self.assertEqual(result.stderr.count('.get_toplevel('), 1)
            self.assertNotIn('zwp_linux_buffer_params', result.stderr.split('loading error displayed')[0])

    def test_first_present_reuses_loader_window(self):
        runner = Path(__file__).resolve().parents[2] / 'build/startup/test-runner'
        env = dict(os.environ, SDL_VIDEODRIVER='x11', ME1_GL='1', ME1_D3D_CMD='0')
        result = subprocess.run([runner, '--test-window-handoff'], env=env,
                                capture_output=True, text=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'M2\tD3D9\nM2\tFIRST_PRESENT\n')

    def test_loading_invalid_media_keeps_status(self):
        root = Path(__file__).resolve().parents[2]
        env = dict(os.environ, SDL_VIDEODRIVER='x11', ME1_GL='1', ME1_D3D_CMD='0')
        with tempfile.TemporaryDirectory() as state:
            for kind in ('corrupt', 'fifo'):
                with self.subTest(kind=kind):
                    pack = Path(state) / (kind + '.wpk')
                    if kind == 'fifo':
                        os.mkfifo(pack)
                    else:
                        pack.write_bytes(b'not a WPK')
                    result = subprocess.run([root / 'build/startup/test-runner', '--test-window-handoff',
                                             pack, Path(state) / 'unused.wav', root / 'source/style/korataki.otf'],
                                            env=env, capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertIn('status-only fallback', result.stderr)
                    self.assertEqual(result.stdout, 'M2\tD3D9\nM2\tFIRST_PRESENT\n')

    def test_fake_present_does_not_take_loader_window(self):
        runner = Path(__file__).resolve().parents[2] / 'build/startup/test-runner'
        env = dict(os.environ, SDL_VIDEODRIVER='x11', ME1_GL='1', ME1_D3D_CMD='0', ME1_GL_FAKEWIN='800x600')
        result = subprocess.run([runner, '--test-window-no-handoff'], env=env,
                                capture_output=True, text=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, 'M2\tD3D9\n')

    @unittest.skipUnless(os.environ.get('WAYLAND_DISPLAY'), 'requires Wayland')
    def test_wayland_first_present_preserves_toplevel(self):
        root = Path(__file__).resolve().parents[2]
        env = dict(os.environ, SDL_VIDEODRIVER='wayland', WAYLAND_DEBUG='client',
                   ME1_GL='1', ME1_D3D_CMD='0')
        spv = os.environ.get('ME1_SPV_LIB')
        for renderer in (('gles', 'vulkan') if spv else ('gles',)):
            with self.subTest(renderer=renderer):
                result = subprocess.run([root / 'build/startup/test-runner', '--test-window-handoff',
                                         '/nonexistent/pack.wpk', '/nonexistent/audio.wav',
                                         root / 'source/style/korataki.otf'],
                                        env=dict(env, ME1_RENDERER=renderer), capture_output=True,
                                        text=True, timeout=15)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, 'M2\tD3D9\nM2\tFIRST_PRESENT\n')
                self.assertEqual(result.stderr.count('.get_toplevel('), 1)
                if renderer == 'vulkan':
                    self.assertIn('[vk] Vulkan renderer:', result.stderr)

    def test_first_present_requires_real_window(self):
        runner = Path(__file__).resolve().parents[2] / 'build/startup/test-runner'
        env = dict(os.environ, SDL_VIDEODRIVER='x11', ME1_GL='1', ME1_D3D_CMD='0')
        for mode, expected in (('--test-window-headless', 'M2\tD3D9\n'),
                               ('--test-window-present', 'M2\tD3D9\nM2\tFIRST_PRESENT\n')):
            with self.subTest(mode=mode):
                result = subprocess.run([runner, mode], env=env, capture_output=True, text=True, timeout=15)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, expected)
