#!/usr/bin/env python3
"""Launch Magic & Mayhem natively in mnm-native (Wine-free by default; --wine-hosted for legacy PE32)."""
import argparse
import fcntl
import importlib.util
import json
import os
import platform
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

_REAL_SUBPROCESS_RUN = subprocess.run


def _exec_or_run(cmd, env):
    """Replace the launcher process with the native child so SIGTERM/SIGINT reach mnm-native directly.

    Falls back to subprocess.run when mocked in unit tests.
    """
    if subprocess.run is _REAL_SUBPROCESS_RUN:
        sys.stdout.flush()
        sys.stderr.flush()
        os.execvpe(cmd[0], cmd, env)
    return subprocess.run(cmd, env=env).returncode

from directplay_dx6_launch import admit_prefix, check_prefix, install_prefix, prefix_identity, stage
from live_terrain_handoff import (DIRECT as DIRECT_TERRAIN, MODE as TERRAIN_HANDOFF_MODE,
                                  REDCAP_BODY, plan_options)
from control_limit_launch import SELECTION as CONTROL_LIMIT_HOST, selection as control_limit_selection
from minimap_host_launch import selection as minimap_selection, supported_host as minimap_supported_host
from native_only_contract import configure
from native_prefix_template import clone
from primary_ai_launch import MODE as PRIMARY_AI_MODE
from pathfinding_launch import MODE as PATHFINDING_MODE
from terrain_light_session import selection as lighting_selection

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_MUSIC_CATALOG = Path('working/assets/native-cd-audio-20261012')
DEFAULT_CAMPAIGN_SAVES = Path('working/pure-native-saves')
PLAYER_SETUP_MARKER = Path('working/manifests/player-setup.json')
DEFAULT_SCENE_MANIFEST = Path('apps/scene-session/profiles/forest-quick-battle.json')
SCENE_SESSION_MODE = 'MNM_SCENE_SESSION'
SCENE_SESSION_MODES = ('auto', 'full-bypass', 'draw-bypass', 'host', 'off')
NATIVE_BATTLE_MODES = ('spellbook', 'realm', 'standard', 'power', 'veterancy', 'roster')
_MANUAL_SCENE_KEYS = (
    'MNM_LIVE_SCENE_MANIFEST', 'MNM_LIVE_SCENE_FOREST_PRESENT',
    'MNM_LIVE_SCENE_PE32_DRAW_BYPASS', 'MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS',
    'MNM_LIVE_SCENE_COMPARE_FRAMES', 'MNM_LIVE_SCENE_SHADOW',
    'MNM_LIVE_SCENE_TERRAIN_BATCH', 'MNM_LIVE_SCENE_CREATURE_BATCH',
    'MNM_LIVE_SCENE_CELL_CREATURES',
)
_LEGACY_TERRAIN_OVERRIDES = (
    'MNM_LIVE_TERRAIN_QUEUE', 'MNM_NATIVE_TERRAIN_ASSEMBLY',
    'MNM_NATIVE_TERRAIN_DRAW_BYPASS', 'MNM_NATIVE_TERRAIN_ONE_WAY_PLAN',
    'MNM_NATIVE_TERRAIN_BYPASS', 'MNM_LIVE_TERRAIN_WORLD_CAPTURE',
    'MNM_LIVE_TERRAIN_WORLD_ASSEMBLY_SHADOW', 'MNM_LIVE_TERRAIN_WORLD_LAYOUT_SHADOW',
    'MNM_REDCAP_BODY_SHADOW', 'MNM_NATIVE_TERRAIN_APPEND',
)


def scene_manifest_available(root):
    manifest = root / DEFAULT_SCENE_MANIFEST
    return not manifest.is_symlink() and manifest.is_file()


