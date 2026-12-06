from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

from recomp import Recompiler, Unsupported, md

ROOT = Path(__file__).resolve().parents[1]


class FlagsStackTests(unittest.TestCase):
    def test_operand_width_and_guest_flags(self):
        for width, push, pop in ((2, '66 9c', '66 9d'), (4, '9c', '9d')):
            with self.subTest(width=width), TemporaryDirectory() as tmp:
                compiler = Recompiler(SimpleNamespace(imports=[], base=0, entry_rva=0,
                                                       exports={}, relocs=[], is_code=lambda _: True), 'test')
                try:
                    save, restore = (' '.join(compiler.tr(next(md.disasm(bytes.fromhex(op), 0)), 0, set()))
                                     for op in (push, pop))
                except Unsupported as error:
                    self.fail(f'flags stack instruction unsupported: {error}')
                source = Path(tmp) / 'flags.c'
                exe = Path(tmp) / 'flags'
                source.write_text(f'''#include "rt.h"
static uint8_t memory[32];
uint8_t *g_mbase = memory;
int main(void) {{
    CPU cpu = {{.esp=16, .df=1}};
    CPU *c = &cpu;
    FLAGS_DECL;
    cf = pf = zf = sf = of = 1;
    wr32(12, 0xaaaaaaaa);
    wr32(16, 0x11223344);
    {save}
    if (c->esp != {16-width} || rd32(12) != {0x0ec70000 + 0xaaaa if width == 2 else 0x0ec7} || rd32(16) != 0x11223344) return 1;
    if (!cf || !pf || !zf || !sf || !of || !c->df) return 2;
    wr16(c->esp, 0xffff);
    {restore}
    if (c->esp != 16 || MKFLAGS() != 0x0ec7) return 3;
    c->esp -= {width};
    wr16(c->esp, 0);
    {restore}
    return c->esp != 16 || MKFLAGS() != 0x0202;
}}
''')
                subprocess.run(['cc', '-std=c11', '-I', str(ROOT / 'reference/runtime'),
                                str(source), '-o', str(exe)], check=True, timeout=10)
                result = subprocess.run([str(exe)], timeout=10)
                self.assertEqual(result.returncode, 0)
