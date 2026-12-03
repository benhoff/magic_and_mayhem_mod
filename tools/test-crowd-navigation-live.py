#!/usr/bin/env python3
"""Own one bounded private campaign and retain navigation observations in SQLite.

The control queue accepts ordinary X11 input only on the private desktop. This
probe never edits simulation memory or a user's saves/prefix/display.
"""
import argparse
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import signal
import sqlite3
import struct
import subprocess
import sys
import time
import tempfile
import io
import tarfile
import re
import shutil

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from coverage_evidence import read_json, read_bytes, write_report
from coverage_claims import required_sources, behavior_contract, scenario_contract


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def completed_move_trace(raw):
    header = struct.Struct('<8sII')
    if len(raw) < 32 or header.unpack_from(raw) != (b'MNMHOLD1', 1, 32):
        raise ValueError('Invalid completed Move hold header')
    tag, count, overflow = header.unpack_from(raw, len(raw)-16)
    if tag != b'MNMEND01' or overflow or count > 256 or len(raw) != 32+32*count:
        raise ValueError('Incomplete or overflowing completed Move hold trace')
    events = []
    active = set()
    for event, session, order, tick, slot, x, y, z in struct.iter_unpack('<8I', raw[16:-16]):
        identity = (session, order, slot, x, y, z)
        if not session or not order or slot >= 256 or max(x,y,z) > 65535:
            raise ValueError('Invalid completed Move identity')
        if event == 1 and identity not in active:
            active.add(identity)
        elif event == 2 and identity in active:
            active.remove(identity)
        else:
            raise ValueError('Unexpected completed Move hold event')
        events.append(dict(event='hold' if event == 1 else 'command', session=session,
                           order=order, tick=tick, slot=slot, goal=[x,y,z]))
    return events


def private_display_number(output):
    """Keep this diagnostic out of the concurrent low-number display pool."""
    digest = hashlib.sha256(os.fsencode(output)).digest()
    start = int.from_bytes(digest[:2], 'little') % 3072
    for offset in range(16):
        number = 1024 + (start + offset) % 3072
        if not os.path.lexists(f'/tmp/.X11-unix/X{number}') and not os.path.lexists(f'/tmp/.X{number}-lock'):
            return number
    raise RuntimeError('No free private diagnostic display number')


def probe_environment(root, main_root, save, yielding, navigation=True, profiling=False, holding=False, controls_mode='1'):
    """Pin both arms independently of public defaults and inherited options."""
    return dict(QT_QPA_PLATFORM='xcb',MNM_AUTO_LAUNCH='1',MNM_RTS_CONTROLS=controls_mode,
        MNM_NAV_PERFORMANCE=str(profiling)if profiling in ('control','stages')else '1' if profiling else '0',
        MNM_CROWD_NAVIGATION='1' if navigation else '0',MNM_CROWD_YIELD='1' if yielding else '0',
        MNM_CROWD_HOLD_MOVE='1' if holding else '0',
        MNM_CROWD_TRACE_INPUT='0' if profiling else '1',
        MNM_GLYPH_BACKEND='takeover',MNM_CACHE_ADAPTERS='1',MNM_TERRAIN_LIGHTING='original',
        MNM_WORLD_IMAGE_REUSE='1',MNM_WORLD_FIRST_SEAL_BASELINE='1',MNM_MENU_DIRECTPLAY_DX6='1',
        MNM_MENU_SAVE_STORE=str(save),MNM_CAMPAIGN_CASTING_COMBAT='0' if profiling else '1',
        MNM_CAMPAIGN_INPUT_ADMISSION='0',MNM_CAMPAIGN_ORDER_ADMISSION='0',
        MNM_PERFORMANCE_RECORDING='0',MNM_RENDER_SESSION_ARCHIVE='0',MNM_REUSE_ENVIRONMENTS='0',MNM_VERIFY_ORIGINALS='1',
        MNM_WORKING_STORAGE_POLICY=str(main_root/'working/storage-policy-local.json'))


def query_workshop_window(environment):
    result=subprocess.run(['xwininfo','-root','-tree'],env=environment,capture_output=True,text=True,timeout=5)
    if result.returncode:return None,dict(returncode=result.returncode,stderr=result.stderr[:2048])
    matches=re.findall(r'(0x[0-9a-f]+) "Magic & Mayhem Workshop"',result.stdout)
    if len(matches)>1:raise ValueError('Ambiguous private Workshop window')
    return int(matches[0],16)if matches else None,None


def request_game_close(out):
    """Normal WM_DELETE_WINDOW on the exact owned backend, not a Wine kill."""
    owner=json.loads((out/'owner/owner.json').read_text())
    authority=out/'owner/Xauthority'
    if Path(owner['authority']).resolve()!=authority.resolve() or sha(authority)!=owner['authority_sha256']:
        raise ValueError('Private display authority changed before normal close')
    environment=dict(os.environ,DISPLAY=owner['display'],XAUTHORITY=str(authority))
    tree=subprocess.check_output(['xwininfo','-root','-tree'],env=environment,text=True,timeout=5)
    windows=re.findall(r'(0x[0-9a-f]+) "Magic & Mayhem": \("chaos.exe" "chaos.exe"\)',tree)
    if not windows:return dict(requested=False,reason='Private game window already absent')
    if len(windows)!=1:raise ValueError('Ambiguous private game window')
    x=c.CDLL('libX11.so.6');x.XOpenDisplay.argtypes=[c.c_char_p];x.XOpenDisplay.restype=c.c_void_p
    x.XInternAtom.argtypes=[c.c_void_p,c.c_char_p,c.c_int];x.XInternAtom.restype=c.c_ulong
    x.XSendEvent.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_long,c.c_void_p]
    x.XFlush.argtypes=x.XCloseDisplay.argtypes=[c.c_void_p]
    class Message(c.Structure):
        _fields_=[('type',c.c_int),('serial',c.c_ulong),('send_event',c.c_int),('display',c.c_void_p),
            ('window',c.c_ulong),('message_type',c.c_ulong),('format',c.c_int),('data',c.c_long*5)]
    previous=os.environ.get('XAUTHORITY');os.environ['XAUTHORITY']=str(authority)
    try:display=x.XOpenDisplay(owner['display'].encode())
    finally:
        if previous is None:os.environ.pop('XAUTHORITY',None)
        else:os.environ['XAUTHORITY']=previous
    if not display:raise ValueError('Private backend unavailable for normal close')
    try:
        window=int(windows[0],16)
        message=Message(type=33,display=display,window=window,message_type=x.XInternAtom(display,b'WM_PROTOCOLS',0),format=32)
        message.data[0]=x.XInternAtom(display,b'WM_DELETE_WINDOW',0)
        if not x.XSendEvent(display,window,0,0,c.byref(message)):raise ValueError('Private normal close refused')
        x.XFlush(display)
        return dict(requested=True,window=windows[0],display=owner['display'],host_monotonic_ns=time.monotonic_ns())
    finally:x.XCloseDisplay(display)


