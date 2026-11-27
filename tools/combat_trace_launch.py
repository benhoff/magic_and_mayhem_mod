"""Admission for optional passive combat telemetry; no inherited output paths."""
from combat_approach_launch import HANDOFF_ENV

def authorize(root, metadata, environment):
    requested = environment.get('MNM_COMBAT_TRACE_ACTIVE')
    enabled = metadata.get('combat_trace', False)
    if type(enabled) is not bool:
        raise ValueError('Invalid combat trace policy')
    if any(environment.get(key) is not None for key in ('MNM_COMBAT_TRACE','MNM_COMBAT_DISCOVERY','MNM_COMBAT_CONTEXT','MNM_COMBAT_GEOMETRY','MNM_COMBAT_DECISIONS','MNM_COMBAT_SEARCH','MNM_COMBAT_SEARCH_WORLD','MNM_COMBAT_LIVE','MNM_COMBAT_LIVE_WORLD','MNM_ORDINARY_MOVE_TRACE','MNM_ORDINARY_SEARCH_TRACE')):
        raise ValueError('Combat trace output must be assigned by the launcher')
    geometry = environment.get('MNM_COMBAT_GEOMETRY_ACTIVE')
    if geometry not in (None, '1') or (geometry is not None and not enabled):
        raise ValueError('Combat geometry requires an explicitly staged combat trace')
    decisions = environment.get('MNM_COMBAT_DECISIONS_ACTIVE')
    if decisions not in (None, '1') or (decisions is not None and not enabled):
        raise ValueError('Combat decision tracing requires a staged combat trace')
    search=environment.get('MNM_COMBAT_SEARCH_ACTIVE');slot=environment.get('MNM_COMBAT_SEARCH_SLOT')
    if search not in(None,'1')or (search=='1'and(decisions!='1'or slot is None))or(search is None and slot is not None):raise ValueError('Search tracing requires decision tracing and one explicit slot')
    if search=='1'and(not slot or any(c not in '0123456789'for c in slot)or not 0<=int(slot)<256):raise ValueError('Invalid search slot')
    live=environment.get('MNM_COMBAT_LIVE_ACTIVE');live_slot=environment.get('MNM_COMBAT_LIVE_SLOT')
    if live not in(None,'1')or(live=='1'and(not enabled or live_slot is None))or(live is None and live_slot is not None):raise ValueError('Live observation requires staged tracing and one explicit slot')
    if live=='1':
        if not live_slot or any(c not in '0123456789'for c in live_slot)or len(live_slot)>3 or not 0<=int(live_slot)<256:raise ValueError('Invalid live slot')
        policy = metadata.get('combat_approach') or {}
        shared = bool(policy) and environment.get(HANDOFF_ENV) == ('2' if policy.get('automatic') else '1')
        shared_yield = shared and policy.get('automatic') and metadata.get('crowd_navigation')
        if (metadata.get('rts_controls') is not True or (metadata.get('crowd_yield') and not shared_yield)
                or metadata.get('navigation_performance') or (metadata.get('crowd_navigation') and not shared)):
            raise ValueError('Live observation requires RTS identity tracking and guarded crowd handoff when spreading moves')
    move_shadow = environment.get('MNM_ORDINARY_MOVE_SHADOW')
    if move_shadow not in (None, '1') or (move_shadow == '1' and
            (live != '1' or metadata.get('crowd_navigation') or metadata.get('combat_approach'))):
        raise ValueError('Ordinary Move shadow requires live observation without shared order producers')
    ordinary_search = environment.get('MNM_ORDINARY_SEARCH')
    if ordinary_search not in (None, '1') or (ordinary_search == '1' and
            (move_shadow != '1' or search is not None or decisions is not None)):
        raise ValueError('Ordinary search requires the Move shadow and exclusive search probes')
    continuation = environment.get('MNM_ORDINARY_CONTINUATION')
    if continuation not in (None, '1') or (continuation == '1' and ordinary_search != '1'):
        raise ValueError('Ordinary continuation requires the exclusive ordinary search observer')
    if not enabled:
        if requested is not None:
            raise ValueError('Combat trace was not staged')
        return
    passive = (metadata.get('original_gameplay') is True
               and metadata.get('origin') == 'menu_observation_only'
               and metadata.get('native_render') is False and metadata.get('native_draw') is False
               and not metadata.get('resident_world', False) and not metadata.get('rts_controls', False))
    native = (metadata.get('original_gameplay') is False
              and metadata.get('origin') == 'menu_action_bridge'
              and metadata.get('native_render') is True and metadata.get('native_draw') is True
              and metadata.get('resident_world') is True)
    if requested != '1' or metadata.get('campaign_observe') is not True or not (passive or native):
        raise ValueError('Combat trace requires a staged passive original or resident native profile')
    outputs = {'MNM_COMBAT_TRACE':'combat-trace.bin','MNM_COMBAT_DISCOVERY':'combat-discovery.bin',
               'MNM_COMBAT_CONTEXT':'combat-context.bin'}
    if geometry == '1':outputs['MNM_COMBAT_GEOMETRY'] = 'combat-geometry.bin'
    if decisions == '1':outputs['MNM_COMBAT_DECISIONS'] = 'combat-decisions.bin'
    if search=='1':outputs.update(MNM_COMBAT_SEARCH='combat-search.bin',MNM_COMBAT_SEARCH_WORLD='combat-search-world.bin')
    if live=='1':outputs.update(MNM_COMBAT_LIVE='combat-live.bin',MNM_COMBAT_LIVE_WORLD='combat-live-world.bin')
    if move_shadow == '1':outputs['MNM_ORDINARY_MOVE_TRACE'] = 'ordinary-move-shadow.bin'
    if ordinary_search == '1':outputs['MNM_ORDINARY_SEARCH_TRACE'] = 'ordinary-search.bin'
    for name in outputs.values():
        target = root / name
        if target.exists() or target.is_symlink():raise ValueError('Refusing stale combat observation')
    for key,name in outputs.items():environment[key] = 'Z:' + str(root / name).replace('/', '\\')
