"""Independent synthetic wire input and native shadow/corruption controls."""
import copy
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from combat_live import decode_live,fnv,timeline
from combat_trace_launch import authorize

def pack(v):return struct.pack('<'+str(len(v))+'I',*v)
def put(out,at,v):struct.pack_into('<I',out,at,v)

def fixture():
    actor=[0]*64
    for i,v in {0:5,1:17,2:0,3:1,4:100,5:0x780000,6:2,7:2,8:1,9:3,10:1,13:16,14:1,52:1}.items():actor[i]=v
    target=[2,17,1,1,100,1,2,6,4,2,96,64,32,0,0,0x780000]
    obj=bytearray(0xd07);profile=bytearray(0x198);terrain=bytearray(2*0x164);cells=bytearray(384*12)
    for at,v in {0:5,4:1,8:1,12:3,16:1,0x1c:16,0xa8:17,0xac:0x780000,0xe4:100,0x5ec:1}.items():put(obj,at,v)
    for at,v in {8:2,12:2,0x44:1}.items():put(profile,at,v)
    put(terrain,0x164+0x94,16);put(terrain,0x164+0xb0,8)
    for y in range(8):
        for x in range(8):struct.pack_into('<H',cells,((64 if x>=4 else 0)+y*8+x)*12,1)
    sizes=[32,24,len(cells),len(terrain),len(obj),len(profile),0x5c9]
    body=b'MNMWLD01'+pack([0x700000+5*0xe4b,8,8,6,64,1,4096,6,4,2,1,720,struct.unpack('<I',struct.pack('<f',.969))[0],0x760000,*sizes])+pack([i*8 for i in range(8)])+pack([i*64 for i in range(6)])+cells+terrain+obj+profile+bytes(0x5c9)
    rows=[]
    def row(kind,slot,world,order=1,intent=1,generation=1,epoch=1,pending=0,eligible=False,index=0):
        r=[0]*128
        for i,v in {0:1,1:len(rows)+1,2:world,3:10+world,4:kind,5:slot,6:generation,7:epoch,8:epoch,10:7,11:order,12:intent,13:3 if intent==1 else 0,14:1 if intent==1 else 0,15:pending,19:world,21:0x700000,22:0x760000}.items():r[i]=v
        if slot==5:
            r[32:96]=actor;r[24]=100;r[25]=1;r[26]=1;r[29]=0x780000
        if eligible:r[96:112]=target;r[112]=index;r[113]=1;r[114]=world
        if kind==3:r[117:120]=[5,21,2]
        rows.append(r);return r
    row(4,5,0)
    row(1,5,1,eligible=True,index=1)
    row(1,5,2,eligible=True,index=2)
    row(3,5,2,pending=1)
    row(5,5,2,order=2,intent=2)
    row(1,5,3,order=2,intent=2)
    row(2,2,3,order=0,intent=0,generation=2)
    row(1,5,4,order=2,intent=0,epoch=2)
    return rows,body

def encode(rows,body):
    blobs=[]
    for r in rows:
        if r[112]:blobs.append(pack([1,len(body)+64,r[2],r[1],r[6],r[11],r[14],r[7],r[19],4096,fnv(body),len(body),0,0,0,0])+body)
    footer=pack([3,len(rows),max(r[2]for r in rows),2,0,0,0,0,len(blobs),sum(map(len,blobs)),0,0,0,0,0,0])
    records=[]
    for r in rows:r=r[:];r[127]=fnv(pack(r[:127]));records.append(pack(r))
    return pack([0x4c4d4e4d,0x31305649,1,128,8192,5,0x40209ca7,0,0,0,0,0,0,0,0,0])+b''.join(records)+footer,pack([0x434d4e4d,0x3130574c,1,16,16,32*1024*1024,0x40209ca7,5,64*1024*1024,0,0,0,0,0,0,0])+b''.join(blobs)+footer

