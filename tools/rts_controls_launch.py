"""Stage and admit an isolated controls adapter in a disposable installation."""
import hashlib
import importlib.util
import json
import os
import re
from pathlib import Path
import shutil
from launch_build_cache import build_adapter
from rts_controls_config import ROOT, DEFAULT, load

HASH = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
GUARDS = {0x46c070:'83ec145355568b74', 0x4fdad0:'81ec300100005355',
          0x5073d0:'578bf98b8fa80000', 0x5074f0:'53578bf933db395f',
          0x4f7ae0:'578b7c240885ff74', 0x4f7a20:'558b442408568b74',
          0x4d4d60:'83ec1455568bf157', 0x5060a0:'6aff681b245c00',
          0x537bd0:'8b413485c0750433', 0x4f80f0:'518b415153995556',
          0x5c5dec:'70c04600', 0x5c6a54:'d0da4f00'}
CROWD_GUARDS = {0x46b496:'a330486c00', 0x4f4900:'5356578b7c241c8b',
                0x4f4ba0:'83ec2c83c8ff538b', 0x4f47d0:'568b742418578b7c'}
HOLD_GUARDS = {0x518585: 'e8a655000085c07409'}
POLICY_SOURCES = ('game/input/rts_controls.c', 'game/input/rts_controls.h',
                  'game/navigation/crowd_navigation.c', 'game/navigation/crowd_navigation.h',
                  'game/navigation/idle_yield.c', 'game/navigation/idle_yield.h')


STAGE_GUARDS={0x46b74f:'e86c97ffff',0x4fd4ab:'e8f02d0000',0x4fd554:'e8472d0000',0x557403:'e838caf8ff',0x4fd4b0:'b9e0496a00',0x4fd559:'a12c486c00',0x557408:'8b0de0346f00'}
PERFORMANCE_GUARDS={0x46b45f:'89be62fd0000',0x46b496:'a330486c00'}
def performance_from_environment(environment):
    value=environment.get('MNM_NAV_PERFORMANCE','0')
    if value not in ('0','1','control','stages'):raise ValueError('MNM_NAV_PERFORMANCE must be0,1,control or stages')
    if value!='0' and (environment.get('MNM_RTS_CONTROLS')!='1' or environment.get('MNM_ENGINE_CADENCE_TRACE') is not None):
        raise ValueError('Navigation profiling requires controls and exclusive accepted-update marker ownership')
    return value!='0'

def crowd_from_environment(environment):
    value = environment.get('MNM_CROWD_NAVIGATION', '0')
    if value not in ('0', '1'):
        raise ValueError('MNM_CROWD_NAVIGATION must be 0 or 1')
    if value == '1' and environment.get('MNM_ENGINE_CADENCE_TRACE') is not None:
        raise ValueError('Crowd navigation and engine cadence diagnostics own the same tick marker')
    if value == '1' and not enabled_from_environment(environment):
        raise ValueError('Crowd navigation requires the controls adapter (selection or 1)')
    return value == '1'


def yield_from_environment(environment):
    value = environment.get('MNM_CROWD_YIELD', '0')
    if value not in ('0', '1'):
        raise ValueError('MNM_CROWD_YIELD must be 0 or 1')
    if value == '1' and not crowd_from_environment(environment):
        raise ValueError('Idle yielding requires crowd navigation')
    if value == '1' and environment.get('MNM_CAMPAIGN_ORDER_ADMISSION') == '1':
        raise ValueError('Idle yielding and the passive producer observer require separate runs')
    return value == '1'


def hold_from_environment(environment):
    value = environment.get('MNM_CROWD_HOLD_MOVE', '0')
    if value not in ('0', '1'):
        raise ValueError('MNM_CROWD_HOLD_MOVE must be 0 or 1')
    if value == '1' and not crowd_from_environment(environment):
        raise ValueError('Completed Move hold requires crowd navigation')
    if value == '1' and environment.get('MNM_CAMPAIGN_ORDER_ADMISSION') == '1':
        raise ValueError('Completed Move hold and the passive producer observer require separate runs')
    return value == '1'


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT/path)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


