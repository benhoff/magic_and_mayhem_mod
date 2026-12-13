#!/usr/bin/env python3
"""Compare original visual history, attachments, target markers and health bars
against native-owned state outside PE32 memory (SM09)."""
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
BEHAVIOR = 'NR.scene-visual'
WORLD, SCENE, POOL = 0x6cbb78, 0x689930, 0x6def58
CELL, ACTOR, QUEUE = 0x710000, 0x720000, 0x750000
CURSOR = SCENE + 0x22d
ATTEMPTS = 0x6e8db0
PARTICLE_OBJ = 0x7e9000
ASSET_SPRITES = 0x770500
MARKER_SPRITES = 0x793000
SPR7CC_BASE = 0x794400

PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
AFTERIMAGE_JITTER, AFTERIMAGE_SUPPRESS, TARGET_ACTIVE, TARGET_INACTIVE, SELECTION_BARS, REPEAT_REUSE = range(6)
CASES = range(6)
TURNS = {
    AFTERIMAGE_JITTER: 4,
    AFTERIMAGE_SUPPRESS: 3,
    TARGET_ACTIVE: 3,
    TARGET_INACTIVE: 3,
    SELECTION_BARS: 2,
    REPEAT_REUSE: 3,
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


def s16(v):
    v &= 0xffff
    return v - 0x10000 if v >= 0x8000 else v


def s15(v):
    v &= 0x7fff
    return v - 0x8000 if v >= 0x4000 else v


def queue_rows(state):
    count = get(state, CURSOR + 4)
    cursor = get(state, CURSOR)
    require(cursor == QUEUE + 36 * count, 'queue cursor mismatch')
    rows = []
    for i in range(count):
        base = QUEUE + i * 36
        rows.append(dict(
            depth=gets32(state, base),
            sprite=get(state, base + 4),
            x=gets32(state, base + 8),
            y=gets32(state, base + 12),
            shade=s16(get(state, base + 0x10, 2)),
            palette=get(state, base + 0x12, 2),
            owner=get(state, base + 0x14),
            kind=get(state, base + 0x18),
        ))
    return rows


def project_visual_only(state):
    """Project ONLY the explicitly accounted SM09 visual-only PE32 regions back
    to their clean baseline so every remaining byte in [0x5d8000, 0x800000) is
    checked for exact byte equality between original and guarded arms."""
    out = state.copy()
    # 1. Published draw queue rows, write cursor/count and submission attempt counter.
    for p in (*range(QUEUE, QUEUE + 24 * 36), *range(CURSOR, CURSOR + 8),
              *range(ATTEMPTS, ATTEMPTS + 4)):
        out.pop(p, None)
    for i, b in enumerate(struct.pack('<I', QUEUE)):
        if b:
            out[CURSOR + i] = b
    # 2. Scene prepare iterator cursor fields (0x6def60..0x6def6f) and actor hover +74.
    for p in range(0x6def60, 0x6def70):
        out.pop(p, None)
    for slot in range(3):
        a = ACTOR + slot * 0xe4b
        for p in range(a + 0x74, a + 0x78):
            out.pop(p, None)
        # 3. Target marker counter (+0x6e4).
        for p in range(a + 0x6e4, a + 0x6e8):
            out.pop(p, None)
        # 4. Visual history (+0x754..+0x777).
        for p in range(a + 0x754, a + 0x778):
            out.pop(p, None)
        # 5. Embedded health bar screen XY (+0x6b4 + 8..15).
        for p in range(a + 0x6b4 + 8, a + 0x6b4 + 16):
            out.pop(p, None)
    # 6. Scene health bar pointer list and count (scene+0xf5..0x104, scene+0x1e5..0x1e8).
    for p in (*range(SCENE + 0xf5, SCENE + 0x105), *range(SCENE + 0x1e5, SCENE + 0x1e9)):
        out.pop(p, None)
    return out


def sequence(arm, case, turn):
    yield 1, WORLD, arm, 0
    yield 2, POOL, 0, 0
    yield 3, POOL, 0, 0
    yield 20, SCENE, 0, 0
    if arm != PRISTINE:
        for i, off in enumerate((0, 12, 48, 60)):
            yield 4, CELL + off, i, 0
            if arm == GUARDED and not i and case != TARGET_INACTIVE:
                yield 14, CELL, 0, 0
                yield 16, ACTOR, 0, 0
            yield 5, CELL + off, i, 0
    yield 6, SCENE, 4 if arm != PRISTINE else 0, 0
    if arm == GUARDED and case == TARGET_INACTIVE:
        yield 16, ACTOR, 0, 0
    yield 21, SCENE, 0, 0
    yield 7, WORLD, arm, 0
    if case == REPEAT_REUSE and turn == 0:
        # Second (repeated) presentation on the SAME World tick.
        yield 20, SCENE, 1, 1
        if arm != PRISTINE:
            for i, off in enumerate((0, 12, 48, 60)):
                yield 4, CELL + off, i, 1
                if arm == GUARDED and not i:
                    yield 14, CELL, 1, 1
                    yield 16, ACTOR, 1, 1
                yield 5, CELL + off, i, 1
        yield 6, SCENE, 4 if arm != PRISTINE else 0, 1
        yield 21, SCENE, 1, 1
    if case == REPEAT_REUSE and turn == 1:
        yield 23, ACTOR, 2, 0
    if case == AFTERIMAGE_JITTER and turn == 3:
        yield 22, PARTICLE_OBJ, 0, 0


def parse_witness(words):
    after = []
    for k in range(words[1]):
        b = 2 + k * 6
        after.append(dict(
            x=words[b] - 0x100000000 if words[b] >= 0x80000000 else words[b],
            y=words[b + 1] - 0x100000000 if words[b + 1] >= 0x80000000 else words[b + 1],
            frame=words[b + 2],
            hasFrame=words[b + 3],
            kind=words[b + 4],
            priorityDelta=words[b + 5] - 0x100000000 if words[b + 5] >= 0x80000000 else words[b + 5],
        ))
    hist = tuple(words[20:29])
    attach1 = (words[29] - 0x100000000 if words[29] >= 0x80000000 else words[29],
               words[30] - 0x100000000 if words[30] >= 0x80000000 else words[30])
    attach2 = (words[31] - 0x100000000 if words[31] >= 0x80000000 else words[31],
               words[32] - 0x100000000 if words[32] >= 0x80000000 else words[32])
    spec = None
    if words[33]:
        spec = dict(
            sprite=words[34],
            x=words[35] - 0x100000000 if words[35] >= 0x80000000 else words[35],
            y=words[36] - 0x100000000 if words[36] >= 0x80000000 else words[36],
        )
    t_markers = []
    for k in range(words[39]):
        b = 40 + k * 3
        t_markers.append(dict(
            frame=words[b],
            x=words[b + 1] - 0x100000000 if words[b + 1] >= 0x80000000 else words[b + 1],
            y=words[b + 2] - 0x100000000 if words[b + 2] >= 0x80000000 else words[b + 2],
        ))
    s_markers = []
    for k in range(words[52]):
        b = 53 + k * 2
        packed = words[b + 1]
        s_markers.append(dict(frame=words[b], x=s16(packed >> 16), y=s16(packed)))
    bar = None
    if words[63] & 0x80000000:
        bar = dict(x=s15(words[63] >> 16), y=s16(words[63]))
    return dict(
        historyAdvanced=words[0],
        afterimages=after,
        history=hist,
        attach1=attach1,
        attach2=attach2,
        special7cc=spec,
        targetCount=words[37],
        inactiveHits=words[38],
        targetMarkers=t_markers,
        selectionMarkers=s_markers,
        bar=bar,
    )


def decode(raw):
    require(raw[:4] == b'SM09', 'wrong trace')
    pos = 4
    events = {}
    witnesses = {}
    for arm in range(4):
        for case in CASES:
            state = {}
            for turn in range(TURNS[case]):
                for phase, receiver, ordinal, rep in sequence(arm, case, turn):
                    require(pos + 20 <= len(raw), 'short trace')
                    header = struct.unpack_from('<5I', raw, pos)
                    require(header == (case, turn, phase, receiver, ordinal),
                            f'event order got {header} expected {(case, turn, phase, receiver, ordinal)}')
                    start = pos
                    pos += 20
                    if phase == 16:
                        require(pos + 64 * 4 <= len(raw), 'short trace')
                        words = struct.unpack_from('<64I', raw, pos)
                        pos += 64 * 4
                        witnesses[case, turn, rep] = (parse_witness(words), start, pos)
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
                    idx = ordinal if phase in (4, 5) else 0
                    key = (arm, case, turn, phase, idx, rep)
                    require(key not in events, 'duplicate event')
                    events[key] = (state.copy(), start, pos)
    require(pos == len(raw), 'trailing data')
    return events, witnesses


def compare(raw):
    events, witnesses = decode(raw)
    boundaries = common = afterimage_matches = target_marker_matches = 0
    selection_marker_matches = special7cc_matches = bar_matches = 0
    guard_refusals = repeat_suppressed = inactive_leaks_original = 0
    particle_velocity_matched = particle_velocity_omitted_diff = 0
    rows_withheld = 0

    for case in CASES:
        for turn in range(TURNS[case]):
            def st(arm, phase, idx=0, rep=0):
                return events[arm, case, turn, phase, idx, rep][0]

            # 1. Verify every shared boundary between pristine, original, and guarded.
            for phase, _, ordinal, rep in sequence(ORIGINAL, case, turn):
                idx = ordinal if phase in (4, 5) else 0
                ref = st(ORIGINAL, phase, idx, rep)
                cand = st(GUARDED, phase, idx, rep)
                if (PRISTINE, case, turn, phase, idx, rep) in events:
                    require(st(PRISTINE, phase, idx, rep) == ref, 'probe drift')
                    common += 1
                # Guarded arm MUST leave all PE32 visual-only bytes untouched!
                require(get(cand, CURSOR) == QUEUE and get(cand, CURSOR + 4) == 0,
                        'unexpected publication')
                require(get(cand, ATTEMPTS) == 0, 'guarded wrote attempts')
                require(get(cand, SCENE + 0x1e5) == 0, 'guarded wrote bar count')
                for slot in range(3):
                    a = ACTOR + slot * 0xe4b
                    require(get(cand, a + 0x6e4) == 0, 'guarded wrote target marker')
                    require(get(cand, a + 0x6b4 + 8) == 0 and get(cand, a + 0x6b4 + 12) == 0,
                            'guarded wrote bar xy')
                    if slot == 0 and case != TARGET_INACTIVE and not (case == REPEAT_REUSE and turn == 0 and phase == 1):
                        require(all(get(cand, a + 0x754 + 4 * k) == 0xffffffff for k in range(9)),
                                'guarded wrote history')
                # Every non-visual byte in [0x5d8000, 0x800000) MUST match byte-for-byte!
                require(project_visual_only(ref) == project_visual_only(cand),
                        f'state mismatch case {case} turn {turn} phase {phase} rep {rep}')
                boundaries += 1

            # Refusal checks left guarded state untouched.
            if case != TARGET_INACTIVE:
                require(st(GUARDED, 14, 0, 0) == st(GUARDED, 4, 0, 0), 'refusal changed state')
                guard_refusals += 3

            # 2. Verify native-owned visual output matches original published queue rows.
            for rep in ((0, 1) if (case == REPEAT_REUSE and turn == 0) else (0,)):
                ref_q = queue_rows(st(ORIGINAL, 6, 0, rep))
                rows_withheld += len(ref_q)
                wit = witnesses[case, turn, rep][0]

                if case == AFTERIMAGE_JITTER:
                    # Body row (index 0) is jittered on turn 0 (Y = 80 - 3 = 77),
                    # while native & original history record pre-jitter Y = 80!
                    require(len(ref_q) == 1 + min(turn + 1, 3), 'afterimage row count')
                    if turn == 0:
                        require(ref_q[0]['y'] == 77, 'expected body jitter on turn 0')
                        require(wit['afterimages'][0]['y'] == 80, 'afterimage must be pre-jitter')
                    require(len(wit['afterimages']) == len(ref_q) - 1, 'afterimage count mismatch')
                    for k, row in enumerate(ref_q[1:]):
                        ai = wit['afterimages'][k]
                        want_sprite = ASSET_SPRITES + ai['frame'] * 0x40
                        require((row['sprite'], row['x'], row['y'], row['kind']) ==
                                (want_sprite, ai['x'], ai['y'], ai['kind']),
                                f'afterimage mismatch turn {turn} k {k}')
                        afterimage_matches += 1
                    # Original PE32 history matches native-owned history ring exactly.
                    orig_hist = tuple(get(st(ORIGINAL, 6), ACTOR + 0x754 + 4 * k) for k in range(9))
                    require(orig_hist == wit['history'], 'history ring mismatch')

                elif case == AFTERIMAGE_SUPPRESS:
                    if turn == 1:
                        require(len(ref_q) == 1 and len(wit['afterimages']) == 0,
                                'suppression mismatch')
                    else:
                        require(len(wit['afterimages']) == len(ref_q) - 1, 'suppress count')
                        for k, row in enumerate(ref_q[1:]):
                            ai = wit['afterimages'][k]
                            want_sprite = ASSET_SPRITES + ai['frame'] * 0x40
                            require((row['sprite'], row['x'], row['y'], row['kind']) ==
                                    (want_sprite, ai['x'], ai['y'], ai['kind']),
                                    'suppressed-case afterimage mismatch')
                            afterimage_matches += 1
                        if turn == 2:
                            require(all(ai['kind'] == 3 for ai in wit['afterimages']) and
                                    len(wit['afterimages']) == 3, 'flag8c kind-3 control')
                    orig_hist = tuple(get(st(ORIGINAL, 6), ACTOR + 0x754 + 4 * k) for k in range(9))
                    require(orig_hist == wit['history'], 'suppress history ring mismatch')

                elif case == TARGET_ACTIVE:
                    want_count = 2 if turn == 2 else 1
                    # Original prepare incremented actor0+0x6e4; original finish cleared it.
                    require(get(st(ORIGINAL, 20), ACTOR + 0x6e4) == want_count, 'orig prepare marker')
                    require(get(st(ORIGINAL, 21), ACTOR + 0x6e4) == 0, 'orig finish clear')
                    require(wit['targetCount'] == want_count and wit['inactiveHits'] == 0,
                            'native target count mismatch')
                    # On turn 2 (0x6e1f0c == 1), original 004f8960 also emits the ownerIcon
                    # at attach1 (00507250) right before the four target corner markers.
                    marker_start = 2 if turn == 2 else 1
                    require(len(ref_q) == marker_start + 4 and len(wit['targetMarkers']) == 4,
                            'target marker row count')
                    if turn == 2:
                        oi = ref_q[1]
                        require((oi['sprite'], oi['x'], oi['y'], oi['kind']) ==
                                (MARKER_SPRITES + 26 * 0x40, wit['attach1'][0], wit['attach1'][1], 31),
                                'ownerIcon attach1 mismatch')
                    for k, row in enumerate(ref_q[marker_start:]):
                        tm = wit['targetMarkers'][k]
                        want_sprite = MARKER_SPRITES + tm['frame'] * 0x40
                        require((row['sprite'], row['x'], row['y'], row['kind']) ==
                                (want_sprite, tm['x'], tm['y'], 31),
                                f'target marker mismatch turn {turn} k {k}')
                        target_marker_matches += 1

                elif case == TARGET_INACTIVE:
                    # Original 0051e260 increments inactive target +0x6e4 and 0052ab80
                    # NEVER clears it, leaking 1 -> 2 -> 3 across frames!
                    require(get(st(ORIGINAL, 20), ACTOR + 0x6e4) == turn + 1, 'inactive orig prep')
                    require(get(st(ORIGINAL, 21), ACTOR + 0x6e4) == turn + 1, 'inactive orig leak')
                    inactive_leaks_original += 1
                    require(wit['targetCount'] == 1 and wit['inactiveHits'] == 1,
                            'native inactive tracking mismatch')
                    require(get(st(GUARDED, 21), ACTOR + 0x6e4) == 0, 'guarded leaked +6e4')

                elif case == SELECTION_BARS:
                    # Queue order in 004f8960:
                    # [0] body, [1] special7cc, [2] special7cc shadow,
                    # [3..7] 4 selection corners + 1 task icon (5 rows).
                    require(len(ref_q) == 8, f'selection bars row count {len(ref_q)}')
                    # Hover flag cleared by original prepare.
                    require(get(st(ORIGINAL, 20), ACTOR + 0x74) == 0, 'orig hover clear')
                    spec = wit['special7cc']
                    require(spec is not None, 'missing special 7cc')
                    require((ref_q[1]['sprite'], ref_q[1]['x'], ref_q[1]['y'], ref_q[1]['kind']) ==
                            (spec['sprite'], spec['x'], spec['y'], 31), 'special 7cc row mismatch')
                    require((ref_q[2]['sprite'], ref_q[2]['x'], ref_q[2]['y'], ref_q[2]['kind']) ==
                            (spec['sprite'], spec['x'], spec['y'] + 2, 1), 'special 7cc shadow mismatch')
                    special7cc_matches += 2
                    require(len(wit['selectionMarkers']) == 5, 'selection marker count')
                    for k, row in enumerate(ref_q[3:8]):
                        sm = wit['selectionMarkers'][k]
                        want_sprite = MARKER_SPRITES + sm['frame'] * 0x40
                        require((row['sprite'], row['x'], row['y'], row['kind']) ==
                                (want_sprite, sm['x'], sm['y'], 31),
                                f'selection marker mismatch turn {turn} k {k}')
                        selection_marker_matches += 1
                    # Compare native bar placement against original 0058f7d0 & scene+0xf5..+0x1e5.
                    orig_post = st(ORIGINAL, 6)
                    require(get(orig_post, SCENE + 0x1e5) == 1 and
                            get(orig_post, SCENE + 0xf5) == ACTOR + 0x6b4, 'orig bar registration')
                    orig_bar = (gets32(orig_post, ACTOR + 0x6b4 + 8),
                                gets32(orig_post, ACTOR + 0x6b4 + 12))
                    require(wit['bar'] == dict(x=orig_bar[0], y=orig_bar[1]), 'native bar xy mismatch')
                    bar_matches += 1

                elif case == REPEAT_REUSE:
                    if turn == 0 and rep == 0:
                        require(wit['historyAdvanced'] == 1 and len(wit['afterimages']) == 1,
                                'initial repeat case')
                        afterimage_matches += 1
                    elif turn == 0 and rep == 1:
                        # Repeat presentation on SAME tick:
                        # Original double-rotated history (2 afterimages!);
                        # Native suppressed repeat rotation (still 1 afterimage!).
                        require(len(ref_q) == 1 + 2, 'original must double-rotate on repeat')
                        require(wit['historyAdvanced'] == 0 and len(wit['afterimages']) == 1,
                                'native failed to suppress repeat rotation')
                        require(wit['history'][0:3] == (91, 80, 3) and
                                wit['history'][3:6] == (0xffffffff, 0xffffffff, 0xffffffff),
                                'native history drifted on repeat')
                        repeat_suppressed += 1
                    elif turn == 1:
                        # Native has clean 2-entry history; original has 3-entry (polluted by repeat).
                        require(wit['historyAdvanced'] == 1 and len(wit['afterimages']) == 2,
                                'post-repeat native history')
                        require(len(ref_q) == 1 + 3, 'post-repeat original history')
                        afterimage_matches += 2
                    elif turn == 2:
                        # After release + respawn (gen 2), BOTH original and native have ONLY
                        # generation 2's single entry (zero stale gen-1 afterimages!).
                        require(len(ref_q) == 1 + 1 and len(wit['afterimages']) == 1,
                                'respawn leaked gen-1 history')
                        orig_hist = tuple(get(st(ORIGINAL, 6), ACTOR + 0x754 + 4 * k) for k in range(9))
                        require(orig_hist == wit['history'] ==
                                (120, 68, 5, 0xffffffff, 0xffffffff, 0xffffffff,
                                 0xffffffff, 0xffffffff, 0xffffffff),
                                'respawn history mismatch')
                        row = ref_q[1]
                        ai = wit['afterimages'][0]
                        require((row['sprite'], row['x'], row['y'], row['kind']) ==
                                (ASSET_SPRITES + ai['frame'] * 0x40, ai['x'], ai['y'], ai['kind']),
                                'respawn afterimage mismatch')
                        afterimage_matches += 1

            # 3. Downstream particle constructor sensitivity control on case 0 turn 3.
            if case == AFTERIMAGE_JITTER and turn == 3:
                orig_p = [gets32(st(ORIGINAL, 22), PARTICLE_OBJ + o) for o in range(0, 0x40, 4)]
                guard_p = [gets32(st(GUARDED, 22), PARTICLE_OBJ + o) for o in range(0, 0x40, 4)]
                omit_p = [gets32(st(OMITTED, 22), PARTICLE_OBJ + o) for o in range(0, 0x40, 4)]
                require(orig_p == guard_p, 'guarded particle constructor diverged')
                require(orig_p != omit_p, 'omitted arm failed sensitivity check')
                particle_velocity_matched += 1
                particle_velocity_omitted_diff += 1

    return dict(
        cases=len(CASES),
        updates_per_arm=sum(TURNS.values()),
        boundaries=boundaries,
        pristine_matches=common,
        rows_withheld=rows_withheld,
        afterimage_matches=afterimage_matches,
        target_marker_matches=target_marker_matches,
        selection_marker_matches=selection_marker_matches,
        special7cc_matches=special7cc_matches,
        bar_matches=bar_matches,
        repeat_suppressed=repeat_suppressed,
        inactive_leaks_original=inactive_leaks_original,
        guard_refusals=guard_refusals,
        particle_velocity_matched=particle_velocity_matched,
        particle_velocity_omitted_diff=particle_velocity_omitted_diff,
    )


def controls(raw):
    events, witnesses = decode(raw)
    checks = []
    # Corrupt PE32 event deltas across arms and phases.
    for key, reason, addr in (
        ((GUARDED, AFTERIMAGE_JITTER, 0, 5, 0, 0), 'guarded wrote history', ACTOR + 0x754),
        ((GUARDED, TARGET_ACTIVE, 0, 20, 0, 0), 'guarded wrote target marker', ACTOR + 0x6e4),
        ((GUARDED, SELECTION_BARS, 0, 5, 0, 0), 'guarded wrote bar xy', ACTOR + 0x6b4 + 8),
        ((GUARDED, AFTERIMAGE_JITTER, 0, 5, 0, 0), 'unexpected publication', CURSOR + 4),
        ((GUARDED, AFTERIMAGE_JITTER, 3, 22, 0, 0), 'state mismatch', PARTICLE_OBJ + 0x10),
        ((PRISTINE, TARGET_ACTIVE, 0, 21, 0, 0), 'probe drift', ACTOR + 4),
    ):
        _, start, end = events[key]
        changed = bytearray(raw)
        pos = start + 20
        while pos < end - 4 and (struct.unpack_from('<I', raw, pos)[0] & 0xffffff) < addr:
            pos += 4
        if pos < end - 4 and (struct.unpack_from('<I', raw, pos)[0] & 0xffffff) == addr:
            changed[pos + 3] ^= 0x40
        else:
            changed[pos:pos] = struct.pack('<I', addr | 0x40000000)
        checks.append((reason, changed))
    # Corrupt native witness fields directly.
    for wkey, word_idx, reason in (
        ((AFTERIMAGE_JITTER, 0, 0), 3, 'afterimage must be pre-jitter'),
        ((TARGET_ACTIVE, 0, 0), 41, 'target marker mismatch'),
        ((SELECTION_BARS, 0, 0), 63, 'native bar xy mismatch'),
        ((REPEAT_REUSE, 0, 1), 0, 'native failed to suppress repeat rotation'),
    ):
        _, start, _ = witnesses[wkey]
        changed = bytearray(raw)
        off = start + 20 + word_idx * 4
        val, = struct.unpack_from('<I', changed, off)
        struct.pack_into('<I', changed, off, val ^ 1)
        checks.append((reason, changed))
    checks.extend([('short trace', raw[:-4]), ('trailing data', raw + b'X')])
    for reason, changed in checks:
        try:
            compare(changed)
        except ValueError as exc:
            require(str(exc).startswith(reason), f'expected {reason}, got {exc}')
        else:
            raise ValueError(f'damaged trace accepted for {reason}')
    return [reason for reason, _ in checks]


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
            '-Wl,-e,visualStart,--image-base=0x10000000', 'tests/scene-visual.c'
        ]
        report['compile'] = command
        subprocess.run([*command, '-o', out / 'guest'], cwd=ROOT, check=True, timeout=60)
        report['guest_sha256'] = sha((out / 'guest').read_bytes())
        # Supply .text/.rdata plus the exact original 0x5e4dec and 0x5e586c .data tables.
        payload = exe[:0x1d8000] + exe[0x1e4dec:0x1e4dec + 128] + exe[0x1e586c:0x1e586c + 256]
        (out / 'input').write_bytes(payload)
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
        require(controls(trace) == source['rejected'], 'control drift')
        print(json.dumps(result))
        return

    register = json.loads((ROOT / 'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    contract = behavior_contract(behavior, {b['id']: b for b in register['builds']})

    def sources():
        return {p: sha((ROOT / p).read_bytes()) for p in sorted(required_sources(behavior))}

    report = dict(success=False, original_sha256=BUILD,
                  scope=behavior['scope'], limitations=behavior['remaining_gaps'], sources=sources(),
                  claims=[dict(behavior=BEHAVIOR, contract_sha256=contract, scenarios={})])
    (ROOT / 'working').mkdir(exist_ok=True)
    try:
        trace = execute(args.image, report)
        report['trace'] = dict(sha256=sha(trace), zlib_base64=base64.b64encode(
            zlib.compress(trace, 9)).decode())
        report['comparison'] = compare(trace)
        report['rejected'] = controls(trace)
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
