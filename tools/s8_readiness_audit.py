"""Stage S8 pure-native readiness, Wine-free linkage, and content-coverage audit.

Evaluates the repository and optional installed media / compiled ELF binaries
against the Stage S8 acceptance criteria in docs/native-simulation-plan.md:
  1. Pure-native dependency & original-call absence audit (sources, CMake targets,
     and optional ELF binaries via readelf/ldd/nm).
  2. Legacy multiplayer routing preservation audit (ensuring multiplayer menus
     continue routing to the existing legacy backend).
  3. Native subsystem & binary-codec inventory audit (MNMCAMP v6, MNMSCR01 v2,
     MNMREP01, MNMDR01, CFG decoders, simulation rules, rendering, audio, UI).
  4. Installed media denominator audit (36 campaign regions + tutorial, 3 realms,
     11 encrypted CFGs, 12 plain CFGs, 5 FMVs, Grimoire.txt, _start.wzd, Sounds.ini).
  5. Separate S8 verdicts (wine_dependency, content_coverage, simulation_and_player)
     without overclaiming unpromoted PE32 live equivalence.
"""

from __future__ import annotations

import dataclasses
import glob
import os
import re
import shutil
import subprocess
from pathlib import Path
from typing import Any, Callable, Iterable, Sequence

# Pure-native source roots audited for zero Wine / PE32 / runtime / compat dependencies.
PURE_NATIVE_SOURCE_DIRS: tuple[str, ...] = (
    "game/simulation",
    "game/persistence",
    "assets",
    "audio",
    "renderer/scenes",
    "apps/native-encounter",
)

# Files explicitly acting as host/legacy bridge processes inside audio/ (excluded from
# pure-native single-player source scan).
EXCLUDED_BRIDGE_BASENAMES: frozenset[str] = frozenset(
    {
        "voice_bridge.hpp",
        "voice_bridge.cpp",
        "voice_server_main.cpp",
        "music_bridge.hpp",
        "music_bridge.cpp",
        "music_server_main.cpp",
    }
)

# Forbidden include patterns inside pure-native source trees.
FORBIDDEN_INCLUDE_RE = re.compile(
    r'^\s*#\s*include\s*[<"]([^">]+)[">]',
    re.MULTILINE,
)

FORBIDDEN_INCLUDE_TARGET_RES: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("runtime-hook-include", re.compile(r"(^|/)runtime/", re.IGNORECASE)),
    ("compat-legacy-include", re.compile(r"(^|/)compat/", re.IGNORECASE)),
    (
        "win32-directx-header",
        re.compile(
            r"(^|/)(windows|winbase|winuser|ddraw|dsound|dinput|dplay|wine/.*)\.h$",
            re.IGNORECASE,
        ),
    ),
    (
        "legacy-live-controller-include",
        re.compile(
            r"(^|/)(live_menu_session|live_command_session|live_command_renderer|"
            r"live_[a-z0-9_]+_controller|menu_bridge|window_host)\.hpp$",
            re.IGNORECASE,
        ),
    ),
)

# Forbidden code-level tokens (outside comments & string literals) in pure-native code.
FORBIDDEN_CODE_TOKEN_RES: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("win32-api-call", re.compile(r"\b(LoadLibrary[AW]?|GetProcAddress|VirtualAlloc|DirectDrawCreate|DirectSoundCreate)\b")),
    ("wine-exec-call", re.compile(r"\b(wine_get_version|wine_server_call)\b")),
)

# CMake targets that must remain strictly Wine-free and free of legacy compat/runtime links.
PURE_NATIVE_CMAKE_FILES: tuple[str, ...] = (
    "game/CMakeLists.txt",
    "assets/CMakeLists.txt",
    "renderer/scenes/CMakeLists.txt",
    "apps/native-encounter/CMakeLists.txt",
)

PURE_NATIVE_QT_TARGETS: tuple[str, ...] = (
    "mnm-main-menu",
    "mnm-pure-native-battle",
    "mnm-pure-native-campaign",
    "mnm-native-playback",
    "mnm-native",
)

