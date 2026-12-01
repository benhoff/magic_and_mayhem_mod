#!/usr/bin/env python3
"""Drive one guarded Forest terrain load, original reset, Save and Load."""
import argparse
import contextlib
import ctypes as c
import json
import mmap
import os
from pathlib import Path
import shlex
import signal
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import live_terrain_handoff as handoff
from alternate_canvas_journeys import lane, saved_row


def run(*args, **options):
    return subprocess.run(args, check=True, timeout=120, **options)


def windows(path):
    return 'Z:'+str(path).replace('/', chr(92))


FLYERS = (4, 6, 12, 15, 18)


def stage_body_fixture(game, flight_fixture=False, flight_journey=None, ground_motion=False):
    folder = game/'Realms/Celtic'
    script, areas = folder/'CelticScript1.CFG', folder/'Forest/CFsec50.evt'
    expected = ('0d9a867d1067e468b56a0f011327a9e922ef89d2ff220ebc2368cf117f14302f',
                'a15610fd122b27c44c0e665f7de5ad8bac71ad4b20cf8931f2288b47f51dcf33')
    paths = (script, areas)
    assert tuple(map(handoff.sha, paths)) == expected
    events = []
    markers = []
    placements = (
        (14, (8, 6, 4)),
        (11, (7, 8, 4)),
        (14, (8, 7, 4)),
        (1, (6, 7, 4)),
        (3, (9, 5, 4)),
        (5, (9, 7, 4)),
        (16, (9, 8, 4)),
        (20, (10, 6, 4)),
        (21, (11, 7, 4)),
        (22, (10, 8, 4)),
        (23, (9, 9, 4)),
        (2, (6, 3, 4)),
        (7, (8, 1, 4)),
        (8, (10, 3, 4)),
        (9, (11, 5, 4)),
        (17, (12, 8, 4)),
        (4, (8, 3, 4)),
        (6, (13, 3, 4)),
        (12, (5, 6, 4)),
        (15, (13, 7, 4)),
        (18, (13, 5, 4)),
        (19, (10, 9, 4)),
    )
    # Elevated deployment and script commands let the original engine own the flight.
    destinations = ({4: (6, (11, 4, 6)), 6: (8, (15, 5, 8)), 12: (6, (6, 7, 7)),
                15: (8, (10, 8, 8)), 18: (9, (16, 8, 9))} if flight_fixture else {})
    if flight_journey == 'climb':
        destinations = {family: (4, target) for family, (_, target) in destinations.items()}
    elif flight_journey == 'descent':
        ground = dict(placements)
        destinations = {family: (height, ground[family]) for family, (height, _) in destinations.items()}
    if ground_motion:
        ground = dict(placements)
        ground[10] = (7, 6, 4)
        placements = tuple((family, point) for family, point in ground.items() if family not in FLYERS)
        ground_targets = {
            1: (5, 7, 4), 2: (7, 3, 4), 3: (8, 5, 4), 5: (10, 5, 4),
            7: (7, 1, 4), 8: (11, 3, 4), 9: (12, 5, 4), 10: (8, 6, 4),
            11: (7, 9, 4), 14: (8, 8, 4), 16: (9, 6, 4), 17: (13, 8, 4),
            19: (11, 9, 4), 20: (11, 6, 4), 21: (12, 7, 4),
            23: (9, 10, 4),
        }
        destinations = {family: (point[2], ground_targets[family]) for family, point in placements if family in ground_targets}
    starts = {}
    for suffix, (family, point) in enumerate(placements, start=1):
        if family in destinations:
            starts[family] = suffix
            point = (*point[:2], destinations[family][0])
        name = f'CF50 Body {suffix:02d}'
        markers.append(struct.pack('<6i48s', *point, *point, name.encode('ascii')))
        events.append(f"[EVENT_{53+suffix}]\r\nValid = True\r\nEventType = DEPLOYMENT\r\n"
                      f"DeployedCharacter = BodyFixture{suffix}\r\nDeploymentType = LOCATION\r\n"
                      f"DeployedArmy = Wandering\r\nTemporary = True\r\n"
                      f"DeploymentLocation = {name}\r\nCreatureType = {family}\r\nInitialHealth = 30\r\n")
    existing_points = {entry[:6] for entry in struct.iter_unpack('<6i48s', areas.read_bytes()[16:])}
    for marker in markers:
        point = struct.unpack_from('<6i', marker)
        assert point not in existing_points, point
        existing_points.add(point)
    for family, (_, target) in destinations.items():
        suffix = starts[family]
        name = f'CF50 Body Target {family}' if ground_motion else f'CF50 Air Target {family}'
        assert (*target, *target) not in existing_points, target
        existing_points.add((*target, *target))
        markers.append(struct.pack('<6i48s', *target, *target, name.encode('ascii')))
        pause = 'PrePause = 8\r\n' if flight_journey == 'descent' or ground_motion else ''
        events.append(f"[EVENT_{54+len(events)}]\r\nValid = True\r\nEventType = COMMAND\r\n"
                      f"NumberOfActions = 1\r\n{pause}Complete1 = {53+suffix}\r\nCommandCharacter = BodyFixture{suffix}\r\n"
                      f"Rating = 100\r\nDestinationType = LOCATION\r\nDestinationLocation = {name}\r\n")
    prefix = bytearray(areas.read_bytes())
    old_count, = struct.unpack_from('<I', prefix, 12)
    count = old_count+len(markers)
    struct.pack_into('<I', prefix, 4, 16+16*count)
    struct.pack_into('<I', prefix, 12, count)
    areas.write_bytes(prefix+b''.join(markers))
    with script.open('ab') as stream:
        stream.write(('\r\n'+'\r\n'.join(events)).encode('ascii'))
    return {str(path.relative_to(game)):dict(before=digest, after=handoff.sha(path))
            for path, digest in zip(paths,expected)}


