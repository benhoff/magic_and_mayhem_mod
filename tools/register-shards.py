#!/usr/bin/env python3
"""Inspect, query, or verify subsystem shards of research/runtime/coverage/register.json."""
import argparse
import json
from pathlib import Path
import sys

from coverage_register import (
    REGISTER,
    SHARD_SECTIONS,
    load_register,
    split_register,
    subsystem_key,
    verify_roundtrip,
    write_register,
)

ROOT = Path(__file__).resolve().parents[1]


def cmd_stats(reg, as_json):
    manifest, shards = split_register(reg)
    rows = []
    for entry in manifest['register_shards']:
        path = entry['path']
        rows.append({
            'subsystem': entry['subsystem'],
            'behaviors': entry['counts']['behaviors'],
            'evidence': entry['counts']['evidence'],
            'scenarios': entry['counts']['scenarios'],
            'bytes': len(shards[path]),
        })
    rows.sort(key=lambda r: -r['bytes'])
    summary = {
        'subsystems': len(rows),
        'manifest_bytes': len(json.dumps(manifest)),
        'largest_shard': rows[0] if rows else None,
        'rows': rows,
    }
    if as_json:
        print(json.dumps(summary, indent=2))
        return 0
    print(f"Register subsystems ({len(rows)} shards; manifest={summary['manifest_bytes']/1024:.1f} KiB):")
    print(f"{'Subsystem':18s} {'Behaviors':>9s} {'Evidence':>9s} {'Scenarios':>9s} {'SizeKB':>9s}")
    for r in rows[:30]:
        print(f"{r['subsystem']:18s} {r['behaviors']:9d} {r['evidence']:9d} {r['scenarios']:9d} {r['bytes']/1024:9.1f}")
    if len(rows) > 30:
        print(f"... ({len(rows) - 30} more smaller shards)")
    return 0


def cmd_subsystem(reg, name, as_json):
    key = subsystem_key(name)
    manifest, shards = split_register(reg)
    entry = next((e for e in manifest['register_shards'] if e['subsystem'] == key), None)
    if entry is None:
        print(f'Subsystem not found: {key}', file=sys.stderr)
        return 1
    data = json.loads(shards[entry['path']])
    if as_json:
        print(json.dumps(data, indent=2))
        return 0
    print(f"=== Subsystem {key} ({len(shards[entry['path']])/1024:.1f} KiB) ===")
    print(f"  Behaviors: {len(data['behaviors'])}")
    print(f"  Evidence:  {len(data['evidence'])}")
    print(f"  Scenarios: {len(data['scenarios'])}")
    for b in data['behaviors'][:25]:
        st = b.get('status', {})
        print(f"  - {b['id']}  (impl={st.get('implementation')}, cmp={st.get('comparison')}, repl={st.get('replacement')})")
    if len(data['behaviors']) > 25:
        print(f"  ... ({len(data['behaviors']) - 25} more behaviors; pass --json to dump all)")
    return 0


def cmd_behavior(reg, bid):
    bmap = {b['id']: b for b in reg.get('behaviors', ())}
    if bid not in bmap:
        print(f'Behavior not found: {bid}', file=sys.stderr)
        return 1
    behavior = bmap[bid]
    ev_ids = set(behavior.get('evidence', ()))
    out = {
        'behavior': behavior,
        'evidence': [e for e in reg.get('evidence', ()) if e['id'] in ev_ids],
        'scenarios': [s for s in reg.get('scenarios', ()) if bid in s.get('behaviors', ())],
    }
    print(json.dumps(out, indent=2))
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--register', default=REGISTER)
    parser.add_argument('--json', action='store_true', help='Emit machine-readable JSON')
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--stats', action='store_true', help='Show per-subsystem shard breakdown')
    mode.add_argument('--subsystem', help='Inspect one subsystem shard (e.g. AI, GP, NR, TOOL)')
    mode.add_argument('--behavior', help='Inspect one behavior ID plus linked evidence and scenarios')
    mode.add_argument('--verify-roundtrip', action='store_true', help='Verify lossless split/assemble round-trip')
    mode.add_argument('--shard', action='store_true', help='Convert register.json on disk to subsystem shards')
    parser.add_argument('--execute', action='store_true', help='Write sharded files on disk (with --shard)')
    args = parser.parse_args()

    reg = load_register(args.root, args.register)
    if args.stats:
        return cmd_stats(reg, args.json)
    if args.subsystem:
        return cmd_subsystem(reg, args.subsystem, args.json)
    if args.behavior:
        return cmd_behavior(reg, args.behavior)
    if args.shard:
        summary = verify_roundtrip(reg)
        if args.execute:
            written = write_register(args.root, reg, path=args.register, shard=True)
            reloaded = load_register(args.root, args.register)
            for section in SHARD_SECTIONS:
                if {r['id']: r for r in reloaded[section]} != {r['id']: r for r in reg[section]}:
                    raise ValueError('Post-write sharded register verification failed: ' + section)
            summary['written'] = len(written)
            summary['execute'] = True
        else:
            summary['execute'] = False
        print(json.dumps(summary, indent=2))
        return 0
    result = verify_roundtrip(reg)
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
