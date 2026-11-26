"""Authorize a bounded disposable palette cache for native player sessions."""
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ORIGINAL = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'


def authorize(root, metadata, environment, *, project=ROOT):
    for name in ('MNM_PALETTE_CACHE_FILE', 'MNM_PALETTE_CACHE_ID'):
        environment.pop(name, None)
    policy = environment.get('MNM_PALETTE_CACHE_PERSIST', '1')
    if policy not in ('0', '1'):
        raise ValueError('MNM_PALETTE_CACHE_PERSIST must be 0 or 1')
    if (policy == '0' or 'MNM_PALETTE_CACHE_BASELINE' in environment
            or environment.get('MNM_NATIVE_ONLY') != '1'):
        return False
    if (metadata.get('origin') != 'menu_action_bridge' or metadata.get('native_draw') is not True
            or metadata.get('native_render') is not True):
        return False
    # The game runner verifies this adapter before calling us. Bind the disk
    # format to its exact bytes and the original build, including all keys/math.
    dll = Path(root)/'game/MnmMenu.dll'
    digest = hashlib.sha256(dll.read_bytes()).hexdigest()
    if digest != metadata.get('dll_sha256'):
        raise ValueError('Palette cache adapter hash differs')
    staged = bytes.fromhex(metadata['staged_sha256'])
    if len(staged) != 32:
        raise ValueError('Palette cache executable identity differs')
    epoch = hashlib.sha256(b'MNMPLC01'+bytes.fromhex(ORIGINAL)+staged+bytes.fromhex(digest)).hexdigest()
    # The owned Wine boundary exposes only its session and persistent prefix
    # for writing. Keep the cache there without adding a shared writable mount.
    prefix = Path(environment.get('WINEPREFIX', ''))
    if (not prefix.is_absolute() or prefix.is_symlink() or not prefix.is_dir()
            or not prefix.resolve().is_relative_to((Path(project)/'working').resolve())):
        return False
    directory = prefix/'.mnm-palette-cache'
    try:
        if directory.is_symlink():
            return False
        directory.mkdir(exist_ok=True)
        target = directory/'tables-v1.bin'
        if target.is_symlink() or (target.exists() and not target.is_file()):
            return False
        wine_path = 'Z:'+str(target.resolve()).replace('/', chr(92))
        if len(wine_path.encode('ascii')) >= 1024:
            return False
    except (OSError, UnicodeError):
        return False
    environment['MNM_PALETTE_CACHE_FILE'] = wine_path
    environment['MNM_PALETTE_CACHE_ID'] = epoch
    return True
