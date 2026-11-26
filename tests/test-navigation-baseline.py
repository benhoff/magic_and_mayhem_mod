#!/usr/bin/env python3
import copy
from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from navigation_baseline import active_window,analyze,stages
from navigation_performance import decode,HEADER,ROW,FOOTER,LIMIT

class Baseline(unittest.TestCase):
    def trace(self,version=2):
        rows=[];qpc=100000;stamp=0
        def row(kind,tick,active):
            nonlocal qpc,stamp
            r=[0]*24;r[0]=len(rows)+1;r[1]=kind;r[2]=tick;r[3]=7;r[4]=r[6]=qpc;r[10]=stamp;r[19]=12;r[20]=tick;r[21]=24|(32 if active else 0);r[22]=qpc//1000
            rows.append(r);return r
        for phase in [False,True,True,False]:
            row(5,0,phase)
            for tick in range(550):
                row(3,tick,phase)
                for kind,wall,cpu in ([(6,2000,20000),(7,3000,30000),(10,600,6000),(8,400,4000),(11,10000,10000)]if version==3 else[(6,2000,20000),(7,3000,30000),(8,1000,10000)]):
                    qpc+=wall;stamp+=cpu
                    if phase:row(kind,tick,phase)[2]=tick+1
                qpc+=34000 if version==3 else 44000;stamp+=30000 if version==3 else 40000
                # Navigation body has no CPU stamp.
                r=row(1,tick,phase);r[2]=tick+1;r[8:12]=[0]*4
            row(5,550,phase);qpc+=100000
        return dict(version=version,frequency=1000000,flags=8,owner=7,rows=rows)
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
            if fault=='duplicate':rows=[v for r in rows for v in([r,copy.copy(r)]if r[1]==7 else[r])]
            if fault=='order':
                for r in rows:
                    if r[1]in (6,7):r[1]=13-r[1]
            self.assertEqual(stages(t,rows)['complete_updates'],0)
    def test_v3_call_bodies_partition_the_old_broad_spans(self):
        t=self.trace(3);r=analyze(t);self.assertTrue(r['body_attribution_qualified'])
        p=r['windows'][1]['stages']['parts']
        self.assertAlmostEqual(sum(v['mean_cpu_ms']for v in p.values()),10)
        self.assertAlmostEqual(p['queue_call']['mean_cpu_ms'],.6)
        self.assertAlmostEqual(p['queue_return_to_pacer']['mean_cpu_ms'],.4)
        self.assertAlmostEqual(p['pacer_call']['mean_cpu_ms'],1)
        self.assertAlmostEqual(p['pacer_return_to_accepted']['mean_cpu_ms'],3)
        self.assertFalse(analyze(self.trace())['body_attribution_qualified'])
        rows=t['rows'];raw=HEADER.pack(b'MNMNPF01',3,96,1000000,0,LIMIT,8,*([0]*8))+b''.join(ROW.pack(*v)for v in rows)+FOOTER.pack(b'MNMNPEND',len(rows),0,0,0,7,0)
        self.assertTrue(analyze(decode(raw))['body_attribution_qualified'])
        changed=bytearray(raw);changed[8]=2
        with self.assertRaises(ValueError):decode(changed)
    def test_v3_missing_duplicate_return_skip_or_counter_mismatch_refuses_credit(self):
        for fault in ['missing','duplicate','skip','counter','world_counter','not_world']:
            t=self.trace(3);rows=[r for r in t['rows']if r[21]&32]
            if fault=='missing':rows=[r for r in rows if r[1]!=10]
            if fault=='duplicate':rows=[v for r in rows for v in([r,copy.copy(r)]if r[1]==11 else[r])]
            if fault=='skip':rows=[r for r in rows if r[1]!=8]
            if fault=='counter':
                for r in rows:
                    if r[1]==10:r[20]+=1
            if fault=='world_counter':
                for r in rows:
                    if r[1]==10:r[2]-=1
            if fault=='not_world':
                for r in rows:
                    if r[1]==11:r[21]&=~16
            with self.subTest(fault=fault):self.assertEqual(stages(t,rows)['complete_updates'],0)

    def test_single_active_window_requires_boundaries_toggle_and_population(self):
        timeline = self.trace(3)
        points = [i for i, row in enumerate(timeline['rows']) if row[1] == 5]
        window = timeline['rows'][points[2]:points[3] + 1]
        toggle = window[0].copy()
        toggle[1] = 9
        trace = dict(timeline, rows=[toggle, *window])
        result = active_window(trace, population=12)
        self.assertAlmostEqual(result['mean_outside_pacer_cpu_ms'], 9)
        self.assertEqual(result['stages']['excluded_updates'], 0)
        for bad in [timeline, dict(trace, version=2), dict(trace, rows=window),
                    dict(trace, rows=[window[0], toggle, *window[1:]])]:
            with self.assertRaises(ValueError):
                active_window(bad, population=12)
        with self.assertRaises(ValueError):
            active_window(trace, population=13)
    def test_control_drift_and_observer_overhead_never_gain_qualification(self):
        for fault in ['cadence','cpu','observer']:
            t=self.trace(3);phase=-1;open_window=False;start=0
            for r in t['rows']:
                if r[1]==5:
                    if not open_window:phase+=1;start=r[4]
                    open_window=not open_window
                if fault=='cadence'and phase==3:
                    elapsed=r[4]-start;r[4]+=elapsed//20;r[6]=r[4];r[22]=r[4]//1000
                if fault in['cpu','observer']and phase==(3 if fault=='cpu'else 1)and r[1]in[3,5,6,7,8,9,10,11]:
                    r[10]+=max(r[2],0)*10000
            result=analyze(t)
            with self.subTest(fault=fault):
                self.assertFalse(result['baseline_stable']);self.assertFalse(result['source_attribution_qualified']);self.assertFalse(result['body_attribution_qualified'])
    def test_v2_roundtrip_and_old_version_refuses_new_kinds(self):
        t=self.trace();rows=t['rows'];raw=HEADER.pack(b'MNMNPF01',2,96,1000000,0,LIMIT,8,*([0]*8))+b''.join(ROW.pack(*r)for r in rows)+FOOTER.pack(b'MNMNPEND',len(rows),0,0,0,7,0)
        self.assertEqual(decode(raw)['version'],2)
        changed=bytearray(raw);changed[8]=1
        with self.assertRaises(ValueError):decode(changed)

if __name__=='__main__':unittest.main()
