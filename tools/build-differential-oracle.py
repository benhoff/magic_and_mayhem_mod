#!/usr/bin/env python3
"""Build the passive PE32 differential oracle observer DLL (MnmOracle.dll)."""
import fcntl
import hashlib
import json
from pathlib import Path
import subprocess

REPO = Path(__file__).resolve().parents[1]

IMPORTS = {
    "GetEnvironmentVariableA": 12,
    "CreateFileA": 28,
    "ReadFile": 20,
    "WriteFile": 20,
    "FlushFileBuffers": 4,
    "CloseHandle": 4,
    "VirtualAlloc": 16,
    "VirtualProtect": 16,
    "FlushInstructionCache": 12,
    "GetCurrentProcess": 0,
    "GetTickCount": 0,
    "Sleep": 4,
}


def build(root=None):
    root = Path(root) if root else (REPO / "working/build/differential-oracle")
    root.mkdir(parents=True, exist_ok=True)
    source = REPO / "runtime/differential-oracle"
    c_src = source / "oracle_observer.c"
    s_src = source / "oracle_hooks.S"
    dll = root / "MnmOracle.dll"
    manifest_path = root / "manifest.json"
    expected_sources = {
        p.relative_to(REPO).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
        for p in (c_src, s_src)
    }

    lock_path = root / ".build.lock"
    with lock_path.open("w") as lock_fh:
        fcntl.flock(lock_fh.fileno(), fcntl.LOCK_EX)
        if dll.is_file() and manifest_path.is_file():
            try:
                prev = json.loads(manifest_path.read_text())
                if (
                    prev.get("sources") == expected_sources
                    and prev.get("sha256") == hashlib.sha256(dll.read_bytes()).hexdigest()
                ):
                    return dll
            except Exception:
                pass

        definition = root / "kernel32.def"
        definition.write_text(
            "LIBRARY KERNEL32.dll\nEXPORTS\n"
            + "".join(f"{name}@{size}\n" for name, size in IMPORTS.items())
        )
        subprocess.run(
            [
                "llvm-dlltool",
                "-m",
                "i386",
                "-D",
                "KERNEL32.dll",
                "-d",
                str(definition),
                "-l",
                str(root / "kernel32.lib"),
                "--kill-at",
            ],
            check=True,
        )

        flags = [
            "clang",
            "--target=i686-pc-windows-msvc",
            "-O2",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-stack-protector",
            "-mno-sse",
            "-mno-mmx",
            "-Wall",
            "-Wextra",
            "-Werror",
        ]
        subprocess.run(flags + ["-c", str(c_src), "-o", str(root / "oracle_observer.obj")], check=True)
        subprocess.run(flags + ["-c", str(s_src), "-o", str(root / "oracle_hooks.obj")], check=True)

        subprocess.run(
            [
                "lld-link",
                "/dll",
                "/machine:x86",
                "/entry:DllMain@12",
                "/nodefaultlib",
                "/timestamp:0",
                "/safeseh:no",
                f"/out:{dll}",
                "/export:OracleAnchor",
                str(root / "oracle_observer.obj"),
                str(root / "oracle_hooks.obj"),
                str(root / "kernel32.lib"),
            ],
            check=True,
        )

        manifest = {
            "sha256": hashlib.sha256(dll.read_bytes()).hexdigest(),
            "architecture": "PE32 i386",
            "scope": "PE32 v4 differential oracle observer for Chaos.exe (40209ca7): World::Update, Effect::SetType, PlaySound*, Animation::StartSequence, R250::Seed/Next PRNG logging & optional deterministic seeding, tick-1 struct/init table dump, per-tick 3D terrain/FOW/danger/mist/PoP-timer/effect-pool/door-trap-portal/order-route/owner-brain checksums, full wizard spellbook/cooldown/ingredient/talisman/XP & campaign carry-over, 8x8 diplomacy matrix, and engine command-queue script injection",
            "sources": expected_sources,
        }
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
        return dll


if __name__ == "__main__":
    print(build())
