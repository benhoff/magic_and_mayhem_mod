#!/usr/bin/env python3
"""Verify retained queue, renderer and timing witnesses and publish a SQLite report."""
import argparse
from dataclasses import replace
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess

from coverage_evidence import read_bytes, write_report
from navigation_baseline import stages
from navigation_performance import decode as decode_navigation, distribution, markers
from resident_capture import records
from world_queue_probe import decode, timing_summary

ROOT = Path(__file__).resolve().parents[1]
SOURCE_FILES = (
    'apps/world-queue-replay/CMakeLists.txt', 'apps/world-queue-replay/main.cpp',
    'apps/world-queue-replay/pixels.cpp', 'reconstruction/rendering/world_consumer.hpp',
    'reconstruction/rendering/world_dispatch.hpp', 'reconstruction/rendering/world_mutable_consumer.hpp',
    'reconstruction/rendering/world_opaque.hpp', 'runtime/scene/canvas_producers.c',
    'runtime/scene/observer.c', 'runtime/scene/world_continuous.c', 'runtime/scene/world_queue_probe.h',
    'tools/analyze-world-queue-probe.py', 'tools/inspect-canvas-producers.py',
    'tools/navigation_baseline.py', 'tools/navigation_performance.py', 'tools/replay-world-queue.py',
    'tools/resident_capture.py', 'tools/world_queue_probe.py', 'runtime/scene/world_reply_wake.h',
    'protocols/include/mnm/world_reply_wake_v1.h', 'compat/legacy/world_continuous.cpp',
    'compat/legacy/world_continuous.hpp', 'apps/qt-shell/resident_world_session.cpp',
)


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def checked(report, suffix):
    matches = [value for key, value in report['artifacts'].items() if key.endswith('/' + suffix)]
    if len(matches) != 1:
        raise ValueError(f'Expected one retained {suffix}')
    item = matches[0]
    raw = read_bytes(ROOT/item['record'])
    if sha(raw) != item['sha256'] or len(raw) != item['bytes']:
        raise ValueError(f'Retained {suffix} differs from acquisition')
    return raw


