#!/usr/bin/env python3
"""Run portable planner controls and compare bounded original winner and sort cases."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import platform
import re
import shlex
import subprocess

from coverage_evidence import write_report
from original_x86 import PE32

ROOT = Path(__file__).resolve().parents[1]
PIN = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
RANGES = {
    0x4269b0: 0x426b6a, 0x426dc0: 0x426f6e, 0x427f40: 0x4280ee,
    0x4343b0: 0x4344f3, 0x435ac0: 0x43679b, 0x436900: 0x4369c5,
    0x437680: 0x4378b6, 0x43b3f0: 0x43b4b7, 0x43c390: 0x43c3b3,
    0x4420d0: 0x442293,
    0x434500: 0x435a8a, 0x435a90: 0x435ab3,
    0x4369d0: 0x43764f, 0x437650: 0x437673,
    0x43b4c0: 0x43c383, 0x43c3c0: 0x43c5f6,
    0x4422a0: 0x44265c, 0x442660: 0x442679,
    0x442680: 0x4426d0, 0x4426d0: 0x442e8d,
    0x439e80: 0x439ff9, 0x43a000: 0x43b260, 0x427b30: 0x427ce2,
    0x43b260: 0x43b283, 0x43b290: 0x43b3dd,
    0x43c610: 0x43c7f1, 0x43c800: 0x43d401, 0x428350: 0x4284d7,
    0x43d410: 0x43d433, 0x43d440: 0x43ddb9,
    0x422fc0: 0x4230e4, 0x4408e0: 0x440960, 0x440960: 0x441543,
    0x4415e0: 0x4415f8, 0x441600: 0x44176a, 0x441770: 0x442032,
    0x442040: 0x442081, 0x564d60: 0x564e8f, 0x421f70: 0x422922,
    0x4289e0: 0x428b3d,
}
ORIGINAL_EXECUTED = (0x4269b0, 0x426dc0, 0x427b30, 0x427f40, 0x428350,
                     0x435a90, 0x437650, 0x43b260, 0x43c390, 0x43d410, 0x442660)
INTERACTION_EXECUTED = (0x4408e0, 0x4415e0, 0x441600, 0x441770, 0x442040, 0x564d60)
REFERENCE = 'tests/owner-campaign-tasks-original-test.c'
SOURCES = (
    *('reconstruction/creature-ai/' + name for name in (
        'CMakeLists.txt', 'owner_campaign_tasks.cpp', 'owner_campaign_tasks.hpp',
        'owner_campaign_candidates.cpp', 'owner_campaign_candidates.hpp',
        'owner_campaign_defence.hpp',
        'owner_campaign_interaction.cpp', 'owner_campaign_interaction.hpp',
        'owner_campaign_general_queue.cpp', 'owner_campaign_general_queue.hpp',
        'owner_campaign_numeric.hpp', 'owner_campaign_summon.cpp', 'owner_campaign_summon.hpp',
        'owner_campaign_summon_score.hpp',
        'owner_planner.cpp', 'owner_planner.hpp', 'owner_planner_features.hpp',
        'regional_navigation.cpp', 'regional_navigation.hpp', 'actor_route_request.hpp',
        'actor_routing.hpp', 'action_callbacks.hpp', 'death_behavior.hpp', 'execution.hpp',
        'full_motion_action.hpp', 'full_segment_setup.hpp', 'maintenance.hpp',
        'movement_behavior.hpp', 'segment_completion.hpp')),
    *('reconstruction/pathfinding/' + name for name in (
        'route_search.cpp', 'route_search.hpp', 'route_neighbors.cpp', 'route_neighbors.hpp',
        'route_creature_acceptance.hpp', 'route_request.hpp')),
    *('reconstruction/combat/' + name for name in (
        'ai.cpp', 'ai.hpp', 'autonomy.cpp', 'autonomy.hpp', 'control.cpp',
        'control.hpp', 'melee.cpp', 'melee.hpp')),
    'tests/owner-campaign-tasks-test.cpp', 'tests/owner-campaign-candidates-test.cpp',
    'tests/owner-campaign-defence-test.cpp',
    'tests/owner-campaign-interaction-test.cpp',
    REFERENCE, 'tests/rts-controls-freestanding32.h',
    'tools/test-owner-campaign-tasks.py', 'tools/original_x86.py',
)


def fingerprints():
    return {name: sha256((ROOT/name).read_bytes()).hexdigest() for name in SOURCES}


def reference_include(image):
    rows = [(start, RANGES[start]) for start in (*ORIGINAL_EXECUTED, *INTERACTION_EXECUTED)]
    rows.append((0x59c02f, 0x59c1fd))
    return (
        'static const struct { uintptr_t address; unsigned size; const unsigned char *bytes; } bodies[] = {\n'
        + ''.join(f'{{{start:#x}, {end-start}, (const unsigned char[]){{'
                  + ','.join(map(str, image.read(start, end-start))) + '}},\n' for start, end in rows)
        + '};\n'
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', type=Path, default=ROOT)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or args.report.exists():
        parser.error('Require fresh output under working/ and a new report')
    out.mkdir(parents=True)
    source_hashes = fingerprints()
    original_root = args.original_root.resolve()
    original_path = original_root/'original/Arcane_Nocd/Chaos.exe'
    manifest = original_root/'tools/original-manifest.sh'
    report = dict(schema=1, success=False, original_sha256=PIN,
                  sources=source_hashes, commands=[], logs={})

    def run(label, args):
        command = list(map(str, args))
        report['commands'].append(command)
        result = subprocess.run(command, capture_output=True, text=True, cwd=ROOT, timeout=90)
        report['logs'][label] = result.stdout + result.stderr
        result.check_returncode()
        return result.stdout

    try:
        run('original-before', [manifest, 'verify'])
        image = PE32(original_path.read_bytes())
        if image.sha256 != PIN:
            raise ValueError('Unsupported original build')
        report['original_methods'] = {
            hex(start): dict(end=end, sha256=sha256(image.read(start, end-start)).hexdigest())
            for start, end in RANGES.items()
        }
        report['original_entry_anchors'] = {hex(address): image.read(address, 16).hex()
                                            for address in RANGES}
        build = out/'native'
        run('configure', ['cmake', '-S', ROOT/'reconstruction/creature-ai', '-B', build,
                          '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_BUILD_TYPE=Release'])
        run('build', ['cmake', '--build', build, '-j', '2', '--target',
                      'owner-campaign-tasks-test', 'owner-campaign-candidates-test',
                      'owner-campaign-defence-test', 'owner-campaign-interaction-test'])
        native = build/'owner-campaign-tasks-test'
        continuation = build/'owner-campaign-candidates-test'
        defence = build/'owner-campaign-defence-test'
        interaction = build/'owner-campaign-interaction-test'
        native_text = run('native', [native])
        continuation_text = run('continuation', [continuation])
        defence_text = run('defence', [defence])
        interaction_text = run('interaction', [interaction])
        (out/'campaign-task-original.inc').write_text(reference_include(image))
        reference = out/'original'
        run('build-reference', ['clang', '--target=i386-linux-gnu', '-std=c17', '-O2',
            '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-ffreestanding',
            '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static',
            '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000',
            '-I', out, ROOT/REFERENCE, '-o', reference])
        if platform.machine() in ('arm64', 'aarch64'):
            guest, stdout = out/'guest.sh', out/'guest.stdout'
            guest.write_text(shlex.join(['FEXInterpreter', str(reference)])
                             + ' > ' + shlex.quote(str(stdout)) + ' 2>&1\n')
            try:
                run('muvm', ['muvm', '--', '/bin/sh', guest])
            finally:
                if stdout.is_file():
                    report['logs']['original'] = stdout.read_text()
            original_text = stdout.read_text()
        else:
            original_text = run('original', [reference])

        def number(output, label, suffix=''):
            match = re.search(r'^' + re.escape(label) + r' (\d+)' + re.escape(suffix) + '$',
                              output, re.M)
            if not match:
                raise ValueError(label + ' missing from test output')
            return int(match[1])

        native_signature = number(native_text, 'cell ordering signature')
        original_signature = number(original_text, 'cell ordering signature')
        originals = number(original_text, 'original winner and lifetime cases')
        original_interactions = number(original_text, 'original interaction methods')
        if (native_signature != original_signature or originals != len(ORIGINAL_EXECUTED)
                or original_interactions != len(INTERACTION_EXECUTED)):
            raise ValueError('Original task control differs')
        report.update(native_checks=number(native_text, 'owner campaign tasks:', ' checks'),
                      continuation_checks=number(continuation_text,
                                                 'portable campaign continuation:', ' checks'),
                      defence_checks=number(defence_text, 'portable campaign defence:', ' checks'),
                      interaction_checks=number(interaction_text, 'portable campaign interaction:', ' checks'),
                      cell_order_cases=512, cell_order_signature=native_signature,
                      original_winner_lifetime_cases=originals,
                      original_interaction_methods=original_interactions,
                      original_executed=[hex(address) for address in ORIGINAL_EXECUTED],
                      original_interaction_executed=[hex(address) for address in INTERACTION_EXECUTED],
                      binaries={path.name: sha256(path.read_bytes()).hexdigest()
                                for path in (native, continuation, defence, interaction, reference)})
        report['success'] = True
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            after = run('original-after', [manifest, 'verify'])
            report['original_unchanged'] = (sha256(original_path.read_bytes()).hexdigest() == PIN
                                            and after == report['logs'].get('original-before'))
            report['sources_stable'] = fingerprints() == source_hashes
            report['success'] &= report['original_unchanged'] and report['sources_stable']
        finally:
            digest = write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
            print(digest)
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