FORBIDDEN_CMAKE_LINK_TOKENS: tuple[str, ...] = (
    "mnm-world-rolling",
    "mnm-audio-bridge",
    "mnm-music-bridge",
    "PkgConfig::XCB",
    "compat/",
    "runtime/",
    "wine",
    "ddraw",
    "dsound",
    "dinput",
    "kernel32",
    "user32",
)

# Forbidden ELF shared-library / symbol patterns for compiled pure-native binaries.
FORBIDDEN_ELF_LIB_RE = re.compile(
    r"(^|/)(lib)?(wine[a-z0-9_.-]*|ntdll|kernel32|user32|ddraw|dsound|dinput)\.(so|dll)",
    re.IGNORECASE,
)

# Required legacy multiplayer symbols/hooks in apps/qt-shell/main.cpp & CMakeLists.txt.
LEGACY_MULTIPLAYER_MAIN_MARKERS: tuple[str, ...] = (
    "live_multiplayer_controller.hpp",
    "LiveMultiplayerController",
    "--join-multiplayer",
    "--create-multiplayer",
    "--multiplayer-lobby",
)

LEGACY_MULTIPLAYER_CMAKE_MARKERS: tuple[str, ...] = (
    "live_multiplayer_controller.cpp",
    "live_host_lobby_controller.cpp",
    "live_session_selection_controller.cpp",
    "menu-multiplayer-bridge-test",
)

# Canonical installed media denominators.
ENCRYPTED_CFGS: tuple[str, ...] = (
    "ai.cfg",
    "chaos.cfg",
    "creature.cfg",
    "effectani.cfg",
    "effects.cfg",
    "HTH.cfg",
    "mitems.cfg",
    "objects.cfg",
    "printfx.cfg",
    "spells.cfg",
    "tables.cfg",
)

PLAIN_CFGS: tuple[str, ...] = (
    "battle defeat messages.cfg",
    "battletooltip.cfg",
    "chatmessage.cfg",
    "common dialog text.cfg",
    "cursors.cfg",
    "doors.cfg",
    "interface screens text.cfg",
    "messages.cfg",
    "mitt.cfg",
    "music.cfg",
    "QuickBattleSetup.cfg",
    "speechbox.cfg",
)

CAMPAIGN_FMVS: tuple[str, ...] = (
    "Intro0.avi",
    "Intro1.avi",
    "Celtic.avi",
    "Greek.avi",
    "Medieval.avi",
)

REALM_SCRIPT_COUNTS: tuple[tuple[str, int], ...] = (
    ("Celtic", 8),
    ("Greek", 12),
    ("Medieval", 16),
)

# Required native subsystem modules & binary codec signatures.
REQUIRED_NATIVE_MODULES: tuple[tuple[str, str, str], ...] = (
    ("codec_mnmcamp_v6", "game/persistence/campaign.cpp", "encodeCampaign"),
    ("codec_mnmscr01_v2", "game/simulation/scenario_runner.cpp", "encodeScenarioRunnerSnapshot"),
    ("codec_mnmrep01", "game/persistence/battle_replay.cpp", "MNMREP01"),
    ("codec_mnmdr01", "game/simulation/doors_gates.cpp", "MNMDR01"),
    ("sim_campaign_progression", "game/simulation/campaign_progression.cpp", "canonicalInstalledCampaignTopology"),
    ("sim_campaign_playthrough", "game/simulation/campaign_playthrough.cpp", "CampaignPlaythroughSession"),
    ("sim_grimoire_research", "game/simulation/grimoire_research.cpp", "canonicalInstalledSpellRecipes"),
    ("sim_difficulty_artifacts", "game/simulation/difficulty_artifacts.cpp", "canonicalInstalledArtifactCatalog"),
    ("sim_doors_gates", "game/simulation/doors_gates.cpp", "DoorGateSystem"),
    ("assets_encrypted_cfg", "assets/encrypted_cfg_catalog.cpp", "decodeObjectCatalog"),
    ("assets_ui_config", "assets/ui_config_catalog.cpp", "loadCursorConfigCatalog"),
    ("assets_grimoire_catalog", "assets/grimoire_catalog.cpp", "loadGrimoireCatalog"),
    ("assets_multiplayer_catalog", "assets/multiplayer_catalog.cpp", "loadMultiplayerCatalog"),
    ("assets_scenario_script", "assets/scenario_script.cpp", "loadScenarioScript"),
    ("render_spell_vfx", "renderer/scenes/spell_vfx.cpp", "emitSpellVfxDraws"),
    ("render_sprite_printfx", "renderer/scenes/sprite_printfx.cpp", "transformColorLut"),
    ("render_ambient_weather", "renderer/scenes/ambient_weather.cpp", "emitAmbientEnvironmentDraws"),
    ("audio_sound_catalog", "audio/sound_catalog.cpp", "canonicalPlayerSpellIds"),
    ("audio_realm_music", "audio/realm_music_controller.cpp", "RealmMusicController"),
    ("ui_pure_native_battle", "apps/qt-shell/pure_native_battle.cpp", "PureNativeBattleWindow"),
    ("ui_pure_native_campaign", "apps/qt-shell/pure_native_campaign.cpp", "PureNativeCampaignWindow"),
    ("ui_pure_native_fmv", "apps/qt-shell/pure_native_fmv_widget.cpp", "PureNativeFmvWidget"),
)


