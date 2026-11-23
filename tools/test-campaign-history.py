#!/usr/bin/env python3
"""PE32 campaign history policy, hash-bound persistence and synthetic replay lifecycle controls."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
from coverage_evidence import write_report

ROOT=Path(__file__).resolve().parents[1]


def module(name,path):
    spec=importlib.util.spec_from_file_location(name,ROOT/path)
    value=importlib.util.module_from_spec(spec);spec.loader.exec_module(value);return value


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--prefix',required=True,type=Path)
    p.add_argument('--report',required=True)
    p.add_argument('--original-root',type=Path,default=ROOT)
    a=p.parse_args()
    env={k:v for k,v in os.environ.items() if not k.startswith('MNM_')}
    env.update(WINEPREFIX=str(a.prefix.resolve()),WINEDEBUG='-all')
    subprocess.run(['wineserver','-w'],env=env,check=True,timeout=5)
    parent=ROOT/'working/tests/campaign-history-adapter';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent));print(out,flush=True)
    report=dict(schema=1,success=False,scope=__doc__,output=str(out))
    subprocess.run([a.original_root/'tools/original-manifest.sh','verify'],check=True)
    try:
        exporter=module('history_export','tools/export-menu-support.py')
        data=exporter.pinned_image(a.original_root/'original/Arcane_Nocd/Chaos.exe')
        header='/* Admission bytes and add-inventory body from the pinned No-CD image. */\n'
        anchors=[(0x4ea5a0,7),(0x4ea280,7),(0x551a50,5),(0x46b300,5),(0x5c6a74,4),(0x590bd0,9),
                 (0x550130,8),(0x597850,8),(0x597870,8),(0x557040,8),(0x552310,8),(0x4a0e80,8)]
        report['original_anchors']=[]
        header+='static const struct { unsigned address,size; unsigned char bytes[9]; } anchors[]={\n'
        for start,size in anchors:
            at=exporter.image_offset(data,start,size)
            report['original_anchors'].append(dict(address=start,size=size,hex=data[at:at+size].hex()))
            header+='{'+hex(start)+','+str(size)+',{'+','.join(hex(v) for v in data[at:at+size])+'}},\n'
        header+='};\n'
        travel_anchors=[(address,8) for address in [0x592e90,0x593560,0x577580,0x577610,0x59cae2,0x59c4c3,0x56cf00,0x552105,0x552167]]+[(0x55181f,7),(0x55072d,6),(0x5512ed,5),(0x551ace,5)]
        header+='static const struct { unsigned address,size; unsigned char bytes[8]; } travel_anchors[]={\n'
        report['travel_anchors']=[]
        for start,size in travel_anchors:
            at=exporter.image_offset(data,start,size);raw=data[at:at+size]
            header+='{'+hex(start)+','+str(size)+',{'+','.join(hex(v) for v in raw)+'}},\n'
            report['travel_anchors'].append(dict(address=start,size=size,hex=raw.hex()))
        header+='};\n'
        at=exporter.image_offset(data,0x590bd0,0x3e)
        header+='static const unsigned char add_body[]={'+','.join(hex(v) for v in data[at:at+0x3e])+'};\n'
        (out/'history_fixture_bytes.h').write_text(header)
        module('history_build','tools/build-menu-observer.py').build(out)
        flags=['clang','--target=i686-pc-windows-msvc','-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-mno-sse','-mno-mmx','-Wall','-Wextra','-Werror','-I',str(out)]
        with (out/'build.log').open('w') as log:
            subprocess.run(flags+['-MD','-MF',str(out/'reference.d'),'-c',str(ROOT/'tests/campaign-history-reference.c'),'-o',str(out/'reference.obj')],stdout=log,stderr=subprocess.STDOUT,check=True)
            subprocess.run(flags+['-c',str(ROOT/'tests/campaign-travel-start-probe.S'),'-o',str(out/'start-probe.obj')],stdout=log,stderr=subprocess.STDOUT,check=True)
            subprocess.run(['lld-link','/machine:x86','/entry:start','/subsystem:console','/base:0x400000','/dynamicbase:no','/nodefaultlib','/safeseh:no','/timestamp:0','/out:'+str(out/'reference.exe'),str(out/'reference.obj'),str(out/'start-probe.obj'),str(out/'campaign_ui_entry.obj'),str(out/'kernel32.lib'),str(out/'user32.lib')],stdout=log,stderr=subprocess.STDOUT,check=True)
            subprocess.run(flags+['-c',str(ROOT/'tests/campaign-history-renderer-fixture.c'),'-o',str(out/'renderer.obj')],stdout=log,stderr=subprocess.STDOUT,check=True)
            subprocess.run(['lld-link','/dll','/machine:x86','/entry:DllMain@12','/nodefaultlib','/safeseh:no','/timestamp:0','/out:'+str(out/'MnmRender.dll'),'/export:RenderPrepareStorageV1=_RenderPrepareStorageV1@4','/export:HistoryPanelControl=_HistoryPanelControl@4',str(out/'renderer.obj'),str(out/'kernel32.lib')],stdout=log,stderr=subprocess.STDOUT,check=True)
        report['sources']=json.loads((out/'manifest.json').read_bytes())['compiled_sources']
        for path in ['tools/test-campaign-history.py','tools/build-menu-observer.py','tools/export-menu-support.py','tests/campaign-history-reference.c','tests/campaign-travel-start-probe.S','tests/campaign-history-renderer-fixture.c','tools/menu_save_store.py','tests/test-menu-save-store.py']:
            report['sources'][path]=hashlib.sha256((ROOT/path).read_bytes()).hexdigest()
        with (out/'wine.log').open('w') as log:
            result=subprocess.run(['wine',str(out/'reference.exe')],env=env,cwd=out,stdout=log,stderr=subprocess.STDOUT,timeout=45)
        report.update(exit_code=result.returncode,original_sha256=exporter.HASH,
                      checks='disabled no-op; every admission byte mutation refuses before writes; repeated installation refusal; original Save/Load trampoline stack boundaries; real BCrypt save-hash binding and binary sidecar; unknown history; original script item catalog; XP/difficulty/missing/all tooltip; key repeat/forwarding; campaign XP400 to450 after replay score100 to150; lower score120 and abandoned attempts pay zero; actual original add-inventory bytecode merges new ingredients; pending Load phase ordering; ordinary storage blocked during replay; failed original Load preserves recovery; changed save rejects companion; invalid record decode is transactional; original LastError preservation')
        if result.returncode:raise ValueError('PE32 fixture failed: '+str(result.returncode))
        controls=subprocess.run(['python3',str(ROOT/'tests/test-menu-save-store.py')],capture_output=True,text=True,timeout=30)
        report['save_store_tests']=dict(exit_code=controls.returncode,output=controls.stdout+controls.stderr)
        if controls.returncode:raise ValueError('Save-store controls failed')
        report['wine_version']=subprocess.check_output(['wine','--version'],text=True).strip()
        report['renderer_controls']='Absent owner permits legacy path; present owner must export/admit consumer1 before Load. Refused replay preserves campaign and forwards original key once; refused return remains pending and retries once. LastError is preserved.'
        report['travel_admission_bytes']=sum(size for _,size in travel_anchors)
        report['starting_access_gate_cases']=3*2*2*19*128
        report['travel_controls']='Bound metadata encode/decode, original-save hash mismatch, missing legacy companion, reserved/profile/future-snapshot refusal; unvisited/repeated/busy/roster/renderer refusal; every admitted serializer/transition/encounter/start-access byte mutation refuses before writes; repeated installation refusal. Starting-access policy checks and modeled internal flag/hover/click frames verify all GPRs, EFLAGS and exact ESP. Actual encounter entry and original serializers are covered only by separate live travel proof. Fixture mutable state is isolated above its original-address arena.'
        report['artifacts']={str(out/name):hashlib.sha256((out/name).read_bytes()).hexdigest() for name in ['reference.exe','MnmRender.dll','history_fixture_bytes.h','wine.log','build.log']}
        report['sources_stable']=all(hashlib.sha256((ROOT/path).read_bytes()).hexdigest()==digest for path,digest in report['sources'].items())
        if not report['sources_stable']:raise ValueError('Sources changed')
        report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError) as error:
        report['error']=str(error)
    finally:
        subprocess.run([a.original_root/'tools/original-manifest.sh','verify'],check=True)
    digest=write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],sha256=digest,error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__=='__main__':raise SystemExit(main())
