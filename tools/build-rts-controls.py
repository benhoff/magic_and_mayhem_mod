#!/usr/bin/env python3
"""Build the isolated, configured PE32 controls adapter without game media."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from rts_controls_config import ROOT, DEFAULT, load


def build(output=None, config=DEFAULT):
    output = Path(output or ROOT/'working/build/rts-controls')
    output.mkdir(parents=True, exist_ok=True)
    settings, entries = load(config)
    (output/'settings.h').write_text(
        f'#define RTS_CTRL_ADDITIVE {int(settings["ctrl_additive_selection"])}\n'
        f'#define RTS_DOUBLE_TAP_MS {settings["double_tap_ms"]}u\n'
        'static const unsigned int bindings[][4] = {\n'+
        ''.join(' {'+','.join(str(n)+'u' for n in row)+'},\n' for row in entries)+'};\n')
    imports = {'GetModuleHandleA':4, 'GetProcAddress':8, 'VirtualProtect':16, 'VirtualQuery':12,
               'GetLastError':0, 'SetLastError':4, 'GetEnvironmentVariableA':12,
               'GetCurrentThreadId':0, 'GetTickCount':0, 'VirtualAlloc':16,
               'FlushInstructionCache':12, 'GetCurrentProcess':0,
               'QueryPerformanceCounter':4,'QueryPerformanceFrequency':4,'GetCurrentThread':0,'GetThreadTimes':20,
               'CreateFileA':28, 'WriteFile':20, 'CloseHandle':4,
               'CreateFileMappingA':24, 'SetFilePointer':16, 'MapViewOfFile':20, 'UnmapViewOfFile':4}
    definition = output/'kernel32.def'
    definition.write_text('LIBRARY KERNEL32.dll\nEXPORTS\n'+
                          ''.join(f'{k}@{n}\n' for k,n in imports.items()))
    subprocess.run(['llvm-dlltool','-m','i386','-D','KERNEL32.dll','-d',str(definition),
                    '-l',str(output/'kernel32.lib'),'--kill-at'],check=True)
    flags = ['clang','--target=i686-pc-windows-msvc','-O2','-ffreestanding','-fno-builtin',
             '-fno-stack-protector','-mno-sse','-mno-mmx','-Wall','-Wextra','-Werror',
             '-I',str(output)]
    sources = ['runtime/rts-controls/bridge.c','game/input/rts_controls.c',
               'game/navigation/crowd_navigation.c','game/navigation/idle_yield.c']
    objects = []
    for source in sources:
        obj = output/(Path(source).name+'.obj')
        subprocess.run([*flags,'-c',str(ROOT/source),'-o',str(obj)],check=True)
        objects.append(obj)
    dll = output/'MnmRtsControls.dll'
    subprocess.run(['lld-link','/dll','/machine:x86','/entry:DllMain@12','/nodefaultlib',
                    '/timestamp:0',f'/out:{dll}','/export:RtsControlsAnchor','/export:RtsControlsWorldKeyV1','/export:RtsIdleFeedbackV1=_RtsIdleFeedbackV1@8','/export:RtsHudActionsV1=_RtsHudActionsV1@8','/export:RtsControlsNativeHudActiveV1=_RtsControlsNativeHudActiveV1@0','/export:RtsControlsNativeCursorActiveV1=_RtsControlsNativeCursorActiveV1@0','/export:RtsIdentityObservationV1=_RtsIdentityObservationV1@8','/export:RtsCombatSubmitOwnerV1=_RtsCombatSubmitOwnerV1@0',
                    *map(str,objects),str(output/'kernel32.lib')],check=True)
    sources += ['runtime/rts-controls/idle_creatures.h',
                'runtime/rts-controls/hud_actions.h',
                'protocols/include/mnm/hud_actions_v1.h',
                'runtime/rts-controls/hostile_candidate.h','runtime/rts-controls/hostile_candidate_hook.h',
                'runtime/rts-controls/hostile_feature_generation.h','runtime/rts-controls/hostile_winner_save.h',
                'runtime/rts-controls/hostile_task_replacement.h','runtime/rts-controls/hostile_target_probes.h',
                'runtime/rts-controls/hostile_task_install.h',
                'runtime/rts-controls/hostile_preparation.h','runtime/rts-controls/hostile_memory_grouping.h',
                'runtime/rts-controls/hostile_initial_groups.h',
                'runtime/rts-controls/hostile_task_execution.h',
                'runtime/rts-controls/hostile_task_retirement.h',
                'runtime/rts-controls/creature_memory.h',
                'runtime/rts-controls/owner_scheduler.h', 'runtime/rts-controls/owner_count_slice_guest.h',
                'protocols/include/mnm/owner_count_slice_v1.h',
                'runtime/rts-controls/task_target_refresh.h',
                'runtime/rts-controls/spell_readiness.h',
                'runtime/rts-controls/wizard_spell_availability.h',
                'runtime/rts-controls/kind13_candidate.h',
                'runtime/rts-controls/source_queue.h',
                'runtime/rts-controls/general_queue_evaluator.h',
                'runtime/rts-controls/general_queue_candidates.h',
                'runtime/rts-controls/wizard_task_execution.h',
                'runtime/rts-controls/regional_threat_support.h',
                'runtime/rts-controls/actor_regional_support.h',
                'runtime/rts-controls/owner_snapshot.h',
                'runtime/rts-controls/regional_classification.h',
                'runtime/rts-controls/candidate_scoring.h',
                'runtime/rts-controls/candidate_scoring_hook.h',
                'runtime/rts-controls/summon_candidate.h', 'runtime/rts-controls/summon_score_guest.h',
                'protocols/include/mnm/summon_score_v1.h',
                'runtime/rts-controls/summon_lineage.h', 'protocols/include/mnm/summon_lineage_v1.h',
                'runtime/rts-controls/summon_cast_guest.h', 'protocols/include/mnm/summon_cast_v1.h',
                'runtime/rts-controls/summon_worker_guest.h', 'runtime/rts-controls/summon_readiness_guest.h',
                'runtime/rts-controls/owner_kind6_guest.h', 'runtime/rts-controls/owner_kind6_inputs.h',
                'runtime/rts-controls/owner_kind6_continuation.h', 'runtime/rts-controls/owner_kind6_journey.h',
                'protocols/include/mnm/owner_kind6_v1.h', 'protocols/include/mnm/owner_kind6_v2.h',
                'protocols/include/mnm/summon_readiness_v1.h', 'protocols/include/mnm/summon_readiness_v2.h', 'protocols/include/mnm/summon_lineage_v2.h', 'protocols/include/mnm/summon_lineage_v3.h',
                'runtime/rts-controls/task_valuation.h',
                'runtime/rts-controls/group_task_execution.h',
                'runtime/rts-controls/pathfinding_guest.h',
                'protocols/include/mnm/pathfinding_v1.h',
                'runtime/rts-controls/friendly_source_commit.h',
                'runtime/rts-controls/friendly_source_formation.h',
                'runtime/rts-controls/friendly_source_proposals.h',
                'runtime/rts-controls/wizard_probed_candidates.h',
                'runtime/rts-controls/wizard_candidate_features.h',
                'runtime/rts-controls/owner_selector_guest.h','protocols/include/mnm/owner_selector_v1.h',
                'protocols/include/mnm/owner_selector_v2.h','protocols/include/mnm/owner_selector_v3.h',
                'protocols/include/mnm/owner_selector_v4.h','protocols/include/mnm/owner_selector_v5.h',
                'protocols/include/mnm/owner_selector_v6.h','protocols/include/mnm/owner_selector_v7.h',
                'protocols/include/mnm/owner_selector_v8.h',
                'runtime/rts-controls/owner_kind6_reply.h',
                'runtime/rts-controls/owner_selector_rank.h','runtime/rts-controls/owner_selector_step.h',
                'runtime/rts-controls/owner_task_hook.h','runtime/rts-controls/owner_task_selection.h','protocols/include/mnm/idle_creatures_v1.h','protocols/include/mnm/rts_identity_v1.h',
                'game/input/rts_controls.h','game/navigation/crowd_navigation.h',
                'game/navigation/idle_yield.h','runtime/crowd-navigation/yield.h',
                'runtime/crowd-navigation/yield_trace.h','runtime/crowd-navigation/admission.h',
                'runtime/crowd-navigation/hold.h','runtime/crowd-navigation/adapter.h','runtime/crowd-navigation/stages.h','runtime/crowd-navigation/ai_energy.h','runtime/crowd-navigation/performance.h','runtime/crowd-navigation/tick.h','runtime/shadow/win32_min.h',
                'runtime/crowd-navigation/ai_energy_host.h','protocols/include/mnm/ai_energy_v1.h',
                'protocols/include/mnm/ai_energy_trace_v1.h','protocols/include/mnm/ai_evaluator_v1.h',
                'protocols/include/mnm/ai_request_wake_v1.h',
                'runtime/crowd-navigation/ai_energy_eval_guest.h',
                'reconstruction/creature-ai/quadratic_energy.h',
                'tools/build-rts-controls.py','tools/rts_controls_config.py']
    (output/'manifest.json').write_text(json.dumps({
        'sha256':hashlib.sha256(dll.read_bytes()).hexdigest(), 'settings':settings,
        'config_sha256':hashlib.sha256(Path(config).read_bytes()).hexdigest(),
        'sources':{s:hashlib.sha256((ROOT/s).read_bytes()).hexdigest() for s in sources},
        'scope':'Intentional campaign controls policy; original rendering/simulation retained; live playtest pending.'
    },indent=2)+'\n')
    return dll


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output',type=Path)
    p.add_argument('--config',type=Path,default=DEFAULT)
    a = p.parse_args()
    print(build(a.output,a.config))