@dataclasses.dataclass(frozen=True)
class AuditViolation:
    category: str
    location: str
    detail: str

    def to_dict(self) -> dict[str, str]:
        return {
            "category": self.category,
            "location": self.location,
            "detail": self.detail,
        }


def strip_cpp_comments_and_strings(source: str) -> str:
    """Replace C/C++ comments and string/char literals with spaces, preserving line count."""
    out: list[str] = []
    i = 0
    n = len(source)
    while i < n:
        ch = source[i]
        nxt = source[i + 1] if i + 1 < n else ""
        if ch == "/" and nxt == "/":
            out.append("  ")
            i += 2
            while i < n and source[i] != "\n":
                out.append(" ")
                i += 1
        elif ch == "/" and nxt == "*":
            out.append("  ")
            i += 2
            while i < n:
                if source[i] == "*" and i + 1 < n and source[i + 1] == "/":
                    out.append("  ")
                    i += 2
                    break
                out.append("\n" if source[i] == "\n" else " ")
                i += 1
        elif ch in ('"', "'"):
            quote = ch
            out.append(" ")
            i += 1
            while i < n:
                c = source[i]
                if c == "\\" and i + 1 < n:
                    out.append("  ")
                    i += 2
                    continue
                if c == quote:
                    out.append(" ")
                    i += 1
                    break
                out.append("\n" if c == "\n" else " ")
                i += 1
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def _iter_pure_native_sources(root: Path) -> list[Path]:
    files: list[Path] = []
    for rel_dir in PURE_NATIVE_SOURCE_DIRS:
        base = root / rel_dir
        if not base.is_dir():
            continue
        for ext in ("*.hpp", "*.cpp", "*.h", "*.c"):
            for path in sorted(base.glob(ext)):
                if rel_dir == "audio" and path.name in EXCLUDED_BRIDGE_BASENAMES:
                    continue
                files.append(path)
    qt_dir = root / "apps/qt-shell"
    if qt_dir.is_dir():
        for ext in ("pure_native_*.hpp", "pure_native_*.cpp"):
            files.extend(sorted(qt_dir.glob(ext)))
    return files


def audit_pure_native_sources(root: Path) -> dict[str, Any]:
    """Scan pure-native C/C++ sources for forbidden Wine, Win32, runtime/, or compat/ refs."""
    files = _iter_pure_native_sources(root)
    violations: list[AuditViolation] = []

    for path in files:
        rel = path.relative_to(root).as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")

        # 1. Check raw #include directives (comments stripped only before line check).
        for line_no, line in enumerate(text.splitlines(), 1):
            m = FORBIDDEN_INCLUDE_RE.match(line)
            if not m:
                continue
            inc = m.group(1).replace("\\", "/")
            for rule_name, pattern in FORBIDDEN_INCLUDE_TARGET_RES:
                if pattern.search(inc):
                    violations.append(
                        AuditViolation(
                            category=rule_name,
                            location=f"{rel}:{line_no}",
                            detail=f"Forbidden include in pure-native source: {line.strip()}",
                        )
                    )

        # 2. Check stripped code (no comments/strings) for direct Win32/Wine calls.
        code_only = strip_cpp_comments_and_strings(text)
        for line_no, line in enumerate(code_only.splitlines(), 1):
            for rule_name, pattern in FORBIDDEN_CODE_TOKEN_RES:
                m = pattern.search(line)
                if m:
                    violations.append(
                        AuditViolation(
                            category=rule_name,
                            location=f"{rel}:{line_no}",
                            detail=f"Forbidden token in pure-native code: {m.group(0)}",
                        )
                    )

    return {
        "files_scanned": len(files),
        "violations": [v.to_dict() for v in violations],
        "passed": len(violations) == 0 and len(files) > 0,
    }


