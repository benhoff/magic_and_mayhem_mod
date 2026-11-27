#!/usr/bin/env python3
"""Compare the terrain sprite copy paths on the captured frame-size mix."""
import argparse
import hashlib
import importlib.util
import io
import json
import shlex
import statistics
import struct
import subprocess
from pathlib import Path
from types import SimpleNamespace

from coverage_evidence import Reader, write_report
from resident_capture import records
from world_queue_probe import decode

ROOT = Path(__file__).resolve().parents[1]
CAPTURE = 'research/runtime/terrain-palette-latest-replay-20261126.json'
SOURCES = (
    'tools/test-world-terrain-sprite-copy.py', 'tools/resident_capture.py',
    'tools/world_queue_probe.py', 'tools/inspect-canvas-producers.py',
    'runtime/scene/world_source_copy.h', 'runtime/scene/world_packet_equal.h',
    'runtime/scene/world_terrain_sprite_copy.h', 'tests/rts-controls-freestanding32.h',
    'tests/world-terrain-sprite-copy-test.c',
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


class InMemoryArchive:
    def __init__(self, data):
        self.data = data

    def stat(self):
        return SimpleNamespace(st_size=len(self.data))

    def open(self, mode):
        return io.BytesIO(self.data)


def materialize(main, dest):
    with Reader(main) as reader:
        capture = reader.json(CAPTURE)
        if not all(capture[key] for key in ('success', 'sources_stable', 'original_unchanged')):
            raise ValueError('Incomplete retained terrain capture')
        refs = {Path(path).name: item['record'] for path, item in capture['artifacts'].items()}
        trace = decode(reader.read_bytes(refs['world-queue-probe.bin']))
        if trace.mode != 2 or trace.generation != 1:
            raise ValueError('Expected the first World of the saved route')
        archive = InMemoryArchive(reader.read_bytes(refs['world-source.bin']))
        stream = records(archive)
        try:
            source = next(body for generation, chunk, body, _ in stream if (generation, chunk) == (1, 0))
        finally:
            stream.close()
        inputs = {path: reader.digest(path) for path in
                  (CAPTURE, refs['world-queue-probe.bin'], refs['world-source.bin'])}
    spec = importlib.util.spec_from_file_location('producers', ROOT/'tools/inspect-canvas-producers.py')
    inspector = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(inspector)
    _, rows = inspector.decode(source, complete=False)
    draws = {row[1]: (row, body) for row, body in rows if row[2] == 9}

    identities, frames, order = {}, [], []
    for tag, caller, source_id, x, y, shade, ordinal, ax, sequence, *clip in trace.calls:
        if tag != 16:
            continue
        row, body = draws[sequence]
        if (not source_id or (row[15], row[17], row[21], row[22]) != (2, 1, ax, caller)
                or list(row[10:14]) != clip or (row[8], row[9], row[16]) != (x, y, shade)):
            raise ValueError('Terrain frame and observed draw differ')
        sprite = body[:row[19]]
        index = identities.setdefault(source_id, len(frames))
        if index == len(frames):
            frames.append(sprite)
        if frames[index] != sprite:
            raise ValueError('One source ID has different frame bytes')
        order.append(index)
    total = sum(len(frames[index]) for index in order)
    if (len(frames), len(order), total) != (341, 2258, 5043360):
        raise ValueError('The recorded terrain draw sequence differs')
    packed = b'MNMSCF01' + struct.pack('<I', len(frames))
    packed += b''.join(struct.pack('<I', len(sprite)) + sprite for sprite in frames)
    packed += struct.pack(f'<{len(order)}I', *order)
    dest.write_bytes(packed)
    return dict(references=inputs, frames=len(frames), draws=len(order),
                frame_bytes_per_replay=total, fixture_sha256=sha(packed))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--main-root', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--muvm', action='store_true')
    args = parser.parse_args()
    out, report = args.output.resolve(), args.report.resolve()
    if (out.exists() or report.exists() or not out.is_relative_to(ROOT/'working')
            or not report.is_relative_to(ROOT/'research/runtime')):
        parser.error('Choose fresh owned work and evidence paths')
    out.mkdir(parents=True)
    source_hashes = {name: sha((ROOT/name).read_bytes()) for name in SOURCES}
    result = dict(schema=1, success=False, sources=source_hashes, commands=[], artifacts={},
        scope='Actual i386 copy and guard-page parity. Reuse the recorded terrain identities and draw order in an owned scratch buffer. CPU time is for repeated in-memory copies.')

    def run(label, command):
        argv = list(map(str, command))
        proc = subprocess.run(argv, cwd=out, capture_output=True, timeout=120)
        (out/(label+'.log')).write_bytes(proc.stdout+proc.stderr)
        result['commands'].append(dict(label=label, argv=argv, status=proc.returncode))
        proc.check_returncode()
        return proc.stdout

    try:
        result['fixture'] = materialize(args.main_root.resolve(), out/'frames.bin')
        binary = out/'copy-i386'
        run('build', ['clang', '--target=i386-linux-gnu', '-O2', '-ffreestanding', '-fno-builtin',
                      '-fno-stack-protector', '-fno-pie', '-mno-sse', '-mno-mmx', '-nostdlib',
                      '-static', '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000',
                      '-Wall', '-Wextra', '-Werror', ROOT/'tests/world-terrain-sprite-copy-test.c',
                      '-o', binary])
        result['binary_sha256'] = sha(binary.read_bytes())
        if args.muvm:
            launcher = out/'guest.sh'
            launcher.write_text(f'cd {shlex.quote(str(out))} || exit 90\n'
                f'FEXInterpreter {shlex.quote(str(binary))} > i386.log 2>&1\n'
                'code=$?\nprintf "%s\\n" "$code" > i386.exit\nexit "$code"\n')
            run('muvm', ['muvm', '--', '/bin/bash', launcher])
            if (out/'i386.exit').read_text().strip() != '0':
                raise ValueError('Actual i386 execution failed')
            proof = (out/'i386.log').read_bytes()
        else:
            proof = run('i386', [binary])
        lines = proof.decode().splitlines()
        if len(lines) != 25 or lines[0] != 'verified 2258 terrain draws and every guarded length through 4095 bytes':
            raise ValueError('Incomplete terrain copy proof')
        samples = {'baseline': [], 'wide': []}
        for index, line in enumerate(lines[1:]):
            arm, elapsed, unit = line.split()
            expected = 'wide' if ((index//2) ^ index) & 1 else 'baseline'
            if arm != expected or unit != 'us' or int(elapsed) <= 0:
                raise ValueError('Invalid benchmark order or duration')
            samples[arm].append(int(elapsed) / 48 / 1000)
        result.update(success=True, guarded_lengths=4096, cpu_ms_per_replay=samples,
                      medians_ms={arm: statistics.median(values) for arm, values in samples.items()})
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        result['error'] = str(error)
    finally:
        result['sources_stable'] = all(sha((ROOT/name).read_bytes()) == digest for name,digest in source_hashes.items())
        result['success'] &= result['sources_stable']
        for path in sorted(out.iterdir()):
            if path.suffix in ('.log', '.sh', '.exit'):
                raw = path.read_bytes()
                target = report.with_name(report.stem+'-'+path.name+'.bin')
                result['artifacts'][path.name] = dict(record=target.relative_to(ROOT).as_posix(),
                                                     bytes=len(raw), sha256=write_report(ROOT, target, raw))
        write_report(ROOT, report, (json.dumps(result, indent=2)+'\n').encode())
    print(json.dumps({key:result.get(key) for key in ('success', 'error', 'medians_ms')}, indent=2))
    return 0 if result['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
