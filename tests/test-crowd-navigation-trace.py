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

    def v2(self, contact=5):
        _, old = self.fixture()
        plan = old + [0]*16
        plan[37] = 0xffffffff
        sample = plan.copy()
        sample[:3] = [2,2,105]
        sample[23] = 2
        sample[28] = 1
        sample[31:38] = [1,contact,0,3,2,2,0xffffffff]
        if contact == 5:
            sample[37:47] = [2,9,0,1,1,3,2,2,1,2]
        return plan, sample

    def encode2(self, rows):
        return (trace.HEADER.pack(b'MNMCRWD1',2,192) + b''.join(trace.ROW2.pack(*r) for r in rows)
                + trace.FOOTER.pack(b'MNMEND02',len(rows),0))

    def test_tick_contact_and_legacy_compatibility(self):
        plan, sample = self.v2()
        report = trace.inspect(self.encode2([plan,sample]))
        self.assertEqual(report['schema'],2)
        self.assertEqual(report['contacts'],{'occupied':1})
        self.assertEqual(report['rows'][1]['source'],'world_counter')
        self.assertEqual(report['rows'][1]['occupant']['generation'],9)
        for contact in (0,1,2,3,4,6):
            plan, sample = self.v2(contact)
            self.assertIsNone(trace.inspect(self.encode2([plan,sample]))['rows'][1]['occupant'])

    def test_v2_requires_completed_flush(self):
        plan, sample = self.v2()
        good = self.encode2([plan,sample])
        for data in (good[:-16],good[:-1],good+b'x',good[:-16]+trace.FOOTER.pack(b'MNMEND02',1,0),
                     good[:-16]+trace.FOOTER.pack(b'MNMEND02',2,1)):
            with self.assertRaises(ValueError):trace.inspect(data)

    def test_input_prefix_is_explicit_and_still_checks_complete_rows(self):
        plan,sample=self.v2();data=self.encode2([plan,sample])
        prefix=trace.inspect(data[:-16],complete=False)
        self.assertFalse(prefix['completed'])
        self.assertEqual(prefix['rows'][0]['original_goal'],[8,8,2])
        self.assertTrue(trace.inspect(data,complete=False)['completed'])
        for raw in (data[:-17],data[:-16]+trace.FOOTER.pack(b'MNMEND02',1,0)):
            with self.assertRaises(ValueError):trace.inspect(raw,complete=False)

    def test_v2_rejects_unsupported_attribution(self):
        plan, sample = self.v2()
        for field, value in ((31,0),(31,2),(31,3),(32,7),(33,1),(37,256),(37,4),
                             (38,0),(39,80),(40,2),(45,0),(46,6),(47,1),(23,1),(2,99)):
            bad = sample.copy();bad[field] = value
            with self.subTest(field=field,value=value), self.assertRaises(ValueError):
                trace.inspect(self.encode2([plan,bad]))
        bad = sample.copy();bad[32] = 3
        with self.assertRaises(ValueError):trace.inspect(self.encode2([plan,bad]))
        bad = sample.copy();bad[3] = 2;bad[23] = 5;bad[32] = 0;bad[37] = 0xffffffff;bad[38:47] = [0]*9
        with self.assertRaises(ValueError):trace.inspect(self.encode2([plan,bad]))
        bad[3] = plan[3];bad[31] = 2
        self.assertEqual(trace.inspect(self.encode2([plan,bad]))['rows'][1]['source'],'lifecycle')


if __name__ == '__main__':
    unittest.main()