def _extract_cmake_target_link_blocks(text: str, target_name: str) -> list[tuple[int, str]]:
    """Return (line_number, block_text) for target_link_libraries(<target_name> ...)."""
    results: list[tuple[int, str]] = []
    pattern = re.compile(
        rf"target_link_libraries\s*\(\s*{re.escape(target_name)}\b([^)]*)\)",
        re.DOTALL,
    )
    for m in pattern.finditer(text):
        line_no = text[: m.start()].count("\n") + 1
        results.append((line_no, m.group(1)))
    return results


def audit_cmake_targets(root: Path) -> dict[str, Any]:
    """Audit pure-native CMakeLists files & Qt pure-native library targets for clean linkage."""
    violations: list[AuditViolation] = []
    checked_files: list[str] = []

    for rel in PURE_NATIVE_CMAKE_FILES:
        path = root / rel
        if not path.is_file():
            violations.append(
                AuditViolation("missing-cmake", rel, "Expected pure-native CMakeLists.txt missing")
            )
            continue
        checked_files.append(rel)
        text = path.read_text(encoding="utf-8", errors="replace")
        for line_no, raw_line in enumerate(text.splitlines(), 1):
            line = raw_line.split("#", 1)[0]
            low = line.lower()
            for tok in FORBIDDEN_CMAKE_LINK_TOKENS:
                if tok in low:
                    violations.append(
                        AuditViolation(
                            category="cmake-forbidden-link",
                            location=f"{rel}:{line_no}",
                            detail=f"Pure-native CMake references '{tok}': {line.strip()}",
                        )
                    )

    qt_cmake = root / "apps/qt-shell/CMakeLists.txt"
    checked_qt_targets: list[str] = []
    if qt_cmake.is_file():
        checked_files.append("apps/qt-shell/CMakeLists.txt")
        text = qt_cmake.read_text(encoding="utf-8", errors="replace")
        for target in PURE_NATIVE_QT_TARGETS:
            blocks = _extract_cmake_target_link_blocks(text, target)
            if not blocks:
                violations.append(
                    AuditViolation(
                        category="missing-pure-native-target",
                        location="apps/qt-shell/CMakeLists.txt",
                        detail=f"Expected pure-native target '{target}' not found",
                    )
                )
                continue
            checked_qt_targets.append(target)
            for line_no, block in blocks:
                low = block.lower()
                for tok in FORBIDDEN_CMAKE_LINK_TOKENS:
                    if tok in low:
                        violations.append(
                            AuditViolation(
                                category="cmake-forbidden-link",
                                location=f"apps/qt-shell/CMakeLists.txt:{line_no}",
                                detail=f"Target '{target}' links forbidden dependency '{tok}'",
                            )
                        )
    else:
        violations.append(
            AuditViolation(
                "missing-cmake",
                "apps/qt-shell/CMakeLists.txt",
                "Expected apps/qt-shell/CMakeLists.txt missing",
            )
        )

    return {
        "checked_files": checked_files,
        "checked_pure_native_qt_targets": checked_qt_targets,
        "violations": [v.to_dict() for v in violations],
        "passed": len(violations) == 0,
    }


