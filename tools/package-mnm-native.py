#!/usr/bin/env python3
"""Stage a self-contained, zero-Wine standalone mnm-native playable bundle.

Stages:
  <dest>/bin/mnm-native          Standalone pure-native ELF (audited via audit-s8-readiness.py)
  <dest>/play-mnm-native.sh      Direct launcher (no CMake rebuilds, no Wine)
  <dest>/mnm-native.desktop      FreeDesktop .desktop template (stays inside <dest>)
  <dest>/bundle-manifest.json    Reproducible bundle metadata, SHA-256, ELF audit & DT_NEEDED list
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shlex
import shutil
import stat
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def git_revision(repo_root: Path) -> str:
    proc = subprocess.run(
        ["git", "-C", str(repo_root), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=False,
    )
    return proc.stdout.strip() if proc.returncode == 0 else "unknown"


def read_needed_libraries(binary: Path) -> list[str]:
    readelf = shutil.which("readelf")
    if not readelf:
        return []
    proc = subprocess.run(
        [readelf, "-d", str(binary)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        return []
    libs: list[str] = []
    for line in proc.stdout.splitlines():
        if "(NEEDED)" in line and "[" in line and "]" in line:
            start = line.index("[") + 1
            end = line.rindex("]")
            libs.append(line[start:end])
    return sorted(set(libs))


def run_s8_audit(repo_root: Path, binary: Path) -> dict[str, Any]:
    audit_script = repo_root / "tools/audit-s8-readiness.py"
    if not audit_script.is_file():
        raise FileNotFoundError(f"S8 readiness audit script not found: {audit_script}")
    proc = subprocess.run(
        [
            sys.executable,
            "-B",
            str(audit_script),
            "--binary",
            str(binary),
            "--strict",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    payload: dict[str, Any] = {}
    if proc.stdout.strip():
        try:
            payload = json.loads(proc.stdout)
        except json.JSONDecodeError:
            payload = {"raw_stdout": proc.stdout.strip()}
    if proc.returncode != 0:
        detail = proc.stderr.strip() or proc.stdout.strip() or f"exit {proc.returncode}"
        raise RuntimeError(f"audit-s8-readiness.py failed for {binary}: {detail}")
    return payload


def _is_ccache_wrapper(binary: Path) -> bool:
    try:
        resolved = binary.resolve()
    except OSError:
        return False
    return resolved.name == "ccache" or "ccache" in binary.parts


def resolve_compiler_and_launcher(
    path_env: str | None = None,
) -> tuple[str | None, str | None, bool]:
    """Resolve clang/clang++ without double-wrapping ccache symlinks."""
    search_dirs = (
        path_env if path_env is not None else os.environ.get("PATH", "")
    ).split(os.pathsep)

    def find_compiler(name: str) -> tuple[str | None, bool]:
        fallback: str | None = None
        for entry in search_dirs:
            if not entry:
                continue
            cand = Path(entry) / name
            if not (cand.is_file() and os.access(cand, os.X_OK)):
                continue
            if not _is_ccache_wrapper(cand):
                return str(cand), False
            if fallback is None:
                fallback = str(cand)
        if fallback is not None:
            return fallback, True
        return None, False

    c_comp, c_wrapped = find_compiler("clang")
    cxx_comp, cxx_wrapped = find_compiler("clang++")
    ccache_bin = shutil.which("ccache", path=path_env)
    if not (c_comp and cxx_comp):
        return None, None, bool(ccache_bin)
    use_launcher = bool(ccache_bin) and not (c_wrapped or cxx_wrapped)
    return c_comp, cxx_comp, use_launcher


def build_mnm_native(repo_root: Path, build_dir: Path, build_type: str) -> Path:
    env = os.environ.copy()
    ccache_dir = repo_root / "working/ccache"
    if ccache_dir.is_dir():
        env.setdefault("CCACHE_DIR", str(ccache_dir))
        ccache_conf = ccache_dir / "ccache.conf"
        if ccache_conf.is_file():
            env.setdefault("CCACHE_CONFIGPATH", str(ccache_conf))

    cmake_args = [
        "cmake",
        "-S",
        str(repo_root / "apps/qt-shell"),
        "-B",
        str(build_dir),
        f"-DCMAKE_BUILD_TYPE={build_type}",
        "-DBUILD_TESTING=OFF",
    ]
    if shutil.which("ninja"):
        cmake_args += ["-G", "Ninja"]
    c_comp, cxx_comp, use_launcher = resolve_compiler_and_launcher(env.get("PATH"))
    if c_comp and cxx_comp:
        cmake_args += [f"-DCMAKE_C_COMPILER={c_comp}", f"-DCMAKE_CXX_COMPILER={cxx_comp}"]
    if use_launcher:
        cmake_args += [
            "-DCMAKE_C_COMPILER_LAUNCHER=ccache",
            "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache",
        ]
    if shutil.which("ld.lld"):
        cmake_args += [
            "-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld",
            "-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld",
        ]

    subprocess.run(cmake_args, env=env, check=True)
    subprocess.run(
        ["cmake", "--build", str(build_dir), "--target", "mnm-native", "-j8"],
        env=env,
        check=True,
    )
    binary = build_dir / "mnm-native"
    if not binary.is_file():
        raise FileNotFoundError(f"Built binary missing at {binary}")
    return binary


def render_launcher_script(
    default_assets: Path,
    default_saves: Path,
    default_music: Path | None,
) -> str:
    assets_q = shlex.quote(str(default_assets))
    saves_q = shlex.quote(str(default_saves))
    music_q = shlex.quote(str(default_music)) if default_music is not None else "''"
    return f"""#!/usr/bin/env bash
