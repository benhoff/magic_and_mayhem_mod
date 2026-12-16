#!/usr/bin/env python3
"""Enqueue a finished task branch tip for single-leader batch integration."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

from merge_queue import cancel, drain, enqueue


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path.cwd(),
                        help='Owned task worktree path (default: current directory)')
    parser.add_argument('--tip', default='HEAD', help='Commit to enqueue (must match worktree HEAD)')
    parser.add_argument('--reason', default='', help='Concrete change review reason')
    parser.add_argument('--validation-reason', default='', help='Checks run and remaining boundaries')
    parser.add_argument('--index-review-reason', default='', help='Source links / census review reason')
    parser.add_argument('--history-reason', default='', help='Committed-history custody review reason if needed')
    parser.add_argument('--behavior', action='append', default=[], help='Affected registered behavior ID (repeatable)')
    parser.add_argument('--message', default='', help='Commit subject override (defaults to tip subject)')
    parser.add_argument('--retire-on-land', action='store_true',
                        help='Authorize drainer to safely retire this linked worktree after tip lands on master')
    parser.add_argument('--clean-build', action='store_true',
                        help='Clean reproducible working/build/ inside this worktree now and/or before retirement')
    parser.add_argument('--preview', action='store_true',
                        help='Validate and print enqueue payload without writing the queue')
    parser.add_argument('--drain', action='store_true',
                        help='Attempt a non-blocking single-leader drain immediately after enqueueing')
    parser.add_argument('--cancel', action='store_true',
                        help='Cancel an existing queued or needs_rebase entry for --tip')
    args = parser.parse_args()

    if args.cancel:
        print(json.dumps(cancel(args.root, tip=args.tip), indent=2))
        return

    entry = enqueue(
        args.root,
        tip=args.tip,
        reason=args.reason,
        validation_reason=args.validation_reason,
        index_review_reason=args.index_review_reason,
        history_reason=args.history_reason,
        behaviors=args.behavior,
        message=args.message,
        retire_on_land=args.retire_on_land,
        clean_build=args.clean_build,
        execute=not args.preview,
    )
    if args.drain and not args.preview:
        drain_result = drain(args.root, execute=True, wait=False)
        print(json.dumps(dict(entry=entry, drain=drain_result), indent=2))
    else:
        print(json.dumps(entry, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(1)
