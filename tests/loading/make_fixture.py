import base64
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import wave

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/loading'))
from pack import pack


def fixture(out):
    with TemporaryDirectory() as directory:
        root = Path(directory)
        # Independent 1x1 WebP used only for testing.
        (root / '000000.webp').write_bytes(base64.b64decode(
            'UklGRhwAAABXRUJQVlA4TA8AAAAvAAAAAAcQ/Y/+ByKi/wEA'))
        wav = root / 'input.wav'
        with wave.open(str(wav), 'wb') as audio:
            audio.setparams((2, 2, 48000, 2000, 'NONE', 'not compressed'))
            audio.writeframes(b''.join(struct.pack('<hh', n, -n) for n in range(2000)))
        pack(root, wav, 24, out)


if __name__ == '__main__':
    fixture(Path(sys.argv[1]))
