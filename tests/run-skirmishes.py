#!/usr/bin/env python3
"""Run independent Plains battles. Keep all failures and selected successful saves."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import sqlite3
import subprocess


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(args, seed):
    root = args.output / str(seed)
    root.mkdir()
    logs = []

    def invoke(*inputs):
        try:
            p = subprocess.run([args.build / 'skirmish-player', *inputs, root],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               timeout=args.timeout, check=False)
        except subprocess.TimeoutExpired as exc:
            logs.append((exc.stdout or b'').decode(errors='replace'))
            raise ValueError('wall timeout') from exc
        logs.append(p.stdout.decode(errors='replace'))
        if p.returncode:
            raise ValueError(f'player returned {p.returncode}')
        return logs[-1].splitlines()

    try:
        prefix = ['--roster'] if args.mode == 'roster' else []
        original = invoke(*prefix, args.install, str(seed))
        marker, = [i for i, line in enumerate(original) if line.startswith('saved ')]
        saved = int(original[marker].split()[1])
        result, tick = original[-1].split()
        if result not in ('victory', 'defeat') or not 0 < saved < int(tick):
            raise ValueError('invalid terminal result or save')
        replay = invoke('--resume', root / 'fight.mnw')
        if replay != original[marker + 1:]:
            raise ValueError('cold decision trace diverged')
        if (root / 'cold.mnw').read_bytes() != (root / 'end.mnw').read_bytes():
            raise ValueError('cold terminal bytes diverged')
        return (seed, result, saved, int(tick), digest(root / 'start.mnw'),
                digest(root / 'fight.mnw'), digest(root / 'end.mnw'), *logs, None)
    except (ValueError, OSError, IndexError) as exc:
        # A rejected order or stalled tick also produces failure.mnw. After a
        # crash the driver can start from the last durable start or fight save.
        return (seed, 'failure', None, None, None, None, None, logs[0] if logs else '',
                logs[1] if len(logs) > 1 else '', str(exc))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('install', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--first', type=int, default=1)
    parser.add_argument('--count', type=int, default=100)
    parser.add_argument('--jobs', type=int, default=2)
    parser.add_argument('--timeout', type=int, default=180)
    parser.add_argument('--keep', type=int, nargs='*', default=[1, 17, 100])
    parser.add_argument('--mode', choices=['veterancy', 'roster'], default='veterancy')
    args = parser.parse_args()
    if not (0 <= args.first and args.first + args.count <= 2**32 and args.count > 0
            and args.jobs > 0 and args.timeout > 0):
        parser.error('expected a valid uint32 seed range and positive jobs and timeout')
    if not (args.build / 'skirmish-player').is_file() or not (args.install / 'AI/Brain.dat').is_file():
        parser.error('missing skirmish-player or installation')
    args.output.mkdir()
    failures = 0
    seeds = range(args.first, args.first + args.count)
    with sqlite3.connect(args.output / 'runs.sqlite3') as db, ThreadPoolExecutor(args.jobs) as pool:
        db.execute('CREATE TABLE battles(seed INTEGER PRIMARY KEY, result, saved, tick, '
                   'start_sha256, fight_sha256, end_sha256, original, replay, error)')
        for row in pool.map(lambda seed: run(args, seed), seeds):
            seed, result, saved, tick = row[:4]
            with db:
                db.execute('INSERT INTO battles VALUES (?,?,?,?,?,?,?,?,?,?)', row)
            print(seed, result, saved, tick, row[-1] or '', flush=True)
            if result == 'failure':
                failures += 1
            else:
                folder = args.output / str(seed)
                (folder / 'cold.mnw').unlink()
                if seed not in args.keep:
                    for name in ['start', 'fight', 'end']:
                        (folder / (name + '.mnw')).unlink()
                    folder.rmdir()
    return int(failures != 0)


if __name__ == '__main__':
    raise SystemExit(main())
