#!/usr/bin/env python3
import copy
from pathlib import Path
import struct
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import navigation_performance as p
import importlib.util
spec=importlib.util.spec_from_file_location('matrix',Path(__file__).resolve().parents[1]/'tools/run-navigation-scale.py')
matrix=importlib.util.module_from_spec(spec);spec.loader.exec_module(matrix)

class Performance(unittest.TestCase):
    def test_control_drift_and_slow_unprofiled_baseline_refuse_credit(self):
        policy=dict(observer_interval_ratio=1.02,observer_cpu_ms=.5,minimum_advancing_hz=19)
        def control(hz,cpu):return dict(advancing_hz=hz,engine_thread_cpu_ms_per_update=cpu)
        q=matrix.control_quality([control(20,10),control(20.1,10.2)],policy)
        self.assertTrue(q['consistent']);self.assertTrue(q['throughput_pass'])
        self.assertFalse(matrix.control_quality([control(20,10),control(17,10)],policy)['consistent'])
        self.assertFalse(matrix.control_quality([control(20,10),control(20,12)],policy)['consistent'])
        q=matrix.control_quality([control(18,10),control(18,10)],policy)
        self.assertTrue(q['consistent']);self.assertFalse(q['throughput_pass'])
        self.assertFalse(matrix.control_quality([control(20,10)],policy)['sufficient_controls'])

    def test_outside_pacer_budget_catches_work_hidden_in_stable_total_cpu(self):
        def trial(arm, outside, excluded=0):
            return dict(arm=arm, call_body_timing=dict(
                mean_outside_pacer_cpu_ms=outside,
                stages=dict(complete_updates=600, excluded_updates=excluded)))
        policy = dict(added_mean_outside_pacer_cpu_ms=1.0, minimum_updates=500)
        evaluation = dict(budgets={}, failures=[], coverage_gaps=[])
        block = [trial('original', 34), trial('spread', 35.1), trial('yield', 37, 1)]
        matrix.outside_pacer_budget(evaluation, block, policy)
        self.assertEqual(len(evaluation['failures']), 1)
        self.assertIn('spread', evaluation['failures'][0])
        self.assertIn('yield: incomplete call-body partition', evaluation['coverage_gaps'])
        self.assertNotIn('yield', evaluation['outside_pacer_cpu_delta_ms'])

    def test_only_one_leading_diagnostic_toggle_is_normalized(self):
        marker = ('key', {'keysym': 65480})
        toggle = ('key', {'keysym': 65481})
        route = [marker, ('click', {'x': 450, 'y': 450}), marker]
        self.assertEqual(matrix.matched_inputs([toggle, *route], True), route)
        self.assertEqual(matrix.matched_inputs([toggle, *route], False), [toggle, *route])
        for inputs in [route, [toggle, toggle, *route], [marker, toggle, *route[1:]]]:
            with self.assertRaises(ValueError):
                matrix.matched_inputs(inputs, True)

    def data(self,flags=3,population=64):
        rows=[]
        for i in range(150):
            r=[0]*24;r[:4]=[2*i+1,3,i,7];r[4]=i*50000;r[6]=r[4]+1;r[10]=i*20000
            r[12:15]=[80,8,8];r[19]=population;r[20]=i;r[21]=flags|16;rows.append(r)
            r=copy.copy(r);r[:2]=[2*i+2,1];r[4]+=10;r[6]=r[4]+50;r[8:12]=[0]*4;rows.append(r)
            if i%10==0:
                r=copy.copy(r);r[1]=2;r[4]+=100;r[6]=r[4]+200;rows.append(r)
        for i,r in enumerate(rows,1):r[0]=i
        return p.HEADER.pack(b'MNMNPF01',1,96,1000000,0,p.LIMIT,flags,*([0]*8))+b''.join(p.ROW.pack(*r)for r in rows)+p.FOOTER.pack(b'MNMNPEND',len(rows),0,0,0,7,0)
    def test_measurement_domains_and_coverage(self):
        r=p.summarize(p.decode(self.data()))
        self.assertTrue(r['sufficient_updates']);self.assertEqual(r['minimum_population'],64)
        self.assertAlmostEqual(r['navigation_body_ms']['p99'],.05)
        self.assertAlmostEqual(r['engine_thread_cpu_ms_per_update_in_blocks']['mean'],2)
        self.assertAlmostEqual(r['accepted_interval_ms']['mean'],50)
    def test_cpu_clock_must_advance(self):
        r=p.summarize(p.decode(self.data()));r['cpu_clock_advanced']=False
        arms={name:copy.deepcopy(r)for name in ['original','spread','yield']}
        self.assertFalse(p.compare(arms)['performance_pass'])

    def test_input_only_control_boundaries(self):
        a=[0]*24;a[1]=5;a[2]=100;a[3]=7;a[4]=a[6]=1000;a[10]=10000;a[19]=14;a[20]=100;a[21]=20
        b=copy.copy(a);b[2]=120;b[4]=b[6]=1001000;b[10]=210000;b[20]=120
        r=p.markers(dict(frequency=1000000,rows=[a,b]))
        self.assertEqual(r['ticks'],20);self.assertEqual(r['advancing_hz'],20)
        self.assertEqual(r['engine_thread_cpu_ms_per_update'],1)
        with self.assertRaises(ValueError):p.markers(dict(frequency=1000000,rows=[a]))
        for bad in [('rollback',2,99),('sequence rollback',20,99),('unknown population',19,0xffffffff)]:
            changed=copy.copy(b);changed[bad[1]]=bad[2]
            with self.subTest(bad=bad[0]),self.assertRaises(ValueError):p.markers(dict(frequency=1000000,rows=[a,changed]))

    def test_strict_failures(self):
        for mutation in ['footer','overflow','foreign','clock','time','identity','partial']:
            raw=bytearray(self.data())
            if mutation=='footer':raw=raw[:-32]
            if mutation=='overflow':struct.pack_into('<I',raw,len(raw)-20,1)
            if mutation=='foreign':struct.pack_into('<I',raw,len(raw)-16,1)
            if mutation=='clock':struct.pack_into('<I',raw,len(raw)-12,1)
            if mutation=='time':struct.pack_into('<I',raw,64+6*4,0xffffffff)
            if mutation=='identity':struct.pack_into('<I',raw,64,9)
            if mutation=='partial':raw=raw[:-1]
            with self.subTest(mutation=mutation),self.assertRaises(ValueError):p.decode(raw)
    def test_no_scale_credit_from_missing_workload(self):
        arms={name:p.summarize(p.decode(self.data(flags)))for name,flags in [('original',0),('spread',1),('yield',3)]}
        self.assertTrue(p.compare(arms,population=64,group_size=8)['performance_pass'])
        for demand in [dict(population=128),dict(group_size=32),dict(groups=4)]:
            r=p.compare(arms,**demand);self.assertFalse(r['performance_pass']);self.assertTrue(r['coverage_gaps'])
        arms['yield']['navigation_body_ms']['p99']=3
        self.assertTrue(p.compare(arms)['failures'])
    def test_quiet_group_cannot_pass_from_one_peak(self):
        trace=p.decode(self.data())
        for r in trace['rows'][20:]:
            if r[1]==1:
                r=list(r);r[14]=0
                trace['rows'][r[0]-1]=tuple(r)
        quiet=p.summarize(trace)
        arms={name:copy.deepcopy(quiet)for name in ['original','spread','yield']}
        self.assertFalse(p.compare(arms)['performance_pass'])
        self.assertTrue(any('sustained' in gap for gap in p.compare(arms)['coverage_gaps']))
    def test_budget_policy_is_bounded(self):
        import json
        policy=json.loads((Path(__file__).parent/'fixtures/navigation-performance-policy.json').read_bytes())
        matrix.validate_policy(policy)
        for key,value in [('minimum_updates',True),('minimum_updates',0),('cpu_window_updates',-1),('minimum_tracked_fraction',float('nan')),('populations',[257]),('simultaneous_groups',[]),('required_scenarios',[None]),('navigation_body_p99_ms',float('inf'))]:
            bad=dict(policy);bad[key]=value
            with self.subTest(key=key,value=value),self.assertRaises(ValueError):matrix.validate_policy(bad)
    def test_reject_inadequate_samples_and_quantization_claim(self):
        r=p.summarize(p.decode(self.data()),min_updates=1000)
        self.assertFalse(r['sufficient_updates']);self.assertIn('not individual-update p99',r['scope'])

if __name__=='__main__':unittest.main()
