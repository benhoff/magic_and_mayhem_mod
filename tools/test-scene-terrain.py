#!/usr/bin/env python3
"""Compare original terrain absent-layer flags, reverse visibility (005015f0)
and occlusion cache/mask against native-owned state outside PE32 memory (SM10)."""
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
BEHAVIOR = 'NR.scene-terrain'

WORLD, SCENE, MAP, POOL = 0x6cbb78, 0x689930, 0x6c5490, 0x6def58
CELL, ACTOR, QUEUE = 0x710000, 0x720000, 0x750000
CURSOR = SCENE + 0x22d
ATTEMPTS = 0x6e8db0
OCC_MASK = 0x7f0000
OCC_MASK_BYTES = 0x38f1
TERRAIN_SPR = 0x796000

PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
ABSENT_LAYERS, OCCLUDE_SKIP, UNOCCLUDE_TALL, CAPACITY_BOUNDARY, CUT_CONCEAL, GAMEPLAY_BITS = range(6)
CASES = range(6)
TURNS = {
    ABSENT_LAYERS: 2,
    OCCLUDE_SKIP: 3,
    UNOCCLUDE_TALL: 2,
    CAPACITY_BOUNDARY: 3,
    CUT_CONCEAL: 3,
    GAMEPLAY_BITS: 1,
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


def pe_occ_bits(state, cell_index):
    c = CELL + cell_index * 12
    f8 = get(state, c + 8, 2)
    f10 = get(state, c + 10, 2)
    bits = 0
    if f10 & 0x0040:
        bits |= 1
    if f8 & 0x0004:
        bits |= 2
    if f8 & 0x8000:
        bits |= 4
    return bits


def queue_rows(state):
    count = get(state, CURSOR + 4)
    cursor = get(state, CURSOR)
    require(cursor == QUEUE + 36 * count, 'queue cursor mismatch')
    rows = []
    for i in range(count):
        base = QUEUE + i * 36
        owner = get(state, base + 0x14)
        cidx = (owner - CELL) // 12 if CELL <= owner < CELL + 16 * 12 and (owner - CELL) % 12 == 0 else 0xffffffff
        rows.append(dict(
            depth=gets32(state, base),
            sprite=get(state, base + 4),
            x=gets32(state, base + 8),
            y=gets32(state, base + 12),
            kind=get(state, base + 0x18),
            cellIndex=cidx,
        ))
    return rows


def project_terrain_rendering_only(state):
    """Project ONLY the explicitly accounted SM10 rendering-only PE32 regions back
    to baseline so every remaining byte in [0x5d8000, 0x800000) (including all
    gameplay bits on cell+8/+10 like +8&0x80 and +10&0x01!) is compared
    byte-for-byte between original and guarded arms."""
    out = state.copy()
    # 1. Draw queue rows, write cursor/count, submission attempts, water counter.
    for p in (*range(QUEUE, QUEUE + 24 * 36), *range(CURSOR, CURSOR + 8),
              *range(ATTEMPTS, ATTEMPTS + 4), *range(SCENE + 0x1f5, SCENE + 0x1f9)):
        out.pop(p, None)
    for i, b in enumerate(struct.pack('<I', QUEUE)):
        if b:
            out[CURSOR + i] = b
    # 2. Occlusion bitmask workspace (occMask..occMask+0x38f1).
    for p in range(OCC_MASK, OCC_MASK + OCC_MASK_BYTES):
        out.pop(p, None)
    # 3. Occlusion view cache (0x5e4558..0x5e456b), forceVisible (0x5e41b0),
    #    map+0x66ca (dirty) and map+0x66ce (visibility complete).
    for p in (*range(0x5e4558, 0x5e456c), *range(0x5e41b0, 0x5e41b4),
              *range(MAP + 0x66ca, MAP + 0x66d2)):
        out.pop(p, None)
    # 4. ONLY the 3 rendering-only occlusion/absent-layer bits on cell+8/+10!
    #    Gameplay bits (+8&0x80 empty, +8&0x7b conceal, +10&0x01 occupied, etc.)
    #    are strictly PRESERVED in the comparison!
    for i in range(16):
        c = CELL + i * 12
        for addr, mask in ((c + 8, ~0x04 & 0xff), (c + 9, ~0x80 & 0xff), (c + 10, ~0x40 & 0xff)):
            v = out.get(addr, 0) & mask
            if v:
                out[addr] = v
            else:
                out.pop(addr, None)
    # 5. Actor visual history (+0x754..+0x777) in tGameplayBits (covered by SM09).
    for p in range(ACTOR + 0x754, ACTOR + 0x778):
        out.pop(p, None)
    return out


def sequence(arm, case, turn):
    yield 1, WORLD, arm
    yield 2, POOL, 0
    yield 3, POOL, 0
    yield 20, SCENE, 0
    if arm != PRISTINE:
        col_shift = 1 if (case == OCCLUDE_SKIP and turn == 2) else 0
        offs = tuple(((c + col_shift) % 4 + r * 4) * 12 for r in (0, 1) for c in (0, 1))
        for i, off in enumerate(offs):
            yield 4, CELL + off, i
            if arm == GUARDED and not i:
                yield 14, CELL + off, 0
            yield 5, CELL + off, i
    yield 6, SCENE, 4 if arm != PRISTINE else 0
    yield 21, SCENE, None  # ordinal is swept (0 or 1), checked explicitly
    if arm == GUARDED:
        yield 16, SCENE, None
    yield 22, SCENE, 0
    yield 7, WORLD, arm
    if case == GAMEPLAY_BITS and turn == 0:
        yield 23, CELL, None


def parse_witness(words):
    flags = []
    for g in range(4):
        v = words[8 + g]
        for k in range(4):
            flags.append((v >> (8 * k)) & 0xff)
    rows = []
    for i in range(min(words[6], 14)):
        b = 12 + i * 6
        rows.append(dict(
            depth=words[b] - 0x100000000 if words[b] >= 0x80000000 else words[b],
            sprite=words[b + 1],
            x=words[b + 2] - 0x100000000 if words[b + 2] >= 0x80000000 else words[b + 2],
            y=words[b + 3] - 0x100000000 if words[b + 3] >= 0x80000000 else words[b + 3],
            kind=words[b + 4],
            cellIndex=words[b + 5],
        ))
    return dict(
        forceVisible=words[0],
        mapDirty=words[1],
        visibilityComplete=words[2],
        swept=words[3],
        culled=words[4],
        nonWaterCount=words[5],
        queueCount=words[6],
        hasCache=words[7],
        cellFlags=flags,
        rows=rows,
    )


def decode(raw):
    require(raw[:4] == b'SM10', 'wrong trace')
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
                        require(pos + 96 * 4 <= len(raw), 'short trace')
                        words = struct.unpack_from('<96I', raw, pos)
                        pos += 96 * 4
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
    boundaries = common = rows_withheld = terrain_rows_matched = 0
    sweeps_matched = culled_rows_matched = cell_flag_matches = 0
    row0_excluded_checks = capacity_incomplete_checks = unocclude_checks = 0
    cut_conceal_checks = gameplay_preserved = gameplay_omitted_diff = 0
    guard_refusals = 0

    for case in CASES:
        for turn in range(TURNS[case]):
            def st(arm, phase, idx=0):
                return events[arm, case, turn, phase, idx][0]

            def ordv(arm, phase, idx=0):
                return events[arm, case, turn, phase, idx][1]

            # 1. Exact PE32 non-rendering byte equality + zero PE32 occlusion writes in guarded!
            for phase, _, ordinal in sequence(ORIGINAL, case, turn):
                idx = ordinal if phase in (4, 5) else 0
                ref = st(ORIGINAL, phase, idx)
                cand = st(GUARDED, phase, idx)
                if (PRISTINE, case, turn, phase, idx) in events:
                    require(st(PRISTINE, phase, idx) == ref, 'probe drift')
                    common += 1
                # Guarded arm MUST never mutate PE32 rendering-only occlusion state!
                require(get(cand, CURSOR) == QUEUE and get(cand, CURSOR + 4) == 0,
                        'unexpected publication')
                require(get(cand, ATTEMPTS) == 0, 'guarded wrote attempts')
                require(get(cand, 0x5e41b0) == 0, 'guarded wrote forceVisible')
                require(get(cand, MAP + 0x66ca) == 0 and get(cand, MAP + 0x66ce) == 0,
                        'guarded wrote map occlusion flags')
                for addr in range(0x5e4558, 0x5e456c, 4):
                    require(get(cand, addr) == 0, 'guarded wrote view cache')
                for ci in range(16):
                    require(pe_occ_bits(cand, ci) == 0, f'guarded wrote cell {ci} occ bits')
                require(not any(cand.get(p) for p in range(OCC_MASK, OCC_MASK + OCC_MASK_BYTES)),
                        'guarded wrote PE32 occlusion mask')
                require(project_terrain_rendering_only(ref) == project_terrain_rendering_only(cand),
                        f'state mismatch case {case} turn {turn} phase {phase} idx {idx}')
                boundaries += 1

            # Guard refusals left state untouched.
            require(st(GUARDED, 14, 0) == st(GUARDED, 4, 0), 'refusal changed state')
            guard_refusals += 2

            # 2. Compare native terrain queue, sweep, culling and cellFlags against original!
            wit = witnesses[case, turn][0]
            ref_post_sweep = st(ORIGINAL, 21)
            ref_rows = queue_rows(ref_post_sweep)
            rows_withheld += len(ref_rows)
            # In tGameplayBits, original also publishes 1 creature body row (cellIndex=0xffffffff).
            ref_terrain_rows = [r for r in ref_rows if r['cellIndex'] != 0xffffffff]
            require(len(wit['rows']) == len(ref_terrain_rows),
                    f'terrain row count mismatch case {case} turn {turn}: {len(wit["rows"])} vs {len(ref_terrain_rows)}')
            for nr, rr in zip(wit['rows'], ref_terrain_rows):
                require(nr == rr, f'terrain row mismatch case {case} turn {turn}: {nr} vs {rr}')
                terrain_rows_matched += 1
                if rr['kind'] == 0xfffffffe:
                    culled_rows_matched += 1

            # Compare sweep execution flag, forceVisible, visibilityComplete, and all 16 cellFlags!
            orig_swept = ordv(ORIGINAL, 21)
            require(wit['swept'] == orig_swept, f'swept mismatch case {case} turn {turn}')
            sweeps_matched += 1
            require(wit['forceVisible'] == get(st(ORIGINAL, 20), 0x5e41b0), 'forceVisible mismatch')
            require(wit['visibilityComplete'] == get(ref_post_sweep, MAP + 0x66ce), 'visibilityComplete mismatch')
            for ci in range(16):
                require(wit['cellFlags'][ci] == pe_occ_bits(ref_post_sweep, ci),
                        f'cellFlag mismatch case {case} turn {turn} cell {ci}: {wit["cellFlags"][ci]} vs {pe_occ_bits(ref_post_sweep, ci)}')
                cell_flag_matches += 1

            # 3. Scenario-specific semantic assertions.
            if case == ABSENT_LAYERS:
                require(wit['cellFlags'][0] == 6 and wit['cellFlags'][1] == 4 and wit['cellFlags'][4] == 0,
                        'absent-layer flag pattern')
            elif case == OCCLUDE_SKIP:
                if turn == 0:
                    require(wit['swept'] == 1 and wit['culled'] == 3 and wit['cellFlags'][1] == 7,
                            'cell 1 must be fully occluded on turn 0')
                    # Row 0 (cell 0) is NEVER culled even though covered on mask!
                    require(wit['rows'][0]['cellIndex'] == 0 and wit['rows'][0]['kind'] == 33 and
                            (wit['cellFlags'][0] & 1) == 0, 'row 0 exclusion failed')
                    row0_excluded_checks += 1
                elif turn == 1:
                    # Same camera: forceVisible==0 => cell 1 skipped completely (0 rows for cell 1!),
                    # and visibilityComplete==1 => sweep skipped!
                    require(wit['forceVisible'] == 0 and wit['swept'] == 0, 'cached skip failed')
                    require(not any(r['cellIndex'] == 1 for r in wit['rows']), 'occluded cell 1 was not skipped')
                elif turn == 2:
                    # Camera pan invalidated cache: forceVisible==1 and re-swept!
                    require(wit['forceVisible'] == 1 and wit['swept'] == 1, 'pan invalidation failed')
                    require(any(r['cellIndex'] == 1 for r in wit['rows']), 'pan did not revisit cell 1')
            elif case == UNOCCLUDE_TALL:
                if turn == 0:
                    require(wit['swept'] == 1 and wit['culled'] == 3 and wit['cellFlags'][1] == 7,
                            'tall=1 initial occlusion failed')
                    require(wit['rows'][0]['cellIndex'] == 0 and wit['rows'][0]['kind'] == 33,
                            'tall=1 row 0 exclusion failed')
                    row0_excluded_checks += 1
                elif turn == 1:
                    # Translucent front cell 5 (kind=31) does NOT stamp => cell 1's body
                    # un-occludes (clearing BODY bit 0: 7 -> 6), while 004f8d4c checks
                    # !(cell+8 & 4) without testing 0x5e41b0, leaving FIRST|SECOND (6) sticky!
                    require(wit['swept'] == 1 and wit['culled'] == 0 and wit['cellFlags'][1] == 6,
                            'un-occlusion failed')
                    unocclude_checks += 1
            elif case == CAPACITY_BOUNDARY:
                if turn == 0:
                    require(wit['swept'] == 1 and wit['visibilityComplete'] == 0,
                            'count==capacity must leave visibilityComplete==0')
                    capacity_incomplete_checks += 1
                elif turn == 1:
                    require(wit['swept'] == 1 and wit['visibilityComplete'] == 1,
                            'world 1 must re-sweep and complete')
                elif turn == 2:
                    require(wit['swept'] == 0 and wit['visibilityComplete'] == 1,
                            'world 2 must skip sweep once complete')
            elif case == CUT_CONCEAL:
                if turn == 0:
                    require(not any(r['cellIndex'] == 4 for r in wit['rows']), 'concealed wall 4 must be skipped')
                elif turn == 1:
                    require(wit['forceVisible'] == 0 and
                            not any(r['cellIndex'] in (1, 4) for r in wit['rows']),
                            'turn 1 must skip both occluded cell 1 and concealed wall 4')
                elif turn == 2:
                    # cutLevel=1 => cutLevel-1 == 0 == level => both cell 1 and cell 4 drawn!
                    require(any(r['cellIndex'] == 1 for r in wit['rows']) and
                            any(r['cellIndex'] == 4 for r in wit['rows']),
                            'cutLevel boundary failed to admit cells 1 and 4')
                    cut_conceal_checks += 1
            elif case == GAMEPLAY_BITS:
                # Verify downstream gameplay readers (488330 effect unlink, 4f13f0 placement, 5093e0 detach).
                orig_end, orig_mask = st(ORIGINAL, 23), ordv(ORIGINAL, 23)
                guard_end, guard_mask = st(GUARDED, 23), ordv(GUARDED, 23)
                omit_end, omit_mask = st(OMITTED, 23), ordv(OMITTED, 23)
                # Cell 0: blocked before detach (1), free after detach (0) => mask == 2; cell0+4 == ffff, +10&1 cleared!
                require(orig_mask == guard_mask == 2, 'guarded placement/detach diverged')
                require(get(guard_end, CELL + 4, 2) == 0xffff and not (get(guard_end, CELL + 10, 2) & 1),
                        'guarded actor detach failed')
                # Cell 1: stale effect 0 removed by visit, live effect 1 unlinked by 488330 => head=ffff!
                require(get(guard_end, CELL + 12 + 2, 2) == 0xffff,
                        'guarded effect unlink failed')
                # Omitted arm fails BOTH: bit 0 stays clear so 4f13f0 falsely reports free (mask==0)
                # while 5093e0 leaves stale actor index (+4==0), and cell 1 keeps stale effect head (+2==0)!
                require(omit_mask == 0 and get(omit_end, CELL + 4, 2) == 0 and
                        get(omit_end, CELL + 12 + 2, 2) == 0,
                        'omitted arm failed sensitivity check')
                gameplay_preserved += 1
                gameplay_omitted_diff += 1

    return dict(
        cases=len(CASES),
        updates_per_arm=sum(TURNS.values()),
        boundaries=boundaries,
        pristine_matches=common,
        rows_withheld=rows_withheld,
        terrain_rows_matched=terrain_rows_matched,
        sweeps_matched=sweeps_matched,
        culled_rows_matched=culled_rows_matched,
        cell_flag_matches=cell_flag_matches,
        row0_excluded_checks=row0_excluded_checks,
        capacity_incomplete_checks=capacity_incomplete_checks,
        unocclude_checks=unocclude_checks,
        cut_conceal_checks=cut_conceal_checks,
        guard_refusals=guard_refusals,
        gameplay_preserved=gameplay_preserved,
        gameplay_omitted_diff=gameplay_omitted_diff,
    )


def controls(raw):
    events, witnesses = decode(raw)
    checks = []
    # Corrupt PE32 event deltas across arms and phases.
    for key, reason, addr in (
        ((GUARDED, ABSENT_LAYERS, 0, 5, 0), 'guarded wrote cell 0 occ bits', CELL + 8),
        ((GUARDED, OCCLUDE_SKIP, 0, 20, 0), 'guarded wrote forceVisible', 0x5e41b0),
        ((GUARDED, OCCLUDE_SKIP, 0, 21, 0), 'guarded wrote map occlusion flags', MAP + 0x66ce),
        ((GUARDED, OCCLUDE_SKIP, 0, 21, 0), 'guarded wrote PE32 occlusion mask', OCC_MASK + 16),
        ((GUARDED, OCCLUDE_SKIP, 0, 22, 0), 'guarded wrote view cache', 0x5e4558),
        ((GUARDED, GAMEPLAY_BITS, 0, 23, 0), 'state mismatch', CELL + 12 + 8),
        ((PRISTINE, OCCLUDE_SKIP, 0, 21, 0), 'probe drift', MAP + 0x66ce),
    ):
        _, _, start, end = events[key]
        changed = bytearray(raw)
        pos = start + 20
        while pos < end - 4 and (struct.unpack_from('<I', raw, pos)[0] & 0xffffff) < addr:
            pos += 4
        if pos < end - 4 and (struct.unpack_from('<I', raw, pos)[0] & 0xffffff) == addr:
            changed[pos + 3] ^= 0x04 if addr == CELL + 8 else 0x40
        else:
            val = 0x04 if addr == CELL + 8 else 0x40
            changed[pos:pos] = struct.pack('<I', addr | (val << 24))
        checks.append((reason, changed))
    # Corrupt native witness fields directly.
    for wkey, word_idx, reason in (
        ((OCCLUDE_SKIP, 0), 8, 'cellFlag mismatch'),
        ((OCCLUDE_SKIP, 0), 3, 'swept mismatch'),
        ((CAPACITY_BOUNDARY, 0), 2, 'visibilityComplete mismatch'),
        ((UNOCCLUDE_TALL, 1), 16, 'terrain row mismatch'),
    ):
        _, _, start, _ = witnesses[wkey]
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
            '-Wl,-e,terrainStart,--image-base=0x10000000', 'tests/scene-terrain.c'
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