def stage_wraith_fixture(game, moving=False):
    folder = game/'Realms/Celtic'
    script, areas = folder/'CelticScript1.CFG', folder/'Forest/CFsec50.evt'
    before = {path: handoff.sha(path) for path in (script, areas)}
    assert list(before.values()) == [
        '0d9a867d1067e468b56a0f011327a9e922ef89d2ff220ebc2368cf117f14302f',
        'a15610fd122b27c44c0e665f7de5ad8bac71ad4b20cf8931f2288b47f51dcf33',
    ]
    samples = (
        ('Cornelius', 0, (9, 6, 4)),
        ('Cornelius', 12, (10, 6, 4)),
        ('Camulos', 0, (9, 7, 4)),
        ('Camulos', 12, (10, 8, 4)),
    )
    markers, events = [], []
    for index, (army, duration, point) in enumerate(samples, start=54):
        name = f'CF50 Wraith {index}'
        markers.append(struct.pack('<6i48s', *point, *point, name.encode('ascii')))
        events.append(
            f'[EVENT_{index}]\r\nValid = True\r\nEventType = DEPLOYMENT\r\n'
            f'DeployedCharacter = WraithFixture{index}\r\nDeploymentType = LOCATION\r\n'
            f'DeployedArmy = {army}\r\nTemporary = True\r\n'
            f'DeploymentLocation = {name}\r\nCreatureType = 13\r\nInitialHealth = 75\r\n'
            f'Invisibility = {duration}\r\n')
    if moving:
        point = (7, 9, 4)
        markers.append(struct.pack('<6i48s', *point, *point, b'CF50 Wraith Observer'))
        events.append(
            '[EVENT_58]\r\nValid = True\r\nEventType = DEPLOYMENT\r\n'
            'DeployedCharacter = WraithObserver\r\nDeploymentType = LOCATION\r\n'
            'DeployedArmy = Cornelius\r\nTemporary = True\r\nGuard = True\r\n'
            'DeploymentLocation = CF50 Wraith Observer\r\nCreatureType = 22\r\n')
    prefix = bytearray(areas.read_bytes())
    old_count, = struct.unpack_from('<I', prefix, 12)
    count = old_count+len(markers)
    struct.pack_into('<I', prefix, 4, 16+16*count)
    struct.pack_into('<I', prefix, 12, count)
    areas.write_bytes(prefix+b''.join(markers))
    with script.open('ab') as stream:
        stream.write(('\r\n'+'\r\n'.join(events)).encode('ascii'))
    return {str(path.relative_to(game)):dict(before=digest, after=handoff.sha(path))
            for path,digest in before.items()}


def check_wraith_fixture(out, world_frames, auto, family_miss, projection_miss, *, moving=False, view=0):
    directory = out/'terrain-handoff'
    model = handoff.module('verify-redcap-body-shadow.py')
    frames = model.compare(directory/handoff.WORLD_NAME, directory/handoff.REDCAP_NAME, game=out/'game')
    assert len(frames)==world_frames and {frame['view'] for frame in frames}=={view}

    trace=(out/'wraith-actors.bin').read_bytes()
    fields=('tick','slot','ordinal','owner','viewer','x','y','z','invisible','sight','health','fog')
    rows=[dict(zip(fields, row)) for row in struct.iter_unpack('<12I', trace)]
    assert 0<len(rows)<4096
    assert {row['viewer'] for row in rows}=={0} and all(row['fog'] for row in rows)
    actors=[row for row in rows if row['ordinal']==0xffffffff]
    submitted={(row['tick'],row['ordinal']):row for row in rows if row['ordinal']!=0xffffffff}
    assert len(submitted)==sum(row['ordinal']!=0xffffffff for row in rows)
    visible_draws={(row['tick'],row['slot']) for row in submitted.values()}
    assert all(row['owner']==row['viewer'] or row['sight'] for row in submitted.values())
    owned_slots={row['slot'] for row in actors if row['owner']==0}
    enemy_slots={row['slot'] for row in actors if row['owner']==1}
    assert len(owned_slots)==len(enemy_slots)==2 and not owned_slots & enemy_slots

    wraiths, hidden = [], set()
    for frame in frames:
        for body in frame['body_rows']:
            if body['family']!=13:
                continue
            actor=submitted[(frame['tick'],body['ordinal'])]
            assert body['cell']==(actor['x'],actor['y'],actor['z'])
            assert actor['health'] and body['width']==1 and body['row'][5] in (3,4,5)
            assert bool(body['route']) == (auto and not (family_miss or projection_miss)), (actor,body)
            wraiths.append((actor,body))
        for row in actors:
            if row['tick']==frame['tick'] and row['owner']==1 and row['health'] and row['invisible'] and not row['sight']:
                # The original can grant sight between starting traversal
                # and submitting the body. Only still-unseen ticks count.
                if (row['tick'],row['slot']) not in visible_draws:
                    hidden.add((row['tick'],row['slot'],row['x'],row['y'],row['z']))
    own=[actor for actor,_ in wraiths if actor['owner']==0 and actor['invisible']]
    revealed=[actor for actor,_ in wraiths if actor['owner']==1 and actor['sight'] and actor['invisible'] and
              any(tick<actor['tick'] and (slot,x,y,z)==(actor['slot'],actor['x'],actor['y'],actor['z'])
                  for tick,slot,x,y,z in hidden)]
    lost=set()
    if moving:
        enemy_sight={(a['slot'],a['tick']) for a in submitted.values()
                     if a['owner']==1 and a['invisible'] and a['sight']}
        assert any(a['owner']==0 and a['invisible'] and row['route_motion'] for a,row in wraiths)
        previously_hidden={(row['slot'],row['tick']) for row in actors
                           if row['owner']==1 and row['health'] and row['invisible'] and not row['sight']
                           and (row['tick'],row['slot']) not in visible_draws}
        for tick,slot,x,y,z in hidden:
            if any(s==slot and t<tick and any(first_slot==slot and first<t
                   for first_slot,first in previously_hidden) for s,t in enemy_sight):
                lost.add(slot)
        assert own and lost, (len(own),len(enemy_sight),sorted(hidden))
    else:
        assert own and revealed and {row[1] for row in hidden}==enemy_slots
    if auto and not projection_miss:
        assert any(body['route'] for frame in frames for body in frame['body_rows'] if body['family']!=13)
    return dict(wraith_samples=len(wraiths), owner_while_invisible=len(own), enemy_revealed=len(revealed),
                enemy_hidden_samples=len(hidden), enemy_lost_sight=len(lost), native_wraiths=sum(body['route'] for _,body in wraiths),
                mixed_queue_rows=sum(frame['mixed_rows'] for frame in frames),
                original_kinds=sorted({body['row'][5] for _,body in wraiths}))