set -Eeuo pipefail
BUNDLE_DIR=$(cd -- "$(dirname -- "${{BASH_SOURCE[0]}}")" && pwd -P)
BIN="$BUNDLE_DIR/bin/mnm-native"
if [[ ! -x "$BIN" ]]; then
    echo "mnm-native executable not found at $BIN" >&2
    exit 1
fi

DEFAULT_ASSETS=${{MNM_NATIVE_ASSETS:-{assets_q}}}
DEFAULT_SAVES=${{MNM_NATIVE_SAVES:-{saves_q}}}
DEFAULT_MUSIC=${{MNM_MUSIC_CATALOG:-{music_q}}}

if [[ -n "$DEFAULT_MUSIC" && -f "$DEFAULT_MUSIC/manifest.json" ]]; then
    export MNM_MUSIC_CATALOG="$DEFAULT_MUSIC"
fi

# Pass through help immediately without requiring assets to exist.
for arg in "$@"; do
    if [[ "$arg" == "-h" || "$arg" == "--help" ]]; then
        exec "$BIN" --help
    fi
done

has_assets=0
has_saves=0
has_mode=0
for arg in "$@"; do
    case "$arg" in
        --assets|--assets=*|--battle-assets|--battle-assets=*) has_assets=1 ;;
        --save-dir|--save-dir=*|--campaign-saves|--campaign-saves=*) has_saves=1 ;;
        --native-campaign|--native-battle|--native-battle=*|--battle-realm|--battle-realm=*|--native-replay|--native-replay=*) has_mode=1 ;;
    esac
done

cmd=("$BIN")
if [[ $has_assets -eq 0 ]]; then
    cmd+=(--battle-assets "$DEFAULT_ASSETS")
fi
if [[ $has_mode -eq 0 && $has_saves -eq 0 ]]; then
    cmd+=(--campaign-saves "$DEFAULT_SAVES")