def _default_elf_inspector(binary_path: Path) -> tuple[list[str], str | None]:
    """Return (needed_shared_libs, error_message) using readelf or ldd."""
    if not binary_path.is_file():
        return [], f"Binary not found: {binary_path}"
    readelf = shutil.which("readelf")
    if readelf:
        proc = subprocess.run(
            [readelf, "-d", str(binary_path)],
            text=True,
            capture_output=True,
            check=False,
        )
        if proc.returncode != 0:
            return [], f"readelf failed ({proc.returncode}): {proc.stderr.strip()}"
        libs = re.findall(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]", proc.stdout)
        return libs, None
    ldd = shutil.which("ldd")
    if ldd:
        proc = subprocess.run(
            [ldd, str(binary_path)],
            text=True,
            capture_output=True,
            check=False,
        )
        if proc.returncode != 0:
            return [], f"ldd failed ({proc.returncode}): {proc.stderr.strip()}"
        libs = []
        for line in proc.stdout.splitlines():
            tok = line.strip().split(" ", 1)[0]
            if tok:
                libs.append(tok)
        return libs, None
    return [], "Neither readelf nor ldd available on PATH"


def audit_elf_binaries(
    binaries: Sequence[Path],
    inspector: Callable[[Path], tuple[list[str], str | None]] = _default_elf_inspector,
) -> dict[str, Any]:
    """Verify compiled pure-native ELF binaries have zero Wine/Win32 shared-library linkage."""
    checked: list[dict[str, Any]] = []
    violations: list[AuditViolation] = []

    for bin_path in binaries:
        libs, err = inspector(bin_path)
        if err is not None:
            violations.append(
                AuditViolation("elf-inspection-error", str(bin_path), err)
            )
            checked.append({"binary": str(bin_path), "needed": [], "error": err})
            continue
        bad_libs = [lib for lib in libs if FORBIDDEN_ELF_LIB_RE.search(lib)]
        for lib in bad_libs:
            violations.append(
                AuditViolation(
                    category="elf-forbidden-library",
                    location=str(bin_path),
                    detail=f"ELF binary links forbidden Wine/Win32 library: {lib}",
                )
            )
        checked.append({"binary": str(bin_path), "needed": libs, "bad_libs": bad_libs})

    return {
        "binaries_checked": len(binaries),
        "results": checked,
        "violations": [v.to_dict() for v in violations],
        "passed": len(violations) == 0,
    }


def audit_legacy_multiplayer_routing(root: Path) -> dict[str, Any]:
    """Verify legacy multiplayer selection still routes to its existing backend."""
    violations: list[AuditViolation] = []
    main_cpp = root / "apps/qt-shell/main.cpp"
    qt_cmake = root / "apps/qt-shell/CMakeLists.txt"

    found_main: list[str] = []
    if main_cpp.is_file():
        txt = main_cpp.read_text(encoding="utf-8", errors="replace")
        for marker in LEGACY_MULTIPLAYER_MAIN_MARKERS:
            if marker in txt:
                found_main.append(marker)
            else:
                violations.append(
                    AuditViolation(
                        category="legacy-multiplayer-routing-missing",
                        location="apps/qt-shell/main.cpp",
                        detail=f"Missing legacy multiplayer routing marker: {marker}",
                    )
                )
    else:
        violations.append(
            AuditViolation("missing-file", "apps/qt-shell/main.cpp", "Missing qt-shell main.cpp")
        )

    found_cmake: list[str] = []
    if qt_cmake.is_file():
        txt = qt_cmake.read_text(encoding="utf-8", errors="replace")
        for marker in LEGACY_MULTIPLAYER_CMAKE_MARKERS:
            if marker in txt:
                found_cmake.append(marker)
            else:
                violations.append(
                    AuditViolation(
                        category="legacy-multiplayer-target-missing",
                        location="apps/qt-shell/CMakeLists.txt",
                        detail=f"Missing legacy multiplayer build/test target: {marker}",
                    )
                )
    else:
        violations.append(
            AuditViolation(
                "missing-file", "apps/qt-shell/CMakeLists.txt", "Missing qt-shell CMakeLists.txt"
            )
        )

    return {
        "main_markers_present": len(found_main),
        "main_markers_expected": len(LEGACY_MULTIPLAYER_MAIN_MARKERS),
        "cmake_markers_present": len(found_cmake),
        "cmake_markers_expected": len(LEGACY_MULTIPLAYER_CMAKE_MARKERS),
        "violations": [v.to_dict() for v in violations],
        "passed": len(violations) == 0,
    }


