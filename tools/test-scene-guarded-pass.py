#!/usr/bin/env python3
"""Compare the unified guarded state-only scene pass (SM13: composing SM03–SM12)
against original No-CD 40209ca7 across multi-tick advancing World (0x46afc0)
scenarios without original draw-queue submission."""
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
from coverage_register import load_register

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
BEHAVIOR = 'NR.scene-guarded-pass'

WORLD, SCENE, MAP, POOL = 0x6cbb78, 0x689930, 0x6c5490, 0x6def58
CELL, ACTOR, EFFECT, QUEUE = 0x710000, 0x720000, 0x730000, 0x750000
ART_POOL = 0x798000
OCC_MASK = 0x7f0000
OCC_MASK_BYTES = 0x38f1
PARTICLE_RNG = 0x6574c8
ACTION_RNG = 0x6e1ac8
ROT_HELPER = 0x689b80
WATER_VOL = 0x6e8188
ATTEMPTS = 0x6e8db0

GROUND_X, GROUND_Y, GROUND_Z = 0x6c5488, 0x6c5484, 0x6cbb64
PICKED_ACTOR, PICKED_ART, HOVER_KIND = 0x656600, 0x6dbea4, 0x6a5134
GROUND_SLOT, ACTOR_SLOT = 0x6c3750, 0x657d40

PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
ADVANCE_MOVE_PICK, SIGHT_EFFECT_BOX, OCCLUDE_ROTATE_WATER, ARTIFACT_RAISE_DEAD = range(4)
CASES = range(4)
TURNS = {
    ADVANCE_MOVE_PICK: 3,
    SIGHT_EFFECT_BOX: 2,
    OCCLUDE_ROTATE_WATER: 3,
    ARTIFACT_RAISE_DEAD: 2,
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


def project_guarded_rendering_only(state):
    """Project ONLY explicitly accounted SM09–SM12 rendering-only/telemetry regions:
      - Draw queue rows & cursor/count/submission counter (0x6e8db0)
      - Rendering-only queue-slot globals (0x6c3750, 0x657d40) & scene pick scratch
      - Rendering-only terrain occlusion mask/cache/forceVisible/dirty/complete/water counter
        and ONLY the 3 rendering-only cell bits (cell+10 & 0x0040, cell+8 & 0x0004/0x8000)
      - Actor visual history ring (+0x754..+0x777) & particle R250 jitter RNG
    Every gameplay byte — including ALL World state, occupancy bit 0, effect links,
    sight flags, movement/placement, actor+0x74, actor+0x60c, actor+0x6e4, ALL 6
    interaction globals, camera rotation state, water volume 0x6e8188, and action
    RNG 0x6e1ac8..0x6e1eb8 — is compared UNPROJECTED byte-for-byte!"""
    out = state.copy()
    for p in (*range(QUEUE, QUEUE + 48 * 36),
              *range(SCENE + 0x22d, SCENE + 0x235),
              *range(SCENE + 0x1e9, SCENE + 0x1f9),
              *range(SCENE + 0xb5, SCENE + 0xc1),
              *range(ATTEMPTS, ATTEMPTS + 4),
              *range(GROUND_SLOT, GROUND_SLOT + 4),
              *range(ACTOR_SLOT, ACTOR_SLOT + 4),
              *range(0x6a4fd8, 0x6a4fdc),
              *range(OCC_MASK, OCC_MASK + OCC_MASK_BYTES),
              *range(0x5e4558, 0x5e456c),
              *range(0x5e41b0, 0x5e41b4),
              *range(MAP + 0x66ca, MAP + 0x66d2),
              *range(0x6def60, 0x6def70),  # 0x52a710 transient pool iterator scratch
              *range(PARTICLE_RNG, PARTICLE_RNG + 8 + 250 * 4)):
        out.pop(p, None)
    for slot in range(2):
        a = ACTOR + slot * 0xe4b
        for p in range(a + 0x754, a + 0x778):
            out.pop(p, None)
    # Strip ONLY the 3 rendering-only occlusion bits from cells 0..31.
    for idx in range(32):
        c = CELL + idx * 12
        b8 = out.get(c + 8, 0) & ~0x04
        if b8:
            out[c + 8] = b8
        else:
            out.pop(c + 8, None)
        b9 = out.get(c + 9, 0) & ~0x80
        if b9:
            out[c + 9] = b9
        else:
            out.pop(c + 9, None)
        b10 = out.get(c + 10, 0) & ~0x40
        if b10:
            out[c + 10] = b10
        else:
            out.pop(c + 10, None)
    for i, b in enumerate(struct.pack('<I', QUEUE)):
        if b:
            out[SCENE + 0x22d + i] = b
    return out


def sequence(arm, case, turn):
    yield 1, WORLD, arm
    yield 2, POOL, 0
    yield 3, POOL, 0
    if arm == GUARDED:
        yield 14, SCENE, 0
        yield 16, SCENE, None
    yield 6, SCENE, None
    yield 7, WORLD, None


def parse_witness(words):
    return dict(
        cellsVisited=words[0],
        effectsUnlinked=words[1],
        occupancyRepaired=words[2],
        sightDiscoveries=words[3],
        actorsVisited=words[4],
        artifactsVisited=words[5],
        boxSelectedCount=words[6],
        lastSwept=words[7],
        lastCulled=words[8],
        nonWaterCount=words[9],
        occPacked=words[10],
        hoverKind=s32(words[11]),
        groundX=s32(words[12]),
        groundY=s32(words[13]),
        groundZ=s32(words[14]),
        pickedActor=words[15],
        pickedArtifact=words[16],
        historyHasTick=words[17],
        historyX0=words[18],
        barsCount=words[19],
        rotationApplied=s32(words[20]),
        newView=words[21],
        hasWaterVolume=s32(words[22]),
        waterVolumeDb=s32(words[23]),
    )


def decode(raw):
    require(raw[:4] == b'SM13', 'wrong trace')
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
    zero_queue_checks = placement_checks = cursor_checks = 0
    move_pick_checks = sight_effect_box_checks = occlude_rotate_water_checks = 0
    artifact_raise_checks = omitted_divergences = action_rng_invariant_checks = 0

    for case in CASES:
        for turn in range(TURNS[case]):
            def st(arm, phase):
                return events[arm, case, turn, phase][0]

            def ordv(arm, phase):
                return events[arm, case, turn, phase][1]

            # 1. Pristine == original byte-for-byte across all 5 common phases!
            for phase in (1, 2, 3, 6, 7):
                require(st(PRISTINE, phase) == st(ORIGINAL, phase),
                        f'pristine mismatch case {case} turn {turn} phase {phase}')
                if phase in (6, 7):
                    require(ordv(PRISTINE, phase) == ordv(ORIGINAL, phase),
                            f'pristine ordinal mismatch case {case} turn {turn} phase {phase}')
                pristine_matches += 1

            # 2. Guarded == original byte-for-byte after projecting ONLY
            #    explicitly accounted SM09–SM12 rendering-only regions!
            for phase in (1, 2, 3, 6, 7):
                orig_p = project_guarded_rendering_only(st(ORIGINAL, phase))
                guard_p = project_guarded_rendering_only(st(GUARDED, phase))
                if orig_p != guard_p:
                    diffs = sorted(set(orig_p) ^ set(guard_p) |
                                   {k for k in orig_p if k in guard_p and orig_p[k] != guard_p[k]})
                    sample = [(hex(k), orig_p.get(k, 0), guard_p.get(k, 0)) for k in diffs[:10]]
                    raise ValueError(
                        f'guarded mismatch case {case} turn {turn} phase {phase}: {sample}')
                boundaries += 1

            # 3. Real downstream placement (0x4f13f0) & cursor (0x4a3c70) match!
            o7_ord = ordv(ORIGINAL, 7)
            g7_ord = ordv(GUARDED, 7)
            require(o7_ord == g7_ord,
                    f'downstream placement/cursor mismatch case {case} turn {turn}: '
                    f'{hex(o7_ord)} vs {hex(g7_ord)}')
            o_place, o_cursor = (o7_ord >> 16), (o7_ord & 0xffff)
            placement_checks += 1
            cursor_checks += 1

            # 4. Zero original draw-queue submission in guarded arm!
            g6 = st(GUARDED, 6)
            require(get(g6, SCENE + 0x231) == 0 and get(g6, ATTEMPTS) == 0 and
                    get(g6, GROUND_SLOT) == 0 and get(g6, ACTOR_SLOT) == 0,
                    f'guarded touched original draw queue case {case} turn {turn}')
            zero_queue_checks += 1

            # 5. Action RNG invariance (0x6e1ac8..0x6e1eb8) across World step!
            require(slice_bytes(st(ORIGINAL, 1), ACTION_RNG, 1008) ==
                    slice_bytes(st(ORIGINAL, 7), ACTION_RNG, 1008) ==
                    slice_bytes(st(GUARDED, 7), ACTION_RNG, 1008),
                    f'action RNG drift case {case} turn {turn}')
            action_rng_invariant_checks += 1

            # 6. Guard refusals strictly side-effect free (phase 14 == phase 3)!
            require(st(GUARDED, 14) == st(GUARDED, 3),
                    f'guard refusal mutated state case {case} turn {turn}')
            guard_refusals += 4

            wit = witnesses[case, turn][0]
            o7 = st(ORIGINAL, 7)
            g7 = st(GUARDED, 7)
            m7 = st(OMITTED, 7)
            m7_ord = ordv(OMITTED, 7)

            if case == ADVANCE_MOVE_PICK:
                if turn == 0:
                    # Occupancy bit 0 repaired on cell 1 -> both (0,0) and (1,0) blocked (mask 3),
                    # creature picked, native history recorded while PE32 +0x754 stays untouched!
                    require((get(g7, CELL + 12 + 10, 2) & 1) == 1 and
                            o_place == 3 and
                            wit['occupancyRepaired'] == 1 and
                            wit['hoverKind'] == 2 and get(g7, HOVER_KIND) == 2 and
                            get(g7, PICKED_ACTOR) == ACTOR and
                            wit['historyHasTick'] == 1 and
                            get(g7, ACTOR + 0x754) == 0xffffffff,
                            'ADVANCE_MOVE_PICK turn 0 check failed')
                    # Omitted fails to repair occupancy bit 0 (placement mask 1 != 3) and fails picking!
                    require((get(m7, CELL + 12 + 10, 2) & 1) == 0 and
                            (m7_ord >> 16) == 1 and
                            get(m7, HOVER_KIND) != 2,
                            'ADVANCE_MOVE_PICK turn 0 omitted did not diverge')
                    omitted_divergences += 1
                elif turn == 1:
                    # Actor completed move to (0,0,0); ground (1,0,0) hovered; SM07 repaired bit-0
                    # persists identically on (1,0,0) in both original & guarded (mask 3 vs omitted 1)!
                    require(get(g7, ACTOR + 8) == 0 and o_place == 3 and
                            wit['hoverKind'] == 1 and get(g7, HOVER_KIND) == 1 and
                            gets32(g7, GROUND_X) == 1 and gets32(g7, GROUND_Y) == 0,
                            'ADVANCE_MOVE_PICK turn 1 check failed')
                    require((m7_ord >> 16) == 1 and get(m7, HOVER_KIND) != 1,
                            'ADVANCE_MOVE_PICK turn 1 omitted did not diverge')
                    omitted_divergences += 1
                else:
                    # Actor released cleanly -> (0,0,0) freed (mask 2 vs omitted 0), ground hovered
                    require(get(g7, ACTOR + 4) == 0 and o_place == 2 and
                            wit['hoverKind'] == 1 and get(g7, PICKED_ACTOR) == 0,
                            'ADVANCE_MOVE_PICK turn 2 check failed')
                move_pick_checks += 1

            elif case == SIGHT_EFFECT_BOX:
                if turn == 0:
                    # Stale effect unlinked, local sight discovered, active marker cleared!
                    require(get(g7, CELL + 2, 2) == 0xffff and
                            wit['effectsUnlinked'] == 1 and
                            get(g7, ACTOR + 0x24) != 0 and
                            wit['sightDiscoveries'] == 1 and
                            get(g7, ACTOR + 0x6e4) == 0 and
                            get(g7, ACTOR + 0x74) == 0 and
                            get(g7, HOVER_KIND) == 2,
                            'SIGHT_EFFECT_BOX turn 0 check failed')
                    # Omitted leaves stale effect linked, actor unsighted, marker & box mark uncleared!
                    require(get(m7, CELL + 2, 2) == 0 and
                            get(m7, ACTOR + 0x24) == 0 and
                            get(m7, ACTOR + 0x6e4) == 3 and
                            get(m7, ACTOR + 0x74) == 1,
                            'SIGHT_EFFECT_BOX turn 0 omitted did not diverge')
                    omitted_divergences += 1
                else:
                    # Mode-3 box select marks actor+0x74 == 1 and real 0x4a3c70 cursor == 14!
                    require(get(g7, ACTOR + 0x74) == 1 and
                            wit['boxSelectedCount'] == 1 and
                            get(g7, PICKED_ACTOR) == 0 and
                            o_cursor == 14,
                            f'SIGHT_EFFECT_BOX turn 1 check failed (cursor={o_cursor})')
                    require(get(m7, ACTOR + 0x74) == 0,
                            'SIGHT_EFFECT_BOX turn 1 omitted did not diverge')
                    omitted_divergences += 1
                sight_effect_box_checks += 1

            elif case == OCCLUDE_ROTATE_WATER:
                vol = gets32(g7, WATER_VOL)
                if turn == 0:
                    # Sweep ran, nonWaterCount == 4, water vol matches 0x4ff1d0, CW rotation 0->1!
                    require(wit['lastSwept'] == 1 and wit['nonWaterCount'] == 4 and
                            wit['hasWaterVolume'] == 1 and vol == wit['waterVolumeDb'] and
                            vol == gets32(o7, WATER_VOL) and vol < 0 and
                            wit['rotationApplied'] == 1 and wit['newView'] == 1 and
                            get(g7, SCENE + 0x31) == 1 and
                            get(g7, SCENE + 0x221) == 0 and
                            get(g7, ROT_HELPER + 0xc5) == 1 and
                            get(g7, ACTOR + 0x60c) == get(o7, ACTOR + 0x60c),
                            'OCCLUDE_ROTATE_WATER turn 0 check failed')
                    # Zero PE32 occlusion bits written in guarded!
                    for ci in (16, 17, 20, 21):
                        require((get(g7, CELL + ci * 12 + 10, 2) & 0x40) == 0,
                                'guarded wrote PE32 occlusion bit')
                    # Omitted fails CW rotation and water volume!
                    require(get(m7, SCENE + 0x31) == 0 and gets32(m7, WATER_VOL) == 0,
                            'OCCLUDE_ROTATE_WATER turn 0 omitted did not diverge')
                    omitted_divergences += 1
                elif turn == 1:
                    # Steady view 1, nonWaterCount == 4, water vol matches
                    require(wit['nonWaterCount'] == 4 and vol == wit['waterVolumeDb'] and
                            get(g7, SCENE + 0x31) == 1 and wit['rotationApplied'] == 0,
                            'OCCLUDE_ROTATE_WATER turn 1 check failed')
                else:
                    # Dirty terrain edit dropped nonWaterCount 4->3 -> water vol drops; CCW 1->0!
                    prev_vol = gets32(st(GUARDED, 1), WATER_VOL)
                    require(wit['lastSwept'] == 1 and wit['nonWaterCount'] == 3 and
                            vol == wit['waterVolumeDb'] and vol < prev_vol and
                            wit['rotationApplied'] == 2 and wit['newView'] == 0 and
                            get(g7, SCENE + 0x31) == 0 and
                            get(g7, SCENE + 0x225) == 0 and
                            get(g7, ROT_HELPER + 0xc5) == 0,
                            'OCCLUDE_ROTATE_WATER turn 2 check failed')
                    require(get(m7, SCENE + 0x31) == 0 and gets32(m7, WATER_VOL) == 0,
                            'OCCLUDE_ROTATE_WATER turn 2 omitted did not diverge')
                    omitted_divergences += 1
                occlude_rotate_water_checks += 1

            elif case == ARTIFACT_RAISE_DEAD:
                if turn == 0:
                    # Artifact picked (30px proximity), cursor == 17, dead actor ineligible!
                    require(wit['hoverKind'] == 3 and get(g7, HOVER_KIND) == 3 and
                            get(g7, PICKED_ART) == ART_POOL and
                            get(g7, PICKED_ACTOR) == 0 and
                            o_cursor == 17,
                            f'ARTIFACT_RAISE_DEAD turn 0 check failed (cursor={o_cursor})')
                    require(get(m7, HOVER_KIND) != 3 and (m7_ord & 0xffff) != 17,
                            'ARTIFACT_RAISE_DEAD turn 0 omitted did not diverge')
                    omitted_divergences += 1
                else:
                    # Raise Dead (spell == 52) makes dead actor eligible and picked!
                    require(wit['hoverKind'] == 2 and get(g7, HOVER_KIND) == 2 and
                            get(g7, PICKED_ACTOR) == ACTOR,
                            'ARTIFACT_RAISE_DEAD turn 1 check failed')
                    require(get(m7, PICKED_ACTOR) == 0,
                            'ARTIFACT_RAISE_DEAD turn 1 omitted did not diverge')
                    omitted_divergences += 1
                artifact_raise_checks += 1

    return dict(
        boundaries=boundaries,
        pristine_matches=pristine_matches,
        guard_refusals=guard_refusals,
        zero_queue_checks=zero_queue_checks,
        placement_checks=placement_checks,
        cursor_checks=cursor_checks,
        move_pick_checks=move_pick_checks,
        sight_effect_box_checks=sight_effect_box_checks,
        occlude_rotate_water_checks=occlude_rotate_water_checks,
        artifact_raise_checks=artifact_raise_checks,
        omitted_divergences=omitted_divergences,
        action_rng_invariant_checks=action_rng_invariant_checks,
    )


def mutate_witness(raw, start, word_index, value):
    buf = bytearray(raw)
    struct.pack_into('<I', buf, start + 20 + word_index * 4, value & 0xffffffff)
    return bytes(buf)


def mutate_header_ordinal(raw, start, value):
    buf = bytearray(raw)
    struct.pack_into('<I', buf, start + 16, value & 0xffffffff)
    return bytes(buf)


def inject_delta(raw, pos, addr, value):
    return raw[:pos - 4] + struct.pack('<II', addr | (value << 24), 0) + raw[pos:]


def negative_controls(raw):
    events, witnesses = decode(raw)
    controls = [
        ('wrong_magic', b'XXXX' + raw[4:]),
        ('truncated_trace', raw[:-8]),
        ('trailing_byte', raw + b'\x00'),
        ('duplicate_guard_refusal_write',
         inject_delta(raw, events[GUARDED, ADVANCE_MOVE_PICK, 0, 14][3], 0x6e8db0, 1)),
        ('guarded_queue_count_nonzero',
         inject_delta(raw, events[GUARDED, ADVANCE_MOVE_PICK, 0, 6][3], SCENE + 0x231, 1)),
        ('guarded_attempts_nonzero',
         inject_delta(raw, events[GUARDED, ADVANCE_MOVE_PICK, 0, 6][3], ATTEMPTS, 1)),
        ('guarded_action_rng_drift',
         inject_delta(raw, events[GUARDED, ADVANCE_MOVE_PICK, 0, 7][3], ACTION_RNG, 0x55)),
        ('pristine_ordinal_drift',
         mutate_header_ordinal(raw, events[PRISTINE, ADVANCE_MOVE_PICK, 0, 7][2], 0x9999)),
        ('guarded_cursor_mismatch',
         mutate_header_ordinal(raw, events[GUARDED, SIGHT_EFFECT_BOX, 1, 7][2], 0x00020003)),
        ('guarded_placement_mismatch',
         mutate_header_ordinal(raw, events[GUARDED, ADVANCE_MOVE_PICK, 1, 7][2], 0x00030001)),
        ('witness_occupancy_not_repaired',
         mutate_witness(raw, witnesses[ADVANCE_MOVE_PICK, 0][2], 2, 0)),
        ('witness_effect_not_unlinked',
         mutate_witness(raw, witnesses[SIGHT_EFFECT_BOX, 0][2], 1, 0)),
        ('witness_sight_not_discovered',
         mutate_witness(raw, witnesses[SIGHT_EFFECT_BOX, 0][2], 3, 0)),
        ('witness_box_count_zero',
         mutate_witness(raw, witnesses[SIGHT_EFFECT_BOX, 1][2], 6, 0)),
        ('witness_water_count_wrong',
         mutate_witness(raw, witnesses[OCCLUDE_ROTATE_WATER, 2][2], 9, 4)),
        ('witness_rotation_missing',
         mutate_witness(raw, witnesses[OCCLUDE_ROTATE_WATER, 0][2], 20, 0)),
        ('witness_artifact_hover_wrong',
         mutate_witness(raw, witnesses[ARTIFACT_RAISE_DEAD, 0][2], 11, 1)),
        ('witness_raise_dead_hover_wrong',
         mutate_witness(raw, witnesses[ARTIFACT_RAISE_DEAD, 1][2], 11, 1)),
    ]
    for name, mutated in controls:
        try:
            compare(mutated)
        except ValueError:
            continue
        raise AssertionError(f'negative control unexpectedly passed: {name}')
    return [name for name, _ in controls]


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
            '-Wl,-e,guardedPassStart,--image-base=0x10000000', 'tests/scene-guarded-pass.c',
        ]
        report['compile'] = command
        subprocess.run([*command, '-o', out / 'guest'], cwd=ROOT, check=True, timeout=60)
        report['guest_sha256'] = sha((out / 'guest').read_bytes())
        (out / 'input').write_bytes(exe[:0x1d8000])
        script = out / 'run.sh'
        script.write_text('set -eu\nulimit -c 0\ncd ' + shlex.quote(str(out)) +
                          '\nFEXInterpreter "$PWD/guest" <input >trace\ntouch complete\n')
        subprocess.run(['muvm', '--', '/bin/sh', script], check=True, timeout=120)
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

    register = load_register(ROOT)
    behavior = next((b for b in register['behaviors'] if b['id'] == BEHAVIOR), None)
    if behavior is not None:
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
    else:
        def sources():
            return {}

        report = dict(success=False, original_sha256=BUILD, sources={})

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
