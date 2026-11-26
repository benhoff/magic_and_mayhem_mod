#!/usr/bin/env python3
"""Bound the crowd policy, PE32 adapter, original-helper calls and launch staging."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import tarfile
import shlex
import subprocess

from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report
from original_x86 import PE32
from rts_controls_launch import ROOT, HASH, stage, authorize, module

RANGES = ((0x40e250,0x40ef00), (0x4132e0,0x413302), (0x414860,0x414890),
          (0x4eac10,0x4eac9f), (0x537bd0,0x537c69), (0x4f3320,0x4f4f81), (0x5e178c,0x5e18c8))


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--original-root', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or (ROOT/args.report).exists():
        parser.error('Fresh owned working output and research report required')
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    ids = {'NP.crowd-destinations', 'HOST.crowd-navigation', 'NP.crowd-idle-yield', 'HOST.crowd-idle-yield','HOST.navigation-performance','HOST.navigation-baseline'}
    behaviors = [b for b in register['behaviors'] if b['id'] in ids]
    if len(behaviors) != len(ids):
        raise ValueError('Register both crowd contracts before prospective execution')
    scenarios = [s for s in register['scenarios'] if s['id'] in ('navigation.crowd-bounded','navigation.idle-yield-bounded')]
    paths = set().union(*(required_sources(b) for b in behaviors))
    sources = {name:sha(ROOT/name) for name in sorted(paths)}
    out.mkdir(parents=True)
    with tarfile.open(out/'sources.tar.gz','w:gz')as archive:
        for name in sorted(paths):archive.add(ROOT/name,arcname=name,recursive=False)
    report = dict(schema=1, success=False, sources=sources, commands=[], claims=[
        dict(behavior=b['id'], contract_sha256=behavior_contract(b,{v['id']:v for v in register['builds']}),
             scenarios={s['id']:scenario_contract(s) for s in scenarios if b['id'] in s['behaviors']}) for b in behaviors],
        scope='Owned policy and progress observations; synthetic i386 adapter; unchanged original '
              'terrain/occupancy/line helpers in an authored private map; guarded PE32 import staging. '
              'Installed pre-update tick bridge preservation and bounded adjacent-route-point occupancy witnesses. '
              'One-shot idle-yield stability/limits/cancellation, exact command-detour CPU/FX preservation, original producer append and diagnostics. Guarded v3 queue/pacer continuations, displaced MOV and return-PC preservation, and overlapping page-protection refusal/unwind. No live campaign, movement-completion, corridor deadlock or original gameplay-equivalence claim.',
        live_playtest=False, original_sha256=HASH)

    def run(label, argv, guest=False, env=None):
        command = list(map(str, argv));log = out/(label+'.log');actual = command
        if guest and platform.machine() == 'aarch64':
            script = out/(label+'.sh')
            script.write_text('set -eu\nexec > '+shlex.quote(str(log))+' 2>&1\nexec '+
                              shlex.join(['FEXInterpreter',*command])+'\n')
            actual = ['muvm','--','/bin/bash',str(script)]
            result = subprocess.run(actual,cwd=ROOT,capture_output=True,timeout=180,env=env)
            (out/(label+'-launcher.log')).write_bytes(result.stdout+result.stderr)
        else:
            with log.open('xb') as stream:
                result = subprocess.run(actual,cwd=ROOT,stdout=stream,stderr=subprocess.STDOUT,timeout=180,env=env)
        report['commands'].append(dict(label=label,command=command,actual_command=actual,returncode=result.returncode))
        if result.returncode:
            raise ValueError(label+' failed: '+(log.read_text() if log.exists() else 'no guest log'))
        return log.read_text()

    original_root = args.original_root.resolve()
    try:
        run('original-before',[original_root/'tools/original-manifest.sh','verify'])
        original = original_root/'original/Arcane_Nocd/Chaos.exe'
        raw = original.read_bytes();image = PE32(raw)
        if image.sha256 != HASH:
            raise ValueError('Unsupported original executable')
        run('compiler',['clang','--version'])
        flags = ['clang','-O1','-g','-std=c11','-Wall','-Wextra','-Werror']
        for label, extra in [('native',[]),('sanitized',['-fsanitize=address,undefined','-fno-omit-frame-pointer'])]:
            run(label+'-build',[*flags,*extra,ROOT/'tests/crowd-navigation-test.c',
                ROOT/'game/navigation/crowd_navigation.c',ROOT/'game/navigation/idle_yield.c','-o',out/label])
            environment = dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1')
            report[label] = json.loads(run(label,[out/label],env=environment))
            run(label+'-yield-build',[*flags,*extra,ROOT/'tests/idle-yield-test.c',
                ROOT/'game/navigation/crowd_navigation.c',ROOT/'game/navigation/idle_yield.c','-o',out/(label+'-yield')])
            report[label+'-yield'] = json.loads(run(label+'-yield',[out/(label+'-yield')],env=environment))
        run('cmake-configure',['cmake','-S',ROOT/'game/navigation','-B',out/'cmake','-DCMAKE_C_COMPILER=clang'])
        run('cmake-build',['cmake','--build',out/'cmake','--parallel','2'])
        run('ctest',['ctest','--test-dir',out/'cmake','--output-on-failure'])
        dll = module('crowd_build','tools/build-rts-controls.py').build(out/'pe32')
        run('pe32',['llvm-readobj','--file-headers','--coff-imports',dll])
        cross = ['clang','--target=i386-linux-gnu','-DMNM_RTS_FREESTANDING32','-O1','-std=c11',
                 '-ffreestanding','-fno-builtin','-fno-stack-protector','-fdeclspec',
                 '-Wall','-Wextra','-Werror','-Wno-ignored-attributes','-Wno-unused-function',
                 '-fno-pie','-nostdlib','-static','-fuse-ld=lld','-Wl,-e,_start,--image-base=0x10000000',
                 '-I',out/'pe32']
        run('policy32-build',[*cross,ROOT/'tests/crowd-navigation-test.c',
            ROOT/'game/navigation/crowd_navigation.c',ROOT/'game/navigation/idle_yield.c','-o',out/'policy32'])
        report['policy32'] = json.loads(run('policy32',[out/'policy32'],guest=True))
        run('yield32-build',[*cross,ROOT/'tests/idle-yield-test.c',ROOT/'game/navigation/crowd_navigation.c',
            ROOT/'game/navigation/idle_yield.c','-o',out/'yield32'])
        report['yield32'] = json.loads(run('yield32',[out/'yield32'],guest=True))
        parts=[];report['original_fragments']=[]
        for i,(start,end) in enumerate(RANGES):
            data=image.read(start,end-start)
            parts.append('static const unsigned char crowd_body_'+str(i)+'[]={'+','.join(map(str,data))+'};\n')
            report['original_fragments'].append(dict(start=start,end=end,sha256=hashlib.sha256(data).hexdigest()))
        parts.append('static const struct {unsigned address,size;const unsigned char* bytes;} original_crowd_parts[]={'+
            ','.join('{'+str(start)+','+str(end-start)+',crowd_body_'+str(i)+'}' for i,(start,end) in enumerate(RANGES))+'};\n')
        (out/'pe32/original-crowd-helpers.h').write_text(''.join(parts))
        for label,extra in [('adapter',[]),('original-helpers',['-DMNM_CROWD_ORIGINAL_HELPERS'])]:
            run(label+'-build',[*cross,*extra,ROOT/'tests/crowd-navigation-adapter-test.c',ROOT/'tests/crowd-navigation-tick-test.S',
                ROOT/'game/input/rts_controls.c',ROOT/'game/navigation/crowd_navigation.c',ROOT/'game/navigation/idle_yield.c','-o',out/label])
            lines=run(label,[out/label],guest=True).splitlines()
            report[label]=[json.loads(line) for line in lines if line.startswith('{')]
            if len(report[label])!=2 or not all(row['success'] for row in report[label]):
                raise ValueError('Both existing controls and new adapter fixtures must execute')
        run('idle-controls-build',[*cross,ROOT/'tests/idle-creatures-adapter-test.c',
            ROOT/'game/input/rts_controls.c',ROOT/'game/navigation/crowd_navigation.c',
            ROOT/'game/navigation/idle_yield.c','-o',out/'idle-controls'])
        report['idle-controls']=[json.loads(line)for line in run('idle-controls',[out/'idle-controls'],guest=True).splitlines()if line.startswith('{')]
        if len(report['idle-controls'])!=2 or not all(v['success']for v in report['idle-controls']):
            raise ValueError('Existing controls and newly shared idle feedback must both execute')
        for label,test in [('configuration','test-rts-controls-config.py'),
                           ('trace-reader','test-crowd-navigation-trace.py'),
                           ('yield-trace-reader','test-crowd-yield-trace.py'),
                           ('admission-reader','test-crowd-admission-trace.py'),
                           ('live-arm-controls','test-crowd-navigation-live.py'),
                           ('recovery-accounting','test-crowd-recovery.py'),
                           ('navigation-performance-reader','test-navigation-performance.py'),
                           ('navigation-fixture','test-navigation-fixture.py'),
                           ('navigation-baseline','test-navigation-baseline.py'),
                           ('launcher','test-native-player-launcher.py')]:
            run(label,['python3','-B',ROOT/'tests'/test])
        # Stage from shared immutable input; do not copy installations or prefixes.
        staged=out/'staging';(staged/'game/CFG').mkdir(parents=True)
        prefs=b'[MOUSE]\nMouseScrollSpeed=17\n'
        (staged/'game/CFG/prefs.cfg').write_bytes(prefs)
        previous={k:os.environ.get(k) for k in ('MNM_RTS_CONTROLS','MNM_CROWD_NAVIGATION')}
        try:
            os.environ.update(MNM_RTS_CONTROLS='selection',MNM_CROWD_NAVIGATION='1')
            patched,metadata=stage(staged,raw,raw,True,mode='selection')
        finally:
            for key,value in previous.items():
                if value is None:os.environ.pop(key,None)
                else:os.environ[key]=value
        environment={};authorize(staged,metadata,environment)
        from rts_controls_source import original_sections_match
        if not original_sections_match(raw,patched) or environment.get('MNM_CROWD_NAVIGATION_ACTIVE')!='1':
            raise ValueError('Original sections or crowd launch authorization failed')
        if environment.get('MNM_CROWD_NAVIGATION_TRACE') != 'Z:'+str(staged/'crowd-navigation.bin').replace('/', '\\'):
            raise ValueError('Crowd trace requires an explicit Wine drive mapping')
        if (staged/'game/CFG/prefs.cfg').read_bytes()!=prefs:
            raise ValueError('Selection-only staging changed preferences')
        report['staging']=dict(success=True,dll_sha256=metadata['rts_controls_dll_sha256'],
            original_sections_unchanged=True,preferences_unchanged=True,mode='selection')
        report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError) as error:
        report['error']=str(error)
    finally:
        try:
            run('original-after',[original_root/'tools/original-manifest.sh','verify'])
            report['original_unchanged']=sha(original_root/'original/Arcane_Nocd/Chaos.exe')==HASH
        except (OSError,ValueError,subprocess.SubprocessError) as error:
            report.update(success=False,manifest_error=str(error))
        report['sources_stable']=all(sha(ROOT/name)==digest for name,digest in sources.items())
        report['success'] &= report['sources_stable'] and report.get('original_unchanged',False)
        report['artifacts']={}
        for path in sorted(out.rglob('*')):
            if not path.is_file() or path.suffix in ('.obj','.lib') or 'cmake' in path.relative_to(out).parts:
                continue
            name=args.report.as_posix().removesuffix('.json')+'-artifact-'+hashlib.sha256(str(path.relative_to(out)).encode()).hexdigest()[:16]+'.bin'
            payload=path.read_bytes();digest=write_report(ROOT,name,payload)
            report['artifacts'][str(path.relative_to(out))]=dict(record=name,sha256=digest,bytes=len(payload))
        write_report(ROOT,args.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps({k:report.get(k) for k in ('success','error','native','sanitized','policy32','adapter','original-helpers','staging')}))
    return not report['success']


if __name__ == '__main__':
    raise SystemExit(main())
