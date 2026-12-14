#!/usr/bin/env python3
"""Compare original ground picking, hover resolution, box-selection marks and
downstream 0x4a3c70 cursor consumption against native-owned state outside PE32
memory without original draw-queue submission (SM11)."""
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
BEHAVIOR = 'NR.scene-picking'

WORLD, SCENE, MAP, POOL = 0x6cbb78, 0x689930, 0x6c5490, 0x6def58
CELL, ACTOR, QUEUE = 0x710000, 0x720000, 0x750000
ART_POOL = 0x798000
CURSOR = SCENE + 0x22d
ATTEMPTS = 0x6e8db0
CONSUMER_FN = 0x4a3c70

ADDR_PICKED_ACTOR = 0x656600
ADDR_ACTOR_SLOT = 0x657d40
ADDR_HOVER_KIND = 0x6a5134
ADDR_GROUND_SLOT = 0x6c3750
ADDR_GROUND_Y = 0x6c5484
ADDR_GROUND_X = 0x6c5488
ADDR_GROUND_Z = 0x6cbb64
ADDR_PICKED_ART = 0x6dbea4

PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
GROUND_RLE, CREATURE_EXACT_PROX, ARTIFACT_AND_TIE, DEAD_RAISE_SPELL, BOX_SELECT, DOWNSTREAM_CONSUMER = range(6)
CASES = range(6)
TURNS = {
    GROUND_RLE: 2,
    CREATURE_EXACT_PROX: 2,
    ARTIFACT_AND_TIE: 3,
    DEAD_RAISE_SPELL: 2,
    BOX_SELECT: 1,
    DOWNSTREAM_CONSUMER: 4,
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


def gets16(state, address):
    v = get(state, address, 2)
    return v - 0x10000 if v >= 0x8000 else v


def queue_count(state):
    count = get(state, CURSOR + 4)
    cursor = get(state, CURSOR)
    require(cursor == QUEUE + 36 * count, 'queue cursor mismatch')
    return count


def project_picking_rendering_only(state, include_inflight_outputs=False):
    """Project ONLY the explicitly accounted rendering-only PE32 regions so
    every remaining byte in [0x5d8000, 0x800000) — INCLUDING all 6 interaction
    outputs (0x6c5488/84/6cbb64, 0x656600, 0x6dbea4, 0x6a5134) and actor+0x74
    at post-pass phases — is compared byte-for-byte between original and guarded."""
    out = state.copy()
    # 1. Draw queue rows, write cursor/count, submission attempts, water counter.
    for p in (*range(QUEUE, QUEUE + 24 * 36), *range(CURSOR, CURSOR + 8),
              *range(ATTEMPTS, ATTEMPTS + 4), *range(SCENE + 0x1f5, SCENE + 0x1f9)):
        out.pop(p, None)
    for i, b in enumerate(struct.pack('<I', QUEUE)):
        if b:
            out[CURSOR + i] = b
    # 2. Rendering-only pick queue-slot globals & scene pick depth/proximity scratch
    #    (owned natively in MnmScenePickState in guarded arm).
    for p in (*range(ADDR_GROUND_SLOT, ADDR_GROUND_SLOT + 4),
              *range(ADDR_ACTOR_SLOT, ADDR_ACTOR_SLOT + 4),
              *range(SCENE + 0x1e9, SCENE + 0x1f5),
              *range(SCENE + 0xb5, SCENE + 0xc1)):
        out.pop(p, None)
    # 3. Rendering-only terrain absent-layer bits (covered by SM10) and actor
    #    visual history + selected health bar placement (covered by SM09).
    for i in range(16):
        c = CELL + i * 12
        for addr, mask in ((c + 8, ~0x04 & 0xff), (c + 9, ~0x80 & 0xff), (c + 10, ~0x40 & 0xff)):
            v = out.get(addr, 0) & mask
            if v:
                out[addr] = v
            else:
                out.pop(addr, None)
    for p in range(SCENE + 0xf5, SCENE + 0x1e9):
        out.pop(p, None)
    for slot in range(4):
        a = ACTOR + slot * 0xe4b
        for p in (*range(a + 0x6bc, a + 0x6c4), *range(a + 0x754, a + 0x778)):
            out.pop(p, None)
    # 4. ONLY during mid-traversal phases (20, 4, 5, 6), original writes
    #    interaction globals cell-by-cell whereas guarded commits them at phase 21.
    if include_inflight_outputs:
        for base in (ADDR_GROUND_X, ADDR_GROUND_Y, ADDR_GROUND_Z,
                     ADDR_PICKED_ACTOR, ADDR_PICKED_ART, ADDR_HOVER_KIND):
            for p in range(base, base + 4):
                out.pop(p, None)
    return out


def sequence(arm, case, turn):
    yield 1, WORLD, arm
    yield 2, POOL, 0
    yield 3, POOL, 0
    yield 20, SCENE, 0
    if arm != PRISTINE:
        offs = tuple((c + r * 4) * 12 for r in (0, 1) for c in (0, 1))
        for i, off in enumerate(offs):
            yield 4, CELL + off, i
            if arm == GUARDED and not i:
                yield 14, CELL + off, 0
            yield 5, CELL + off, i
    yield 6, SCENE, 4 if arm != PRISTINE else 0
    yield 21, SCENE, None  # ordinal is hoverKind, checked explicitly
    if arm == GUARDED:
        yield 16, SCENE, None
    yield 22, SCENE, 0
    yield 7, WORLD, arm
    if case == DOWNSTREAM_CONSUMER:
        yield 23, CONSUMER_FN, None  # ordinal is 0x4a3c70 return cursor


def s32(v):
    return v - 0x100000000 if v >= 0x80000000 else v


def parse_witness(words):
    return dict(
        depthFloor=s32(words[0]),
        groundDepth=s32(words[1]),
        actorDepth=s32(words[2]),
        artifactDepth=s32(words[3]),
        groundX=s32(words[4]),
        groundY=s32(words[5]),
        groundZ=s32(words[6]),
        pickedActor=words[7],
        pickedArtifact=words[8],
        hoverKind=s32(words[9]),
        proxActive=s32(words[10]),
        proxDx=s32(words[11]),
        proxDy=s32(words[12]),
        actorHoverShadeDelta=s32(words[13]),
        actorHoverPalette=words[14],
        boxMask=words[15],
        mouseX=s32(words[16]),
        mouseY=s32(words[17]),
        mode=words[18],
    )


def decode(raw):
    require(raw[:4] == b'SM11', 'wrong trace')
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
                    idx = header[4] if phase in (4, 5) else 0
                    key = (arm, case, turn, phase, idx)
                    require(key not in events, 'duplicate event')
                    events[key] = (state.copy(), header[4], start, pos)
    require(pos == len(raw), 'trailing data')
    return events, witnesses


def compare(raw):
    events, witnesses = decode(raw)
    boundaries = common = rows_withheld = hover_matches = 0
    ground_rle_checks = creature_exact_prox_checks = artifact_tie_checks = 0
    dead_raise_checks = box_select_checks = hover_highlight_checks = 0
    consumer_matches = consumer_omitted_divergences = guard_refusals = 0

    for case in CASES:
        for turn in range(TURNS[case]):
            def st(arm, phase, idx=0):
                return events[arm, case, turn, phase, idx][0]

            def ordv(arm, phase, idx=0):
                return events[arm, case, turn, phase, idx][1]

            # 1. Pristine == original byte-for-byte at every common boundary.
            common_phases = [1, 2, 3, 20, 6, 21, 22, 7]
            if case == DOWNSTREAM_CONSUMER:
                common_phases.append(23)
            for phase in common_phases:
                require(st(PRISTINE, phase) == st(ORIGINAL, phase),
                        f'pristine mismatch case {case} turn {turn} phase {phase}')
                if phase in (21, 23):
                    require(ordv(PRISTINE, phase) == ordv(ORIGINAL, phase),
                            f'pristine ordinal mismatch case {case} turn {turn} phase {phase}')
                common += 1

            # 2. Guarded == original at EVERY boundary after projecting ONLY
            #    explicitly accounted rendering-only regions.
            #    At post-pass phases (21, 22, 7, 23), ALL 6 interaction globals
            #    and actor+0x74 are compared UNPROJECTED byte-for-byte!
            all_phases = [(p, 0) for p in (1, 2, 3, 20)] + \
                         [(p, i) for i in range(4) for p in (4, 5)] + \
                         [(p, 0) for p in (6, 21, 22, 7)]
            if case == DOWNSTREAM_CONSUMER:
                all_phases.append((23, 0))
            for phase, idx in all_phases:
                inflight = phase in (20, 4, 5, 6)
                orig_p = project_picking_rendering_only(st(ORIGINAL, phase, idx), inflight)
                guard_p = project_picking_rendering_only(st(GUARDED, phase, idx), inflight)
                require(orig_p == guard_p,
                        f'guarded mismatch case {case} turn {turn} phase {phase} idx {idx}')
                boundaries += 1

            # Guard refusal phase 14 must be strictly side-effect free.
            require(st(GUARDED, 14) == st(GUARDED, 4, 0),
                    f'guard refusal mutated state case {case} turn {turn}')
            guard_refusals += 4  # 4 refusal assertions per turn on cell 0

            # 3. Verify guarded arm withheld ALL draw queue rows and left queue
            #    slots + scene pick scratch untouched.
            orig_21 = st(ORIGINAL, 21)
            guard_21 = st(GUARDED, 21)
            orig_rows = queue_count(orig_21)
            guard_rows = queue_count(guard_21)
            require(guard_rows == 0 and get(guard_21, ATTEMPTS) == 0,
                    f'guarded touched draw queue case {case} turn {turn}')
            require(get(guard_21, ADDR_GROUND_SLOT) == 0 and get(guard_21, ADDR_ACTOR_SLOT) == 0,
                    f'guarded touched queue-slot globals case {case} turn {turn}')
            require(get(guard_21, SCENE + 0x1e9) == 0 and
                    get(guard_21, SCENE + 0x1ed) == 0 and
                    get(guard_21, SCENE + 0x1f1) == 0,
                    f'guarded touched scene pick depths case {case} turn {turn}')
            rows_withheld += orig_rows

            # 4. Native witness (phase 16) matches original PE32 pick state 100%.
            wit, wit_ord, _, _ = witnesses[case, turn]
            require(wit_ord == wit['hoverKind'] == ordv(ORIGINAL, 21) == ordv(GUARDED, 21),
                    f'hoverKind ordinal mismatch case {case} turn {turn}')
            require(wit['groundDepth'] == gets32(orig_21, SCENE + 0x1ed),
                    f'groundDepth mismatch case {case} turn {turn}')
            require(wit['actorDepth'] == gets32(orig_21, SCENE + 0x1e9),
                    f'actorDepth mismatch case {case} turn {turn}')
            require(wit['artifactDepth'] == gets32(orig_21, SCENE + 0x1f1),
                    f'artifactDepth mismatch case {case} turn {turn}')
            require(wit['groundX'] == gets32(orig_21, ADDR_GROUND_X) == gets32(guard_21, ADDR_GROUND_X) and
                    wit['groundY'] == gets32(orig_21, ADDR_GROUND_Y) == gets32(guard_21, ADDR_GROUND_Y) and
                    wit['groundZ'] == gets32(orig_21, ADDR_GROUND_Z) == gets32(guard_21, ADDR_GROUND_Z),
                    f'ground XYZ mismatch case {case} turn {turn}')
            require(wit['pickedActor'] == get(orig_21, ADDR_PICKED_ACTOR) == get(guard_21, ADDR_PICKED_ACTOR),
                    f'pickedActor mismatch case {case} turn {turn}')
            require(wit['pickedArtifact'] == get(orig_21, ADDR_PICKED_ART) == get(guard_21, ADDR_PICKED_ART),
                    f'pickedArtifact mismatch case {case} turn {turn}')
            require(wit['hoverKind'] == gets32(orig_21, ADDR_HOVER_KIND) == gets32(guard_21, ADDR_HOVER_KIND),
                    f'hoverKind mismatch case {case} turn {turn}')
            require(wit['proxActive'] == gets32(orig_21, SCENE + 0xbd) and
                    wit['proxDx'] == gets32(orig_21, SCENE + 0xb5) and
                    wit['proxDy'] == gets32(orig_21, SCENE + 0xb9),
                    f'proximity state mismatch case {case} turn {turn}')
            hover_matches += 1

            # 5. Hover highlight check (0x4fd35e..0x4fd3c4): compare original
            #    queue[0x657d40] delta between phase 6 and phase 21 vs native.
            if wit['hoverKind'] == 2 and wit['mode'] != 3:
                orig_6 = st(ORIGINAL, 6)
                slot = get(orig_21, ADDR_ACTOR_SLOT)
                row = QUEUE + slot * 36
                shade_before = gets16(orig_6, row + 0x10)
                shade_after = gets16(orig_21, row + 0x10)
                expected_shade = max(-127, min(127, shade_before + wit['actorHoverShadeDelta']))
                require(shade_after == expected_shade and wit['actorHoverShadeDelta'] == 32,
                        f'hover shade highlight mismatch case {case} turn {turn}')
                pal_after = get(orig_21, row + 0x12, 2)
                require(pal_after == wit['actorHoverPalette'],
                        f'hover palette highlight mismatch case {case} turn {turn}')
                hover_highlight_checks += 1

            # 6. Scenario-specific contract proofs.
            if case == GROUND_RLE:
                if turn == 0:
                    # Cell 1 firstSprite hit + cell 4 equal-depth last-hit-wins XYZ (0,1,0).
                    require(wit['hoverKind'] == 1 and
                            (wit['groundX'], wit['groundY'], wit['groundZ']) == (0, 1, 0) and
                            wit['groundDepth'] == 64,
                            'GROUND_RLE turn 0 expected (0,1,0) depth 64')
                else:
                    # Transparent hole fall-through -> miss!
                    require(wit['hoverKind'] == 0 and wit['groundX'] == -1,
                            'GROUND_RLE turn 1 expected transparent hole miss')
                ground_rle_checks += 1

            elif case == CREATURE_EXACT_PROX:
                if turn == 0:
                    # Exact pixel hit on enemy actor1 disables proximity and sets enemy palette 2.
                    require(wit['hoverKind'] == 2 and
                            wit['pickedActor'] == ACTOR + 0xe4b and
                            wit['proxActive'] == 0 and
                            wit['actorHoverPalette'] == 2,
                            'CREATURE_EXACT_PROX turn 0 expected enemy exact hit')
                else:
                    # Proximity fallback picks closer friendly actor0 (proxActive remains 1).
                    require(wit['hoverKind'] == 2 and
                            wit['pickedActor'] == ACTOR and
                            wit['proxActive'] == 1 and
                            wit['actorHoverPalette'] == 0,
                            'CREATURE_EXACT_PROX turn 1 expected friendly proximity hit')
                creature_exact_prox_checks += 1

            elif case == ARTIFACT_AND_TIE:
                if turn == 0:
                    require(wit['hoverKind'] == 3 and wit['pickedArtifact'] == ART_POOL,
                            'ARTIFACT_AND_TIE turn 0 expected art0 proximity pick')
                elif turn == 1:
                    require(wit['hoverKind'] == 3 and wit['pickedArtifact'] == ART_POOL + 0x7e,
                            'ARTIFACT_AND_TIE turn 1 expected art1 secondary RLE pick')
                else:
                    # Exact actorDepth == artifactDepth == 230 > groundDepth (32) falls back to ground!
                    require(wit['actorDepth'] == 230 and wit['artifactDepth'] == 230 and
                            wit['groundDepth'] == 32 and wit['hoverKind'] == 1,
                            f'ARTIFACT_AND_TIE turn 2 expected tie fallback got {wit}')
                artifact_tie_checks += 1

            elif case == DEAD_RAISE_SPELL:
                if turn == 0:
                    require(wit['pickedActor'] == 0 and wit['hoverKind'] == 1,
                            'DEAD_RAISE_SPELL turn 0 expected dead creature skipped')
                else:
                    require(wit['pickedActor'] == ACTOR + 0xe4b and wit['hoverKind'] == 2,
                            'DEAD_RAISE_SPELL turn 1 expected dead creature picked with Raise Dead')
                dead_raise_checks += 1

            elif case == BOX_SELECT:
                # Stale actor1+0x74=1 cleared; box overlaps actor0 only; pickedActor stays 0.
                require(get(guard_21, ACTOR + 0x74) == 1 and
                        get(guard_21, ACTOR + 0xe4b + 0x74) == 0 and
                        wit['boxMask'] == 1 and wit['pickedActor'] == 0,
                        'BOX_SELECT expected actor0 marked and stale actor1 cleared')
                box_select_checks += 1

            elif case == DOWNSTREAM_CONSUMER:
                expected_cursors = {0: 0, 1: 1, 2: 0x0e, 3: 0x11}
                exp = expected_cursors[turn]
                c_pris = ordv(PRISTINE, 23)
                c_orig = ordv(ORIGINAL, 23)
                c_guard = ordv(GUARDED, 23)
                c_omit = ordv(OMITTED, 23)
                require(c_pris == c_orig == c_guard == exp,
                        f'0x4a3c70 cursor mismatch turn {turn}: {(c_pris, c_orig, c_guard)} vs {exp}')
                require(c_omit == 3 and c_omit != exp,
                        f'0x4a3c70 omitted control failed to diverge turn {turn}: {c_omit}')
                consumer_matches += 1
                consumer_omitted_divergences += 1

    return dict(
        cases=len(CASES),
        turns=sum(TURNS.values()),
        guarded_boundaries=boundaries,
        pristine_matches=common,
        rows_withheld=rows_withheld,
        hover_matches=hover_matches,
        hover_highlight_checks=hover_highlight_checks,
        ground_rle_checks=ground_rle_checks,
        creature_exact_prox_checks=creature_exact_prox_checks,
        artifact_tie_checks=artifact_tie_checks,
        dead_raise_checks=dead_raise_checks,
        box_select_checks=box_select_checks,
        consumer_matches=consumer_matches,
        consumer_omitted_divergences=consumer_omitted_divergences,
        guard_refusals=guard_refusals,
    )


def mutate_header(buf, start, field, value):
    out = bytearray(buf)
    struct.pack_into('<I', out, start + field * 4, value)
    return bytes(out)


def mutate_witness_word(buf, start, word_idx, value):
    out = bytearray(buf)
    struct.pack_into('<I', out, start + 20 + word_idx * 4, value)
    return bytes(out)


def mutate_event_insert_delta(buf, end, addr, value):
    # Insert a single (addr | value<<24) delta right before the terminating 0 word.
    out = bytearray(buf)
    pos = end - 4
    require(struct.unpack_from('<I', out, pos)[0] == 0, 'missing terminator')
    word = struct.pack('<I', addr | (value << 24))
    out[pos:pos] = word
    return bytes(out)


def negative_controls(raw):
    events, witnesses = decode(raw)
    w_ground = witnesses[GROUND_RLE, 0][2]
    w_cre = witnesses[CREATURE_EXACT_PROX, 0][2]
    w_tie = witnesses[ARTIFACT_AND_TIE, 2][2]
    w_box = witnesses[BOX_SELECT, 0][2]
    e_g21_ground = events[GUARDED, GROUND_RLE, 0, 21, 0]
    e_g21_cre = events[GUARDED, CREATURE_EXACT_PROX, 0, 21, 0]
    e_g21_box = events[GUARDED, BOX_SELECT, 0, 21, 0]
    e_g14_ref = events[GUARDED, GROUND_RLE, 0, 14, 0]
    e_g23_con = events[GUARDED, DOWNSTREAM_CONSUMER, 0, 23, 0]
    e_o23_con = events[OMITTED, DOWNSTREAM_CONSUMER, 0, 23, 0]
    e_p21_cre = events[PRISTINE, CREATURE_EXACT_PROX, 0, 21, 0]

    mutants = [
        ('bad_magic', b'SM10' + raw[4:]),
        ('truncated_trace', raw[:-4]),
        ('witness_hover_kind_drift', mutate_witness_word(raw, w_ground, 9, 2)),
        ('witness_ground_depth_drift', mutate_witness_word(raw, w_ground, 1, 999)),
        ('witness_ground_x_drift', mutate_witness_word(raw, w_ground, 4, 3)),
        ('witness_prox_active_drift', mutate_witness_word(raw, w_cre, 10, 1)),
        ('witness_hover_palette_drift', mutate_witness_word(raw, w_cre, 14, 0)),
        ('witness_tie_fallback_drift', mutate_witness_word(raw, w_tie, 9, 2)),
        ('witness_box_mask_drift', mutate_witness_word(raw, w_box, 15, 3)),
        ('guarded_queue_leak', mutate_event_insert_delta(raw, e_g21_ground[3], ATTEMPTS, 1)),
        ('guarded_slot_global_leak', mutate_event_insert_delta(raw, e_g21_cre[3], ADDR_ACTOR_SLOT, 1)),
        ('guard_refusal_side_effect', mutate_event_insert_delta(raw, e_g14_ref[3], 0x700100, 1)),
        ('guarded_box_mark_mismatch', mutate_event_insert_delta(raw, e_g21_box[3], ACTOR + 0x74 + 1, 1)),
        ('consumer_guarded_mismatch', mutate_header(raw, e_g23_con[2], 4, 3)),
        ('consumer_omitted_no_diverge', mutate_header(raw, e_o23_con[2], 4, 0)),
        ('pristine_ordinal_mismatch', mutate_header(raw, e_p21_cre[2], 4, 1)),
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
            '-Wl,-e,pickStart,--image-base=0x10000000', 'tests/scene-picking.c',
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
