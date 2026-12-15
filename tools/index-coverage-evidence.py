#!/usr/bin/env python3
"""Generate and pin provenance-only dependencies for affected-claim checks."""

import argparse
from pathlib import Path
from coverage_scoped import write_index

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root", type=Path, default=Path(__file__).resolve().parents[1]
    )
    parser.add_argument(
        "--rebuild",
        action="store_true",
        help="Rebuild dependency index from locally available payloads when prior index is unavailable",
    )
    args = parser.parse_args()
    print(write_index(args.root, rebuild=args.rebuild))
