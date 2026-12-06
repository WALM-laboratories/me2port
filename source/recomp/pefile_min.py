"""Minimal PE32 loader for the recompiler."""
import hashlib
from pathlib import Path
import struct


class PEFormatError(ValueError):
    pass


ME2_SHA256 = 'b7d894d8fefedd246639a6a6263dcf6a73e95a90508e1b22855768c50d7eaa44'


def require_i386_pe32(data: bytes) -> None:
    if len(data) < 64 or data[:2] != b'MZ':
        raise PEFormatError('missing DOS header for PE image')
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if pe < 64 or pe + 24 > len(data) or data[pe:pe + 4] != b'PE\0\0':
        raise PEFormatError('invalid PE signature or COFF header')
    machine, sections = struct.unpack_from('<HH', data, pe + 4)
    optsz = struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    if optsz < 96 or opt + optsz + 40 * sections > len(data):
        raise PEFormatError('truncated PE optional header or section table')
    if machine != 0x14c or struct.unpack_from('<H', data, opt)[0] != 0x10b:
        raise PEFormatError('expected i386 PE32 image')
    count = struct.unpack_from('<I', data, opt + 92)[0]
    if count > (optsz - 96) // 8:
        raise PEFormatError('PE directories exceed optional header')


def decode_relocs(image: bytes, rva: int, size: int) -> list[int]:
    if (rva, size) == (0, 0):
        return []
    end = rva + size
    if rva <= 0 or size <= 0 or end > len(image):
        raise PEFormatError('invalid PE relocation directory bounds')
    result = []
    while rva < end:
        if end - rva < 8 or image[rva:rva + 8] == bytes(8):
            if any(image[rva:end]):
                raise PEFormatError('nonzero PE relocation padding')
            break
        page, length = struct.unpack_from('<II', image, rva)
        if page % 4096 or length < 8 or length % 4 or rva + length > end:
            raise PEFormatError(f'invalid PE relocation block at RVA 0x{rva:x}')
        for (entry,) in struct.iter_unpack('<H', memoryview(image)[rva + 8:rva + length]):
            kind = entry >> 12
            if kind == 0:
                continue
            if kind != 3:
                raise PEFormatError(f'unsupported PE relocation type {kind}')
            target = page + (entry & 0xfff)
            if target + 4 > len(image):
                raise PEFormatError(f'PE relocation target outside image: RVA 0x{target:x}')
            result.append(target)
        rva += length
    return result


def decode_delay_imports(image: bytes, rva: int, size: int, base: int) -> list[tuple[int, str, str]]:
    if (rva, size) == (0, 0):
        return []
    if rva <= 0 or size <= 0 or rva + size > len(image):
        raise PEFormatError('invalid PE delay import directory bounds')

    def name_at(offset):
        end = image.find(b'\0', offset)
        if not 0 < offset < end:
            raise PEFormatError('missing or unterminated PE delay import name')
        return image[offset:end].decode('latin1')

    result = []
    for entry in range(rva, rva + size - 31, 32):
        descriptor = struct.unpack_from('<8I', image, entry)
        if not any(descriptor):
            return result
        attrs, name, _, iat, int_rva, _, _, _ = descriptor
        if attrs != 1:
            raise PEFormatError(f'unsupported PE delay import attributes 0x{attrs:x}')
        if not (name and iat and int_rva):
            raise PEFormatError('missing PE delay import name, IAT or INT pointer')
        dll = name_at(name)
        while True:
            if max(iat, int_rva) + 4 > len(image):
                raise PEFormatError('PE delay import thunk exceeds image')
            value = struct.unpack_from('<I', image, int_rva)[0]
            if not value:
                break
            symbol = f'#{value & 0xffff}' if value & 0x80000000 else name_at(value + 2)
            result.append((base + iat, dll, symbol))
            iat += 4
            int_rva += 4
    raise PEFormatError('missing PE delay import terminator within directory')


class Section:
    def __init__(s, name, va, vs, rp, rs, fl):
        s.name, s.va, s.vs, s.rp, s.rs, s.fl = name, va, vs, rp, rs, fl
    @property
    def exec(s): return bool(s.fl & 0x20000000)


def reloc_bounds(digest: str, declared: tuple[int, int], sections: list[Section]) -> tuple[int, int]:
    if digest != ME2_SHA256:
        return declared
    matches = [s for s in sections if s.name == '.reloc']
    expected = (0xee7000, 0x1418fe, 0xe65000, 0x142000)
    if (declared != (0xe01078, 0x18) or len(matches) != 1 or
            (matches[0].va, matches[0].vs, matches[0].rp, matches[0].rs) != expected):
        raise PEFormatError('ME2 PE relocation layout does not match the verified profile')
    return expected[:2]


