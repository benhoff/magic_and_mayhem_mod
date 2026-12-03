#!/usr/bin/env python3
"""Exercise a bounded continuation over the actual version 2 worker channel."""
import argparse
from mmap import mmap
from pathlib import Path
from struct import pack, unpack_from
from subprocess import Popen
from tempfile import TemporaryDirectory
from time import monotonic, sleep

from owner_kind6_launch import SIZE, image

WORD = 4
REGIONS = 2048
FRONTIER = 4096
NO_REGION = (1 << 32) - 1
REGION_WORDS = 5 + 18 * 7
RECORD_WORDS = 5
CANDIDATE_BYTES = 1167908
SEARCH_OFFSET = CANDIDATE_BYTES + 3 * WORD
OPEN_OFFSET = (5 + REGIONS * RECORD_WORDS) * WORD
SEARCH_BYTES = OPEN_OFFSET + FRONTIER * 2 * WORD
REPLY_OFFSET = SEARCH_OFFSET + SEARCH_BYTES
REPLY_STATE = REPLY_OFFSET + 4 * WORD


def write_words(wire, offset, values):
    payload = pack('<' + 'I' * len(values), *values)
    wire[offset:offset + len(payload)] = payload


def await_word(wire, offset, value):
    deadline = monotonic() + 5
    while unpack_from('<I', wire, offset)[0] != value:
        if monotonic() >= deadline:
            raise RuntimeError('Timed out waiting for kind-6 worker')
        sleep(.001)


def exchange(wire, wake, ordinal, expansions):
    write_words(wire, CANDIDATE_BYTES, (1, expansions))
    write_words(wire, 16, (ordinal,))
    wake.write_bytes(pack('<I', ordinal))
    await_word(wire, 20, ordinal)
    return unpack_from('<2I', wire, REPLY_OFFSET)


def read_state(wire):
    dirty, best, heuristic, records, opened = unpack_from('<5I', wire, REPLY_STATE)
    nodes = [unpack_from('<5I', wire, REPLY_STATE + (5 + i * RECORD_WORDS) * WORD)
             for i in range(records)]
    queue = [unpack_from('<2I', wire, REPLY_STATE + OPEN_OFFSET + 2 * i * WORD)
             for i in range(opened)]
    return (dirty, best, heuristic), nodes, queue


def run(wire, wake):
    # All coordinates are equal, giving both branch entries the same heuristic.
    # Offer region 2 before region 1 to catch accidental region-index ordering.
    write_words(wire, 7 * WORD, (0, 0, 0, 16, 16, 8, 4, 0, 0, 0, 3, 0,
                                 1, 1, 0, 3, 0, 17, 0))
    graph = CANDIDATE_BYTES - (333 + REGIONS * REGION_WORDS) * WORD
    for region in range(4):
        edges = {0: (2, 1), 1: (3,), 2: (3,)}.get(region, ())
        at = graph + region * REGION_WORDS * WORD
        write_words(wire, at, (0, 0, 0, 1, 3 + region))
        for i, target in enumerate(edges):
            write_words(wire, at + (5 + i * 7) * WORD, (4, target, *(0x08080808,) * 5))

    # The initial snapshot has already entered the source into both PE trees.
    write_words(wire, SEARCH_OFFSET, (0, 0, 0, 1, 1, 0, 0, NO_REGION, 0, 0))
    write_words(wire, SEARCH_OFFSET + OPEN_OFFSET, (0, 0))
    initial = wire[SEARCH_OFFSET:REPLY_OFFSET]
    assert exchange(wire, wake, 1, 1) == (1, 0)
    state, records, queue = read_state(wire)
    assert state == (0, 0, 0) and records[0] == (0, 0, NO_REGION, 0, 0)
    assert queue == [(0, 0)]

    wire[SEARCH_OFFSET:REPLY_OFFSET] = wire[REPLY_STATE:REPLY_STATE + SEARCH_BYTES]
    assert exchange(wire, wake, 2, 2) == (1, 0)
    state, records, queue = read_state(wire)
    assert state == (0, 0, 0)
    assert records[1:3] == [(1, 4, 0, 4, 4), (2, 4, 0, 4, 5)]
    assert queue == [(4, 2), (4, 1)]

    wire[SEARCH_OFFSET:REPLY_OFFSET] = wire[REPLY_STATE:REPLY_STATE + SEARCH_BYTES]
    assert exchange(wire, wake, 3, 8)[0] == 1
    state, records, queue = read_state(wire)
    assert state == (1, 0, 0)
    assert records[3] == (3, 8, 2, 8, 11)
    assert queue == [(8, 3)]

    # An invalid checkpoint must produce a refusal and leave the request intact.
    write_words(wire, SEARCH_OFFSET + OPEN_OFFSET + WORD, (NO_REGION,))
    checkpoint = wire[SEARCH_OFFSET:REPLY_OFFSET]
    assert exchange(wire, wake, 4, 8)[0] == 0
    assert wire[SEARCH_OFFSET:REPLY_OFFSET] == checkpoint

    wire[SEARCH_OFFSET:REPLY_OFFSET] = initial
    write_words(wire, CANDIDATE_BYTES + 2 * WORD, (1,))
    assert exchange(wire, wake, 5, 2) == (1, 0)
    _, records, queue = read_state(wire)
    assert records[1:3] == [(1, 164, 0, 4, 4), (2, 204, 0, 4, 5)]
    assert queue == [(164, 1), (204, 2)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('worker', type=Path, help='Built mnm-owner-kind6-worker')
    args = parser.parse_args()
    with TemporaryDirectory(prefix='kind6-continuation-') as directory:
        channel = Path(directory) / 'owner-kind6-v2.bin'
        wake = channel.with_suffix('.bin.wake')
        channel.write_bytes(image(1, 0))
        wake.write_bytes(bytes(4))
        with Popen([args.worker.resolve(), channel, wake]) as worker:
            try:
                with channel.open('r+b') as stream, mmap(stream.fileno(), SIZE) as wire:
                    await_word(wire, 12, 1)
                    run(wire, wake)
            finally:
                worker.terminate()
    print('Validated successive budgets, FIFO priority ties, wizard danger, checkpoint re-import and refusal')


if __name__ == '__main__':
    main()
