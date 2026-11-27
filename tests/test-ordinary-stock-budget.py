#!/usr/bin/env python3
"""Check the stock-budget gate against the retained five-expansion executable."""
import argparse
import hashlib
import importlib.util
from pathlib import Path
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
from coverage_evidence import read_bytes, read_json

spec = importlib.util.spec_from_file_location('stock_budget', TOOLS/'verify-ordinary-stock-budget.py')
stock = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock)


def check(report):
    fixture = read_json(report)
    path = Path(fixture['staged_game']['record'])
    patched = read_bytes(path)
    offset = stock.exporter.image_offset(patched, stock.SCHEDULER, len(stock.STOCK))
    assert patched[offset:offset+len(stock.STOCK)] == bytes.fromhex(fixture['fixture']['after'])
    control = patched[:offset] + stock.STOCK + patched[offset+len(stock.STOCK):]

    def manifest(raw):
        return dict(staged_sha256=hashlib.sha256(raw).hexdigest(), ordinary_route={'version': 2})

    test = unittest.TestCase()
    # A correct whole-image hash cannot conceal the fixture's scheduler bytes.
    with test.assertRaisesRegex(ValueError, 'stock scheduler'):
        stock.verify_executable(patched, manifest(patched))
    test.assertEqual(stock.verify_executable(control, manifest(control)), offset)
    baseline = {'staged_sha256': hashlib.sha256(control).hexdigest()}
    test.assertEqual(stock.verify_executable(control, baseline, route_version=None), offset)
    with test.assertRaisesRegex(ValueError, 'stock scheduler'):
        stock.verify_executable(control, manifest(control), route_version=None)
    with test.assertRaisesRegex(ValueError, 'stock scheduler'):
        stock.verify_executable(control, manifest(patched))
    with test.assertRaisesRegex(ValueError, 'stock scheduler'):
        stock.verify_executable(control, dict(manifest(control), ordinary_route_budget_fixture={'budget': 5}))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('five_expansion_report', type=Path)
    args = parser.parse_args()
    check(args.five_expansion_report)
    print('Stock scheduler guard passed six checks')
