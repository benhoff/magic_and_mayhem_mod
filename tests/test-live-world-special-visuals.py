"""Compare scoped World selectors and original placement in private Forest fixtures."""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import struct

ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('terrain_fixture',ROOT/'tests/test-live-terrain-session.py')
base=importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)

def deploy(game):
    folder=game/'Realms/Celtic'
    script, areas=folder/'CelticScript1.CFG',folder/'Forest/CFsec50.evt'
    assert base.handoff.sha(script)=='0d9a867d1067e468b56a0f011327a9e922ef89d2ff220ebc2368cf117f14302f'
    assert base.handoff.sha(areas)=='a15610fd122b27c44c0e665f7de5ad8bac71ad4b20cf8931f2288b47f51dcf33'
    events,markers=[],[]
    def event(kind,body):
        n=54+len(events)
        events.append(f'[EVENT_{n}]\r\nValid = True\r\nEventType = {kind}\r\n{body}\r\n')
        return n
    def marker(name,point):
        location=f'CF50 {name}'
        markers.append(struct.pack('<6i48s',*point,*point,location.encode('ascii')))
        return location
    for name, point, family, owner in (
        ('Seam Redcap',(0,8,4),10,'Cornelius'),
        ('Levitate Brownie',(4,8,4),1,'Cornelius'),
        ('Special Hero',(8,6,4),5,'Cornelius'),
        ('Special Foe',(9,6,4),10,'Camulos'),
        ('Landing Guard',(5,10,4),10,'Cornelius'),
    ):
        area=marker(name,point)
        placed=event('DEPLOYMENT',f'DeployedCharacter = {name}\r\nDeploymentType = LOCATION\r\n'
            f'DeployedArmy = {owner}\r\nTemporary = True\r\nDeploymentLocation = {area}\r\n'
            f'CreatureType = {family}\r\nInitialHealth = 125\r\nAggression = 30')
        if name=='Landing Guard':
            events[-1]+='Guard = True\r\n'
        if family==1:
            event('TRAP',f'NumberOfActions = 1\r\nTimeElapsed = 2\r\nComplete1 = {placed}\r\n'
                f'TrapTargetCharacter = {name}\r\nTrapSpell = 80\r\n'
                'SourceLocation = CF50 Fireball Source\r\nTrapTarget = CHARACTER')
        if family==5:
            event('TRAP',f'NumberOfActions = 1\r\nTimeElapsed = 2\r\nComplete1 = {placed}\r\n'
                f'TrapTargetCharacter = {name}\r\nTrapSpell = 83\r\n'
                'SourceLocation = CF50 Fireball Source\r\nTrapTarget = CHARACTER')
    event('TRAP','NumberOfActions = 1\r\nTimeElapsed = 10\r\nTrapTargetCharacter = Cornelius\r\n'
          'TrapSpell = 71\r\nSourceLocation = CF50 Fireball Source\r\nTrapTarget = CHARACTER')
    content=bytearray(areas.read_bytes())
    count=struct.unpack_from('<I',content,12)[0]+len(markers)
    struct.pack_into('<I',content,4,16+16*count)
    struct.pack_into('<I',content,12,count)
    areas.write_bytes(content+b''.join(markers))
    with script.open('ab') as file:
        file.write(('\r\n'+'\r\n'.join(events)).encode('ascii'))
    return {str(p.relative_to(game)):base.handoff.sha(p) for p in (script,areas)}


