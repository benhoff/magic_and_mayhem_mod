#!/usr/bin/env python3
"""Review finite evidence retirement; explicit pruning never runs in a hook."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
from evidence_lifecycle import database, integrated, prepare_retirement, export_retirement, prune_store, read_acceptance, sync_clocks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    commands = parser.add_subparsers(dest='action', required=True)
    show = commands.add_parser('show', help='Read a complete acceptance, including ordered payloads')
    show.add_argument('--commit', required=True, help='Exact accepted commit ID')
    scan = commands.add_parser('review', help='Read-only review of custody windows and linked worktrees')
    scan.add_argument('--inspect-worktree', type=Path, action='append', default=[],
                        help='Inspect files and holds for this registered checkout (repeatable)')
    scan.add_argument('--limit', type=int, default=20, help='Maximum objects to list per category')
    indexes = commands.add_parser('prepare-indexes', help='Review superseded coverage indexes only')
    indexes.add_argument('--review', type=Path, required=True)
    for field in ('owner', 'reason', 'consumer-review'):
        indexes.add_argument('--' + field, required=True)
    indexes.add_argument('--export', action='store_true', help='Append the authored declaration for integration')
    expire = commands.add_parser('prune-indexes', help='Check an integrated index retirement batch')
    expire.add_argument('--review', type=Path, required=True)
    expire.add_argument('--batch', required=True)
    expire.add_argument('--database', type=Path, action='append', help='Limit to listed reviewed stores')
    expire.add_argument('--execute', action='store_true')
    p_art = commands.add_parser('prepare-artifacts', help='Review elapsed non-register supporting artifacts for retirement')
    for field in ('owner', 'reason', 'consumer-review'):
        p_art.add_argument('--' + field, required=True)
    p_art.add_argument('--path', action='append', dest='paths', help='Limit to listed research paths (repeatable)')
    p_art.add_argument('--min-bytes', type=int, default=0, help='Minimum logical size in bytes')
    p_art.add_argument('--limit', type=int, default=500, help='Maximum artifacts per batch')
    p_art.add_argument('--export', action='store_true', help='Append the authored declaration for integration')
    x_art = commands.add_parser('prune-artifacts', help='Prune an integrated supporting-artifact retirement batch')
    x_art.add_argument('--batch', required=True)
    x_art.add_argument('--database', type=Path, action='append', help='Limit to listed plain pending stores')
    x_art.add_argument('--execute', action='store_true')
    gc = commands.add_parser('gc-orphans', help='Preview or prune unreferenced orphan blobs from an idle plain pending store')
    gc.add_argument('--database', type=Path, required=True)
    gc.add_argument('--consumer-review', required=True)
    gc.add_argument('--min-age-days', type=int, default=7, help='Minimum provenance age in days (default 7)')
    gc.add_argument('--include-untracked-age', action='store_true', help='Also include legacy blobs predating provenance tracking')
    gc.add_argument('--execute', action='store_true')
    sclock = commands.add_parser('sync-clocks', help='Find or start forward integration clocks for master-reachable acceptances')
    sclock.add_argument('--execute', action='store_true', help='Record observed integration clocks now (never backdates)')
    wman = commands.add_parser('write-retention-manifest', help='Write a compact manifest.json into a working/task-retention/ directory')
    wman.add_argument('--directory', type=Path, required=True)
    for field in ('task', 'owner', 'purpose'):
        wman.add_argument('--' + field, required=True)
    wman.add_argument('--commit', help='40-hex commit ID bound to this retention directory')
    wman.add_argument('--hold-until', help='Optional ISO-8601 UTC hold release date')
    wman.add_argument('--budget-mib', type=float, help='Optional storage budget in MiB')
    wman.add_argument('--notes', default='')
    clock = commands.add_parser('integrated', help='Observe master inclusion; start the review clock now')
    clock.add_argument('--commit', action='append', required=True)
    plan = commands.add_parser('prepare', help='Verify original report bytes and prepare a SQLite retirement plan')
    plan.add_argument('--evidence', action='append', required=True)
    plan.add_argument('--commit', required=True)
    for key in ('owner', 'reason', 'consumer-review', 'result', 'reproduction'):
        plan.add_argument('--' + key, required=True)
    export = commands.add_parser('export', help='Export authored declarations for normal commit/integration review')
    export.add_argument('--plan', required=True)
    prune = commands.add_parser('prune-store', help='Preview/explicitly prune expired payloads from a stopped plain pending store')
    prune.add_argument('--database', type=Path, required=True)
    prune.add_argument('--consumer-review', required=True)
    prune.add_argument('--pin-review', default='')
    prune.add_argument('--execute', action='store_true')
    args = parser.parse_args()
    if args.action == 'prepare-indexes':
        from index_retirement import prepare
        result = prepare(args.root.resolve(), args.review, args.owner, args.reason, args.consumer_review, args.export)
    elif args.action == 'prune-indexes':
        from index_retirement import prune
        result = prune(args.root.resolve(), args.review, args.batch, args.database, args.execute)
    elif args.action == 'prepare-artifacts':
        from artifact_retirement import prepare as prepare_artifacts
        result = prepare_artifacts(args.root.resolve(), args.owner, args.reason, args.consumer_review,
                                   paths=args.paths, min_bytes=args.min_bytes, limit=args.limit, export=args.export)
    elif args.action == 'prune-artifacts':
        from artifact_retirement import prune as prune_artifacts
        result = prune_artifacts(args.root.resolve(), args.batch, args.database, args.execute)
    elif args.action == 'gc-orphans':
        from artifact_retirement import gc_orphans
        result = gc_orphans(args.root.resolve(), args.database, consumer_review=args.consumer_review,
                            min_age_days=args.min_age_days, include_untracked_age=args.include_untracked_age,
                            execute=args.execute)
    elif args.action == 'sync-clocks':
        result = sync_clocks(args.root.resolve(), execute=args.execute)
    elif args.action == 'write-retention-manifest':
        from task_retention import write_manifest
        path, record = write_manifest(args.directory, task=args.task, owner=args.owner, purpose=args.purpose,
                                      commit=args.commit, hold_until=args.hold_until, budget_mib=args.budget_mib,
                                      notes=args.notes)
        result = dict(manifest=str(path), record=record)
    elif args.action == 'review':
        from retention_review import review
        result = review(args.root, args.inspect_worktree, args.limit)
    elif args.action == 'show':
        with closing(sqlite3.connect(database(args.root).as_uri() + '?mode=ro', uri=True)) as db:
            result = read_acceptance(db, args.commit)
    elif args.action == 'integrated':
        result = integrated(args.root, args.commit)
    elif args.action == 'prepare':
        result = prepare_retirement(args.root, args.evidence, args.commit, owner=args.owner,
            reason=args.reason, consumer_review=args.consumer_review, result=args.result,
            reproduction=args.reproduction)
    elif args.action == 'export':
        result = export_retirement(args.root, args.plan)
    else:
        result = prune_store(args.root, args.database, consumer_review=args.consumer_review,
                             pin_review=args.pin_review, execute=args.execute)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, KeyError, sqlite3.Error, subprocess.CalledProcessError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(1)
