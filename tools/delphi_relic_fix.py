"""Guard Delphi's relic theft events with the original visibility predicate."""
import hashlib
import os
from pathlib import Path
import re
import tempfile

SCRIPT = Path('Realms/Greek/GreekScript4.CFG')
ORIGINAL_SHA256 = 'a48dad7921c69d94455015520eae0acb07c5691e67e210d375cd96c16ab1a9a0'
# Initial theft warnings/retaliation and theft after returning either heirloom.
EVENTS = (46, 47, 48, 49, 55, 57, 64, 66)
GUARD = (b'TriggerTarget = CHARACTER\r\n'
         b'TriggerCharacter = Cornelius\r\n'
         b'VisibleState = IS_VISIBLE\r\n')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def original_bytes(data):
    """Accept precisely the retail script or this patch's exact output."""
    if digest(data) == ORIGINAL_SHA256:
        return data
    restored = data
    for number in EVENTS:
        pattern = rb'(\[EVENT_' + str(number).encode() + rb'\]\r\n)(.*?)(?=\[EVENT_|\Z)'
        match = re.search(pattern, restored, re.S)
        if match is None or match[2].count(GUARD) != 1:
            raise ValueError('Unsupported Delphi script; preserving custom mission bytes')
        body = match[2].replace(GUARD, b'', 1)
        restored = restored[:match.start(2)] + body + restored[match.end(2):]
    if digest(restored) != ORIGINAL_SHA256 or patch_bytes(restored) != data:
        raise ValueError('Unsupported Delphi script; preserving custom mission bytes')
    return restored


def patch_bytes(data):
    baseline = original_bytes(data)
    result = baseline
    for number in EVENTS:
        marker = f'[EVENT_{number}]\r\n'.encode()
        if result.count(marker) != 1:
            raise ValueError('Ambiguous Delphi event')
        result = result.replace(marker, marker + GUARD, 1)
    return result


def stage(root, game, *, enabled=True):
    """Patch only a private writable installation, never original/shared inputs."""
    if not enabled:
        return {'enabled': False}
    root, game = Path(root).resolve(), Path(game).absolute()
    if (game.is_symlink() or not game.resolve().is_relative_to(root/'working')
            or 'check-inputs' in game.resolve().relative_to(root/'working').parts):
        raise ValueError('Delphi fix requires a private game copy under working/')
    target = game/SCRIPT
    if any(p.is_symlink() for p in (target, *target.parents) if p != root.parent):
        raise ValueError('Delphi script write traverses a symlink')
    if not target.is_file():
        return {'enabled': True, 'applied': False, 'reason': 'mission script absent'}
    data = target.read_bytes()
    try:
        patched = patch_bytes(data)
    except ValueError:
        return {'enabled': True, 'applied': False, 'reason': 'custom mission script',
                'path': SCRIPT.as_posix(), 'sha256': digest(data)}
    if patched != data:
        # Replace the directory entry, so even an unexpected hardlink cannot
        # mutate a source installation. A failed write leaves the old file whole.
        name = None
        try:
            with tempfile.NamedTemporaryFile(dir=target.parent, prefix='.delphi-', delete=False) as out:
                name = out.name
                out.write(patched)
                out.flush()
                os.fsync(out.fileno())
                os.fchmod(out.fileno(), target.stat().st_mode & 0o777)
            os.replace(name, target)
        finally:
            if name and Path(name).exists():
                Path(name).unlink()
    return {'enabled': True, 'applied': True, 'path': SCRIPT.as_posix(),
            'original_sha256': ORIGINAL_SHA256, 'sha256': digest(patched),
            'events': list(EVENTS)}


if __name__ == '__main__':
    import argparse
    import json
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path)
    args = parser.parse_args()
    print(json.dumps(stage(Path(__file__).resolve().parents[1], args.game)))
