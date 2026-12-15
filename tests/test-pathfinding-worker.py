#!/usr/bin/env python3
"""Unit and fault-injection tests for pathfinding_v1 wire, worker, and launch policy."""
import mmap
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

import ordinary_route_launch
import pathfinding_launch

WORKER = ROOT / 'working/build/live-movement-replay/mnm-pathfinding-worker'

# MnmPfHeaderV1 (84 uint32 words) field offsets (in uint32 word indices)
W_MAGIC = 0
W_VERSION = 1
W_SIZE = 2
W_MODE = 3
W_READY = 4
W_REQUEST = 5
W_REPLY = 6
W_FAULT = 7
W_OP = 8
W_CTX = 9
W_INIT = 10
W_BUDGET = 11
W_UNKNOWN_ARG = 12
W_OBJECT_TOKEN = 13
W_CELL_BASE = 14
W_PAYLOAD_BYTES = 15
W_DIM_X = 16
W_DIM_Y = 17
W_DIM_Z = 18
W_PLANE_STRIDE = 19
W_BOUNDARY = 20
W_DEFAULT_SCALAR = 21
W_SLOPE_BITS = 22
W_TARGET_X = 23
W_TARGET_Y = 24
W_TARGET_Z = 25
W_WIN_LEFT = 26
W_WIN_TOP = 27
W_WIN_SIDE = 28
W_TERRAIN_GEN = 29
W_TERRAIN_COUNT = 30
W_TERRAIN_INCLUDED = 31
W_START_REGION = 32
W_END_REGION = 33
W_REGION_COUNT = 34
W_GRAPH_GEN = 35
W_REG_FLAGS = 36
W_MOVE_08 = 37
W_MOVE_0C = 38
W_MOVE_44 = 39
W_MOVE_104 = 40
# Reply fields (words 48..63)
W_RESULT = 48
W_REM_BUDGET = 49
W_EXPANSIONS = 50
W_BEST_CELL = 51
W_BEST_HEUR = 52
W_BEST_PRIO = 53
W_INIT_OUT = 54
W_REG_REACHED = 55
W_REG_PATH_LEN = 56
W_REG_BEST_NODE = 57
W_REG_BEST_COST = 58
W_REG_BEST_DANGER = 59

OP_TILE = 1
OP_REGIONAL = 2
OP_EVAL_REGIONAL = 3
OP_STAND_SEARCH = 4
OP_STAND_LOS = 5

RES_DECLINED = 0
RES_COMPLETE = 1
RES_PENDING = 2
RES_NEED_FULL = 3

CTX_CACHED_TILE = 0
CTX_REGIONAL = 2
CTX_EVAL_BASE = 3
CTX_STAND_BASE = 19

RF_HAS_CREATURE = 1 << 0
RF_DANGER_PENALTY = 1 << 1
RF_TRAFFIC_PENALTY = 1 << 2
RF_GRAPH_CACHED = 1 << 3
RF_RECORD_METRICS = 1 << 4
RF_DYN_ZERO = 1 << 5
RF_DYN_CACHED = 1 << 6

ROUTE_OFFSET = pathfinding_launch.HEADER_BYTES
REG_PATH_OFFSET = ROUTE_OFFSET + pathfinding_launch.ROUTE_BYTES
PAYLOAD_OFFSET = REG_PATH_OFFSET + pathfinding_launch.REG_PATH_BYTES

EDGE_STRUCT = struct.Struct('<ii17b3B')
REGION_STATIC_SIZE = 16 + 18 * EDGE_STRUCT.size
REGION_DYN_STRUCT = struct.Struct('<ii')


def pack_region_static(x, y, z, edges, param=0):
    buf = bytearray(struct.pack('<iiiI', x, y, z, param))
    for i in range(18):
        if i < len(edges):
            cost, dest, clr = edges[i]
            arr = [0] * 17
            for k, v in clr.items():
                arr[k] = v
            buf += EDGE_STRUCT.pack(cost, dest, *arr, 0, 0, 0)
        else:
            buf += EDGE_STRUCT.pack(0, 0, *([0] * 17), 0, 0, 0)
    assert len(buf) == REGION_STATIC_SIZE
    return bytes(buf)


