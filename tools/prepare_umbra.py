"""Generate the guest Umbra module from the verified ME2 DLL."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
DIGEST = '198e2bb6d6173039388de60ecb7d24ce8c2d35cef42aef205afd151bc6a0af66'


def prepare_umbra(source: Path, images: Path) -> None:
    out = images / 'umbra'
    if out.exists() or out.is_symlink():
        raise ValueError(f'output already exists: {out}')
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != DIGEST:
        raise ValueError(f'{source}: digest differs from the selected ME2 Umbra build')
    images.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.umbra-', dir=images) as temp:
        staging = Path(temp)
        verified = staging / 'umbra.dll'
        verified.write_bytes(data)
        subprocess.run([sys.executable, str(ROOT / 'source/recomp/recomp.py'), str(verified),
                        str(staging / 'umbra'), '--prefix', 'umbra', '--base', '12e00000'], check=True)
        (staging / 'umbra').rename(out)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dll', type=Path, required=True)
    parser.add_argument('--images', type=Path, required=True)
    args = parser.parse_args()
    try:
        prepare_umbra(args.dll, args.images)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')
