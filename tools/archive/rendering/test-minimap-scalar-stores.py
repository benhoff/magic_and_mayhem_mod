#!/usr/bin/env python3
"""Execute original/clone PE32 pixel, ABI, private-store and complete-byte guards."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from coverage_evidence import write_report

ROOT=Path(__file__).resolve().parents[1]
HASH='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'

def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--prefix',type=Path,required=True);p.add_argument('--report',required=True);p.add_argument('--claims',type=Path,required=True);a=p.parse_args()
 if not a.prefix.resolve().is_relative_to(ROOT/'working') or a.prefix.is_symlink():p.error('Use a stopped private prefix under this checkout working directory')
 out=Path(tempfile.mkdtemp(prefix='run-',dir=ROOT/'working/timed-fps'))
 names=['tools/test-minimap-scalar-stores.py','tools/build-minimap-writers.py','runtime/canvas-writers/minimap_scalar_stores.h','runtime/canvas-writers/minimap_bridge.c','runtime/canvas-writers/minimap_entry.S','runtime/canvas-writers/minimap_route.c','runtime/canvas-writers/history.h','tests/minimap-scalar-store-reference.c','tests/minimap-scalar-store-probe.S']
 declaration=json.loads(a.claims.read_text())
 for path,digest in declaration['sources'].items():
  if sha(ROOT/path)!=digest:raise ValueError('Prospective source changed: '+path)
 names=list(set(names)|set(declaration['sources']))
 for folder in ['runtime/canvas-writers','reconstruction/rendering','protocols/include/mnm']:
  names.extend(str(f.relative_to(ROOT)) for f in (ROOT/folder).rglob('*') if f.is_file() and f.suffix in ('.c','.h','.S','.hpp'))
 names.extend(['tools/build-shadow-bridge.py','runtime/shadow/win32_min.h'])
 sources={n:sha(ROOT/n) for n in sorted(set(names))};r=dict(schema=1,success=False,claims=declaration['claims'],sources=sources,commands=[],scope='Actual PE32 copied original leaf versus production relocation/store thunks on owned mapped state. Full output including padding, protected-public/private provider, ordinary storage, GPRs, defined flags/DF,512-byte FX with empty/nonempty x87 stacks, TOP variation and pending-exception ordinary-store fallback and LastError. Full1159 single-byte mutation guards, option/provider guards. No original game lifecycle, unknown callers or whole renderer equivalence.')
 def run(label,cmd,env=None):
  result=subprocess.run(list(map(str,cmd)),cwd=ROOT,env=env,capture_output=True,timeout=180)
  raw=result.stdout+result.stderr;record='research/runtime/timed-fps-20261120/controls/'+out.name+'-'+label+'.log';write_report(ROOT,record,raw)
  r['commands'].append(dict(label=label,command=list(map(str,cmd)),code=result.returncode,log=record));result.check_returncode()
 try:
  run('manifest-before',[ROOT/'tools/original-manifest.sh','verify'])
  image=(ROOT/'original/Arcane_Nocd/Chaos.exe').read_bytes();assert hashlib.sha256(image).hexdigest()==HASH
  pe=struct.unpack_from('<I',image,0x3c)[0];sections=struct.unpack_from('<H',image,pe+6)[0];optional=struct.unpack_from('<H',image,pe+20)[0];table=pe+24+optional
  for i in range(sections):
   at=table+40*i;size,va,raw_size,raw=struct.unpack_from('<4I',image,at+8)
   if va<=0x156380<va+raw_size:body=image[raw+0x156380-va:raw+0x156380-va+1159];break
  assert len(body)==1159 and hashlib.sha256(body).hexdigest()=='5ae4c09c96c0322b0dfc0bb8f6b4ed3a6f475f94800f815f4ac6c53db408ff6a'
  (out/'body.bin').write_bytes(body);r['original_body_sha256']=hashlib.sha256(body).hexdigest();r['original_sha256']=HASH
  spec=importlib.util.spec_from_file_location('minimap_build',ROOT/'tools/build-minimap-writers.py');m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);dll=m.build(out/'dll',selftest=True)
  r['compiled_sources']=json.loads((dll.parent/'manifest.json').read_text())['sources']
  assert not set(r['compiled_sources'])-set(sources),sorted(set(r['compiled_sources'])-set(sources))
  imports={'LoadLibraryA':4,'GetProcAddress':8,'ReadFile':20,'SetEnvironmentVariableA':8,'GetEnvironmentVariableA':12,'CreateFileA':28,'WriteFile':20,'CloseHandle':4,'ExitProcess':4,'VirtualAlloc':16,'VirtualProtect':16,'VirtualQuery':12,'GetLastError':0,'SetLastError':4}
  definition=out/'kernel32.def';definition.write_text('LIBRARY KERNEL32.dll\nEXPORTS\n'+''.join(f'{k}@{v}\n' for k,v in imports.items()))
  run('imports',['llvm-dlltool','-m','i386','-D','KERNEL32.dll','-d',definition,'-l',out/'kernel32.lib','--kill-at'])
  objects=[]
  for name in ['tests/minimap-scalar-store-reference.c','tests/minimap-scalar-store-probe.S']:
   obj=out/(Path(name).name+'.obj');run(Path(name).name,['clang','--target=i686-pc-windows-msvc','-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-mno-sse','-mno-mmx','-Wall','-Wextra','-Werror','-c',ROOT/name,'-o',obj]);objects.append(obj)
  binary=out/'reference.exe';run('link',['lld-link','/machine:x86','/entry:start','/subsystem:console','/nodefaultlib','/safeseh:no','/base:0x400000','/dynamicbase:no','/timestamp:0','/out:'+str(binary),*objects,out/'kernel32.lib'])
  windows=lambda q:'Z:'+str(q.resolve()).replace('/',chr(92))
  env=dict(os.environ,WINEPREFIX=str(a.prefix.resolve()),WINEDEBUG='-all',MNM_SCALAR_TEST_BODY=windows(out/'body.bin'),MNM_SCALAR_TEST_DLL=windows(dll),MNM_SCALAR_TEST_OUTPUT=windows(out/'result.bin'))
  env.pop('MNM_MINIMAP_TAKEOVER',None)
  run('pe32',['wine',binary],env)
  result=struct.unpack('<8I',(out/'result.bin').read_bytes());assert result[0:3]==(0x534d4e4d,1,0) and result[3]==384 and result[4]>0 and result[5]==1164,result
  r.update(success=True,result=dict(cases=result[3],stores=result[4],guard_controls=result[5]),binary_sha256=sha(binary),dll_sha256=sha(dll))
 except Exception as error:r['error']=repr(error)
 finally:
  run('manifest-after',[ROOT/'tools/original-manifest.sh','verify']);r['sources_stable']=all(sha(ROOT/n)==v for n,v in sources.items());r['success'] &= r['sources_stable'];r['output']=str(out.relative_to(ROOT));write_report(ROOT,a.report,(json.dumps(r,indent=2)+'\n').encode())
 print(json.dumps({k:r.get(k) for k in ['success','result','error','output']}),flush=True);return int(not r['success'])
if __name__=='__main__':raise SystemExit(main())
