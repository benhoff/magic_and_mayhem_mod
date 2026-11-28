#!/usr/bin/env python3
"""Check direct raster-reference emission and measure the exact append bodies."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import statistics
import subprocess

from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    'runtime/scene/canvas_producers.c', 'runtime/scene/world_continuous.c',
    'runtime/scene/world_source_copy.h', 'tests/world-direct-append-test.c',
    'tools/test-world-direct-append.py',
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--report', required=True, type=Path)
    parser.add_argument('--muvm', action='store_true')
    args = parser.parse_args()
    out, path = args.output.resolve(), args.report.resolve()
    if (out.exists() or path.exists() or not out.is_relative_to(ROOT/'working')
            or not path.is_relative_to(ROOT/'research/runtime')):
        parser.error('Require fresh owned work and evidence paths')
    out.mkdir(parents=True)
    sources = {name: sha((ROOT/name).read_bytes()) for name in SOURCES}
    report = dict(schema=1, success=False, sources=sources, commands=[], artifacts={},
                  scope='Exact i386 append bodies with a modeled admitted owner and source slot. '
                        'The fixture checks canonical and wire bytes, unaligned slots and refusal '
                        'without mutation. CPU timing covers only the append, after lookup and locking.')

    def command(label, args):
        argv = [str(a) for a in args]
        proc = subprocess.run(argv, cwd=out, capture_output=True, timeout=120)
        (out/(label+'.log')).write_bytes(proc.stdout+proc.stderr)
        report['commands'].append(dict(label=label, argv=argv, code=proc.returncode))
        proc.check_returncode()
        return proc.stdout.decode()

    try:
        original = (ROOT/SOURCES[0]).read_text()
        old = next(line for line in original.splitlines() if line.startswith('static void emit_raw('))
        (out/'emit-raw.inc').write_text(old+'\n')
        source = (ROOT/SOURCES[1]).read_text()
        tail = source.index('static u8* continuous_payload(')
        start = source.index('static int continuous_append_raster_reference(')
        (out/'candidate.inc').write_text(source[start:tail])
        binary = out/'append-i386'
        command('compile', ['clang','--target=i386-linux-gnu','-O2','-ffreestanding',
                            '-fno-builtin','-fno-stack-protector','-fno-pie','-mno-sse','-mno-mmx',
                            '-nostdlib','-static','-fuse-ld=lld','-Wl,-e,_start,--image-base=0x10000000',
                            '-Wall','-Wextra','-Werror','-I',out,ROOT/SOURCES[3],'-o',binary])
        if args.muvm:
            launcher = out/'guest.sh'
            launcher.write_text(f'cd {shlex.quote(str(out))} || exit 90\n'
                                f'FEXInterpreter {shlex.quote(str(binary))} > i386.log 2>&1\n'
                                'status=$?\nprintf "%s\\n" "$status" > i386.exit\nexit "$status"\n')
            command('muvm', ['muvm','--','/bin/bash',launcher])
            if (out/'i386.exit').read_text().strip() != '0':
                raise ValueError('Guest fixture did not complete')
            samples=(out/'i386.log').read_text()
        else:
            samples=command('i386',[binary])
        readings = [int(line) for line in samples.splitlines()]
        if len(readings)!=24 or min(readings)<=0:
            raise ValueError('Incomplete paired timing')
        arms = {name:[v for i,v in enumerate(readings) if ((i^(i>>1))&1)==arm]
                for arm,name in enumerate(('previous','direct'))}
        report.update(success=True, wire_and_canonical_equal=True, refusals_without_mutation=9,
                      unaligned_offsets=4, records_per_world=3700, samples_ns=arms,
                      median_ns_per_world={name:statistics.median(v) for name,v in arms.items()})
    finally:
        report['sources_stable'] = all(sha((ROOT/name).read_bytes())==value for name,value in sources.items())
        report['success'] &= report['sources_stable']
        for file in sorted(out.iterdir()):
            if not file.is_file():
                continue
            artifact = path.with_name(path.stem+'-'+file.name+'.bin')
            body=file.read_bytes()
            report['artifacts'][file.name]=dict(record=artifact.relative_to(ROOT).as_posix(),
                                                sha256=write_report(ROOT,artifact,body),bytes=len(body))
        write_report(ROOT,path,(json.dumps(report,indent=2)+'\n').encode())
    print(report['median_ns_per_world'])
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
