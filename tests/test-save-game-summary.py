#!/usr/bin/env python3
"""Supply independently encoded saves to the read-only UI/controller checks."""
import hashlib
import contextlib
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('cfg_fixture',ROOT/'tools/decode-cfg.py')
cfg=importlib.util.module_from_spec(spec)
spec.loader.exec_module(cfg)

def packed(payload,*,nocd=True):
    checksum=cfg.alternating_checksum(payload)
    data=bytearray(struct.pack('<5I',0x12345678,len(payload),checksum,checksum,0)+payload)
    rng=cfg.CipherGenerator(0x12345678)
    end=4+(len(data)-4)//4*4
    for at in range(4,end,4):struct.pack_into('<I',data,at,struct.unpack_from('<I',data,at)[0]^rng.next())
    for i in range(len(data)-end):data[end if nocd else end+i]^=rng.next()&255
    return data

def save(*,world=False,realm=b'Celtic',player=0,location=2,bad_owner=False):
    data=bytearray(struct.pack('<3I',0x564153,20,0));data.extend(bytes(0x200))
    data.extend(bytes(0x543)*80)
    block=bytearray(0x13dc);block[:len(realm)]=realm
    struct.pack_into('<3i',block,0x100,player,3,-1)
    struct.pack_into('<i',block,0xfcc,location)
    # Region1 maps to the first stored owner slot. Dormant slots deliberately
    # remain zero to catch incorrect full-array progress counts.
    struct.pack_into('<5i',block,0x138c,0,1,2,0,99 if bad_owner else 1)
    data.extend(block);data.extend(bytes(0x16c+0x18+0x3268));data.extend(struct.pack('<3I',0,0,0x17 if world else 0))
    if world:data.extend(bytes(24)+b'opaque-world')
    return packed(data)

def main():
    parent=ROOT/'working/tests/save-screen-details';parent.mkdir(parents=True,exist_ok=True)
    retained=os.environ.get('MNM_SAVE_DETAILS_FIXTURE_ROOT')
    if retained:
        target=Path(retained).resolve()
        assert target.is_relative_to(ROOT/'working') and not target.exists(),'Use fresh owned fixture output'
        target.mkdir(parents=True)
    context=contextlib.nullcontext(str(target)) if retained else tempfile.TemporaryDirectory(prefix='fixture-',dir=parent)
    with context as temporary:
        root=Path(temporary);game=root/'game';(game/'Save').mkdir(parents=True)
        cases={'campaign':{},'mission':{'world':True},'unknown':{'realm':b'Other'},'invalid-player':{'player':80},'invalid-owner':{'bad_owner':True},'region-zero':{'location':0},'region-high':{'location':19}}
        for name,options in cases.items():(game/'Save'/f'{name}.sav').write_bytes(save(**options))
        (game/'Save/corrupt.sav').write_bytes(b'not-a-save')
        region=game/'Interface/RealmViewer/Generic';region.mkdir(parents=True)
        (region/'Celtic_Region_02.txt').write_bytes(b'Forest of Pain\r\n')
        config=game/'Realms/Celtic';config.mkdir(parents=True)
        (config/'RealmView.cfg').write_bytes(b'[GENERAL]\nregionCount=6\n')
        (root/'no-config/Save').mkdir(parents=True);shutil.copyfile(game/'Save/campaign.sav',root/'no-config/Save/campaign.sav')
        for count in ('-2147483648','2147483647','1','21','not-a-number'):
            invalid=root/'invalid-config'/count
            (invalid/'Save').mkdir(parents=True);shutil.copyfile(game/'Save/campaign.sav',invalid/'Save/campaign.sav')
            folder=invalid/'Realms/Celtic';folder.mkdir(parents=True)
            (folder/'RealmView.cfg').write_text('[GENERAL]\nregionCount='+count+'\n')
        before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in root.rglob('*') if p.is_file() and p.suffix.lower()!='.png'}
        result=subprocess.run([sys.argv[1],str(root)],env=os.environ|{'QT_QPA_PLATFORM':'offscreen'},check=False)
        assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'Viewing metadata changed a save or asset'
        if not result.returncode:
            # Encrypted installed configuration supplies the same region count.
            (config/'RealmView.cfg').write_bytes(packed(b'[GENERAL]\nregionCount=6\n',nocd=False))
            before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in root.rglob('*') if p.is_file() and p.suffix.lower()!='.png'}
            result=subprocess.run([sys.argv[1],str(root)],env=os.environ|{'QT_QPA_PLATFORM':'offscreen'},check=False)
            assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'Viewing packed configuration changed a save or asset'
        return result.returncode

if __name__=='__main__':raise SystemExit(main())
