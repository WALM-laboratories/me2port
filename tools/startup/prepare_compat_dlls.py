"""Recompile the selected local ME2 NVTT, Bink and CUDA runtime DLLs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[2]
RECOMP = ROOT / 'source/recomp'
SOURCES = (
    ('nvtt', 0x13400000, 0x33000, 'afb35575d412d29df0ebcf9f39bcaa8dc7c1b0883a3ddac5f69b1cf09ddbb291'),
    ('binkw32', 0x13500000, 0x37000, '088cd328b6fad2514500714c777fa7dc8e30a9f61ea7dc96549a7835459c4ef6'),
    ('cudart', 0x13600000, 0x29000, 'fe26069cc8d98f287dea83a80dc28d581e462ce601527025af0e757c152c608b'),
)


def module_span(module):
    text = module.read_text()
    base = re.search(r'\b(\w+)_base\s*=\s*(0x[0-9a-fA-F]+)u\b', text)
    size = re.search(r'\b(\w+)_image_size\s*=\s*(0x[0-9a-fA-F]+)u\b', text)
    if not base or not size or base[1] != size[1]:
        raise ValueError(f'{module}: missing generated module span')
    start, length = int(base[2], 16), int(size[2], 16)
    if not length or start + length > 2**32:
        raise ValueError(f'{module}: invalid generated module span')
    return start, length


def validate_placement(images, occupied_images):
    reserved = [(name, base, size) for name, base, size, _ in SOURCES]
    occupied = []
    for root in {images, *occupied_images}:
        for module in sorted(root.glob('*/module.c')):
            occupied.append((str(module), *module_span(module)))
    for i, (name, base, size) in enumerate(reserved):
        if not size or base % 0x10000 or size % 0x1000 or base + size > 2**32:
            raise ValueError(f'{name}: invalid reserved image range')
        for other, start, length in reserved[:i] + occupied:
            if base < start + length and start < base + size:
                raise ValueError(f'{name}: image overlap with {other}')


def check_empty(path):
    if path.exists() or path.is_symlink():
        raise ValueError(f'output already exists: {path}')


def prepare(game: Path, images: Path, occupied_images=()):
    game, images = game.resolve(), images.resolve()
    if any(images.is_relative_to(p) for p in (game, (ROOT / 'game').resolve(), (ROOT / 'reference').resolve())):
        raise ValueError('output cannot be inside game or reference input trees')
    occupied_images = [p.resolve(strict=True) for p in occupied_images]
    if any(not p.is_dir() for p in occupied_images):
        raise ValueError('--occupied-images must name an image directory')
    for prefix, *_ in SOURCES:
        check_empty(images / prefix)
    validate_placement(images, occupied_images)

    verified = {}
    for prefix, _, _, digest in SOURCES:
        source = game / 'Binaries' / f'{prefix}.dll'
        data = source.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f'{source}: digest differs from the selected ME2 build')
        verified[prefix] = data

    # Import the existing parser without emitting cache files in source/recomp.
    old_bytecode = sys.dont_write_bytecode
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(RECOMP))
    try:
        from pefile_min import PE
    finally:
        sys.path.pop(0)
        sys.dont_write_bytecode = old_bytecode

    images.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.compat-dlls-', dir=images) as temp:
        staging = Path(temp)
        for prefix, base, size, _ in SOURCES:
            source = staging / f'{prefix}.dll'
            source.write_bytes(verified[prefix])
            image = PE(source, rebase=base)
            if image.size_image != size or not image.relocs or not image.is_code(base + image.entry_rva):
                raise ValueError(f'{source.name}: unexpected image size, relocation table, or entry point')
            out = staging / prefix
            subprocess.run([sys.executable, '-B', str(RECOMP / 'recomp.py'), str(source), str(out),
                            '--prefix', prefix, '--base', f'{base:x}'], check=True)
            if module_span(out / 'module.c') != (base, size) or (out / 'image.bin').read_bytes() != image.img:
                raise ValueError(f'{source.name}: generated span or mapped image differs from the verified PE')
            expected = {'regular': image.imports, 'delay': image.delay_imports}
            if json.loads((out / 'imports.json').read_text()) != json.loads(json.dumps(expected)):
                raise ValueError(f'{source.name}: generated import inventory differs from the verified PE')

        # Publish only after every input and generated module is verified.
        validate_placement(images, occupied_images)
        published = []
        try:
            for prefix, *_ in SOURCES:
                out = images / prefix
                check_empty(out)
                (staging / prefix).rename(out)
                published.append(out)
        except (OSError, ValueError):
            for out in reversed(published):
                out.rename(staging / out.name)
            raise


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', type=Path, required=True, help='local ME2 root containing Binaries/')
    parser.add_argument('--images', type=Path, required=True, help='output directory for generated module subdirectories')
    parser.add_argument('--occupied-images', type=Path, action='append', default=[],
                        help='additional read-only generated image directory to check for placement conflicts')
    args = parser.parse_args()
    try:
        prepare(args.game, args.images, args.occupied_images)
    except (OSError, ValueError, struct.error, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')
