#!/usr/bin/env python3
"""Drive the native terrain cache with independently encoded V1 records."""
import json
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time


def record(kind, sequence, generation, after, before=b'', label=b'Celtic\\Forest'):
    width, height, layers = 4, 4, 2
    offsets = struct.pack('<6I', 0, 4, 8, 12, 0, 16)
    catalog = bytes(88) + struct.pack('<88B', *([0]*80+[16]+[0]*7))
    length = 64+256+len(offsets)+len(catalog)+len(before)+len(after)+8
    header = b'MNMTH001'+struct.pack('<14I', 1, length, sequence, generation, kind,
                                      width, height, layers, 2, len(label), 19, len(before), 0, 0)
    return (header + label.ljust(256, b'\0') + offsets + catalog + before + after +
            struct.pack('<2I', sequence, length))


def released(sequence,generation):
    return (b'MNMTH001'+struct.pack('<14I',1,72,sequence,generation,7,0,0,0,0,0,19,0,0,0)
            +struct.pack('<2I',sequence,72))


def cell(definition=1, flags=0, state=0x4001):
    return struct.pack('<6H', definition, 0xffff, 0xffff, 0xffff, flags, state)


def run(worker, path, data):
    path.write_bytes(data)
    return subprocess.run([worker, path], capture_output=True, text=True, timeout=10)


def main():
    worker = Path(sys.argv[1]).resolve()
    output = Path(sys.argv[2]).resolve()
    output.mkdir(exist_ok=True)
    raw = cell()*32
    geometry = cell(state=1)*16+cell()*16
    edited = geometry[:12] + cell(definition=0, flags=0x80, state=0) + geometry[24:]
    base = record(1, 1, 1, geometry, raw)
    initialized = record(2, 2, 1, geometry)
    edit = record(4, 3, 1, edited, geometry)
    release = released(4,1)
    restored = record(3, 5, 2, geometry, label=b'Celtic\\Plains')
    with tempfile.TemporaryDirectory(dir=output) as directory:
        path = Path(directory)/'journal.bin'
        case = run(worker, path, base+initialized+edit+release+restored)
        case.check_returncode()
        rows = [json.loads(line) for line in case.stdout.splitlines()]
        assert [(r['kind'], r['generation'], r['revision']) for r in rows] == [
            (1, 1, 0), (2, 1, 0), (4, 1, 1), (7, 1, 1), (3, 2, 0)]
        assert rows[0]['changed_cells'] == 16 and rows[2]['changed_cells'] == 1
        assert rows[2]['preceding_terrain_drift'] == 0 and rows[-1]['map_label'] == 'Celtic\\Plains'
        drifted = cell(definition=0,flags=0x80,state=0)+geometry[12:]
        case = run(worker, path, base+initialized+record(5,3,1,edited,drifted))
        case.check_returncode()
        assert json.loads(case.stdout.splitlines()[-1])['preceding_terrain_drift'] == 1

        wrong_offsets = bytearray(initialized)
        wrong_offsets[324] ^= 1
        invalid = {
            'wrong_geometry': record(1,1,1,raw,raw),
            'truncated_trailer': base+initialized[:-1],
            'wrong_offsets': base+wrong_offsets,
            'wrong_map': base+initialized+record(4,3,1,edited,geometry,b'other'),
            'late_edit': base+initialized+edit+release+record(4,5,1,edited,geometry),
            'wrong_release': base+initialized+released(3,2),
            'empty_edit': base+initialized+record(4,3,1,geometry,geometry),
            'too_many': bytes(base[:12]+struct.pack('<I',0xffffffff)+base[16:]),
            'definition': base+record(2,2,1,cell(definition=2)*32),
        }
        for name, data in invalid.items():
            result = run(worker,path,data)
            assert result.returncode==1, (name,result.stdout,result.stderr)

        path.unlink()
        with subprocess.Popen([worker,path,'--follow'], stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE,text=True) as process:
            try:
                with path.open('xb',buffering=0) as stream:
                    stream.write(base[:80])
                    time.sleep(.05)
                    stream.write(base[80:]+initialized+edit+release+restored)
                time.sleep(.1)
                process.send_signal(signal.SIGTERM)
                stdout,stderr=process.communicate(timeout=5)
                assert process.returncode==0 and len(stdout.splitlines())==5, stderr
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
    print(json.dumps(dict(success=True, records=5, prior_drift_cells=1, refusals=len(invalid))))


if __name__ == '__main__':
    main()
