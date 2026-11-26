#!/usr/bin/env python3
"""Compare the PE32 World checksum with its portable oracle and prior loop."""
import argparse
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import struct
import subprocess
import sys

from coverage_evidence import read_bytes, write_report
from resident_capture import records

ROOT = Path(__file__).resolve().parents[1]
TEST = 'tests/world-continuous-crc-i386-test.c'


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if not out.is_relative_to(ROOT / 'working') or (ROOT / args.report).exists():
        parser.error('Choose a fresh owned working directory and a new report')
    out.mkdir(parents=True, exist_ok=False)
    sources = (TEST, 'tools/test-world-queue-crc.py', 'tools/build-scene-observer.py',
               'tools/resident_capture.py', 'runtime/shadow/win32_min.h',
               'protocols/include/mnm/world_continuous_checksum.h')
    fingerprint = {path: digest((ROOT / path).read_bytes()) for path in sources}
    report = dict(schema=1, success=False, sources=fingerprint, repetitions_per_group=64)
    env = dict(os.environ, WINEPREFIX=str(out / 'wineprefix'), WINEDEBUG='-all')
    try:
        archive = read_bytes(args.archive)
        staged = out / 'world-source.bin'
        staged.write_bytes(archive)
        source = next(source for gen, chunk, source, _ in records(staged)
                      if (gen, chunk) == (1, 0))
        (out / 'source.bin').write_bytes(source)
        report.update(archive_sha256=digest(archive), source_sha256=digest(source))
        with (out / 'build.log').open('wb') as log:
            subprocess.run([sys.executable, str(ROOT / 'tools/build-scene-observer.py')],
                           cwd=ROOT, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=60)
            subprocess.run(['clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding',
                            '-fno-builtin', '-fno-stack-protector', '-mno-sse', '-mno-mmx', '-Wall',
                            '-Wextra', '-Werror', '-c', str(ROOT / TEST), '-o', str(out / 'probe.obj')],
                           stdout=log, stderr=subprocess.STDOUT, check=True, timeout=30)
            exe = out / 'probe.exe'
            subprocess.run(['lld-link', '/machine:x86', '/entry:start', '/subsystem:console',
                            '/nodefaultlib', '/safeseh:no', '/timestamp:0', f'/out:{exe}',
                            str(out / 'probe.obj'), str(ROOT / 'working/build/scene-observer/kernel32.lib')],
                           stdout=log, stderr=subprocess.STDOUT, check=True, timeout=30)
        with (out / 'wine.log').open('wb') as log:
            result = subprocess.run(['xvfb-run', '-a', 'wine', str(exe)], cwd=out, env=env,
                                    stdout=log, stderr=subprocess.STDOUT, timeout=120)
        report.update(binary_sha256=digest(exe.read_bytes()), exit_code=result.returncode)
        if result.returncode:
            raise ValueError('The PE32 fixture did not complete')
        frequency, size, real_crc, synthetic_crc, *ticks = struct.unpack(
            '<20Q', (out / 'result.bin').read_bytes())
        if size != len(source) or not frequency or not all(ticks):
            raise ValueError('Checksum fixture returned an invalid timing witness')
        milliseconds = [1000 * value / frequency / 64 for value in ticks]
        samples = dict(serial=milliseconds[::2], parallel=milliseconds[1::2])
        report.update(real_source_bytes=size, real_crc32c=real_crc, synthetic_source_bytes=4842819,
                      synthetic_crc32c=synthetic_crc, samples_ms=samples,
                      median_ms={key: median(values) for key, values in samples.items()},
                      sources_stable=all(digest((ROOT / p).read_bytes()) == h for p, h in fingerprint.items()))
        report['success'] = report['sources_stable']
    except (OSError, ValueError, StopIteration, struct.error, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        if (out / 'wineprefix').exists():
            subprocess.run(['wineserver', '-k'], env=env, check=False, timeout=15)
        write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({key: report.get(key) for key in ('success', 'median_ms', 'error')}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