def enabled_from_environment(environment):
    value = environment.get('MNM_RTS_CONTROLS')
    if value not in (None,'0','1','selection'):
        raise ValueError('MNM_RTS_CONTROLS must be 0, 1 or selection')
    return value in ('1','selection')


def scroll_preferences(game, speed):
    encoder = module('rts_cfg_encoder','tools/encode-cfg.py')
    decoder = encoder.load_decoder(ROOT)
    edits = []
    for name, packed in [('CFG/prefs.cfg',False),('CFG/Encrypted/prefs.cfg',True)]:
        path = Path(game)/name
        if not path.exists():
            continue
        before = path.read_bytes()
        text = decoder.decode(before)[1] if packed else before
        active = False
        count = 0
        lines = []
        for line in text.splitlines(keepends=True):
            section = re.match(rb'\s*\[([^]]+)\]',line)
            if section:
                active = section[1].upper() == b'MOUSE'
            match = re.fullmatch(rb'(\s*MouseScrollSpeed\s*=\s*)[0-9]+([ \t]*(?:;[^\r\n]*)?)(\r?\n)?',line,re.I) if active else None
            if match:
                count += 1
                line = match[1]+str(speed).encode('ascii')+match[2]+(match[3] or b'')
            lines.append(line)
        if count != 1:
            raise ValueError('Missing/ambiguous mouse scroll preference: '+name)
        changed = b''.join(lines)
        after = encoder.encode(changed,decoder)[0] if packed else changed
        if packed and decoder.decode(after)[1] != changed:
            raise ValueError('Mouse preference round trip failed')
        edits.append({'path':name,'before_sha256':hashlib.sha256(before).hexdigest(),
                      'after_sha256':hashlib.sha256(after).hexdigest()})
        # Preflight all preference files before writing either representation.
        edits[-1]['_path'] = path
        edits[-1]['_bytes'] = after
    if not edits:
        raise ValueError('Missing staged mouse preferences')
    for edit in edits:
        edit.pop('_path').write_bytes(edit.pop('_bytes'))
    return edits


