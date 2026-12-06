from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

from recomp import Recompiler


ROOT = Path(__file__).resolve().parents[1]


class FallthroughTests(unittest.TestCase):
    def test_overlapping_decode_fallthrough_compiles(self):
        base = 0x401000
        # je enters the second byte of a two-byte nop. Both paths reach ret.
        code = bytes.fromhex('74 01 66 90 c3')
        pe = SimpleNamespace(imports=[], base=base, entry_rva=0, exports={},
                             relocs=[], img=code,
                             is_code=lambda addr: base <= addr < base + len(code))
        rc = Recompiler(pe, 'test')
        rc.use_eh = False
        rc.discover()
        generated = '\n'.join(rc.emit_function(base))
        self.assertIn('goto L_401004;', generated)
        with TemporaryDirectory() as tmp:
            src = Path(tmp) / 'fallthrough.c'
            src.write_text('#include "rt.h"\n' + generated + '\n')
            result = subprocess.run(
                ['cc', '-I', str(ROOT / 'reference/runtime'), '-fsyntax-only', str(src)],
                capture_output=True, text=True, timeout=10,
            )
        self.assertEqual(result.returncode, 0, result.stderr)