def refuse_body_family(path, family):
    with path.open('r+b') as stream:
        header = stream.read(40)
        assert header[:8] == b'MNMOBC02'
        family_count, = struct.unpack_from('<I',header,20)
        offset = 40+32*32*4
        stream.seek(offset)
        directory = list(struct.iter_unpack('<3I',stream.read(family_count*12)))
        first, count = next((start, size) for actor, start, size in directory if actor == family)
        stream.seek(offset+12*family_count+8*first)
        for _ in range(count):
            size, checksum = struct.unpack('<2I', stream.read(8))
            stream.seek(-8,1)
            stream.write(struct.pack('<2I', size, checksum ^ 0xffffffff))


def stage(main, out, template, env, renderer=None, body_fixture=False, flight_fixture=False, flight_journey=None, wraith_fixture=False, ground_motion=False, wraith_motion=False):
    game, prefix = out/'game', Path(env['WINEPREFIX'])
    run('wineserver', '-w', env={**env, 'WINEPREFIX':str(template)})
    run('cp', '-a', '--reflink=always' if prefix.parent == out else '--reflink=auto', template, prefix)
    run('cp', '-a', '--reflink=always', main/'working/game-nocd', game)
    menu = handoff.module('build-menu-observer.py').build(out/'menu-build')
    original = (main/'original/Arcane_Nocd/Chaos.exe').read_bytes()
    assembly = handoff.module('prepare-shadow-experiment.py')
    patched = assembly.add_import(original, 'MnmMenu.dll', 'MenuAnchor', b'.mnmenu')
    patched, metadata = handoff.stage(out, original, patched, env)
    fixture = out/'edit-driver.obj'
    run('clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding',
        '-fno-builtin', '-fno-stack-protector', '-mno-sse', '-mno-mmx',
        '-Wall', '-Wextra', '-Werror', '-c', ROOT/'tests/live-terrain-edit-driver.c', '-o', fixture)
    driver = game/'TerrainEditDriver.dll'
    run('lld-link', '/dll', '/machine:x86', '/entry:DllMain@12', '/nodefaultlib', '/safeseh:no',
        '/timestamp:0', '/export:TerrainEditDriverAnchor', f'/out:{driver}', fixture,
        out/'terrain-handoff/kernel32.lib')
    patched = assembly.add_import(patched, driver.name, 'TerrainEditDriverAnchor', b'.mntest')
    scene = None
    if renderer:
        scene = handoff.module('build-scene-observer.py').build()
        patched = assembly.add_import(patched, 'MnmScene.dll', 'SceneAnchor', b'.mnscene')
        run('cp','--',scene,game/'MnmScene.dll')
    head = struct.unpack_from('<I', original, 60)[0]
    table = head+24+struct.unpack_from('<H', original, head+20)[0]
    for i in range(struct.unpack_from('<H', original, head+6)[0]):
        size, offset = struct.unpack_from('<II', original, table+i*40+16)
        assert original[offset:offset+size] == patched[offset:offset+size]
    (game/'Chaos.exe').write_bytes(patched)
    run('cp', '--', menu, game/'MnmMenu.dll')
    handoff.module('capture-fade-writer-game.py').stage_preferences(game)
    (game/'Save').mkdir(exist_ok=True)
    if body_fixture:
        metadata['ordinary_body_fixture'] = stage_body_fixture(game,flight_fixture,flight_journey,ground_motion)
    if wraith_fixture:
        metadata['wraith_fixture'] = stage_wraith_fixture(game,wraith_motion)
    metadata.update(staged_sha256=handoff.sha(game/'Chaos.exe'),
                    menu_sha256=handoff.sha(game/'MnmMenu.dll'), fixture_sha256=handoff.sha(driver))
    if scene:
        metadata['scene_sha256']=handoff.sha(scene)
    (out/'manifest.json').write_text(json.dumps(metadata, indent=2)+'\n')
    return metadata