def stage(root, original, patched, enabled, config=DEFAULT, *, mode='1'):
    if type(enabled) is not bool:
        raise ValueError('Invalid controls activation policy')
    holding = hold_from_environment(os.environ)
    if not enabled:
        if holding:
            raise ValueError('Completed Move hold requires staged controls')
        if os.environ.get('MNM_NAV_PERFORMANCE','0')!='0':raise ValueError('Navigation profiling requires staged controls')
        return patched, {}
    crowd = crowd_from_environment(os.environ)
    yielding = yield_from_environment(os.environ)
    profiling=performance_from_environment(os.environ)
    profile_control=os.environ.get('MNM_NAV_PERFORMANCE')=='control'
    profile_stages=os.environ.get('MNM_NAV_PERFORMANCE')=='stages'
    if profile_control and (crowd or yielding):raise ValueError('Observer control requires original navigation')
    if mode not in ('1','selection'):
        raise ValueError('Invalid controls mode')
    if profiling and mode!='1':raise ValueError('Navigation profiling requires full RTS controls mode')
    if hashlib.sha256(original).hexdigest() != HASH:
        raise ValueError('Unsupported controls executable')
    root = Path(root).resolve()
    game = root/'game'
    if game.is_symlink() or not game.resolve().is_relative_to(root):
        raise ValueError('Controls game directory escapes disposable staging')
    offsets = module('rts_offsets','tools/export-menu-support.py')
    for va, hexbytes in (GUARDS | (CROWD_GUARDS if crowd else {}) | (HOLD_GUARDS if holding else {}) | (PERFORMANCE_GUARDS if profiling else {}) | (STAGE_GUARDS if profile_stages else {})).items():
        expected = bytes.fromhex(hexbytes)
        at = offsets.image_offset(original,va,len(expected))
        if original[at:at+len(expected)] != expected or patched[at:at+len(expected)] != expected:
            raise ValueError('Controls code/vtable changed before staging')
    settings, entries = load(config)
    if profiling and any(entry[0]==122 or(profile_stages and entry[0]==123)for entry in entries):raise ValueError('F12/F11 conflicts with the explicit navigation measurement marker')
    # Validate every destination before producing or copying adapter output.
    for name in ('MnmRtsControls.dll','CFG/prefs.cfg','CFG/Encrypted/prefs.cfg'):
        target = root/'game'/name
        if target.is_symlink() or not target.resolve().is_relative_to((root/'game').resolve()):
            raise ValueError('Controls staging target escapes game copy')
    dll = build_adapter('tools/build-rts-controls.py',
                        lambda: module('rts_build','tools/build-rts-controls.py').build(config=config),
                        options={'settings':settings, 'policy_sources':{
                            path:hashlib.sha256((ROOT/path).read_bytes()).hexdigest()
                            for path in POLICY_SOURCES}})
    manifest = json.loads((dll.parent/'manifest.json').read_text())
    if manifest['settings'] != settings:
        raise ValueError('Controls build configuration mismatch')
    updated = module('rts_import','tools/prepare-shadow-experiment.py').add_import(
        patched,'MnmRtsControls.dll','RtsControlsAnchor',b'.mnrts')
    shutil.copy2(dll,root/'game/MnmRtsControls.dll')
    shutil.copy2(dll.parent/'manifest.json',root/'rts-controls-build.json')
    # Default selection changes do not adjust scrolling or enable shortcut keys.
    edits = scroll_preferences(root/'game',settings['mouse_scroll_speed']) if mode=='1' else []
    (root/'rts-controls.json').write_text(json.dumps(settings,indent=2)+'\n')
    return updated, {'rts_controls':True,'rts_controls_mode':mode,
        'crowd_navigation':crowd,'crowd_yield':yielding,'crowd_hold_move':holding,'navigation_performance':profiling,'navigation_performance_control':profile_control,'navigation_performance_stages':profile_stages,
        'rts_controls_dll_sha256':hashlib.sha256(dll.read_bytes()).hexdigest(),
        'rts_controls_config_sha256':hashlib.sha256((root/'rts-controls.json').read_bytes()).hexdigest(),
        'rts_controls_preferences':edits,
        'rts_controls_scope':'Campaign-only shortcut policy. Synthetic validation and live playtest are separate.'}


