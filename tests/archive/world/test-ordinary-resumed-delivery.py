#!/usr/bin/env python3
"""Drive v2 pending, terminal and stale reply paths on the retained reachable World."""
import argparse
import importlib.util
import json
import mmap
import os
from pathlib import Path
import struct
import subprocess
import tempfile

SPEC = importlib.util.spec_from_file_location('worker_fixture', Path(__file__).with_name('test-ordinary-route-worker.py'))
fixture = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fixture)


def exercise(binary, world):
    with tempfile.NamedTemporaryFile() as stream:
        stream.write(fixture.header(5,0,2))
        stream.truncate(fixture.SIZE)
        stream.flush()
        with mmap.mmap(stream.fileno(),fixture.SIZE) as channel:
            worker = subprocess.Popen([str(binary),stream.name,str(os.getpid())])
            try:
                fixture.wait(channel,4,1,worker)

                def request(ticket, init, pred, tick, budget, key=(1,1,3,4), changed_goal=False):
                    snapshot = bytearray(world)
                    struct.pack_into('<I',snapshot,32,budget)
                    if changed_goal:
                        struct.pack_into('<I',snapshot,40,62)
                    channel[652:652+len(snapshot)] = snapshot
                    struct.pack_into('<8I',channel,28,len(snapshot),*key,tick,budget,fixture.fnv(snapshot))
                    struct.pack_into('<2I',channel,76,init,pred)
                    struct.pack_into('<I',channel,20,ticket)
                    fixture.wait(channel,6,ticket,worker)
                    reply = fixture.HEADER.unpack_from(channel)
                    return (reply[15],reply[16],reply[21],reply[22])

                assert request(1,0,1,11,53)==(0,0,0,0)
                assert request(2,1,0,12,3)[:2]==(2,0)
                # The last expansion at the first stop is retried on the next slice.
                assert request(3,0,2,13,53)==(1,48,13063,0)
                assert request(4,0,2,14,53)==(0,0,0,0)
                assert request(5,1,0,15,3)[:2]==(2,0)
                assert request(6,0,5,16,53,key=(2,1,3,4))==(0,0,0,0)
                assert request(7,1,0,17,3)[:2]==(2,0)
                assert request(8,0,7,17,53)==(0,0,0,0)
                assert request(9,1,0,19,3)[:2]==(2,0)
                assert request(10,0,9,20,53,changed_goal=True)==(0,0,0,0)
                assert request(11,1,0,21,53)==(1,46,13063,0)
            finally:
                worker.terminate()
                worker.wait(timeout=5)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('worker',type=Path,nargs='+')
    parser.add_argument('--report',type=Path,required=True)
    args = parser.parse_args()
    _, world = next(fixture.cases(args.report))
    for binary in args.worker:
        exercise(binary.resolve(strict=True),world)
    print(json.dumps(dict(success=True,workers=len(args.worker),requests=11)))


if __name__=='__main__':
    main()
