"""Private staging and headless checks for the opt-in Task 5 runner."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[2]
MEDIA = {'cudart.dll', 'nvtt.dll', 'binkw32.dll'}
ROW = re.compile(r'^\s*\{0x[0-9a-f]+, "([^"]+)", "([^"]+)", 0x[0-9a-f]+\},$', re.M)
LOAD = re.compile(r'^\[rt\] loaded (\S+) at [0-9a-f]+ \(\d+ funcs, (\d+) imports, (\d+) from guest DLLs, (\d+) without HLE\)$', re.M)
MISS = re.compile(r'^\[rt\] (\S+): no HLE for ([^!\n]+)!([^\n]+)$', re.M)


def require(predicate, message):
    if not predicate:
        raise ValueError(message)


def stage(base, images, game, modules):
    images.mkdir()
    for module in modules:
        require(re.fullmatch(r'[A-Za-z0-9_]+', module), f'invalid prefix: {module}')
        source = (base / module).resolve(strict=True)
        require(source.is_dir() and (source / 'module.c').is_file() and (source / 'image.bin').is_file(),
                f'missing generated base module in {source}')
        (images / module).symlink_to(source, target_is_directory=True)
    subprocess.run([sys.executable, '-B', str(ROOT / 'tools/startup/prepare_compat_dlls.py'),
                    '--game', str(game), '--images', str(images)], check=True)


def read_audit(logs, name, count):
    events = (logs / f'{name}.events').read_text().splitlines(keepends=True)
    stderr = (logs / f'{name}.err').read_text()
    require([line for line in events if line.startswith('M2\tIMPORT_AUDIT')] == [f'M2\tIMPORT_AUDIT\t{count}\n'],
            f'{name}: missing, wrong or duplicate audit completion')
    require(not any(line.startswith(('M2\tENTRY', 'M2\tERROR')) for line in events)
            and 'DllMain(PROCESS_ATTACH)' not in stderr, f'{name}: audit entered or failed guest preparation')
    modules = {}
    for importer, slots, guest, missing in LOAD.findall(stderr):
        key = importer.lower()
        require(key not in modules, f'{name}: duplicate load for {importer}')
        modules[key] = tuple(map(int, (slots, guest, missing)))
    require(len(modules) == count, f'{name}: incomplete load summaries ({len(modules)}/{count})')
    edges = Counter((importer.lower(), dll.lower(), symbol) for importer, dll, symbol in MISS.findall(stderr))
    by_importer = Counter()
    for (importer, _, _), occurrences in edges.items():
        require(importer in modules, f'{name}: diagnostic from unknown importer {importer}')
        by_importer[importer] += occurrences
    keys = {(dll, symbol) for _, dll, symbol in edges}
    for importer, (slots, guest, missing) in modules.items():
        require(guest + missing <= slots, f'{name}: impossible binding counts for {importer}')
        require(by_importer[importer] == missing,
                f'{name}: {importer} mismatch: reported {missing}, diagnosed {by_importer[importer]}')
        print(f'{name} {importer}: standard={slots} guest={guest} unresolved={missing}')
    print(f'{name}: modules={count} standard={sum(m[0] for m in modules.values())} '
          f'guest={sum(m[1] for m in modules.values())} unresolved={sum(edges.values())} keys={len(keys)}')
    return modules, edges, keys


def compare(logs, images, count):
    bm, before, bk = read_audit(logs, 'me2-runner', count)
    cm, after, ck = read_audit(logs, 'me2-runner-media-compat', count + len(MEDIA))
    require(set(cm) == set(bm) | MEDIA and not set(bm) & MEDIA, 'unexpected candidate manifest delta')
    for importer in bm:
        require(cm[importer][0] == bm[importer][0], f'{importer}: standard-slot count changed')
    added_edges, added_keys = after - before, ck - bk
    require(not added_edges and not added_keys,
            f'added unresolved edges: {dict(added_edges)}; added unresolved keys: {sorted(added_keys)}')
    rows = (Path(__file__).parent / 'fixtures/task5_iat_rows.inc').read_text()
    expected = {(dll, sym) for dll, sym in ROW.findall(rows) if dll == 'nvtt.dll' or sym == '_BinkSetPan@12'}
    require(len(expected) == 26 and bk - ck == expected and
            before - after == Counter({('masseffect2.exe', *key): 1 for key in expected}),
            'removed unresolved edges or keys do not match the 26 Task 5 imports')
    for importer in sorted(MEDIA):
        inventory = json.loads((images / importer[:-4] / 'imports.json').read_text())
        require(len(inventory['regular']) == cm[importer][0], f'{importer}: standard inventory mismatch')
        delayed = inventory['delay']
        require(len(delayed) == (19 if importer == 'binkw32.dll' else 0), f'{importer}: unexpected delay inventory')
        for slot, dll, symbol in delayed:
            require(dll.lower() == 'mss32.dll', f'{importer}: unexpected delay provider {dll}')
            print(f'unsupported optional delay (not in standard gate): {importer} {slot:08x} {dll}!{symbol}')
    print('PASS ordinary IAT audit: removed 26, added 0 edges and 0 keys')


def run(work, build, images, game, count):
    logs = work / 'logs'
    logs.mkdir()
    docs = work / 'docs'
    docs.mkdir()
    (work / 'observer.bin').write_bytes(bytes(16))
    env = os.environ.copy()
    for name in ('DISPLAY', 'WAYLAND_DISPLAY', 'ME1_AL_WAV'):
        env.pop(name, None)
    env.update(ME1_AL_SINK='null', ME1_DRIVE_C=str(docs))

    def invoke(name, label, args, audit=False):
        with (logs / f'{label}.events').open('w+') as out, (logs / f'{label}.err').open('w+') as err:
            command = [str(build / name), *map(str, args)]
            fds = (out.fileno(),) if audit else ()
            if audit:
                command += ['--events-fd', str(out.fileno())]
            result = subprocess.run(command, cwd=work, env=env, pass_fds=fds, stdout=out, stderr=err, timeout=60)
        require(result.returncode == 0, f'{label} exited {result.returncode}; see {logs}')

    for name in ('me2-runner', 'me2-runner-media-compat'):
        invoke(name, name, ['--audit-imports', '--game', game, '--images', images, '--docs', docs], audit=True)
    compare(logs, images, count)
    for mode in ('audit', 'attach'):
        label = f'iat-{mode}'
        invoke('test-task5-iat', label, [game, images, docs, mode])
        expect = f'scoped=26 NVTT=25 Bink=19 EXE-observed=44 failed=0 mode={mode}'
        require(expect in (logs / f'{label}.events').read_text().splitlines(), f'{label}: missing IAT proof')
        stderr = (logs / f'{label}.err').read_text()
        attached = re.findall(r'^\[hle\] (\S+) DllMain\(PROCESS_ATTACH\) = 1$', stderr, re.M)
        if mode == 'audit':
            require('DllMain(PROCESS_ATTACH)' not in stderr, 'IAT audit ran DllMain')
        else:
            ordered = ['msvcr80.dll', 'msvcp80.dll', 'cudart.dll', 'nvtt.dll', 'binkw32.dll']
            require([dll for dll in attached if dll in ordered] == ordered, 'media attach order incorrect')
    for fixture, marker in (('nvtt', 'PASS NVTT BC1 DDS'), ('bink', 'PASS Bink DirectSound pan state')):
        label = f'behavior-{fixture}'
        invoke('test-task5-attached', label, [game, images, docs, fixture, 'ME_EAsig_720p_v2_raw.bik'])
        require(marker in (logs / f'{label}.events').read_text(), f'{label}: missing behavior proof')
    for label in ('iat-audit', 'iat-attach', 'behavior-nvtt', 'behavior-bink'):
        require(not re.search(r'^M2\t(?:ERROR|ENTRY)\b', (logs / f'{label}.events').read_text(), re.M),
                f'{label}: unexpected entry/error event')
    print(f'PASS exact EXE bindings, attach order, NVTT and Bink behavior; logs: {logs}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    p = sub.add_parser('stage')
    p.add_argument('base', type=Path)
    p.add_argument('images', type=Path)
    p.add_argument('game', type=Path)
    p.add_argument('modules', nargs='+')
    p = sub.add_parser('compare')
    p.add_argument('logs', type=Path)
    p.add_argument('images', type=Path)
    p.add_argument('count', type=int)
    p = sub.add_parser('run')
    for arg in ('work', 'build', 'images', 'game'):
        p.add_argument(arg, type=lambda s: Path(s).resolve(strict=True))
    p.add_argument('count', type=int)
    args = vars(parser.parse_args())
    command = args.pop('command')
    try:
        {'stage': stage, 'compare': compare, 'run': run}[command](**args)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')


if __name__ == '__main__':
    main()