def authorize(root, metadata, environment):
    environment.pop('MNM_NAV_PERFORMANCE_STAGES_ACTIVE',None)
    environment.pop('MNM_NAV_PERFORMANCE_TRACE',None)
    environment.pop('MNM_NAV_PERFORMANCE_CONTROL_ACTIVE',None)
    environment.pop('MNM_CROWD_ADMISSION_TRACE',None)
    environment.pop('MNM_CROWD_HOLD_ACTIVE',None)
    environment.pop('MNM_CROWD_HOLD_TRACE',None)
    environment.pop('MNM_CROWD_YIELD_ACTIVE',None)
    environment.pop('MNM_CROWD_YIELD_TRACE',None)
    environment.pop('MNM_RTS_CONTROLS_ACTIVE',None)
    environment.pop('MNM_CROWD_NAVIGATION_ACTIVE',None)
    environment.pop('MNM_CROWD_NAVIGATION_TRACE',None)
    enabled = metadata.get('rts_controls',False)
    if type(enabled) is not bool:
        raise ValueError('Invalid staged controls policy')
    if not enabled:
        return
    crowd = metadata.get('crowd_navigation', False)
    if type(crowd) is not bool:
        raise ValueError('Invalid staged crowd navigation policy')
    yielding=metadata.get('crowd_yield',False)
    if type(yielding) is not bool or (yielding and not crowd):
        raise ValueError('Invalid staged yielding policy')
    holding = metadata.get('crowd_hold_move', False)
    if type(holding) is not bool or (holding and not crowd):
        raise ValueError('Invalid staged completed Move hold policy')
    profiling=metadata.get('navigation_performance',False)
    if type(profiling)is not bool:raise ValueError('Invalid navigation profiling policy')
    profile_control=metadata.get('navigation_performance_control',False)
    if type(profile_control)is not bool or profile_control and (not profiling or crowd or yielding):raise ValueError('Invalid profiling control mode')
    profile_stages=metadata.get('navigation_performance_stages',False)
    if type(profile_stages)is not bool or profile_stages and(not profiling or profile_control):raise ValueError('Invalid profiling stage mode')
    mode=metadata.get('rts_controls_mode','1')
    if mode not in ('1','selection'):
        raise ValueError('Invalid staged controls mode')
    if profiling and mode!='1':raise ValueError('Navigation profiling requires full staged controls mode')
    root = Path(root).resolve()
    game = root/'game'
    if game.is_symlink() or not game.resolve().is_relative_to(root):
        raise ValueError('Controls game directory is redirected')
    target = root/'game/MnmRtsControls.dll'
    config = root/'rts-controls.json'
    if (target.is_symlink() or not target.resolve().is_relative_to((root/'game').resolve())
        or config.is_symlink() or
        hashlib.sha256(target.read_bytes()).hexdigest() != metadata.get('rts_controls_dll_sha256') or
        hashlib.sha256(config.read_bytes()).hexdigest() != metadata.get('rts_controls_config_sha256')):
        raise ValueError('Controls DLL/configuration changed or redirected')
    if holding:
        trace_hold = root/'crowd-hold.bin'
        if trace_hold.is_symlink() or trace_hold.exists():
            raise ValueError('Completed Move hold trace must be a fresh owned path')
    if profiling:
        trace=root/'navigation-performance.bin'
        if trace.exists() or trace.is_symlink():raise ValueError('Navigation profiling requires a fresh owned trace')
        if profile_control:environment['MNM_NAV_PERFORMANCE_CONTROL_ACTIVE']='1'
        if profile_stages:environment['MNM_NAV_PERFORMANCE_STAGES_ACTIVE']='1'
        environment['MNM_NAV_PERFORMANCE_TRACE']='Z:'+str(trace).replace('/', '\\')
    environment['MNM_RTS_CONTROLS_ACTIVE'] = mode
    if crowd:
        trace = root/'crowd-navigation.bin'
        if trace.is_symlink() or trace.exists():
            environment.pop('MNM_RTS_CONTROLS_ACTIVE',None)
            raise ValueError('Crowd navigation trace must be a fresh owned path')
        admission = root/'crowd-admission.bin'
        if admission.is_symlink() or admission.exists():
            environment.pop('MNM_RTS_CONTROLS_ACTIVE',None)
            raise ValueError('Crowd admission trace must be a fresh owned path')
        if yielding:
            trace_yield = root/'crowd-yield.bin'
            if trace_yield.is_symlink() or trace_yield.exists():
                environment.pop('MNM_RTS_CONTROLS_ACTIVE',None)
                raise ValueError('Idle yield trace must be a fresh owned path')
            environment['MNM_CROWD_YIELD_ACTIVE'] = '1'
            environment['MNM_CROWD_YIELD_TRACE'] = 'Z:' + str(trace_yield).replace('/', '\\')
        if holding:
            environment['MNM_CROWD_HOLD_ACTIVE'] = '1'
            environment['MNM_CROWD_HOLD_TRACE'] = 'Z:' + str(trace_hold).replace('/', '\\')
        environment['MNM_CROWD_ADMISSION_TRACE'] = 'Z:' + str(admission).replace('/', '\\')
        environment['MNM_CROWD_NAVIGATION_ACTIVE'] = '1'
        environment['MNM_CROWD_NAVIGATION_TRACE'] = 'Z:' + str(trace).replace('/', '\\')


