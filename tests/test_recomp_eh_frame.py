from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

from recomp import Recompiler, md

ROOT = Path(__file__).resolve().parents[1]


class EhFrameTests(unittest.TestCase):
    def test_generated_landing_selects_exact_shifted_frame(self):
        for prologue, expected, wrong in (
            ('55 89 e5', 0x7ffc, 0x7fa4),
            ('55 8d 6c 24 a8', 0x7fa4, 0x7ffc),
        ):
            with self.subTest(prologue=prologue), TemporaryDirectory() as tmp:
                # push ebp; establish frame; call a synthetic exception boundary; ret
                code = bytes.fromhex(prologue)
                code += b'\xe8' + (0x1100 - 0x1000 - len(code) - 5).to_bytes(4, 'little') + b'\xc3'
                insns = {i.address: i for i in md.disasm(code, 0x1000)}
                # Restore the saved EBP and consume the original return address.
                epilogue = {i.address: i for i in md.disasm(b'\x5d\xc3', 0x1200)}
                rc = Recompiler(SimpleNamespace(imports=[], base=0, entry_rva=0,
                                               exports={}, relocs=[], is_code=lambda _: True), 'test')
                rc.insn = (insns | epilogue).get
                rc.bodies = {0x1000: set(insns), 0x1200: set(epilogue)}
                rc.funcs = {0x1000, 0x1100, 0x1200}
                rc.eh = SimpleNamespace(owners={0x1000}, landings={0x1200: (0x1000, 'cxx')})
                generated = '\n'.join(rc.emit_function(0x1000) + rc.emit_function(0x1200))
                src = Path(tmp) / 'frame.c'
                exe = Path(tmp) / 'frame'
                src.write_text(f'''#define _POSIX_C_SOURCE 200809L
#include "rt.h"
#include "hle.h"
#include <stdlib.h>
static uint8_t memory[0x9000];
uint8_t *g_mbase = memory;
_Thread_local RtEhFrame *rt_eh_top;
_Thread_local int rt_eh_depth, rt_hle_depth;
void hle_unwind_locks(int depth) {{ (void)depth; }}
_Thread_local HbSlot *hle_hb_cur;
void rt_fault(CPU *c, uint32_t va, const char *why) {{ abort(); }}
void test_1000(CPU *c);
void test_1200(CPU *c);
static int entered;
static void test_1100(CPU *c) {{
    const FuncEntry landing = {{.va=0x1200, .owner=0x1000}};
    if (++entered == 1) {{
        if (c->ebp != {expected}u) exit(3);
        c->ebp = {wrong}u;
        rt_eh_land(c, &landing);
        c->ebp = {expected}u;
        if ({expected}u == 0x7fa4u) {{
            test_1000(c);
            exit(6);  // the inner activation must not land and return here
        }}
    }}
    c->ebp = {expected}u;
    c->esp = 0x7ffc;
    rt_eh_land(c, &landing);
    exit(4);
}}
{generated}
int main(void) {{
    CPU cpu = {{.esp=0x8000, .ebp=0x9000}};
    test_1000(&cpu);
    return entered == ({expected}u == 0x7fa4u ? 2 : 1) && !rt_eh_top &&
        cpu.esp == 0x8004 && cpu.ebp == 0x9000 ? 0 : 5;
}}
''')
                subprocess.run(['cc', '-std=gnu11', '-ffunction-sections', '-fdata-sections',
                                '-Wl,--gc-sections', '-I', str(ROOT / 'reference/runtime'),
                                str(src), str(ROOT / 'reference/runtime/hle_seh.c'),
                                '-o', str(exe)], check=True, timeout=15)
                result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)