def rectangular_forest(game):
    path=game/'Realms/Celtic/Celtic.cfg'
    data=path.read_bytes()
    assert base.handoff.sha(path)=='da0b0d18f5ad349d67d298e18e0982b22286c1ff2311b058d274c8730a367a0e'
    prefix, region, suffix=data.partition(b'[REGION1]')
    section, next_region, rest=suffix.partition(b'[REGION2]')
    assert region and next_region and section.count(b'MapSize = (4,4)')==1
    # Nine fixed slots and eight stock random occurrences cannot fill 20 sections.
    stock_pool=b'Random = (10_2,11_2,12_2,14_2)'
    assert section.count(stock_pool)==1
    section=section.replace(b'MapSize = (4,4)',b'MapSize = (5,4)')
    section=section.replace(stock_pool,b'Random = (10_3,11_3,12_3,14_3)')
    path.write_bytes(prefix+region+section+next_region+rest)
    return base.handoff.sha(path)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--main-root',type=Path,required=True)
    parser.add_argument('--prefix-template',type=Path,required=True)
    parser.add_argument('--redcap-body',choices=('0','auto'),default='auto')
    parser.add_argument('--view',type=int,choices=range(4),default=0)
    parser.add_argument('--exercise',choices=('baseline','combat','rectangular-seam','sideways-landing'),default='baseline')
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--prefix-directory',type=Path,required=True)
    parser.add_argument('--first-tick',type=int,default=25)
    args=parser.parse_args()
    out=args.output.resolve()
    main=args.main_root.resolve()
    prefix=args.prefix_directory.absolute()
    if (not out.is_relative_to(ROOT/'working') or not os.environ.get('DISPLAY') or prefix.exists() or
            not prefix.parent.resolve(strict=True).is_relative_to(Path('/dev/shm'))):
        raise ValueError('Use an owned output, a private display and a fresh scratch prefix')
    out.mkdir(parents=True)
    env={key:value for key,value in os.environ.items() if not key.startswith('MNM_')}
    build=base.handoff
    env.update(WINEPREFIX=str(prefix), WINEDEBUG='-all',
        WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d', LIBGL_ALWAYS_SOFTWARE='1',
        MNM_LIVE_TERRAIN_HANDOFF='1', MNM_LIVE_TERRAIN_WORLD_FLIGHT_CAPTURE='1',
        MNM_LIVE_TERRAIN_WORLD_FIRST_TICK=str(args.first_tick),
        MNM_TERRAIN_FLIGHT_FIXTURE_VIEW=str(args.view),
        MNM_SPECIAL_VISUAL_REVIEW_NATIVE='1' if args.redcap_body=='auto' else '0',
        MNM_SPECIAL_VISUAL_TRACE=base.windows(out/'special-visuals.bin'),
        MNM_SPECIAL_VISUAL_EXERCISE=args.exercise)
    env[build.WORLD_CAPTURE]=env[build.REDCAP_SHADOW]='1'
    env[build.REDCAP_BODY]=args.redcap_body
    verify=main/'tools/original-manifest.sh'
    base.run(verify,'verify')
    try:
        metadata=base.stage(main,out,args.prefix_template.resolve(strict=True),env)
        game=out/'game'
        metadata['special_fixture']=deploy(game)
        if args.exercise=='rectangular-seam':
            metadata['special_fixture']['Realms/Celtic/Celtic.cfg']=rectangular_forest(game)
            metadata['fixture_cells']=100*80*24
        dll=game/'WorldSpecialReview.dll'
        obj=out/'world-special-review.obj'
        source=ROOT/'tests/live-world-special-review.c'
        base.run('clang','--target=i686-pc-windows-msvc','-O2','-ffreestanding',
                 '-fno-builtin','-fno-stack-protector','-mno-sse','-mno-mmx',
                 '-Wall','-Wextra','-Werror','-c',source,'-o',obj)
        definition=out/'review-kernel32.def'
        definition.write_text((out/'terrain-handoff/kernel32.def').read_text()+'GetProcAddress@8\n')
        library=out/'review-kernel32.lib'
        base.run('llvm-dlltool','-m','i386','-D','KERNEL32.dll','-d',definition,'-l',library,'--kill-at')
        base.run('lld-link','/dll','/machine:x86','/entry:DllMain@12','/nodefaultlib',
                 '/safeseh:no','/timestamp:0','/export:WorldSpecialVisualAnchor',f'/out:{dll}',
                 obj,library)
        assembly=build.module('prepare-shadow-experiment.py')
        executable=game/'Chaos.exe'
        executable.write_bytes(assembly.add_import(executable.read_bytes(),dll.name,
                                                    'WorldSpecialVisualAnchor',b'.mnspec'))
        metadata.update(staged_sha256=build.sha(executable), special_sha256=build.sha(dll),
                        special_source_sha256=build.sha(source))
        (out/'manifest.json').write_text(json.dumps(metadata,indent=2)+'\n')
        base.journey(main,out,metadata,env,world=True,world_frames=16)
        rows=list(struct.iter_unpack('<12I',(out/'special-visuals.bin').read_bytes()))
        expected=int(args.redcap_body=='auto')
        geometry=[row for row in rows if row[0]<4]
        assert geometry and all(row[5]==1 for row in geometry)
        if expected:
            native=[row for row in geometry if row[4]]
            assert all(row[3] in (2,5,8,13,19,30) for row in native if row[0]==3)
        else:
            assert not any(row[4] for row in geometry)
            native=geometry
        roles={role: sorted({row[3] for row in native if row[0]==role and row[2]==args.view})
               for role in (1,2,3)}
        if args.exercise=='baseline':
            assert 10 in roles[1] and roles[2]==[0,1,2] and roles[3],roles
        if args.exercise=='combat':
            assert 20 in roles[1] and roles[2]==[0,1,2],roles
            assert any(row[0]==10 and row[4] and row[10]==20 for row in rows), 'No original action 20 admission'
            assert any(row[0]==9 and row[9]==20 and row[10]<row[6] for row in rows), 'No damage during action 20'
        landing=[row for row in rows if row[0]==4 and row[4]]
        if args.exercise in ('baseline','sideways-landing'):
            assert len(landing)==1 and any(row[0]==6 and row[10:12]==(16,24) for row in rows),landing
            assert landing[0][6:9]!=landing[0][9:12],landing
        if args.exercise=='sideways-landing':
            assert any(row[0]==8 and row[3]==landing[0][3] and row[6:9]==landing[0][6:9]
                       and row[9]==24 for row in rows), 'No blocked column at the original candidate'
            assert landing[0][6:8]!=landing[0][9:11],landing
        comparator=build.module('verify-redcap-body-shadow.py')
        world_path=out/'terrain-handoff'/build.WORLD_NAME
        shadow_path=out/'terrain-handoff'/build.REDCAP_NAME
        worlds=comparator.compare(world_path,shadow_path,game=game)
        assert {world['view'] for world in worlds}=={args.view}
        seam_orders=[row for row in rows if row[0]==5]
        seam_draws=landed=0
        if seam_orders or landing:
            seam_cells=set()
            seam_route=False
            for _, prefix, body in comparator.records(shadow_path,b'MNMOBS06',40,8,40+256*164+8,16):
                tick=struct.unpack_from('<I',prefix,24)[0]
                for row in struct.iter_unpack('<41I',body):
                    if seam_orders and row[1]==seam_orders[0][3] and row[28]==10:
                        if row[2:5] in (seam_orders[0][6:9],seam_orders[0][9:12]):
                            seam_cells.add(row[2])
                            seam_route |= bool(row[31] and row[2:5]==seam_orders[0][6:9] and
                                               row[32:35]==seam_orders[0][9:12])
                            seam_draws+=1
                            assert row[26]==expected
                    if landing and row[1]==landing[0][3] and row[28]==1 and tick>=landing[0][1]:
                        if row[2:5]==landing[0][9:12]:
                            assert row[26]==expected
                            landed+=1
            if seam_orders:
                assert seam_cells=={seam_orders[0][6],seam_orders[0][9]},seam_cells
            if args.exercise=='sideways-landing':
                assert landed, 'No body at the adjusted landing cell'
        if args.exercise=='rectangular-seam':
            assert any(row[0]==11 and row[6:9]==(100,80,24) for row in rows), 'Missing rectangular World'
            assert seam_orders and seam_orders[0][6:12]==(0,68,4,99,68,4),seam_orders
            assert seam_route, 'No route endpoint across the X seam'
        print(json.dumps(dict(success=True,view=args.view,roles=roles,selector_matches=len(geometry),
            native_selectors=sum(row[4] for row in geometry),seam_rows=seam_draws,
            landing_original=landing[0][6:9] if landing else None,
            landing_result=landing[0][9:12] if landing else None,landed=landed,
            mixed_rows=sum(world['mixed_rows'] for world in worlds))),flush=True)
    finally:
        base.run(verify,'verify')

if __name__=='__main__':
    main()
