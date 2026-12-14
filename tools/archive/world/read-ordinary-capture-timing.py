#!/usr/bin/env python3
"""Read bounded capture-phase timings from a stopped automatic Move session."""

import argparse
import json
from pathlib import Path
import struct

from ordinary_route_launch import HEADER, SIZE


WORLD_OFFSET = HEADER.size + 524


TIMING_HEADER = struct.Struct('<2I')
TIMING_ROW = struct.Struct('<8I')
TIMING_LIMIT = 64
TIMING_SIZE = TIMING_HEADER.size + TIMING_LIMIT * TIMING_ROW.size


def read_capture_timing(path):
    with path.open('rb') as stream:
        if stream.seek(0, 2) != SIZE:
            raise ValueError('Unexpected ordinary route channel extent')
        stream.seek(0)
        header = HEADER.unpack(stream.read(HEADER.size))
        if header[:4] != (0x31524f4d, 3, SIZE, 256) or header[25] == 0:
            raise ValueError('Missing automatic route clock')
        stream.seek(SIZE - TIMING_SIZE)
        timing = stream.read(TIMING_SIZE)
    magic, count = TIMING_HEADER.unpack_from(timing)
    if magic != 0x3154434f or count > TIMING_LIMIT:
        raise ValueError('Missing or invalid ordinary capture timing')

    rows = []
    for index in range(count):
        order, size, total, cells, catalog, crc, other, missed = TIMING_ROW.unpack_from(
            timing, TIMING_HEADER.size + index * TIMING_ROW.size)
        if (not order or not 0 < size <= SIZE - TIMING_SIZE - WORLD_OFFSET
                or total != cells + catalog + crc + other or missed > 1):
            raise ValueError('Invalid ordinary capture timing sample')

        def microseconds(ticks):
            return ticks * 1_000_000 / header[25]

        rows.append(dict(order=order, packet_bytes=size, total_us=microseconds(total),
                         cells_us=microseconds(cells), catalog_us=microseconds(catalog),
                         checksum_us=microseconds(crc), other_us=microseconds(other),
                         capture_missed_deadline=bool(missed)))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('channel', type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(read_capture_timing(args.channel), indent=2))
    except (OSError, ValueError, struct.error) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