fi
cmd+=("$@")
exec "${{cmd[@]}}"
"""


def render_desktop_entry(launcher_path: Path) -> str:
    return (
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=Magic & Mayhem (Pure Native)\n"
        "Comment=Standalone zero-Wine Magic & Mayhem pure-native campaign & battle player\n"
        f"Exec={shlex.quote(str(launcher_path))}\n"
        "Terminal=false\n"
        "Categories=Game;StrategyGame;\n"
    )


def stage_bundle(
    repo_root: Path,
    binary: Path,
    dest: Path,
    default_assets: Path,
    default_saves: Path,
    default_music: Path | None,
    skip_audit: bool = False,
) -> dict[str, Any]:
    if not binary.is_file():
        raise FileNotFoundError(f"mnm-native binary not found: {binary}")
    if dest.is_symlink():
        raise ValueError(f"Refusing symlinked destination: {dest}")

    bin_dir = dest / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)

    staged_bin = bin_dir / "mnm-native"
    shutil.copy2(binary, staged_bin)
    staged_bin.chmod(staged_bin.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    audit_result: dict[str, Any] = {"skipped": True}
    if not skip_audit:
        audit_result = run_s8_audit(repo_root, staged_bin)

    launcher_path = dest / "play-mnm-native.sh"
    launcher_path.write_text(
        render_launcher_script(default_assets, default_saves, default_music),
        encoding="utf-8",
    )
    launcher_path.chmod(0o755)

    desktop_path = dest / "mnm-native.desktop"
    desktop_path.write_text(render_desktop_entry(launcher_path), encoding="utf-8")

    needed_libs = read_needed_libraries(staged_bin)
    manifest: dict[str, Any] = {
        "schema": 1,
        "staged_at_utc": datetime.now(timezone.utc).isoformat(),
        "git_revision": git_revision(repo_root),
        "bundle_dir": str(dest.resolve()),
        "binary": {
            "path": str(staged_bin.resolve()),
            "source_path": str(binary.resolve()),
            "size_bytes": staged_bin.stat().st_size,
            "sha256": sha256_file(staged_bin),
            "needed_libraries": needed_libs,
        },
        "launcher": str(launcher_path.resolve()),
        "desktop_entry": str(desktop_path.resolve()),
        "defaults": {
            "assets": str(default_assets.resolve()),
            "saves": str(default_saves.resolve()),
            "music_catalog": str(default_music.resolve()) if default_music is not None else None,
        },
        "s8_audit": {
            "skipped": skip_audit,
            "passed": not skip_audit,
            "summary": audit_result,
        },
        "zero_wine_verified": not skip_audit,
    }
    manifest_path = dest / "bundle-manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def main(argv: list[str] | None = None) -> int:
    repo_root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--binary",
        type=Path,
        default=repo_root / "working/build/qt-shell/mnm-native",
        help="Path to compiled mnm-native binary",
    )
    parser.add_argument(
        "--build",
        action="store_true",
        help="Build mnm-native into --build-dir before staging",
    )
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=repo_root / "working/build/qt-shell",
        help="CMake build directory used when --build is set",
    )
    parser.add_argument(
        "--build-type",
        default="RelWithDebInfo",
        choices=("RelWithDebInfo", "Release", "Debug"),
        help="CMake build type when --build is set (default: RelWithDebInfo)",
    )
    parser.add_argument(
        "--dest",
        type=Path,
        default=repo_root / "working/dist/mnm-native",
        help="Output bundle directory (default: working/dist/mnm-native)",
    )
    parser.add_argument(
        "--allow-external-dest",
        action="store_true",
        help="Allow staging outside <repo>/working/",
    )
    parser.add_argument(
        "--assets",
        type=Path,
        default=repo_root / "working/game-nocd",
        help="Default installed assets root written into play-mnm-native.sh",
    )
    parser.add_argument(
        "--saves",
        type=Path,
        default=repo_root / "working/pure-native-saves",
        help="Default campaign saves directory written into play-mnm-native.sh",
    )
    parser.add_argument(
        "--music",
        type=Path,
        default=None,
        help="Optional CD music catalog directory (defaults to working/assets/native-cd-audio-20261012 if present)",
    )
    parser.add_argument(
        "--skip-audit",
        action="store_true",
        help="Skip audit-s8-readiness.py ELF check (for synthetic tests only)",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Print staged bundle-manifest.json to stdout",
    )
    args = parser.parse_args(argv)

    dest = args.dest.resolve()
    working_root = (repo_root / "working").resolve()
    if not args.allow_external_dest and not dest.is_relative_to(working_root):
        raise SystemExit(
            f"Refusing to stage outside {working_root} without --allow-external-dest: {dest}"
        )

    binary = (
        build_mnm_native(repo_root, args.build_dir.resolve(), args.build_type)
        if args.build
        else args.binary.resolve()
    )

    music = args.music
    if music is None:
        candidate_music = repo_root / "working/assets/native-cd-audio-20261012"
        if (candidate_music / "manifest.json").is_file():
            music = candidate_music

    manifest = stage_bundle(
        repo_root=repo_root,
        binary=binary,
        dest=dest,
        default_assets=args.assets,
        default_saves=args.saves,
        default_music=music,
        skip_audit=args.skip_audit,
    )
    if args.json:
        print(json.dumps(manifest, indent=2))
    else:
        print(
            f"Staged mnm-native bundle at {manifest['bundle_dir']}\n"
            f"  Binary:   {manifest['binary']['path']} (sha256={manifest['binary']['sha256'][:12]}...)\n"
            f"  Launcher: {manifest['launcher']}\n"
            f"  Desktop:  {manifest['desktop_entry']}\n"
            f"  S8 audit: {'PASSED (zero Wine)' if manifest['zero_wine_verified'] else 'SKIPPED'}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
