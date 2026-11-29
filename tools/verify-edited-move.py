#!/usr/bin/env python3
"""Verify a captured automatic Move against its committed map and live actor path."""

import argparse
import json
from pathlib import Path
import sqlite3
import struct

from campaign_gameplay import read_rows, signed
from campaign_input_observation import decode
from campaign_spell import read_spell_rows
from combat_live import fnv
from ordinary_route_launch import HEADER, SIZE
from scene_actor_observation import crc32c


def require(condition, message):
    if not condition:
        raise ValueError(message)


def terrain_record(path, sequence, dimensions):
    data = path.read_bytes()
    header = struct.unpack_from('<8s14I', data)
    magic, version, size, ordinal, generation, kind, width, height, depth, count, _, tick, before, *_ = header
    require(magic == b'MNMTH001' and version == 1 and len(data) == size and ordinal == sequence
            and (width, height, depth) == dimensions and kind in (4, 5, 6)
            and struct.unpack_from('<2I', data, size-8) == (sequence, size),
            'The committed original terrain record does not match the route')
    cells = width * height * depth
    catalog_at = 320 + 4 * (height + depth)
    old_at = catalog_at + count * 88
    require(before == cells * 12 and size == old_at + 2*before + 8,
            'Incomplete original before/after terrain record')
    return generation, tick, count, memoryview(data)[catalog_at:old_at], memoryview(data)[old_at:-8]


