import importlib.util
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

spec = importlib.util.spec_from_file_location('prepare_physx', Path(__file__).resolve().parents[1] / 'tools/physx/prepare.py')
physx = importlib.util.module_from_spec(spec)
spec.loader.exec_module(physx)


class PrepareTests(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.game = Path(tmp.name) / 'game'
        self.dlls = self.game / 'Binaries'
        self.dlls.mkdir(parents=True)
        self.images = Path(tmp.name) / 'images'
        (self.dlls / 'PhysXLoader.dll').write_bytes(b'wrong loader')

    def test_physx_pair_required(self):
        with self.assertRaisesRegex(ValueError, 'missing PhysXCore.dll'):
            physx.prepare(self.game, self.images)
        self.assertFalse(self.images.exists())

    def test_physx_wrong_digest(self):
        (self.dlls / 'PhysXCore.dll').write_bytes(b'wrong core')
        with self.assertRaisesRegex(ValueError, 'digest'):
            physx.prepare(self.game, self.images)
        self.assertFalse(self.images.exists())

    def test_cooking_wrong_digest(self):
        dll = self.dlls / 'NxCooking.dll'
        dll.write_bytes(b'wrong cooking build')
        with self.assertRaisesRegex(ValueError, 'digest'):
            physx.prepare_cooking(dll, self.images)
        self.assertFalse(self.images.exists())

    def test_cudart_wrong_digest(self):
        dll = self.dlls / 'physxcudart_20.dll'
        dll.write_bytes(b'wrong runtime')
        with self.assertRaisesRegex(ValueError, 'digest'):
            physx.prepare_cudart(dll, self.images)
        self.assertFalse(self.images.exists())

    def test_cudart_refuses_overwrite(self):
        out = self.images / 'pxcuda'
        out.mkdir(parents=True)
        marker = out / 'marker'
        marker.write_bytes(b'keep')
        with self.assertRaisesRegex(ValueError, 'already exists'):
            physx.prepare_cudart(self.dlls / 'physxcudart_20.dll', self.images)
        self.assertEqual(marker.read_bytes(), b'keep')
