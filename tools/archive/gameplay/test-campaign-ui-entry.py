#!/usr/bin/env python3
"""Exercise the actual PE32 campaign draw/period splice ABI in a stopped owned prefix."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ['runtime/menu/campaign_ui_entry.S', 'tests/campaign-ui-entry-reference.c',
           'tests/campaign-ui-entry-reference.S', 'runtime/shadow/win32_min.h',
           'runtime/menu/campaign_ui_policy.h',
           'tools/test-campaign-ui-entry.py']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix', required=True, type=Path)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    prefix = args.prefix.resolve()
    if not prefix.is_relative_to(ROOT/'working') or not (prefix/'system.reg').is_file():
        raise ValueError('Use an existing stopped task-owned prefix under this checkout working/')
    env = {k:v for k,v in os.environ.items() if not k.startswith('MNM_')}
    env.update(WINEPREFIX=str(prefix), WINEDEBUG='-all')
    # Never terminate or share an active producer's Wine server.
    live = subprocess.run(['wineserver', '-w'], env=env, timeout=3)
    if live.returncode:
        raise ValueError('Owned prefix did not stop')
    parent=ROOT/'working/tests/campaign-ui-entry';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
    sources={p:hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in SOURCES}
    report=dict(schema=1,kind='pe32_campaign_ui_splice_abi',success=False,sources=sources,
                prefix=str(prefix),output=str(out),scope='Synthetic machine-code splice ABI and period/owner/thread branches only; not map rendering or original game equivalence.')
    try:
        with (out/'build.log').open('w') as log:
            definition=out/'kernel32.def'
            definition.write_text('LIBRARY KERNEL32.dll\nEXPORTS\nVirtualAlloc@16\nGetCurrentThreadId@0\nGetLastError@0\nSetLastError@4\nExitProcess@4\n')
            subprocess.run(['llvm-dlltool','-m','i386','-D','KERNEL32.dll','-d',str(definition),'-l',str(out/'kernel32.lib'),'--kill-at'],stdout=log,stderr=subprocess.STDOUT,check=True)
            flags=['clang','--target=i686-pc-windows-msvc','-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-mno-sse','-mno-mmx','-Wall','-Wextra','-Werror']
            objects=[]
            for i,p in enumerate(SOURCES[:3]):
                obj=out/f'{i}.obj';objects.append(str(obj))
                subprocess.run(flags+['-c',str(ROOT/p),'-o',str(obj)],stdout=log,stderr=subprocess.STDOUT,check=True)
            subprocess.run(['lld-link','/machine:x86','/entry:start','/subsystem:console','/base:0x400000','/dynamicbase:no','/nodefaultlib','/safeseh:no','/timestamp:0',f'/out:{out/"fixture.exe"}',*objects,str(out/'kernel32.lib')],stdout=log,stderr=subprocess.STDOUT,check=True)
        with (out/'wine.log').open('w') as log:
            result=subprocess.run(['wine',str(out/'fixture.exe')],env=env,stdout=log,stderr=subprocess.STDOUT,timeout=45)
        report.update(exit_code=result.returncode,binary_sha256=hashlib.sha256((out/'fixture.exe').read_bytes()).hexdigest(),abi_cases=128*129,
                      checks='GPR/flags/stack/LastError preservation; 60 periods total1000ms, small lateness recovery, large hitch reset and DWORD wrap; inactive/foreign owner/thread/non50ms period; normal and extra draw continuations; all24 mutated original bytes and wrong base refuse; movement interpolation bounds, arrival/route-change snapping; 20Hz logic deadline/wrap/hitch policy')
        if result.returncode:
            raise RuntimeError(f'PE32 fixture exited {result.returncode}')
        report['sources_unchanged']=all(hashlib.sha256((ROOT/p).read_bytes()).hexdigest()==h for p,h in sources.items())
        if not report['sources_unchanged']:
            raise RuntimeError('Fixture sources changed during execution')
        report['success']=True
    except (OSError,ValueError,RuntimeError,subprocess.SubprocessError) as error:
        report['error']=str(error)
    finally:
        subprocess.run(['wineserver','-w'],env=env,timeout=15,check=True)
    digest=write_report(ROOT,args.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],sha256=digest,output=str(out),error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__=='__main__':
    raise SystemExit(main())
