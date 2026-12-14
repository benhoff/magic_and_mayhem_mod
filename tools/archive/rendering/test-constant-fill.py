#!/usr/bin/env python3
"""Check actual PE32 bulk-fill bytes, unaligned tails and surrounding sentinels."""
import argparse,hashlib,json,os,subprocess,tempfile
from pathlib import Path
from coverage_evidence import write_report
ROOT=Path(__file__).resolve().parents[1]
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--prefix',required=True,type=Path,help='Stopped task-owned Wine prefix under working/')
    p.add_argument('--report',required=True)
    a=p.parse_args();prefix=a.prefix.resolve()
    if not prefix.is_relative_to(ROOT/'working') or not prefix.is_dir():p.error('Require an existing owned prefix')
    parent=ROOT/'working/tests/constant-fill';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
    sources={n:sha(ROOT/n) for n in ['tools/test-constant-fill.py','tests/constant-fill-test.c','runtime/render/constant_fill.h','runtime/shadow/win32_min.h']}
    report=dict(schema=1,success=False,kind='pe32_constant_fill_controls',sources=sources,original_game_runs=0,
                cases=4*8*19*6+4*2*6,scope=__doc__,artifacts=str(out.relative_to(ROOT)))
    env={k:v for k,v in os.environ.items() if not k.startswith(('MNM_','WINE'))}
    env.update(WINEPREFIX=str(prefix),WINEDEBUG='-all')
    def run(args):
        with (out/'execution.log').open('ab') as f:
            subprocess.run([str(x) for x in args],cwd=out,env=env,stdout=f,stderr=subprocess.STDOUT,check=True,timeout=90)
    try:
        run(['wineserver','-w'])
        (out/'kernel32.def').write_text('LIBRARY KERNEL32.dll\nEXPORTS\nGetLastError@0\nSetLastError@4\nExitProcess@4\n')
        run(['llvm-dlltool','-m','i386','--kill-at','-d',out/'kernel32.def','-l',out/'kernel32.lib'])
        run(['clang','--target=i686-pc-windows-msvc','-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-mno-sse','-mno-mmx','-Wall','-Wextra','-Werror','-c',ROOT/'tests/constant-fill-test.c','-o',out/'fixture.obj'])
        run(['lld-link','/machine:x86','/entry:start','/subsystem:console','/nodefaultlib','/safeseh:no','/timestamp:0','/out:'+str(out/'fixture.exe'),out/'fixture.obj',out/'kernel32.lib'])
        report['binary_sha256']=sha(out/'fixture.exe');run(['wine',out/'fixture.exe'])
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items())
        report['success']=report['sources_stable']
    except (OSError,ValueError,subprocess.SubprocessError) as e:report['error']=str(e)
    report['log_sha256']=sha(out/'execution.log')
    write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(report,indent=2));return 0 if report['success'] else 1
if __name__=='__main__':raise SystemExit(main())
