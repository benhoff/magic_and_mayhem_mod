"""Admission for optional passive combat telemetry; no inherited output paths."""

def authorize(root, metadata, environment):
    requested = environment.get('MNM_COMBAT_TRACE_ACTIVE')
    enabled = metadata.get('combat_trace', False)
    if type(enabled) is not bool:
        raise ValueError('Invalid combat trace policy')
    if environment.get('MNM_COMBAT_TRACE') is not None:
        raise ValueError('Combat trace output must be assigned by the launcher')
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
    target = root / 'combat-trace.bin'
    if target.exists() or target.is_symlink():
        raise ValueError('Refusing stale combat trace')
    environment['MNM_COMBAT_TRACE'] = 'Z:' + str(target).replace('/', '\\')
