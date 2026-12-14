#!/usr/bin/env python3
"""Compare original consumer callbacks (0x5002a0 / kind 8 vtable+0xc), trails
(0x4e0f50 / 0x4df9a0), per-row clip/water-sink state (0x57dc60 / 0x500d05),
queue retirement (0x4fd5af), active marker clear (0x52ab80), deferred camera
rotation (0x4fd604..0x4fd774) and ambient water audio (0x4ff1d0) against
native-owned state (SM12)."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import zlib

from coverage_claims import behavior_contract, required_sources
from coverage_evidence import read_bytes, write_report

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
BEHAVIOR = 'NR.scene-consumer'

WORLD, SCENE, MAP, POOL = 0x6cbb78, 0x689930, 0x6c5490, 0x6def58
ACTOR, QUEUE = 0x720000, 0x750000
PARTICLE_RNG = 0x6574c8
ACTION_RNG = 0x6e1ac8
ROT_HELPER = 0x689b80
WATER_VOL = 0x6e8188
WATER_CHAN = 0x79b000
ATTEMPTS = 0x6e8db0

PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
KIND8_CALLBACKS, CLIP_WATER_SINK, TRAILS_CLIP_RNG, RETIRE_MARKERS, DEFERRED_ROTATION, WATER_AUDIO = range(6)
CASES = range(6)
TURNS = {
    KIND8_CALLBACKS: 2,
    CLIP_WATER_SINK: 2,
    TRAILS_CLIP_RNG: 2,
    RETIRE_MARKERS: 2,
    DEFERRED_ROTATION: 2,
    WATER_AUDIO: 3,
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def unpack(record):
    raw = zlib.decompress(base64.b64decode(record['zlib_base64'], validate=True))
    require(sha(raw) == record['sha256'], 'trace digest')
    return raw


def get(state, address, size=4):
    return sum(state.get(address + i, 0) << (8 * i) for i in range(size))


def gets32(state, address):
    v = get(state, address, 4)
    return v - 0x100000000 if v >= 0x80000000 else v


def s32(v):
    return v - 0x100000000 if v >= 0x80000000 else v


def slice_bytes(state, start, length):
    return bytes(state.get(start + i, 0) for i in range(length))


def project_consumer_rendering_only(state):
    """Project ONLY the explicitly accounted rendering-only/telemetry regions:
      - Draw queue rows & cursor/count/attempts/diagnostic counters (0x6e8db0..0x6e8dbb)
      - Trail scratch buffers (0x6d7796..0x6db79a and 0x6e2648..0x6e2660)
      - Particle R250 RNG (0x6574c8..0x6578b8) when drawn by visual-only kind-8 / trails
      - Water counter (scene+0x1f5) owned natively in SM10
    Every remaining byte — INCLUDING action RNG (0x6e1ac8..0x6e1eb8), actor+0x6e4,
    actor+0x60c, scene+0x31/+0x23d/+0x35/+0x99/+0x221/+0x225, 0x6e9850, 0x5fed78,
    0x689b80, 0x6e8188, waterChan, clip globals (restored to viewport!), and trail
    source list 0x6cd792 — is compared UNPROJECTED byte-for-byte!"""
    out = state.copy()
    for p in (*range(QUEUE, QUEUE + 24 * 36),
              *range(SCENE + 0x22d, SCENE + 0x235),
              *range(SCENE + 0x1f5, SCENE + 0x1f9),
              *range(ATTEMPTS, ATTEMPTS + 12),
              *range(0x6d7796, 0x6db79a),
              *range(0x6e2648, 0x6e2660),
              *range(PARTICLE_RNG, PARTICLE_RNG + 8 + 250 * 4)):
        out.pop(p, None)
    for i, b in enumerate(struct.pack('<I', QUEUE)):
        if b:
            out[SCENE + 0x22d + i] = b
    return out


def sequence(arm, case, turn):
    yield 1, WORLD, arm
    if arm == GUARDED:
        yield 14, SCENE, 0
    yield 21, SCENE, None
    if arm == GUARDED:
        yield 16, SCENE, case
    yield 7, WORLD, arm


def parse_witness(words):
    return dict(
        rowsExamined=words[0],
        kind8Callbacks=words[1],
        kind8RngDraws=words[2],
        needsRng=s32(words[3]),
        bankAddr=words[4],
        adjustedY=s32(words[5]),
        appliedClipLeft=s32(words[6]),
        appliedClipTop=s32(words[7]),
        appliedClipRight=s32(words[8]),
        appliedClipBottom=s32(words[9]),
        restoredClipBottom=s32(words[10]),
        clipNarrowedCount=words[11],
        clipRestoredCount=words[12],
        waterSinkAdjustedCount=words[13],
        trailVisible=s32(words[14]),
        trailSegmentsClipped=words[15],
        trailSegmentsAccepted=words[16],
        retiredRows=words[17],
        markersCleared=words[18],
        rotationApplied=s32(words[19]),
        newView=words[20],
        actorsRefreshed=words[21],
        hasWaterVolume=s32(words[22]),
        waterVolumeDb=s32(words[23]),
    )


def decode(raw):
    require(raw[:4] == b'SM12', 'wrong trace')
    pos = 4
    events = {}
    witnesses = {}
    for arm in range(4):
        for case in CASES:
            state = {}
            for turn in range(TURNS[case]):
                for phase, receiver, ordinal in sequence(arm, case, turn):
                    require(pos + 20 <= len(raw), 'short trace')
                    header = struct.unpack_from('<5I', raw, pos)
                    require(header[0] == case and header[1] == turn and
                            header[2] == phase and header[3] == receiver and
                            (ordinal is None or header[4] == ordinal),
                            f'event order got {header} expected {(case, turn, phase, receiver, ordinal)}')
                    start = pos
                    pos += 20
                    if phase == 16:
                        require(pos + 24 * 4 <= len(raw), 'short trace')
                        words = struct.unpack_from('<24I', raw, pos)
                        pos += 24 * 4
                        witnesses[case, turn] = (parse_witness(words), header[4], start, pos)
                        continue
                    last = 0x5d8000 - 1
                    while True:
                        require(pos + 4 <= len(raw), 'short trace')
                        word, = struct.unpack_from('<I', raw, pos)
                        pos += 4
                        if not word:
                            break
                        addr, value = word & 0xffffff, word >> 24
                        require(last < addr < 0x800000 and state.get(addr, 0) != value, 'invalid delta')
                        if value:
                            state[addr] = value
                        else:
                            del state[addr]
                        last = addr
                    key = (arm, case, turn, phase)
                    require(key not in events, 'duplicate event')
                    events[key] = (state.copy(), header[4], start, pos)
    require(pos == len(raw), 'trailing data')
    return events, witnesses


def compare(raw):
    events, witnesses = decode(raw)
    boundaries = pristine_matches = guard_refusals = 0
    kind8_checks = clip_sink_checks = trail_checks = 0
    retire_marker_checks = rotation_checks = water_audio_checks = 0
    omitted_divergences = action_rng_invariant_checks = 0

    for case in CASES:
        for turn in range(TURNS[case]):
            def st(arm, phase):
                return events[arm, case, turn, phase][0]

            def ordv(arm, phase):
                return events[arm, case, turn, phase][1]

            # 1. Pristine == original byte-for-byte at every boundary.
            for phase in (1, 21, 7):
                require(st(PRISTINE, phase) == st(ORIGINAL, phase),
                        f'pristine mismatch case {case} turn {turn} phase {phase}')
                if phase == 21:
                    require(ordv(PRISTINE, phase) == ordv(ORIGINAL, phase),
                            f'pristine ordinal mismatch case {case} turn {turn}')
                pristine_matches += 1

            # 2. Guarded == original at every boundary after projecting ONLY
            #    rendering-only/telemetry regions.
            for phase in (1, 21, 7):
                orig_p = project_consumer_rendering_only(st(ORIGINAL, phase))
                guard_p = project_consumer_rendering_only(st(GUARDED, phase))
                require(orig_p == guard_p,
                        f'guarded mismatch case {case} turn {turn} phase {phase}')
                boundaries += 1

            # Action RNG (0x6e1ac8..0x6e1eb8) must NEVER change across any arm/case!
            require(slice_bytes(st(ORIGINAL, 1), ACTION_RNG, 1008) ==
                    slice_bytes(st(ORIGINAL, 7), ACTION_RNG, 1008) ==
                    slice_bytes(st(GUARDED, 7), ACTION_RNG, 1008),
                    f'action RNG mutated case {case} turn {turn}')
            action_rng_invariant_checks += 1

            # Guard refusal phase 14 must be strictly side-effect free.
            require(st(GUARDED, 14) == st(GUARDED, 1),
                    f'guard refusal mutated state case {case} turn {turn}')
            guard_refusals += 4

            wit = witnesses[case, turn][0]
            o1, o21 = st(ORIGINAL, 1), st(ORIGINAL, 21)
            g21, m21 = st(GUARDED, 21), st(OMITTED, 21)

            if case == KIND8_CALLBACKS:
                # Particle RNG advances ONLY on turn 0 (sighted 0x5c74e4 -> 0x5492b0), NOT turn 1!
                rng_before = slice_bytes(o1, PARTICLE_RNG, 1008)
                rng_after = slice_bytes(o21, PARTICLE_RNG, 1008)
                if turn == 0:
                    require(rng_before != rng_after and wit['needsRng'] == 1 and
                            wit['kind8RngDraws'] == 1 and wit['bankAddr'] == 0x6f2150 and
                            ordv(ORIGINAL, 21) == 2,
                            'KIND8 turn 0 expected sighted 0x5492b0 RNG draw')
                else:
                    require(rng_before == rng_after and wit['needsRng'] == 0 and
                            wit['kind8RngDraws'] == 0 and ordv(ORIGINAL, 21) == 1,
                            'KIND8 turn 1 expected unsighted 0x5492b0 skip')
                # Guarded never runs 0x5002a0 so particle RNG stays untouched.
                require(slice_bytes(st(GUARDED, 1), PARTICLE_RNG, 1008) ==
                        slice_bytes(g21, PARTICLE_RNG, 1008),
                        'KIND8 guarded unexpectedly touched particle RNG')
                kind8_checks += 1

            elif case == CLIP_WATER_SINK:
                orig_packed = ordv(ORIGINAL, 21)
                guard_packed = ordv(GUARDED, 21)
                require(orig_packed == guard_packed,
                        f'CLIP_WATER_SINK packed mismatch turn {turn}: {hex(orig_packed)} vs {hex(guard_packed)}')
                if turn == 0:
                    require(wit['adjustedY'] == 100 and wit['appliedClipBottom'] == 125 and
                            wit['restoredClipBottom'] == 380 and wit['clipNarrowedCount'] == 2 and
                            wit['clipRestoredCount'] == 1,
                            'CLIP_WATER_SINK turn 0 bottom split-clip mismatch')
                else:
                    require(wit['adjustedY'] == 228 and wit['appliedClipBottom'] == 230 and
                            wit['restoredClipBottom'] == 380 and wit['waterSinkAdjustedCount'] == 1 and
                            wit['clipRestoredCount'] == 1,
                            'CLIP_WATER_SINK turn 1 water sink mismatch')
                # Viewport clip bottom (0x656618) MUST be restored to 380 in both original & guarded!
                require(gets32(o21, 0x656618) == 380 and gets32(g21, 0x656618) == 380,
                        'CLIP_WATER_SINK viewport clip not restored')
                clip_sink_checks += 1

            elif case == TRAILS_CLIP_RNG:
                require(ordv(ORIGINAL, 21) == ordv(GUARDED, 21) == (0 if turn == 0 else 1),
                        f'TRAILS clip visibility mismatch turn {turn}')
                require(wit['trailVisible'] == (0 if turn == 0 else 1),
                        f'TRAILS witness visibility mismatch turn {turn}')
                # Trail source list 0x6cd792 must remain unchanged!
                require(slice_bytes(o1, 0x6cd792, 0x28) == slice_bytes(o21, 0x6cd792, 0x28) and
                        get(o21, 0x6cd792 + 0xa000) == 1,
                        'TRAILS mutated source list 0x6cd792')
                trail_checks += 1

            elif case == RETIRE_MARKERS:
                if turn == 0:
                    require(get(o21, SCENE + 0x231) == 0 and get(g21, SCENE + 0x231) == 0 and
                            get(o21, SCENE + 0x22d) == QUEUE and get(g21, SCENE + 0x22d) == QUEUE and
                            get(g21, SCENE + 0x235) == 24 and
                            wit['retiredRows'] == 3 and wit['markersCleared'] == 1,
                            'RETIRE_MARKERS turn 0 queue retire mismatch')
                    require(get(o21, ACTOR + 0x6e4) == 0 and get(g21, ACTOR + 0x6e4) == 0 and
                            get(o21, ACTOR + 0xe4b + 0x6e4) == 9 and get(g21, ACTOR + 0xe4b + 0x6e4) == 9,
                            'RETIRE_MARKERS turn 0 active/inactive marker mismatch')
                    require(get(m21, ACTOR + 0x6e4) == 5,
                            'RETIRE_MARKERS omitted control failed to diverge')
                    omitted_divergences += 1
                else:
                    require(get(o21, ATTEMPTS) == 0 and get(o21, ATTEMPTS + 4) == 0 and
                            get(o21, ATTEMPTS + 8) == 0,
                            'RETIRE_MARKERS turn 1 diagnostic counters not cleared')
                retire_marker_checks += 1

            elif case == DEFERRED_ROTATION:
                exp_view = 2 if turn == 0 else 1
                exp_facing = 1 if turn == 0 else 3
                exp_rot = 1 if turn == 0 else 2
                require(get(o21, SCENE + 0x31) == exp_view and get(g21, SCENE + 0x31) == exp_view and
                        get(o21, SCENE + 0x23d) == exp_view and get(g21, SCENE + 0x23d) == exp_view and
                        get(g21, SCENE + 0x35) == 0 and get(g21, SCENE + 0x99) == 3 and
                        get(g21, 0x6e9850) == exp_view and get(g21, 0x5fed78) == exp_view and
                        get(o21, ACTOR + 0x60c) == exp_facing and get(g21, ACTOR + 0x60c) == exp_facing and
                        get(g21, ACTOR + 0xe4b + 0x60c) == 7 and
                        get(g21, ROT_HELPER + 0x8d) == 0 and get(g21, ROT_HELPER + 0xc5) == exp_view and
                        wit['rotationApplied'] == exp_rot and wit['newView'] == exp_view and
                        wit['actorsRefreshed'] == 1,
                        f'DEFERRED_ROTATION mismatch turn {turn}')
                if turn == 0:
                    require(get(g21, SCENE + 0x221) == 0 and get(g21, SCENE + 0x225) == 1,
                            'DEFERRED_ROTATION turn 0 CW priority flag mismatch')
                else:
                    require(get(g21, SCENE + 0x221) == 0 and get(g21, SCENE + 0x225) == 0,
                            'DEFERRED_ROTATION turn 1 CCW clear mismatch')
                require(get(m21, SCENE + 0x31) == 1 and get(m21, ACTOR + 0x60c) == 0,
                        f'DEFERRED_ROTATION omitted control failed to diverge turn {turn}')
                rotation_checks += 1
                omitted_divergences += 1

            elif case == WATER_AUDIO:
                exp_db = (-2834, -1200, -1666)[turn]
                require(gets32(o21, WATER_VOL) == exp_db and gets32(g21, WATER_VOL) == exp_db and
                        gets32(g21, WATER_CHAN + 0x10) == exp_db and
                        gets32(g21, WATER_CHAN + 0x14) == exp_db and
                        wit['hasWaterVolume'] == 1 and wit['waterVolumeDb'] == exp_db,
                        f'WATER_AUDIO mismatch turn {turn}: {gets32(o21, WATER_VOL)} vs {exp_db}')
                require(gets32(m21, WATER_VOL) == 0,
                        f'WATER_AUDIO omitted control failed to diverge turn {turn}')
                water_audio_checks += 1
                omitted_divergences += 1

    return dict(
        cases=len(CASES),
        turns=sum(TURNS.values()),
        guarded_boundaries=boundaries,
        pristine_matches=pristine_matches,
        action_rng_invariant_checks=action_rng_invariant_checks,
        kind8_checks=kind8_checks,
        clip_sink_checks=clip_sink_checks,
        trail_checks=trail_checks,
        retire_marker_checks=retire_marker_checks,
        rotation_checks=rotation_checks,
        water_audio_checks=water_audio_checks,
        omitted_divergences=omitted_divergences,
        guard_refusals=guard_refusals,
    )


def mutate_header(buf, start, field, value):
    out = bytearray(buf)
    struct.pack_into('<I', out, start + field * 4, value)
    return bytes(out)


def mutate_witness_word(buf, start, word_idx, value):
    out = bytearray(buf)
    struct.pack_into('<I', out, start + 20 + word_idx * 4, value & 0xffffffff)
    return bytes(out)


def mutate_event_insert_delta(buf, end, addr, value):
    out = bytearray(buf)
    pos = end - 4
    require(struct.unpack_from('<I', out, pos)[0] == 0, 'missing terminator')
    word = struct.pack('<I', addr | (value << 24))
    out[pos:pos] = word
    return bytes(out)


def negative_controls(raw):
    events, witnesses = decode(raw)
    w_k8 = witnesses[KIND8_CALLBACKS, 0][2]
    w_clip = witnesses[CLIP_WATER_SINK, 0][2]
    w_sink = witnesses[CLIP_WATER_SINK, 1][2]
    w_trail = witnesses[TRAILS_CLIP_RNG, 1][2]
    w_ret = witnesses[RETIRE_MARKERS, 0][2]
    w_rot = witnesses[DEFERRED_ROTATION, 0][2]
    w_wat = witnesses[WATER_AUDIO, 2][2]
    e_g14 = events[GUARDED, KIND8_CALLBACKS, 0, 14]
    e_o7_rng = events[ORIGINAL, KIND8_CALLBACKS, 0, 7]
    e_g21_clip = events[GUARDED, CLIP_WATER_SINK, 0, 21]
    e_g21_rot = events[GUARDED, DEFERRED_ROTATION, 0, 21]
    e_m21_rot = events[OMITTED, DEFERRED_ROTATION, 0, 21]
    e_g21_wat = events[GUARDED, WATER_AUDIO, 1, 21]
    e_p21_k8 = events[PRISTINE, KIND8_CALLBACKS, 0, 21]

    mutants = [
        ('bad_magic', b'SM11' + raw[4:]),
        ('truncated_trace', raw[:-4]),
        ('witness_kind8_rng_drift', mutate_witness_word(raw, w_k8, 3, 0)),
        ('witness_clip_bottom_drift', mutate_witness_word(raw, w_clip, 9, 200)),
        ('witness_water_sink_y_drift', mutate_witness_word(raw, w_sink, 5, 200)),
        ('witness_trail_vis_drift', mutate_witness_word(raw, w_trail, 14, 0)),
        ('witness_retired_rows_drift', mutate_witness_word(raw, w_ret, 17, 0)),
        ('witness_rot_view_drift', mutate_witness_word(raw, w_rot, 20, 1)),
        ('witness_water_db_drift', mutate_witness_word(raw, w_wat, 23, -1200)),
        ('guard_refusal_side_effect', mutate_event_insert_delta(raw, e_g14[3], 0x700100, 1)),
        ('action_rng_mutated', mutate_event_insert_delta(raw, e_o7_rng[3], ACTION_RNG, 0x55)),
        ('clip_ordinal_drift', mutate_header(raw, e_g21_clip[2], 4, 0)),
        ('rotation_guarded_view_drift', mutate_event_insert_delta(raw, e_g21_rot[3], SCENE + 0x31, 1)),
        ('rotation_omitted_no_diverge', mutate_event_insert_delta(raw, e_m21_rot[3], SCENE + 0x31, 2)),
        ('water_vol_guarded_drift', mutate_event_insert_delta(raw, e_g21_wat[3], WATER_VOL, 0)),
        ('pristine_ordinal_mismatch', mutate_header(raw, e_p21_k8[2], 4, 9)),
    ]
    rejected = []
    for name, bad in mutants:
        try:
            compare(bad)
        except ValueError:
            rejected.append(name)
        else:
            raise AssertionError(f'negative control accepted: {name}')
    return rejected


def execute(image, report):
    exe = image.read_bytes()
    require(sha(exe) == BUILD, 'expected pinned working No-CD image')
    with tempfile.TemporaryDirectory(dir=ROOT / 'working') as temp:
        out = Path(temp)
        command = [
            'clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-ffunction-sections',
            '-Wl,--gc-sections', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
            '-mno-sse', '-mno-mmx', '-mstackrealign', '-ffreestanding', '-fno-builtin',
            '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static', '-fuse-ld=lld',
            '-Wl,-e,consumerStart,--image-base=0x10000000', 'tests/scene-consumer.c',
        ]
        report['compile'] = command
        subprocess.run([*command, '-o', out / 'guest'], cwd=ROOT, check=True, timeout=60)
        report['guest_sha256'] = sha((out / 'guest').read_bytes())
        (out / 'input').write_bytes(exe[:0x1d8000])
        script = out / 'run.sh'
        script.write_text('set -eu\nulimit -c 0\ncd ' + shlex.quote(str(out)) +
                          '\nFEXInterpreter "$PWD/guest" <input >trace\ntouch complete\n')
        subprocess.run(['muvm', '--', '/bin/sh', script], check=True, timeout=300)
        require((out / 'complete').is_file() and sha(image.read_bytes()) == BUILD,
                'guest incomplete or image changed')
        return (out / 'trace').read_bytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--image', type=Path)
    mode.add_argument('--replay', type=Path)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    if args.report:
        path = args.report.resolve()
        if args.replay or path.parent != ROOT / 'research/runtime' or path.suffix != '.json' or path.exists():
            parser.error('new reports require --image and a fresh research/runtime JSON reference')
    if args.replay:
        source = json.loads(read_bytes(args.replay.resolve(), root=ROOT))
        require(source['success'] and source['original_sha256'] == BUILD, 'wrong recording')
        trace = unpack(source['trace'])
        result = compare(trace)
        require(result == source['comparison'], 'recorded comparison changed')
        require(negative_controls(trace) == source['rejected'], 'control drift')
        print(json.dumps(result))
        return

    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    contract = behavior_contract(behavior, {b['id']: b for b in register['builds']})

    def sources():
        return {p: sha((ROOT / p).read_bytes()) for p in sorted(required_sources(behavior))}

    report = dict(
        success=False,
        original_sha256=BUILD,
        scope=behavior['scope'],
        limitations=behavior['remaining_gaps'],
        sources=sources(),
        claims=[dict(behavior=BEHAVIOR, contract_sha256=contract, scenarios={})],
    )
    (ROOT / 'working').mkdir(exist_ok=True)
    try:
        trace = execute(args.image, report)
        report['trace'] = dict(
            sha256=sha(trace),
            zlib_base64=base64.b64encode(zlib.compress(trace, 9)).decode(),
        )
        report['comparison'] = compare(trace)
        report['rejected'] = negative_controls(trace)
        report['sources_stable'] = report['sources'] == sources()
        require(report['sources_stable'], 'source drift')
        report['success'] = True
        print(json.dumps(report['comparison']))
    except Exception as error:
        report['failure'] = str(error)
        raise
    finally:
        if args.report:
            print(write_report(ROOT, path, (json.dumps(report, indent=2) + '\n').encode()))


if __name__ == '__main__':
    main()
