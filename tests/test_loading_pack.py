import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest
import wave

spec = importlib.util.spec_from_file_location('loading_pack', Path(__file__).resolve().parents[1] / 'tools/loading/pack.py')
packer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packer)


def riff_frame(marker):
    return b'RIFF' + struct.pack('<I', 14) + b'WEBPVP8L\x01\x00\x00\x00' + bytes((marker, 0))


class PackTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.frames = root / 'frames'
        self.frames.mkdir()
        self.wav, self.out = root / 'input.wav', root / 'out'
        for i in range(2):
            (self.frames / f'{i:06}.webp').write_bytes(riff_frame(i))

    def audio(self, samples=4000):
        with wave.open(str(self.wav), 'wb') as audio:
            audio.setparams((2, 2, 48000, samples, 'NONE', 'not compressed'))
            audio.writeframes(bytes(samples * 4))

    def test_pack_two_frames(self):
        self.audio()
        packer.pack(self.frames, self.wav, 24, self.out)
        frame0, frame1 = riff_frame(0), riff_frame(1)
        self.assertEqual((self.out / 'loading.wpk').read_bytes(),
                         struct.pack('<4sIIIQIQI', b'M2V1', 24, 2, 0, 40, len(frame0),
                                     40 + len(frame0), len(frame1)) + frame0 + frame1)
        self.assertEqual((self.out / 'loading.wav').read_bytes(), self.wav.read_bytes())

    def test_mismatched_duration(self):
        self.audio(3999)
        with self.assertRaisesRegex(ValueError, 'duration'):
            packer.pack(self.frames, self.wav, 24, self.out)
        self.assertFalse(self.out.exists())

    def test_reject_frame_gap(self):
        self.audio()
        (self.frames / '000001.webp').rename(self.frames / '000002.webp')
        with self.assertRaisesRegex(ValueError, 'sequence'):
            packer.pack(self.frames, self.wav, 24, self.out)

    def test_truncated_wav(self):
        self.audio()
        self.wav.write_bytes(self.wav.read_bytes()[:-4])
        with self.assertRaisesRegex(ValueError, 'duration'):
            packer.pack(self.frames, self.wav, 24, self.out)
        self.assertFalse(self.out.exists())

    def test_inconsistent_pcm_metadata(self):
        self.audio()
        data = bytearray(self.wav.read_bytes())
        struct.pack_into('<I', data, 28, 123)
        self.wav.write_bytes(data)
        with self.assertRaisesRegex(ValueError, 'PCM'):
            packer.pack(self.frames, self.wav, 24, self.out)
        self.assertFalse(self.out.exists())

    def test_partial_sample_frame(self):
        self.audio()
        data = bytearray(self.wav.read_bytes()) + b'\x11\0'
        struct.pack_into('<I', data, 4, len(data) - 8)
        struct.pack_into('<I', data, 40, 16001)
        self.wav.write_bytes(data)
        with self.assertRaisesRegex(ValueError, 'duration'):
            packer.pack(self.frames, self.wav, 24, self.out)
        self.assertFalse(self.out.exists())
