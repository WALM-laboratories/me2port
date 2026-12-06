import os
import fcntl
from pathlib import Path
import pty
import re
import select
import subprocess
import termios
from tempfile import TemporaryDirectory
import tty
import unittest

ROOT = Path(__file__).resolve().parents[2]
RUNNER = ROOT / 'build/startup/test-runner'
BASELINE = Path(__file__).with_name('missing-imports-baseline.txt')
MODULES = ('crt', 'cpp', 'pxcuda', 'pxc', 'pxcook', 'pxl', 'nxcook', 'pxext', 'umbra', 'me2')


def parse_import_audit(returncode, events, stderr, expected_modules):
    """Return unique ordinary IAT gaps only after the runner certifies the load."""
    if returncode != 0:
        raise ValueError(f'import audit exited {returncode}')
    event_lines = events.splitlines(keepends=True)
    if any(line.startswith(('M2\tENTRY', 'M2\tERROR\t')) for line in event_lines):
        raise ValueError('import audit entered guest code or reported an error')
    completions = [line for line in event_lines if line.startswith('M2\tIMPORT_AUDIT')]
    if len(completions) != 1:
        raise ValueError('expected exactly one IMPORT_AUDIT event')
    if completions[0] != f'M2\tIMPORT_AUDIT\t{expected_modules}\n':
        raise ValueError(f'expected {expected_modules} modules; got {completions[0].strip()!r}')
    requests = re.findall(r'^\[rt\] [^\n]+?: no HLE for ([^!\n]+)!([^\n]+)$', stderr, re.M)
    return {f'{dll.lower()}!{symbol}' for dll, symbol in requests}


def require_import_inventory(actual, expected):
    differences = []
    if actual - expected:
        differences.append('unexpected: ' + ', '.join(sorted(actual - expected)))
    if expected - actual:
        differences.append('missing from audit: ' + ', '.join(sorted(expected - actual)))
    if differences:
        raise ValueError('; '.join(differences))


