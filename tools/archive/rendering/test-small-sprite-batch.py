#!/usr/bin/env python3
"""Check ordered small-sprite batching, optionally against retained World sources.

Hardware runs require an already isolated X11 desktop. No physical input is sent.
CPU timings include driver/scheduler waits; diagnostic reads are outside timing.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shlex
import sqlite3
import struct
import subprocess
import tempfile
import time

from coverage_evidence import Store, pending_path, write_report
from resident_capture import records
from check_inputs import paths as checked_inputs

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NR.ordered-small-sprite-batches'


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    value = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(value)
    return value


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--build', type=Path, default=ROOT/'working/build/qt-shell')
    parser.add_argument('--hardware', action='store_true')
    parser.add_argument('--corpus', type=Path)
    parser.add_argument('--assets', type=Path)
    args = parser.parse_args()
    if args.report.exists():
        raise ValueError('Use a new immutable report path')
    if bool(args.corpus) != bool(args.assets):
        raise ValueError('Captured replay requires both --corpus and --assets')
    env = dict(os.environ, QT_QPA_PLATFORM='xcb')
    if args.hardware:
        if env.get('DISPLAY') in (None, '', ':0', ':0.0') or not env.get('XDG_RUNTIME_DIR', '').startswith('/tmp/mnm-slow-'):
            raise ValueError('Hardware checks require a caller-owned isolated desktop')
        for key in ('LIBGL_ALWAYS_SOFTWARE', 'GALLIUM_DRIVER', 'MESA_LOADER_DRIVER_OVERRIDE'):
            env.pop(key, None)
    else:
        env.update(LIBGL_ALWAYS_SOFTWARE='1', GALLIUM_DRIVER='llvmpipe', LP_NUM_THREADS='2')
    scenarios = [BEHAVIOR+'.fixture'] + ([BEHAVIOR+'.captured-bury'] if args.corpus else [])
    draft = module('sprite_claims', ROOT/'tools/draft-coverage-claims.py')
    declaration = draft.declaration(ROOT, json.loads((ROOT/'research/runtime/coverage/register.json').read_text()), [BEHAVIOR], scenarios)
    report = dict(success=False, sources=declaration['sources'], claims=declaration['claims'],
                  hardware=args.hardware, scope=__doc__, commands=[], results={}, artifacts=[])
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix='small-sprite-', dir=ROOT/'working') as temporary:
        out = Path(temporary)
        store = Store(pending_path(ROOT))
        def retain(path, label):
            with path.open('rb') as stream, store.db:
                digest = store.put(stream, path.stat().st_size)
            report['artifacts'].append(dict(label=label, sha256=digest, size=path.stat().st_size))

        def run(label, command, timeout=600):
            command = [str(v) for v in command]
            log = out/(label+'.log')
            with log.open('xb') as stream:
                process = subprocess.run(command, cwd=ROOT, env=env, stdout=stream,
                                         stderr=subprocess.STDOUT, timeout=timeout)
            retain(log, label+'.log')
            report['commands'].append(dict(label=label, argv=command, exit_code=process.returncode))
            if process.returncode:
                raise ValueError(label+' failed: '+log.read_text()[-4000:])
            return log.read_text()

        try:
            targets = ['mnm-qt-shell', 'small-sprite-batch-test', 'small-colour-batch-test', 'scene-renderer-test', 'small-sprite-capture-test']
            run('build', ['cmake', '--build', args.build, '--target', *targets, '--parallel', '4'])
            campaign = module('sprite_link_closure', ROOT/'tools/test-native-campaign.py')
            closure = campaign.linked_compiler_sources(args.build, ROOT)
            # Include actual fixture compiler dependencies as well as the shell.
            for target in targets[1:]:
                for receipt in args.build.rglob(target+'.cpp.o.d'):
                    for token in shlex.split(receipt.read_text().replace('\\\n', ' ')):
                        path = Path(token)
                        if path.is_absolute() and path.is_relative_to(ROOT) and not path.is_relative_to(ROOT/'working'):
                            closure.add(path.relative_to(ROOT).as_posix())
            report['sources'].update({name: sha(ROOT/name) for name in closure})
            report['compiled_dependencies'] = sorted(closure)
            # Keep exact compiler-input bytes and tested executables through custody.
            for name in sorted(report['sources']):
                retain(ROOT/name, 'source/'+name)
            for target in targets:
                paths = [p for p in args.build.rglob(target) if p.is_file() and os.access(p, os.X_OK)]
                if len(paths) != 1:
                    raise ValueError('Ambiguous executable: '+target)
                retain(paths[0], 'binary/'+target)
                if target in ('mnm-qt-shell', 'small-sprite-capture-test'):
                    continue
                command = [paths[0]]
                if not args.hardware:
                    command = ['xvfb-run', '-a', *command]
                output = run(target, command, 120)
                if target == 'scene-renderer-test':
                    result = dict(success=True, stdout=output)
                else:
                    result = json.loads(next(line for line in reversed(output.splitlines()) if line.startswith('{')))
                    if not result['success']:
                        raise ValueError('Failed fixture result')
                    if args.hardware and 'Apple M1' not in result.get('driver', ''):
                        raise ValueError('Hardware fixture used a different renderer')
                report['results'][target] = result
            if args.corpus:
                if checked_inputs(ROOT).get('game') != args.assets.resolve():
                    raise ValueError('Replay assets must be the hash-verified catalogued game input')
                with sqlite3.connect(ROOT/'working/check-inputs.sqlite3') as catalog:
                    manifest, digest = catalog.execute("SELECT manifest,sha256 FROM inputs WHERE kind='game'").fetchone()
                with store.db:
                    stored = store.put(__import__('io').BytesIO(manifest), len(manifest))
                if stored != digest:
                    raise ValueError('Asset catalog identity differs')
                report['asset_manifest'] = dict(sha256=stored, size=len(manifest))
                retain(args.corpus, 'captured-source-prefix')
                flat = out/'prefix.bin'
                count = 0
                with flat.open('xb') as stream:
                    stream.write(b'MNMPROF1')
                    for generation, chunk, source, request in records(args.corpus):
                        if chunk or generation != count+1 or generation > 64:
                            raise ValueError('Expected exactly the contiguous first64 Worlds without chunks')
                        stream.write(struct.pack('<QII', generation, len(source), len(request)))
                        stream.write(source); stream.write(request); count += 1
                if count != 64:
                    raise ValueError('Missing early effect prefix')
                report['captured_prefix'] = dict(sha256=sha(args.corpus), size=args.corpus.stat().st_size, worlds=count, flat_sha256=sha(flat))
                binary = next(p for p in args.build.rglob('small-sprite-capture-test') if p.is_file() and os.access(p, os.X_OK))
                command = [binary, flat, args.assets]
                if not args.hardware:
                    command = ['xvfb-run', '-a', *command]
                output = run('captured-prefix', command, 180)
                result = json.loads(next(line for line in reversed(output.splitlines()) if line.startswith('{')))
                if not result['success'] or (args.hardware and 'Apple M1' not in result['driver']):
                    raise ValueError('Captured prefix renderer/refusal')
                report['results']['captured-prefix'] = result
                # Source capture is not an original destination oracle. Asset content
                # is covered by the separately verified immutable installation.
                report['asset_root'] = str(args.assets.resolve())
                if checked_inputs(ROOT).get('game') != args.assets.resolve():
                    raise ValueError('Replay assets changed')
            report['success'] = True
        except Exception as error:
            report['error'] = str(error)
        finally:
            report['sources_stable'] = all(sha(ROOT/name) == digest for name, digest in report['sources'].items())
            report['success'] &= report['sources_stable']
            report['elapsed_seconds'] = time.monotonic()-started
            store.close()
            write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'], report=str(args.report), error=report.get('error'))), flush=True)
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
