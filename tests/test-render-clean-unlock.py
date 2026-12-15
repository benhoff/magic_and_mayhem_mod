#!/usr/bin/env python3
"""Matched-binary Wine PE32 test for clean resident unlock fast path and dirty fallback."""
import argparse
import mmap
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'protocols/python'))
from mnm_protocols import frame_v1, render_commands_v2 as ring


def decode_commands(buf):
    assert buf[:8] == b'MNMCMD05', f'unexpected command stream magic {buf[:8]!r}'
    ops = []
    pos = 16
    while pos + 12 <= len(buf):
        op, seq, body_len = struct.unpack_from('<III', buf, pos)
        assert pos + 12 + body_len <= len(buf), f'truncated record at {pos}'
        ops.append((seq, op, buf[pos + 12 : pos + 12 + body_len]))
        pos += 12 + body_len
    assert pos == len(buf), f'trailing bytes {len(buf) - pos}'
    return ops


def run_arm(out, prefix, clean_unlock):
    arm_dir = out / ('clean' if clean_unlock else 'baseline')
    arm_dir.mkdir()
    for name in ('MnmDraw.dll', 'MnmRender.dll', 'probe.exe'):
        shutil.copyfile(out / name, arm_dir / name)
    channel = arm_dir / 'commands.bin'
    frame = arm_dir / 'frame.bin'
    capture = arm_dir / 'capture'
    capture.mkdir()
    header = bytearray(ring.initial_header())
    struct.pack_into('<I', header, 16, 123)
    for path, initial, size in [(channel, header, ring.SIZE), (frame, frame_v1.initial_header(), frame_v1.SIZE)]:
        with path.open('xb') as f:
            f.write(initial)
            f.truncate(size)

    def wp(p):
        return 'Z:' + str(p).replace('/', '\\')

    env = {k: v for k, v in os.environ.items() if not k.startswith('MNM_')}
    env.update(
        WINEPREFIX=str(prefix),
        WINEDEBUG='-all',
        MNM_NATIVE_CPU_GUARD='3',
        MNM_RENDER_COMMAND_CHANNEL=wp(channel),
        MNM_RENDER_STREAM=wp(frame),
        MNM_RENDER_LOCK_CAPTURE_DIR=wp(capture),
        MNM_RENDER_CONTINUOUS='1',
        MNM_RENDER_ORDERED_COPIES='1',
        MNM_PUBLIC_RESIDENT_WORLD='1',
        MNM_RENDER_SESSION_ARCHIVE='0',
        MNM_RENDER_AUTO_SHUTDOWN='0',
        MNM_RENDER_CLEAN_UNLOCK='1' if clean_unlock else '0',
    )
    collected = bytearray()
    stop = threading.Event()

    def drain():
        with channel.open('r+b') as f:
            mm = mmap.mmap(f.fileno(), ring.SIZE)
            try:
                read_pos = 0
                while not stop.is_set():
                    pub = struct.unpack_from('<I', mm, ring.PUBLISHED_OFFSET)[0]
                    avail = (pub - read_pos) & 0xffffffff
                    if avail > 0:
                        start = read_pos % ring.CAPACITY
                        first = min(avail, ring.CAPACITY - start)
                        collected.extend(mm[ring.COMMANDS_OFFSET + start : ring.COMMANDS_OFFSET + start + first])
                        if avail > first:
                            collected.extend(mm[ring.COMMANDS_OFFSET : ring.COMMANDS_OFFSET + (avail - first)])
                        read_pos = pub
                        struct.pack_into('<I', mm, ring.ACKNOWLEDGED_OFFSET, read_pos)
                    else:
                        time.sleep(0.0005)
            finally:
                mm.close()

    t = threading.Thread(target=drain, daemon=True)
    t.start()
    try:
        res = subprocess.run(['wine', str(arm_dir / 'probe.exe')], cwd=arm_dir, env=env, capture_output=True, text=True, timeout=60)
        time.sleep(0.05)
    finally:
        stop.set()
        t.join(timeout=2)
    assert res.returncode == 0, f'probe failed rc={res.returncode} stdout={res.stdout!r} stderr={res.stderr!r}'
    magic, ver, clean_lo, clean_hi, dirty_lo, dirty_hi, freq_lo, freq_hi = struct.unpack(
        '<8I', (arm_dir / 'probe-result.bin').read_bytes()
    )
    assert (magic, ver) == (0x554e4c4b, 1)
    freq = freq_lo | (freq_hi << 32)
    clean_ms = ((clean_lo | (clean_hi << 32)) / 10.0) * 1000.0 / freq
    dirty_ms = (dirty_lo | (dirty_hi << 32)) * 1000.0 / freq
    return bytes(collected), clean_ms, dirty_ms


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix', type=Path, help='Optional existing Wine prefix to reuse')
    args = parser.parse_args()

    parent = ROOT / 'working/tests/render-clean-unlock'
    parent.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix='run-', dir=parent))
    owned_prefix = args.prefix is None
    prefix = (out / 'wineprefix') if owned_prefix else args.prefix.resolve()
    try:
        draw_dll = Path(subprocess.check_output(
            [sys.executable, '-B', str(ROOT / 'tools/build-native-draw.py')], text=True
        ).strip().splitlines()[-1])
        subprocess.run([sys.executable, '-B', str(ROOT / 'tools/build-render-bridge.py'), '--selftest', '--output', str(out / 'render-build')], check=True)
        shutil.copyfile(draw_dll, out / 'MnmDraw.dll')
        shutil.copyfile(out / 'render-build/MnmRender.dll', out / 'MnmRender.dll')

        flags = [
            'clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding', '-fno-builtin',
            '-fno-stack-protector', '-mno-sse', '-mno-mmx', '-Wall', '-Wextra', '-Werror',
        ]
        subprocess.run([*flags, '-c', str(ROOT / 'tests/render-clean-unlock-probe.c'), '-o', str(out / 'probe.obj')], check=True)
        k32_def = out / 'k32.def'
        k32_def.write_text(
            'LIBRARY KERNEL32.dll\nEXPORTS\n'
            'LoadLibraryA@4\nGetProcAddress@8\nCreateFileA@28\nWriteFile@20\n'
            'CloseHandle@4\nExitProcess@4\nGetLastError@0\nSetLastError@4\n'
            'QueryPerformanceCounter@4\nQueryPerformanceFrequency@4\n'
        )
        subprocess.run(['llvm-dlltool', '-m', 'i386', '--kill-at', '-d', str(k32_def), '-l', str(out / 'k32.lib')], check=True)
        subprocess.run([
            'lld-link', '/machine:x86', '/entry:start', '/subsystem:console', '/nodefaultlib',
            '/safeseh:no', '/timestamp:0', '/out:' + str(out / 'probe.exe'),
            str(out / 'probe.obj'), str(out / 'k32.lib'),
        ], check=True)

        if owned_prefix:
            boot_env = dict(os.environ, WINEPREFIX=str(prefix), WINEDEBUG='-all')
            subprocess.run(['wineboot', '-u'], env=boot_env, check=True, timeout=60, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        base_stream, base_clean_ms, base_dirty_ms = run_arm(out, prefix, clean_unlock=False)
        cand_stream, cand_clean_ms, cand_dirty_ms = run_arm(out, prefix, clean_unlock=True)

        assert base_stream == cand_stream, 'Wire command stream mismatch between baseline and clean-unlock fast path'
        ops = decode_commands(cand_stream)
        op_counts = {}
        worlds = []
        masked = []
        for _seq, op, body in ops:
            op_counts[op] = op_counts.get(op, 0) + 1
            if op == 19:
                worlds.append(struct.unpack('<5I', body)[1])
            elif op == 20:
                sid, x, y, w, h = struct.unpack_from('<5I', body, 0)
                masked.append((x, y, w, h, body[20:]))

        assert worlds == [1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14], f'unexpected worlds {worlds}'
        assert len(masked) == 1, f'expected exactly 1 masked update, got {len(masked)}'
        x, y, w, h, payload = masked[0]
        assert (x, y, w, h) == (10, 0, 2, 1), f'unexpected dirty rect {(x, y, w, h)}'
        assert struct.unpack('<HHBB', payload) == (0xf800, 0x07e0, 1, 1), 'unexpected dirty pixel payload'
        assert op_counts.get(8) == 1, 'expected clean END record'

        print(f'PASS: wire streams byte-identical ({len(cand_stream)} bytes, ops={op_counts})')
        print(f'  baseline clean resident unlock avg:  {base_clean_ms:.4f} ms (dirty: {base_dirty_ms:.4f} ms)')
        print(f'  candidate clean resident unlock avg: {cand_clean_ms:.4f} ms (dirty: {cand_dirty_ms:.4f} ms)')
    finally:
        if owned_prefix and prefix.exists():
            boot_env = dict(os.environ, WINEPREFIX=str(prefix), WINEDEBUG='-all')
            subprocess.run(['wineserver', '-k'], env=boot_env, timeout=10, check=False)
            subprocess.run(['wineserver', '-w'], env=boot_env, timeout=10, check=False)
        shutil.rmtree(out, ignore_errors=True)


if __name__ == '__main__':
    main()