def audit_native_modules(root: Path) -> dict[str, Any]:
    """Verify presence of required native simulation, codec, asset, audio, render & UI modules."""
    present: list[str] = []
    missing: list[dict[str, str]] = []
    for key, rel_path, symbol in REQUIRED_NATIVE_MODULES:
        p = root / rel_path
        if p.is_file() and symbol in p.read_text(encoding="utf-8", errors="replace"):
            present.append(key)
        else:
            missing.append({"module": key, "path": rel_path, "expected_symbol": symbol})

    return {
        "present_count": len(present),
        "expected_count": len(REQUIRED_NATIVE_MODULES),
        "present": present,
        "missing": missing,
        "passed": len(missing) == 0,
    }


def _find_case_insensitive(directory: Path, filename: str) -> Path | None:
    direct = directory / filename
    if direct.is_file():
        return direct
    if not directory.is_dir():
        return None
    target = filename.lower()
    for entry in directory.iterdir():
        if entry.is_file() and entry.name.lower() == target:
            return entry
    return None


def _audit_sounds_ini(media_root: Path) -> dict[str, Any]:
    sounds_dir = media_root / "Sounds"
    ini = _find_case_insensitive(sounds_dir, "Sounds.ini")
    if ini is None:
        return {
            "present": False,
            "ini_entries": 0,
            "playable_concrete_wavs": 0,
            "random_groups": 0,
            "missing_ids": [],
        }

    wav_stems = {
        p.stem.lower()
        for p in sounds_dir.iterdir()
        if p.is_file() and p.suffix.lower() == ".wav"
    }
    section = ""
    sounds: dict[int, str] = {}
    groups: dict[int, list[int]] = {}
    for raw in ini.read_text(encoding="latin-1", errors="replace").splitlines():
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().lower()
            continue
        if "=" not in line:
            continue
        k, v = [part.strip() for part in line.split("=", 1)]
        if section == "sounds" and k.isdigit():
            sounds[int(k)] = v.strip("'")
        elif section == "randomised" and k.isdigit():
            members = [int(tok.strip()) for tok in v.split(",") if tok.strip().isdigit()]
            if members:
                groups[int(k)] = members

    playable_concrete = 0
    missing_ids: list[int] = []
    for sid, name in sorted(sounds.items()):
        if sid in groups:
            continue
        if name.lower() in wav_stems:
            playable_concrete += 1
        else:
            missing_ids.append(sid)

    return {
        "present": True,
        "ini_entries": len(sounds),
        "playable_concrete_wavs": playable_concrete,
        "random_groups": len(groups),
        "missing_ids": missing_ids,
    }


