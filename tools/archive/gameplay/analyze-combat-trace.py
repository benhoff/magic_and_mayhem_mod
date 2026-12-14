#!/usr/bin/env python3
"""Validate and summarize combat telemetry into one SQLite-backed report."""
import argparse
import json
from pathlib import Path
from combat_trace import read_trace, analyze
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--report', required=True, type=Path)
    args = parser.parse_args()
    report = analyze(read_trace(args.trace))
    write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps(report, indent=2))

if __name__ == '__main__':
    main()
