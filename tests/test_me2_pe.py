import struct
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

import pefile_min as pe


def block(page, *words):
    return struct.pack(f'<II{len(words)}H', page, 8 + len(words) * 2, *words)


def mapped(blob):
    image = bytearray(0x3000)
    image[0x2000:0x2000 + len(blob)] = blob
    return bytes(image)


def pe_header(machine=0x14c):
    header = bytearray(0x200)
    header[:2] = b'MZ'
    struct.pack_into('<I', header, 0x3c, 0x80)
    struct.pack_into('<4sHHIIIHH', header, 0x80, b'PE\0\0', machine, 0, 0, 0, 0, 0xe0, 0)
    struct.pack_into('<H', header, 0x98, 0x10b)
    struct.pack_into('<II', header, 0x98 + 56, 0x3000, 0x200)
    return bytes(header)


class RelocationTests(unittest.TestCase):
    def test_reject_relocation_directory_in_zero_fill(self):
        data = bytearray(pe_header())
        data.extend(bytes(0x200))
        struct.pack_into('<H', data, 0x86, 1)
        struct.pack_into('<I', data, 0x98 + 92, 16)
        struct.pack_into('<II', data, 0x98 + 96 + 5 * 8, 0x1200, 8)
        struct.pack_into('<8sIIII', data, 0x178, b'.reloc', 0x400, 0x1000, 0x200, 0x200)
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / 'test.exe'
            path.write_bytes(data)
            with self.assertRaisesRegex(ValueError, 'relocation directory is not file-backed'):
                pe.PE(path)

    def test_reject_oversized_image_before_mapping(self):
        data = bytearray(pe_header())
        struct.pack_into('<I', data, 0x98 + 56, 64 * 1024 * 1024 + 4096)
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / 'test.exe'
            path.write_bytes(data)
            with self.assertRaisesRegex(ValueError, 'image exceeds 64 MiB'):
                pe.PE(path)

    def test_decode_highlow_and_absolute(self):
        data = block(0x1000, 0x3010, 0)
        self.assertEqual(pe.decode_relocs(mapped(data), 0x2000, len(data)), [0x1010])

    def test_reject_truncated_block(self):
        data = block(0x1000, 0x3010, 0)
        with self.assertRaisesRegex(pe.PEFormatError, 'relocation block'):
            pe.decode_relocs(mapped(data), 0x2000, len(data) - 2)

    def test_reject_target_overrun(self):
        with self.assertRaisesRegex(pe.PEFormatError, 'relocation target'):
            pe.decode_relocs(mapped(block(0x2000, 0x3fff, 0)), 0x2000, 12)

    def test_reject_nonzero_tail(self):
        data = block(0x1000, 0x3010, 0) + bytes(8) + b'\x01'
        with self.assertRaisesRegex(pe.PEFormatError, 'relocation padding'):
            pe.decode_relocs(mapped(data), 0x2000, len(data))

    def test_reject_wrong_machine(self):
        pe.require_i386_pe32(pe_header())
        with self.assertRaisesRegex(pe.PEFormatError, 'i386 PE32'):
            pe.require_i386_pe32(pe_header(0x8664))

    def test_wrong_digest_keeps_declared_directory(self):
        sections = [pe.Section('.reloc', 0xee7000, 0x1418fe, 0xe65000, 0x142000, 0)]
        self.assertEqual(pe.reloc_bounds('0' * 64, (0xe01078, 0x18), sections), (0xe01078, 0x18))
        rva, size = pe.reloc_bounds('0' * 64, (0x2000, 8), sections)
        with self.assertRaisesRegex(pe.PEFormatError, 'relocation block'):
            pe.decode_relocs(mapped(struct.pack('<II', 0, 0x56413f2e)), rva, size)

    def test_profile_uses_bounded_section(self):
        digest = 'b7d894d8fefedd246639a6a6263dcf6a73e95a90508e1b22855768c50d7eaa44'
        declared = (0xe01078, 0x18)
        exact = pe.Section('.reloc', 0xee7000, 0x1418fe, 0xe65000, 0x142000, 0)
        self.assertEqual(pe.reloc_bounds(digest, declared, [exact]), (0xee7000, 0x1418fe))
        with self.assertRaises(pe.PEFormatError):
            pe.reloc_bounds(digest, declared, [])
        with self.assertRaises(pe.PEFormatError):
            pe.reloc_bounds(digest, declared, [pe.Section('.reloc', 0xee7000, 8, 0xe65000, 0x142000, 0)])


def delay_fixture():
    image = bytearray(0x3000)
    struct.pack_into('<8I', image, 0x2000, 1, 0x2200, 0, 0x2100, 0x2110, 0, 0, 0)
    struct.pack_into('<3I', image, 0x2110, 0x2210, 0x80000007, 0)
    image[0x2200:0x2208] = b'foo.dll\0'
    image[0x2210:0x2216] = b'\0\0Bar\0'
    return bytes(image)


class DelayImportTests(unittest.TestCase):
    def test_delay_named_and_ordinal(self):
        self.assertEqual(pe.decode_delay_imports(delay_fixture(), 0x2000, 64, 0x400000),
                         [(0x402100, 'foo.dll', 'Bar'), (0x402104, 'foo.dll', '#7')])

    def test_reject_unterminated_delay_directory(self):
        with self.assertRaisesRegex(pe.PEFormatError, 'delay import terminator'):
            pe.decode_delay_imports(delay_fixture(), 0x2000, 32, 0x400000)
