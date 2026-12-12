#!/usr/bin/env python3
"""Stage a read-only kind 5 observer for the pinned No-CD installation."""
import argparse
import hashlib
import importlib.util
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PIN = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
SOURCE = 'runtime/campaign-interaction/observe.c'
IMPORTS = {
    'GetModuleHandleA': 4, 'VirtualProtect': 16, 'FlushInstructionCache': 12,
    'GetCurrentProcess': 0, 'CreateFileA': 28, 'WriteFile': 20, 'CloseHandle': 4,
    'GetEnvironmentVariableA': 12, 'GetLastError': 0, 'SetLastError': 4,
}


def load(file):
    spec = importlib.util.spec_from_file_location(file.stem, file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def stage(game, out):
    data = (game / 'Chaos.exe').read_bytes()
    if hashlib.sha256(data).hexdigest() != PIN:
        raise ValueError('Unexpected No-CD executable')
    if not out.is_relative_to(ROOT / 'working') or out.exists():
        raise ValueError('Use a fresh path in the owned working directory')
    out.mkdir(parents=True)
    definition = out / 'kernel32.def'
    library = out / 'kernel32.lib'
    obj = out / 'observe.obj'
    dll = out / 'MnmKind5Observe.dll'
    definition.write_text('LIBRARY KERNEL32.dll\nEXPORTS\n' +
                          ''.join(f'{name}@{size}\n' for name, size in IMPORTS.items()))
    subprocess.run(['llvm-dlltool', '-m', 'i386', '-D', 'KERNEL32.dll', '-d', definition,
                    '-l', library, '--kill-at'], check=True)
    subprocess.run(['clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding',
                    '-fno-builtin', '-fno-stack-protector', '-mno-sse', '-mno-mmx',
                    '-Wall', '-Wextra', '-Werror', '-c', ROOT / SOURCE, '-o', obj], check=True)
    subprocess.run(['lld-link', '/dll', '/machine:x86', '/entry:DllMain@12',
                    '/nodefaultlib', '/timestamp:0', '/export:Kind5ObserveAnchor',
                    f'/out:{dll}', obj, library], check=True)
    target = out / 'game'
    subprocess.run(['cp', '-a', '--reflink=auto', '--', game, target], check=True)
    if target.is_symlink() or (target/'Chaos.exe').is_symlink() or (target/'CFG/prefs.cfg').is_symlink():
        raise ValueError('Unexpected symlink in the staged copy')
    subprocess.run(['cp', '--', dll, target / dll.name], check=True)
    patch = load(ROOT / 'tools/prepare-shadow-experiment.py').add_import
    (target/'Chaos.exe').write_bytes(patch(data, dll.name, 'Kind5ObserveAnchor', b'.mnk5'))
    settings = load(ROOT / 'tools/run-opengl-game.py')
    settings.disable_cd_music(target)
    settings.skip_movies(target)
    return target


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    original_root = args.original_root.resolve()
    verify = [original_root / 'tools/original-manifest.sh', 'verify']
    subprocess.run(verify, check=True)
    try:
        print(stage(original_root / 'working/game-nocd', args.output.resolve()))
    finally:
        subprocess.run(verify, check=True)