def configure_scene_session(root, environment, requested=None):
    """Select the SceneSession presentation and PE32 bypass profile fail-closed."""
    mode = requested if requested is not None else environment.get(SCENE_SESSION_MODE, 'auto')
    if mode not in SCENE_SESSION_MODES:
        raise ValueError(f'{SCENE_SESSION_MODE} must be one of: ' + ', '.join(SCENE_SESSION_MODES))
    if mode == 'off':
        return 'off'
    supported = sys.platform == 'linux' and sys.byteorder == 'little'
    handoff = environment.get(TERRAIN_HANDOFF_MODE, 'auto')
    if mode == 'auto':
        if any(key in environment for key in _MANUAL_SCENE_KEYS):
            return 'manual'
        if not supported or handoff == '0' or any(key in environment for key in _LEGACY_TERRAIN_OVERRIDES):
            return 'off'
        if not scene_manifest_available(root):
            return 'off'
        mode = 'full-bypass'
    if not supported:
        raise ValueError('SceneSession presentation requires little-endian Linux')
    if handoff == '0':
        raise ValueError(f'SceneSession {mode} requires {TERRAIN_HANDOFF_MODE}=auto')
    for conflict in ('MNM_LIVE_SCENE_SHADOW', 'MNM_LIVE_SCENE_TERRAIN_BATCH', 'MNM_LIVE_SCENE_CREATURE_BATCH'):
        if environment.get(conflict, '') not in ('', '0'):
            raise ValueError(f'SceneSession {mode} conflicts with {conflict}')
    compare = environment.get('MNM_LIVE_SCENE_COMPARE_FRAMES', '')
    if mode in ('draw-bypass', 'full-bypass') and compare not in ('', '0'):
        raise ValueError(f'SceneSession {mode} conflicts with MNM_LIVE_SCENE_COMPARE_FRAMES')
    manifest_text = environment.get('MNM_LIVE_SCENE_MANIFEST', '')
    manifest = Path(manifest_text) if manifest_text else (root / DEFAULT_SCENE_MANIFEST)
    if manifest.is_symlink() or not manifest.is_file():
        raise ValueError('Missing or symlinked SceneSession manifest: ' + str(manifest))
    if environment.get('MNM_LIVE_SCENE_FOREST_PRESENT', '1') != '1':
        raise ValueError(f'SceneSession {mode} conflicts with MNM_LIVE_SCENE_FOREST_PRESENT=0')
    if mode in ('draw-bypass', 'full-bypass') and environment.get('MNM_LIVE_SCENE_PE32_DRAW_BYPASS', '1') != '1':
        raise ValueError(f'SceneSession {mode} conflicts with MNM_LIVE_SCENE_PE32_DRAW_BYPASS=0')
    if mode == 'full-bypass' and environment.get('MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS', '1') != '1':
        raise ValueError('SceneSession full-bypass conflicts with MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS=0')
    environment['MNM_LIVE_SCENE_MANIFEST'] = str(manifest.resolve())
    environment['MNM_LIVE_SCENE_FOREST_PRESENT'] = '1'
    if mode == 'host':
        environment.setdefault('MNM_LIVE_SCENE_PE32_DRAW_BYPASS', '0')
        environment.setdefault('MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS', '0')
    elif mode == 'draw-bypass':
        environment['MNM_LIVE_SCENE_PE32_DRAW_BYPASS'] = '1'
        environment.setdefault('MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS', '0')
    else:
        environment['MNM_LIVE_SCENE_PE32_DRAW_BYPASS'] = '1'
        environment['MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS'] = '1'
        environment.setdefault('MNM_NATIVE_HUD', '1')
    return mode


def default_music_catalog_available(root):
    manifest = root / DEFAULT_MUSIC_CATALOG / 'manifest.json'
    return not manifest.is_symlink() and manifest.is_file()


