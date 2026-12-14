#!/usr/bin/env python3
"""Accept only bounded loaded-map cadence/trajectory observations, not the storage journey."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from coverage_evidence import Reader, write_report

ROOT=Path(__file__).resolve().parents[1]
POLICY=['runtime/menu/campaign_ui_clock.h','runtime/menu/campaign_ui_policy.h',
        'runtime/menu/campaign_ui_entry.S','runtime/menu/campaign_observe.h',
        'runtime/menu/observer.c','tools/build-menu-observer.py']


def require(value, message):
    if not value:
        raise ValueError(message)


def rate(times, scale):
    require(len(times)>2 and times[-1]>times[0], 'Insufficient distinct timestamps')
    return scale*(len(times)-1)/(times[-1]-times[0])


def inspect(reader, parent_path, clock_path):
    parent=reader.json(parent_path);collector=parent['collector_report']
    require(collector['sources_unchanged'] and collector['private_wine_stopped'] and
            collector['original_manifest_verified_after'] and parent['input_save_unchanged'],
            'Source/input identity or owned shutdown failed')
    native=reader.json(parent['native_report_record']);trace=native['frame_trace']
    require(trace['schema']==4 and trace['enabled'] and int(native['completed'])==0, 'Expected UI-only frame trace')
    gui=[dict(zip(trace['gui_columns'],row)) for row in trace['gui_rows']]
    swaps=[row['time_us'] for row in gui if row['kind']==1 and row['draw_allowed'] and not row['paused']]
    end=swaps[-1];swaps=[v for v in swaps if v>=end-10000000]
    native_rows=[dict(zip(trace['columns'],r)) for r in trace['rows']]
    presents=sum(r['presents'] for r in native_rows if end-10000000<=r['begin_us']<=end)
    body=reader.read_bytes(clock_path);header=struct.unpack_from('<16I',body)
    require(header[:4]==(0x554d4e4d,0x31304349,1,64) and header[5]==8192 and
            len(body)==64+8192*64 and 0<header[4]<8192, 'Invalid/truncated/full clock trace')
    rows=[struct.unpack_from('<16I',body,64+i*64) for i in range(header[4])]
    # Normalize natural DWORD uptime wrap without assuming the host clock epoch.
    times=[0]
    for previous,current in zip(rows,rows[1:]):
        dt=(current[0]-previous[0])&0xffffffff
        require(dt<10000, 'Unexpected clock discontinuity')
        times.append(times[-1]+dt)
    selected=[(t,r) for t,r in zip(times,rows) if t>=times[-1]-10000]
    logic=[t for t,r in selected if r[1] in (1,3)]
    draws=[t for t,r in selected if r[1] in (1,2,3)]
    require(all(r[15]==50 for r in rows), 'Original period changed')
    trajectory=[];last=None;interpolated=0;extra=0
    for row in rows:
        if row[1] in (1,3):
            pose=(row[5],row[8],row[9],row[10],row[11])
            if not trajectory or pose!=trajectory[-1]:trajectory.append(pose)
            last=row
        elif row[1]==2:
            require(last is not None and row[2]==last[2] and row[13]==last[13] and row[5]==last[5],
                    'Extra draw advanced logic or authoritative travel')
            require(row[8:12]==last[8:12], 'Extra draw changed route/region')
            require(row[5]<=row[6]<=row[5]+4, 'Visual interpolation outside route step')
            interpolated+=int(row[5]>0 and row[6]!=row[5]);extra+=1
        else:
            raise ValueError('Unknown clock phase')
    return dict(parent_record=parent_path,parent_sha256=reader.digest(parent_path),
                native_record=parent['native_report_record'],native_sha256=reader.digest(parent['native_report_record']),
                clock_record=clock_path,clock_sha256=reader.digest(clock_path),
                display_fps=rate(swaps,1000000),display_window_seconds=(swaps[-1]-swaps[0])/1000000,
                logic_hz=rate(logic,1000),draw_hz=rate(draws,1000),source_presents=presents,
                world_generations=int(native['completed']),extra_draws=extra,interpolated_draws=interpolated,
                restoration_failures=header[8],restoration_checks=header[9],enabled=header[6],
                trajectory=trajectory,thread_ids=sorted({r[14] for r in rows}),
                collector_success=collector['success'],collector_error=collector.get('error'),
                sources=collector['sources'],save_sha256=parent['input_save']['sha256'])


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--before',required=True);p.add_argument('--after',required=True)
    p.add_argument('--before-clock',required=True);p.add_argument('--after-clock',required=True)
    p.add_argument('--report',required=True);a=p.parse_args()
    with Reader(ROOT) as reader:
        before=inspect(reader,a.before,a.before_clock);after=inspect(reader,a.after,a.after_clock)
    require(before['enabled']==0 and before['extra_draws']==0 and after['enabled']==1, 'Mode comparison failed')
    require(18<=before['display_fps']<=22 and 55<=after['display_fps']<=65, 'Map display cadence missed target')
    require(all(19<=v['logic_hz']<=21 for v in (before,after)), 'Map logic missed original cadence')
    require(after['display_fps']/before['display_fps']>2.5 and after['source_presents']>=500, 'No real present increase')
    require(before['trajectory']==after['trajectory'] and before['save_sha256']==after['save_sha256'], 'Authoritative trajectory changed')
    require(after['interpolated_draws']>=100 and after['restoration_checks']==after['extra_draws'] and
            after['restoration_failures']==0, 'Interpolation/restoration proof failed')
    sources={name:hashlib.sha256((ROOT/name).read_bytes()).hexdigest() for name in POLICY}
    require(all(after['sources'].get(name)==h for name,h in sources.items()), 'Candidate policy source drift')
    sources[str(Path(__file__).relative_to(ROOT))]=hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    for item in (before,after):item.pop('sources')
    report=dict(schema=1,success=True,kind='native_campaign_map_presentation',before=before,after=after,
                speedup=after['display_fps']/before['display_fps'],sources=sources,
                scope='One copied Ben.sav overhead map, no input, final10s eligible Qt swaps and adapter tick/pose trace on M1. Real additional map draws and walking interpolation; original20Hz authoritative trajectory. Broader in-mission storage journeys fail and are not accepted. No physical scanout, held-dialog, original-pixel, arbitrary-save, normal-Quit or full campaign claim.')
    digest=write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=True,sha256=digest,before_fps=before['display_fps'],after_fps=after['display_fps'],logic_hz=after['logic_hz'],interpolated=after['interpolated_draws'])))


if __name__=='__main__':main()
