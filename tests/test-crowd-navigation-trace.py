import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('crowd_trace', Path(__file__).resolve().parents[1]/'tools/crowd_navigation_trace.py')
trace = importlib.util.module_from_spec(spec)
spec.loader.exec_module(trace)


class Trace(unittest.TestCase):
    def fixture(self):
        row = [0]*32
        row[:8] = [1,1,100,1,1,4,7,0]
        row[8:14] = [8,8,2,9,8,2]
        row[23:28] = [2,6,1,1,2]
        return trace.HEADER.pack(b'MNMCRWD1',1,128), row

    def test_plan_and_progress(self):
        header, row = self.fixture()
        data = header + trace.ROW.pack(*row)
        row[0:3] = [2,2,105]
        row[23] = 1
        result = trace.inspect(data + trace.ROW.pack(*row))
        self.assertEqual(result['plan_results'], {'spread':1})
        self.assertEqual(result['observations'], {'moved':1})
        self.assertEqual(result['rows'][0]['assigned_goal'], [9,8,2])

    def test_malformed_or_unbound(self):
        header, row = self.fixture()
        raw = trace.ROW.pack(*row)
        for data in (b'', header+b'x', b'BADMAGIC'+header[8:]+raw, header+raw+raw):
            with self.assertRaises(ValueError):trace.inspect(data)
        for field, value in ((0,2), (1,3), (6,0), (23,9), (24,513), (26,0), (27,6), (31,1)):
            bad = row.copy();bad[field] = value
            with self.subTest(field=field), self.assertRaises(ValueError):trace.inspect(header+trace.ROW.pack(*bad))
        row[1] = 2;row[23] = 0
        with self.assertRaises(ValueError):trace.inspect(header+trace.ROW.pack(*row))


if __name__ == '__main__':
    unittest.main()
