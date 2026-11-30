#!/usr/bin/env python3
"""Drive the production V1 and V2 workers with identical consecutive inputs."""
import argparse
import ctypes
import json
import mmap
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
CAPACITY = 8 * 1024 * 1024
SIZE = 128 + 3 * CAPACITY
REPLY_OFFSET = 128 + CAPACITY
NONCE = (0x12345678, 0x98ABCDEF)
atomic = ctypes.CDLL('libatomic.so.1')
store_phase = atomic.__atomic_store_4
store_phase.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_int]
load_phase = atomic.__atomic_load_4
load_phase.argtypes = [ctypes.c_void_p, ctypes.c_int]
load_phase.restype = ctypes.c_uint32


def word(data, offset):
    return struct.unpack_from('<I', data, offset)[0]


def checksum(data, offset):
    value = 2166136261
    for i, byte in enumerate(data):
        value = ((value ^ (0 if offset <= i < offset + 4 else byte)) * 16777619) & 0xffffffff
    return value


def spans(count):
    for field in range(5):
        for start in range(0, count, 256):
            yield field * count + start, min(256, count - start)


def encode(current, baseline, count):
    blocks = list(spans(count))
    bitmap = bytearray((len(blocks) + 7) // 8)
    data = bytearray()
    for index, (start, size) in enumerate(blocks):
        part = current[start:start + size]
        if part != baseline[start:start + size]:
            bitmap[index // 8] |= 1 << (index % 8)
            data.extend(part)
    return bytes(bitmap + data) if len(bitmap) + len(data) < len(current) else current


def decode(packed, baseline, count):
    if len(packed) == 5 * count:
        return packed
    blocks = list(spans(count))
    offset = (len(blocks) + 7) // 8
    result = bytearray(baseline)
    for index, (start, size) in enumerate(blocks):
        if packed[index // 8] & (1 << (index % 8)):
            result[start:start + size] = packed[offset:offset + size]
            offset += size
    assert offset == len(packed)
    return bytes(result)


def request(seq, geometry, phase_state, field_payload, *, generation=0, base=0, refresh=0):
    w, h, layers, count = geometry
    data = bytearray(360)
    data[:8] = b'MNMLIT01'
    struct.pack_into('<16I', data, 8, 1, 128, len(data) + len(field_payload), seq, *NONCE,
                     w, h, layers, count, 0xffffffce, 7, 0xffffff81, 0, refresh, 1)
    struct.pack_into('<5I', data, 72, 1, 1, 1, 1, 1)
    struct.pack_into('<4I', data, 104, seq, 0x46b8d8, 1, base)
    struct.pack_into('<I', data, 124, generation)
    data[256:300] = phase_state
    struct.pack_into('<7I', data, 300, 1, 1, 0, 9, 10, 1, 0)
    struct.pack_into('<8I', data, 328, 1, 5, 11, 11, 2, 11, 11, 0)
    data.extend(field_payload)
    struct.pack_into('<I', data, 120, checksum(data, 120))
    return data


class Peer:
    def __init__(self, executable, folder, version):
        path = folder / f'channel-{version}'
        with path.open('w+b') as file:
            file.write(struct.pack('<8s11I', f'MNMLS00{version}'.encode(), version,
                                   CAPACITY, 7, 0, 0, 0, 0, *NONCE, 1, 0))
            file.truncate(SIZE)
            self.mapping = mmap.mmap(file.fileno(), SIZE)
        self.address = ctypes.addressof(ctypes.c_char.from_buffer(self.mapping)) + 16
        self.process = subprocess.Popen([executable, '--session', path, folder / 'trace',
                                         '--parent', str(os.getpid())])
        self.wait_for(0)

    def publish(self, value):
        store_phase(self.address, value, 3)

    def wait_for(self, *values):
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            phase = load_phase(self.address, 2)
            if phase in values:
                return phase
            if self.process.poll() is not None:
                break
            time.sleep(.001)
        raise AssertionError(f'expected {values}, found lighting phase {phase}')

    def send(self, data):
        self.mapping[128:128 + len(data)] = data
        struct.pack_into('<I', self.mapping, 20, len(data))
        struct.pack_into('<I', self.mapping, 32, word(data, 20))
        self.publish(1)
        return self.wait_for(2, 5, 8)

    def reply(self):
        size = word(self.mapping, 24)
        return self.mapping[REPLY_OFFSET:REPLY_OFFSET + size]

    def close(self):
        self.publish(6)
        try:
            return self.process.wait(timeout=3)
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()
            self.mapping.close()


def exercise(executable, folder):
    full = Peer(executable, folder, 1)
    compact = Peer(executable, folder, 2)
    state = bytes(44)
    geometry = (17, 19, 5, 17 * 19 * 3)
    count = geometry[-1]
    fields = bytes([129]) * (count * 5)
    request_bytes = reply_bytes = full_request_bytes = full_reply_bytes = 0
    stale_base = dense_steps = sparse_steps = 0
    try:
        for seq in range(1, 41):
            prior = fields
            generation = 2 if seq >= 20 else 1
            base = 0 if seq in (1, 20) else seq - 1
            if seq == 12:
                base = 9
            if seq in (2, 16, 29):
                # External writer changes a partial block in the guest's base field.
                field = bytearray(fields)
                field[-3:] = b'\x87\x88\x89'
                fields = bytes(field)
            if seq == 31:
                fields = bytes(byte ^ 0xff for byte in fields)
            if seq == 20:
                # Replacement bytes in a same-size map generation.
                fields = bytes([140]) * (count * 5)
                state = bytes(44)
            dense = request(seq, geometry, state, fields, refresh=int(seq in (1, 20)))
            assert full.send(dense) == 2
            expected = full.reply()
            full.publish(0)

            wire = encode(fields, prior, count) if base else fields
            delta = request(seq, geometry, state, wire, generation=generation,
                            base=base, refresh=int(seq in (1, 20)))
            phase = compact.send(delta)
            request_bytes += len(delta)
            if seq == 12:
                assert phase == 8
                stale_base += 1
                delta = request(seq, geometry, state, fields, generation=generation)
                phase = compact.send(delta)
                request_bytes += len(delta)
            assert phase == 2
            result = compact.reply()
            assert word(result, 16) == seq
            assert word(result, 28) == word(delta, 120)
            assert word(result, 80) == generation
            assert word(result, 84) == checksum(result, 84)
            assert result[32:80] == expected[32:80]
            fields = decode(result[88:], fields, count)
            assert fields == expected[80:]
            state = result[36:80]
            compact.publish(0)
            reply_bytes += len(result)
            full_request_bytes += len(dense)
            full_reply_bytes += len(expected)
            dense_steps += len(wire) == count * 5
            sparse_steps += len(wire) < count * 5

        # An unused bitmap bit must refuse without modifying the reply lane.
        malformed = bytearray(encode(fields, fields, count))
        malformed[-1] |= 0x80
        data = request(41, geometry, state, malformed, generation=2, base=40)
        before = compact.reply()
        assert compact.send(data) == 5 and compact.reply() == before
    finally:
        full_exit, compact_exit = full.close(), compact.close()
    assert full_exit == 0 and compact_exit == 1
    assert sparse_steps and dense_steps and stale_base
    return dict(success=True, matched_updates=40, stale_base_reseeds=stale_base,
                malformed_refusals=1, dense_request_steps=dense_steps,
                sparse_request_steps=sparse_steps, request_bytes=request_bytes,
                reply_bytes=reply_bytes, full_request_bytes=full_request_bytes,
                full_reply_bytes=full_reply_bytes)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--worker', type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='lighting-delta-', dir=ROOT / 'working') as temp:
        print(json.dumps(exercise(args.worker.resolve(), Path(temp)), indent=2))
