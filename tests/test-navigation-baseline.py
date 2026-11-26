#!/usr/bin/env python3
import copy
from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from navigation_baseline import analyze,stages
from navigation_performance import decode,HEADER,ROW,FOOTER,LIMIT

class Baseline(unittest.TestCase):
    def trace(self):
        rows=[];qpc=100000;stamp=0
        def row(kind,tick,active):
            nonlocal qpc,stamp
            r=[0]*24;r[0]=len(rows)+1;r[1]=kind;r[2]=tick;r[3]=7;r[4]=r[6]=qpc;r[10]=stamp;r[19]=12;r[20]=tick;r[21]=24|(32 if active else 0);r[22]=qpc//1000
            rows.append(r);return r
        for phase in [False,True,True,False]:
            row(5,0,phase)
            for tick in range(550):
                row(3,tick,phase)
                for kind,wall,cpu in [(6,2000,20000),(7,3000,30000),(8,1000,10000)]:
                    qpc+=wall;stamp+=cpu
                    if phase:row(kind,tick,phase)
                qpc+=44000;stamp+=40000
                # Navigation body has no CPU stamp.
                r=row(1,tick,phase);r[8:12]=[0]*4
            row(5,550,phase);qpc+=100000
        return dict(version=2,frequency=1000000,flags=8,owner=7,rows=rows)
    def test_boundary_partition_and_controls(self):
        r=analyze(self.trace());self.assertTrue(r['baseline_stable']);self.assertTrue(r['source_attribution_qualified'])
        parts=r['windows'][1]['stages']['parts']
        self.assertAlmostEqual(sum(p['mean_cpu_ms']for p in parts.values()),10)
        self.assertAlmostEqual(parts['accepted_to_ani']['mean_cpu_ms'],2)
    def test_mode_change_or_missing_markers_refuses(self):
        for fault in ['odd','mode','transition','population']:
            t=self.trace()
            if fault=='odd':t['rows'].pop()
            if fault=='mode':t['rows'][1][21]^=32
            if fault=='transition':t['rows'][1][1]=9
            if fault=='population':t['rows'][2][19]=11
            with self.subTest(fault=fault),self.assertRaises(ValueError):analyze(t)
    def test_missing_duplicate_or_out_of_order_stages_cannot_gain_credit(self):
        for fault in ['missing','duplicate','order']:
            t=self.trace();rows=[r for r in t['rows']if r[21]&32]
            if fault=='missing':rows=[r for r in rows if r[1]!=7]
            if fault=='duplicate':rows=[r for r in rows for _ in range(2)if r[1]!=3] # No complete accepted pairs.
            if fault=='order':
                for r in rows:
                    if r[1]in (6,7):r[1]=13-r[1]
            self.assertEqual(stages(t,rows)['complete_updates'],0)
    def test_v2_roundtrip_and_old_version_refuses_new_kinds(self):
        t=self.trace();rows=t['rows'];raw=HEADER.pack(b'MNMNPF01',2,96,1000000,0,LIMIT,8,*([0]*8))+b''.join(ROW.pack(*r)for r in rows)+FOOTER.pack(b'MNMNPEND',len(rows),0,0,0,7,0)
        self.assertEqual(decode(raw)['version'],2)
        changed=bytearray(raw);changed[8]=1
        with self.assertRaises(ValueError):decode(changed)

if __name__=='__main__':unittest.main()
