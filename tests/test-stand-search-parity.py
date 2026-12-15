#!/usr/bin/env python3
"""Headless paired original-x86 vs. native ARM64 parity harness for 0x42ed60 / 0x57c730.

Zero rendering, zero Wine, zero KWin/Xwayland, zero OpenGL.
Compiles stand-search-pe32-probe.c as a freestanding static i386-linux binary at
image-base 0x10000000, maps unmodified original Chaos.exe at 0x400000 inside
muvm/FEXInterpreter alongside native ARM64 mnm-pathfinding-worker, and verifies
bit-for-bit parity on:
  - 0x40ad00 / 0x40af00 / 0x57c730 (Modes 0, 1, 2, Raise Dead, Unsummon, masks, fog, creatures)
  - 0x40b130 / 0x40b280 / 0x42ed60 (detours, wrap, multi-tick pending, NEED_FULL_MAP, R250 RNG)
"""
import argparse
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import pathfinding_launch


def build_probe(out_dir: Path) -> Path:
    binary = out_dir / 'stand-search-probe'
    subprocess.run([
        'clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-mno-sse', '-mno-mmx', '-ffreestanding', '-fno-builtin',
        '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static', '-fuse-ld=lld',
        '-Wl,-e,_start,--image-base=0x10000000',
        str(ROOT / 'tests/stand-search-pe32-probe.c'), '-o', str(binary),
    ], check=True)
    return binary


def find_chaos_exe() -> Path:
    bases = [ROOT]
    if len(ROOT.parents) >= 3:
        bases.append(ROOT.parents[2])
    for base in bases:
        for rel in ('original/Arcane_Nocd/Chaos.exe', 'working/game-nocd/Chaos.exe'):
            cand = base / rel
            if cand.is_file():
                return cand.resolve()
    raise FileNotFoundError('Chaos.exe not found')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--worker', type=Path,
                        default=ROOT / 'working/build/live-movement-replay/mnm-pathfinding-worker')
    args = parser.parse_args()

    worker = args.worker.resolve()
    assert worker.is_file(), f'worker not built: {worker}'
    chaos_exe = find_chaos_exe()

    parent = ROOT / 'working/tests/stand-search-parity'
    parent.mkdir(parents=True, exist_ok=True)
    out_dir = Path(tempfile.mkdtemp(prefix='run-', dir=parent))
    try:
        probe = build_probe(out_dir)
        channel = out_dir / 'pathfinding-v1.bin'
        wake = out_dir / 'pathfinding-v1.bin.request-wake-v1'
        report_path = out_dir / 'report.bin'

        with channel.open('wb') as f:
            f.write(pathfinding_launch.header(2))
            f.truncate(pathfinding_launch.SIZE)
        wake.write_bytes(pathfinding_launch.WAKE_HEADER)

        # Launch native ARM64 worker + FEXInterpreter i386 probe inside one muvm session
        # so mmap(MAP_SHARED) and inotify share the same kernel with zero Wine/display overhead.
        guest_log = out_dir / 'guest.log'
        script = out_dir / 'run.sh'
        script.write_text(
            '#!/bin/sh\n'
            'set -eu\n'
            f'exec > {shlex.quote(str(guest_log))} 2>&1\n'
            f'{shlex.quote(str(worker))} {shlex.quote(str(channel))} "$$" {shlex.quote(str(wake))} &\n'
            'WPID=$!\n'
            'trap "kill $WPID 2>/dev/null || true; wait $WPID 2>/dev/null || true" EXIT\n'
            'i=0\n'
            'while [ "$i" -lt 400 ]; do\n'
            f'  if [ "$(od -An -t u4 -j 16 -N 4 {shlex.quote(str(channel))} | tr -d " ")" = "1" ]; then break; fi\n'
            '  sleep 0.005\n'
            '  i=$((i + 1))\n'
            'done\n'
            f'FEXInterpreter {shlex.quote(str(probe))} '
            f'{shlex.quote(str(chaos_exe))} {shlex.quote(str(channel))} '
            f'{shlex.quote(str(wake))} {shlex.quote(str(report_path))}\n'
        )
        script.chmod(0o700)
        res = subprocess.run(['muvm', '--', '/bin/sh', str(script)],
                             capture_output=True, text=True, timeout=60)
        log_text = guest_log.read_text(errors='replace') if guest_log.is_file() else ''
        assert report_path.is_file(), (
            f'no report rc={res.returncode} guest_log={log_text!r} stderr={res.stderr!r}'
        )
        magic, los_n, los_bad, stand_n, stand_bad, fail_id, f_orig, f_nat = struct.unpack(
            '<6I2i', report_path.read_bytes()
        )
        assert magic == 0x53544e44, f'bad magic {magic:#x}'
        print(f'stand-search headless parity: los={los_n - los_bad}/{los_n} '
              f'stand={stand_n - stand_bad}/{stand_n} rc={res.returncode} '
              f'first_fail={fail_id} orig={f_orig:#x} nat={f_nat:#x}')
        assert los_bad == 0 and stand_bad == 0 and res.returncode == 0, (
            f'PARITY MISMATCH fail_id={fail_id} orig={f_orig} ({f_orig:#x}) nat={f_nat} ({f_nat:#x})'
        )
    finally:
        shutil.rmtree(out_dir, ignore_errors=True)


if __name__ == '__main__':
    main()
