#!/usr/bin/env python3
import copy
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import navigation_fixture as f


class Fixture(unittest.TestCase):
    def fixture(self):
        return dict(schema=1,seed_sha256={k:'0'*64 for k in ['sav','mnm','mnt']},group=2,camera_rotations=0,focus_group=False,population=12,leg_seconds=5,actors=[19,20],points=[dict(pixel=[675,290],goals={'19':[21,46,4],'20':[22,45,4]}),dict(pixel=[450,450],goals={'19':[20,40,4],'20':[21,39,4]})])

    def observations(self):
        fixture=self.fixture();rows=[]
        for i in range(8):
            for slot in fixture['actors']:
                base=dict(tick=20+i*50,slot=slot,session=1,generation=1,owner=1,original_goal=fixture['points'][i%2]['goals'][str(slot)],fine_position=[i*10,slot,4])
                rows.extend([dict(base,kind='plan',outcome='unchanged'),dict(base,kind='sample',outcome='moved')])
        return dict(completed=True,capped=False,rows=rows),dict(population_unavailable=False,minimum_population=12,maximum_population=12,tracked_cohort_samples={'2':200},tracked_tick_fraction=.7)

    def test_config_and_companion_identity(self):
        with tempfile.TemporaryDirectory()as directory:
            p=Path(directory)/'fixture.json';fixture=self.fixture();p.write_text(json.dumps(fixture));self.assertEqual(f.load(p),fixture)
            save=Path(directory)/'input.sav'
            for k,suffix in [('sav',''),('mnm','.mnm'),('mnt','.mnt')]:
                raw=k.encode();Path(str(save)+suffix).write_bytes(raw);fixture['seed_sha256'][k]=hashlib.sha256(raw).hexdigest()
            f.verify_seed(fixture,save);Path(str(save)+'.mnt').write_bytes(b'changed')
            with self.assertRaises(ValueError):f.verify_seed(fixture,save)

    def test_invalid_authored_route_refuses(self):
        for key,value in [('camera_rotations',True),('population',257),('leg_seconds',0),('actors',[19,19]),('seed_sha256',{'sav':'0'*64}),('focus_group',1)]:
            data=self.fixture();data[key]=value
            with tempfile.TemporaryDirectory()as directory:
                p=Path(directory)/'fixture.json';p.write_text(json.dumps(data))
                with self.subTest(key=key),self.assertRaises(ValueError):f.load(p)

    def test_optional_startup_warmup_is_bounded(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'fixture.json'
            data = self.fixture()
            for seconds in (1, 20, 30, 0, 31, 2.5, True):
                data['warmup_seconds'] = seconds
                path.write_text(json.dumps(data))
                with self.subTest(seconds=seconds):
                    if type(seconds) is int and 1 <= seconds <= 30:
                        self.assertEqual(f.load(path), data)
                    else:
                        with self.assertRaisesRegex(ValueError, 'warmup_seconds'):
                            f.load(path)

    def test_fixed_even_alternating_input_count(self):
        for seconds in [10,40,300]:
            route=f.legs(self.fixture(),seconds);self.assertGreaterEqual(len(route),8);self.assertEqual(len(route)%2,0)
            self.assertTrue(all(a!=b for a,b in zip(route,route[1:])))
        with self.assertRaises(ValueError):f.legs(self.fixture(),0)

    def test_completed_movement_qualifies_only_measured_scope(self):
        trace,summary=self.observations();self.assertTrue(f.qualify(self.fixture(),trace,summary,(0,500),8)['fixture_qualified'])
        self.assertFalse(f.qualify(self.fixture(),trace,summary,(0,500),10)['fixture_qualified'])
        result=f.qualify(self.fixture(),trace,summary,(300,500));self.assertFalse(result['fixture_qualified']);self.assertTrue(result['coverage_gaps'])

    def test_static_positions_cannot_qualify_from_pending_orders(self):
        trace,summary=self.observations()
        for r in trace['rows']:r['fine_position']=[0,0,4]
        self.assertFalse(f.qualify(self.fixture(),trace,summary,(0,500))['fixture_qualified'])

    def test_population_tracking_identity_and_calibration_fail_closed(self):
        for mutation in ['population','unknown','tracking','identity','goal','refused','footer','cap']:
            trace,summary=self.observations()
            if mutation=='population':summary['minimum_population']=11
            if mutation=='unknown':summary['population_unavailable']=True
            if mutation=='tracking':summary['tracked_tick_fraction']=.01
            if mutation=='identity':trace['rows'][-1]['generation']=2
            if mutation=='goal':trace['rows'][0]['original_goal']=[10,36,16]
            if mutation=='refused':trace['rows'][0]['outcome']='no_space'
            if mutation=='footer':trace['completed']=False
            if mutation=='cap':trace['capped']=True
            with self.subTest(mutation=mutation):self.assertFalse(f.qualify(self.fixture(),trace,summary,(0,500))['fixture_qualified'])


if __name__=='__main__':unittest.main()
