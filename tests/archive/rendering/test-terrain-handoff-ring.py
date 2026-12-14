#!/usr/bin/env python3
"""Check ring reuse, immutable slot ownership and producer/worker failure."""
import importlib.util
import json
import mmap
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import live_terrain_handoff as handoff

spec=importlib.util.spec_from_file_location('terrain_records', Path(__file__).with_name('test-live-terrain-handoff.py'))
fixture=importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)


def initialize(channel):
    with channel.open('xb') as out:
        out.truncate(handoff.RING_BYTES)
        out.write(struct.pack('<8sII',b'MNMTR001',handoff.RING_BYTES,handoff.RING_STRIDE))


def get(channel,offset):
    return struct.unpack_from('<I',channel,offset)[0]


def put(channel,offset,value):
    struct.pack_into('<I',channel,offset,value)


def await_value(predicate):
    deadline=time.monotonic()+5
    while not predicate():
        assert time.monotonic()<deadline,'Ring consumer did not advance'
        time.sleep(.002)


def queue(worker,root):
    channel=root/'channel.bin'
    initialize(channel)
    old=fixture.cell()*32
    new=fixture.cell(definition=0,flags=0x1180,state=0x80)+old[12:]
    records=[fixture.record(2,1,1,old)]
    for index in range(1,65):
        before,after=(old,new) if index%2 else (new,old)
        records.append(fixture.record(4,index+1,1,after,before))
    records.extend([fixture.released(66,1),fixture.record(3,67,2,old)])
    capture=root/'capture.bin'
    with channel.open('r+b') as source, mmap.mmap(source.fileno(),0) as shared, \
         (root/'native.log').open('w+b') as log, subprocess.Popen(
             [worker,'--ring',channel,capture,'--navigation'],stdout=log,stderr=subprocess.STDOUT) as process:
        try:
            await_value(lambda:get(shared,28)==1)
            put(shared,24,1)
            for i,record in enumerate(records):
                await_value(lambda:i-get(shared,20)<4)
                address=handoff.RING_HEADER+(i%4)*handoff.RING_STRIDE
                shared[address:address+len(record)]=record
                if i==0:
                    time.sleep(.03)
                    assert get(shared,20)==0,'Slot read before publication'
                put(shared,16,i+1)
                if i in (0,1,65,66):
                    await_value(lambda:get(shared,20)==i+1)
                    projection=root/'navigation.bin'
                    if i==65:
                        assert not projection.exists()
                    else:
                        data=projection.read_bytes()
                        assert struct.unpack_from('<4s3I',data)==(
                            b'TNV1',i+1,2 if i==66 else 1,1 if i==1 else 0)
                        assert struct.unpack_from('<2I',data,32)==(
                            0x11000000 if i==1 else 1,0x80 if i==1 else 0x4000)
            await_value(lambda:get(shared,20)==len(records))
            process.send_signal(signal.SIGTERM)
            assert process.wait(timeout=5)==0
            assert capture.read_bytes()==b''.join(records[:32])
            log.seek(0)
            rows=[json.loads(line) for line in log.read().splitlines()]
            assert rows[-2]['revision']==64 and rows[-1]['generation']==2
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()


def refusal(worker,directory,reason):
    directory.mkdir()
    path=directory/'channel.bin'
    initialize(path)
    with path.open('r+b') as source, mmap.mmap(source.fileno(),0) as channel:
        put(channel,24,3 if reason=='overrun' else 1)
        if reason=='malformed':
            put(channel,16,1)
        process=subprocess.run([worker,'--ring',path],capture_output=True,timeout=5)
        assert process.returncode==1 and get(channel,28)==2
        assert reason.encode() in process.stderr if reason=='overrun' else b'extent' in process.stderr


def stopped_worker_fails_open(worker,directory,stop_signal):
    directory.mkdir()
    path=directory/'channel.bin'
    initialize(path)
    (directory/handoff.WORKER).symlink_to(worker)
    with path.open('r+b') as source, mmap.mmap(source.fileno(),0) as channel:
        with handoff.supervise_ring(directory,{}):
            await_value(lambda:get(channel,28)==1)
            put(channel,24,1)
            matches=[]
            for proc in Path('/proc').iterdir():
                if not proc.name.isdecimal(): continue
                try:
                    argv=(proc/'cmdline').read_bytes().split(b'\0')
                except OSError:
                    continue
                if argv[:3]==[bytes(directory/handoff.WORKER),b'--ring',bytes(path)]:
                    matches.append(int(proc.name))
            assert len(matches)==1
            os.kill(matches[0],stop_signal)
            await_value(lambda:get(channel,28)==2)


def main():
    worker=Path(sys.argv[1]).resolve()
    output=Path(sys.argv[2]).resolve()
    with tempfile.TemporaryDirectory(dir=output) as name:
        directory=Path(name)
        queue(worker,directory)
        refusal(worker,directory/'overrun','overrun')
        refusal(worker,directory/'malformed','malformed')
        stopped_worker_fails_open(worker,directory/'worker-loss',signal.SIGKILL)
        stopped_worker_fails_open(worker,directory/'worker-clean-exit',signal.SIGTERM)
    print(json.dumps(dict(success=True,records=67,edit_revisions=64,one_unpublished_slot_ignored=True,
                          capture_records=32,refusals=2,navigation_projection=True,worker_loss_survives=True,
                          unexpected_clean_exit_survives=True)))


if __name__=='__main__':
    main()
