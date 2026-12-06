#!/usr/bin/env python3
"""Package pre-exported WebP frames and PCM audio; no codec dependencies."""
import argparse
from pathlib import Path
import shutil
import struct


def validate_wav(path: Path, samples: int) -> None:
    with path.open('rb') as audio:
        header = audio.read(12)
        if len(header) != 12 or header[:4] != b'RIFF' or header[8:] != b'WAVE':
            raise ValueError('expected RIFF PCM WAV')
        end = 8 + int.from_bytes(header[4:8], 'little')
        if end > audio.seek(0, 2):
            raise ValueError('WAV duration exceeds available bytes')
        pos, valid_fmt = 12, False
        while pos + 8 <= end:
            audio.seek(pos)
            kind, size = struct.unpack('<4sI', audio.read(8))
            pos += 8
            if size + (size & 1) > end - pos:
                raise ValueError('WAV duration or chunk exceeds RIFF bounds')
            if kind == b'fmt ':
                if size < 16 or audio.read(16) != struct.pack('<HHIIHH', 1, 2, 48000, 192000, 4, 16):
                    raise ValueError('expected canonical stereo S16LE PCM WAV at 48000 Hz')
                valid_fmt = True
            elif kind == b'data':
                if not valid_fmt:
                    raise ValueError('WAV data is missing preceding PCM format')
                if size != samples * 4:
                    raise ValueError('WAV duration does not match frame sequence')
                return
            pos += size + (size & 1)
        raise ValueError('WAV is missing PCM data')


def pack(frame_dir: Path, wav: Path, fps: int, output: Path) -> None:
    if not 1 <= fps <= 60 or 48000 % fps:
        raise ValueError('fps must divide 48000 and be between 1 and 60')
    frames = sorted(frame_dir.glob('*.webp'))
    if not 1 <= len(frames) <= 100000 or any(p.name != f'{i:06}.webp' for i, p in enumerate(frames)):
        raise ValueError('expected a contiguous WebP sequence starting at 000000.webp')
    samples = len(frames) * (48000 // fps)
    validate_wav(wav, samples)
    entries = []
    offset = 16 + len(frames) * 12
    for path in frames:
        size = path.stat().st_size
        with path.open('rb') as frame:
            hdr = frame.read(12)
        if not (12 <= size <= 8 * 1024 * 1024 and hdr[:4] == b'RIFF' and hdr[8:] == b'WEBP'
                and int.from_bytes(hdr[4:8], 'little') == size - 8):
            raise ValueError(f'invalid WebP RIFF size or signature: {path}')
        entries.append((offset, size))
        offset += size
    output.mkdir()
    with (output / 'loading.wpk').open('xb') as dst:
        dst.write(struct.pack('<4sIII', b'M2V1', fps, len(frames), 0))
        for entry in entries:
            dst.write(struct.pack('<QI', *entry))
        for path in frames:
            with path.open('rb') as src:
                shutil.copyfileobj(src, dst)
    shutil.copyfile(wav, output / 'loading.wav')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--frames', required=True, type=Path)
    parser.add_argument('--wav', required=True, type=Path)
    parser.add_argument('--fps', required=True, type=int)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    try:
        pack(args.frames, args.wav, args.fps, args.output)
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')


if __name__ == '__main__':
    main()
