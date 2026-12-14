"""Run the same pointer-verified Crocodile orders with either route provider."""
import argparse
import importlib.util
import json
from pathlib import Path
import struct
import sys
import time

TOOLS = Path.cwd() / 'tools'
sys.path.insert(0, str(TOOLS))
from campaign_gameplay import creatures, read_rows
from campaign_input_admission import fresh_hover
from navigation_production import picker_prefix

spec = importlib.util.spec_from_file_location('capture_native_combat', TOOLS / 'capture-native-combat.py')
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)


def coords(actor):
    return [actor[axis] for axis in 'xyz']


def world_counter(path):
    raw = path.read_bytes()
    if len(raw) == 32 and raw == path.read_bytes():
        row = struct.unpack('<8I', raw)
        if row[:4] == (0x474d4e4d, 0x31535046, 1, 32) and not row[4] & 1 and row[7] == 1:
            return row[5:7]
    raise ValueError('Unstable advancing World counter')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--seconds', required=True, type=int)
    args = parser.parse_args()
    inputs = helper.PrivateInput(args.output)
    inputs.db.execute('CREATE TABLE scenario(key TEXT PRIMARY KEY,value TEXT)')
    inputs.db.commit()

    def mark(key, value):
        inputs.db.execute('INSERT OR REPLACE INTO scenario VALUES (?,?)', (key, json.dumps(value)))
        inputs.db.commit()
        print(key, json.dumps(value), flush=True)

    def menu(number):
        helper.wait_for(lambda: inputs.state().get('menu', [0]*4)[2:4] == [number, 1], 130, f'menu {number}')

    try:
        menu(3)
        session = Path(inputs.state()['session'])
        gameplay = session / 'gameplay-events.bin'
        picker = session / 'input-admission.bin'
        clock = session / 'channel.bin.gameplay'
        route = session / 'ordinary-route.bin'

        def actor():
            row = creatures(read_rows(gameplay)).get(9)
            if row and row['type'] == 17 and row['owner'] == 1 and row['active'] and row['health'] > 0:
                return row
            raise ValueError('No living player Crocodile in saved slot 9')

        def header():
            if not route.exists():
                return None
            with route.open('rb') as stream:
                return struct.unpack('<32I', stream.read(128))

        inputs.send('click', x=550, y=540)
        menu(12)
        inputs.key(0xff50)
        inputs.key(0xff0d)
        helper.wait_for(actor, 60, 'saved Crocodile')
        inputs.send('click', x=550, y=400)
        helper.wait_for(lambda: coords(actor()) == [79, 25, 6], 8, 'Crocodile at the selection cell')
        rows = helper.wait_for(lambda: picker_prefix(picker), 5, 'original picker')
        after = rows[-1]['sequence']
        inputs.send('point', x=714, y=370, settle_ms=100)

        def pick():
            rows = picker_prefix(picker)
            callbacks = [row for row in rows if row['sequence'] > after and row['kind'] == 3]
            if callbacks:
                sample = fresh_hover(rows, callbacks[-1]['mouse'], after)
                if sample and sample['hit_class'] == 2 and sample['ground'] == coords(actor()):
                    return sample
            return None

        mark('selection', helper.wait_for(pick, 4, 'original creature hit at the Crocodile cell'))
        inputs.send('click', x=714, y=370, button=1, settle_ms=100)
        inputs.key(ord('v'))
        inputs.send('wait', seconds=1)
        first = helper.wait_for(lambda: world_counter(clock), 2, 'measurement counter')
        start_ns = time.monotonic_ns()
        steps = []
        for x, y, target in (
                (820, 365, [78, 30, 6]),
                (235, 270, [85, 24, 8]),
                (642, 248, [82, 30, 7]),
                (820, 365, [78, 30, 6]),
                (770, 570, [74, 25, 4]),
                (820, 365, [78, 30, 6])):
            start = actor()
            before = header()
            inputs.send('ground-move', x=x, y=y, ground=target)
            receipt = json.loads(inputs.db.execute('SELECT result FROM commands ORDER BY id DESC LIMIT 1').fetchone()[0])
            for _ in range(2):
                inputs.send('wait', seconds=4)
            rows = read_rows(gameplay)
            end = actor()
            positions = [list(row[9:12]) for row in rows[receipt['ground_hover']['gameplay_sequence']:]
                         if row[1] == 1 and row[4] == 9 and row[7]]
            timeline = [position for index, position in enumerate(positions)
                        if not index or position != positions[index-1]]
            steps.append(dict(start=start, goal=target, end=end, movement=timeline,
                              picker=receipt['ground_hover'], channel_before=before, channel_after=header()))
            mark('steps', steps)
        last = helper.wait_for(lambda: world_counter(clock), 2, 'final measurement counter')
        elapsed = time.monotonic_ns() - start_ns
        if first[0] != last[0] or first[1] >= last[1]:
            raise ValueError('The measured World epoch or counter changed unexpectedly')
        mark('cadence', dict(initial=first, final=last, elapsed_ns=elapsed,
                             updates=last[1]-first[1], hz=(last[1]-first[1])*1e9/elapsed))
        mark('complete', True)
    finally:
        if not inputs.state().get('complete'):
            inputs.send('finish')


if __name__ == '__main__':
    main()