def set_u32(mm, word_idx, val):
    struct.pack_into('<I', mm, word_idx * 4, val & 0xffffffff)


def set_i32(mm, word_idx, val):
    struct.pack_into('<i', mm, word_idx * 4, val)


def get_u32(mm, word_idx):
    return struct.unpack_from('<I', mm, word_idx * 4)[0]


def get_i32(mm, word_idx):
    return struct.unpack_from('<i', mm, word_idx * 4)[0]


def send_request(mm, wake_path, seq):
    set_u32(mm, W_REQUEST, seq)
    if wake_path is not None:
        with wake_path.open('r+b', buffering=0) as wf:
            wf.seek(20)
            wf.write(struct.pack('<I', seq))
    deadline = time.monotonic() + 2.0
    while get_u32(mm, W_REPLY) != seq:
        if time.monotonic() >= deadline:
            raise TimeoutError(f'worker timed out waiting for reply {seq}')
        time.sleep(0.0005)


class PathfindingPolicyTests(unittest.TestCase):
    def _meta(self):
        return {
            'source_sha256': pathfinding_launch.SOURCE,
            'origin': 'menu_action_bridge',
            'resident_world': True,
            'native_render': True,
            'rts_controls_mode': '1',
            'navigation_performance': False,
        }

    def test_policy_modes_and_validation(self):
        meta = self._meta()
        self.assertIsNone(pathfinding_launch.policy(meta, {'MNM_NATIVE_PATHFINDING': '0'}))
        if pathfinding_launch.supported(meta, {}):
            self.assertEqual(pathfinding_launch.policy(meta, {'MNM_NATIVE_PATHFINDING': 'auto'}).mode, 2)
            self.assertEqual(pathfinding_launch.policy(meta, {'MNM_NATIVE_PATHFINDING': '1'}).mode, 2)
            self.assertEqual(pathfinding_launch.policy(meta, {'MNM_NATIVE_PATHFINDING': 'shadow'}).mode, 1)
            # Ordinary route public default defers when native pathfinding is active.
            ometa = dict(meta, rts_controls=True, navigation_performance_stages=False)
            self.assertIsNone(ordinary_route_launch.selection(
                ometa, {ordinary_route_launch.PUBLIC: '1', 'MNM_NATIVE_PATHFINDING': 'auto'}))
            self.assertIsNone(ordinary_route_launch.selection(
                ometa, {ordinary_route_launch.PUBLIC: '1', 'MNM_NATIVE_PATHFINDING': '1'}))
            self.assertEqual(ordinary_route_launch.selection(
                ometa, {ordinary_route_launch.PUBLIC: '1', 'MNM_NATIVE_PATHFINDING': '0'}),
                ordinary_route_launch.AUTOMATIC_SLOT)
            # Explicit legacy MNM_ORDINARY_ROUTE=1 yields pathfinding auto.
            self.assertFalse(pathfinding_launch.supported(meta, {'MNM_ORDINARY_ROUTE': '1'}))
        with self.assertRaises(ValueError):
            pathfinding_launch.policy(meta, {'MNM_NATIVE_PATHFINDING': 'bogus'})
        with self.assertRaises(ValueError):
            pathfinding_launch.policy(meta, {'MNM_PATHFINDING_CHANNEL': '/tmp/x'})
        bad_meta = dict(meta, source_sha256='0' * 64)
        self.assertIsNone(pathfinding_launch.policy(bad_meta, {'MNM_NATIVE_PATHFINDING': 'auto'}))
        with self.assertRaises(ValueError):
            pathfinding_launch.policy(bad_meta, {'MNM_NATIVE_PATHFINDING': '1'})


