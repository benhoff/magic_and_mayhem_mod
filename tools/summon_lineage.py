"""Attribute a kind 15 candidate through cast submission and an observed birth."""
import struct

from campaign_gameplay import signed
from summon_cast_launch import LIMIT as CAST_LIMIT
from summon_readiness_launch import LIMIT as READINESS_LIMIT

HEADER = struct.Struct('<8sII')
ROW = struct.Struct('<12I')
ROW_V2 = struct.Struct('<13I')
ROW_V3 = struct.Struct('<14I')


def read_lineage(path):
    data = path.read_bytes()
    formats = {(b'MNMSSL01', 1, ROW.size): ROW, (b'MNMSSL02', 2, ROW_V2.size): ROW_V2,
               (b'MNMSSL03', 3, ROW_V3.size): ROW_V3}
    row_format = formats.get(HEADER.unpack_from(data)) if len(data) >= 2 * HEADER.size else None
    if row_format is None:
        raise ValueError('Invalid summon lineage header')
    tag, count, overflow = HEADER.unpack_from(data, len(data) - HEADER.size)
    if tag != b'MNMEND01' or count > 8192 or overflow or len(data) != 2 * HEADER.size + row_format.size * count:
        raise ValueError('Incomplete or overflowing summon lineage')
    rows = list(row_format.iter_unpack(data[HEADER.size:-HEADER.size]))
    last_stage = 5 if row_format == ROW_V3 else 4
    threads = {row[2] for row in rows}
    if (len(threads) > 1 or 0 in threads
            or any(seq != row[0] or not 1 <= row[1] <= last_stage or not row[5]
                   or row[6] >= 8 or row[7] >= 256 or not summon_spell(row[8])
                   or row[9] >= row[0] for seq, row in enumerate(rows, 1))):
        raise ValueError('Invalid or mixed-thread summon lineage')
    replies = [row[10] for row in rows if row[1] == 1 and row[10]]
    if replies != sorted(set(replies)) or any(seq > 64 for seq in replies):
        raise ValueError('Invalid applied host request sequence')
    submissions = [row[11] for row in rows if row[1] == 4 and row[11]]
    if submissions != sorted(set(submissions)) or any(not 2 <= seq <= CAST_LIMIT for seq in submissions):
        raise ValueError('Invalid native cast submission sequence')
    ready = [readiness_request(row) for row in rows if row[1] in (4, 5) and readiness_request(row)]
    if ready != sorted(set(ready)) or any(seq > READINESS_LIMIT for seq in ready):
        raise ValueError('Invalid native summon readiness sequence')
    for row in rows:
        if row[1] == 5 and (not row[9] or not row[12] or row[13] >= 42 or not row[10] < row[11] <= 0x7fffffff):
            raise ValueError('Invalid native summon item-use event')
        if row[1] == 4 and len(row) == 14 and row[13]:
            if row[13] >= row[0]:
                raise ValueError('Summon issue precedes its mana item')
            item = rows[row[13] - 1]
            if item[1] != 5 or item[2] != row[2] or item[5:10] != row[5:10]:
                raise ValueError('Summon issue has an unrelated mana item')
    return rows


def readiness_request(row):
    return row[12] if len(row) >= 13 else 0


def summon_spell(spell):
    return 1 <= spell <= 21 or spell == 23


def elapsed(tick, origin):
    return (tick - origin) & 0xffffffff


def summon_casts(spells):
    return [row for row in spells if row[1] == 1 and summon_spell(row[4])
            and row[6] != 0xffffffff and row[7] < 8 and row[15] == 1
            and signed(row[8]) > signed(row[9]) >= 0]


def birth_after(cast, casts, gameplay):
    previous = {}
    born = {}
    for row in gameplay:
        if row[1] != 1 or row[2] != cast[2]:
            continue
        delta = elapsed(row[3], cast[3])
        if delta >= 0x80000000:
            previous[row[4]] = row
            continue
        if delta > 4000:
            continue
        if row[5:7] == (cast[4], cast[7]) and row[7] and signed(row[8]) > 0:
            old = previous.get(row[4])
            if old is None or old[5:7] != row[5:7] or not old[7] or signed(old[8]) <= 0:
                born.setdefault(row[4], row)
    if not previous or len(born) != 1:
        return None
    birth = next(iter(born.values()))
    for other in casts:
        if (other[0] != cast[0] and other[2] == cast[2]
                and other[4] == cast[4] and other[7] == cast[7]
                and elapsed(birth[3], other[3]) <= 4000):
            return None
    return birth


def inspect(lineage, spells, gameplay):
    casts = summon_casts(spells)
    rows = {row[0]: row for row in lineage}
    complete = []
    for issue in lineage:
        if issue[1] != 4:
            continue
        chain = [issue]
        for stage in (3, 2, 1):
            previous = rows.get(chain[-1][9])
            if not previous or previous[1] != stage or previous[5:9] != issue[5:9]:
                break
            chain.append(previous)
        if len(chain) != 4:
            continue
        duration = elapsed(issue[3], issue[10])
        if duration > 1000:
            continue
        matches = [cast for cast in casts if cast[2] == issue[2]
                   and (cast[7], cast[5], cast[4]) == issue[6:9]
                   and elapsed(cast[3], issue[10]) <= duration]
        if len(matches) != 1:
            continue
        cast = matches[0]
        birth = birth_after(cast, casts, gameplay)
        if birth is not None:
            candidate, winner, install, _ = reversed(chain)
            item = rows.get(issue[13]) if len(issue) == 14 else None
            complete.append(dict(candidate=candidate[0], winner=winner[0], install=install[0],
                                 issued=issue[0], task_generation=issue[5], owner=issue[6],
                                 caster=issue[7], species=issue[8], host_request=candidate[10],
                                 cast_request=issue[11], readiness_request=readiness_request(issue),
                                 inventory_use=dict(row=item[0], readiness_request=item[12], slot=item[13],
                                                    mana_before=item[10], mana_after=item[11]) if item else None,
                                 cast=cast[0], mana_debit=signed(cast[8])-signed(cast[9]),
                                 birth=birth[0], creature=birth[4], birth_lag_ms=elapsed(birth[3], cast[3])))
    cast_candidates = [dict(row=cast[0], owner=cast[7], caster=cast[5], species=cast[4],
                            mana_debit=signed(cast[8])-signed(cast[9]))
                       for cast in casts]
    return dict(candidates=sum(row[1] == 1 for row in lineage),
                winners=sum(row[1] == 2 for row in lineage),
                installs=sum(row[1] == 3 for row in lineage),
                issues=sum(row[1] == 4 for row in lineage),
                applied=sum(row[1] == 1 and row[10] != 0 for row in lineage),
                native_casts=sum(row[1] == 4 and row[11] != 0 for row in lineage),
                native_ready_issues=sum(row[1] == 4 and readiness_request(row) != 0 for row in lineage),
                mana_item_uses=sum(row[1] == 5 for row in lineage),
                observed_casts=cast_candidates, complete=complete)