def acquisition(path, mode):
    raw = read_bytes(path)
    report = json.loads(raw)
    if (not report['success'] or not report['sources_stable'] or not report['original_unchanged'] or
            report['requested_activation']['MNM_WORLD_QUEUE_PROBE'] != str(mode)):
        raise ValueError('Required acquisition failed')
    staged = json.loads(checked(report, 'manifest.json'))
    scene = checked(report, 'game/MnmScene.dll')
    build = json.loads(checked(report, 'scene-bridge-build.json'))
    if sha(scene) != staged['resident_scene_sha256'] or sha(scene) != build['sha256']:
        raise ValueError('Staged scene DLL does not match its build')
    bound_sources = ['runtime/scene/world_queue_probe.h', 'runtime/scene/canvas_producers.c',
                     'runtime/scene/world_continuous.c', 'runtime/scene/observer.c']
    if report['requested_activation'].get('MNM_WORLD_REPLY_WAKE') == '1':
        bound_sources.extend(('runtime/scene/world_reply_wake.h',
                              'protocols/include/mnm/world_reply_wake_v1.h'))
    for name in bound_sources:
        if build['sources'][name] != sha((ROOT/name).read_bytes()):
            raise ValueError('Native acquisition source changed: ' + name)
    return report, {'record': str(path.relative_to(ROOT)), 'sha256': sha(raw),
                    'scene_dll_sha256': sha(scene), 'host': report['host_binary']['sha256']}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('capture', 'walker', 'pixels', 'assets', 'working', 'report'):
        p.add_argument('--' + name, type=Path, required=True)
    p.add_argument('--timing', type=Path)
    a = p.parse_args()
    a.working = a.working.resolve()
    if (a.working.exists() or not a.working.is_relative_to(ROOT/'working') or a.report.exists() or
            not a.report.resolve().is_relative_to(ROOT/'research/runtime')):
        p.error('Require new owned working output and a new runtime report')
    a.working.mkdir()
    sources = {name: sha((ROOT/name).read_bytes()) for name in SOURCE_FILES}
    report = {'schema': 1, 'success': False, 'sources': sources,
              'scope': 'Same live inputs and original dispatch/clip/exit witness with recorded backend AX. '
                       'Native CPU and GPU independently render the joined source commands. Original output '
                       'pixels and complete simulation state are outside scope. Timing has no optimization candidate.'}
    def verify_manifest():
        checked = subprocess.run([ROOT/'tools/original-manifest.sh', 'verify'], cwd=ROOT,
                                 capture_output=True, check=True, timeout=60)
        return sha(checked.stdout)

    original_before = None
    try:
        original_before = verify_manifest()
        capture, report['capture'] = acquisition(a.capture.resolve(), 2)
        if a.timing:
            timing, report['timing'] = acquisition(a.timing.resolve(), 1)
            if (report['capture']['host'] != report['timing']['host'] or
                    {k: v['sha256'] for k, v in capture['seed'].items()} !=
                    {k: v['sha256'] for k, v in timing['seed'].items()}):
                raise ValueError('Host or saved-input identity changed')

        trace = decode(checked(capture, 'resident-world/world-queue-probe.bin'))
        archive = a.working/'world-source.bin'
        archive.write_bytes(checked(capture, 'world-source.bin'))
        spec = importlib.util.spec_from_file_location('replay_world_queue', ROOT/'tools/replay-world-queue.py')
        replay = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(replay)
        events = replay.bind_archive(trace, archive)
        report['queue_replay'] = replay.replay(trace, a.walker, events)
        generation, chunk, source, request = next(records(archive))
        if (generation, chunk) != (trace.generation, 0):
            raise ValueError('Pixel check requires the first World with self-contained startup source')
        source_file = a.working/'source.bin'
        request_file = a.working/'request.bin'
        source_file.write_bytes(source); request_file.write_bytes(request)
        pixel_command = ['xvfb-run', '-a', str(a.pixels.resolve()), str(source_file),
                         str(request_file), str(a.assets.resolve())]
        process = subprocess.run(pixel_command, timeout=90, capture_output=True, text=True,
                                 env=dict(os.environ, QT_QPA_PLATFORM='xcb',
                                          LIBGL_ALWAYS_SOFTWARE='1', LP_NUM_THREADS='1'))
        report['pixel_command'] = pixel_command
        report['pixel_exit'] = process.returncode
        report['pixel_stderr'] = process.stderr
        if process.returncode:
            raise ValueError('Native CPU/GPU plane comparison refused')
        report['pixels'] = json.loads(process.stdout)
        if not report['pixels']['success'] or report['pixels']['words_compared'] != 480000:
            raise ValueError('Expected a complete 800x600 plane')

        if a.timing:
            timer = decode(checked(timing, 'resident-world/world-queue-probe.bin'))
            nav = decode_navigation(checked(timing, 'navigation-performance.bin'))
            points = [i for i, row in enumerate(nav['rows']) if row[1] == 5]
            if timer.frequency != nav['frequency'] or len(points) != 2:
                raise ValueError('Queue and accepted update clocks are not comparable')
            rows = nav['rows'][points[0]:points[1]+1]
            def clock(row):
                return row[4] | row[5] << 32
            start, stop = clock(rows[0]), clock(rows[-1])
            window = tuple(turn for turn in timer.turns if start <= turn[8] < stop)
            if len(window) < 100:
                raise ValueError('Too few marked queue turns')
            report['queue_timing'] = timing_summary(replace(timer, turns=window))
            report['accepted_updates'] = markers(nav)
            splits = stages(nav, rows)
            splits['cpu_outside_pacer_ms'] = sum(
                value['mean_cpu_ms'] for name, value in splits['parts'].items() if name != 'pacer_call')
            if (splits != timing['queue_update_baseline'] or
                    json.dumps(report['accepted_updates'], sort_keys=True) !=
                    json.dumps(timing['measurement'], sort_keys=True)):
                raise ValueError('Retained accepted-update analysis differs')
            report['accepted_spans'] = splits
            accepted = [row for row in rows if row[1] == 3]
            wall = [(clock(right) - clock(left)) * 1000 / nav['frequency']
                    for left, right in zip(accepted, accepted[1:])
                    if left[21] & right[21] & 16 and (right[2] - left[2]) % 2**32 == 1
                    and (right[20] - left[20]) % 2**32 == 1]
            report['advancing_wall_ms'] = distribution(wall)
            report['advancing_over_50ms'] = sum(value > 50 for value in wall)
        report['binaries'] = {name: sha(path.read_bytes())
                              for name, path in (('walker', a.walker), ('pixels', a.pixels))}
        report['success'] = True
    except (KeyError, OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    if original_before:
        try:
            report['original_manifest_verified'] = original_before == verify_manifest()
        except (OSError, subprocess.SubprocessError) as error:
            report['original_manifest_error'] = str(error)
            report['original_manifest_verified'] = False
        report['success'] &= report['original_manifest_verified']
    report['sources_stable'] = all(sha((ROOT/name).read_bytes()) == digest for name, digest in sources.items())
    report['success'] &= report['sources_stable']
    write_report(ROOT, a.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps({k: v for k, v in report.items() if k not in ('sources', 'accepted_spans')}, indent=2))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
