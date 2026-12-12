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
GOAL, CANDIDATE, INSTALLED, COMPLETED, EXECUTING = 1, 2, 3, 4, 5
GRAPH_HEADER = struct.Struct('<8s9I')
NODE = struct.Struct('<3i')
EDGE = struct.Struct('<2i20b')
EDGE_COUNT = 18
MAX_ROWS = 512


def decode(data):
    if len(data) < HEADER.size:
        raise ValueError('Truncated kind 5 trace header')
    magic, version, stride = HEADER.unpack_from(data)
    if (magic, stride) != (b'MNMK5C01', ROW.size) or version not in (1, 2):
        raise ValueError('Unsupported kind 5 trace header')
    body = data[HEADER.size:]
    if len(body) % ROW.size or len(body) // ROW.size >= MAX_ROWS:
        raise ValueError('Incomplete or saturated kind 5 trace')
    rows = []
    for fields in ROW.iter_unpack(body):
        row = dict(zip(FIELDS, fields))
        if not 1 <= row['phase'] <= (EXECUTING if version == 2 else COMPLETED):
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


def read_graph(data):
    if len(data) < GRAPH_HEADER.size:
        raise ValueError('Truncated kind 5 graph')
    magic, count, start, target, event, actor, height, width, special, movement = GRAPH_HEADER.unpack_from(data)
    stride = NODE.size + EDGE_COUNT * EDGE.size
    if (magic != b'MNMK5G01' or not 0 < count <= 4096 or start >= count or target >= count
            or width > 2 or movement > 3 or len(data) != GRAPH_HEADER.size + count * stride):
        raise ValueError('Invalid kind 5 graph header')
    regions = []
    for offset in range(GRAPH_HEADER.size, len(data), stride):
        center = NODE.unpack_from(data, offset)
        edges = []
        for i in range(EDGE_COUNT):
            cost, dest, *clearance = EDGE.unpack_from(data, offset + NODE.size + i * EDGE.size)
            if cost:
                if cost < 0 or not 0 <= dest < count:
                    raise ValueError('Invalid captured navigation edge')
                edges.append((cost, dest, *clearance))
        regions.append((center, edges))
    return dict(count=count, start=start, target=target, event=event, actor=actor,
                movement=(height, width, special, movement), regions=regions)


def movement_rows(rows, installation, completion):
    first = rows.index(installation)
    last = rows.index(completion, first + 1)
    poses = [row for row in rows[first+1:last]
             if row['phase'] == EXECUTING and identity(row) == identity(installation)]
    if (not poses or identity(completion) != identity(installation)
            or poses[-1]['tick'] != completion['tick']):
        raise ValueError('Missing original movement observations')
    return poses
