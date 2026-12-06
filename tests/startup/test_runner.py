import os
from pathlib import Path
import subprocess
import struct
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[2]
RUNNER = ROOT / 'build/startup/test-runner'


class RunnerTests(unittest.TestCase):
    def test_guest_without_host_ime_gets_no_context(self):
        result = subprocess.run([str(RUNNER), '--test-imm-no-host-ime'],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_winsock_events_wait_and_reset(self):
        result = subprocess.run([str(RUNNER), '--test-wsa-events'],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_virtual_monitor_uses_configured_screen(self):
        for w, h in ((1280, 720), (1080, 2400), (2560, 1440)):
            with self.subTest(w=w, h=h):
                result = subprocess.run([str(RUNNER), '--test-user32-monitor', str(w), str(h)],
                                        env=dict(os.environ, ME1_SCREEN=f'{w}x{h}'),
                                        capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_guest_keyboard_hook_token_lifecycle(self):
        result = subprocess.run([str(RUNNER), '--test-user32-hook'],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_normal_window_placement_round_trip(self):
        result = subprocess.run([str(RUNNER), '--test-user32-placement'],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_first_present_is_one_shot(self):
        result = subprocess.run([str(RUNNER), '--test-first-present'],
                                capture_output=True, text=True, timeout=5, check=True)
        self.assertEqual(result.stdout, 'M2\tFIRST_PRESENT\n')

    def test_d3dx10_matrix_inverse(self):
        result = subprocess.run([str(RUNNER), '--test-d3dx-inverse'],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def fixture(self):
        work = TemporaryDirectory()
        self.addCleanup(work.cleanup)
        root = Path(work.name)
        for module in ('crt', 'cpp', 'pxl', 'pxc', 'pxcook', 'nxcook', 'pxext', 'pxcuda', 'umbra', 'me2'):
            (root / module).mkdir()
            (root / module / 'image.bin').write_bytes(bytes(16))
        return root

    def run_fixture(self, root, *, overlap=False):
        with (root / 'events').open('w+') as events:
            result = subprocess.run([str(RUNNER), '--game', str(root), '--images', str(root),
                                     '--docs', str(root), '--verify-only', '--events-fd', str(events.fileno())],
                                    env=dict(os.environ, ME2_TEST_OVERLAP=str(int(overlap))),
                                    pass_fds=(events.fileno(),), capture_output=True, text=True, timeout=15)
            events.seek(0)
            return result, events.read()

    def test_crc_mismatch(self):
        root = self.fixture()
        (root / 'me2/image.bin').write_bytes(b'\1' + bytes(15))
        result, events = self.run_fixture(root)
        self.assertNotEqual(result.returncode, 0)
        self.assertRegex(events, r'M2\tERROR\t[^\n]*CRC')
        self.assertNotIn('\tENTRY', events)

    def test_overlap(self):
        result, events = self.run_fixture(self.fixture(), overlap=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertRegex(events, r'M2\tERROR\t[^\n]*overlap')
        self.assertNotIn('\tLIBS', events)

    def test_verify_only_stops_before_entry(self):
        result, events = self.run_fixture(self.fixture())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('M2\tFILES\t10\t10\n', events)
        self.assertNotIn('\tENTRY', events)
        self.assertNotIn('\tD3D9', events)

    def test_physx_verify_only(self):
        result, events = self.run_fixture(self.fixture())
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('M2\tFILES\t10\t10\n', events)
        self.assertNotIn('DllMain', result.stderr)
        self.assertNotRegex(events, r'\t(?:LIBS|ENTRY)')

    def test_physx_crc_mismatch(self):
        root = self.fixture()
        (root / 'pxc/image.bin').write_bytes(b'\1' + bytes(15))
        result, events = self.run_fixture(root)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('pxc: image CRC mismatch', events)
        self.assertNotIn('\tENTRY', events)

    def test_physx_cooking_missing(self):
        root = self.fixture()
        (root / 'pxcook/image.bin').unlink()
        result, events = self.run_fixture(root)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('/pxcook/image.bin', events)
        self.assertNotIn('\tENTRY', events)

    def test_cuda_image_required(self):
        root = self.fixture()
        (root / 'pxcuda/image.bin').unlink()
        result, events = self.run_fixture(root)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('/pxcuda/image.bin', events)
        self.assertNotIn('\tENTRY', events)

    def test_missing_umbra_image(self):
        root = self.fixture()
        (root / 'umbra/image.bin').unlink()
        result, events = self.run_fixture(root)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('/umbra/image.bin', events)
        self.assertNotIn('\tENTRY', events)

    def test_umbra_crc_mismatch(self):
        root = self.fixture()
        (root / 'umbra/image.bin').write_bytes(b'\1' + bytes(15))
        result, events = self.run_fixture(root)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('umbra: image CRC mismatch', events)
        self.assertNotIn('\tENTRY', events)

    def test_game_physx_dependencies_missing(self):
        for module in ('nxcook', 'pxext'):
            with self.subTest(module=module):
                root = self.fixture()
                (root / module / 'image.bin').unlink()
                result, events = self.run_fixture(root)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(f'/{module}/image.bin', events)
                self.assertNotIn('\tENTRY', events)

    def test_physx_range_validation(self):
        result, events = self.run_fixture(self.fixture(), overlap=2)
        self.assertNotEqual(result.returncode, 0)
        self.assertRegex(events, r'pxc: .*overlap')
        self.assertNotIn('\tFILES', events)

    def test_physx_cannot_overlap_hle_heap(self):
        result, events = self.run_fixture(self.fixture(), overlap=3)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('HLE heap', events)
        self.assertNotIn('\tFILES', events)

    def test_failed_dll_attach_remains_failed(self):
        image = self.fixture() / 'pxl/image.bin'
        result = subprocess.run([str(RUNNER), '--test-failed-attach', str(image)],
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_physx_probe_null_is_not_success(self):
        result = subprocess.run([str(RUNNER), '--test-physx-probe'], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('NxCreatePhysicsSDK returned NULL', result.stderr)
        self.assertEqual(result.stderr.count('SDK created'), 1)
        self.assertIn('SDK created at 12345678', result.stderr)

    def test_virtual_alloc_excludes_image(self):
        result = subprocess.run([str(RUNNER), '--test-vmem'], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_main_module_identity(self):
        result = subprocess.run([str(RUNNER), '--test-identity'], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_command_line_to_argv(self):
        result = subprocess.run([str(RUNNER), '--test-command-line'], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_processor_power_information(self):
        result = subprocess.run([str(RUNNER), '--test-power'], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_guest_compatibility_option(self):
        result = subprocess.run([str(RUNNER), '--test-startup-cmdline'], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), '"C:\\MassEffect2\\Binaries\\MassEffect2.exe" -CompatScale=2')

    def test_d3dx9_sdk_version(self):
        result = subprocess.run([str(RUNNER), '--test-d3dx-version'], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_pe_resource_chain(self):
        root = self.fixture()
        image = bytearray(0x1000)
        image[:2] = b'MZ'
        struct.pack_into('<I', image, 0x3c, 0x80)
        image[0x80:0x84] = b'PE\0\0'
        struct.pack_into('<H', image, 0x94, 0xe0)
        struct.pack_into('<H', image, 0x98, 0x10b)
        struct.pack_into('<I', image, 0x98 + 92, 16)
        struct.pack_into('<II', image, 0x98 + 112, 0x200, 0x100)
        for offset, key, target in ((0, 10, 0x80000018), (24, 1010, 0x80000030), (48, 1033, 72)):
            struct.pack_into('<HII', image, 0x200 + offset + 14, 1, key, target)
        struct.pack_into('<II', image, 0x248, 0x280, 1)
        image[0x280] = 0x5a
        path = root / 'resource.bin'
        path.write_bytes(image)
        result = subprocess.run([str(RUNNER), '--test-resource', str(path)], capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
