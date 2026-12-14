#!/usr/bin/env python3
import struct,sys,unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from crowd_admission_trace import inspect
class Trace(unittest.TestCase):
    def fixture(self):
        row=[1,8,10,4,100,100,25,25,10000,1,1,0,1,0,3,2]
        return struct.pack('<8sII',b'MNMCADM1',1,64)+struct.pack('<16I',*row)
    def test_partial_is_explicit(self):
        r=inspect(self.fixture(),complete=False);self.assertFalse(r['completed']);self.assertEqual(r['rows'][0]['profile_44'],3)
        with self.assertRaises(ValueError):inspect(self.fixture())
    def test_footer(self):
        b=self.fixture()+struct.pack('<8sII',b'MNMEND01',1,0);self.assertTrue(inspect(b)['completed'])
        for n in(0,2):
            with self.assertRaises(ValueError):inspect(self.fixture()+struct.pack('<8sII',b'MNMEND01',n,0))
    def test_malformed(self):
        for data in(self.fixture()[1:],self.fixture()+b'0',b''):
            with self.assertRaises(ValueError):inspect(data,complete=False)
    def test_v2_retains_rejected_raw_coordinates_without_admitting_them(self):
        row=[1,12,10,4,100,100,25,25,10000,1,1,2,7,0,0,0,
             80,20,6,78,19,6,80,20,65535,1,2,1,1,2,0,0]
        def encoded(values):return struct.pack('<8sII',b'MNMCADM1',2,128)+struct.pack('<32I',*values)+struct.pack('<8sII',b'MNMEND01',1,0)
        r=inspect(encoded(row));self.assertTrue(r['completed']);self.assertFalse(r['gameplay_benefit_claim'])
        self.assertEqual(r['rows'][0]['rejected_actor']['raw_goal'],[80,20,65535])
        for field,value in ((1,10),(30,1),(12,0xffffffff)):
            bad=row.copy();bad[field]=value
            with self.assertRaises(ValueError):inspect(encoded(bad))
if __name__=='__main__':unittest.main()
