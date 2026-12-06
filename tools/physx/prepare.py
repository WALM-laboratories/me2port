"""Generate guest PhysX modules from the verified NVIDIA 9.09.0814 DLLs."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
SOURCES = (
    ('PhysXLoader.dll', '742e72bcd1df84532d2824159331791d4a4b14827a8e16816647e9dba736c273', 'pxl', ()),
    ('PhysXCore.dll', '1d631d82bcffb1686763738b0cba09b49f928f45d70858f9ab959bb532e84ce3', 'pxc', ('--base', '12000000')),
)
COOKING_DIGEST = 'f5471468a767659e3e46de3c87b4de24cb7d04f04e1216e7952bad556bc1108d'
CUDART_DIGEST = 'e7b1965ab2ba441c2f4040f6203c10e7d9f02bfbb794a25d2a022d95b6f01c70'


def generate(source: Path, out: Path, module: str, *options: str) -> None:
    subprocess.run([sys.executable, str(ROOT / 'source/recomp/recomp.py'), str(source),
                    str(out), '--prefix', module, *options], check=True)


def checked_data(source: Path, digest: str) -> bytes:
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f'{source.name}: digest differs from the selected NVIDIA build')
    return data


def prepare_single(source: Path, images: Path, digest: str, dll: str, prefix: str, base: str) -> None:
    out = images / prefix
    if out.exists() or out.is_symlink():
        raise ValueError(f'output already exists: {out}')
    data = checked_data(source, digest)
    images.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=f'.{prefix}-', dir=images) as temp:
        scratch = Path(temp)
        verified = scratch / dll
        verified.write_bytes(data)
        generate(verified, scratch / prefix, prefix, '--base', base)
        (scratch / prefix).rename(out)


def prepare_cooking(source: Path, images: Path) -> None:
    prepare_single(source, images, COOKING_DIGEST, 'PhysXCooking.dll', 'pxcook', '12600000')


def prepare_cudart(source: Path, images: Path) -> None:
    prepare_single(source, images, CUDART_DIGEST, 'physxcudart_20.dll', 'pxcuda', '12c00000')


def prepare(game: Path, images: Path) -> None:
    binaries = game / 'Binaries'
    for dll, _, module, _ in SOURCES:
        if not (binaries / dll).is_file():
            raise ValueError(f'missing {dll} in {binaries}')
        if (images / module).exists() or (images / module).is_symlink():
            raise ValueError(f'output already exists: {images / module}')
    inputs = []
    for dll, digest, _, _ in SOURCES:
        inputs.append(checked_data(binaries / dll, digest))
    images.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.physx-', dir=images) as scratch:
        scratch = Path(scratch)
        for (dll, _, module, options), data in zip(SOURCES, inputs):
            source = scratch / dll
            source.write_bytes(data)
            generate(source, scratch / module, module, *options)
        (scratch / 'pxl').rename(images / 'pxl')
        try:
            (scratch / 'pxc').rename(images / 'pxc')
        except OSError:
            (images / 'pxl').rename(scratch / 'pxl')
            raise


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--game', type=Path)
    mode.add_argument('--cooking', type=Path, metavar='DLL')
    mode.add_argument('--cudart', type=Path, metavar='DLL')
    parser.add_argument('--images', required=True, type=Path)
    args = parser.parse_args()
    try:
        if args.cooking:
            prepare_cooking(args.cooking, args.images)
        elif args.cudart:
            prepare_cudart(args.cudart, args.images)
        else:
            prepare(args.game, args.images)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')