def audit_installed_media_denominator(media_root: Path) -> dict[str, Any]:
    """Audit the installed game content denominator against S7/S8 requirements."""
    missing: list[str] = []

    # 1. 36 campaign scripts + Celtic 9 tutorial + 3 RealmView.cfg files.
    campaign_scripts_found = 0
    realm_views_found = 0
    for realm, count in REALM_SCRIPT_COUNTS:
        realm_dir = media_root / "Realms" / realm
        if _find_case_insensitive(realm_dir, "RealmView.cfg"):
            realm_views_found += 1
        else:
            missing.append(f"Realms/{realm}/RealmView.cfg")
        for rid in range(1, count + 1):
            fname = f"{realm}Script{rid}.CFG"
            if _find_case_insensitive(realm_dir, fname):
                campaign_scripts_found += 1
            else:
                missing.append(f"Realms/{realm}/{fname}")

    tutorial_present = _find_case_insensitive(media_root / "Realms/Celtic", "CelticScript9.CFG") is not None
    if not tutorial_present:
        missing.append("Realms/Celtic/CelticScript9.CFG")

    # 2. 11/11 Encrypted CFGs & 12/12 Plain CFGs.
    enc_dir = media_root / "CFG/Encrypted"
    encrypted_found = 0
    for cfg in ENCRYPTED_CFGS:
        if _find_case_insensitive(enc_dir, cfg):
            encrypted_found += 1
        else:
            missing.append(f"CFG/Encrypted/{cfg}")

    cfg_dir = media_root / "CFG"
    plain_found = 0
    for cfg in PLAIN_CFGS:
        if _find_case_insensitive(cfg_dir, cfg):
            plain_found += 1
        else:
            missing.append(f"CFG/{cfg}")

    # 3. 5/5 Campaign FMV AVI cutscenes.
    fmv_dir = media_root / "FMV"
    fmvs_found = 0
    for fmv in CAMPAIGN_FMVS:
        if _find_case_insensitive(fmv_dir, fmv):
            fmvs_found += 1
        else:
            missing.append(f"FMV/{fmv}")

    # 4. Grimoire.txt & Wizards/_start.wzd.
    grimoire_present = _find_case_insensitive(media_root / "Interface/Grimoire", "Grimoire.txt") is not None
    if not grimoire_present:
        missing.append("Interface/Grimoire/Grimoire.txt")
    starter_wzd_present = _find_case_insensitive(media_root / "Wizards", "_start.wzd") is not None
    if not starter_wzd_present:
        missing.append("Wizards/_start.wzd")

    # 5. Sounds/Sounds.ini & playable WAV corpus (known original missing ID 1016 Stream allowed).
    sounds_summary = _audit_sounds_ini(media_root)
    if not sounds_summary["present"]:
        missing.append("Sounds/Sounds.ini")
    unexpected_missing_sounds = [sid for sid in sounds_summary["missing_ids"] if sid != 1016]
    for sid in unexpected_missing_sounds:
        missing.append(f"Sounds/Sounds.ini#{sid}")

    return {
        "media_root": str(media_root),
        "campaign_scripts": {"found": campaign_scripts_found, "expected": 36},
        "tutorial_script_present": tutorial_present,
        "realm_views": {"found": realm_views_found, "expected": 3},
        "encrypted_cfgs": {"found": encrypted_found, "expected": len(ENCRYPTED_CFGS)},
        "plain_cfgs": {"found": plain_found, "expected": len(PLAIN_CFGS)},
        "campaign_fmvs": {"found": fmvs_found, "expected": len(CAMPAIGN_FMVS)},
        "grimoire_txt_present": grimoire_present,
        "starter_wizard_present": starter_wzd_present,
        "sounds": sounds_summary,
        "missing": missing,
        "passed": len(missing) == 0,
    }


def run_s8_readiness_audit(
    root: Path,
    media_root: Path | None = None,
    elf_binaries: Sequence[Path] = (),
    elf_inspector: Callable[[Path], tuple[list[str], str | None]] = _default_elf_inspector,
) -> dict[str, Any]:
    """Run all Stage S8 readiness checks and synthesize the three S8 verdicts."""
    root = root.resolve()
    source_audit = audit_pure_native_sources(root)
    cmake_audit = audit_cmake_targets(root)
    elf_audit = audit_elf_binaries(elf_binaries, inspector=elf_inspector)
    multiplayer_audit = audit_legacy_multiplayer_routing(root)
    modules_audit = audit_native_modules(root)
    media_audit = (
        audit_installed_media_denominator(media_root.resolve())
        if media_root is not None
        else None
    )

    wine_free_ok = (
        source_audit["passed"]
        and cmake_audit["passed"]
        and elf_audit["passed"]
        and multiplayer_audit["passed"]
    )
    content_ok = modules_audit["passed"] and (media_audit is None or media_audit["passed"])

    # Three independent S8 verdicts per docs/native-simulation-plan.md.
    verdicts = {
        "wine_dependency": {
            "status": "PASS" if wine_free_ok else "FAIL",
            "summary": (
                "Pure-native single-player & skirmish sources, CMake targets, and inspected "
                "ELF binaries contain zero Wine/PE32/runtime/compat dependencies; legacy "
                "multiplayer routing remains intact."
                if wine_free_ok
                else "One or more Wine/PE32 linkage or legacy multiplayer routing violations detected."
            ),
        },
        "content_coverage": {
            "status": "PASS" if content_ok else "FAIL",
            "summary": (
                f"Native modules {modules_audit['present_count']}/{modules_audit['expected_count']}"
                + (
                    f"; installed media verified ({media_audit['campaign_scripts']['found']}/36 regions, "
                    f"{media_audit['encrypted_cfgs']['found']}/{media_audit['encrypted_cfgs']['expected']} encrypted CFGs, "
                    f"{media_audit['plain_cfgs']['found']}/{media_audit['plain_cfgs']['expected']} plain CFGs, "
                    f"{media_audit['campaign_fmvs']['found']}/{media_audit['campaign_fmvs']['expected']} FMVs, "
                    f"{media_audit['sounds']['playable_concrete_wavs']} concrete WAVs)."
                    if media_audit is not None
                    else "; installed media denominator not inspected (pass --media to verify)."
                )
            ),
        },
        "simulation_and_player_acceptance": {
            "status": "READY_FOR_ACCEPTANCE_SIGN_OFF" if (wine_free_ok and content_ok) else "BLOCKED",
            "pe32_live_equivalence_promoted": False,
            "summary": (
                "Static/headless pure-native readiness gates pass. Live M1 OpenGL interactive "
                "player sign-off and any remaining PE32 native-policy parity promotions remain "
                "explicit runtime acceptance steps."
                if (wine_free_ok and content_ok)
                else "Blocked by failing Wine-dependency or content-coverage audit checks."
            ),
        },
    }

    return {
        "schema": "mnm.s8-readiness-audit.v1",
        "root": str(root),
        "verdicts": verdicts,
        "checks": {
            "pure_native_sources": source_audit,
            "cmake_targets": cmake_audit,
            "elf_binaries": elf_audit,
            "legacy_multiplayer_routing": multiplayer_audit,
            "native_modules": modules_audit,
            "installed_media": media_audit,
        },
        "overall_gate_passed": wine_free_ok and content_ok,
    }


