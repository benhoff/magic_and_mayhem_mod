"""Project the captured Greenhenge installation into frozen native navigation."""
import struct

HEADER = struct.Struct('<8s28I')
SAMPLES = struct.Struct('<48I')
CELL = struct.Struct('<6H')
CROP = (8, 23, 20, 12, 16)


def words(values):
    return b''.join(struct.pack('<I', value) for value in values)


def put_fields(buffer, fields):
    for offset, value in fields.items():
        struct.pack_into('<I', buffer, offset, value)


def make_world(raw, ttd, installation, movement, *, lookup_terrain=False):
    if len(raw) < HEADER.size + SAMPLES.size or len(ttd) < 16:
        raise ValueError('Truncated Greenhenge terrain or terrain catalog')
    (magic, nx, ny, nz, event, actor, tick, sx, sy, sz, tx, ty, tz, species,
     width, height, acceleration, flying, kind, special, mode, turn_lock,
     boost, slow, footprint, maximum, boundary, scalar, slope) = HEADER.unpack_from(raw)
    base = HEADER.size + SAMPLES.size
    if (magic != b'MNMK5T01' or (nx, ny, nz) != (80, 80, 23)
            or len(raw) != base + nx * ny * nz * CELL.size):
        raise ValueError('Unexpected assembled Greenhenge grid')
    witness = tuple(installation[key] for key in ('event', 'actor', 'tick', 'actor_x', 'actor_y',
                                                  'actor_z', 'x', 'y', 'z', 'species'))
    if ((event, actor, tick, sx, sy, sz, tx, ty, tz, species) != witness
            or (height, width, special, kind) != tuple(movement)
            or (species, width, height, footprint) != (7, 2, 3, 2)
            or flying or mode or turn_lock):
        raise ValueError('Terrain installation or movement profile disagrees with Regus command')

    ttd_magic, size, version, definitions = struct.unpack_from('<4s3I', ttd)
    if (ttd_magic, size, version) != (b'TTD\0', len(ttd), 4) or size != 16 + 356 * definitions:
        raise ValueError('Invalid installed Plains terrain catalog')
    x0, y0, w, h, depth = (0, 0, nx, ny, nz) if lookup_terrain else CROP
    if not all(x0 < x < x0+w-width and y0 < y < y0+h-width and 0 < z <= depth-height
               for x, y, z in ((sx, sy, sz), (tx, ty, tz))):
        raise ValueError('Regus start and goal must fit inside the sealed navigation crop')

    grid = bytearray()
    own_cells = 0
    other_cells = 0
    highest_definition = 0
    for z in range(depth):
        for y in range(h):
            for x in range(w):
                index = (z * ny + y0 + y) * nx + x0 + x
                cell = list(CELL.unpack_from(raw, base + index * CELL.size))
                highest_definition = max(highest_definition, cell[0])
                occupant, flags = cell[2], cell[5]
                if occupant != 0xffff and flags & 3:
                    # Region lookup probes standing terrain without occupancy.
                    # The movement crop keeps other actors as fixed obstacles.
                    cell[2] = 0xffff
                    cell[5] &= ~3
                    if occupant == actor:
                        own_cells += 1
                    else:
                        other_cells += 1
                        if not lookup_terrain:
                            cell[5] |= 0x4000
                if not lookup_terrain and (x in (0, w-1) or y in (0, h-1)):
                    cell[5] |= 0x4000
                grid.extend(CELL.pack(*cell))
    if highest_definition >= definitions or own_cells != width * width * height:
        raise ValueError('Invalid terrain definition or starting Unicorn footprint')

    entity = bytearray(0xd07)
    put_fields(entity, {0: 1, 8: sx-x0, 12: sy-y0, 16: sz, 0xa8: species,
                        0x104: special, 0x108: mode, 0x778: boost, 0x77c: slow})
    profile = bytearray(0x198)
    put_fields(profile, {8: width, 12: height, 16: acceleration, 0x3c: flying, 0x44: kind})
    profile[0xd8:] = raw[HEADER.size:base]
    generator = bytearray(0x5c9)
    put_fields(generator, {8: footprint, 0x589: maximum})
    blocks = (words(y*w for y in range(h)), words(z*w*h for z in range(depth)),
              grid, ttd[16:16 + 356*(highest_definition+1)], entity, profile, generator)
    header = words((1, w, h, depth, w*h, boundary, 300, 0, tx-x0, ty-y0, tz, scalar, slope, 0x1000000))
    world = b'MNMWLD01' + header + words(map(len, blocks)) + b''.join(blocks)
    return world, dict(crop=(x0, y0, w, h, depth), dimensions=(nx, ny, nz), actor=actor, installed_tick=tick,
                       start=(sx, sy, sz), goal=(tx, ty, tz), species=species, footprint=width,
                       own_cells=own_cells, other_cells=other_cells, acceleration=acceleration,
                       generator_maximum=maximum)
