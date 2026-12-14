#!/usr/bin/env python3
"""Execute original palette constructors and compare fresh cached allocations."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import zlib
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
PIN = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
IMPORTS = dict(GetStdHandle=4, GetFileSize=8, CreateFileA=28, ReadFile=20, WriteFile=20, CloseHandle=4,
               VirtualAlloc=16, GetEnvironmentVariableA=12, GetLastError=0, SetLastError=4,
               GetProcessHeap=0, HeapAlloc=12, HeapFree=12, VirtualQuery=12, VirtualProtect=16,
               FlushInstructionCache=12, GetCurrentProcess=0, GetModuleHandleA=4, ExitProcess=4,
               SetFilePointer=16, SetEndOfFile=4)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, required=True)
    parser.add_argument('--prefix', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working'):
        parser.error('Use a new owned working output')
    if not args.report.startswith('research/runtime/') or (ROOT/args.report).exists():
        parser.error('Use a new immutable research report')
    out.mkdir(parents=True)
    names = ['tools/test-palette-cache.py', 'tests/palette-cache-reference.c',
             'runtime/menu/palette_cache.h', 'runtime/menu/palette_cache_store.h', 'runtime/shadow/win32_min.h']
    sources = {name: sha(ROOT/name) for name in names}
    report = dict(schema=1, success=False, sources=sources, original_sha256=PIN, commands=[],
                  scope='Complete unchanged original 582440/582a80/588730/588bf0 allocations and profile/source state versus cold/warm exact-byte caching on safe power-of-two counts 2..256, RGB555/565 and authored finite profiles. Original malloc is an explicit guarded-buffer supplier. No original allocator internals, arbitrary palette modes, trap-handler or whole-engine equivalence claim.')
    def run(label, command, env=None):
        command = list(map(str, command));report['commands'].append(dict(label=label, argv=command))
        result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, timeout=90)
        for suffix, raw in [('stdout', result.stdout), ('stderr', result.stderr)]:
            write_report(ROOT, args.report.removesuffix('.json')+'-'+label+'-'+suffix+'.bin', raw)
        result.check_returncode()
        return result.stdout
    try:
        run('original-before', [ROOT/'tools/original-manifest.sh', 'verify'])
        if sha(args.executable) != PIN:
            raise ValueError('Unsupported original executable')
        (out/'kernel32.def').write_text('LIBRARY KERNEL32.dll\nEXPORTS\n'+''.join(f'{name}@{size}\n' for name, size in IMPORTS.items()))
        run('imports', ['llvm-dlltool', '-m', 'i386', '--kill-at', '-d', out/'kernel32.def', '-l', out/'kernel32.lib'])
        run('compile', ['clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding', '-fno-builtin',
                        '-fno-stack-protector', '-mno-sse', '-mno-mmx', '-Wall', '-Wextra', '-Werror',
                        '-c', ROOT/'tests/palette-cache-reference.c', '-o', out/'reference.obj'])
        binary = out/'reference.exe'
        run('link', ['lld-link', '/machine:x86', '/base:0x400000', '/dynamicbase:no', '/entry:start', '/subsystem:console',
                     '/nodefaultlib', '/safeseh:no', '/timestamp:0', '/out:'+str(binary), out/'reference.obj', out/'kernel32.lib'])
        env = dict(os.environ, WINEPREFIX=str(args.prefix.resolve()), WINEDEBUG='-all', MNM_NATIVE_ONLY='1',
                   MNM_PALETTE_TEST_IMAGE='Z:'+str(args.executable.resolve()).replace('/', '\\'))
        env.pop('MNM_PALETTE_CACHE_BASELINE', None)
        for name in ('MNM_PALETTE_CACHE_FILE','MNM_PALETTE_CACHE_ID','MNM_PALETTE_TEST_PERSIST','MNM_PALETTE_TEST_LOCK'):
            env.pop(name, None)
        run('prefix-stopped', ['wineserver', '-w'], env)
        raw = run('comparison', ['wine', binary], env)
        cases, compared, hits, misses, evictions, cache_bytes, loaded, writes = struct.unpack('<8I', raw)
        report.update(cases=cases, bytes_compared=compared, hits=hits, misses=misses,
                      evictions=evictions, cache_bytes=cache_bytes, binary_sha256=sha(binary))
        if cases != 256 or hits != 256 or not evictions or cache_bytes > 128*131084:
            raise ValueError('Incomplete palette cache matrix')
        if loaded or writes:
            raise ValueError('Unrequested persistence')
        identity = sha(binary)
        report['persistence'] = []
        def persisted(label, phase, path, expected_loaded, expected_hits, expected_writes=None, **extra):
            environment = dict(env, MNM_PALETTE_TEST_PERSIST=phase,
                               MNM_PALETTE_CACHE_FILE='Z:'+str(path).replace('/', chr(92)),
                               MNM_PALETTE_CACHE_ID=identity)
            environment.update(extra)
            values = struct.unpack('<8I', run(label, ['wine', binary], environment))
            n, byte_count, h, m, e, size, l, w = values
            if n!=128 or l!=expected_loaded or h!=expected_hits or size>128*131084 or (expected_writes is not None and w!=expected_writes):
                raise ValueError('Persistence control refused: '+label+' '+str(values))
            if path.exists() and path.stat().st_size>96+128*132096:
                raise ValueError('Unbounded persistent cache')
            report['persistence'].append(dict(label=label,cases=n,bytes_compared=byte_count,hits=h,misses=m,evictions=e,cache_bytes=size,loaded=l,writes=w))
        for half in range(2):
            path=out/f'persist-{half}.bin'
            persisted(f'write-{half}',f'w{half}',path,0,128,128)
            persisted(f'read-{half}',f'r{half}',path,128,128,0)
        seed=(out/'persist-0.bin').read_bytes()
        mutated=out/'mutated.bin';slot=96+17*132096
        def damaged(label, edit, expected=127):
            data=bytearray(seed);edit(data);mutated.write_bytes(data)
            persisted(label,'r0',mutated,expected,expected)
        damaged('corrupt-rgb',lambda b:b.__setitem__(slot+32+176,b[slot+32+176]^1))
        damaged('corrupt-powers',lambda b:b.__setitem__(slot+32+944,b[slot+32+944]^1))
        damaged('corrupt-payload',lambda b:b.__setitem__(slot+32+944+16,b[slot+32+944+16]^1))
        damaged('oversized-entry',lambda b:struct.pack_into('<I',b,slot+16,0xffffffff))
        damaged('incomplete-commit',lambda b:b.__setitem__(slice(slot,slot+32),bytes(32)))
        def invalid_key(b, field, value):
            struct.pack_into('<I',b,slot+32+field,value)
            count=struct.unpack_from('<I',b,slot+16)[0]
            checksum=zlib.crc32(b[slot+32:slot+32+944+16+count],zlib.crc32(b[:96]))
            struct.pack_into('<I',b,slot+8,checksum)
        damaged('invalid-mode-valid-checksum',lambda b:invalid_key(b,0,4))
        damaged('invalid-count-valid-checksum',lambda b:invalid_key(b,4,0xffffffff))
        damaged('invalid-cw-valid-checksum',lambda b:invalid_key(b,12,0))
        damaged('invalid-profile-key-valid-checksum',lambda b:invalid_key(b,16+24,1))
        damaged('wrong-build-header',lambda b:b.__setitem__(32,b[32]^1),0)
        damaged('truncated-file',lambda b:b.__delitem__(slice(96+31,None)),0)
        # A valid new header cannot authorize records from an older build.
        foreign=bytearray(seed);other='1'*64;foreign[32:64]=bytes.fromhex(other);mutated.write_bytes(foreign)
        persisted('foreign-build-records','r0',mutated,0,0,MNM_PALETTE_CACHE_ID=other)
        mutated.write_bytes(seed);before=sha(mutated)
        persisted('sharing-conflict','r0',mutated,0,0,0,MNM_PALETTE_TEST_LOCK='1')
        if sha(mutated)!=before:
            raise ValueError('Sharing conflict modified the cache')
        persisted('unwritable-location','r0',out/'missing/cache.bin',0,0,0)
        write_report(ROOT, args.report.removesuffix('.json')+'-binary.bin', binary.read_bytes())
        report['success'] = True
    except Exception as error:
        report['error'] = str(error)
    finally:
        try:
            run('original-after', [ROOT/'tools/original-manifest.sh', 'verify'])
            report['original_manifest_verified_before_after'] = True
        except Exception as error:
            report.update(success=False, manifest_error=str(error))
        report['sources_stable'] = all(sha(ROOT/name) == digest for name, digest in sources.items())
        report['success'] &= report['sources_stable']
        write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(report))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
