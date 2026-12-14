#!/usr/bin/env python3
"""Check one original route substitution and match it to attributed melee."""
import argparse
from pathlib import Path
import hashlib
import json
import struct
import tempfile
from campaign_gameplay import read_rows,signed
from combat_decisions import decode_decisions
from combat_live import decode_live, fnv
from coverage_evidence import Reader


def position(actor, prefix=''):
    return [actor[prefix+k] for k in ('x', 'y', 'z')]


def artifact_reader(capture, reader):
    records = {Path(path).name: details for path, details in capture['artifacts'].items()}

    def read(name):
        entry = records[name]
        payload = reader.read_bytes(entry['record'])
        if len(payload) != entry['bytes'] or hashlib.sha256(payload).hexdigest() != entry['sha256']:
            raise ValueError(f'Capture artifact identity mismatch: {name}')
        return payload

    return read


def analyze(read, scratch):
    raw = read('combat-route-trial.bin')
    record=struct.unpack('<32I',raw)
    if fnv(raw[:124]) != record[31]:
        raise ValueError('Invalid trial witness checksum')
    goal=list(record[14:17])
    counts=list(record[17:22])
    if record[0] == 0:
        return dict(success=False, reason='No matching original call accepted the guarded substitution',
                    guard_counts=counts)
    if record[0] != 0x31525443 or any(record[22:31]) or counts[-1] != 1 or counts != sorted(counts, reverse=True):
        raise ValueError('Invalid one-shot witness')
    slot,target,tick,world,epoch,generation,target_generation,order=record[1:9]
    original_args=list(record[9:14])
    if original_args[:3] == goal:
        raise ValueError('The requested route coordinates were unchanged')
    trace_bytes=read('combat-trace.bin')
    d=decode_decisions(read('combat-decisions.bin'), trace_bytes)
    l=decode_live(read('combat-live.bin'), read('combat-live-world.bin'))
    request,= (event for event in d['events'] if (event['kind'],event['slot'],event['world'],event['tick'])
               == (1,slot,world,tick) and event['arguments']==[*goal,*original_args[3:]])
    returned,= (event for event in d['events'] if event['kind']==2 and event['pair']==request['pair'])
    accepted,= (event for event in l['records'] if (event['kind'],event['slot'],event['order'],event['target'])
                ==(4,slot,order,target) and event['tick']<=tick)
    if (accepted['epoch'],accepted['generation'],accepted['target_generation'])!=(epoch,generation,target_generation):
        raise ValueError('Accepted order identity differs from the route application')
    if (request['target'],returned['target'])!=(target,target):
        raise ValueError('Original call/return changed enemy slot')
    frames=d['trace']['frames']
    if not request['post_sequence']:
        raise ValueError('No sampled original post-World for the substituted request')
    post=frames[request['post_sequence']-1:]
    live_by_frame={e['main_sequence']:e for e in l['records'] if e['kind']==1 and e['main_sequence']}
    same=[]
    for frame in post:
        e=live_by_frame.get(frame['sequence'])
        if not e or (e['epoch'],e['generation'],e['target_generation'],e['order'],e['target'],e['pending'])!=(
                epoch,generation,target_generation,order,target,0):
            break
        a=frame['actors'][slot]
        if a['target']!=target or a['behavior']!=3:break
        same.append((frame,a))
    arrivals=[(f,a) for f,a in same if position(a)==goal]
    gameplay = scratch / 'gameplay-events.bin'
    gameplay.write_bytes(read(gameplay.name))
    melee = read_rows(gameplay, complete=True)
    hits=[]
    same_frames = {frame['sequence'] for frame, _ in same}
    for frame,actor in arrivals:
        previous=frames[frame['sequence']-2]
        if previous['sequence'] not in same_frames or position(previous['actors'][slot]) != goal:
            continue
        for hit in melee:
            if (hit[1],hit[2],hit[4],hit[5],hit[6],hit[8])!=(2,frame['thread'],slot,actor['type'],actor['owner'],target):
                continue
            if not previous['milliseconds'] <= hit[3] <= frame['milliseconds']:
                continue
            if not hit[13] or signed(hit[11]) <= 0 or signed(hit[12]) >= signed(hit[11]):
                continue
            # Associate the positive original melee callback with the sampled
            # fighting tile and unchanged observed lifetime/order.
            # The original melee callback can consume the engagement flag
            # before the post-update snapshot. The callback supplies attribution.
            if actor['action'] == 10:
                hits.append(dict(frame=frame['sequence'], tick=frame['tick'],
                                 actor_position=position(actor), row=list(hit)))
    return dict(success=returned['result'] in (1,2) and bool(hits),
                guard_counts=counts, supplied_tile=goal, original_arguments=original_args,
                witnessed_arguments=request['arguments'], original_result=returned['result'],
                original_route_destination=position(returned['actor'],'destination_'),
                original_route_count=returned['actor']['route_count'], source_order=order,
                accepted_attack=dict(sequence=accepted['sequence'],tick=accepted['tick'],slot=slot,target=target,
                                     epoch=epoch,generation=generation,target_generation=target_generation),
                request=dict(tick=tick,world=world,pair=request['pair'],post_sequence=request['post_sequence']),
                same_order_combat_frames=len(same), first_arrival=arrivals[0][0]['sequence'] if arrivals else None,
                first_arrival_tick=arrivals[0][0]['tick'] if arrivals else None, attributed_melee_at_tile=hits,
                same_order_movement_positions=list(dict.fromkeys(tuple(position(a)) for f,a in same)))


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    reader = Reader(root)
    try:
        capture = reader.json(args.capture.resolve())
        if not (capture['success'] and capture['original_unchanged'] and capture['sources_stable']):
            raise ValueError('Acquisition lacks original-input or source stability')
        with tempfile.TemporaryDirectory(prefix='route-application-', dir=root / 'working') as scratch:
            result = analyze(artifact_reader(capture, reader), Path(scratch))
        print(json.dumps(result, indent=2))
        return 0 if result['success'] else 1
    finally:
        reader.close()


if __name__ == '__main__':
    raise SystemExit(main())
