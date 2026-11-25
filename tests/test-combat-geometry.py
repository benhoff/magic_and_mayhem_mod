#!/usr/bin/env python3
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'tools'))
from combat_geometry import decode_geometry,replay_cases,attack_exits
from combat_trace_launch import authorize

class GeometryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.trace=Path(os.environ['MNM_GEOMETRY_TRACE']).read_bytes();cls.geometry=Path(os.environ['MNM_GEOMETRY_INPUT']).read_bytes();cls.binary=Path(os.environ['MNM_GEOMETRY_REPLAY'])
        cls.paired=decode_geometry(cls.geometry,cls.trace)

    def run_replay(self,data=None,budget=4096,ok=True):
        with tempfile.TemporaryDirectory() as temp:
            p=Path(temp)/'geometry.bin';p.write_bytes(self.geometry if data is None else data)
            r=subprocess.run([self.binary,p,str(budget),'64:2'],capture_output=True,timeout=60)
        if not ok:self.assertNotEqual(r.returncode,0);return
        self.assertEqual(r.returncode,0,r.stderr.decode());return json.loads(r.stdout)['cases'][0]

    def mutate(self,change):
        data=bytearray(self.geometry);record=next(r for r in self.paired['records']if r['sequence']==64);offset=record['offset'];h=struct.unpack_from('<32I',data,offset);change(data,offset,h)
        end=offset+h[1]-16;digest=2166136261
        for byte in data[offset:end]:digest=((digest^byte)*16777619)&0xffffffff
        struct.pack_into('<I',data,end+12,digest);return bytes(data)

    def test_complete_pair_and_state_exit(self):
        self.assertEqual(len(self.paired['records']),8);cases,refused=replay_cases(self.paired)
        self.assertIn((64,2),cases);self.assertNotIn((1,2),cases);self.assertEqual(refused[0]['reason'],'stationary_continuity_unproven')
        exits=attack_exits(self.paired['trace'],0);self.assertEqual([(r['slot'],r['sequence'],r['same_target'])for r in exits],[(1,79,True)])
        self.assertIn('unproven',exits[0]['cause'])

    def test_actual_allocator_and_route_certificates(self):
        case=self.run_replay();self.assertEqual(len(case['assignments']),2)
        self.assertTrue(any(a['status']=='assigned'for a in case['assignments']))
        routes=[c for c in case['candidates']if c['route_certified'] is True];self.assertTrue(routes)
        original={0:(8,8,1),1:(11,8,1)}
        claims=set()
        for a in case['assignments']:
            self.assertIn(a['status'],('assigned','holding'))
            x,y,z=a['position'];foot={( (x+dx)%32,(y+dy)%32,z+dz)for dx in range(2)for dy in range(2)for dz in range(2)}
            self.assertFalse(claims&foot);claims|=foot
        for route in routes:
            self.assertEqual(tuple(route['path'][0]),original[route['slot']]);self.assertEqual(route['path'][-1],route['position'])
            for a,b in zip(route['path'],route['path'][1:]):
                dx=min(abs(a[0]-b[0]),32-abs(a[0]-b[0]));dy=min(abs(a[1]-b[1]),32-abs(a[1]-b[1]));self.assertTrue(0<max(dx,dy)<=1);self.assertEqual(a[2],b[2])
            for x,y,z in route['path']:
                footprint={( (x+dx)%32,(y+dy)%32,z+dz)for dx in range(2)for dy in range(2)for dz in range(2)}
                peer=original[1-route['slot']]
                blocked={(peer[0]+dx,peer[1]+dy,peer[2]+dz)for dx in range(2)for dy in range(2)for dz in range(2)}
                blocked|={(14,8,1),(14,8,2)}
                self.assertFalse(footprint&blocked)
            self.assertTrue(route['standing']and route['reach'])

    def test_unproven_route_does_not_admit_legal_endpoint(self):
        case=self.run_replay(budget=0)
        self.assertTrue(any(c['standing']and c['reach']for c in case['candidates']))
        self.assertFalse(any(c['route_certified'] is True for c in case['candidates']))
        self.assertTrue(all(a['status']=='waiting'and a['position'] is None for a in case['assignments']))
        self.assertTrue(all(s['budget_exhausted']for s in case['searches']))

    def test_trailing_footprint_voxel_blocks_standing(self):
        def block(data,offset,h):
            cell=offset+128+h[19]+h[20]+(1*1024+8*32+13)*12
            struct.pack_into('<H',data,cell+10,0x4000)
        data=self.mutate(block);decode_geometry(data,self.trace)
        result=self.run_replay(data)
        candidate=next(c for c in result['candidates']if c['slot']==1 and c['position']==[12,8,1])
        self.assertFalse(candidate['standing']);self.assertIsNone(candidate['reach']);self.assertIsNone(candidate['route_certified'])

    def test_diagonal_reach_uses_dedicated_probe_parameters(self):
        # This obstacle is outside the one-cell melee probe, but inside a
        # width-two destination probe. Substituting attacker parameters rejects.
        def block(data,offset,h):
            cell=offset+128+h[19]+h[20]+(1*1024+8*32+15)*12
            struct.pack_into('<H',data,cell+10,0x4000)
        result=self.run_replay(self.mutate(block))
        candidate=next(c for c in result['candidates']if c['slot']==0 and c['position']==[12,6,1])
        self.assertTrue(candidate['standing']);self.assertTrue(candidate['reach'])

    def test_unsupported_melee_movement_and_layer_are_excluded(self):
        for field,value,slot,reason in ((1,18,1,'unsupported_melee_type'),(34,1,1,'movement_active'),(10,2,0,'different_layer')):
            def change(data,offset,h):
                actor=offset+128+sum(h[19:23])+slot*256
                struct.pack_into('<I',data,actor+field*4,value)
            case=self.run_replay(self.mutate(change))
            self.assertIn(dict(slot=slot,reason=reason),case['excluded'])
            self.assertNotIn(slot,[a['slot']for a in case['assignments']])

    def test_moving_peer_reserves_its_next_footprint(self):
        def change(data,offset,h):
            actor=offset+128+sum(h[19:23])+256
            for field,value in ((34,1),(26,12),(27,6),(28,1)):
                struct.pack_into('<I',data,actor+field*4,value)
        case=self.run_replay(self.mutate(change))
        candidate=next(c for c in case['candidates']if c['slot']==0 and c['position']==[12,6,1])
        self.assertFalse(candidate['standing']);self.assertIsNone(candidate['route_certified'])

    def test_routes_and_footprints_wrap_at_map_seam(self):
        def change(data,offset,h):
            cells=offset+128+h[19]+h[20];old=bytes(data[cells:cells+h[21]])
            for z in range(8):
                for y in range(32):
                    for x in range(32):
                        source=(z*1024+y*32+x)*12;target=(z*1024+y*32+(x+20)%32)*12
                        data[cells+target:cells+target+12]=old[source:source+12]
            actors=offset+128+sum(h[19:23])
            for slot,x in ((0,28),(1,31),(2,2)):
                struct.pack_into('<I',data,actors+slot*256+8*4,x)
                struct.pack_into('<I',data,actors+slot*256+11*4,x*16)
        case=self.run_replay(self.mutate(change))
        self.assertEqual(len(case['assignments']),2)
        routes=[c['path']for c in case['candidates']if c['route_certified']is True]
        self.assertTrue(any(abs(a[0]-b[0])==31 for path in routes for a,b in zip(path,path[1:])))

    def test_pair_cannot_mix_actor_or_epoch(self):
        for index in (3,4,5,6,7,8,10,11,12):
            data=self.mutate(lambda d,o,h,i=index:struct.pack_into('<I',d,o+i*4,h[i]+1))
            with self.assertRaises(ValueError):decode_geometry(data,self.trace)
        def actor(data,offset,h):
            at=offset+128+sum(h[19:23]);struct.pack_into('<I',data,at+4*4,99)
        with self.assertRaisesRegex(ValueError,'actor projections'):decode_geometry(self.mutate(actor),self.trace)

    def test_fail_closed_envelopes_and_cpp_decoder(self):
        for data in (self.geometry[:-1],self.geometry[:-64],self.geometry+b'X',b'bad',self.geometry[:80]):
            with self.assertRaises(ValueError):decode_geometry(data,self.trace)
            self.run_replay(data,ok=False)
        last=self.paired['records'][-1];short=bytearray(self.geometry[:last['offset']]);short.extend(struct.pack('<16I',3,7,7,1,*([0]*12)))
        with self.assertRaises(ValueError):decode_geometry(short,self.trace)
        self.run_replay(short,ok=False)
        corrupt=bytearray(self.geometry);corrupt[200]^=1
        with self.assertRaises(ValueError):decode_geometry(corrupt,self.trace)
        self.run_replay(corrupt,ok=False)
        data=self.mutate(lambda d,o,h:struct.pack_into('<I',d,o+128+4,0))
        with self.assertRaisesRegex(ValueError,'table layout'):decode_geometry(data,self.trace)
        self.run_replay(data,ok=False)

    def test_launcher_opt_in_and_fresh_output(self):
        metadata=dict(combat_trace=True,original_gameplay=False,origin='menu_action_bridge',native_render=True,native_draw=True,resident_world=True,campaign_observe=True)
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);env=dict(MNM_COMBAT_TRACE_ACTIVE='1');authorize(root,metadata,env);self.assertNotIn('MNM_COMBAT_GEOMETRY',env)
            env=dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_GEOMETRY_ACTIVE='1');authorize(root,metadata,env);self.assertTrue(env['MNM_COMBAT_GEOMETRY'].endswith('combat-geometry.bin'))
            for flags in (dict(MNM_COMBAT_GEOMETRY_ACTIVE='0'),dict(MNM_COMBAT_GEOMETRY='Z:inherited')):
                with self.assertRaises(ValueError):authorize(root,metadata,dict(MNM_COMBAT_TRACE_ACTIVE='1',**flags))
            (root/'combat-geometry.bin').symlink_to(root/'absent')
            with self.assertRaisesRegex(ValueError,'stale'):authorize(root,metadata,dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_GEOMETRY_ACTIVE='1'))
        with self.assertRaises(ValueError):authorize(Path('/tmp'),dict(combat_trace=False),dict(MNM_COMBAT_GEOMETRY_ACTIVE='1'))

if __name__=='__main__':unittest.main()
