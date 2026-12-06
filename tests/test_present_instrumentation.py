from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]


class PresentInstrumentationTests(unittest.TestCase):
    def test_vulkan_hook_requires_real_window_and_success(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp) / 'hook.h'
            subprocess.run([sys.executable, str(ROOT / 'source/startup/instrument_d3d.py'),
                            str(ROOT / 'reference/runtime/hle_d3d9_vk.h'), str(out)], check=True)
            hook = next(line.strip() for line in out.read_text().splitlines()
                        if 'startup_first_present();' in line)
            program = Path(tmp) / 'hook.c'
            program.write_text('''
enum { VK_SUCCESS=0, VK_SUBOPTIMAL_KHR=1 };
static struct { int win, fake; } VW;
static int seen;
static void startup_first_present(void) { ++seen; }
static void present(int window_result) {
    ''' + hook + '''
}
int main(void) {
    present(VK_SUCCESS);
    VW.win=1; VW.fake=1; present(VK_SUCCESS);
    VW.fake=0; present(-1);
    if (seen) return 1;
    present(VK_SUCCESS); present(VK_SUBOPTIMAL_KHR);
    return seen!=2;
}
''')
            exe = Path(tmp) / 'hook'
            subprocess.run(['cc', str(program), '-o', str(exe)], check=True)
            self.assertEqual(subprocess.run([str(exe)], timeout=5).returncode, 0)