def authorize_campaign_ai(root, metadata, environment, machine):
    environment.pop('MNM_CAMPAIGN_AI_ACTIVE', None)
    environment.pop('MNM_CAMPAIGN_AI_RESULT', None)
    if (machine != 'aarch64' or not metadata.get('resident_world')
            or not metadata.get('native_render')
            or environment.get('MNM_RTS_CONTROLS_ACTIVE') not in ('1', 'selection')
            or environment.get('MNM_NAV_PERFORMANCE_TRACE')
            or environment.get('MNM_CAMPAIGN_AI_SSE2', '1') != '1'):
        return
    environment['MNM_CAMPAIGN_AI_ACTIVE'] = '1'
    if environment.get('MNM_CAMPAIGN_AI_OBSERVE') == '1':
        result = root / 'campaign-ai-result.bin'
        if result.exists() or result.is_symlink():
            raise ValueError('Stale campaign AI result')
        environment['MNM_CAMPAIGN_AI_RESULT'] = 'Z:' + str(result).replace('/', '\\')


def authorize_enemy_task_selection(root, metadata, environment):
    active = 'MNM_ENEMY_TASK_SELECTION_ACTIVE'
    result_key = 'MNM_ENEMY_TASK_SELECTION_RESULT'
    environment.pop(active, None)
    environment.pop(result_key, None)
    if (environment.get('MNM_ENEMY_TASK_SELECTION') != '1'
            or environment.get('MNM_RTS_CONTROLS_ACTIVE') != '1'
            or not metadata.get('resident_world')
            or not metadata.get('native_render')
            or environment.get('MNM_NAV_PERFORMANCE_TRACE')):
        return
    if environment.get('MNM_ENEMY_TASK_SELECTION_OBSERVE') == '1':
        result = root / 'enemy-task-selection.bin'
        if result.exists() or result.is_symlink():
            raise ValueError('Stale enemy task selection result')
        environment[result_key] = 'Z:' + str(result).replace('/', chr(92))
    environment[active] = '1'


def authorize_hostile_candidate(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment, 'MNM_HOSTILE_CANDIDATE', 'hostile-candidate.bin')


def authorize_hostile_preparation(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment, 'MNM_HOSTILE_PREPARATION', 'hostile-preparation.bin')


def authorize_hostile_grouping(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment, 'MNM_HOSTILE_GROUPING', 'hostile-grouping.bin')


def authorize_hostile_winner_save(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment, 'MNM_HOSTILE_WINNER_SAVE', 'hostile-winner-save.bin')