class Menu:
    def __init__(self, wire, game_process):
        self.wire, self.game = wire, game_process
        self.sequence, self.heartbeat, self.request = 2, 1, 0

    def beat(self, action=0, generation=0, argument=0, name=None):
        self.sequence += 2
        self.heartbeat += 1
        struct.pack_into('<I', self.wire, 16, self.sequence-1)
        if action:
            self.request += 1
            struct.pack_into('<6I', self.wire, 20, 1, self.heartbeat, self.request, action, generation, argument)
        else:
            struct.pack_into('<I', self.wire, 24, self.heartbeat)
        if name is not None:
            self.wire[106496:106624] = name.encode('ascii').ljust(128, b'\0')
        struct.pack_into('<I', self.wire, 16, self.sequence)

    def wait(self, predicate, label, seconds=80):
        stop = time.monotonic()+seconds
        while time.monotonic()<stop:
            self.beat()
            value = predicate()
            if value:
                return value
            if self.game.poll() is not None:
                raise RuntimeError(f'Original process exited during {label}')
            time.sleep(.025)
        raise TimeoutError(f'Timed out during {label}')

    def state(self):
        raw = lane(self.wire, 132, 28)
        return struct.unpack('<7I', raw) if raw else None

    def screen(self, number):
        row = self.state()
        return row if row and row[1]==number and row[2] else None

    def send(self, screen, action, argument=0, name=None):
        row = self.wait(lambda:self.screen(screen), f'menu {screen}')
        self.beat(action, row[0], argument, name)
        reply = self.wait(lambda:(row if (row:=self.state()) and row[3]==self.request else None),
                          f'action {action}')
        if reply[4]!=1:
            raise RuntimeError(f'Menu refused {(screen, action, argument, reply)}')
        print('action', screen, action, argument, flush=True)

    def hold(self, seconds):
        stop = time.monotonic()+seconds
        while time.monotonic()<stop:
            self.beat()
            time.sleep(.025)


def open_mini(menu, display_name):
    x, xt = c.CDLL('libX11.so.6'), c.CDLL('libXtst.so.6')
    x.XOpenDisplay.argtypes=[c.c_char_p]; x.XOpenDisplay.restype=c.c_void_p
    x.XFlush.argtypes=x.XCloseDisplay.argtypes=[c.c_void_p]
    x.XDefaultRootWindow.argtypes=[c.c_void_p]; x.XDefaultRootWindow.restype=c.c_ulong
    x.XQueryTree.argtypes=[c.c_void_p,c.c_ulong,c.POINTER(c.c_ulong),c.POINTER(c.c_ulong),
                           c.POINTER(c.POINTER(c.c_ulong)),c.POINTER(c.c_uint)]
    x.XFetchName.argtypes=[c.c_void_p,c.c_ulong,c.POINTER(c.c_void_p)]
    x.XFree.argtypes=[c.c_void_p]
    x.XSetInputFocus.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_ulong]
    x.XKeysymToKeycode.argtypes=[c.c_void_p,c.c_ulong]; x.XKeysymToKeycode.restype=c.c_uint
    xt.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong]
    xt.XTestFakeButtonEvent.argtypes=xt.XTestFakeKeyEvent.argtypes=[c.c_void_p,c.c_uint,c.c_int,c.c_ulong]
    display = x.XOpenDisplay(display_name.encode())
    if not display:
        raise RuntimeError('Private display unavailable')

    def focus():
        pending = [x.XDefaultRootWindow(display)]
        seen = set()
        while pending:
            window = pending.pop()
            if window in seen:
                continue
            seen.add(window)
            if len(seen)>512:
                raise RuntimeError('Private window budget')
            name = c.c_void_p()
            label = ''
            if x.XFetchName(display,window,c.byref(name)) and name.value:
                label = c.string_at(name.value).decode(errors='replace')
                x.XFree(name)
            if any(text in label.lower() for text in ('magic','mayhem','chaos')):
                x.XSetInputFocus(display,window,2,0)
                x.XFlush(display)
                return
            root, parent, children, count = c.c_ulong(), c.c_ulong(), c.POINTER(c.c_ulong)(), c.c_uint()
            if x.XQueryTree(display,window,c.byref(root),c.byref(parent),c.byref(children),c.byref(count)):
                pending.extend(children[i] for i in range(count.value))
                if children:
                    x.XFree(children)
        raise RuntimeError('Private original game window unavailable')

    try:
        for _ in range(8):
            if menu.screen(17):
                return
            focus()
            code = x.XKeysymToKeycode(display,0xff1b)
            xt.XTestFakeKeyEvent(display,code,1,0); x.XFlush(display); menu.hold(.15)
            xt.XTestFakeKeyEvent(display,code,0,0); x.XFlush(display); menu.hold(.25)
            try:
                menu.wait(lambda:menu.screen(17),'Mini',1)
                return
            except TimeoutError:
                xt.XTestFakeMotionEvent(display,-1,400,160,0)
                xt.XTestFakeButtonEvent(display,1,1,0); x.XFlush(display); menu.hold(.12)
                xt.XTestFakeButtonEvent(display,1,0,0); x.XFlush(display); menu.hold(.3)
    finally:
        x.XCloseDisplay(display)
    raise RuntimeError('Original Mini menu did not open')


@contextlib.contextmanager
def native_world(out, env, renderer, original_pixels=False):
    if not renderer:
        yield None
        return
    capture=out/'capture'
    report=out/'native-world'
    capture.mkdir()
    with (out/'world-renderer.log').open('xb') as log:
        options = ['--world-handoff'] if original_pixels else ['8','--verify']
        viewer=subprocess.Popen([str(renderer),str(capture/'canvas-producers.bin'),str(out/'game'),
                                 str(report),*options],env=env,stdout=log,stderr=subprocess.STDOUT)
        try:
            until=time.monotonic()+25
            while not (report/'ready').is_file():
                if viewer.poll() is not None or time.monotonic()>until:
                    raise RuntimeError('Native World consumer did not open')
                time.sleep(.025)
            env.update(MNM_SCENE_DIR=windows(capture),MNM_CANVAS_PRODUCERS='1')
            if original_pixels:
                env.update(MNM_SCENE_SAMPLES='8',MNM_STARTUP_QUEUES='8',MNM_CANVAS_ORACLE_MIB='256')
            else:
                env.update(MNM_TERRAIN_SOURCE_PROFILE=windows(out/'terrain-producer-times.bin'),
                           MNM_SCENE_SAMPLES='32',MNM_WORLD_RASTER_PREFIX='32',MNM_WORLD_RASTER_BATCH='1',
                           MNM_WORLD_CONTINUOUS=windows(out/'world-continuous.bin'))
            yield viewer
        finally:
            if viewer.poll() is None:
                viewer.terminate()
                try:
                    viewer.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    viewer.kill()
                    viewer.wait(timeout=5)


