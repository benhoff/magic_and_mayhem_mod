#!/usr/bin/env python3
"""Check the World packet comparator against the retained terrain draw order."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shlex
import struct
import subprocess

from coverage_evidence import Reader, write_report
from resident_capture import records
from world_queue_probe import decode

ROOT = Path(__file__).resolve().parents[1]
CAPTURE = 'research/runtime/world-queue-replay-live05-20261125.json'
PALETTE_CAPTURE = 'research/runtime/terrain-prefix-replay-20261127.json'
SOURCES = (
    'tools/test-world-packet-equal.py', 'tools/resident_capture.py',
    'tools/world_queue_probe.py', 'tools/inspect-canvas-producers.py',
    'runtime/scene/world_packet_equal.h', 'runtime/scene/world_packet_palette_index.h',
    'tests/world-packet-equal-test.c',
    'tests/rts-controls-freestanding32.h',
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def materialize(root, out, capture=CAPTURE):
    with Reader(root) as evidence:
        report = evidence.json(capture)
        if not (report['success'] and report['sources_stable'] and report['original_unchanged']):
            raise ValueError('Unqualified original World capture')
        def artifact(name):
            ref, = [row for path, row in report['artifacts'].items() if Path(path).name == name]
            raw = evidence.read_bytes(ref['record'])
            if len(raw) != ref['bytes'] or sha(raw) != ref['sha256']:
                raise ValueError('World proof artifact differs from the capture')
            return raw, ref
        trace, trace_ref = artifact('world-queue-probe.bin')
        archive, archive_ref = artifact('world-source.bin')
        trace = decode(trace)
        if trace.mode != 2 or trace.generation != 1:
            raise ValueError('Expected the recorded first World capture')
    source_file = out/'world-source.bin'
    source_file.write_bytes(archive)
    source = next(source for gen, chunk, source, _ in records(source_file) if (gen, chunk) == (1, 0))
    spec = importlib.util.spec_from_file_location('inspect_producers', ROOT/'tools/inspect-canvas-producers.py')
    inspector = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(inspector)
    _, stream = inspector.decode(source, complete=False)
    draw_rows = {r[1]: (r, data) for r, data in stream if r[2] == 9}
    packet_data = bytearray(b'MNMTEC01')
    count = 0
    for tag, caller, source_id, x, y, shade, ordinal, ax, sequence, *clip in trace.calls:
        if tag != 16:
            continue
        r, data = draw_rows[sequence]
        if (r[15], r[17], r[20], r[21], r[22]) != (2, 1, 512, ax, caller) or list(r[10:14]) != clip or (r[8], r[9], r[16]) != (x, y, shade):
            raise ValueError('Terrain packet and original draw witness differ')
        packet_data.extend(struct.pack('<3I', r[19], r[20], source_id))
        packet_data.extend(data)
        count += 1
    if count != 2258:
        raise ValueError('The retained terrain draw order differs')
    (out/'packets.bin').write_bytes(packet_data)
    return dict(trace=trace_ref, archive=archive_ref, packet_count=count, packets_sha256=sha(packet_data))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--main-root', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--report', type=Path, required=True)
    p.add_argument('--muvm', action='store_true')
    p.add_argument('--palette-index', action='store_true', help='Compare the palette-keyed index on the retained current terrain capture')
    a = p.parse_args()
    out, report = a.output.resolve(), a.report.resolve()
    if (out.exists() or report.exists() or not out.is_relative_to(ROOT/'working')
            or not report.is_relative_to(ROOT/'research/runtime')):
        p.error('Choose fresh owned work and evidence paths')
    out.mkdir(parents=True)
    result = dict(schema=1, success=False, sources={name:sha((ROOT/name).read_bytes()) for name in SOURCES},
        scope='Deterministic i386 scalar and SSE2 comparison of the same canonical terrain packet publication decisions, with unreadable guard pages directly after the compared bytes.',
        commands=[], artifacts={})
    if a.palette_index:
        result['scope'] = 'Exact source decisions and indexed lookup cost on the retained terrain capture, including same-key different-byte refusal.'

    def run(label, command, cwd=ROOT):
        argv = list(map(str, command))
        r = subprocess.run(argv, cwd=cwd, capture_output=True, timeout=120)
        (out/(label+'.log')).write_bytes(r.stdout+r.stderr)
        result['commands'].append(dict(label=label, argv=argv, status=r.returncode))
        r.check_returncode()
        return r.stdout

    try:
        result['input'] = materialize(a.main_root.resolve(), out, PALETTE_CAPTURE if a.palette_index else CAPTURE)
        binary = out/'packet-i386'
        run('build', ['clang','--target=i386-linux-gnu','-O2','-ffreestanding','-fno-builtin',
            '-fno-stack-protector','-fno-pie','-mno-sse','-mno-mmx','-nostdlib','-static','-fuse-ld=lld',
            '-Wl,-e,_start,--image-base=0x10000000','-Wall','-Wextra','-Werror',
            *(['-DMNM_PALETTE_INDEX_TEST'] if a.palette_index else []),
            ROOT/'tests/world-packet-equal-test.c','-o',binary])
        if a.muvm:
            launcher = out/'guest.sh'
            launcher.write_text(f'cd {shlex.quote(str(out))} || exit 90\n'
                f'FEXInterpreter {shlex.quote(str(binary))} > i386.log 2>&1\n'
                'code=$?\nprintf "%s\\n" "$code" > i386.exit\nexit "$code"\n')
            run('muvm',['muvm','--','/bin/bash',launcher])
            if (out/'i386.exit').read_text().strip() != '0':
                raise ValueError('Failed actual i386 execution')
            proof = (out/'i386.log').read_bytes()
        else:
            proof = run('i386',[binary],out)
        lines = proof.decode().splitlines()
        if len(lines) != (20 if a.palette_index else 10) or lines[0] != 'matched 2258 terrain packet decisions':
            raise ValueError('Incomplete decision proof')
        result['reused_sources'] = int(lines[1].split()[1])
        samples = dict(scalar=[],wide=[])
        for index,line in enumerate(lines[2:10]):
            arm, value, unit = line.split()
            if arm != ('wide' if index&1 else 'scalar') or unit != 'us' or int(value) == 0:
                raise ValueError('Invalid benchmark block')
            samples[arm].append(int(value) / 48 / 1000)
        if a.palette_index:
            counts = {}
            for name, line in zip(('previous','indexed'), lines[10:12], strict=True):
                arm, category, answer = line.split()
                if (arm, category) != (name, 'candidates'):
                    raise ValueError('Missing palette index proof')
                counts[name] = int(answer)
            result['palette_index_candidates'] = counts
            if not 0 < counts['indexed'] < counts['previous']:
                raise ValueError('Palette index did not prune candidates')
            sampled = dict(previous=[], indexed=[])
            for i, line in enumerate(lines[12:]):
                arm, value, unit = line.split()
                if arm != ('indexed' if i&1 else 'previous') or unit != 'us' or int(value) <= 0:
                    raise ValueError('Invalid palette index benchmark block')
                sampled[arm].append(int(value)/48/1000)
            result['palette_index_replay_ms'] = sampled
            result['palette_index_collision_guarded'] = True
        result.update(success=True, per_replay_ms=samples, guarded_lengths=258)
    except (ValueError,OSError,subprocess.SubprocessError) as error:
        result['error'] = str(error)
    finally:
        result['sources_stable'] = all(sha((ROOT/name).read_bytes())==digest for name,digest in result['sources'].items())
        result['success'] &= result['sources_stable']
        for path in sorted(out.iterdir()):
            if not path.is_file() or path.name in ('packets.bin','world-source.bin'):
                continue
            raw = path.read_bytes()
            name = report.with_name(report.stem+'-'+path.name+'.bin')
            result['artifacts'][path.name] = dict(record=name.relative_to(ROOT).as_posix(),bytes=len(raw),
                                                sha256=write_report(ROOT,name,raw))
        write_report(ROOT,report,(json.dumps(result,indent=2)+'\n').encode())
        print(json.dumps(dict(success=result['success'], error=result.get('error'),
                              per_replay_ms=result.get('per_replay_ms')),indent=2))
    return 0 if result['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
