#!/usr/bin/env python3
"""Replay retained original spell sources on an owned Apple M1 X11 display.

Compare every native word with small-sprite batching disabled/enabled. CPU wall
and submission counters describe this replay, not live FPS or simulation speed.
The compressed input must be frozen after its capture writer has joined.
"""
import argparse
import hashlib
import importlib.util
import io
import json
import os
import re
from pathlib import Path
import shlex
import sqlite3
import subprocess
import tempfile

from check_inputs import paths as checked_inputs
from coverage_evidence import Store, pending_path, write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NR.spell-effect-profiling'


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--corpus', type=Path, required=True)
    p.add_argument('--worlds', type=int, required=True)
    p.add_argument('--report', type=Path, required=True)
    p.add_argument('--build', type=Path, default=ROOT/'working/build/qt-shell')
    a = p.parse_args()
    if not 64 <= a.worlds <= 8192 or (ROOT/a.report).exists():
        p.error('Use a new report and 64..8192 Worlds')
    env = dict(os.environ, QT_QPA_PLATFORM='xcb', MNM_WORLD_OWNER_PROFILE='1')
    if env.get('DISPLAY') in (None, '', ':0', ':0.0') or not env.get('XDG_RUNTIME_DIR', '').startswith('/tmp/mnm-spell-'):
        p.error('Use an owned isolated spell-profile desktop')
    for name in ('LIBGL_ALWAYS_SOFTWARE', 'GALLIUM_DRIVER', 'MESA_LOADER_DRIVER_OVERRIDE'):
        env.pop(name, None)
    spec = importlib.util.spec_from_file_location('spell_claims', ROOT/'tools/draft-coverage-claims.py')
    draft = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(draft)
    declaration = draft.declaration(ROOT, json.loads((ROOT/'research/runtime/coverage/register.json').read_text()),
                                    [BEHAVIOR], [BEHAVIOR+'.captured-sources'])
    report = dict(success=False, sources=declaration['sources'], claims=declaration['claims'],
                  scope=__doc__, artifacts=[], commands=[], results={})
    with tempfile.TemporaryDirectory(prefix='spell-replay-', dir=ROOT/'working') as directory:
        out = Path(directory)
        store = Store(pending_path(ROOT))

        def retain(path, label):
            with path.open('rb') as stream, store.db:
                digest = store.put(stream, path.stat().st_size)
            value = dict(label=label, sha256=digest, size=path.stat().st_size)
            report['artifacts'].append(value)
            return value

        def run(label, command, timeout=900, refused=None):
            command = list(map(str, command))
            log = out/(label+'.log')
            with log.open('xb') as stream:
                result = subprocess.run(command, cwd=ROOT, env=env, stdout=stream,
                                        stderr=subprocess.STDOUT, timeout=timeout)
            retain(log, label+'.log')
            report['commands'].append(dict(argv=command, returncode=result.returncode))
            if refused is not None:
                if result.returncode != 1 or refused not in log.read_text():
                    raise ValueError(label+' did not refuse the malformed input')
            elif result.returncode:
                raise ValueError(label+' failed: '+log.read_text()[-3000:])
            return log.read_text()

        try:
            assets = checked_inputs(ROOT)['game']
            with sqlite3.connect(ROOT/'working/check-inputs.sqlite3') as db:
                body, digest = db.execute("SELECT manifest,sha256 FROM inputs WHERE kind='game'").fetchone()
            with store.db:
                assert store.put(io.BytesIO(body), len(body)) == digest
            report['asset_manifest'] = dict(sha256=digest, size=len(body))
            report['captured_source'] = retain(a.corpus, 'compressed-original-source')
            report['requested_worlds'] = a.worlds
            run('build', ['cmake', '--build', a.build, '--target', 'mnm-spell-effect-profile', '--parallel', '4'])
            build = a.build.resolve()
            pending = [build/'world-rolling/CMakeFiles/mnm-spell-effect-profile.dir/link.txt']
            seen, closure = set(), set()
            while pending:
                link = pending.pop().resolve()
                if link in seen:
                    continue
                seen.add(link)
                base = link.parents[2]
                objects = 0
                for token in shlex.split(link.read_text()):
                    path = (base/Path(token)).resolve()
                    if path.suffix not in ('.o', '.a') or not path.is_relative_to(build):
                        continue
                    if path.suffix == '.a':
                        pending.append(path.parent/'CMakeFiles'/(path.stem.removeprefix('lib')+'.dir/link.txt'))
                        continue
                    objects += 1
                    for name in shlex.split(Path(str(path)+'.d').read_text().replace('\\\n', ' ')):
                        source = (base/Path(name)).resolve()
                        if source.is_relative_to(ROOT) and not source.is_relative_to(ROOT/'working'):
                            closure.add(source.relative_to(ROOT).as_posix())
                if not objects:
                    raise ValueError('Missing linked object receipts: '+str(link))
            report['compiled_dependencies'] = sorted(closure)
            recipes = set()
            for name in re.findall(r'"([^\"]+)"', (build/'CMakeFiles/Makefile.cmake').read_text()):
                path = Path(name).resolve()
                if path.is_relative_to(ROOT) and not path.is_relative_to(ROOT/'working') and path.is_file():
                    recipes.add(path.relative_to(ROOT).as_posix())
            if 'apps/qt-shell/CMakeLists.txt' not in recipes:
                raise ValueError('Missing CMake configuration dependency receipts')
            report['configure_dependencies'] = sorted(recipes)
            closure.update(recipes)
            report['sources'].update({name: sha(ROOT/name) for name in closure})
            for name in sorted(report['sources']):
                retain(ROOT/name, 'source/'+name)
            binary = build/'world-rolling/mnm-spell-effect-profile'
            retain(binary, 'binary/mnm-spell-effect-profile')
            for label, body, message in (
                    ('bad-magic', b'MNMPROF1', 'expects verified prefix-compressed MNMPROF4'),
                    ('truncated-header', b'MNMPROF4x', 'Truncated spell source capture')):
                malformed = out/label
                malformed.write_bytes(body)
                run(label, [binary, malformed, assets, 64], refused=message)
            report['results']['malformed_archive_refusals'] = 2
            # Exercise the unchanged codec's prefix, hash and malformed controls.
            flags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', '--libs', 'Qt6Core'], text=True))
            flags += shlex.split(subprocess.check_output(['pkg-config', '--cflags', 'libzstd'], text=True))
            fixture = out/'codec-test'
            run('codec-build', ['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-pedantic', '-Wno-c++26-extensions', '-fPIC', '-pthread',
                                ROOT/'tests/campaign-source-capture-test.cpp', ROOT/'apps/qt-shell/resident_profile_capture.cpp', *flags, '-o', fixture])
            retain(fixture, 'binary/codec-test')
            report['results']['codec'] = json.loads(run('codec', [fixture, out/'codec-wire']).splitlines()[-1])
            report['results']['independent_codec'] = json.loads(run('independent-codec', ['python3', '-B', ROOT/'tests/test-campaign-source-capture.py', out/'codec-wire']).splitlines()[-1])
            output = run('spell-replay', [binary, a.corpus, assets, a.worlds])
            report['results']['replay'] = json.loads(next(line for line in reversed(output.splitlines()) if line.startswith('{')))
            assert report['results']['replay']['success'] and report['results']['replay']['worlds'] == a.worlds
            assert checked_inputs(ROOT)['game'] == assets
            assert sha(a.corpus) == report['captured_source']['sha256']
            report['success'] = True
        except Exception as error:
            report['error'] = str(error)
        finally:
            report['sources_stable'] = all(sha(ROOT/name) == digest for name, digest in report['sources'].items())
            report['success'] &= report['sources_stable']
            store.close()
            write_report(ROOT, a.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'], report=str(a.report), error=report.get('error'))), flush=True)
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