def format_markdown_report(report: dict[str, Any]) -> str:
    """Render a concise Markdown summary of the S8 readiness audit."""
    v = report["verdicts"]
    c = report["checks"]
    lines = [
        "# Stage S8 Pure-Native Readiness Audit",
        "",
        f"- **Wine-dependency verdict:** `{v['wine_dependency']['status']}` — {v['wine_dependency']['summary']}",
        f"- **Content-coverage verdict:** `{v['content_coverage']['status']}` — {v['content_coverage']['summary']}",
        f"- **Simulation & player acceptance:** `{v['simulation_and_player_acceptance']['status']}` — {v['simulation_and_player_acceptance']['summary']}",
        "",
        "## Check Breakdown",
        f"- Pure-native C/C++ sources scanned: `{c['pure_native_sources']['files_scanned']}` "
        f"(violations: `{len(c['pure_native_sources']['violations'])}`)",
        f"- Pure-native CMake files checked: `{len(c['cmake_targets']['checked_files'])}` "
        f"(Qt targets: `{', '.join(c['cmake_targets']['checked_pure_native_qt_targets'])}`, "
        f"violations: `{len(c['cmake_targets']['violations'])}`)",
        f"- Compiled ELF binaries checked: `{c['elf_binaries']['binaries_checked']}` "
        f"(violations: `{len(c['elf_binaries']['violations'])}`)",
        f"- Legacy multiplayer routing markers: "
        f"`{c['legacy_multiplayer_routing']['main_markers_present']}/{c['legacy_multiplayer_routing']['main_markers_expected']}` main, "
        f"`{c['legacy_multiplayer_routing']['cmake_markers_present']}/{c['legacy_multiplayer_routing']['cmake_markers_expected']}` CMake",
        f"- Required native modules & codecs: `{c['native_modules']['present_count']}/{c['native_modules']['expected_count']}`",
    ]
    media = c.get("installed_media")
    if media is not None:
        lines.extend(
            [
                f"- Installed media (`{media['media_root']}`): "
                f"`{media['campaign_scripts']['found']}/36` campaign scripts, "
                f"`{media['realm_views']['found']}/3` RealmView.cfg, "
                f"`{media['encrypted_cfgs']['found']}/{media['encrypted_cfgs']['expected']}` encrypted CFGs, "
                f"`{media['plain_cfgs']['found']}/{media['plain_cfgs']['expected']}` plain CFGs, "
                f"`{media['campaign_fmvs']['found']}/{media['campaign_fmvs']['expected']}` FMVs, "
                f"`{media['sounds']['playable_concrete_wavs']}` concrete WAVs "
                f"(missing: `{len(media['missing'])}`)",
            ]
        )
    return "\n".join(lines) + "\n"