class PE:
    def __init__(self, path, rebase=None, code_ranges=None):
        # code_ranges: [(lo_rva, hi_rva)] - the code part of executable sections, for images whose read-only data
        # is merged into .text (d3dx9_31.dll); None = every byte of an executable section is code
        self.code_ranges = code_ranges
        d = self.data = Path(path).read_bytes()
        require_i386_pe32(d)
        self.sha256 = hashlib.sha256(d).hexdigest()
        pe = struct.unpack_from('<I', d, 0x3c)[0]
        _, nsec, self.timestamp, _, _, optsz, self.chars = struct.unpack_from('<HHIIIHH', d, pe + 4)
        o = pe + 24
        self.entry_rva = struct.unpack_from('<I', d, o + 16)[0]
        self.base = struct.unpack_from('<I', d, o + 28)[0]
        self.size_image = struct.unpack_from('<I', d, o + 56)[0]
        if self.size_image > 64 * 1024 * 1024:
            raise PEFormatError('PE image exceeds 64 MiB')
        self.size_headers = struct.unpack_from('<I', d, o + 60)[0]
        nr = struct.unpack_from('<I', d, o + 92)[0]
        self.dirs = [struct.unpack_from('<II', d, o + 96 + 8 * i) for i in range(nr)]
        self.dirs += [(0, 0)] * max(0, 16 - nr)
        so = o + optsz
        if not (so + 40 * nsec <= self.size_headers <= min(len(d), self.size_image)):
            raise PEFormatError('invalid PE image or header size')
        self.sections = []
        for i in range(nsec):
            nm, vs, va, rs, rp = struct.unpack_from('<8sIIII', d, so + 40 * i)
            fl = struct.unpack_from('<I', d, so + 40 * i + 36)[0]
            self.sections.append(Section(nm.rstrip(b'\0').decode('latin1'), va, vs, rp, rs, fl))
        for s in self.sections:
            if s.va + max(s.vs, s.rs) > self.size_image or (s.rs and s.rp + s.rs > len(d)):
                raise PEFormatError(f'PE section {s.name} exceeds image or file')
        img = bytearray(self.size_image)
        img[:self.size_headers] = d[:self.size_headers]
        for s in self.sections:
            img[s.va:s.va + s.rs] = d[s.rp:s.rp + s.rs]
        self.img = bytes(img)
        self._relocs()
        if rebase is not None and rebase != self.base:
            if not self.relocs:
                raise PEFormatError('cannot rebase PE without HIGHLOW relocations')
            delta = (rebase - self.base) & 0xffffffff
            for r in self.relocs:
                v = (struct.unpack_from('<I', img, r)[0] + delta) & 0xffffffff
                struct.pack_into('<I', img, r, v)
            self.base = rebase
            self.img = bytes(img)
        self._imports(); self._exports()
        self.delay_imports = decode_delay_imports(self.img, *self.dirs[13], self.base)
    def u32(self, rva): return struct.unpack_from('<I', self.img, rva)[0]
    def cstr(self, rva):
        e = self.img.index(b'\0', rva); return self.img[rva:e].decode('latin1')
    def section_of(self, rva):
        for s in self.sections:
            if s.va <= rva < s.va + max(s.vs, s.rs): return s
    def is_code(self, va):
        rva = va - self.base
        if self.code_ranges is not None: return any(lo <= rva < hi for lo, hi in self.code_ranges)
        s = self.section_of(rva); return bool(s and s.exec)
    def is_data(self, va):
        """inside a section, but not code"""
        return self.section_of(va - self.base) is not None and not self.is_code(va)
    def _imports(self):
        self.imports = []  # (iat_va, dll, name)
        rva = self.dirs[1][0]
        while rva:
            oft, _, _, nm, ft = struct.unpack_from('<5I', self.img, rva)
            if not nm: break
            dll = self.cstr(nm); t = oft or ft; i = 0
            while True:
                v = self.u32(t + 4 * i)
                if not v: break
                name = '#%d' % (v & 0xffff) if v & 0x80000000 else self.cstr(v + 2)
                self.imports.append((self.base + ft + 4 * i, dll, name)); i += 1
            rva += 20
    def _exports(self):
        self.exports = {}; self.export_ords = {}   # name -> VA; name -> ordinal (unnamed exports are named '#N')
        rva, sz = self.dirs[0]
        if not rva: return
        nf, nn, af, anp, ao = struct.unpack_from('<5I', self.img, rva + 20)
        ordbase = struct.unpack_from('<I', self.img, rva + 16)[0]
        names = {}
        for i in range(nn):
            names[struct.unpack_from('<H', self.img, ao + 2 * i)[0]] = self.cstr(self.u32(anp + 4 * i))
        for i in range(nf):
            f = self.u32(af + 4 * i)
            if f and not (rva <= f < rva + sz):
                n = names.get(i, '#%d' % (ordbase + i))
                self.exports[n] = self.base + f; self.export_ords[n] = ordbase + i
    def _relocs(self):
        rva, size = reloc_bounds(self.sha256, self.dirs[5], self.sections)
        self.reloc_source = 'section:.reloc' if self.sha256 == ME2_SHA256 else 'directory'
        if rva and size and not (rva + size <= self.size_headers or any(
                s.va <= rva and rva + size <= s.va + s.rs for s in self.sections)):
            raise PEFormatError('PE relocation directory is not file-backed')
        self.relocs = decode_relocs(self.img, rva, size)
        self.reloc_set = set(self.relocs)