@unittest.skipUnless(WORKER.is_file(), 'mnm-pathfinding-worker not built')
class PathfindingWorkerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.channel = self.root / 'pathfinding-v1.bin'
        self.wake = self.root / 'pathfinding-v1.bin.request-wake-v1'
        with self.channel.open('wb') as f:
            f.write(pathfinding_launch.header(2))
            f.truncate(pathfinding_launch.SIZE)
        self.wake.write_bytes(pathfinding_launch.WAKE_HEADER)
        self.proc = subprocess.Popen(
            [str(WORKER), str(self.channel), str(os.getpid()), str(self.wake)],
            stdin=subprocess.DEVNULL,
        )
        self.fd = self.channel.open('r+b', buffering=0)
        self.mm = mmap.mmap(self.fd.fileno(), pathfinding_launch.SIZE)
        deadline = time.monotonic() + 2.0
        while get_u32(self.mm, W_READY) != 1:
            if time.monotonic() >= deadline or self.proc.poll() is not None:
                self.fail('worker did not publish ready=1')
            time.sleep(0.002)
        self.seq = 0

    def tearDown(self):
        self.mm.close()
        self.fd.close()
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=2)
        self.tmp.cleanup()

    def _next(self):
        self.seq += 1
        send_request(self.mm, self.wake, self.seq)

    def test_bad_magic_rejected(self):
        bad = self.root / 'bad.bin'
        with bad.open('wb') as f:
            f.write(struct.pack('<8I', 0xdeadbeef, 1, pathfinding_launch.SIZE, 2, 0, 0, 0, 0))
            f.truncate(pathfinding_launch.SIZE)
        res = subprocess.run([str(WORKER), str(bad), str(os.getpid())], capture_output=True)
        self.assertNotEqual(res.returncode, 0)

    def test_regional_and_eval_regional_multi_tick_and_metrics(self):
        # 5-region diamond graph:
        # 0 (0,0,0) -> 1 (cost 10, danger 50) -> 4 (cost 10)  [short but dangerous]
        # 0 (0,0,0) -> 2 (cost 15, danger 0)  -> 3 (cost 15, danger 0) -> 4 (cost 15) [safe]
        clr = {0: 1, 1: 4}  # passable for move_08=1, move_0c=2
        regs = [
            pack_region_static(0, 0, 0, [(10, 1, clr), (15, 2, clr)]),
            pack_region_static(5, 0, 0, [(10, 4, clr)]),
            pack_region_static(0, 5, 0, [(15, 3, clr)]),
            pack_region_static(5, 5, 0, [(15, 4, clr)]),
            pack_region_static(10, 5, 0, []),
        ]
        static_blob = b''.join(regs)
        dyn_blob = b''.join([
            REGION_DYN_STRUCT.pack(0, 0),
            REGION_DYN_STRUCT.pack(50, 0),
            REGION_DYN_STRUCT.pack(0, 0),
            REGION_DYN_STRUCT.pack(0, 0),
            REGION_DYN_STRUCT.pack(0, 0),
        ])

        # 1) Regional search WITH danger penalty -> takes safe 0->2->3->4 path.
        payload = static_blob + dyn_blob
        self.mm[PAYLOAD_OFFSET:PAYLOAD_OFFSET + len(payload)] = payload
        set_u32(self.mm, W_OP, OP_REGIONAL)
        set_u32(self.mm, W_CTX, CTX_REGIONAL)
        set_u32(self.mm, W_INIT, 1)
        set_i32(self.mm, W_BUDGET, 100)
        set_u32(self.mm, W_PAYLOAD_BYTES, len(payload))
        set_i32(self.mm, W_DIM_X, 64)
        set_i32(self.mm, W_DIM_Y, 64)
        set_i32(self.mm, W_DIM_Z, 8)
        set_i32(self.mm, W_START_REGION, 0)
        set_i32(self.mm, W_END_REGION, 4)
        set_u32(self.mm, W_REGION_COUNT, 5)
        set_u32(self.mm, W_GRAPH_GEN, 1)
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_DANGER_PENALTY)
        set_i32(self.mm, W_MOVE_08, 1)
        set_i32(self.mm, W_MOVE_0C, 2)
        set_i32(self.mm, W_MOVE_44, 0)
        set_u32(self.mm, W_MOVE_104, 0)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_COMPLETE)
        self.assertEqual(get_u32(self.mm, W_REG_REACHED), 1)
        self.assertEqual(get_u32(self.mm, W_REG_PATH_LEN), 4)
        path = list(struct.unpack_from('<5i', self.mm, REG_PATH_OFFSET))
        self.assertEqual(path, [0, 2, 3, 4, -1])

        # 2) Eval regional search WITHOUT danger penalty (cached graph!) -> takes 0->1->4
        #    and returns reverse chain [4, 1, 0] in payload with acc_cost=20, acc_danger=50.
        self.mm[PAYLOAD_OFFSET:PAYLOAD_OFFSET + len(dyn_blob)] = dyn_blob
        set_u32(self.mm, W_OP, OP_EVAL_REGIONAL)
        set_u32(self.mm, W_CTX, CTX_EVAL_BASE + 0)
        set_u32(self.mm, W_INIT, 1)
        set_i32(self.mm, W_BUDGET, 100)
        set_u32(self.mm, W_PAYLOAD_BYTES, len(dyn_blob))
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_GRAPH_CACHED | RF_RECORD_METRICS)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_COMPLETE)
        self.assertEqual(get_u32(self.mm, W_REG_REACHED), 1)
        self.assertEqual(get_u32(self.mm, W_REG_PATH_LEN), 3)
        self.assertEqual(get_i32(self.mm, W_REG_BEST_COST), 20)
        self.assertEqual(get_i32(self.mm, W_REG_BEST_DANGER), 50)
        rev_chain = list(struct.unpack_from('<3i', self.mm, PAYLOAD_OFFSET))
        self.assertEqual(rev_chain, [4, 1, 0])

        # 3) Multi-tick PENDING continuation across two simultaneous eval slots (slot 1 & slot 15).
        self.mm[PAYLOAD_OFFSET:PAYLOAD_OFFSET + len(dyn_blob)] = dyn_blob
        set_u32(self.mm, W_CTX, CTX_EVAL_BASE + 1)
        set_u32(self.mm, W_INIT, 1)
        set_i32(self.mm, W_BUDGET, 1)
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_DANGER_PENALTY | RF_GRAPH_CACHED | RF_RECORD_METRICS)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_PENDING)
        self.assertEqual(get_u32(self.mm, W_INIT_OUT), 0)
        self.assertEqual(get_i32(self.mm, W_REM_BUDGET), 0)

        # Interleave slot 15 without clobbering slot 1!
        self.mm[PAYLOAD_OFFSET:PAYLOAD_OFFSET + len(dyn_blob)] = dyn_blob
        set_u32(self.mm, W_CTX, CTX_EVAL_BASE + 15)
        set_u32(self.mm, W_INIT, 1)
        set_i32(self.mm, W_BUDGET, 100)
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_GRAPH_CACHED | RF_RECORD_METRICS)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_COMPLETE)
        self.assertEqual(get_i32(self.mm, W_REG_BEST_COST), 20)

        # Resume slot 1 -> must finish 0->2->3->4 with acc_cost=45, acc_danger=0!
        self.mm[PAYLOAD_OFFSET:PAYLOAD_OFFSET + len(dyn_blob)] = dyn_blob
        set_u32(self.mm, W_CTX, CTX_EVAL_BASE + 1)
        set_u32(self.mm, W_INIT, 0)
        set_i32(self.mm, W_BUDGET, 100)
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_DANGER_PENALTY | RF_GRAPH_CACHED | RF_RECORD_METRICS)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_COMPLETE)
        self.assertEqual(get_u32(self.mm, W_INIT_OUT), 1)
        self.assertEqual(get_u32(self.mm, W_REG_REACHED), 1)
        self.assertEqual(get_i32(self.mm, W_REG_BEST_COST), 45)
        self.assertEqual(get_i32(self.mm, W_REG_BEST_DANGER), 0)
        rev_chain2 = list(struct.unpack_from('<4i', self.mm, PAYLOAD_OFFSET))
        self.assertEqual(rev_chain2, [4, 3, 2, 0])

        # 4) Zero-payload dynamic cache reuse (MNM_PF_RF_DYN_CACHED) & DYN_ZERO.
        set_u32(self.mm, W_CTX, CTX_EVAL_BASE + 2)
        set_u32(self.mm, W_INIT, 1)
        set_i32(self.mm, W_BUDGET, 100)
        set_u32(self.mm, W_PAYLOAD_BYTES, 0)
        set_u32(self.mm, W_GRAPH_GEN, 1)
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_DANGER_PENALTY | RF_GRAPH_CACHED | RF_DYN_CACHED | RF_RECORD_METRICS)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_COMPLETE)
        self.assertEqual(get_i32(self.mm, W_REG_BEST_COST), 45)
        self.assertEqual(get_i32(self.mm, W_REG_BEST_DANGER), 0)

        set_u32(self.mm, W_OP, OP_REGIONAL)
        set_u32(self.mm, W_CTX, CTX_REGIONAL)
        set_u32(self.mm, W_INIT, 1)
        set_u32(self.mm, W_PAYLOAD_BYTES, 0)
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_GRAPH_CACHED | RF_DYN_ZERO)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_COMPLETE)
        self.assertEqual(list(struct.unpack_from('<4i', self.mm, REG_PATH_OFFSET)), [0, 1, 4, -1])

        # 5) Mismatched graph_generation declines cleanly.
        self.mm[PAYLOAD_OFFSET:PAYLOAD_OFFSET + len(dyn_blob)] = dyn_blob
        set_u32(self.mm, W_PAYLOAD_BYTES, len(dyn_blob))
        set_u32(self.mm, W_INIT, 1)
        set_u32(self.mm, W_GRAPH_GEN, 999)
        set_u32(self.mm, W_REG_FLAGS, RF_HAS_CREATURE | RF_GRAPH_CACHED)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_DECLINED)

    def test_stand_search_declines_bad_wire(self):
        # Out-of-range context_id for OP_STAND_SEARCH declines cleanly.
        set_u32(self.mm, W_OP, OP_STAND_SEARCH)
        set_u32(self.mm, W_CTX, CTX_STAND_BASE + 16)
        set_u32(self.mm, W_INIT, 1)
        set_u32(self.mm, W_PAYLOAD_BYTES, 16)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_DECLINED)

        # Truncated payload for OP_STAND_SEARCH / OP_STAND_LOS declines cleanly.
        for op in (OP_STAND_SEARCH, OP_STAND_LOS):
            set_u32(self.mm, W_OP, op)
            set_u32(self.mm, W_CTX, CTX_STAND_BASE)
            set_u32(self.mm, W_INIT, 1)
            set_i32(self.mm, W_DIM_X, 16)
            set_i32(self.mm, W_DIM_Y, 16)
            set_i32(self.mm, W_DIM_Z, 8)
            set_i32(self.mm, W_PLANE_STRIDE, 256)
            set_u32(self.mm, W_TERRAIN_COUNT, 4)
            set_u32(self.mm, W_PAYLOAD_BYTES, 128)
            self._next()
            self.assertEqual(get_u32(self.mm, W_RESULT), RES_DECLINED)

        # Oversized payload_bytes declines cleanly without crashing worker.
        set_u32(self.mm, W_OP, OP_STAND_SEARCH)
        set_u32(self.mm, W_CTX, CTX_STAND_BASE)
        set_u32(self.mm, W_PAYLOAD_BYTES, pathfinding_launch.PAYLOAD_CAP + 64)
        self._next()
        self.assertEqual(get_u32(self.mm, W_RESULT), RES_DECLINED)


if __name__ == '__main__':
    unittest.main()