class ImportAuditTests(unittest.TestCase):
    def run_audit(self, *flags, omit=None, broken_events=False, broken_stderr=False,
                  fail_final_load=False):
        with TemporaryDirectory() as work:
            root = Path(work)
            for name in MODULES:
                if name != omit:
                    (root / name).mkdir()
                    (root / name / 'image.bin').write_bytes(bytes(16))
            env = dict(os.environ, ME2_TEST_OVERLAP='0',
                       ME2_TEST_AUDIT_FAIL_FINAL_LOAD=str(int(fail_final_load)))
            env.pop('ME1_LIST_MISSING', None)
            with (root / 'events').open('w+') as events, open('/dev/full', 'wb') as full:
                fd = full.fileno() if broken_events else events.fileno()
                result = subprocess.run(
                    [str(RUNNER), '--audit-imports', '--game', work, '--images', work,
                     '--docs', work, '--events-fd', str(fd), *flags],
                    env=env, pass_fds=(fd,), stdout=subprocess.PIPE,
                    stderr=full if broken_stderr else subprocess.PIPE, text=True, timeout=15,
                )
                events.seek(0)
                return result, events.read()

    def test_audit_loads_entire_manifest_without_guest_entry_or_attach(self):
        result, events = self.run_audit()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('M2\tIMPORT_AUDIT\t10\n', events)
        self.assertNotIn('M2\tENTRY', events)
        self.assertEqual(result.stderr.count('no HLE for '), 3)
        self.assertEqual(parse_import_audit(result.returncode, events, result.stderr, 10),
                         {'fixture.dll!MiXeD', 'transitive.dll!#77'})

    def test_audit_cannot_certify_missing_final_image(self):
        result, events = self.run_audit(omit='me2')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('/me2/image.bin', events)
        self.assertNotIn('M2\tIMPORT_AUDIT', events)
        self.assertNotIn('M2\tENTRY', events)

    def test_audit_cannot_certify_failed_final_load(self):
        result, events = self.run_audit(fail_final_load=True)
        self.assertIn('M2\tFILES\t10\t10\n', events)
        self.assertIn('[rt] umbra: no HLE for Transitive.dll!#77', result.stderr)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('M2\tERROR\tme2: runtime could not load image\n', events)
        self.assertNotIn('M2\tIMPORT_AUDIT', events)
        self.assertNotIn('M2\tENTRY', events)

    def test_audit_cannot_certify_unwritable_diagnostics(self):
        result, events = self.run_audit(broken_stderr=True)
        self.assertNotEqual(result.returncode, 0, events)
        self.assertIn('M2\tERROR\timport audit: could not write import diagnostics\n', events)
        self.assertNotIn('M2\tIMPORT_AUDIT', events)
        self.assertNotIn('M2\tENTRY', events)

    def test_audit_fails_if_completion_cannot_be_written(self):
        result, _ = self.run_audit(broken_events=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('could not write IMPORT_AUDIT', result.stderr)

    def test_audit_rejects_competing_flags(self):
        for flags in [('--verify-only',), ('--window',), ('--test-close-after-error',),
                      ('--window', '--loading-wpk', 'wpk', '--loading-wav', 'wav',
                       '--loading-font', 'font')]:
            with self.subTest(flags=flags):
                result, events = self.run_audit(*flags)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(events, '')

    def test_one_module_inventory_is_not_a_complete_install(self):
        events = 'M2\tFILES\t1\t1\nM2\tIMPORT_AUDIT\t1\n'
        with self.assertRaisesRegex(ValueError, 'expected 10 modules'):
            parse_import_audit(0, events, '', 10)

    def test_novel_transitive_key_is_reported(self):
        result, events = self.run_audit()
        keys = parse_import_audit(result.returncode, events, result.stderr, 10)
        with self.assertRaisesRegex(ValueError, 'unexpected: transitive.dll!#77'):
            require_import_inventory(keys, {'fixture.dll!MiXeD'})

    def test_parser_rejects_other_uncertified_audits(self):
        complete = 'M2\tIMPORT_AUDIT\t10\n'
        for rc, events in [(1, complete), (0, ''), (0, complete * 2),
                           (0, complete.rstrip('\n')), (0, complete + 'M2\tENTRY\n'),
                           (0, complete + 'M2\tERROR\tfixture\n')]:
            with self.subTest(rc=rc, events=events):
                with self.assertRaises(ValueError):
                    parse_import_audit(rc, events, '', 10)


class CompatibilityTests(unittest.TestCase):
    def run_compat(self, case, *args):
        return subprocess.run([str(RUNNER), '--test-compat', case, *args],
                              capture_output=True, text=True, timeout=10)

    def test_kernel_compat(self):
        for case in ('pipe', 'pipe-invalid', 'protect', 'vm-lifecycle', 'guest-buffers',
                     'affinity', 'clock', 'kernel-table', 'heap-compact'):
            with self.subTest(case=case):
                result = self.run_compat(case)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_round2_kernel_regressions(self):
        for case in ('heap-frontier', 'pipe-large-read', 'runtime-pages', 'fixed-low-reservation'):
            with self.subTest(case=case):
                result = self.run_compat(case)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_debug_break_rejects_scratch_below_stack(self):
        result = self.run_compat('break-short-stack')
        self.assertEqual(result.returncode, 3, result.stderr)
        self.assertIn('DebugBreak: insufficient guest stack', result.stderr)

    def test_debug_break_dispatches_guest_breakpoint(self):
        result = self.run_compat('break')
        self.assertEqual(result.returncode, 4, result.stderr)
        self.assertIn('80000003', result.stderr)
        self.assertNotIn('missing HLE', result.stderr)

    def test_debug_break_rejects_context_control_transfer(self):
        with TemporaryDirectory() as work:
            image = Path(work) / 'break.bin'
            image.write_bytes(bytes(16))
            result = self.run_compat('break-edit', str(image))
        self.assertEqual(result.returncode, 3, result.stderr)
        self.assertIn('DebugBreak: unsupported CONTEXT control transfer', result.stderr)

    def test_fatal_app_exit_does_not_return(self):
        result = self.run_compat('fatal')
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn('fixture fatal message', result.stderr)
        self.assertNotIn('missing HLE', result.stderr)

    def test_system_compat(self):
        result = self.run_compat('system')
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_guest_locale_enumeration_calls_back_with_utf16_lcid(self):
        with TemporaryDirectory() as work:
            image = Path(work) / 'locale.bin'
            image.write_bytes(bytes(16))
            result = self.run_compat('locale', str(image))
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_window_and_ime_compat(self):
        with TemporaryDirectory() as work:
            image = Path(work) / 'messages.bin'
            image.write_bytes(bytes(16))
            result = subprocess.run([str(RUNNER), '--test-window-and-ime-compat', str(image)],
                                    capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_winsock_loopback(self):
        with TemporaryDirectory() as work:
            image = Path(work) / 'receive.bin'
            image.write_bytes(bytes(16))
            result = subprocess.run([str(RUNNER), '--test-winsock-loopback', str(image)],
                                    capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_winsock_scatter_receive(self):
        result = subprocess.run([str(RUNNER), '--test-winsock-scatter'],
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_winsock_overlapped_receive(self):
        with TemporaryDirectory() as work:
            image = Path(work) / 'receive-exit.bin'
            image.write_bytes(bytes(16))
            result = subprocess.run([str(RUNNER), '--test-winsock-overlapped', str(image)],
                                    capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_winsock_wait_exit(self):
        with TemporaryDirectory() as work:
            image = Path(work) / 'receive-wait.bin'
            image.write_bytes(bytes(16))
            for action in ('terminate', 'cleanup', 'close'):
                with self.subTest(action=action):
                    result = subprocess.run([str(RUNNER), '--test-winsock-wait-exit', action, str(image)],
                                            capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_winsock_tcp_recvfrom_ignores_address(self):
        result = subprocess.run([str(RUNNER), '--test-winsock-tcp-recvfrom'],
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)


class ConsoleCompatibilityTests(unittest.TestCase):
    def test_nonterminal_is_not_a_console(self):
        result = subprocess.run([str(RUNNER), '--test-console', 'absent'], stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)

    def run_pty(self, case, exchange, *, canonical=False, controlling=False):
        master, slave = pty.openpty()
        incoming, outgoing = os.pipe()
        def claim_terminal():
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)
        with (os.fdopen(master, 'wb', buffering=0) as writer,
              os.fdopen(slave, 'rb', buffering=0) as terminal,
              os.fdopen(incoming, 'rb') as control_in,
              os.fdopen(outgoing, 'wb', buffering=0) as control_out):
            if canonical:
                settings = termios.tcgetattr(terminal.fileno())
                settings[3] |= termios.ICANON
                settings[6][termios.VEOF] = b'\x04'
                termios.tcsetattr(terminal.fileno(), termios.TCSANOW, settings)
            else:
                tty.setraw(terminal.fileno())
            mode = termios.tcgetattr(terminal.fileno())
            with subprocess.Popen([str(RUNNER), '--test-console', case], stdin=terminal,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0,
                                  pass_fds=(control_in.fileno(),),
                                  env=dict(os.environ, ME2_CONSOLE_TEST_CONTROL=str(control_in.fileno())),
                                  preexec_fn=claim_terminal if controlling else None) as proc:
                try:
                    exchange(proc, writer, control_out)
                    _, stderr = proc.communicate(timeout=5)
                    self.assertEqual(proc.returncode, 0, stderr)
                    if not writer.closed:
                        self.assertEqual(termios.tcgetattr(terminal.fileno()), mode)
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.communicate()

    def marker(self, proc, expected):
        self.assertTrue(select.select([proc.stdout], [], [], 5)[0], f'no {expected!r} marker')
        line = proc.stdout.readline()
        if not line:
            self.fail(proc.stderr.read().decode(errors='replace'))
        self.assertEqual(line, expected + b'\n')

    def test_shared_queue_with_real_utf8_terminal_input(self):
        def exchange(proc, writer, _control):
            self.marker(proc, b'records')
            self.assertFalse(select.select([proc.stdout], [], [], 0.05)[0], 'record read did not block')
            writer.write(b'X\xc3')  # split multibyte input across writes
            self.marker(proc, b'utf8-tail')
            writer.write(b'\xa9' + '🙂£Z'.encode())
            self.marker(proc, b'line')
            writer.write(b'ab')
            self.assertFalse(select.select([proc.stdout], [], [], 0.05)[0], 'line read returned early')
            writer.write(b'\rC\r')
        self.run_pty('pty', exchange)

    def test_terminal_hangup_wakes_waiting_reader(self):
        def exchange(proc, writer, _control):
            self.marker(proc, b'ready')
            self.assertFalse(select.select([proc.stdout], [], [], 0.05)[0], 'read ended before hangup')
            writer.close()
        self.run_pty('closed', exchange)

    def test_canonical_veof_does_not_detach_open_terminal(self):
        def exchange(proc, writer, _control):
            self.marker(proc, b'ready')
            writer.write(b'\x04')
            self.assertFalse(select.select([proc.stdout], [], [], 0.15)[0], 'VEOF ended the reader')
            writer.write(b'Q\n')
        self.run_pty('canonical-eof', exchange, canonical=True)

    def test_controlling_terminal_recovers_after_background_input(self):
        def exchange(proc, writer, control):
            self.marker(proc, b'background')
            writer.write(b'J')
            self.assertFalse(select.select([proc.stdout], [], [], 0.2)[0])
            control.write(b'F')
        self.run_pty('job-control', exchange, controlling=True)

    def test_terminal_hangup_drains_already_queued_input(self):
        def exchange(proc, writer, control):
            self.marker(proc, b'ready')
            writer.write(b'AB')
            self.marker(proc, b'buffered')
            writer.close()
            control.write(b'F')
        self.run_pty('drain', exchange)