def _load_save_importer(root):
    spec = importlib.util.spec_from_file_location(
        'mnm_import_original_save', root / 'tools/import-original-save.py'
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def validate_music_dir(music_dir):
    resolved = Path(music_dir).resolve()
    if Path(music_dir).is_symlink() or not resolved.is_dir():
        raise ValueError('Music catalog directory does not exist or is a symlink: ' + str(music_dir))
    manifest = resolved / 'manifest.json'
    if manifest.is_symlink() or not manifest.is_file():
        raise ValueError('Music catalog directory lacks manifest.json: ' + str(resolved))
    return resolved


def resolve_pure_native_assets_root(root, environment):
    """Resolve asset root for Wine-free mnm-native (prefers working/game-clean, falls back to working/game-nocd)."""
    explicit = environment.get('MNM_MENU_GAME_SOURCE')
    if explicit:
        return Path(explicit).resolve()
    clean = (root / 'working/game-clean').resolve()
    nocd = (root / 'working/game-nocd').resolve()
    if (clean / 'Realms/Celtic/Plains/Terrain.spr').is_file():
        return clean
    if (nocd / 'Realms/Celtic/Plains/Terrain.spr').is_file():
        return nocd
    return clean


def run_doctor(root, environment, music_dir=None):
    """Read-only readiness preflight for pure-native campaign/battle launch."""
    source_game = resolve_pure_native_assets_root(root, environment)
    required_assets = {
        'terrain_spr': source_game / 'Realms/Celtic/Plains/Terrain.spr',
        'sounds_ini': source_game / 'Sounds/Sounds.ini',
        'music_cfg': source_game / 'CFG/music.cfg',
        'spells_cfg': source_game / 'CFG/Encrypted/spells.cfg',
    }
    asset_status = {
        name: (not path.is_symlink() and path.is_file())
        for name, path in required_assets.items()
    }
    assets_ok = all(asset_status.values())

    catalog_path = Path(music_dir).resolve() if music_dir is not None else (root / DEFAULT_MUSIC_CATALOG).resolve()
    manifest_ok = not catalog_path.is_symlink() and (catalog_path / 'manifest.json').is_file()
    wav_count = len(list(catalog_path.glob('Track*.wav'))) if manifest_ok else 0

    tools_status = {
        'cmake': shutil.which('cmake') is not None,
        'cxx': (shutil.which('clang++') is not None) or (shutil.which('c++') is not None),
        'python3': shutil.which('python3') is not None,
        'xvfb': shutil.which('Xvfb') is not None,
    }
    tools_ok = tools_status['cmake'] and tools_status['cxx'] and tools_status['python3']

    qt_shell_candidates = [
        root / 'working/build/qt-shell/mnm-qt-shell',
        root / 'working/qt-shell/mnm-qt-shell',
    ]
    qt_shell_built = any(p.is_file() for p in qt_shell_candidates)
    mnm_native_candidates = [
        root / 'working/build/qt-shell/mnm-native',
        root / 'working/qt-shell/mnm-native',
    ]
    mnm_native_built = any(p.is_file() for p in mnm_native_candidates)

    display_env = {
        'DISPLAY': bool(environment.get('DISPLAY')),
        'WAYLAND_DISPLAY': bool(environment.get('WAYLAND_DISPLAY')),
        'QT_QPA_PLATFORM': environment.get('QT_QPA_PLATFORM', ''),
    }
    saves_dir = root / DEFAULT_CAMPAIGN_SAVES
    save_count = (
        sum(1 for p in saves_dir.glob('*.json') if p.name != 'preferences.json' and not p.is_symlink())
        if saves_dir.is_dir() else 0
    )

    remediation = []
    if not assets_ok:
        remediation.append('Prepare game assets (no Wine or No-CD needed): ./tools/prepare-working.sh --player')
    if not tools_status['cmake']:
        remediation.append('Install cmake to build/run mnm-native')
    if not tools_status['cxx']:
        remediation.append('Install clang++ or a C++17 compiler')
    if not manifest_ok:
        remediation.append(
            f'Optional CD music tracks absent at {catalog_path}; pure-native will use silent music fallback'
        )

    return {
        'schema': 1,
        'default_mode': 'pure-native',
        'wine_required': False,
        'pure_native_ready': bool(assets_ok and tools_ok),
        'assets_root': str(source_game),
        'assets': asset_status,
        'music_catalog': {
            'path': str(catalog_path),
            'present': manifest_ok,
            'track_wavs': wav_count,
        },
        'tools': tools_status,
        'mnm_native_prebuilt': mnm_native_built,
        'qt_shell_prebuilt': qt_shell_built,
        'display': display_env,
        'campaign_saves': {
            'path': str(saves_dir),
            'slots': save_count,
        },
        'remediation': remediation,
    }


def player_setup_active(root, environment):
    if environment.get('MNM_VERIFY_ORIGINALS') == '1':
        return False
    marker = root / PLAYER_SETUP_MARKER
    if marker.is_symlink() or not marker.is_file():
        return False
    try:
        raw = marker.read_text()
        if not isinstance(raw, str):
            return False
        data = json.loads(raw)
    except (OSError, ValueError):
        return False
    return isinstance(data, dict) and data.get('schema') == 1 and data.get('mode') == 'player'


def launch_source_identity(root):
    """Checkout identity at launch; the host executable has its own exact hash."""
    revision = subprocess.check_output(['git', '-C', str(root), 'rev-parse', 'HEAD'], text=True).strip()
    dirty = subprocess.run(['git', '-C', str(root), 'diff', '--quiet', 'HEAD'], check=False).returncode != 0
    return revision, str(dirty).lower()


def player_settings(root):
    """Read optional checkout-local defaults without moving player data."""
    path = root / 'working/native-player/launch.json'
    if path.is_symlink() or not path.resolve().is_relative_to(root / 'working'):
        raise ValueError('Player settings must be owned under working/: ' + str(path))
    try:
        with path.open('rb') as source:
            data = source.read(8193)
    except FileNotFoundError:
        return {}
    if len(data) > 8192:
        raise ValueError('Player settings exceed 8 KiB: ' + str(path))
    try:
        settings = json.loads(data)
    except ValueError as error:
        raise ValueError('Invalid player settings: ' + str(path)) from error
    if (not isinstance(settings, dict) or type(settings.get('schema')) is not int
            or settings['schema'] != 1 or set(settings) - {'schema', 'prefix', 'save_store'}):
        raise ValueError('Unsupported player settings: ' + str(path))
    for key in ('prefix', 'save_store'):
        if key in settings and (not isinstance(settings[key], str) or not settings[key].strip()):
            raise ValueError('Invalid player setting: ' + key)
    return settings


def owned_prefix(prefix):
    marker = prefix / '.mnm-directplay-dx6.json'
    if marker.is_symlink() or not marker.is_file() or json.loads(marker.read_text()) != prefix_identity(prefix):
        raise ValueError('Prefix lacks matching native-session ownership: ' + str(prefix))
    check_prefix(prefix)


def prefix_path(root, value):
    path = value if value.is_absolute() else root / value
    resolved = path.resolve()
    working = root / 'working'
    if not resolved.is_relative_to(working) or resolved == working:
        raise ValueError('Use a dedicated prefix below this checkout\'s working/ directory')
    if any(p.is_symlink() for p in (path, *path.parents) if p != root and root in p.parents):
        raise ValueError('Prefix paths must not traverse symlinks')
    return resolved


def prepare_prefix(root, prefix, template, environment):
    if prefix.exists():
        if template is not None:
            raise ValueError('--prefix-template requires a new destination prefix')
        owned_prefix(prefix)
        return
    verify_manifest = not player_setup_active(root, environment)
    if verify_manifest:
        subprocess.run([str(root / 'tools/original-manifest.sh'), 'verify'], check=True)
    try:
        if template is not None:
            clone(template, prefix, environment)
        else:
            parent = root / 'working/native-player/bootstrap'
            parent.mkdir(parents=True, exist_ok=True)
            output = Path(tempfile.mkdtemp(prefix='run-', dir=parent))
            (output / '.retain').write_text('Native player prefix initialization; retain inputs, backups and failures.\n')
            (output / 'game').mkdir()
            # This physical manifest is required input to the existing DirectPlay installer.
            # Its exact profile and original/replaced DLL hashes remain checked there.
            metadata = {'directplay_dx6': stage(output)}
            admit_prefix(output, metadata, prefix)
            install_prefix(output, metadata, dict(environment, WINEPREFIX=str(prefix)))
        owned_prefix(prefix)
    finally:
        if verify_manifest:
            subprocess.run([str(root / 'tools/original-manifest.sh'), 'verify'], check=True)


def main(argv=None, root=ROOT):
    parser = argparse.ArgumentParser(description=__doc__, epilog=(
        'Default launch runs the Wine-free pure-native mnm-native campaign shell directly '
        '(Main Menu -> Realm Viewer -> Campaign/Quick Battle/Multiplayer/Grimoire/Replay Viewer) '
        'using prepared game assets under working/game-clean (or working/game-nocd). '
        'Pass --wine-hosted (or --legacy-wine) to run the legacy Wine-hosted PE32 simulation '
        'with our native Qt/OpenGL renderer and SceneSession bypass options. '
        'Use ./run-x86.sh --original-renderer for the original 1998 Wine renderer.'))
    parser.add_argument('--wine-hosted', '--legacy-wine', dest='wine_hosted',
                        action='store_true',
                        help='Opt in to the legacy Wine-hosted PE32 simulation + native Qt/OpenGL renderer '
                             '(requires Wine and a pinned No-CD installation)')
    parser.add_argument('--prefix', type=Path,
                        help='Dedicated owned Wine prefix (with --wine-hosted; defaults to working/native-player/wineprefix)')
    parser.add_argument('--output-owner', type=Path,
                        help='New explicitly assigned ownership directory under working/ (with --wine-hosted)')
    parser.add_argument('--prefix-template', type=Path,
                        help='Optional stopped, admitted Wine prefix to clone on first launch (with --wine-hosted)')
    parser.add_argument('--world-delivery', choices=('auto', 'synchronous', 'independent'), default='auto',
                        help='World delivery (with --wine-hosted): auto selects independent rendering on Linux ARM64; '
                             'synchronous retains the original launch policy')
    parser.add_argument('--scene-session', choices=SCENE_SESSION_MODES, default=None,
                        help='SceneSession presentation profile (with --wine-hosted): auto enables full PE32 '
                             'draw+producer bypass on eligible little-endian Linux launches; off keeps the legacy resident path')
    parser.add_argument('--pure-native', action='store_true',
                        help='Launch a standalone pure-native playable battle directly in mnm-native without Wine '
                             '(defaults to roster mode; combine with --native-battle to choose mode)')
    parser.add_argument('--pure-native-campaign', '--campaign', dest='pure_native_campaign',
                        action='store_true',
                        help='Launch the pure-native campaign shell in mnm-native without Wine '
                             '(this is the default when no other mode flag is given)')
    parser.add_argument('--native-tutorial', '--tutorial', dest='native_tutorial',
                        action='store_true',
                        help='Launch the pure-native Celtic Region 9 interactive Tutorial with Hermes without Wine')
    parser.add_argument('--native-replay', '--replay', dest='native_replay', type=Path, default=None,
                        help='Play back a saved MNMREP01 battle replay (.mnr) directly in mnm-native without Wine')
    parser.add_argument('--campaign-saves', type=Path, default=None,
                        help='Directory for pure-native campaign JSON saves (with default campaign launch or --import-sav)')
    parser.add_argument('--import-sav', type=Path, default=None,
                        help='Import an original 1998 No-CD .sav/.vas campaign save into a pure-native JSON slot '
                             '(standalone, or combine with --campaign to import and launch)')
    parser.add_argument('--import-slot', default=None,
                        help='Optional output slot name for --import-sav')
    parser.add_argument('--strip-active-battle', action='store_true',
                        help='Allow --import-sav to strip mid-battle PE32 state and import campaign progress only')
    parser.add_argument('--spellbook', action='store_true',
                        help='Shortcut for --native-battle spellbook (full Stage S5+S6 23-species spellbook battle)')
    parser.add_argument('--music-dir', type=Path, default=None,
                        help='Prepared CD audio catalog directory containing manifest.json')
    parser.add_argument('--doctor', action='store_true',
                        help='Check pure-native assets, CD music catalog, toolchain, and display readiness without launching')
    parser.add_argument('--json', dest='json_output', action='store_true',
                        help='Emit machine-readable JSON for --doctor or standalone --import-sav')
    parser.add_argument('--native-battle', choices=NATIVE_BATTLE_MODES, default=None,
                        help='Launch a pure-native playable battle directly without Wine '
                             '(spellbook, realm, standard, power, veterancy, or roster)')
    parser.add_argument('--battle-realm', default=None,
                        help='Launch a pure-native full-realm battle without Wine '
                             '(e.g. Celtic/Forest/CFsec01 or CFsec01)')
    parser.add_argument('--battle-species', default=None,
                        help='Summon species roster for --battle-realm (e.g. all or 1,5,19,21)')
    parser.add_argument('--no-battle-audio', action='store_true',
                        help='Disable native WAV sound effects in pure-native mode')
    parser.add_argument('--battle-seed', type=int, default=None,
                        help='Random seed for --pure-native / --native-battle (default: 17)')
    parser.add_argument('--battle-commander', action='store_true',
                        help='Enable multi-unit commander controls in --pure-native / --native-battle')
    parser.add_argument('--battle-save', type=Path, default=None,
                        help='Saved .mnw battle checkpoint to load in --pure-native / --native-battle')
    parser.add_argument('arguments', nargs=argparse.REMAINDER,
                        help='Optional .mnr replay file, or additional presentation options after --, e.g. -- --fullscreen')
    args = parser.parse_args(argv)
    had_dash_dash = args.arguments[:1] == ['--']
    extra = list(args.arguments[1:] if had_dash_dash else args.arguments)
    try:
        if (not had_dash_dash and extra and not extra[0].startswith('-')
                and extra[0].lower().endswith('.mnr')):
            if args.native_replay is not None:
                raise ValueError('Cannot specify both --replay and a positional .mnr replay file')
            args.native_replay = Path(extra.pop(0))
            if extra[:1] == ['--']:
                extra = extra[1:]
        if args.doctor:
            report = run_doctor(root, os.environ, music_dir=args.music_dir)
            if args.json_output:
                print(json.dumps(report, indent=2))
            else:
                status = 'READY' if report['pure_native_ready'] else 'MISSING PREREQUISITES'
                print(f"Magic & Mayhem pure-native doctor: {status} (default mode: pure-native, Wine not required)")
                print(f"  Assets ({report['assets_root']}): "
                      + ', '.join(f"{k}={'ok' if v else 'missing'}" for k, v in report['assets'].items()))
                mc = report['music_catalog']
                print(f"  CD Music ({mc['path']}): "
                      + (f"ok ({mc['track_wavs']} Track*.wav)" if mc['present'] else 'absent (silent fallback)'))
                print("  Tools: "
                      + ', '.join(f"{k}={'ok' if v else 'missing'}" for k, v in report['tools'].items()))
                print(f"  Binary: mnm-native={'built' if report['mnm_native_prebuilt'] else 'builds on first launch'}")
                print(f"  Campaign saves ({report['campaign_saves']['path']}): "
                      f"{report['campaign_saves']['slots']} slot(s)")
                for note in report['remediation']:
                    print('  Hint: ' + note)
            return 0 if report['pure_native_ready'] else 1

        if args.spellbook:
            if args.native_battle is not None and args.native_battle != 'spellbook':
                raise ValueError('--spellbook conflicts with --native-battle ' + args.native_battle)
            args.native_battle = 'spellbook'

        has_wine_only_flags = (
            args.prefix is not None or args.prefix_template is not None
            or args.output_owner is not None or args.scene_session is not None
            or args.world_delivery != 'auto'
        )
        has_single_battle_flags = (
            args.pure_native or args.native_battle is not None or args.battle_realm is not None
        )
        has_battle_detail_flags = (
            args.battle_seed is not None or args.battle_commander
            or args.battle_save is not None or args.battle_species is not None
        )

        if args.import_sav is not None:
            if (args.wine_hosted or has_single_battle_flags
                    or args.native_replay is not None or args.native_tutorial):
                raise ValueError('--import-sav cannot be combined with --wine-hosted, single-battle, tutorial, or replay flags')
            if has_wine_only_flags or has_battle_detail_flags:
                raise ValueError('--import-sav cannot be combined with Wine or single-battle options')
            importer = _load_save_importer(root)
            save_dest = (args.campaign_saves.resolve() if args.campaign_saves is not None
                         else (root / DEFAULT_CAMPAIGN_SAVES))
            out_path, payload = importer.import_save_file(
                args.import_sav,
                save_dest,
                slot_name=args.import_slot,
                strip_active_battle=args.strip_active_battle,
            )
            if not args.pure_native_campaign:
                summary = {
                    'imported_save': str(out_path),
                    'wizard_name': payload['wizard_name'],
                    'active_realm': payload['active_realm'],
                    'experience_points': payload['experience_points'],
                    'controlled_regions': payload['imported_from']['controlled_regions'],
                    'total_regions': payload['imported_from']['total_regions'],
                }
                if args.json_output:
                    print(json.dumps(summary, indent=2))
                else:
                    print(
                        f"Imported original save '{payload['wizard_name']}' "
                        f"({payload['imported_from']['realm']}, "
                        f"{summary['controlled_regions']}/{summary['total_regions']} regions) -> {out_path}",
                        flush=True,
                    )
                return 0
            if args.campaign_saves is None:
                args.campaign_saves = save_dest
        elif args.import_slot is not None or args.strip_active_battle:
            raise ValueError('--import-slot and --strip-active-battle require --import-sav')

        if args.json_output:
            raise ValueError('--json requires --doctor or standalone --import-sav')

        validated_music_dir = validate_music_dir(args.music_dir) if args.music_dir is not None else None

        if args.wine_hosted:
            if (args.pure_native_campaign or args.native_tutorial or has_single_battle_flags
                    or args.native_replay is not None or args.campaign_saves is not None
                    or has_battle_detail_flags or args.no_battle_audio):
                raise ValueError('--wine-hosted cannot be combined with pure-native mode or battle/campaign flags')
        else:
            if has_wine_only_flags:
                raise ValueError('Wine-hosted options (--prefix, --prefix-template, --output-owner, '
                                 '--scene-session, --world-delivery) require --wine-hosted')

        # Default mode (when not --wine-hosted, not --native-replay, not --native-tutorial,
        # and not single-battle) is the Wine-free pure-native campaign shell in mnm-native.
        launch_pure_native_campaign = (
            not args.wine_hosted and (
                args.pure_native_campaign
                or (not has_single_battle_flags and args.native_replay is None and not args.native_tutorial)
            )
        )

        def require_pure_native_assets():
            if shutil.which('cmake') is None:
                raise ValueError('Missing required programs: cmake')
            source_game = resolve_pure_native_assets_root(root, os.environ)
            if not source_game.is_relative_to(root / 'working'):
                from check_inputs import paths
                if paths(root).get('game') != source_game:
                    raise ValueError('Native game source must be owned or a verified shared input')
            if not (source_game / 'Realms/Celtic/Plains/Terrain.spr').is_file():
                raise ValueError('Prepare game assets with ./tools/prepare-working.sh --player '
                                 '(or ./tools/prepare-working.sh) first')
            return source_game

        if launch_pure_native_campaign:
            if (has_single_battle_flags or args.native_replay is not None
                    or args.native_tutorial or has_battle_detail_flags):
                raise ValueError('--pure-native-campaign cannot be combined with single-battle, tutorial, or replay flags '
                                 '(--pure-native, --native-battle, --native-tutorial, --native-replay, --battle-realm, '
                                 '--battle-seed, --battle-save, --battle-species, --battle-commander)')
            source_game = require_pure_native_assets()
            campaign_cmd = [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-campaign',
                '--battle-assets', str(source_game),
            ]
            if args.campaign_saves is not None:
                campaign_cmd += ['--campaign-saves', str(args.campaign_saves.resolve())]
            if args.no_battle_audio:
                campaign_cmd.append('--no-battle-audio')
            campaign_cmd.extend(extra)
            campaign_env = dict(os.environ)
            if validated_music_dir is not None:
                campaign_env['MNM_MUSIC_CATALOG'] = str(validated_music_dir)
            print('Magic & Mayhem pure-native shell (mnm-native, zero Wine: '
                  'Campaign, Quick Battle, Multiplayer, Grimoire, Replay Viewer).\n'
                  'Assets: ' + str(source_game), flush=True)
            return _exec_or_run(campaign_cmd, campaign_env)
        if args.campaign_saves is not None:
            raise ValueError('--campaign-saves requires the pure-native campaign shell or --import-sav')
        if args.native_tutorial:
            if has_single_battle_flags or args.native_replay is not None or has_battle_detail_flags:
                raise ValueError('--native-tutorial cannot be combined with single-battle or replay flags')
            source_game = require_pure_native_assets()
            tutorial_cmd = [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-tutorial',
                '--battle-assets', str(source_game),
            ]
            if args.no_battle_audio:
                tutorial_cmd.append('--no-battle-audio')
            tutorial_cmd.extend(extra)
            tutorial_env = dict(os.environ)
            if validated_music_dir is not None:
                tutorial_env['MNM_MUSIC_CATALOG'] = str(validated_music_dir)
            print('Pure-native Celtic Region 9 interactive Tutorial with Hermes (mnm-native, zero Wine).\n'
                  'Assets: ' + str(source_game), flush=True)
            return _exec_or_run(tutorial_cmd, tutorial_env)
        if args.native_replay is not None:
            if has_single_battle_flags or has_battle_detail_flags:
                raise ValueError('--native-replay cannot be combined with single-battle flags')
            source_game = require_pure_native_assets()
            replay_cmd = [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-replay', str(args.native_replay.resolve()),
                '--battle-assets', str(source_game),
            ]
            if args.no_battle_audio:
                replay_cmd.append('--no-battle-audio')
            replay_cmd.extend(extra)
            replay_env = dict(os.environ)
            if validated_music_dir is not None:
                replay_env['MNM_MUSIC_CATALOG'] = str(validated_music_dir)
            print('Pure-native battle replay (mnm-native, zero Wine).\n'
                  'Replay: ' + str(args.native_replay.resolve()), flush=True)
            return _exec_or_run(replay_cmd, replay_env)
        if has_single_battle_flags:
            mode = args.native_battle or ('realm' if args.battle_realm is not None else 'roster')
            if args.battle_seed is not None and (args.battle_seed < 0 or args.battle_seed > 0xFFFFFFFF):
                raise ValueError('--battle-seed must be an unsigned 32-bit integer')
            source_game = require_pure_native_assets()
            battle_cmd = [
                str(root / 'tools/run-qt-shell.sh'),
                '--native-battle', mode,
                '--battle-assets', str(source_game),
            ]
            if args.battle_realm is not None:
                battle_cmd += ['--battle-realm', args.battle_realm]
            if args.battle_species is not None:
                battle_cmd += ['--battle-species', args.battle_species]
            if args.no_battle_audio:
                battle_cmd.append('--no-battle-audio')
            if args.battle_seed is not None:
                battle_cmd += ['--battle-seed', str(args.battle_seed)]
            if args.battle_commander:
                battle_cmd.append('--battle-commander')
            if args.battle_save is not None:
                battle_cmd += ['--battle-save', str(args.battle_save.resolve())]
            battle_cmd.extend(extra)
            battle_env = dict(os.environ)
            if validated_music_dir is not None:
                battle_env['MNM_MUSIC_CATALOG'] = str(validated_music_dir)
            realm_note = (' [' + args.battle_realm + ']') if args.battle_realm else ''
            print('Pure-native battle mode: ' + mode + realm_note +
                  ' (zero Wine, zero intro video, direct EncounterScene -> SceneSession -> GlViewport).\n'
                  'Assets: ' + str(source_game), flush=True)
            return _exec_or_run(battle_cmd, battle_env)
        if validated_music_dir is not None and not any(
            arg == '--music-assets' or arg.startswith('--music-assets=') for arg in extra
        ):
            extra = [*extra, '--music-assets', str(validated_music_dir)]
        settings = player_settings(root)
        if args.world_delivery == 'synchronous' and '--independent-world' in extra:
            raise ValueError('--world-delivery synchronous conflicts with --independent-world')
        linux_arm = sys.platform == 'linux' and platform.machine() == 'aarch64'
        independent = args.world_delivery == 'independent' or (args.world_delivery == 'auto' and linux_arm)
        if independent and '--independent-world' not in extra:
            extra = [*extra, '--independent-world']
        environment = configure(os.environ, extra)
        explicit_music = any(
            arg in ('--native-music', '--no-native-music', '--music-assets')
            or arg.startswith('--music-assets=')
            for arg in extra
        )
        music_notice = None
        if not explicit_music and not default_music_catalog_available(root):
            extra = [*extra, '--no-native-music']
            music_notice = (
                'Native CD music catalog not found at '
                + str(DEFAULT_MUSIC_CATALOG)
                + '; launching with --no-native-music.'
            )
        environment.setdefault('MNM_PERFORMANCE_RECORDING', '1')
        environment.setdefault('MNM_PERFORMANCE_DATABASE', str(root / 'working/performance/incidents.sqlite3'))
        revision, dirty = launch_source_identity(root)
        environment['MNM_PERFORMANCE_LAUNCH_REVISION'] = revision
        environment['MNM_PERFORMANCE_LAUNCH_DIRTY'] = dirty
        # The player enters the game immediately; direct shell use stays manual.
        environment.setdefault('MNM_AUTO_LAUNCH', '1')
        # Default only the two selection conveniences. The wider RTS shortcut
        # pack remains explicit (1); 0 preserves the original selection policy.
        environment.setdefault('MNM_RTS_CONTROLS', 'selection')
        from rts_controls_launch import enabled_from_environment
        enabled_from_environment(environment)
        if 'save_store' in settings and 'MNM_MENU_SAVE_STORE' not in environment:
            # Use the same owned-working-directory rules as the player prefix.
            environment['MNM_MENU_SAVE_STORE'] = str(prefix_path(root, Path(settings['save_store'])))
        if linux_arm and '--independent-world' in extra:
            environment.setdefault('MNM_CAMPAIGN_PACER_DEADLINE', 'auto')
            environment.setdefault(PRIMARY_AI_MODE, 'auto')
            environment.setdefault(PATHFINDING_MODE, 'auto')
            # Replay lists omit native surface writes between World subqueues.
            # Preserve the completed World for presentations between updates.
            environment.setdefault('MNM_WORLD_IMAGE_REUSE', '1')
            # Moving native UI/occlusion must use this World's completed UI,
            # rather than presenting the preceding generation's literal pixels.
            environment.setdefault('MNM_WORLD_FIRST_SEAL_BASELINE', '1')
        environment.setdefault(CONTROL_LIMIT_HOST, 'auto')
        control_limit_selection(environment)
        environment.setdefault('MNM_TERRAIN_LIGHTING', 'native')
        lighting, capture = lighting_selection(environment)
        if linux_arm and sys.byteorder == 'little' and lighting == 'native' and capture == 'none':
            environment.setdefault('MNM_TERRAIN_LIGHT_DELTA', '1')
        if minimap_supported_host() and environment.get('MNM_MINIMAP_BATCH_STORES', '1') == '1':
            environment.setdefault('MNM_MINIMAP_HOST', 'compose')
        minimap = minimap_selection(environment)
        environment.setdefault(TERRAIN_HANDOFF_MODE, 'auto')
        if sys.platform == 'linux' and sys.byteorder == 'little':
            environment.setdefault(REDCAP_BODY, 'auto')
        environment.setdefault(DIRECT_TERRAIN, 'auto')
        plan_options(environment, resident_world=True)
        scene_mode = configure_scene_session(root, environment, args.scene_session)
        if environment.get('MNM_MENU_DIRECTPLAY_DX6', '1') != '1':
            raise ValueError('Native player launch requires MNM_MENU_DIRECTPLAY_DX6=1')
        environment['MNM_MENU_DIRECTPLAY_DX6'] = '1'
        owner_output=args.output_owner.resolve() if args.output_owner is not None else None
        if owner_output is not None and (not owner_output.is_relative_to(root/'working') or args.output_owner.is_symlink() or owner_output.exists()):
            raise ValueError('Require a new explicit ownership directory under working/')
        prefix = prefix_path(root, args.prefix if args.prefix is not None else
                             Path(settings.get('prefix', 'working/native-player/wineprefix')))
        if prefix.exists():
            if args.prefix_template is not None:
                raise ValueError('--prefix-template requires a new destination prefix')
            owned_prefix(prefix)
        required = ['wine', 'wineserver', 'Xvfb', 'cmake']
        if not prefix.exists() and args.prefix_template is None:
            required += ['wineboot', '7z']
        missing = [name for name in required if shutil.which(name) is None]
        if missing:
            raise ValueError('Missing required programs: ' + ', '.join(missing))
        source_game=Path(environment.get('MNM_MENU_GAME_SOURCE',root/'working/game-nocd')).resolve()
        if not source_game.is_relative_to(root/'working'):
            from check_inputs import paths
            if paths(root).get('game')!=source_game:
                raise ValueError('Native game source must be owned or a verified shared input')
        if not (source_game/'Chaos.exe').is_file():
            raise ValueError('Prepare the working installation with tools/prepare-working.sh --player (or tools/prepare-working.sh) first')
        prefix.parent.mkdir(parents=True, exist_ok=True)
        lock = prefix.with_name(prefix.name + '.native-player.lock')
        if lock.is_symlink():
            raise ValueError('Refusing a symlinked player prefix lock')
        with lock.open('a') as lease:
            try:
                fcntl.flock(lease, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise ValueError('Another native player launch owns this prefix') from None
            # Never kill another user of a prefix or copy a running template.
            if prefix.exists():
                subprocess.run(['wineserver', '-w'], env=dict(environment, WINEPREFIX=str(prefix)),
                               check=True, timeout=5)
            previous = os.environ.get('MNM_MENU_DIRECTPLAY_DX6')
            os.environ['MNM_MENU_DIRECTPLAY_DX6'] = '1'
            try:
                prepare_prefix(root, prefix, args.prefix_template, environment)
            finally:
                if previous is None:
                    os.environ.pop('MNM_MENU_DIRECTPLAY_DX6', None)
                else:
                    os.environ['MNM_MENU_DIRECTPLAY_DX6'] = previous
            if music_notice:
                print(music_notice, flush=True)
            scene_label = {
                'full-bypass': 'SceneSession (full PE32 draw+producer bypass)',
                'draw-bypass': 'SceneSession (PE32 draw-consumer bypass)',
                'host': 'SceneSession (host-side bypass)',
                'manual': 'SceneSession (manual MNM_LIVE_SCENE_* environment)',
                'off': 'legacy resident World',
            }[scene_mode]
            print('Native renderer required; original renderer fallback disabled.\n'
                  'Scene renderer: ' + scene_label + '.\n'
                  'Terrain lighting: ' + lighting + '.\n'
                  'Minimap: ' + ('PE32' if minimap == 'off' else 'native host (' + minimap + ')') + '.\n'
                  'World delivery: ' + ('independent' if '--independent-world' in extra else 'synchronous') + '.\n'
                  'Wine runs the original simulation. Prefix: ' + str(prefix), flush=True)
            return subprocess.run([sys.executable, '-B', str(root / 'tools/run-native-owned.py'),
                                   '--native-only', '--prefix', str(prefix),
                                   *(['--output',str(owner_output)] if owner_output is not None else []), '--', *extra],
                                  env=environment).returncode
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print('Native launch refused: ' + str(error), file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == '__main__':
    raise SystemExit(main())
