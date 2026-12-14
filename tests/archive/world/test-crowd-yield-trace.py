#!/usr/bin/env python3
import sys,struct,unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from crowd_yield_trace import inspect
class Trace(unittest.TestCase):
    def payload(self,**changes):
        row=[0]*32
        for index,value in {0:1,1:1,3:1,4:1,5:0,6:1,7:1,9:1,16:1,18:1,19:2}.items():row[index]=value
        for index,value in changes.items():row[int(index)]=value
        return struct.pack('<8sII',b'MNMYELD1',1,128)+struct.pack('<32I',*row)+struct.pack('<8sII',b'MNMEND01',1,0)
    def test_append_is_not_delivery(self):
        r=inspect(self.payload());self.assertEqual(r['events'],{'appended':1});self.assertFalse(r['movement_completion_claim'])
    def test_refusals(self):
        self.assertEqual(inspect(self.payload(**{'1':2}))['events'],{'publication_failed':1})
        self.assertEqual(inspect(self.payload(**{'1':3}))['events'],{'no_space':1})
    def test_incomplete(self):
        p=self.payload()
        for broken in(p[:16],p[:-1],p[:-16],p+b'0',p[1:]):
            with self.assertRaises(ValueError):inspect(broken)
    def test_bounds(self):
        for index,value in ((0,2),(1,4),(3,0),(5,256),(6,0),(7,0),(9,3),(16,25),(17,80),(18,3),(19,0),(23,1)):
            with self.subTest(index=index),self.assertRaises(ValueError):inspect(self.payload(**{str(index):value}))
    def test_v2_clock_is_available_without_claiming_motion(self):
        data=bytearray(self.payload(**{'23':0xfffffff0}));struct.pack_into('<I',data,8,2)
        report=inspect(data);self.assertEqual(report['rows'][0]['clock_ms'],0xfffffff0)
        self.assertFalse(report['movement_completion_claim'])
        struct.pack_into('<I',data,16+24*4,1)
        with self.assertRaises(ValueError):inspect(data)
if __name__=='__main__':unittest.main()
