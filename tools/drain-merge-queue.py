#!/usr/bin/env python3
"""Preview or drain the local multi-agent merge queue under a single leader."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

from merge_queue import drain


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1],
                        help='Repository or worktree path (default: repo root)')
    parser.add_argument('--execute', action='store_true',
                        help='Drain queued ready tips and sweep authorized retirements (default is read-only preview)')
    parser.add_argument('--wait', action='store_true',
                        help='Wait if another drainer currently holds mm-drain.lock (default: exit cleanly)')
    parser.add_argument('--retire-only', action='store_true',
                        help='Do not integrate new tips; only sweep retirement for landed authorized worktrees')
    parser.add_argument('--max-batches', type=int, default=10,
                        help='Maximum drain loop iterations per invocation (default: 10)')
    parser.add_argument('--drainer-root', type=Path,
                        help='Optional clean linked worktree to reuse instead of an ephemeral _merge-drainer worktree')
    parser.add_argument('--index-review-reason', default='',
                        help='Batch default source-links review reason if queued entries omit one')
    parser.add_argument('--history-reason', default='',
                        help='Batch default history review reason if queued entries omit one')
    parser.add_argument('--behavior', action='append', default=[],
                        help='Additional affected registered behavior ID (repeatable)')
    args = parser.parse_args()

    result = drain(
        args.root,
        execute=args.execute,
        wait=args.wait,
        retire_only=args.retire_only,
        max_batches=args.max_batches,
        drainer_root=args.drainer_root,
        index_review_reason=args.index_review_reason,
        history_reason=args.history_reason,
        behaviors=args.behavior,
    )
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(1)