def authorize_hostile_task_replacement(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_HOSTILE_TASK_REPLACEMENT', 'hostile-task-replacement.bin')


def authorize_hostile_target_probes(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_HOSTILE_TARGET_PROBES', 'hostile-target-probes.bin')


def authorize_hostile_task_install(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_HOSTILE_TASK_INSTALL', 'hostile-task-install.bin')


def authorize_hostile_initial_groups(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_HOSTILE_INITIAL_GROUPS', 'hostile-initial-groups.bin')


def authorize_hostile_task_execution(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_HOSTILE_TASK_EXECUTION', 'hostile-task-execution.bin')


def authorize_hostile_task_retirement(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_HOSTILE_TASK_RETIREMENT', 'hostile-task-retirement.bin')


def authorize_creature_memory(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_CREATURE_MEMORY', 'creature-memory.bin')


def authorize_owner_scheduler(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_OWNER_SCHEDULER', 'owner-scheduler.bin')


def authorize_task_target_refresh(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_TASK_TARGET_REFRESH', 'task-target-refresh.bin')


def authorize_spell_readiness(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_SPELL_READINESS', 'spell-readiness.bin')


def authorize_wizard_spell_availability(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_WIZARD_SPELL_AVAILABILITY', 'wizard-spell-availability.bin')


def authorize_kind13_candidate(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_KIND13_CANDIDATE', 'kind13-candidate.bin')


def authorize_source_queues(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_SOURCE_QUEUE_ADMISSION', 'source-queue-admission.bin')
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_SOURCE_MAINTENANCE', 'source-maintenance.bin')


def authorize_friendly_source_formation(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_FRIENDLY_SOURCE_FORMATION', 'friendly-source-formation.bin')


def authorize_friendly_source_proposals(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_FRIENDLY_SOURCE_PROPOSALS', 'friendly-source-proposals.bin')


def authorize_summon_candidate(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_SUMMON_CANDIDATE', 'summon-candidate.bin')


def authorize_summon_lineage(root, metadata, environment):
    environment.pop('MNM_SUMMON_LINEAGE_RESULT', None)
    requested = environment.get('MNM_SUMMON_LINEAGE')
    if requested is None:
        return
    if (requested != '1' or environment.get('MNM_RTS_CONTROLS_ACTIVE') != '1'
            or not metadata.get('resident_world') or not metadata.get('native_render')
            or environment.get('MNM_NAV_PERFORMANCE_TRACE')):
        raise ValueError('Summon lineage needs the resident No-CD full-controls route')
    path = root / 'summon-lineage.bin'
    if path.exists() or path.is_symlink():
        raise ValueError('Stale summon lineage output')
    environment['MNM_SUMMON_LINEAGE_RESULT'] = 'Z:' + str(path).replace('/', chr(92))


def authorize_task_valuation(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_TASK_VALUATION', 'task-valuation.bin')


def authorize_group_task_execution(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_GROUP_TASK_EXECUTION', 'group-task-execution.bin')


def authorize_actor_regional_support(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_ACTOR_REGIONAL_SUPPORT', 'actor-regional-support.bin')


def authorize_owner_snapshot(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_OWNER_SNAPSHOT', 'owner-snapshot.bin')


def authorize_candidate_scoring(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_CANDIDATE_SCORING', 'candidate-scoring.bin')


def authorize_regional_threat_support(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_REGIONAL_THREAT_SUPPORT', 'regional-threat-support.bin')


def authorize_wizard_task_execution(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_WIZARD_TASK_EXECUTION', 'wizard-task-execution.bin')


def authorize_general_queue_candidates(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_GENERAL_QUEUE_CANDIDATES', 'general-queue-candidates.bin')


def authorize_general_queue_evaluator(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_GENERAL_QUEUE_EVALUATOR', 'general-queue-evaluator.bin')


def authorize_friendly_source_commit(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_FRIENDLY_SOURCE_COMMIT', 'friendly-source-commit.bin')


def authorize_wizard_candidate_features(root, metadata, environment):
    for kind in (8, 9):
        _authorize_hostile_stage(root, metadata, environment,
                                 f'MNM_KIND{kind}_FEATURES', f'kind{kind}-features.bin')


def authorize_wizard_probed_candidates(root, metadata, environment):
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_KIND8_CANDIDATE', 'kind8-candidate.bin')
    _authorize_hostile_stage(root, metadata, environment,
                             'MNM_KIND9_CANDIDATE', 'kind9-candidate.bin')


def authorize_hostile_features(root, metadata, environment):
    option = 'MNM_HOSTILE_FEATURES'
    if environment.get('MNM_HOSTILE_CANDIDATE_ACTIVE') != '1':
        environment.pop(option + '_ACTIVE', None)
        environment.pop(option + '_RESULT', None)
        return
    _authorize_hostile_stage(root, metadata, environment, option, 'hostile-features.bin')


def _authorize_hostile_stage(root, metadata, environment, option, filename):
    active = option + '_ACTIVE'
    result_key = option + '_RESULT'
    environment.pop(active, None)
    environment.pop(result_key, None)
    if (environment.get(option) != '1'
            or environment.get('MNM_RTS_CONTROLS_ACTIVE') != '1'
            or not metadata.get('resident_world')
            or not metadata.get('native_render')
            or environment.get('MNM_NAV_PERFORMANCE_TRACE')):
        return
    if environment.get(option + '_OBSERVE') == '1':
        result = root / filename
        if result.exists() or result.is_symlink():
            raise ValueError(f'Stale result for {option}')
        environment[result_key] = 'Z:' + str(result).replace('/', chr(92))
    environment[active] = '1'
