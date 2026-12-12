"""Read the bounded kind 5 observer stream without PE32 pointers."""
from pathlib import Path
import struct

HEADER = struct.Struct('<8sII')
FIELDS = (
    'phase tick event actor owner species enabled trigger state repeats start_delay post_delay '
    'secondary_delay remaining_start remaining_post remaining_secondary counter score '
    'requires_idle mark_actor deferred notify x y z actor_x actor_y actor_z speed path_cost '
    'duration width height'
).split()
ROW = struct.Struct('<33I32s32s')
GOAL, CANDIDATE, INSTALLED, COMPLETED = 1, 2, 3, 4
MAX_ROWS = 512


def decode(data):
    if len(data) < HEADER.size or HEADER.unpack_from(data) != (b'MNMK5C01', 1, ROW.size):
        raise ValueError('Unsupported kind 5 trace header')
    body = data[HEADER.size:]
    if len(body) % ROW.size or len(body) // ROW.size >= MAX_ROWS:
        raise ValueError('Incomplete or saturated kind 5 trace')
    rows = []
    for fields in ROW.iter_unpack(body):
        row = dict(zip(FIELDS, fields))
        if row['phase'] not in (GOAL, CANDIDATE, INSTALLED, COMPLETED):
            raise ValueError('Unknown kind 5 observation')
        row['actor_name'], row['location'] = (
            value.split(b'\0', 1)[0].decode('latin-1') for value in fields[len(FIELDS):]
        )
        rows.append(row)
    return rows


def read(path):
    with Path(path).open('rb') as stream:
        return decode(stream.read(HEADER.size + MAX_ROWS * ROW.size + 1))


def match(rows, actor_name, location):
    """Join one resolved goal, published candidate, installation and completion."""
    goal = candidate = installation = None
    for row in rows:
        if (row['actor_name'], row['location']) != (actor_name, location):
            continue
        if row['phase'] == GOAL:
            goal = row
        elif row['phase'] == CANDIDATE and goal:
            if identity(goal) == identity(row) and row['tick'] >= goal['tick']:
                candidate = row
        elif row['phase'] == INSTALLED and candidate:
            if identity(candidate) == identity(row) and row['tick'] >= candidate['tick']:
                installation = row
        elif row['phase'] == COMPLETED and installation:
            if row['event'] == installation['event'] and row['tick'] >= installation['tick']:
                return goal, candidate, installation, row
    raise ValueError('No complete original kind 5 journey for the requested campaign command')


def identity(row):
    return tuple(row[key] for key in ('event', 'actor', 'owner', 'species'))