class Tests(unittest.TestCase):
    def setUp(self):self.rows,self.body=fixture();self.data,self.world=encode(self.rows,self.body)
    def test_completed(self):
        d=decode_live(self.data,self.world);self.assertEqual(len(d['records']),8);self.assertEqual(len(d['worlds']),2)
    def test_corruption(self):
        for offset in (0,64+4,64+127*4,len(self.data)-1):
            raw=bytearray(self.data);raw[offset]^=1
            with self.assertRaises(ValueError):decode_live(bytes(raw),self.world)
        for length in (1,64,100):
            with self.assertRaises(ValueError):decode_live(self.data[:-length],self.world)
        raw=bytearray(self.world);raw[128]^=1
        with self.assertRaises(ValueError):decode_live(self.data,bytes(raw))
    def test_resealed_invalid(self):
        for n,field,value in [(1,15,1),(1,14,0),(1,23,1),(1,116,1),(1,66,1),(1,119,1),(1,115,1),(4,11,1),(4,12,1),(6,12,1),(7,7,4),(1,10,8),(1,112,2)]:
            rows=copy.deepcopy(self.rows);rows[n][field]=value;a,b=encode(rows,self.body)
            with self.subTest(n=n,field=field),self.assertRaises(ValueError):decode_live(a,b)
    def test_native_shadow(self):
        binary=os.environ.get('MNM_LIVE_SHADOW')
        if not binary:self.skipTest('Native consumer not supplied')
        with tempfile.TemporaryDirectory()as temp:
            p=timeline(decode_live(self.data,self.world),self.world,Path(temp)/'inputs')
            result=subprocess.run([binary,p],capture_output=True,text=True,check=True)
            rows=[json.loads(line)for line in result.stdout.splitlines()]
            snapshots=[r for r in rows if r['state']=='frozen_snapshot']
            self.assertEqual(len(snapshots),2);self.assertEqual(snapshots[0]['phase'],'approaching');self.assertTrue(snapshots[1]['reused'])
            self.assertTrue(all(r['destination']is None for r in rows if r['sequence']>=4))
            # Retaining a revision after modifying even an irrelevant byte is
            # rejected by the actual native consumer, not just this decoder.
            world=Path(temp)/'inputs/world-2.bin';raw=bytearray(world.read_bytes());raw[-1]^=1;world.write_bytes(raw)
            self.assertNotEqual(subprocess.run([binary,p],capture_output=True).returncode,0)
    def test_launch_admission(self):
        metadata=dict(combat_trace=True,campaign_observe=True,original_gameplay=False,origin='menu_action_bridge',native_render=True,native_draw=True,resident_world=True,rts_controls=True)
        env=dict(MNM_COMBAT_TRACE_ACTIVE='1',MNM_COMBAT_LIVE_ACTIVE='1',MNM_COMBAT_LIVE_SLOT='5')
        with tempfile.TemporaryDirectory()as temp:
            root=Path(temp);out=dict(env);authorize(root,metadata,out)
            self.assertTrue(out['MNM_COMBAT_LIVE'].endswith('combat-live.bin'))
            for key in ('crowd_navigation','crowd_yield','navigation_performance'):
                with self.subTest(key=key),self.assertRaises(ValueError):authorize(root,dict(metadata,**{key:True}),dict(env))
            for changes in ({'MNM_COMBAT_LIVE_SLOT':'256'},{'MNM_COMBAT_LIVE_SLOT':'-1'},{'MNM_COMBAT_LIVE_SLOT':'0000'},{'MNM_COMBAT_LIVE':'foreign'}):
                with self.subTest(changes=changes),self.assertRaises(ValueError):authorize(root,metadata,dict(env,**changes))
            (root/'combat-live-world.bin').symlink_to(root/'missing')
            with self.assertRaises(ValueError):authorize(root,metadata,dict(env))

if __name__=='__main__':unittest.main()