def verify(directory):
    require(int((directory/'original-process-exit.txt').read_text()) == 0, 'The original process did not exit cleanly')
    with sqlite3.connect(f'{(directory / "control.sqlite3").resolve().as_uri()}?mode=ro', uri=True) as control:
        result = control.execute("SELECT value FROM scenario WHERE key='edited_route'").fetchone()
        require(result is not None, 'The controller did not record an edited-map Move')
        witness = json.loads(result[0])
        command = control.execute(
            "SELECT id, result FROM commands WHERE kind='ground-move' AND done=1 ORDER BY id DESC LIMIT 1"
        ).fetchone()
        (leg,) = control.execute('SELECT value FROM scenario WHERE key=?', (f"goal_{witness['goal']}",)).fetchone()
    require(command is not None and json.loads(command[1]) == witness['admission'],
            'The installed route lacks an input receipt')
    before = json.loads(leg)['before']

    packet = (directory/'edited-route-packet.bin').read_bytes()
    header = HEADER.unpack_from(packet)
    route_at = HEADER.size
    request_at = route_at + 524
    payload = memoryview(packet)[request_at:]
    require(header[:5] == (0x31524f4d, 3, SIZE, 256, 1) and header[5] == header[6] > 0
            and header[7] == len(payload) and header[15] == 1 and 0 < header[16] < header[13]
            and header[10] and header[11] and header[24] == 3 and header[25] > 0
            and header[30] == before[30] + 1 and header[25] == before[25]
            and tuple(witness['prepared']) == header, 'Missing validated terminal route installation')
    fields = struct.unpack_from('<8s21I', payload)
    tag, _, width, height, depth, _, _, budget, mode, x, y, z = fields[:12]
    goal = (x, y, z)
    dimensions = (width, height, depth)
    row_bytes, level_bytes, cell_bytes, catalog, actor, profile, generator = fields[15:]
    reference_at = 92 + row_bytes + level_bytes + cell_bytes
    require(tag == b'MNMWLD03' and mode == 1 and budget == header[13] and goal == tuple(witness['goal'])
            and (row_bytes, level_bytes, cell_bytes) == (4*height, 4*depth, 41*41*12*depth)
            and (catalog, actor, profile, generator) == (8, 0xd07, 0x198, 0x5c9)
            and dimensions == (100, 100, 24) and len(payload) == reference_at + catalog + actor + profile + generator
            and crc32c(payload) == header[14] and fnv(packet[route_at:request_at]) == header[18],
            'Unexpected automatic Move request layout')
    sequence, count = struct.unpack_from('<2I', payload, reference_at)
    slot, _, *start_xyz = struct.unpack_from('<5I', payload, reference_at + catalog)
    require(count == witness['count'] and slot == header[23], 'Request catalog count or actor slot changed')
    start = tuple(start_xyz)
    require(header[21] == x + width*(y + height*z) and header[22] == 0,
            'Terminal reply names a different cell')

    edit = witness['edit']
    generation, tick, definitions, terrain, cells_before_after = terrain_record(directory/'terrain-edit.bin', sequence, dimensions)
    projection = (directory/'navigation.bin').read_bytes()
    expected = (0x31564e54, sequence, generation, edit['revision'], *dimensions, definitions)
    cell_count = width * height * depth
    require(edit['sequence'] == sequence and edit['generation'] == generation and edit['tick'] == tick < header[12]
            and 0 < edit['revision'] and 0 < count <= definitions
            and len(projection) == 32 + 8*(cell_count + definitions)
            and struct.unpack_from('<8I', projection) == expected,
            'The referenced projection does not name a committed edit')
    before_size = 12 * cell_count
    changed = 0
    for i, (first, second) in enumerate(struct.iter_unpack('<2I', memoryview(projection)[32:32+8*cell_count])):
        offset = i * 12
        definition, _, _, _, links, flags = struct.unpack_from('<6H', cells_before_after, before_size + offset)
        require((first, second) == (definition | ((links & 0x3f00) << 16), flags & 0xfffc),
                'The native projection differs from the committed original cells')
        changed += cells_before_after[offset:offset+12] != cells_before_after[before_size+offset:before_size+offset+12]
    require(changed > 0, 'The terrain record has no edited cells')
    catalog_at = 32 + 8*cell_count
    for i in range(definitions):
        classification, = struct.unpack_from('<I', terrain, i*88+80)
        require(struct.unpack_from('<2I', projection, catalog_at+i*8) == (classification, terrain[i*88+85] & 8),
                'The native projection differs from the committed original catalog')

    initial = (directory/'initial-navigation.bin').read_bytes()
    require(len(initial) == len(projection) and struct.unpack_from('<8I', initial) ==
            (expected[0], 2, generation, 0, *dimensions, definitions), 'The initial map projection differs in identity')
    occupied = edited_window = live_drift = 0
    cell_at = 92 + row_bytes + level_bytes
    window = payload[cell_at:reference_at]
    for i, (definition, _, occupant, _, links, flags) in enumerate(struct.iter_unpack('<6H', window)):
        layer, within = divmod(i, 41*41)
        local_y, local_x = divmod(within, 41)
        world_x = (start[0] - 20 + local_x) % width
        world_y = (start[1] - 20 + local_y) % height
        offset = 32 + 8*(world_x + width*(world_y + height*layer))
        edited_window += initial[offset:offset+8] != projection[offset:offset+8]
        live_drift += struct.unpack_from('<2I', projection, offset) != (definition | ((links & 0x3f00) << 16), flags & 0xfffc)
        occupied += occupant != 0xffff
    require(edited_window > 0 and occupied > 0, 'The live window lacks edited map cells or occupancy')

    ground = witness['admission']['ground_hover']
    picker = decode((directory/'input-admission.bin').read_bytes())['rows']
    require(picker[ground['sequence']-1] == ground and tuple(ground['ground']) == goal
            and ground['mode'] == ground['hit_class'] == 1
            and any(row['kind'] == 2 and row['callback_mask'] & 4 and tuple(row['ground']) == goal
                    and ground['world_counter'] <= row['world_counter'] <= header[12] for row in picker),
            'The original picker did not deliver the Move to the route goal')
    route_x, route_y, route_z, flag, steps = struct.unpack_from('<5I', packet, route_at)
    require((route_x, route_y, route_z) == goal and not flag and 0 < steps <= 16,
            'Malformed installed route')
    waypoints = [struct.unpack_from('<3I', packet, route_at + 20 + 28*i) for i in range(steps)]
    rows = read_rows(directory/'gameplay-events.bin', complete=True)
    samples = [row for row in rows if row[1] == 1 and row[4] == header[23]
               and ground['gameplay_sequence'] <= row[0] <= witness['arrived']['sequence']]
    require(samples and all(row[5:8] == (10, 0, 1) and signed(row[8]) > 0 for row in samples),
            'The observed actor changed identity')
    moved = []
    for row in samples:
        if not moved or moved[-1] != row[9:12]:
            moved.append(row[9:12])
    require(waypoints[-1] == goal and moved == [start, *waypoints],
            'Original actor movement does not match the installed waypoints')
    casts = read_spell_rows(directory/'spell-events.bin', complete=True)
    require(any(row[1] == 1 and row[4:8] == (62, 0xffffffff, 0xffffffff, 0xffffffff)
                and row[2] == samples[0][2] and row[3] < ground['tick'] and not row[15] for row in casts),
            'Missing original environmental Apocalypse cast before the Move')
    capture_us, wait_us, check_us = [(header[i]-before[i])*1_000_000/header[25] for i in (26, 27, 28)]
    require(capture_us > 0 and wait_us > 0 and check_us > 0 and sum((capture_us, wait_us, check_us)) < 5000,
            'The measured accepted route phases exceed the automatic deadline')
    return dict(command=command[0], map_sequence=sequence, map_generation=generation,
                map_revision=edit['revision'], verified_cells=cell_count, edited_cells=changed,
                edited_window_cells=edited_window, live_structural_differences=live_drift, occupied_cells=occupied,
                definitions=definitions, referenced_catalog_rows=count, route_request=header[5],
                order=header[10], submission=header[11], tick=header[12], actor=header[23],
                expansions=header[13]-header[16], installed=header[30], waypoints=waypoints,
                capture_us=capture_us, wait_us=wait_us, final_check_us=check_us, session_deadline_misses=header[31],
                original_walk=moved, arrival_sequence=samples[-1][0])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.capture), indent=2))
