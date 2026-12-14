#!/usr/bin/env python3
import copy
from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from crowd_recovery import summarize

class Recovery(unittest.TestCase):
    def fixture(self):
        identity=dict(session=1,order=1,slot=2,owner=1)
        peer=dict(slot=3,generation=4,owner=1,idle=True,position=[5,5,2])
        nav=dict(rows=[dict(identity,kind='plan'),dict(identity,kind='sample',tick=10,
            outcome='quiet',contact='occupied',occupant=peer),dict(identity,kind='sample',
            tick=25,outcome='moved')],plan_results={'unchanged':1},observations={'quiet':1,'moved':1})
        event=dict(event='appended',session=1,order=1,mover=2,blocker=3,generation=4,
                   previous=[5,5,2],goal=[6,5,2],owner=1,tick=20,clock_ms=100)
        gp=[(1,1,0,90,3,17,1,1,100,5,5,2,1,1,0xffffffff,0),
            (2,1,0,150,3,17,1,1,100,6,5,2,1,1,0xffffffff,0)]
        return nav,dict(events={'appended':1},rows=[event]),gp

    def test_all_three_outcomes_are_required(self):
        nav,yielding,gp=self.fixture()
        self.assertTrue(summarize(nav,yielding,gp)['movement_recovery_verified'])
        for mutate in ('append','contact','progress','pose','clock','death','owner','generation'):
            n,y,g=copy.deepcopy((nav,yielding,gp))
            if mutate=='append':y['rows']=[]
            if mutate=='contact':n['rows'][1]['occupant']['idle']=False
            if mutate=='progress':n['rows']=n['rows'][:-1]
            if mutate=='pose':g=[]
            if mutate=='clock':del y['rows'][0]['clock_ms']
            if mutate=='generation':n['rows'][1]['occupant']['generation']=5
            if mutate in ('death','owner'):
                row=list(g[1]);row[8 if mutate=='death' else 6]=0;g[1]=tuple(row)
            with self.subTest(mutate=mutate):self.assertFalse(summarize(n,y,g)['movement_recovery_verified'])

    def test_unfinished_prefix_never_establishes_recovery(self):
        n,y,g=self.fixture();n['completed']=False
        with self.assertRaises(ValueError):summarize(n,y,g)

    def test_busy_and_same_group_are_not_idle_outsiders(self):
        nav,y,gp=self.fixture();nav['rows'][1]['occupant']['idle']=False
        self.assertEqual(summarize(nav,y,gp)['idle_outside_group_contacts'],0)
        nav,y,gp=self.fixture();nav['rows'].append(dict(session=1,order=1,slot=3,kind='plan'))
        self.assertEqual(summarize(nav,y,gp)['idle_outside_group_contacts'],0)

    def test_process_clock_wrap_and_pre_append_pose(self):
        nav,y,gp=self.fixture();y['rows'][0]['clock_ms']=0xfffffff0
        row=list(gp[0]);row[3]=0xffffffe0;gp[0]=tuple(row)
        self.assertTrue(summarize(nav,y,gp)['movement_recovery_verified'])
        y['rows'][0]['clock_ms']=200
        self.assertFalse(summarize(nav,y,gp)['movement_recovery_verified'])

if __name__=='__main__':unittest.main()