def stop_private_consumers(prefix, out):
    """Stop only processes with this owned prefix or display authority witness."""
    stopped=[];prefix=str(prefix.resolve());authority=str(out/'owner/Xauthority')
    for proc in Path('/proc').iterdir():
        if not proc.name.isdecimal() or int(proc.name)==os.getpid():continue
        try:
            command=(proc/'cmdline').read_bytes().replace(b'\0',b' ').decode(errors='replace')
            fields=(proc/'stat').read_text().split(') ',1)[1].split()
            if fields[0]=='Z':continue
            environment=dict(v.split(b'=',1)for v in(proc/'environ').read_bytes().split(b'\0')if b'='in v)
            owns=any(environment.get(k)==prefix.encode()for k in(b'WINEPREFIX',b'MNM_OWNED_WINE_PREFIX'))
            owns=owns or ('Xvfb'in command and authority in command)
            if not owns:
                for fd in(proc/'fd').iterdir():
                    try:owns=os.readlink(fd).startswith(prefix+'/')
                    except OSError:continue
                    if owns:break
            if not owns:continue
            stopped.append(dict(pid=int(proc.name),start=fields[19],command=command))
            os.kill(int(proc.name),signal.SIGTERM)
        except (OSError,ValueError):continue
    time.sleep(.3)
    for item in stopped:
        try:
            fields=(Path('/proc')/str(item['pid'])/'stat').read_text().split(') ',1)[1].split()
            if fields[19]==item['start'] and fields[0]!='Z':
                os.kill(item['pid'],signal.SIGKILL);item['forced']=True
        except OSError:pass
    return stopped


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--main-root', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--report', type=Path, required=True)
    p.add_argument('--seconds', type=int, default=600)
    p.add_argument('--yielding', action='store_true')
    p.add_argument('--hold-completed-move', action='store_true')
    p.add_argument('--controls-mode', choices=('1','selection'), default='1')
    p.add_argument('--seed-save',type=Path,help='Previously prepared private .sav with .mnm/.mnt companions under this checkout working/')
    p.add_argument('--shell',type=Path,help='Exact owned host binary to copy and retain instead of the main checkout build')
    p.add_argument('--prefix-template',type=Path,help='Stopped verified prefix template inside this checkout working/')
    p.add_argument('--arm',choices=['original','spread','yield'])
    p.add_argument('--profile',action='store_true')
    p.add_argument('--profile-control',action='store_true')
    p.add_argument('--profile-stages',action='store_true')
    p.add_argument('--enemy-task-selection', action='store_true',
                   help='Require the guarded enemy task selector to save a live winner')
    p.add_argument('--hostile-candidate', action='store_true',
                   help='Require guarded PE32 hostile candidate completion in the saved battle')
    p.add_argument('--hostile-preparation', action='store_true',
                   help='Require a successful PE32 hostile task preparation in the saved battle')
    p.add_argument('--hostile-grouping', action='store_true',
                   help='Require guarded PE32 hostile-memory cache-miss grouping')
    p.add_argument('--hostile-features', action='store_true',
                   help='Require the guarded PE32 feature prefix in the hostile candidate detour')
    p.add_argument('--hostile-winner-save', action='store_true',
                   help='Require a guarded native kind 6 winner save')
    p.add_argument('--hostile-task-replacement', action='store_true',
                   help='Require a guarded native direct-root active-task decision')
    p.add_argument('--hostile-target-probes', action='store_true',
                   help='Require native hostile target selection and probe scheduling')
    p.add_argument('--hostile-task-install', action='store_true',
                   help='Require native installation of a chosen hostile kind 6 task')
    p.add_argument('--hostile-initial-groups', action='store_true',
                   help='Require native hostile-memory root and singleton construction')
    p.add_argument('--hostile-task-execution', action='store_true',
                   help='Require native ordinary-melee task execution and an issued order')
    p.add_argument('--hostile-task-retirement', action='store_true',
                   help='Require a native active-task retirement in the saved battle')
    p.add_argument('--creature-memory', action='store_true',
                   help='Require native memory-cache invalidation, new sightings and matches in the saved battle')
    p.add_argument('--owner-scheduler', action='store_true',
                   help='Require native planning, execution and retirement dispatch in the saved battle')
    p.add_argument('--task-target-refresh', action='store_true',
                   help='Require native task-target resolution and a center refresh in the saved battle')
    p.add_argument('--spell-readiness', action='store_true',
                   help='Require native spell mana readiness decisions in the saved battle')
    p.add_argument('--kind6-journey', choices=('profile', 'shadow', 'host'),
                   help='Require a kind 6 offer joined to its installed task and creature outcome')
    p.add_argument('--summon-quick-battle', action='store_true', help='Start the documented four-player Quick Battle for summon discovery')
    p.add_argument('--summon-lineage', choices=('stock', 'host'),
                   help='Observe the AI summon chain in a private saved campaign')
    p.add_argument('--summon-readiness-inventory', action='store_true',
                   help='Require a saved summon battle with a witnessed mana-item readiness path')
    p.add_argument('--summon-readiness', choices=('shadow', 'host'),
                   help='Compare or apply one-cast immediate readiness at kind 15 call sites')
    p.add_argument('--summon-cast', choices=('baseline', 'host'),
                   help='Compare original and native kind 15 cast submission in Quick Battle')
    p.add_argument('--summon-score-host', action='store_true',
                   help='Require a host kind 15 score applied in the saved battle')
    p.add_argument('--kind13-candidate', action='store_true',
                   help='Require a native kind 13 candidate in the saved battle')
    p.add_argument('--ai-energy-normal',action='store_true',help='Verify default campaign AI acceleration without profiling')
    p.add_argument('--production-cadence', action='store_true',
                   help='Measure the full saved route using the selected gameplay controls and ground-pick confirmation')
    p.add_argument('--ordinary-route-arm', choices=('original','candidate'),
                   help='Compare ordinary routing under the public crowd and combat policy')
    p.add_argument('--ai-energy-trial',action='store_true',help='Compare guarded SSE2 energy with the original x87 loop')
    p.add_argument('--planner-evaluator-profile',action='store_true',help='Time the original evaluators and snapshot refresh')
    p.add_argument('--pre-animation-profile',action='store_true',help='Split the accepted update up to the first global animation')
    p.add_argument('--animation-setup-profile',action='store_true',help='Split global animation, preparation and scene setup up to the World queue')
    p.add_argument('--profile-stage-window',action='store_true',help='Record one active call-body window')
    p.add_argument('--world-queue-probe',type=int,choices=(1,2,3,4),help='Record coarse timings, one replay input, detailed timings, or sampled World spans')
    p.add_argument('--world-ack-compare', nargs='?', const='ingestion',
                   choices=('ingestion', 'source-index', 'descriptor-crc'), help='Compare native acknowledgement paths')
    p.add_argument('--pacer-deadline',nargs='?',const='compare',
                   choices=('compare','reverse','poll-load','sleep-load','short-compare','short-reverse'),
                   help='Compare the guarded wait in a saved-battle route or capture the dense save opening')
    world_control=p.add_mutually_exclusive_group()
    world_control.add_argument('--world-equal-control',action='store_true',help='Interleave both World packet comparators in the sampled fixture')
    world_control.add_argument('--world-palette-index-control',action='store_true',
                               help='Interleave the old and palette-keyed World source lookup')
    world_control.add_argument('--world-palette-control',action='store_true',help='Interleave scalar and SSE2 terrain palette packing')
    world_control.add_argument('--world-sprite-control',action='store_true',help='Interleave existing and SSE2 terrain sprite copying')
    world_control.add_argument('--world-state-control',action='store_true',help='Interleave existing and fused terrain caller-state preparation')
    world_control.add_argument('--world-validation-cache-control',action='store_true',
                               help='Interleave fresh validation and exact terrain prefix reuse')
    p.add_argument('--world-state-load',action='store_true',help='Measure caller-state preparation from the retained dense save opening')
    p.add_argument('--reply-wake',choices=('compare','capture','poll'),help='Select a resident reply notification diagnostic or force polling')
    p.add_argument('--minimap-batch-control', action='store_true', help='Compare scalar and batched minimap terrain stores in one battle')
    p.add_argument('--minimap-host', choices=('compare','timing','compose-timing','compose-compare','compose-default'), help='Exercise the native minimap worker')
    p.add_argument('--controller',type=Path,help='Owned ordinary-input controller, invoked with --output')
    p.add_argument('--measure-seconds',type=int,default=40)
    p.add_argument('--route-legs',type=int,choices=(2,4,6,8),
                   help='Use a fixed prefix of the production cadence route')
    p.add_argument('--controller-fixture',type=Path,help='Exact authored route contract passed to the controller')
    a = p.parse_args()
    a.hostile_candidate |= a.hostile_features
    if a.controller_fixture is not None and not a.controller:p.error('A controller fixture requires a controller')
    if a.arm is not None:
        if a.yielding:p.error('Choose explicit arm or --yielding')
        a.yielding=a.arm=='yield'
    if not 10<=a.measure_seconds<=300:p.error('Measurement must be10..300seconds')
    if a.world_state_load and (not (a.world_state_control or a.world_validation_cache_control) or a.seed_save is not None or a.controller_fixture):
        p.error('Caller-state load uses the retained dense save without an ordinary input route')
    if a.world_ack_compare and (a.world_queue_probe!=1 or not a.profile_stages or not a.controller_fixture or a.reply_wake):
        p.error('ACK comparison requires signalled coarse World timings and a saved route')
    if a.world_queue_probe == 4 and (not a.profile_stages or not (a.controller_fixture or a.world_state_load)):
        p.error('Sampled World spans require call stages and a verified route fixture')
    if a.minimap_batch_control and (a.world_queue_probe != 4 or not a.controller_fixture):
        p.error('Minimap store comparison requires detailed call stages and a verified route fixture')
    if a.minimap_host and (a.minimap_batch_control or a.world_queue_probe != 4):
        p.error('Host minimap pilot requires detailed call stages and its own saved route')
    terrain_controls={
        'terrain_equal_control': ('MNM_WORLD_EQUAL_CONTROL',a.world_equal_control),
        'terrain_palette_index_control': ('MNM_WORLD_EQUAL_CONTROL',a.world_palette_index_control),
        'terrain_palette_control': ('MNM_WORLD_PALETTE_CONTROL',a.world_palette_control),
        'terrain_sprite_control': ('MNM_WORLD_SPRITE_CONTROL',a.world_sprite_control),
        'terrain_state_control': ('MNM_WORLD_STATE_CONTROL',a.world_state_control),
        'terrain_validation_cache_control': ('MNM_WORLD_STATE_CONTROL',a.world_validation_cache_control),
    }
    terrain_control=next((key for key,(_,selected) in terrain_controls.items() if selected),None)
    if terrain_control and a.world_queue_probe!=4:
        p.error('Terrain controls require sampled World spans')
    if a.world_queue_probe and (a.arm!='original' or not a.controller):
        p.error('Queue probe requires the original arm and a controller')
    pacer_load=a.pacer_deadline in ('poll-load','sleep-load')
    pacer_short = a.pacer_deadline in ('short-compare', 'short-reverse')
    if a.pacer_deadline and ((a.arm!='original' and not pacer_short) or not a.controller or a.world_queue_probe or a.reply_wake):
        p.error('Pacer measurement requires a controller without World queue probes, and the original arm for the existing wait')
    if pacer_load and (not a.profile or a.seed_save is not None or a.controller_fixture):
        p.error('Pacer load capture requires the retained dense save and ordinary profiling')
    if a.pacer_deadline and not pacer_load and (not a.profile_stages or not a.controller_fixture):
        p.error('Pacer route comparison requires call stages and a verified route fixture')
    if a.production_cadence:
        if a.arm not in ('spread', 'yield') or not a.controller or not a.controller_fixture:
            p.error('Production cadence requires a saved route, its controller and a spread or yield arm')
        if a.profile or a.profile_stages or a.profile_control or a.profile_stage_window:
            p.error('Production cadence measures gameplay without the navigation profiler')
        a.ai_energy_normal |= a.controls_mode == '1'
    selection_route = a.ordinary_route_arm and a.controls_mode == 'selection'
    if a.ordinary_route_arm and not a.controller:
        p.error('Ordinary route comparison requires an input controller')
    if a.route_legs and not a.production_cadence:
        p.error('A fixed route prefix requires the production cadence controller')
    if a.enemy_task_selection and (not a.production_cadence or a.route_legs != 2):
        p.error('Enemy task selection proof requires the two-leg production route')
    if a.enemy_task_selection and (a.controls_mode != '1' or a.profile or a.profile_stages
                                   or a.profile_control or a.profile_stage_window):
        p.error('Enemy task selection requires full controls and no navigation profile')
    hostile_observation = (a.summon_lineage or a.hostile_candidate or a.hostile_preparation or
                           a.hostile_grouping or a.hostile_winner_save or
                           a.hostile_task_replacement or a.hostile_target_probes or
                           a.hostile_task_install or a.hostile_initial_groups or a.hostile_task_execution or
                           a.hostile_task_retirement or a.creature_memory or a.owner_scheduler or
                           a.task_target_refresh or a.spell_readiness or a.summon_score_host or a.kind13_candidate or
                           a.kind6_journey)
    if a.kind6_journey and (a.arm != 'original' or a.production_cadence or a.hostile_task_install
                            or a.hostile_task_execution or a.hostile_target_probes or a.hostile_preparation):
        p.error('Kind 6 journey requires the original battle arm and stock install, execute and preparation entry points')
    if a.summon_lineage and (a.production_cadence or a.arm != 'original'
                             or not (a.seed_save or a.summon_quick_battle)
                             or a.summon_score_host):
        p.error('Summon lineage requires a prepared save and the original arm')
    if a.summon_quick_battle and a.kind6_journey not in (None, 'profile'):
        p.error('Quick Battle supports stock kind 6 observation alongside the summon workers')
    if a.summon_quick_battle and (not a.summon_lineage or a.seed_save):
        p.error('Quick Battle summon discovery starts without an existing save')
    if a.summon_readiness and (not a.summon_lineage or a.spell_readiness
                               or (a.summon_readiness == 'host' and not (a.summon_quick_battle or a.summon_readiness_inventory))):
        p.error('Summon readiness needs the original readiness entry and summon lineage observation')
    if a.summon_readiness_inventory and (not a.summon_readiness or not a.seed_save):
        p.error('Inventory-backed summon readiness proof needs an owned saved battle')
    if a.summon_cast and (not a.summon_quick_battle or a.summon_lineage != 'host'):
        p.error('The summon cast comparison uses the same host scoring in both Quick Battle arms')
    if hostile_observation and (not a.controller or a.controls_mode != '1' or a.profile or
                                a.profile_stages or a.profile_control or a.profile_stage_window):
        p.error('Hostile AI proof requires an unprofiled saved battle with full controls')
    if (a.hostile_preparation or a.hostile_grouping or a.hostile_features or
            a.hostile_winner_save or a.hostile_task_replacement or a.hostile_target_probes or
            a.hostile_task_install or a.hostile_initial_groups or a.hostile_task_execution or
            a.hostile_task_retirement or a.creature_memory or a.owner_scheduler or
            a.task_target_refresh or a.spell_readiness or a.summon_score_host or a.kind13_candidate) and a.production_cadence:
        p.error('The selected hostile AI checks use the saved battle observation controller')
    if a.ai_energy_normal and (a.controls_mode != '1' or a.profile or a.profile_stages
                               or a.profile_control or a.profile_stage_window or not a.controller_fixture):
        p.error('Default campaign AI validation uses full controls and a saved route without profiling')
    if a.ai_energy_trial and not a.planner_evaluator_profile:
        p.error('AI energy trials require the planner-evaluator profile')
    if a.planner_evaluator_profile and not a.pre_animation_profile:
        p.error('Evaluator profiling requires the early World stage profile')
    if a.animation_setup_profile and (not a.profile_stages or a.world_queue_probe!=1 or
                                     not a.controller_fixture or a.arm!='original' or
                                     a.pre_animation_profile or a.reply_wake or a.pacer_deadline or a.world_ack_compare):
        p.error('Animation and setup profiling requires the original arm, coarse World timings and one verified stage window')
    if a.pre_animation_profile and (not a.profile_stages or a.world_queue_probe!=1 or
                                    not a.controller_fixture or a.reply_wake=='compare'):
        p.error('Pre-animation profiling requires coarse World timings and one verified stage window')
    if a.reply_wake=='compare' and (not a.profile_stages or a.world_queue_probe!=1 or not a.controller_fixture):
        p.error('Reply wake comparison requires the coarse World probe, call stages and the route fixture')
    if a.reply_wake=='capture' and (a.world_queue_probe!=2 or a.profile or a.profile_stages or a.profile_control or a.profile_stage_window):
        p.error('Reply wake capture requires the one-queue capture without navigation timing')
    if sum((a.profile,a.profile_control,a.profile_stages,a.profile_stage_window))>1:
        p.error('Choose one profiling mode')
    if a.profile_control:
        if a.profile or a.arm!='original':p.error('Control profiling requires original arm alone')
        a.profile=True
    if a.profile_stage_window:
        a.profile_stages=True
    if a.profile_stages:
        a.profile=True
    profiling='stages'if a.profile_stages else 'control' if a.profile_control else a.profile
    navigation=a.arm!='original'
    if a.hold_completed_move and (not navigation or not a.controller):
        p.error('Completed Move hold requires crowd navigation and a controller')
    if a.profile and a.controls_mode!='1':
        p.error('Navigation measurement keys require full RTS controls')
    out=a.output.resolve();main_root=a.main_root.resolve()
    template=(a.prefix_template.resolve() if a.prefix_template is not None else
              main_root/'working/worktrees/native-player-launch-20261111/working/native-player/wineprefix')
    if a.prefix_template is not None and (a.prefix_template.is_symlink() or not template.is_relative_to(ROOT/'working')):
        p.error('Explicit template must be a stopped prefix owned by this checkout')
    if out.exists() or not out.is_relative_to(ROOT/'working') or not 60<=a.seconds<=900 or (ROOT/a.report).exists():
        p.error('Require fresh owned output/report and60..900 seconds')
    out.mkdir(parents=True)
    write_report(ROOT,a.report.as_posix().removesuffix('.json')+'-driver.bin',Path(__file__).read_bytes())
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    bs=[b for b in register['behaviors']if b['id']in('NP.crowd-destinations','HOST.crowd-navigation','NP.crowd-idle-yield','HOST.crowd-idle-yield','HOST.navigation-performance','HOST.navigation-baseline')]
    paths=set().union(*(required_sources(b)for b in bs))|{'tools/test-crowd-navigation-live.py',
        'tools/run-native-owned.py','tools/native_output_owner.py',
        'apps/qt-shell/main.cpp','apps/qt-shell/input_forwarder.cpp','apps/qt-shell/input_forwarder.hpp',
        'apps/qt-shell/rts_input_policy.hpp','tests/qt-input-test.cpp'}
    if a.ai_energy_normal or a.ai_energy_trial:
        paths.update(('runtime/crowd-navigation/ai_energy.h', 'tools/menu-game-runner.py',
                      'tools/rts_controls_launch.py'))
    selector_claims = []
    if a.enemy_task_selection:
        selector = next(b for b in register['behaviors'] if b['id'] == 'AI.live-enemy-task-selection')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.enemy-task-selection-temple')
        paths.update(required_sources(selector) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=selector['id'],
            contract_sha256=behavior_contract(selector, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
        paths.update(('runtime/rts-controls/owner_task_selection.h',
                      'runtime/rts-controls/owner_task_hook.h',
                      'runtime/rts-controls/bridge.c', 'tools/build-rts-controls.py',
                      'tools/menu-game-runner.py', 'tools/rts_controls_launch.py'))
    if a.hostile_candidate:
        candidate = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-candidate')
        scenario_id = ('ai.hostile-candidate-temple' if a.production_cadence
                       else 'ai.hostile-candidate-griffin')
        scenario = next(s for s in register['scenarios'] if s['id'] == scenario_id)
        paths.update(required_sources(candidate) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=candidate['id'],
            contract_sha256=behavior_contract(candidate, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_preparation:
        preparation = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-preparation')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-preparation-griffin')
        paths.update(required_sources(preparation) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=preparation['id'],
            contract_sha256=behavior_contract(preparation, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_grouping:
        grouping = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-grouping')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-grouping-griffin')
        paths.update(required_sources(grouping) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=grouping['id'],
            contract_sha256=behavior_contract(grouping, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_features:
        features = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-features')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-features-griffin')
        paths.update(required_sources(features) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=features['id'],
            contract_sha256=behavior_contract(features, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_winner_save:
        save = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-winner-save')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-winner-save-griffin')
        paths.update(required_sources(save) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=save['id'],
            contract_sha256=behavior_contract(save, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_task_replacement:
        replacement = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-task-replacement')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-task-replacement-griffin')
        paths.update(required_sources(replacement) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=replacement['id'],
            contract_sha256=behavior_contract(replacement, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_target_probes:
        probes = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-target-probes')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-target-probes-griffin')
        paths.update(required_sources(probes) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=probes['id'],
            contract_sha256=behavior_contract(probes, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_task_install:
        install = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-task-install')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-task-install-griffin')
        paths.update(required_sources(install) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=install['id'],
            contract_sha256=behavior_contract(install, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_initial_groups:
        initial_groups = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-initial-groups')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-initial-groups-griffin')
        paths.update(required_sources(initial_groups) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=initial_groups['id'],
            contract_sha256=behavior_contract(initial_groups, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_task_execution:
        execution = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-task-execution')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-task-execution-griffin')
        paths.update(required_sources(execution) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=execution['id'],
            contract_sha256=behavior_contract(execution, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.hostile_task_retirement:
        retirement = next(b for b in register['behaviors'] if b['id'] == 'AI.live-hostile-task-retirement')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.hostile-task-retirement-griffin')
        paths.update(required_sources(retirement) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=retirement['id'],
            contract_sha256=behavior_contract(retirement, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.creature_memory:
        memory = next(b for b in register['behaviors'] if b['id'] == 'AI.live-creature-memory')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.creature-memory-griffin')
        paths.update(required_sources(memory) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=memory['id'],
            contract_sha256=behavior_contract(memory, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.owner_scheduler:
        scheduler = next(b for b in register['behaviors'] if b['id'] == 'AI.live-owner-scheduler')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.owner-scheduler-griffin')
        paths.update(required_sources(scheduler) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=scheduler['id'],
            contract_sha256=behavior_contract(scheduler, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.task_target_refresh:
        refresh = next(b for b in register['behaviors'] if b['id'] == 'AI.live-task-target-refresh')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.task-target-refresh-griffin')
        paths.update(required_sources(refresh) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=refresh['id'],
            contract_sha256=behavior_contract(refresh, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.spell_readiness:
        readiness = next(b for b in register['behaviors'] if b['id'] == 'AI.live-spell-readiness')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.spell-readiness-griffin')
        paths.update(required_sources(readiness) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=readiness['id'],
            contract_sha256=behavior_contract(readiness, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.summon_score_host:
        score = next(b for b in register['behaviors'] if b['id'] == 'AI.host-summon-score')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.summon-score-host-campaign')
        paths.update(required_sources(score) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=score['id'],
            contract_sha256=behavior_contract(score, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.summon_readiness_inventory:
        behavior = next(b for b in register['behaviors'] if b['id'] == 'AI.host-summon-inventory-readiness')
        scenario_id = f'ai.host-summon-inventory-readiness-save-{a.summon_readiness}'
        scenario = next(s for s in register['scenarios'] if s['id'] == scenario_id)
        paths.update(required_sources(behavior) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=behavior['id'],
            contract_sha256=behavior_contract(behavior, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    elif a.summon_readiness:
        behavior = next(b for b in register['behaviors'] if b['id'] == 'AI.host-summon-readiness')
        battle = 'quick' if a.summon_quick_battle else 'griffin'
        scenario_id = f'ai.host-summon-readiness-{battle}-{a.summon_readiness}'
        scenario = next(s for s in register['scenarios'] if s['id'] == scenario_id)
        paths.update(required_sources(behavior) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=behavior['id'],
            contract_sha256=behavior_contract(behavior, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    elif a.summon_cast:
        behavior = next(b for b in register['behaviors'] if b['id'] == 'AI.host-summon-cast')
        scenario_id = 'ai.host-summon-cast-quick-' + a.summon_cast
        scenario = next(s for s in register['scenarios'] if s['id'] == scenario_id)
        paths.update(required_sources(behavior) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=behavior['id'],
            contract_sha256=behavior_contract(behavior, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    elif a.summon_lineage:
        behavior = next(b for b in register['behaviors'] if b['id'] == 'AI.summon-lineage')
        scenario_id = 'ai.summon-lineage-' + ('quick-' if a.summon_quick_battle else '') + a.summon_lineage
        scenario = next(s for s in register['scenarios'] if s['id'] == scenario_id)
        paths.update(required_sources(behavior) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=behavior['id'],
            contract_sha256=behavior_contract(behavior, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.kind13_candidate:
        candidate = next(b for b in register['behaviors'] if b['id'] == 'AI.live-kind13-candidate')
        scenario = next(s for s in register['scenarios'] if s['id'] == 'ai.kind13-candidate-campaign')
        paths.update(required_sources(candidate) | set(scenario['tests']))
        selector_claims.append(dict(
            behavior=candidate['id'],
            contract_sha256=behavior_contract(candidate, {b['id']: b for b in register['builds']}),
            scenarios={scenario['id']: scenario_contract(scenario)}))
    if a.ordinary_route_arm:
        paths.update(('tools/ordinary_route_launch.py','tools/prepare-menu-observer.py',
                      'tools/run-menu-observer.py','tools/run-qt-shell.sh','tools/build-menu-observer.py',
                      'runtime/combat-observe/ordinary_route.h','runtime/combat-observe/ordinary_snapshot_copy.h',
                      'runtime/combat-observe/ordinary_deadline.h',
                      'runtime/combat-observe/live_adapter.h',
                      'runtime/combat-observe/menu_adapter.h','runtime/crowd-navigation/adapter.h',
                      'apps/live-movement-replay/ordinary_worker.cpp',
                      'protocols/include/mnm/ordinary_route_v1.h',
                      'protocols/include/mnm/route_world_window.h',
                      'protocols/include/mnm/world_continuous_checksum.h'))
    if a.production_cadence or selection_route:
        paths.update(('tools/navigation_production.py', 'tools/navigation-scale-controller.py',
                      'tools/campaign_gameplay.py', 'tools/campaign_input_observation.py',
                      'tools/campaign_input_admission.py', 'runtime/menu/campaign_input_admission_observe.h',
                      'runtime/menu/campaign_gameplay_observe.h', 'runtime/menu/campaign_world_observe.h',
                      'runtime/menu/drawing_region_input.h', 'tools/build-menu-observer.py',
                      'runtime/scene/canvas_producers.c', 'runtime/scene/world_continuous.c',
                      'runtime/scene/world_generic_state.h', 'tools/build-scene-observer.py',
                      'tests/fixtures/navigation-performance-policy.json'))
    if a.production_cadence:
        fixture_source = a.controller_fixture.resolve()
        if a.controller_fixture.is_symlink() or not fixture_source.is_relative_to(ROOT):
            p.error('Production fixture must belong to the owned checkout')
        paths.add(fixture_source.relative_to(ROOT).as_posix())
        controller_source = a.controller.resolve()
        if not controller_source.is_relative_to(ROOT):
            p.error('Production controller must belong to the owned checkout')
        paths.add(controller_source.relative_to(ROOT).as_posix())
    if a.hold_completed_move:
        paths.update(('runtime/crowd-navigation/hold.h', 'tools/rts_controls_launch.py'))
    if a.world_queue_probe:
        paths.update(('tools/world_queue_probe.py', 'tools/build-scene-observer.py',
                      'runtime/scene/world_queue_probe.h', 'runtime/scene/canvas_producers.c',
                      'runtime/scene/observer.c', 'runtime/scene/world_continuous.c',
                      'runtime/scene/world_terrain_sprite_copy.h',
                      'runtime/scene/world_packet_palette_index.h'))
    if a.animation_setup_profile:
        paths.update(('runtime/crowd-navigation/stages.h','runtime/crowd-navigation/performance.h',
                      'runtime/rts-controls/bridge.c','tools/animation_setup_profile.py',
                      'tools/build-rts-controls.py','tools/world-queue-controller.py',
                      'tools/navigation_baseline.py','tools/navigation_performance.py',
                      'tests/fixtures/world-reply-wake-route.json'))
    if a.pre_animation_profile:
        paths.update(('runtime/crowd-navigation/stages.h','runtime/crowd-navigation/performance.h',
                      'runtime/rts-controls/bridge.c','tools/early_update_profile.py',
                      'tools/world-queue-controller.py','tools/navigation_baseline.py','runtime/crowd-navigation/ai_energy.h',
                      'tools/navigation_performance.py'))
    if a.world_queue_probe == 4:
        paths.update(('runtime/crowd-navigation/stages.h','runtime/crowd-navigation/performance.h',
                      'runtime/rts-controls/bridge.c','tools/world_span_attribution.py',
                      'tools/world-queue-controller.py','tools/navigation_baseline.py',
                      'tools/navigation_performance.py','runtime/scene/world_packet_equal.h',
                      'runtime/scene/world_palette_pack.h','runtime/scene/world_generic_state.h',
                      'runtime/canvas-writers/raster_workspace.h'))
    if a.minimap_batch_control:
        paths.update(('tools/minimap_store_profile.py', 'tools/build-minimap-writers.py',
                      'tools/build-native-draw.py', 'runtime/canvas-writers/minimap_bridge.c',
                      'runtime/canvas-writers/minimap_route.c', 'runtime/canvas-writers/minimap_route.h',
                      'runtime/native-draw/cpu_word_stores.h', 'runtime/native-draw/factory.c',
                      'reconstruction/rendering/minimap_pixels.c', 'reconstruction/rendering/minimap_pixels.h',
                      'protocols/include/mnm/cpu_word_store_v1.h'))
    if a.minimap_host:
        from minimap_host_launch import SOURCES
        paths.update((*SOURCES, 'tools/minimap_host_profile.py', 'tools/build-minimap-writers.py',
                      'runtime/canvas-writers/minimap_host.h', 'runtime/canvas-writers/minimap_composition.h',
                      'runtime/canvas-writers/minimap_bridge.c', 'runtime/canvas-writers/minimap_route.c',
                      'runtime/native-draw/cpu_word_stores.h', 'runtime/canvas-writers/minimap_entry.S',
                      'tools/prepare-menu-observer.py', 'tools/run-menu-observer.py',
                      'tools/menu-game-runner.py', 'reconstruction/rendering/minimap_pixels.c',
                      'tools/world-queue-controller.py', 'runtime/native-draw/history.h'))
        if a.minimap_host == 'compose-default':
            paths.update(('run-native.sh', 'tools/run-native-game.py'))
    if a.reply_wake:
        paths.update(('tools/world_reply_wake.py','compat/legacy/world_continuous.cpp',
                      'compat/legacy/world_continuous.hpp','apps/qt-shell/resident_world_session.cpp',
                      'runtime/scene/world_reply_wake.h','protocols/include/mnm/world_reply_wake_v1.h'))
    if a.world_ack_compare:
        paths.update(('tools/world_ack_timing.py','tools/world-queue-controller.py',
                      'tools/navigation_baseline.py','tools/navigation_performance.py',
                      'compat/legacy/world_snapshot_queue.cpp','compat/legacy/world_snapshot_queue.hpp',
                      'compat/legacy/world_rolling_handoff.cpp','compat/legacy/world_rolling_handoff.hpp',
                      'compat/legacy/canvas_producers.cpp','compat/legacy/canvas_producers.hpp',
                      'compat/legacy/world_continuous.cpp','compat/legacy/world_raster_batch.cpp',
                      'compat/legacy/world_raster_batch.hpp','runtime/scene/world_raster_batch.c',
                      'protocols/include/mnm/world_raster_descriptor_crc.h','compat/legacy/world_rolling_packet.cpp','apps/qt-shell/native_render_worker.cpp',
                      'apps/qt-shell/resident_world_session.cpp','apps/qt-shell/resident_world_session.hpp'))
    if a.pacer_deadline:
        paths.update(('tools/pacer_deadline.py','tools/menu-game-runner.py','tools/world-queue-controller.py',
                      'runtime/render/pacer_yield.h','runtime/render/pacer_deadline.h',
                      'runtime/render/bridge.c','protocols/include/mnm/pacer_deadline_v2.h'))
    if a.summon_quick_battle:
        paths.update(('apps/qt-shell/campaign_smoke_test.cpp', 'apps/qt-shell/healing_smoke_test.cpp',
                      'tools/campaign-healing-input.py', 'runtime/rts-controls/summon_lineage.h',
                      'tools/summon_lineage.py'))
    if a.kind6_journey:
        from owner_kind6_launch import SOURCES
        paths.update((*SOURCES, 'tools/kind6_journey.py', 'tools/owner_kind6_launch.py',
                      'runtime/rts-controls/owner_kind6_guest.h', 'runtime/rts-controls/owner_kind6_inputs.h',
                      'runtime/rts-controls/owner_kind6_continuation.h', 'runtime/rts-controls/owner_kind6_journey.h',
                      'protocols/include/mnm/owner_kind6_v1.h', 'protocols/include/mnm/owner_kind6_v2.h'))
    sources={n:sha(ROOT/n)for n in sorted(paths)}
    snapshot=io.BytesIO()
    with tarfile.open(fileobj=snapshot,mode='w:gz')as archive:
        for name in sorted(paths):archive.add(ROOT/name,arcname=name,recursive=False)
    source_record=a.report.as_posix().removesuffix('.json')+'-sources.bin'
    source_digest=write_report(ROOT,source_record,snapshot.getvalue())
    report=dict(schema=1,success=False,sources=sources,claims=selector_claims,source_snapshot=dict(record=source_record,sha256=source_digest),
        component_contracts={b['id']:behavior_contract(b,{v['id']:v for v in register['builds']})for b in bs},
        scope='Private live loaded campaign input/progress probe. No simulation writes by the driver. '
              'Only actual recorded scenarios count; no host-source, whole-game graphics, timing, '
              'causal blocker, original-equivalence or broad live integration claim.',
        simulation_writes=False,original_game_executed=False,yielding=a.yielding,navigation=navigation,profiling=a.profile,holding=a.hold_completed_move,
        movement_recovery_verified=False,presentation='independent',actions=[])
    if a.kind6_journey:
        report['scope'] = 'Observe a primary kind 6 proposal, original installed task and creature outcome. With kind 15 lineage enabled, require a linked summon birth and subsequent kind 6 outcome for that creature.'
    elif a.summon_readiness_inventory:
        report['scope'] = 'Kind 15 inventory-backed readiness in a private prepared save. Same-call PE32 comparison or a native item-ready reply joined to original item use, mana debit and a unique birth.'
    elif a.summon_readiness:
        report['scope'] = 'Kind 15 immediate mana readiness at original preparation and execution call sites. Compare host replies to PE32 in shadow or count applied replies through mana debit and birth.'
    elif a.summon_cast:
        report['scope'] = ('Live kind 15 installed-winner cast submission with native candidate scoring. '
                           'Fresh matching Quick Battle settings, exact native cast intent matching at the hook, '
                           'original mana debit and a unique observed birth. No whole-game or timing comparison.')
    db=sqlite3.connect(out/'control.sqlite3',timeout=10)
    db.executescript('CREATE TABLE commands(id INTEGER PRIMARY KEY,kind TEXT,payload TEXT,done INTEGER DEFAULT 0,result TEXT);'
                     'CREATE TABLE state(key TEXT PRIMARY KEY,value TEXT);')
    def state(k,v):db.execute('INSERT OR REPLACE INTO state VALUES(?,?)',(k,json.dumps(v)));db.commit()
    def log(**r):
        report['actions'].append(r)
        try:print(json.dumps(r),flush=True)
        except BrokenPipeError:pass  # SQLite/report custody outlives a caller's terminal.
    # Each arm starts from an independent stopped prefix and private save copy.
    # Do not borrow a mutable prefix or create a reusable baseline for this probe.
    os.environ['MNM_REUSE_ENVIRONMENTS']='0'
    env={k:v for k,v in os.environ.items()if not k.startswith('MNM_')}
    env['MNM_REUSE_ENVIRONMENTS']='0'
    def interrupted(signum, unused):
        raise InterruptedError('Private probe interrupted by signal '+str(signum))
    signal.signal(signal.SIGTERM,interrupted)
    desktop=None;controller=None;display=None;x=None;session=None;owned_prefix=out/('wineprefix' if a.summon_quick_battle else 'prefix')
    before_original=None
    try:
        result=subprocess.run([str(main_root/'tools/original-manifest.sh'),'verify'],capture_output=True,check=True)
        (out/'original-before.log').write_bytes(result.stdout+result.stderr)
        before_original=sha(main_root/'original/Arcane_Nocd/Chaos.exe')
        report['original_sha256']=before_original
        # Read-only shared inputs; only the explicitly owned aliases are created.
        original=ROOT/'original'
        if not original.exists():original.symlink_to(main_root/'original',target_is_directory=True)
        from check_inputs import provision
        provision(ROOT,{'game':main_root/'working/check-inputs/game-a1e8c2b7098d0fdfa7718323',
                        'assets':main_root/'working/check-inputs/assets-87b7f29fb7cefe007ecd3423'})
        manifests=ROOT/'working/manifests';manifests.mkdir(exist_ok=True)
        manifest=main_root/'working/manifests/game-nocd.tsv'
        (manifests/'game-nocd.tsv').write_bytes(manifest.read_bytes())
        report['game_manifest_sha256']=sha(manifest)
        from native_prefix_template import clone
        if not owned_prefix.exists():
            report['prefix_clone']=clone(template,owned_prefix,env)
        report['template_configurations']={}
        for index,(name,expected) in enumerate(report['prefix_clone']['source_fingerprints'].items()):
            raw=(Path(report['prefix_clone']['path'])/name).read_bytes()
            if hashlib.sha256(raw).hexdigest()!=expected:raise ValueError('Template changed before configuration custody')
            record=a.report.as_posix().removesuffix('.json')+'-template-'+str(index)+'.bin'
            report['template_configurations'][name]=dict(record=record,sha256=write_report(ROOT,record,raw))
        from directplay_dx6_launch import check_prefix
        check_prefix(owned_prefix)
        save=out/'saves';save.mkdir()
        seed=read_json(main_root/'research/runtime/slow-save-presentation-20261125/drain-live-negative01.json',root=main_root) if a.seed_save is None and not a.summon_quick_battle else None
        if a.seed_save is not None and (a.seed_save.is_symlink() or not a.seed_save.resolve().is_relative_to(ROOT/'working')):
            raise ValueError('Prepared seed must be private owned working input')
        report['seed']={}
        seed_parts = () if a.summon_quick_battle else (
            ('', 'save-baseline'), ('.mnm', 'save-baseline-mnm'), ('.mnt', 'save-baseline-mnt'))
        for suffix,key in seed_parts:
            if seed is not None:
                artifact=seed['artifacts'][key];raw=read_bytes(main_root/artifact['record'],root=main_root)
                if hashlib.sha256(raw).hexdigest()!=artifact['sha256']:raise ValueError('Save seed changed')
            else:
                source=Path(str(a.seed_save)+suffix)
                if source.is_symlink() or source.stat().st_size>16*1024*1024:raise ValueError('Unsafe prepared save companion')
                raw=source.read_bytes();record=a.report.as_posix().removesuffix('.json')+'-seed'+(suffix or '-sav')+'.bin'
                artifact=dict(record=record,sha256=write_report(ROOT,record,raw))
            target=save/('navigation.sav'+suffix)
            if not target.exists():target.write_bytes(raw)
            report['seed'][target.name]=dict(record=artifact['record'],sha256=artifact['sha256'])
        store=save/'store.json'
        if not store.exists():store.write_text(json.dumps(dict(schema=1,build=before_original,initial_files={})))
        source_binary=a.shell.resolve() if a.shell else main_root/'working/build/qt-shell/mnm-qt-shell'
        binary=out/'mnm-qt-shell';shutil.copy2(source_binary,binary)
        host_hash=sha(binary)
        host_record=a.report.as_posix().removesuffix('.json')+'-host.bin'
        if write_report(ROOT,host_record,binary.read_bytes())!=host_hash:raise ValueError('Host binary copy changed')
        report['host_binary']=dict(path=str(source_binary),launched_path=str(binary),sha256=host_hash,record=host_record,source_build_equivalence_claim=False)
        activation=probe_environment(ROOT,main_root,save,a.yielding,navigation,profiling,a.hold_completed_move,a.controls_mode)
        if a.ordinary_route_arm:
            activation['MNM_COMBAT_APPROACH_PUBLIC_DEFAULT']='1'
            activation['MNM_ORDINARY_ROUTE_PUBLIC_DEFAULT']='1'
            if a.ordinary_route_arm=='original':
                activation['MNM_ORDINARY_ROUTE']='0'
        if a.world_queue_probe:
            activation['MNM_WORLD_QUEUE_PROBE']=str(a.world_queue_probe)
        if a.pre_animation_profile:activation['MNM_NAV_EARLY_PROFILE']='1'
        if a.animation_setup_profile:activation['MNM_NAV_SETUP_PROFILE']='1'
        if a.planner_evaluator_profile:activation['MNM_NAV_EVALUATOR_PROFILE']='1'
        if a.minimap_batch_control:activation['MNM_MINIMAP_BATCH_STORES']='compare'
        if a.minimap_host and a.minimap_host != 'compose-default':
            activation['MNM_MINIMAP_HOST']=a.minimap_host
        if a.ai_energy_trial:activation['MNM_AI_ENERGY_TRIAL']='1'
        if a.world_ack_compare:
            activation['MNM_WORLD_ACK_COMPARE']={
                'ingestion': '1', 'source-index': '2', 'descriptor-crc': '3',
            }[a.world_ack_compare]
        activation['MNM_ENEMY_TASK_SELECTION'] = str(int(a.enemy_task_selection))
        if a.enemy_task_selection:
            activation['MNM_ENEMY_TASK_SELECTION_OBSERVE'] = '1'
        activation['MNM_HOSTILE_CANDIDATE'] = str(int(a.hostile_candidate))
        if a.hostile_candidate:
            activation['MNM_HOSTILE_CANDIDATE_OBSERVE'] = '1'
        activation['MNM_HOSTILE_PREPARATION'] = str(int(a.hostile_preparation))
        if a.hostile_preparation:
            activation['MNM_HOSTILE_PREPARATION_OBSERVE'] = '1'
        activation['MNM_HOSTILE_GROUPING'] = str(int(a.hostile_grouping))
        if a.hostile_grouping:
            activation['MNM_HOSTILE_GROUPING_OBSERVE'] = '1'
        activation['MNM_HOSTILE_FEATURES'] = str(int(a.hostile_features))
        if a.hostile_features:
            activation['MNM_HOSTILE_FEATURES_OBSERVE'] = '1'
        activation['MNM_HOSTILE_WINNER_SAVE'] = str(int(a.hostile_winner_save))
        if a.hostile_winner_save:
            activation['MNM_HOSTILE_WINNER_SAVE_OBSERVE'] = '1'
        activation['MNM_HOSTILE_TASK_REPLACEMENT'] = str(int(a.hostile_task_replacement))
        if a.hostile_task_replacement:
            activation['MNM_HOSTILE_TASK_REPLACEMENT_OBSERVE'] = '1'
        activation['MNM_HOSTILE_TARGET_PROBES'] = str(int(a.hostile_target_probes))
        if a.hostile_target_probes:
            activation['MNM_HOSTILE_TARGET_PROBES_OBSERVE'] = '1'
        activation['MNM_HOSTILE_TASK_INSTALL'] = str(int(a.hostile_task_install))
        if a.hostile_task_install:
            activation['MNM_HOSTILE_TASK_INSTALL_OBSERVE'] = '1'
        activation['MNM_HOSTILE_INITIAL_GROUPS'] = str(int(a.hostile_initial_groups))
        if a.hostile_initial_groups:
            activation['MNM_HOSTILE_INITIAL_GROUPS_OBSERVE'] = '1'
        activation['MNM_HOSTILE_TASK_EXECUTION'] = str(int(a.hostile_task_execution))
        if a.hostile_task_execution:
            activation['MNM_HOSTILE_TASK_EXECUTION_OBSERVE'] = '1'
        activation['MNM_HOSTILE_TASK_RETIREMENT'] = str(int(a.hostile_task_retirement))
        if a.hostile_task_retirement:
            activation['MNM_HOSTILE_TASK_RETIREMENT_OBSERVE'] = '1'
        activation['MNM_CREATURE_MEMORY'] = str(int(a.creature_memory))
        if a.creature_memory:
            activation['MNM_CREATURE_MEMORY_OBSERVE'] = '1'
        activation['MNM_OWNER_SCHEDULER'] = str(int(a.owner_scheduler))
        if a.owner_scheduler:
            activation['MNM_OWNER_SCHEDULER_OBSERVE'] = '1'
        activation['MNM_TASK_TARGET_REFRESH'] = str(int(a.task_target_refresh))
        if a.task_target_refresh:
            activation['MNM_TASK_TARGET_REFRESH_OBSERVE'] = '1'
        activation['MNM_SPELL_READINESS'] = str(int(a.spell_readiness))
        if a.spell_readiness:
            activation['MNM_SPELL_READINESS_OBSERVE'] = '1'
        if a.kind6_journey:
            activation.update(MNM_OWNER_KIND6_JOURNEY='1',
                              MNM_OWNER_KIND6_NATIVE='1' if a.kind6_journey == 'host' else a.kind6_journey)
        if a.summon_lineage:
            activation['MNM_SUMMON_LINEAGE'] = '1'
        if a.summon_readiness:
            activation['MNM_SUMMON_READINESS_HOST'] = '1' if a.summon_readiness == 'host' else 'shadow'
        if a.summon_readiness_inventory:
            activation['MNM_SUMMON_READINESS_INVENTORY'] = '1'
        if a.summon_cast:
            activation['MNM_SUMMON_CAST_HOST'] = str(int(a.summon_cast == 'host'))
        if a.summon_quick_battle:
            activation.update(MNM_CAMPAIGN_SMOKE_TEST='1', MNM_NATIVE_HEALING='1',
                              MNM_NATIVE_CROWDED='1', MNM_CAMPAIGN_STRESS_SECONDS='180',
                              MNM_CAMPAIGN_TIMEOUT_MS=str((a.seconds - 5) * 1000))
        if a.summon_score_host or a.summon_lineage == 'host':
            activation.update(MNM_SUMMON_CANDIDATE='1', MNM_SUMMON_CANDIDATE_OBSERVE='1',
                              MNM_SUMMON_SCORE_HOST='1')
        activation['MNM_KIND13_CANDIDATE'] = str(int(a.kind13_candidate))
        if a.kind13_candidate:
            activation['MNM_KIND13_CANDIDATE_OBSERVE'] = '1'
        if a.ai_energy_normal:activation['MNM_CAMPAIGN_AI_OBSERVE']='1'
        if a.production_cadence or selection_route:
            activation['MNM_CAMPAIGN_INPUT_ADMISSION'] = '1'
            activation['MNM_CROWD_TRACE_INPUT'] = '0'
        if terrain_control:
            alternate = a.world_validation_cache_control or a.world_palette_index_control
            activation[terrain_controls[terrain_control][0]]='2' if alternate else '1'
        if a.pacer_deadline:
            policy = {'sleep-load': '1', 'short-compare': 'short-compare', 'short-reverse': 'short-compare'}
            activation.update(MNM_CAMPAIGN_PACER_DEADLINE=policy.get(a.pacer_deadline, 'compare'),
                              MNM_CAMPAIGN_PRECISE_CLOCK='1',MNM_WORLD_REPLY_WAKE='1')
        if a.reply_wake:
            activation['MNM_WORLD_REPLY_WAKE']='0' if a.reply_wake=='poll' else '1'
        if a.world_queue_probe==2:
            activation.update(MNM_RESIDENT_STAGE_PROFILE='1',
                              MNM_RESIDENT_PROFILE_CAPTURE=str(out/'world-source.bin'),
                              MNM_RESIDENT_CAPTURE_SOURCE_CHUNKS='1',
                              MNM_RESIDENT_CAPTURE_PREFIX='1',
                              MNM_RESIDENT_CAPTURE_MAX_WORLDS='2')
        report['requested_activation']=activation
        launch=out/'launch.py'
        legacy_display=f':{private_display_number(out)}'
        public_minimap_default = a.minimap_host == 'compose-default'
        launch.write_text('''from pathlib import Path
import importlib.util,json,os,sqlite3,subprocess,sys
out=Path(__file__).resolve().parent
root=Path('''+repr(str(ROOT))+''')
with sqlite3.connect(out/'desktop.sqlite3')as db:
 db.execute('CREATE TABLE desktop(key TEXT PRIMARY KEY,value TEXT)')
 for k in('DISPLAY','XAUTHORITY','XDG_RUNTIME_DIR','DBUS_SESSION_BUS_ADDRESS'):
  if k in os.environ:db.execute('INSERT INTO desktop VALUES(?,?)',(k,os.environ[k]))
os.environ.update('''+repr(activation)+''')
sys.path.insert(0,str(root/'tools'))
# Start the lazy public Xwayland server before choosing the legacy Xvfb display.
subprocess.run(['xwininfo','-root'],check=True,timeout=20,stdout=subprocess.DEVNULL)
spec=importlib.util.spec_from_file_location('owned',root/'tools/run-native-owned.py');owned=importlib.util.module_from_spec(spec);spec.loader.exec_module(owned)
original_popen=subprocess.Popen
def popen(command,*args,**kwargs):
 if str(command[0])==str(root/'tools/run-qt-shell.sh'):command=['''+repr(str(binary))+''',*command[1:]]
 if list(command[:2])==['Xvfb','-displayfd']:
  command=[command[0],'''+repr(legacy_display)+''',*command[1:]]
 return original_popen(command,*args,**kwargs)
subprocess.Popen=popen
sys.argv=['owned','--native-only','--prefix','''+repr(str(owned_prefix))+''','--output',str(out/'owner'),'--','--independent-world','--skip-movies','--no-native-music']
if '''+repr(a.summon_quick_battle)+''':
 sys.argv += ['--live-menu-test', str(out/'quick-battle-flow.json')]
os.chdir(root)
if '''+repr(public_minimap_default)+''':
 # Exercise the public launcher with its real default selection. Keep the
 # replay's isolated display and prebuilt renderer when it delegates.
 os.environ.pop('MNM_MINIMAP_HOST',None)
 original_run=subprocess.run
 def run(command,*args,**kwargs):
  if list(command[:3])!=[sys.executable,'-B',str(root/'tools/run-native-owned.py')]:
   return original_run(command,*args,**kwargs)
  os.environ.update(kwargs['env'])
  sys.argv=command[2:]
  return subprocess.CompletedProcess(command,owned.main())
 subprocess.run=run
 player_path=root/'tools/run-native-game.py'
 spec=importlib.util.spec_from_file_location('player',player_path)
 player=importlib.util.module_from_spec(spec)
 spec.loader.exec_module(player)
 raise SystemExit(player.main(['--prefix', '''+repr(str(owned_prefix))+''','--output-owner',str(out/'owner'),
                              '--','--skip-movies','--no-native-music']))
raise SystemExit(owned.main())
''')
        runtime=Path(tempfile.mkdtemp(prefix='mnm-nav-',dir='/tmp'));state('desktop_runtime',str(runtime))
        script=out/'launch.sh';script.write_text('#!/usr/bin/env bash\nexec '+sys.executable+' -B '+str(launch)+'\n');script.chmod(0o700)
        denv=dict(env,XDG_RUNTIME_DIR=str(runtime),XDG_CONFIG_HOME=str(out/'desktop-config'),QT_QPA_PLATFORM='offscreen')
        for k in('DISPLAY','WAYLAND_DISPLAY','XAUTHORITY','DBUS_SESSION_BUS_ADDRESS'):denv.pop(k,None)
        with (out/'desktop.log').open('xb')as f:
            desktop=subprocess.Popen(['dbus-run-session','--','kwin_wayland','--virtual','--width','1280','--height','960',
                '--xwayland','--socket','mnm-navigation','--no-lockscreen','--no-global-shortcuts','--no-kactivities',
                '--exit-with-session',str(script)],env=denv,stdin=subprocess.DEVNULL,stdout=f,stderr=subprocess.STDOUT,start_new_session=True)
        state('desktop_pid',desktop.pid);state('output',str(out));log(phase='desktop-start',pid=desktop.pid)
        if a.controller:
            controller_path=a.controller.resolve()
            if not controller_path.is_relative_to(ROOT):raise ValueError('Controller must belong to the owned checkout')
            shutil.copy2(controller_path,out/'controller.py')
            controller_command=[sys.executable,'-B',str(controller_path),'--output',str(out),'--seconds',str(a.measure_seconds)]
            if a.controller_fixture is not None:
                fixture_path=a.controller_fixture.resolve()
                if a.controller_fixture.is_symlink()or not fixture_path.is_relative_to(ROOT)or fixture_path.stat().st_size>65536:raise ValueError('Fixture must be a small owned authored contract')
                shutil.copy2(fixture_path,out/'controller-fixture.json');controller_command+=['--fixture',str(out/'controller-fixture.json')]
            if a.production_cadence:controller_command.append('--production-cadence')
            elif a.summon_lineage:
                controller_command.append('--summon-observation')
                if a.summon_quick_battle:
                    controller_command.append('--summon-quick-battle')
            elif hostile_observation:
                controller_command.append('--hostile-observation')
                if a.kind13_candidate:
                    controller_command.append('--kind13-observation')
            if a.route_legs:controller_command+=['--route-legs',str(a.route_legs)]
            if (a.world_queue_probe or a.pacer_deadline) and a.profile_stages:controller_command+=['--call-stages']
            if a.minimap_host:controller_command+=['--minimap-terrain',a.minimap_host]
            if a.world_state_load:controller_command+=['--world-state-load']
            if pacer_load:controller_command+=['--pacer-load']
            elif a.pacer_deadline:controller_command+=['--pacer-deadline-abba',a.pacer_deadline.removeprefix('short-')]
            if a.reply_wake=='compare':controller_command+=['--reply-wake-abba']
            if a.world_queue_probe==2 and not a.profile:controller_command+=['--capture-only']
            controller=subprocess.Popen(controller_command,stdin=subprocess.DEVNULL,stdout=(out/'controller.log').open('xb'),stderr=subprocess.STDOUT)
        start=time.monotonic();last_session=None
        x=c.CDLL('libX11.so.6');xt=c.CDLL('libXtst.so.6')
        x.XOpenDisplay.argtypes=[c.c_char_p];x.XOpenDisplay.restype=c.c_void_p
        x.XFlush.argtypes=x.XCloseDisplay.argtypes=[c.c_void_p]
        x.XKeysymToKeycode.argtypes=[c.c_void_p,c.c_ulong];x.XKeysymToKeycode.restype=c.c_uint
        x.XSetInputFocus.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_ulong]
        x.XDefaultRootWindow.argtypes=[c.c_void_p];x.XDefaultRootWindow.restype=c.c_ulong
        x.XSendEvent.argtypes=[c.c_void_p,c.c_ulong,c.c_int,c.c_long,c.c_void_p]
        x.XTranslateCoordinates.argtypes=[c.c_void_p,c.c_ulong,c.c_ulong,c.c_int,c.c_int,c.POINTER(c.c_int),c.POINTER(c.c_int),c.POINTER(c.c_ulong)]
        xt.XTestFakeMotionEvent.argtypes=[c.c_void_p,c.c_int,c.c_int,c.c_int,c.c_ulong]
        class Event(c.Structure):
            _fields_=[('type',c.c_int),('serial',c.c_ulong),('send_event',c.c_int),('display',c.c_void_p),
                ('window',c.c_ulong),('root',c.c_ulong),('subwindow',c.c_ulong),('time',c.c_ulong),
                ('x',c.c_int),('y',c.c_int),('x_root',c.c_int),('y_root',c.c_int),('state',c.c_uint),('code',c.c_uint),('same_screen',c.c_int)]
        private={};window=None;stop_requested=False;window_errors=0
        while time.monotonic()-start<a.seconds:
            if controller and controller.poll()is not None:
                report['error']='Controller exited before finish acknowledgement: '+str(controller.returncode);break
            if desktop.poll()is not None:break
            dpath=out/'desktop.sqlite3'
            if not private and dpath.exists():
                try:
                    with sqlite3.connect(dpath)as d:private=dict(d.execute('SELECT key,value FROM desktop'))
                except sqlite3.Error:pass
                if private:
                    if private.get('DISPLAY')in(None,os.environ.get('DISPLAY')):raise ValueError('Require independent private display')
                    display=x.XOpenDisplay(private['DISPLAY'].encode())
                    if not display:raise ValueError('Private X11 display unavailable')
                    state('private_display',private['DISPLAY'])
            sessions=sorted((out/'owner/sessions').glob('*.json'))
            if sessions:
                entry=json.loads(sessions[-1].read_text());session=Path(entry['session'])
                if session!=last_session:state('session',str(session));log(phase='session',session=str(session));last_session=session
                metadata=session/'manifest.json'
                if metadata.exists() and 'staged_activation' not in report:
                    staged=json.loads(metadata.read_text())
                    report['staged_activation']={key:staged.get(key) for key in ('rts_controls','rts_controls_mode','crowd_navigation','crowd_yield','crowd_hold_move','navigation_performance','navigation_performance_control','navigation_performance_stages')}
                    if staged.get('rts_controls_mode')!=a.controls_mode or staged.get('crowd_navigation') is not navigation or staged.get('crowd_yield') is not a.yielding or staged.get('crowd_hold_move',False) is not a.hold_completed_move or staged.get('navigation_performance',False) is not a.profile or staged.get('navigation_performance_control',False) is not a.profile_control or staged.get('navigation_performance_stages',False) is not a.profile_stages:
                        raise ValueError('Staged navigation activation differs from the requested arm')
                    state('activation',report['staged_activation'])
                ch=session/'channel.bin'
                if ch.exists():state('menu',list(struct.unpack_from('<9I',ch.read_bytes(),128)))
                if a.production_cadence and (session/'original-process-exit.txt').is_file():
                    exit_code = int((session/'original-process-exit.txt').read_text())
                    if exit_code:
                        raise ValueError(f'Original game exited before completing the route ({exit_code})')
                gp=session/'gameplay-events.bin'
                if not a.production_cadence and gp.exists() and gp.stat().st_size>=16:
                    from campaign_gameplay import read_rows,creatures
                    observed=read_rows(gp)
                    state('actors',list(creatures(observed).values()))
                    report['original_game_executed'] |= bool(observed)
            if display:
                if window is None:
                    window,failure=query_workshop_window(dict(env,**private))
                    if failure:
                        window_errors+=1;log(phase='window-enumeration-retry',attempt=window_errors,**failure)
                        if window_errors>=10:raise ValueError('Private window enumeration failed ten consecutive times')
                    else:window_errors=0
                    if window:state('window',window)
                if window:
                    for ident,kind,body in db.execute('SELECT id,kind,payload FROM commands WHERE done=0 ORDER BY id').fetchall():
                        value=json.loads(body);x.XSetInputFocus(display,window,2,0);x.XFlush(display)
                        hover = None
                        if kind in('key','key_down','key_up','click','point','ground-move'):
                            keyboard=kind.startswith('key')
                            if kind == 'ground-move':
                                if not (a.production_cadence or selection_route) or session is None:
                                    raise ValueError('Ground Move requires the active input admission probe')
                                from navigation_production import await_ground, picker_prefix
                                picker = session/'input-admission.bin'
                                seen = picker_prefix(picker)
                                after = seen[-1]['sequence'] if seen else 0
                            if kind in('click','point','ground-move'):
                                rx=c.c_int();ry=c.c_int();child=c.c_ulong()
                                x.XTranslateCoordinates(display,window,x.XDefaultRootWindow(display),int(value['x']),int(value['y']),c.byref(rx),c.byref(ry),c.byref(child))
                                motion=Event(type=6,display=display,window=window,root=x.XDefaultRootWindow(display),x=int(value['x']),y=int(value['y']),x_root=rx.value,y_root=ry.value,state=int(value.get('modifiers',0)),same_screen=1)
                                settle=value.get('settle_ms',800)
                                if type(settle)is not int or not 50<=settle<=800:raise ValueError('Private motion settle must be50..800ms')
                                x.XSendEvent(display,window,1,64,c.byref(motion));x.XFlush(display)
                                if kind == 'ground-move':
                                    hover = await_ground(picker, after, value['ground'],
                                                         settled=a.controls_mode == 'selection')
                                else:
                                    time.sleep(settle/1000)
                            code = (x.XKeysymToKeycode(display, int(value['keysym'])) if keyboard
                                    else 3 if kind == 'ground-move' else int(value.get('button', 1)))
                            edges=() if kind=='point' else (1,) if kind=='key_down' else (0,) if kind=='key_up' else (1,0)
                            for down in edges:
                                event=Event(type=(2 if down else 3)if keyboard else(4 if down else 5),display=display,window=window,
                                    root=x.XDefaultRootWindow(display),x=int(value.get('x',0)),y=int(value.get('y',0)),
                                    x_root=rx.value if kind in ('click','ground-move') else 0,y_root=ry.value if kind in ('click','ground-move') else 0,
                                    state=int(value.get('modifiers',0))|(0 if down or keyboard else (256<<(code-1))),code=code,same_screen=1)
                                x.XSendEvent(display,window,1,(1 if down else 2)if keyboard else(4 if down else 8),c.byref(event));x.XFlush(display);time.sleep(.12)
                        elif kind=='motion':
                            xt.XTestFakeMotionEvent(display,-1,int(value['x']),int(value['y']),0);x.XFlush(display)
                        elif kind=='wait':
                            time.sleep(min(5,max(0,float(value.get('seconds',1)))))
                        elif kind=='capture':
                            time.sleep(1)
                            target=out/('capture-'+str(ident)+'.png')
                            subprocess.run(['import','-window',hex(window),str(target)],env=dict(env,**private),check=True,timeout=10)
                        elif kind=='finish':
                            state('finish_requested',True);stop_requested=True
                        else:raise ValueError('Unknown private input')
                        receipt=dict(sent=True,host_monotonic_ns=time.monotonic_ns())
                        if hover is not None:
                            receipt['ground_hover'] = hover
                        if not a.production_cadence and session and (session/'gameplay-events.bin').exists():
                            from campaign_gameplay import read_rows
                            current=read_rows(session/'gameplay-events.bin')
                            receipt['gameplay_sequence']=current[-1][0] if current else 0
                            receipt['game_clock_ms']=current[-1][3] if current else None
                        db.execute('UPDATE commands SET done=1,result=? WHERE id=?',(json.dumps(receipt),ident));db.commit();log(phase='input',id=ident,kind=kind,value=value,receipt=receipt)
            if stop_requested:break
            time.sleep(.15)
        if session is None:report['error']='Private desktop exited before a game session was admitted'
        report['desktop_exit']=desktop.poll();report['session']=str(session)if session else None
    except (OSError,ValueError,subprocess.SubprocessError)as e:
        report['error']=str(e);log(phase='error',error=str(e))
    finally:
        signal.signal(signal.SIGTERM,signal.SIG_IGN)
        if session is not None:
            try:
                report['normal_close_request']=request_game_close(out)
                deadline=time.monotonic()+5
                while time.monotonic()<deadline:
                    expected=[]
                    if navigation:expected.append(('crowd-navigation.bin',16,b'MNMEND02'))
                    if a.hold_completed_move:expected.append(('crowd-hold.bin',16,b'MNMEND01'))
                    if a.yielding:expected.append(('crowd-yield.bin',16,b'MNMEND01'))
                    if a.profile:expected.append(('navigation-performance.bin',32,b'MNMNPEND'))
                    if a.enemy_task_selection:
                        expected.append(('enemy-task-selection.bin',28,b'MNMATS01'))
                    if a.hostile_candidate:
                        expected.append(('hostile-candidate.bin',52,b'MNMATC04'))
                    if a.hostile_preparation:
                        expected.append(('hostile-preparation.bin',20,b'MNMATP01'))
                    if a.hostile_grouping:
                        expected.append(('hostile-grouping.bin',20,b'MNMATG01'))
                    if a.hostile_features:
                        expected.append(('hostile-features.bin',24,b'MNMATF02'))
                    if a.hostile_winner_save:
                        expected.append(('hostile-winner-save.bin',24,b'MNMATW01'))
                    if a.hostile_task_replacement:
                        expected.append(('hostile-task-replacement.bin',32,b'MNMATR01'))
                    if a.hostile_target_probes:
                        expected.append(('hostile-target-probes.bin',32,b'MNMATQ01'))
                    if a.hostile_task_install:
                        expected.append(('hostile-task-install.bin',24,b'MNMATI01'))
                    if a.hostile_initial_groups:
                        expected.append(('hostile-initial-groups.bin',24,b'MNMATB01'))
                    if a.hostile_task_execution:
                        expected.append(('hostile-task-execution.bin', 40, b'MNMATE01'))
                    if a.hostile_task_retirement:
                        expected.append(('hostile-task-retirement.bin', 32, b'MNMATD01'))
                    if a.creature_memory:
                        expected.append(('creature-memory.bin', 44, b'MNMATM01'))
                    if a.owner_scheduler:
                        expected.append(('owner-scheduler.bin', 40, b'MNMATS01'))
                    if a.task_target_refresh:
                        expected.append(('task-target-refresh.bin', 44, b'MNMATR01'))
                    if a.spell_readiness:
                        expected.append(('spell-readiness.bin', 40, b'MNMASR01'))
                    if a.kind13_candidate:
                        expected.append(('kind13-candidate.bin', 36, b'MNMA1301'))
                    if a.ai_energy_normal:expected.append(('campaign-ai-result.bin',24,b'MNMAIE01'))
                    if a.world_queue_probe:expected.append(('resident-world/world-queue-probe.bin',16,b'MNMNQEND'))
                    if expected and all((session/name).is_file() and (session/name).stat().st_size>=offset and (session/name).read_bytes()[-offset:][:8]==magic for name,offset,magic in expected):break
                    if not report['normal_close_request']['requested']:break
                    time.sleep(.1)
            except (OSError,ValueError,subprocess.SubprocessError) as e:report['normal_close_error']=str(e)
        if controller:
            try:controller.wait(timeout=3)
            except subprocess.TimeoutExpired:
                controller.terminate()
                try:controller.wait(timeout=5)
                except subprocess.TimeoutExpired:controller.kill();controller.wait(timeout=5)
            report['controller_exit']=controller.returncode
        if display:x.XCloseDisplay(display)
        if desktop and desktop.poll()is None:
            os.killpg(desktop.pid,signal.SIGTERM)
            try:desktop.wait(timeout=15)
            except subprocess.TimeoutExpired:os.killpg(desktop.pid,signal.SIGKILL);desktop.wait(timeout=10)
        report['owned_shutdown']=stop_private_consumers(owned_prefix,out)
        if owned_prefix.exists():
            subprocess.run(['wineserver','-k'],env=dict(env,WINEPREFIX=str(owned_prefix)),timeout=10,check=False)
            subprocess.run(['wineserver','-w'],env=dict(env,WINEPREFIX=str(owned_prefix)),timeout=10,check=False)
        try:
            r=subprocess.run([str(main_root/'tools/original-manifest.sh'),'verify'],capture_output=True,check=True)
            (out/'original-after.log').write_bytes(r.stdout+r.stderr);report['original_unchanged']=before_original==sha(main_root/'original/Arcane_Nocd/Chaos.exe')
        except subprocess.SubprocessError as e:report['manifest_error']=str(e)
        report['sources_stable']=all(sha(ROOT/n)==h for n,h in sources.items())
        report['session']=str(session)if session else None;report['artifacts']={}
        if session and(session/'crowd-admission.bin').exists():
            from crowd_admission_trace import inspect as admission_inspect
            try:report['admission_summary']=admission_inspect((session/'crowd-admission.bin').read_bytes())
            except ValueError as e:report['admission_error']=str(e);report['admission_partial']=admission_inspect((session/'crowd-admission.bin').read_bytes(),complete=False)
        if session and(session/'crowd-navigation.bin').exists():
            try:
                from crowd_navigation_trace import inspect
                trace=inspect((session/'crowd-navigation.bin').read_bytes());report['crowd_summary']={k:v for k,v in trace.items()if k!='rows'}
                report['observation_success']=bool(trace['plan_results']and trace['observations'])and report.get('original_unchanged',False)and report['sources_stable']
                report['success']=report['observation_success'] and not report.get('error')
            except ValueError as e:report['trace_error']=str(e)
        if session and(session/'crowd-yield.bin').exists():
            try:
                from crowd_yield_trace import inspect as inspect_yield
                report['yield_summary']=inspect_yield((session/'crowd-yield.bin').read_bytes())
            except ValueError as e:report['yield_trace_error']=str(e)
        if a.ai_energy_normal and session:
            try:
                raw=(session/'campaign-ai-result.bin').read_bytes()
                if len(raw)!=24 or raw[:8]!=b'MNMAIE01':
                    raise ValueError('Truncated default campaign AI result')
                compared,applied,refused,disputed=struct.unpack_from('<4I',raw,8)
                report['ai_energy_normal']=dict(compared_rows=compared,applied_rows=applied,
                                               refused_rows=refused,disputed_rows=disputed)
                report['success']=(compared==1000 and applied>=1000 and not disputed
                    and report['original_unchanged'] and report['sources_stable']
                    and report.get('controller_exit')==0 and not report.get('error'))
                report['original_game_executed'] |= bool(applied)
            except (OSError,ValueError) as e:
                report['performance_error']=str(e)
                report['success']=False
        if a.enemy_task_selection:
            try:
                raw = (session / 'enemy-task-selection.bin').read_bytes() if session else b''
                if len(raw) != 28 or raw[:8] != b'MNMATS01':
                    raise ValueError('Missing or truncated enemy task selection result')
                applied, forwarded, candidates, saves, sweeps = struct.unpack_from('<5I', raw, 8)
                report['enemy_task_selection'] = dict(applied=applied, forwarded=forwarded,
                                                      candidates=candidates, saves=saves,
                                                      completed_sweeps=sweeps)
                if not (applied and candidates and saves and sweeps):
                    raise ValueError('The live route did not witness a native winner and completed sweep')
            except (OSError, ValueError) as e:
                report['enemy_task_selection_error'] = str(e)
        if a.hostile_preparation:
            try:
                raw = (session / 'hostile-preparation.bin').read_bytes() if session else b''
                if len(raw) != 20 or raw[:8] != b'MNMATP01':
                    raise ValueError('Missing or truncated hostile preparation result')
                prepared, rejected, forwarded = struct.unpack_from('<3I', raw, 8)
                report['hostile_preparation'] = dict(prepared=prepared, rejected=rejected,
                                                     forwarded=forwarded)
                if not prepared:
                    raise ValueError('The battle did not witness a successful native preparation')
            except (OSError, ValueError) as e:
                report['hostile_preparation_error'] = str(e)
        if a.hostile_candidate:
            try:
                raw = (session / 'hostile-candidate.bin').read_bytes() if session else b''
                if len(raw) != 52 or raw[:8] != b'MNMATC04':
                    raise ValueError('Missing or truncated hostile candidate result')
                applied, forwarded, *refusals = struct.unpack_from('<11I', raw, 8)
                if sum(refusals) != forwarded:
                    raise ValueError('Hostile candidate refusal counters disagree')
                report['hostile_candidate'] = dict(applied=applied, forwarded=forwarded,
                    refused=dict(zip(('mode', 'vector', 'float', 'source', 'pool', 'actor',
                                      'target', 'region', 'owner'), refusals)))
                if not applied:
                    raise ValueError('The live route did not witness a native hostile candidate')
            except (OSError, ValueError) as e:
                report['hostile_candidate_error'] = str(e)
        if a.hostile_grouping:
            try:
                raw = (session / 'hostile-grouping.bin').read_bytes() if session else b''
                if len(raw) != 20 or raw[:8] != b'MNMATG01':
                    raise ValueError('Missing or truncated hostile grouping result')
                applied, forwarded, merges = struct.unpack_from('<3I', raw, 8)
                report['hostile_grouping'] = dict(applied=applied, forwarded=forwarded, merges=merges)
                if not applied:
                    raise ValueError('The battle did not witness native cache-miss grouping')
            except (OSError, ValueError) as e:
                report['hostile_grouping_error'] = str(e)
        if a.hostile_features:
            try:
                raw = (session / 'hostile-features.bin').read_bytes() if session else b''
                if len(raw) != 24 or raw[:8] != b'MNMATF02':
                    raise ValueError('Missing or truncated hostile feature result')
                applied, *refusals = struct.unpack_from('<4I', raw, 8)
                report['hostile_features'] = dict(applied=applied, forwarded=sum(refusals),
                                                  refused=dict(zip(('map', 'source', 'target'), refusals)))
                if not applied:
                    raise ValueError('The battle did not witness native hostile feature generation')
            except (OSError, ValueError) as e:
                report['hostile_features_error'] = str(e)
        if a.hostile_winner_save:
            try:
                raw = (session / 'hostile-winner-save.bin').read_bytes() if session else b''
                if len(raw) != 24 or raw[:8] != b'MNMATW01':
                    raise ValueError('Missing or truncated hostile winner-save result')
                allocated, reused, forwarded, failures = struct.unpack_from('<4I', raw, 8)
                report['hostile_winner_save'] = dict(allocated=allocated, reused=reused,
                                                    forwarded=forwarded, allocation_failures=failures)
                if not (allocated or reused) or failures:
                    raise ValueError('The battle did not witness a successful native winner save')
            except (OSError, ValueError) as e:
                report['hostile_winner_save_error'] = str(e)
        if a.hostile_task_replacement:
            try:
                raw = (session / 'hostile-task-replacement.bin').read_bytes() if session else b''
                if len(raw) != 32 or raw[:8] != b'MNMATR01':
                    raise ValueError('Missing or truncated hostile task replacement result')
                counts = struct.unpack_from('<6I', raw, 8)
                fields = ('completed', 'improved', 'expired', 'retained', 'forwarded', 'no_previous')
                report['hostile_task_replacement'] = dict(zip(fields, counts))
                if not any(counts[:4]):
                    raise ValueError('The battle did not witness a native active-task decision')
            except (OSError, ValueError) as e:
                report['hostile_task_replacement_error'] = str(e)
        if a.hostile_target_probes:
            try:
                raw = (session / 'hostile-target-probes.bin').read_bytes() if session else b''
                if len(raw) != 32 or raw[:8] != b'MNMATQ01':
                    raise ValueError('Missing or truncated hostile target probe result')
                fields = ('targets', 'grants', 'yields', 'candidates', 'misses', 'forwarded')
                counts = dict(zip(fields, struct.unpack_from('<6I', raw, 8)))
                report['hostile_target_probes'] = counts
                if not all(counts[key] for key in ('targets', 'grants', 'candidates')):
                    raise ValueError('The battle did not witness native target and probe production')
            except (OSError, ValueError) as e:
                report['hostile_target_probes_error'] = str(e)
        if a.hostile_task_install:
            try:
                raw = (session / 'hostile-task-install.bin').read_bytes() if session else b''
                if len(raw) != 24 or raw[:8] != b'MNMATI01':
                    raise ValueError('Missing or truncated hostile task installation result')
                fields = ('kind6', 'fallback_kind0', 'forwarded', 'empty_factory')
                counts = dict(zip(fields, struct.unpack_from('<4I', raw, 8)))
                report['hostile_task_install'] = counts
                if not counts['kind6'] or counts['empty_factory']:
                    raise ValueError('The battle did not witness successful native kind 6 installation')
            except (OSError, ValueError) as e:
                report['hostile_task_install_error'] = str(e)
        if a.hostile_initial_groups:
            try:
                raw = (session / 'hostile-initial-groups.bin').read_bytes() if session else b''
                if len(raw) != 24 or raw[:8] != b'MNMATB01':
                    raise ValueError('Missing or truncated initial hostile group result')
                fields = ('builds', 'wrappers', 'filtered', 'forwarded')
                counts = dict(zip(fields, struct.unpack_from('<4I', raw, 8)))
                report['hostile_initial_groups'] = counts
                if not counts['builds'] or not counts['wrappers']:
                    raise ValueError('The battle did not witness native initial hostile group creation')
            except (OSError, ValueError) as e:
                report['hostile_initial_groups_error'] = str(e)
        if a.hostile_task_execution:
            try:
                raw = (session / 'hostile-task-execution.bin').read_bytes() if session else b''
                if len(raw) != 40 or raw[:8] != b'MNMATE01':
                    raise ValueError('Missing or truncated hostile task execution result')
                fields = ('applied', 'grouped', 'attacks', 'moves', 'stops', 'blocked', 'completed', 'forwarded')
                counts = dict(zip(fields, struct.unpack_from('<8I', raw, 8)))
                report['hostile_task_execution'] = counts
                if not counts['applied'] or not sum(counts[key] for key in ('attacks', 'moves', 'stops')):
                    raise ValueError('The battle did not witness a native hostile task order')
            except (OSError, ValueError) as e:
                report['hostile_task_execution_error'] = str(e)
        if a.hostile_task_retirement:
            try:
                raw = (session / 'hostile-task-retirement.bin').read_bytes() if session else b''
                if len(raw) != 32 or raw[:8] != b'MNMATD01':
                    raise ValueError('Missing or truncated hostile task retirement result')
                fields = ('forwarded', 'retained', 'progress', 'expired', 'completed', 'forced')
                counts = dict(zip(fields, struct.unpack_from('<6I', raw, 8)))
                report['hostile_task_retirement'] = counts
                if not sum(counts[key] for key in ('progress', 'expired', 'completed', 'forced')):
                    raise ValueError('The battle did not witness a native retirement decision')
            except (OSError, ValueError) as e:
                report['hostile_task_retirement_error'] = str(e)
        if a.creature_memory:
            try:
                raw = (session / 'creature-memory.bin').read_bytes() if session else b''
                if len(raw) != 44 or raw[:8] != b'MNMATM01':
                    raise ValueError('Missing or truncated creature-memory result')
                fields = ('invalidations', 'destroyed', 'mark_sweeps', 'marked', 'sightings',
                          'scans', 'matches', 'expired', 'forwarded')
                counts = dict(zip(fields, struct.unpack_from('<9I', raw, 8)))
                report['creature_memory'] = counts
                if not all(counts[key] for key in fields[:7]):
                    raise ValueError('The saved battle did not exercise the native cache, sightings and matches')
            except (OSError, ValueError) as e:
                report['creature_memory_error'] = str(e)
        if a.owner_scheduler:
            try:
                raw = (session / 'owner-scheduler.bin').read_bytes() if session else b''
                if len(raw) != 40 or raw[:8] != b'MNMATS01':
                    raise ValueError('Missing or truncated owner scheduler result')
                fields = ('slices', 'forwarded', 'plans', 'resumes', 'executed', 'skipped',
                          'refills', 'retirements')
                counts = dict(zip(fields, struct.unpack_from('<8I', raw, 8)))
                report['owner_scheduler'] = counts
                if not all(counts[key] for key in ('slices', 'plans', 'executed', 'retirements')):
                    raise ValueError('The saved battle did not exercise native planning and execution')
            except (OSError, ValueError) as e:
                report['owner_scheduler_error'] = str(e)
        if a.task_target_refresh:
            try:
                raw = (session / 'task-target-refresh.bin').read_bytes() if session else b''
                if len(raw) != 44 or raw[:8] != b'MNMATR01':
                    raise ValueError('Missing or truncated task-target refresh result')
                fields = ('native', 'forwarded', 'usable', 'centered', 'current',
                          'stale', 'missing', 'dead', 'allied')
                counts = dict(zip(fields, struct.unpack_from('<9I', raw, 8)))
                report['task_target_refresh'] = counts
                if not all(counts[key] for key in ('native', 'current', 'centered')):
                    raise ValueError('The battle did not exercise a native current-target refresh')
            except (OSError, ValueError) as e:
                report['task_target_refresh_error'] = str(e)
        if a.spell_readiness:
            try:
                raw = (session / 'spell-readiness.bin').read_bytes() if session else b''
                if len(raw) != 40 or raw[:8] != b'MNMASR01':
                    raise ValueError('Missing or truncated spell-readiness result')
                fields = ('native', 'forwarded', 'max_cost', 'inventory_scans', 'ready',
                          'production_scans', 'calculated_wait', 'unavailable')
                counts = dict(zip(fields, struct.unpack_from('<8I', raw, 8)))
                report['spell_readiness'] = counts
                if not counts['native']:
                    raise ValueError('The battle did not exercise native spell readiness')
            except (OSError, ValueError) as e:
                report['spell_readiness_error'] = str(e)
        if a.summon_score_host or a.summon_lineage == 'host':
            try:
                from summon_score_launch import FILE, SIZE, header
                raw = (session / FILE).read_bytes() if session else b''
                if len(raw) != SIZE or raw[:16] != header(1)[:16]:
                    raise ValueError('Missing or invalid summon score channel')
                words = struct.unpack(f'<{SIZE // 4}I', raw)
                fields = ('applied', 'timed_out', 'refused', 'disagreed', 'last_applied_species')
                report['summon_score_host'] = dict(zip(fields, words[16:]),
                                                   requests=words[4], replies=words[5])
                raw_counts = (session / 'summon-candidate.bin').read_bytes()
                if len(raw_counts) != 24 or raw_counts[:8] != b'MNMSMC01':
                    raise ValueError('Missing or invalid PE32 summon candidate counts')
                report['summon_candidate'] = dict(zip(('emitted', 'exhausted', 'forwarded', 'penalties'),
                                                      struct.unpack_from('<4I', raw_counts, 8)))
                if not words[16] or words[18] or words[19]:
                    raise ValueError('The battle did not apply a matched host summon score')
            except (OSError, ValueError) as error:
                report['summon_score_host_error'] = str(error)
        if a.kind13_candidate:
            try:
                raw = (session / 'kind13-candidate.bin').read_bytes() if session else b''
                if len(raw) != 36 or raw[:8] != b'MNMA1301':
                    raise ValueError('Missing or truncated kind 13 candidate result')
                fields = ('native', 'forwarded', 'targets', 'probes', 'yields', 'candidates', 'misses')
                counts = dict(zip(fields, struct.unpack_from('<7I', raw, 8)))
                report['kind13_candidate'] = counts
                if not all(counts[key] for key in ('native', 'probes', 'candidates')):
                    raise ValueError('The battle did not exercise a completed native kind 13 candidate')
            except (OSError, ValueError) as e:
                report['kind13_candidate_error'] = str(e)
        if a.summon_lineage:
            try:
                from campaign_gameplay import read_rows
                from campaign_spell import read_spell_rows
                from summon_lineage import inspect, read_lineage
                if not session:
                    raise ValueError('Missing resident summon campaign')
                result = inspect(read_lineage(session / 'summon-lineage.bin'),
                                 read_spell_rows(session / 'spell-events.bin', complete=True),
                                 read_rows(session / 'gameplay-events.bin', complete=True))
                report['summon_lineage'] = dict(arm=a.summon_lineage, **result)
                host = a.summon_lineage == 'host'
                if host and result['applied'] != report.get('summon_score_host', {}).get('applied'):
                    raise ValueError('Applied host score count differs from candidate lineage')
                if not host and result['applied']:
                    raise ValueError('Stock summon observation received a host score')
                if a.summon_readiness != 'shadow' and not any(
                        bool(chain['host_request']) == host for chain in result['complete']):
                    raise ValueError('No unambiguous summon winner, mana debit and creature birth')
            except (OSError, ValueError) as error:
                report['summon_lineage_error'] = str(error)
        if a.kind6_journey:
            try:
                from kind6_journey import FILE, link, read_rows as read_kind6_rows, summon_links
                from campaign_gameplay import read_rows as read_gameplay_rows
                if not session:
                    raise ValueError('Missing resident kind 6 journey')
                rows = read_kind6_rows(session / 'game' / FILE, a.kind6_journey)
                journeys = link(rows, a.kind6_journey)
                report['kind6_journey'] = dict(arm=a.kind6_journey, rows=len(rows), complete=journeys)
                if not journeys:
                    raise ValueError('No matched kind 6 offer, installation and creature outcome')
                if a.summon_lineage:
                    complete = report['summon_lineage']['complete']
                    connected = summon_links(journeys, complete,
                        read_gameplay_rows(session / 'gameplay-events.bin', complete=True),
                        require_score=a.summon_lineage == 'host', require_cast=a.summon_cast == 'host',
                        require_readiness=a.summon_readiness == 'host')
                    report['kind6_journey']['summon_links'] = connected
                    if not connected:
                        raise ValueError('No summon birth linked to a later kind 6 outcome')
            except (KeyError, OSError, ValueError) as error:
                report['kind6_journey_error'] = str(error)
        if a.summon_cast:
            try:
                from summon_cast_launch import FILE, WORKER, read_result
                lineage = report['summon_lineage']
                if a.summon_cast == 'baseline':
                    if (session / FILE).exists() or lineage['native_casts']:
                        raise ValueError('Unexpected native cast in the reference battle')
                    report['summon_cast'] = dict(arm=a.summon_cast, submitted=0)
                else:
                    counts = read_result(session / FILE)
                    report['summon_cast'] = dict(arm=a.summon_cast, worker_sha256=sha(session / WORKER),
                                                 controls_sha256=sha(session / 'game/MnmRtsControls.dll'), **counts)
                    if counts['submitted'] != lineage['native_casts'] or not any(
                            chain['cast_request'] and chain['host_request'] for chain in lineage['complete']):
                        raise ValueError('No linked host-selected summon cast and creature birth')
                    if counts['timed_out'] or counts['refused']:
                        raise ValueError('Native summon cast channel used its original fallback')
            except (KeyError, OSError, ValueError) as error:
                report['summon_cast_error'] = str(error)
        if a.summon_readiness:
            try:
                from summon_readiness_launch import FILE, WORKER, read_result
                if not session:
                    raise ValueError('Missing resident summon readiness observation')
                shadow = a.summon_readiness == 'shadow'
                counters = read_result(session / FILE, 1 if shadow else 2)
                report['summon_readiness'] = dict(arm=a.summon_readiness,
                    worker_sha256=sha(session / WORKER), controls_sha256=sha(session / 'game/MnmRtsControls.dll'),
                    **counters)
                if counters['timed_out'] or counters['refused'] or counters['disagreed']:
                    raise ValueError('Native summon readiness fell back after a transport or comparison error')
                if a.summon_readiness_inventory:
                    if not counters['inventory']:
                        raise ValueError('Inventory-backed readiness channel is inactive')
                    if shadow and not counters['item_prepare_matches'] + counters['item_execute_matches']:
                        raise ValueError('No matched inventory-backed summon readiness call')
                    if not shadow and (not counters['item_execute_applied'] or not any(
                            chain['inventory_use'] for chain in report['summon_lineage']['complete'])):
                        raise ValueError('No applied inventory readiness joined through item use, mana debit and birth')
                elif shadow:
                    if not counters['prepare_matches'] + counters['execute_matches']:
                        raise ValueError('No eligible immediate one-cast readiness query in this battle')
                else:
                    lineage = report['summon_lineage']
                    if not 0 < lineage['native_ready_issues'] <= counters['execute_applied'] or not any(
                            chain['readiness_request'] for chain in lineage['complete']):
                        raise ValueError('No applied native readiness joined to a mana debit and unique birth')
            except (KeyError, OSError, ValueError) as error:
                report['summon_readiness_error'] = str(error)
        if hostile_observation and not a.production_cadence:
            try:
                observed = db.execute("SELECT value FROM scenario WHERE key='hostile_observation'").fetchone()
                if observed is None:
                    raise ValueError('The hostile observation controller did not finish')
                report['hostile_observation'] = json.loads(observed[0])
            except (ValueError, sqlite3.Error) as e:
                report['hostile_observation_error'] = str(e)
            report['success'] = (report['original_game_executed'] and
                report['original_unchanged'] and report['sources_stable'] and
                report.get('controller_exit') == 0 and
                report.get('normal_close_request', {}).get('requested') is True and
                not any(report.get(key) for key in ('error', 'hostile_candidate_error',
                    'hostile_preparation_error', 'hostile_grouping_error', 'hostile_features_error',
                    'hostile_winner_save_error', 'hostile_task_replacement_error',
                    'hostile_target_probes_error', 'hostile_task_install_error',
                    'hostile_initial_groups_error', 'hostile_task_execution_error',
                    'hostile_task_retirement_error', 'creature_memory_error', 'owner_scheduler_error',
                    'task_target_refresh_error', 'spell_readiness_error', 'kind13_candidate_error',
                    'kind6_journey_error', 'summon_score_host_error', 'summon_lineage_error', 'summon_cast_error', 'summon_readiness_error',
                    'hostile_observation_error')))
        if a.production_cadence and session:
            try:
                from crowd_navigation_trace import inspect
                from navigation_fixture import legs, load
                from navigation_production import assess, population_window
                scenario = {key: json.loads(value) for key, value in db.execute('SELECT key,value FROM scenario')}
                if not scenario.get('complete') or report.get('controller_exit') != 0:
                    raise ValueError('Incomplete production cadence controller')
                fixture = load(out/'controller-fixture.json')
                points = legs(fixture, a.measure_seconds)[:a.route_legs]
                moves = [(json.loads(payload), done, json.loads(receipt) if receipt else {})
                         for payload, done, receipt in db.execute(
                             "SELECT payload,done,result FROM commands WHERE kind='ground-move' ORDER BY id")]
                targets = {tuple(point['pixel']): point['ground'] for point in fixture['points']}
                measurement = scenario['measurement']
                if ([[move['x'], move['y']] for move, _, _ in moves] != points
                        or any(not done or receipt.get('ground_hover', {}).get('ground') != targets[move['x'], move['y']]
                               or not measurement['start_ns'] <= receipt['host_monotonic_ns'] <= measurement['end_ns']
                               for move, done, receipt in moves)):
                    raise ValueError('Missing ordered ground confirmations')
                population = population_window(session/'gameplay-events.bin', *scenario['gameplay_window'])
                report['production_cadence'] = assess(
                    fixture, measurement, inspect((session/'crowd-navigation.bin').read_bytes()),
                    population, points, json.loads((ROOT/'tests/fixtures/navigation-performance-policy.json').read_bytes()),
                    [receipt['ground_hover']['world_counter'] for _, _, receipt in moves],
                    scenario['last_original_world'])
                report['production_cadence']['passed'] &= report['success']
                report['original_game_executed'] |= report['observation_success']
            except (OSError, ValueError, KeyError, sqlite3.Error) as e:
                report['production_cadence_error'] = str(e)
                report['success'] = False
        if a.profile and session and (session/'navigation-performance.bin').exists():
            from navigation_performance import decode,summarize,markers
            try:
                decoded=decode((session/'navigation-performance.bin').read_bytes())
                if pacer_load:
                    from pacer_deadline import FILE, summarize_load
                    result = summarize_load(decoded,(session/FILE).read_bytes(),a.pacer_deadline=='sleep-load')
                    report['pacer_deadline_load']=result
                    measurement=dict(ticks=result['advancing_wall_ms']['samples'])
                elif a.pacer_deadline:
                    from navigation_fixture import load
                    from pacer_deadline import ARMS, FILE, compare
                    epochs = [db.execute('SELECT value FROM scenario WHERE key=?',(f'pacer_epoch_{i}',)).fetchone()
                              for i in range(len(ARMS))]
                    if not all(epochs):raise ValueError('Pacer controller epochs missing')
                    result = compare(decoded,[json.loads(row[0]) for row in epochs],
                                     load(a.controller_fixture)['population'],(session/FILE).read_bytes(),
                                     ARMS if a.pacer_deadline.endswith('compare') else tuple(1-arm for arm in ARMS),
                                     short_sleep=pacer_short)
                    report['pacer_deadline_comparison']=result
                    measurement=dict(ticks=sum(w['measurement']['ticks'] for w in result['windows']))
                elif a.reply_wake=='compare':
                    from navigation_fixture import load
                    from world_queue_probe import decode as decode_queue
                    from world_reply_wake import compare
                    queued=decode_queue((session/'resident-world/world-queue-probe.bin').read_bytes())
                    report['reply_wake_comparison']=compare(decoded,queued,load(a.controller_fixture)['population'])
                    measurement=dict(ticks=sum(w['measurement']['ticks'] for w in report['reply_wake_comparison']['windows']))
                elif a.profile_stage_window:
                    from navigation_baseline import active_window
                    report['stage_window']=active_window(decoded)
                    measurement=report['stage_window']['measurement']
                elif a.profile_stages and a.world_queue_probe:
                    from navigation_baseline import stages
                    expected=13 if a.animation_setup_profile else 12 if a.ai_energy_trial else 11 if a.planner_evaluator_profile else 7 if a.pre_animation_profile else 6 if a.world_queue_probe==4 else 3
                    if decoded['version']!=expected:raise ValueError('Queue timing trace version differs')
                    if a.animation_setup_profile:
                        from animation_setup_profile import analyze_animation_setup
                        from navigation_fixture import load
                        report['animation_setup_profile']=analyze_animation_setup(decoded,load(a.controller_fixture)['population'])
                    if a.pre_animation_profile:
                        from early_update_profile import analyze_early_update
                        from navigation_fixture import load
                        report['pre_animation_profile']=analyze_early_update(decoded,load(a.controller_fixture)['population'])
                    measurement=markers(decoded)
                    marks=[i for i,row in enumerate(decoded['rows']) if row[1]==5]
                    spans=stages(decoded,decoded['rows'][marks[0]:marks[-1]+1])
                    if spans['complete_updates']<100:raise ValueError('Incomplete queue timing baseline')
                    spans['cpu_outside_pacer_ms']=sum(value['mean_cpu_ms'] for name,value in spans['parts'].items() if name!='pacer_call')
                    report['queue_update_baseline']=spans
                elif a.profile_stages:
                    from navigation_baseline import analyze
                    if decoded['version']!=3:raise ValueError('Require current version3 call-body capture')
                    report['baseline_profile']=analyze(decoded)
                    measurement=report['baseline_profile']['windows'][0]['measurement']
                else:measurement=markers(decoded)
                report['measurement']=measurement
                report['original_game_executed']=True
                if a.reply_wake=='compare' or a.pacer_deadline:
                    report['navigation_performance']=dict(sufficient_updates=True)
                elif a.profile_stages and not a.profile_stage_window and not a.world_queue_probe:
                    report['navigation_performance']=dict(sufficient_updates=all(
                        w['measurement']['ticks']>=100 and (not w['stages_active'] or w['stages']['complete_updates']>=100)
                        for w in report['baseline_profile']['windows']))
                elif a.profile_control:
                    report['navigation_performance']=dict(sufficient_updates=measurement['ticks']>=100)
                else:
                    report['navigation_performance']=summarize(decoded,clock_window=measurement['clock_window'])
                report['success']=report['navigation_performance']['sufficient_updates'] and report['original_unchanged'] and report['sources_stable'] and not report.get('error') and report.get('controller_exit',0)==0
            except (OSError,ValueError,sqlite3.Error) as e:report['performance_error']=str(e);report['success']=False
        if a.hold_completed_move:
            try:
                report['hold_events']=completed_move_trace((session/'crowd-hold.bin').read_bytes()) if session else []
                report['success'] &= bool(report['hold_events']) and report.get('controller_exit')==0
            except (OSError,ValueError) as e:
                report['hold_trace_error']=str(e);report['success']=False
        if not a.profile and a.controller and not navigation and not hostile_observation:
            report['success']=report['original_game_executed'] and report['original_unchanged'] and report['sources_stable'] and report.get('controller_exit')==0 and not report.get('error')
        if a.world_queue_probe and session:
            from world_queue_probe import decode as decode_queue, timing_summary
            try:
                trace=decode_queue((session/'resident-world/world-queue-probe.bin').read_bytes())
                if trace.mode!=a.world_queue_probe:raise ValueError('Queue probe mode differs')
                report['world_queue_probe']=timing_summary(trace) if trace.mode!=2 else dict(
                    generation=trace.generation, rows=len(trace.rows), calls=len(trace.calls))
                if a.world_ack_compare and report['success']:
                    from navigation_fixture import load
                    from world_ack_timing import compare
                    terminal=json.loads((session/'resident-world-report.json').read_bytes())
                    report['world_ack_comparison']=compare(
                        decoded,trace,terminal,load(a.controller_fixture)['population'],
                        diagnostic_close=report.get('controller_exit')==0
                        and report.get('normal_close_request',{}).get('requested') is True)
                if trace.mode==4 and report['success'] and not a.minimap_host:
                    from world_span_attribution import analyze
                    population=None if a.world_state_load else 12
                    report['world_span_attribution']=analyze(decoded,trace,population=population)
                    if terrain_control:
                        from world_span_attribution import compare_terrain_equal
                        report[terrain_control]=compare_terrain_equal(decoded,trace,
                            palette=a.world_palette_control,sprite=a.world_sprite_control,
                            state=a.world_state_control or a.world_validation_cache_control,
                            palette_index=a.world_palette_index_control,population=population)
            except (OSError,ValueError) as e:
                report['world_queue_probe_error']=str(e)
                report['success']=False
        if a.minimap_batch_control and session and report['success']:
            try:
                from minimap_store_profile import FILE, compare
                from navigation_fixture import load
                staged = read_json(session/'manifest.json')
                builds = {}
                for dll, manifest, field in (
                        ('MnmMinimapWriters.dll', 'minimap-bridge-build.json', 'minimap_dll_sha256'),
                        ('MnmDraw.dll', 'native-draw-build.json', 'native_draw_sha256')):
                    build = read_json(session/manifest)
                    digest = sha(session/'game'/dll)
                    if digest != build['sha256'] or digest != staged[field]:
                        raise ValueError('Minimap staged binary identity changed: '+dll)
                    if any(sha(ROOT/path) != expected for path, expected in build['sources'].items()):
                        raise ValueError('Minimap compiler inputs changed: '+dll)
                    builds[dll] = dict(sha256=digest, manifest_sha256=sha(session/manifest))
                report['minimap_store_builds']=builds
                report['minimap_store_comparison']=compare(decoded, (session/'game'/FILE).read_bytes(),
                                                           load(a.controller_fixture)['population'])
            except (OSError, ValueError) as error:
                report.update(success=False, minimap_store_error=str(error))
        if a.minimap_host and session:
            try:
                from minimap_host_profile import FILE, summarize as summarize_minimap
                report['minimap_host']=summarize_minimap(
                    (session/'game'/FILE).read_bytes(), a.minimap_host,
                    decoded if a.minimap_host in ('timing','compose-timing') else None)
            except (OSError, ValueError, UnboundLocalError) as error:
                report.update(success=False, minimap_host_error=str(error))
        db.commit()
        control_backup=sqlite3.connect(out/'control-retained.sqlite3');db.backup(control_backup);control_backup.close()
        inputs=[out/'control-retained.sqlite3']+[q for q in out.rglob('*')if q.is_file()and not q.is_relative_to(owned_prefix) and 'desktop-runtime'not in q.parts and q.suffix in('.log','.py','.sh','.png')]
        inputs += list((out/'saves').glob('*.sav*'))+[out/'saves/store.json',out/'controller-fixture.json']
        if session:
            if a.hostile_candidate:
                inputs.append(session / 'hostile-candidate.bin')
            if a.hostile_preparation:
                inputs.append(session / 'hostile-preparation.bin')
            if a.hostile_grouping:
                inputs.append(session / 'hostile-grouping.bin')
            if a.hostile_features:
                inputs.append(session / 'hostile-features.bin')
            if a.hostile_winner_save:
                inputs.append(session / 'hostile-winner-save.bin')
            if a.hostile_task_replacement:
                inputs.append(session / 'hostile-task-replacement.bin')
            if a.hostile_target_probes:
                inputs.append(session / 'hostile-target-probes.bin')
            if a.hostile_task_install:
                inputs.append(session / 'hostile-task-install.bin')
            if a.hostile_initial_groups:
                inputs.append(session / 'hostile-initial-groups.bin')
            if a.hostile_task_execution:
                inputs.append(session / 'hostile-task-execution.bin')
            if a.hostile_task_retirement:
                inputs.append(session / 'hostile-task-retirement.bin')
            if a.creature_memory:
                inputs.append(session / 'creature-memory.bin')
            if a.owner_scheduler:
                inputs.append(session / 'owner-scheduler.bin')
            if a.task_target_refresh:
                inputs.append(session / 'task-target-refresh.bin')
            if a.spell_readiness:
                inputs.append(session / 'spell-readiness.bin')
            if a.summon_lineage:
                inputs += [session / 'spell-events.bin', session / 'summon-lineage.bin']
            if a.kind6_journey:
                from kind6_journey import FILE as KIND6_JOURNEY_FILE
                from owner_kind6_launch import FILE as KIND6_FILE, WORKER as KIND6_WORKER
                inputs += [session / 'game' / KIND6_JOURNEY_FILE, session / 'game/owner-kind6-timing-v1.bin',
                           session / 'game/MnmRtsControls.dll', session / 'rts-controls-build.json']
                if a.kind6_journey != 'profile':
                    inputs += [session / KIND6_FILE, session / KIND6_WORKER]
            if a.summon_cast == 'host':
                inputs += [session / 'summon-cast-v1.bin', session / 'mnm-summon-cast-worker']
            if a.summon_readiness:
                from summon_readiness_launch import FILE, WORKER
                inputs += [session / FILE, session / WORKER,
                           session / 'game/MnmRtsControls.dll', session / 'rts-controls-build.json']
            if a.summon_score_host or a.summon_lineage == 'host':
                inputs += [session / 'summon-score-v1.bin', session / 'summon-candidate.bin',
                           session / 'mnm-summon-score-worker', session / 'game/MnmRtsControls.dll',
                           session / 'spell-events.bin',
                           session / 'rts-controls-build.json']
            if a.kind13_candidate:
                inputs.append(session / 'kind13-candidate.bin')
            if (a.hostile_grouping or a.hostile_features or a.hostile_winner_save or
                    a.hostile_task_replacement or a.hostile_target_probes or a.hostile_task_install or
                    a.hostile_initial_groups or a.hostile_task_execution or a.hostile_task_retirement or
                    a.creature_memory or a.owner_scheduler or a.task_target_refresh or
                    a.spell_readiness or a.kind13_candidate):
                inputs += [session / 'game/MnmRtsControls.dll', session / 'bridge-build.json']
            if a.ordinary_route_arm:
                staged=json.loads((session/'manifest.json').read_bytes())
                report['ordinary_route_policy']=staged.get('ordinary_route')
                report['combat_approach_policy']=staged.get('combat_approach')
                channel=session/'ordinary-route.bin'
                if channel.is_file():
                    from ordinary_route_launch import HEADER
                    with channel.open('rb') as source:
                        header=source.read(HEADER.size)
                    report['ordinary_route_header']=list(HEADER.unpack(header))
                    inputs.append(session/'mnm-ordinary-route-worker')
                inputs.append(session/'bridge-build.json')
            wake_file=session/'world-continuous.bin.reply-wake-v1'/'notify'
            wake=wake_file.read_bytes() if wake_file.is_file() else b''
            report['reply_wake_notification_published']=len(wake)==16 and wake[:8]==b'MNMACK01' and wake[12]==1
            if wake:inputs.append(wake_file)
            if a.reply_wake=='poll' and wake:
                report.update(success=False,error='Polling opt-out created a reply notification sidecar')
            inputs += [session/n for n in('navigation-performance.bin','campaign-ai-result.bin','enemy-task-selection.bin','crowd-navigation.bin','crowd-admission.bin','crowd-yield.bin','crowd-hold.bin','gameplay-events.bin','order-admission.bin','input-admission.bin','manifest.json','rts-controls.json','rts-controls-build.json','render-input.bin','native-only-session.json','original-process-result.json','resident-world-report.json','resident-world-terminal.json','native-output-admission.json','events.bin','channel.bin','channel.bin.admission','channel.bin.gameplay')if(session/n).is_file()]
            # Normal original Save completes in the staged game before the host
            # merges the private persistent store. Retain those exact bytes even
            # when the probe subsequently closes the backend directly.
            inputs += sorted((session/'game/Save').glob('*.sav*'))
            if a.summon_quick_battle:
                inputs += [out/'quick-battle-flow.json', *(session/'game/Save/__mnm_restart').glob('level.sav*')]
            inputs += [session/'game/Chaos.exe',*sorted((session/'game').glob('Mnm*.dll'))]
        if session and a.pacer_deadline:
            from pacer_deadline import FILE
            inputs += [session/FILE,session/'render-bridge-build.json']
        if session and a.world_queue_probe:
            inputs += [session/'resident-world/world-queue-probe.bin',
                       session/'scene-bridge-build.json', out/'world-source.bin']
        if session and a.minimap_batch_control:
            from minimap_store_profile import FILE
            inputs += [session/'game'/FILE, session/'game/native-pixel-producers.bin',
                       session/'minimap-bridge-build.json', session/'native-draw-build.json']
        if session and a.minimap_host:
            from minimap_host_launch import WORKER
            from minimap_host_profile import FILE
            inputs += [session/'game'/FILE, session/'game/MnmMinimapWriters.dll',
                       session/'minimap-bridge-build.json', session/WORKER, session/'minimap-terrain-worker.log',
                       session/'game/minimap-host-difference.bin']
        inputs += [owned_prefix/n for n in ('.mnm-directplay-dx6.json','system.reg','user.reg','userdef.reg')]
        for index,path in enumerate(inputs):
            if not path.is_file():continue
            raw=path.read_bytes();name=a.report.as_posix().removesuffix('.json')+'-artifact-'+str(index)+'.bin'
            digest=write_report(ROOT,name,raw);report['artifacts'][str(path)]=dict(record=name,sha256=digest,bytes=len(raw))
        if a.enemy_task_selection and (report.get('enemy_task_selection_error') or
                                      not report.get('production_cadence', {}).get('route_pass')):
            report['success'] = False
        if a.hostile_candidate and (report.get('hostile_candidate_error') or
                a.production_cadence and not report.get('production_cadence', {}).get('route_pass')):
            report['success'] = False
        if a.hostile_preparation and (report.get('hostile_preparation_error') or
                a.production_cadence and not report.get('production_cadence', {}).get('route_pass')):
            report['success'] = False
        write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode());state('complete',dict(success=report['success'],error=report.get('error'),report=str(a.report)));db.close()
        try:print(json.dumps({k:report.get(k)for k in('success','error','session','crowd_summary','trace_error')}),flush=True)
        except BrokenPipeError:pass
    if a.production_cadence and report['success']:
        result = report['production_cadence']
        verdict = 'pass' if result['passed'] else 'fail'
        print(f"Production cadence {verdict}: {result['advancing_hz']:.3f} World updates/s "
              f"(minimum {result['minimum_advancing_hz']:g}), "
              f"{result['exact_moves']}/{result['expected_moves']} exact Moves, "
              f"{result['arrived_moves']} group arrivals", flush=True)
        return 0 if result['passed'] else 2
    return 0 if report['success']else 1


if __name__=='__main__':raise SystemExit(main())