def journey(main, out, metadata, env, world=False, renderer=None, redcap_miss=False,
            body_family_miss=None, world_frames=4, layout_lifecycle=False):
    channel = out/'channel.bin'
    block = bytearray(589824)
    block[:16] = b'MNMMCM23'+struct.pack('<II',23,len(block))
    struct.pack_into('<I',block,524288,13)
    struct.pack_into('<III',block,16,2,1,1)
    channel.write_bytes(block)
    env.update(MNM_MENU_OBSERVE=windows(out/'menu.bin'), MNM_MENU_CHANNEL=windows(channel),
               MNM_TERRAIN_EDIT_FIXTURE_RESULT=windows(out/'edit-witness.bin'))
    handoff.authorize(out,metadata,env)
    if redcap_miss:
        # Private negative control after the stage and launcher digest checks.
        # The appender must decline a host projection that differs from the caller.
        with (out/'terrain-handoff'/handoff.REDCAP_CACHE_NAME).open('r+b') as cache:
            cache.seek(40)
            cache.write(struct.pack('<2h', 32767, 32767)*1024)
    if body_family_miss is not None:
        refuse_body_family(out/'terrain-handoff'/handoff.REDCAP_CACHE_NAME, body_family_miss)
    game = out/'game'
    runner = out/'run-owned-game'
    runner.write_text('#!/bin/bash\nset -e\ncd -- '+shlex.quote(str(game))+'\nexec wine explorer '
                      '"/desktop=TerrainHandoff,800x600" '+shlex.quote(windows(game/'Chaos.exe'))+'\n')
    runner.chmod(0o700)

    def rows():
        path = out/'terrain-handoff/native.log'
        return [json.loads(line) for line in path.read_text().splitlines()
                if line.startswith('{') and line.endswith('}')]

    def event(kind):
        return next((row for row in rows() if row['kind']==kind),None)

    with channel.open('r+b') as handle, mmap.mmap(handle.fileno(),0) as wire, \
            (out/'launch.log').open('x') as log, handoff.supervise(out,metadata,env), \
            native_world(out,env,renderer,original_pixels=layout_lifecycle) as viewer:
        command = [main/'tools/run-game.sh','launch','--no-gamescope',
                   '--runner',runner,'--prefix',env['WINEPREFIX']]
        if Path(env['WINEPREFIX']).parent != out:
            command.append('--yes')
        game_process = subprocess.Popen(command, env=env, stdout=log,
                                        stderr=subprocess.STDOUT,start_new_session=True)
        try:
            menu = Menu(wire,game_process)
            menu.send(3,22)
            menu.send(18,23,1)
            menu.send(18,25)
            original = menu.wait(lambda:event(2),'original Forest initialization')
            edit = menu.wait(lambda:event(6),'original tile reset')
            witness = menu.wait(lambda:(p if (p:=out/'edit-witness.bin').is_file() and
                                       p.stat().st_size==16 else None),'edit fixture witness')
            ordinal,before,after,tick = struct.unpack('<4I',witness.read_bytes())
            assert event(1)['cells']==original['cells']==metadata.get('fixture_cells',153600)
            assert before and not after and edit['tick']==tick and edit['changed_cells']>=1
            print('original',original,'edit',edit,'ordinal',ordinal,flush=True)
            if world:
                trace = out/'terrain-handoff'/handoff.WORLD_NAME

                def frames_ready():
                    if not trace.is_file():
                        return False
                    extent = trace.stat().st_size
                    with trace.open('rb') as stream:
                        for _ in range(world_frames):
                            header = stream.read(16)
                            if len(header)!=16 or header[:8]!=b'MNMWT001':
                                return False
                            size = struct.unpack_from('<I',header,12)[0]
                            if size<184 or size>10*1024*1024:
                                raise ValueError('Malformed World terrain snapshot')
                            stream.seek(size-16,1)
                        return stream.tell()==extent

                menu.wait(frames_ready,'bounded World snapshots',seconds=30)
                if viewer:
                    # Completion is the checked native consumption and PE32 return,
                    # so preserve both before terminating the private original process.
                    until=time.monotonic()+25
                    while viewer.poll() is None and time.monotonic()<until:
                        menu.beat()
                        time.sleep(.025)
                    if viewer.poll()!=0:
                        raise RuntimeError('Native World consumer did not complete')
                    result=json.loads((out/'native-world/live-report.json').read_text())
                    assert result['success'] and result['original_returns']=='8',result
                print(json.dumps(dict(success=True, world_frames=world_frames, edit_ordinal=ordinal,
                                      edit_tick=tick, before=before, after=after)),flush=True)
                return
            if layout_lifecycle and viewer:
                menu.wait(lambda:viewer.poll() is not None,'independent original RGB565 comparison',seconds=35)
                result=json.loads((out/'native-world/live-report.json').read_text())
                assert viewer.returncode==0 and result['success'] and result['queues']==8, result.get('error')
                assert not (result['native_bypass_count'] or result['original_oracles_read'] or
                            result['original_pixels_used_as_native_inputs']), result
                comparisons=[]
                for row in result['checkpoints']:
                    original_pixels=(out/'capture'/f"producer-oracle-{row['oracle']:04d}.565").read_bytes()
                    native_pixels=(out/'native-world'/row['path']).read_bytes()
                    assert len(original_pixels)==len(native_pixels) and len(native_pixels)%2==0
                    differences=0
                    if original_pixels!=native_pixels:
                        differences=sum(a!=b for a,b in zip(struct.iter_unpack('<H',original_pixels),
                                                            struct.iter_unpack('<H',native_pixels),strict=True))
                    menu.beat()
                    comparisons.append(dict(sequence=row['sequence'],canvas=row['canvas'],
                                            pixels=len(native_pixels)//2,differences=differences))
                assert comparisons
                print(json.dumps(dict(original_pixel_comparison=comparisons)),flush=True)
            menu.hold(3)
            open_mini(menu,env['DISPLAY'])
            menu.send(17,29)
            name = 'TerrainV1'
            menu.send(13,31,name=name)
            save = menu.wait(lambda:next((p for p in (game/'Save').iterdir()
                             if p.name.casefold()==(name+'.sav').casefold() and p.stat().st_size),None),'named save')
            menu.hold(1)
            saved_sha = handoff.sha(save)
            open_mini(menu,env['DISPLAY'])
            menu.send(17,28)
            menu.wait(lambda:menu.screen(12),'load menu')
            payload = menu.wait(lambda:lane(wire,110592,12960),'saved map list')
            menu.send(12,31,saved_row(payload,name))
            restored = menu.wait(lambda:event(3),'restored original map')
            assert restored['map_label']==original['map_label'] and restored['cells']==original['cells']
            assert restored['generation']>original['generation'] and handoff.sha(save)==saved_sha
            if layout_lifecycle:
                def restored_layout():
                    trace = out/'terrain-handoff'/handoff.WORLD_NAME
                    if not trace.is_file():
                        return False
                    observed = set()
                    with trace.open('rb') as stream:
                        while header := stream.read(16):
                            if len(header)!=16 or header[:8]!=b'MNMWT001':
                                return False
                            size = struct.unpack_from('<I',header,12)[0]
                            if size<184 or size>10*1024*1024:
                                raise ValueError('Malformed World terrain snapshot')
                            packet = stream.read(size-16)
                            if len(packet)!=size-16:
                                return False
                            observed.add(struct.unpack_from('<I',packet,176-16+20)[0])
                    return {original['generation'],restored['generation']}<=observed
                menu.wait(restored_layout,'view-zero snapshot after original Save and Load')
            menu.hold(.25)
        finally:
            subprocess.run(['wineserver','-k'],env=env,timeout=10,check=False)
            if game_process.poll() is None:
                os.killpg(game_process.pid,signal.SIGTERM)
            game_process.wait(timeout=15)
            run('wineserver','-w',env=env)
    print(json.dumps(dict(success=True,rows=rows(),save=save.name,save_sha256=saved_sha,
                          edit=dict(ordinal=ordinal,before=before,after=after,tick=tick))),flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--main-root',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--prefix-template',type=Path)
    parser.add_argument('--prefix-directory',type=Path,help='Fresh private scratch prefix below /dev/shm')
    observation = parser.add_mutually_exclusive_group()
    observation.add_argument('--ring',action='store_true')
    observation.add_argument('--world',action='store_true')
    observation.add_argument('--bypass',action='store_true')
    observation.add_argument('--layout-lifecycle',action='store_true')
    parser.add_argument('--world-renderer',type=Path)
    parser.add_argument('--layout-linked-fixture',action='store_true',
                        help='Give a visible Forest definition two existing linked frames in the private copy')
    parser.add_argument('--native-sources',action='store_true')
    parser.add_argument('--native-direct',action='store_true')
    parser.add_argument('--redcap-shadow',action='store_true')
    parser.add_argument('--redcap-body',choices=('0','1','auto'),default='0')
    parser.add_argument('--redcap-miss',action='store_true')
    parser.add_argument('--body-family-fixture',action='store_true')
    parser.add_argument('--wraith-fixture', action='store_true')
    parser.add_argument('--wraith-motion', action='store_true')
    parser.add_argument('--flight-fixture',action='store_true')
    parser.add_argument('--ground-motion',action='store_true')
    parser.add_argument('--flight-journey', choices=('climb','descent'))
    parser.add_argument('--flight-view', type=int, choices=range(4), default=0)
    parser.add_argument('--flight-first-tick', type=int, choices=range(1, 200), metavar='1..199')
    parser.add_argument('--body-family-miss',type=int,choices=handoff.BODY_SPRITES)
    args = parser.parse_args()
    if args.layout_linked_fixture and not args.layout_lifecycle:
        parser.error('--layout-linked-fixture requires --layout-lifecycle')
    if args.world_renderer and not (args.world or args.bypass or args.layout_lifecycle):
        parser.error('--world-renderer requires --world, --bypass or --layout-lifecycle')
    if args.native_sources and not (args.bypass and args.world_renderer):
        parser.error('--native-sources requires --bypass and --world-renderer')
    if args.native_direct and not args.native_sources:
        parser.error('--native-direct requires --native-sources')
    if args.redcap_shadow and not (args.world or args.bypass):
        parser.error('--redcap-shadow requires --world or --bypass')
    if args.redcap_miss and not (args.redcap_shadow and args.redcap_body!='0'):
        parser.error('--redcap-miss requires the cache and the paired Redcap capture')
    if args.body_family_miss is not None and not ((args.body_family_fixture or args.wraith_fixture) and args.redcap_shadow and
                                                  args.redcap_body!='0' and not args.redcap_miss):
        parser.error('--body-family-miss needs a body fixture, shadow capture and an enabled cache')
    if args.flight_fixture and not (args.body_family_fixture and (args.ring or (args.world and args.redcap_shadow))):
        parser.error('--flight-fixture needs the mixed fixture and resident journal or paired World capture')
    if args.ground_motion and not (args.body_family_fixture and args.world and args.redcap_shadow and
                                   not (args.world_renderer or args.flight_fixture)):
        parser.error('--ground-motion requires the private World body fixture')
    if args.wraith_motion and not args.wraith_fixture:
        parser.error('--wraith-motion requires the Wraith fixture')
    if (args.flight_view or args.flight_first_tick is not None) and not (args.flight_journey or args.ground_motion or args.wraith_motion):
        parser.error('View and first tick require a movement fixture')
    if args.flight_journey and not (args.flight_fixture and args.world and not args.world_renderer):
        parser.error('--flight-journey requires the private World flight fixture')
    if args.wraith_fixture and not (args.world and args.redcap_shadow and
                                    not (args.body_family_fixture or args.world_renderer)):
        parser.error('--wraith-fixture requires a paired World capture')
    if args.body_family_miss is not None and (args.body_family_miss == 13) != args.wraith_fixture:
        parser.error('Choose the Wraith fixture for a Wraith cache miss')
    renderer=args.world_renderer.resolve(strict=True) if args.world_renderer else None
    main_root, out = args.main_root.resolve(), args.output.resolve()
    if not out.is_relative_to(ROOT/'working') or not os.environ.get('DISPLAY'):
        raise ValueError('Use owned working output and an authenticated private display')
    prefix = out/'wineprefix'
    if args.prefix_directory:
        scratch = args.prefix_directory.absolute()
        parent = scratch.parent.resolve(strict=True)
        if not parent.is_relative_to(Path('/dev/shm')) or scratch.exists() or scratch.is_symlink():
            raise ValueError('Scratch prefix must be a fresh child below /dev/shm')
        prefix = parent/scratch.name
    out.mkdir(parents=True)
    env = {name:value for name,value in os.environ.items() if not name.startswith('MNM_')}
    env.update(WINEPREFIX=str(prefix), WINEDEBUG='-all',
               WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d',
               LIBGL_ALWAYS_SOFTWARE='1',MNM_LIVE_TERRAIN_HANDOFF='auto' if args.ring else '1')
    if args.ring:
        env['MNM_LIVE_TERRAIN_CAPTURE']='1'
    if args.world or args.bypass or args.layout_lifecycle:
        env[handoff.WORLD_CAPTURE]='1'
    if args.layout_lifecycle:
        env[handoff.WORLD_ASSEMBLY]='1'
        env[handoff.WORLD_LAYOUT]='1'
    if args.bypass:
        env[handoff.BYPASS]='1'
    if args.native_sources:
        env[handoff.SOURCES]='1'
    if args.native_direct:
        env[handoff.DIRECT]='1'
    if args.redcap_shadow:
        env[handoff.REDCAP_SHADOW]='1'
    if args.body_family_fixture and args.redcap_shadow and not (args.flight_fixture or args.ground_motion):
        env['MNM_TERRAIN_BODY_FIXTURE_POSE']='1'
    world_frames = 4
    if args.wraith_fixture:
        world_frames = 16
        env['MNM_LIVE_TERRAIN_WORLD_FLIGHT_CAPTURE']='1'
        env['MNM_LIVE_TERRAIN_WORLD_FIRST_TICK']='1'
        env['MNM_WRAITH_FIXTURE_TRACE']=windows(out/'wraith-actors.bin')
        if args.wraith_motion:
            env['MNM_WRAITH_FIXTURE_MOTION']='1'
            env['MNM_TERRAIN_FLIGHT_FIXTURE_VIEW']=str(args.flight_view)
            env['MNM_LIVE_TERRAIN_WORLD_FIRST_TICK']=str(args.flight_first_tick or 20)
    if args.flight_journey or args.ground_motion:
        world_frames = 16
        env['MNM_LIVE_TERRAIN_WORLD_FLIGHT_CAPTURE']='1'
        env['MNM_TERRAIN_FLIGHT_FIXTURE_VIEW']=str(args.flight_view)
        env['MNM_LIVE_TERRAIN_WORLD_FIRST_TICK']=str(args.flight_first_tick or (9 if args.ground_motion else 7 if args.flight_view else 2))
    elif args.flight_fixture and args.world:
        env['MNM_LIVE_TERRAIN_WORLD_FIRST_TICK']='11'
    env[handoff.REDCAP_BODY]=args.redcap_body
    verify = main_root/'tools/original-manifest.sh'
    run(verify,'verify')
    try:
        template = args.prefix_template or main_root/'working/wineprefix-x86_64'
        metadata = stage(main_root,out,template.resolve(),env,renderer,args.body_family_fixture,args.flight_fixture,args.flight_journey,args.wraith_fixture,args.ground_motion,args.wraith_motion)
        if args.layout_linked_fixture:
            terrain = out/'game/Realms/Celtic/Forest/Terrain.ttd'
            original_hash=handoff.sha(terrain)
            data=bytearray(terrain.read_bytes())
            definition=16+893*356
            assert data[:4]==b'TTD\0' and struct.unpack_from('<I',data,definition+0x84)==(893,)
            assert all(struct.unpack_from('<I',data,definition+offset)==(0,) for offset in (0xd0,0xe0))
            struct.pack_into('<I',data,definition+0xd0,894)
            struct.pack_into('<I',data,definition+0xe0,895)
            terrain.write_bytes(data)
            print(json.dumps(dict(linked_fixture=dict(original_sha256=original_hash,
                staged_sha256=handoff.sha(terrain),definition=893,linked_frames=[894,895]))),flush=True)
        journey(main_root,out,metadata,env,args.world or args.bypass,renderer,args.redcap_miss,
                args.body_family_miss,world_frames,layout_lifecycle=args.layout_lifecycle)
        if args.body_family_fixture and args.redcap_shadow:
            directory = out/'terrain-handoff'
            game = out/'game'
            model = handoff.module('verify-redcap-body-shadow.py')
            worlds = model.compare(directory/handoff.WORLD_NAME,directory/handoff.REDCAP_NAME,game=game)
            assert len(worlds)==world_frames
            if args.flight_journey or args.ground_motion:
                assert {world['view'] for world in worlds} == {args.flight_view}
            if not (args.flight_fixture or args.ground_motion):
                for pair_types in ({10,14}, {2,7}):
                    assert any(pair['equal_depth'] and pair['pixels']>0 and set(pair['families'])==pair_types
                               for world in worlds for pair in world['mixed_family_overlaps']), pair_types
                assert {row['facing'] for world in worlds for row in world['body_rows']
                        if row['family']==17} == {0,3,6,7}
            # The Wraith has a separate fixture with real owner visibility.
            families = FLYERS if args.flight_fixture else set(handoff.BODY_SPRITES)-{13}
            if args.ground_motion:
                families -= set(FLYERS)
            for family in families:
                samples = [row for world in worlds for row in world['body_rows'] if row['family']==family
                           and (args.flight_journey or not args.flight_fixture or row['steady_flight'])]
                native = args.redcap_body!='0' and not args.redcap_miss and args.body_family_miss!=family
                width = 2 if family in (2,4,6,7,8,9,17,18) else 1
                assert {row['width'] for row in samples} == {width}, (family,samples)
                assert samples and all(bool(row['route'])==native for row in samples), (family,samples)
                if args.ground_motion:
                    moving = any(row['route_motion'] for row in samples)
                    fine_positions = {tuple(row['fine'][:2]) for row in samples}
                    assert moving == (family != 22), (family, moving)
                    assert (len(fine_positions) > 1) == moving, (family, fine_positions)
                if args.flight_journey == 'climb':
                    heights = [row['fine'][2] for row in samples]
                    assert heights[0] <= 80 and heights[-1] > heights[0], (family, heights)
                    assert any(row['route_motion'] and row['route_cell'][2] > row['cell'][2]
                               for row in samples), (family, samples)
                if args.flight_journey == 'descent':
                    assert samples[0]['airborne'] and not samples[-1]['airborne'], (family, samples)
                    assert samples[-1]['fine'][2] < samples[0]['fine'][2], (family, samples)
                    assert any(row['height_delta'] < 0 for row in samples), (family, samples)
                if args.flight_fixture and not args.flight_journey:
                    assert len({tuple(row['fine'][:2]) for row in samples})>=2, (family,samples)
                    assert {5,31} <= {row['row'][5] for row in samples}, (family,samples)
        if args.wraith_fixture:
            comparison = check_wraith_fixture(out, world_frames, args.redcap_body!='0',
                                              args.body_family_miss==13, args.redcap_miss,
                                              moving=args.wraith_motion, view=args.flight_view)
            print(json.dumps(comparison), flush=True)
        if args.redcap_body!='0':
            with (out/'terrain-handoff'/handoff.REDCAP_CACHE_NAME).open('rb') as cache:
                ready, native, fallback = struct.unpack_from('<3I', cache.read(40), 24)
            assert ready==1
            if args.redcap_miss:
                assert not native and fallback>0
            else:
                assert native>0
            print(json.dumps(dict(redcap_cache_ready=ready,redcap_native=native,
                                  redcap_fallback=fallback)),flush=True)
        if args.bypass:
            plan=out/'terrain-handoff'/handoff.PLAN_NAME
            with plan.open('rb') as source:
                header=source.read(64)
            built, appended, references, timeouts, refused=struct.unpack_from('<5I',header,32)
            if built<3 or appended<1000 or timeouts or (renderer and not references):
                raise ValueError(f'Insufficient native terrain generation {built=} {appended=} {timeouts=}')
            print(json.dumps(dict(built=built,appended=appended,references=references,
                                  timeouts=timeouts,refused=refused)),flush=True)
        if args.native_sources:
            result=json.loads((out/'native-world/live-report.json').read_text())
            totals={name:sum(row[name] for row in result['samples']) for name in
                    ('native_terrain_definitions','native_terrain_draws','inline_raster_source_bytes',
                     'native_terrain_direct_draws','native_terrain_direct_bytes','source_bytes','request_bytes')}
            if not totals['native_terrain_draws'] or (not args.native_direct and not totals['native_terrain_definitions']):
                raise ValueError(f'No native terrain sources consumed {totals}')
            if args.native_direct and not totals['native_terrain_direct_draws']:
                raise ValueError(f'No terrain rows consumed directly {totals}')
            with (out/'terrain-handoff'/handoff.SOURCE_NAME).open('rb') as source:
                prepared, = struct.unpack_from('<I',source.read(44),40)
            if not prepared:
                raise ValueError('No terrain draws used host-prepared sprite runs')
            print(json.dumps(dict(**totals,host_prepared_draws=prepared)),flush=True)
    finally:
        run(verify,'verify')


if __name__=='__main__':
    main()
