#!/usr/bin/env python3
"""Tests and negative controls for tools/s8_readiness_audit.py and audit-s8-readiness.py."""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import s8_readiness_audit as audit  # noqa: E402


def _make_minimal_clean_repo(base: Path) -> None:
    """Populate a minimal passing synthetic repository layout."""
    for rel_dir in audit.PURE_NATIVE_SOURCE_DIRS:
        (base / rel_dir).mkdir(parents=True, exist_ok=True)
    (base / "apps/qt-shell").mkdir(parents=True, exist_ok=True)

    # Required CMake files
    for rel in audit.PURE_NATIVE_CMAKE_FILES:
        p = base / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text("# clean native cmake\nadd_library(example STATIC foo.cpp)\n", encoding="utf-8")

    qt_cmake = base / "apps/qt-shell/CMakeLists.txt"
    qt_cmake_lines = [
        "add_library(mnm-main-menu STATIC a.cpp)",
        "target_link_libraries(mnm-main-menu PUBLIC Qt6::Widgets)",
        "add_library(mnm-pure-native-battle STATIC pure_native_battle.cpp)",
        "target_link_libraries(mnm-pure-native-battle PUBLIC mnm-main-menu)",
        "add_library(mnm-pure-native-campaign STATIC pure_native_campaign.cpp)",
        "target_link_libraries(mnm-pure-native-campaign PUBLIC mnm-pure-native-battle)",
        "add_library(mnm-native-playback STATIC native_playback.cpp)",
        "target_link_libraries(mnm-native-playback PUBLIC Qt6::Multimedia)",
        "add_executable(mnm-native native_main.cpp gl_viewport.cpp)",
        "target_link_libraries(mnm-native PRIVATE mnm-pure-native-campaign mnm-pure-native-battle)",
        "add_executable(mnm-qt-shell main.cpp live_multiplayer_controller.cpp "
        "live_host_lobby_controller.cpp live_session_selection_controller.cpp)",
        "add_executable(menu-multiplayer-bridge-test test.cpp)",
    ]
    qt_cmake.write_text("\n".join(qt_cmake_lines) + "\n", encoding="utf-8")

    main_cpp = base / "apps/qt-shell/main.cpp"
    main_cpp.write_text(
        "\n".join(audit.LEGACY_MULTIPLAYER_MAIN_MARKERS) + "\n",
        encoding="utf-8",
    )

    # Required native modules with expected symbols
    for _, rel_path, symbol in audit.REQUIRED_NATIVE_MODULES:
        p = base / rel_path
        p.parent.mkdir(parents=True, exist_ok=True)
        existing = p.read_text(encoding="utf-8") if p.is_file() else ""
        if symbol not in existing:
            p.write_text(existing + f"// {symbol}\nvoid marker_{symbol}() {{}}\n", encoding="utf-8")


def _make_minimal_media(media: Path) -> None:
    """Populate a minimal complete installed-media denominator tree."""
    for realm, count in audit.REALM_SCRIPT_COUNTS:
        rdir = media / "Realms" / realm
        rdir.mkdir(parents=True, exist_ok=True)
        (rdir / "RealmView.cfg").write_text("[REALM]\n", encoding="utf-8")
        for i in range(1, count + 1):
            (rdir / f"{realm}Script{i}.CFG").write_text("[EVENT_1]\n", encoding="utf-8")
    (media / "Realms/Celtic/CelticScript9.CFG").write_text("[EVENT_1]\n", encoding="utf-8")

    enc_dir = media / "CFG/Encrypted"
    enc_dir.mkdir(parents=True, exist_ok=True)
    for cfg in audit.ENCRYPTED_CFGS:
        (enc_dir / cfg).write_bytes(b"packed")

    cfg_dir = media / "CFG"
    for cfg in audit.PLAIN_CFGS:
        (cfg_dir / cfg).write_text("[HEADER]\n", encoding="utf-8")

    fmv_dir = media / "FMV"
    fmv_dir.mkdir(parents=True, exist_ok=True)
    for fmv in audit.CAMPAIGN_FMVS:
        (fmv_dir / fmv).write_bytes(b"RIFF")

    (media / "Interface/Grimoire").mkdir(parents=True, exist_ok=True)
    (media / "Interface/Grimoire/Grimoire.txt").write_text("~C1\n", encoding="utf-8")
    (media / "Wizards").mkdir(parents=True, exist_ok=True)
    (media / "Wizards/_start.wzd").write_text("[WIZARD]\n", encoding="utf-8")

    sdir = media / "Sounds"
    sdir.mkdir(parents=True, exist_ok=True)
    (sdir / "Sounds.ini").write_text(
        "[Sounds]\n"
        "701='Generic spell cast'\n"
        "1016='Stream'\n"
        "[Randomised]\n"
        "903=701\n",
        encoding="utf-8",
    )
    (sdir / "Generic spell cast.wav").write_bytes(b"RIFF")


class S8ReadinessAuditTests(unittest.TestCase):
    def test_real_repo_passes_strict_audit(self) -> None:
        # Resolve installed media from either this checkout or main worktree parent.
        media_candidates = [
            REPO_ROOT / "working/game-nocd",
            REPO_ROOT.parent.parent / "game-nocd",
        ]
        media_root = next((p for p in media_candidates if (p / "Realms").is_dir()), None)

        report = audit.run_s8_readiness_audit(REPO_ROOT, media_root=media_root)
        self.assertTrue(report["overall_gate_passed"], json.dumps(report, indent=2))
        self.assertEqual(report["verdicts"]["wine_dependency"]["status"], "PASS")
        self.assertEqual(report["verdicts"]["content_coverage"]["status"], "PASS")
        self.assertEqual(
            report["verdicts"]["simulation_and_player_acceptance"]["status"],
            "READY_FOR_ACCEPTANCE_SIGN_OFF",
        )
        self.assertFalse(
            report["verdicts"]["simulation_and_player_acceptance"]["pe32_live_equivalence_promoted"]
        )
        self.assertGreaterEqual(report["checks"]["pure_native_sources"]["files_scanned"], 90)
        self.assertEqual(report["checks"]["pure_native_sources"]["violations"], [])
        self.assertEqual(report["checks"]["cmake_targets"]["violations"], [])
        self.assertTrue(report["checks"]["legacy_multiplayer_routing"]["passed"])
        self.assertEqual(
            report["checks"]["native_modules"]["present_count"],
            report["checks"]["native_modules"]["expected_count"],
        )

        if media_root is not None:
            m = report["checks"]["installed_media"]
            self.assertIsNotNone(m)
            self.assertTrue(m["passed"], m["missing"])
            self.assertEqual(m["campaign_scripts"]["found"], 36)
            self.assertEqual(m["encrypted_cfgs"]["found"], 11)
            self.assertEqual(m["plain_cfgs"]["found"], 12)
            self.assertEqual(m["campaign_fmvs"]["found"], 5)
            self.assertEqual(m["sounds"]["playable_concrete_wavs"], 343)

        # Exercise CLI in both JSON and Markdown modes with --strict.
        cmd = [sys.executable, str(REPO_ROOT / "tools/audit-s8-readiness.py"), "--root", str(REPO_ROOT), "--strict"]
        if media_root is not None:
            cmd.extend(["--media", str(media_root)])
        proc_json = subprocess.run(cmd, text=True, capture_output=True, check=False)
        self.assertEqual(proc_json.returncode, 0, proc_json.stderr)
        parsed = json.loads(proc_json.stdout)
        self.assertTrue(parsed["overall_gate_passed"])

        proc_md = subprocess.run(cmd + ["--markdown"], text=True, capture_output=True, check=False)
        self.assertEqual(proc_md.returncode, 0, proc_md.stderr)
        self.assertIn("Stage S8 Pure-Native Readiness Audit", proc_md.stdout)
        self.assertIn("Wine-dependency verdict:", proc_md.stdout)

    def test_strip_comments_and_strings_prevents_false_positives_and_catches_real_calls(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            _make_minimal_clean_repo(base)

            # Comments and string literals mentioning Win32 names must NOT trigger violations.
            clean_cpp = base / "game/simulation/clean_comment.cpp"
            clean_cpp.write_text(
                "// Previously called DirectDrawCreate and LoadLibraryA in original binary\n"
                "/* wine_get_version note */\n"
                'const char* doc = "LoadLibraryA DirectSoundCreate";\n'
                "int ok() { return 0; }\n",
                encoding="utf-8",
            )
            res_ok = audit.audit_pure_native_sources(base)
            self.assertTrue(res_ok["passed"], res_ok["violations"])

            # Real forbidden includes and code calls MUST be caught.
            bad_cpp = base / "apps/qt-shell/pure_native_bad.cpp"
            bad_cpp.write_text(
                '#include "../../runtime/hook.h"\n'
                "#include <windows.h>\n"
                '#include "live_menu_session.hpp"\n'
                "void bad() { LoadLibraryA(nullptr); }\n",
                encoding="utf-8",
            )
            res_bad = audit.audit_pure_native_sources(base)
            self.assertFalse(res_bad["passed"])
            cats = {v["category"] for v in res_bad["violations"]}
            self.assertIn("runtime-hook-include", cats)
            self.assertIn("win32-directx-header", cats)
            self.assertIn("legacy-live-controller-include", cats)
            self.assertIn("win32-api-call", cats)

    def test_cmake_and_legacy_multiplayer_negative_controls(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            _make_minimal_clean_repo(base)
            media = base / "media"
            _make_minimal_media(media)

            # Baseline synthetic repo passes cleanly.
            ok_rep = audit.run_s8_readiness_audit(base, media_root=media)
            self.assertTrue(ok_rep["overall_gate_passed"], ok_rep)

            # Leak mnm-world-rolling into mnm-pure-native-battle -> CMake check fails!
            qt_cmake = base / "apps/qt-shell/CMakeLists.txt"
            qt_cmake.write_text(
                qt_cmake.read_text(encoding="utf-8").replace(
                    "target_link_libraries(mnm-pure-native-battle PUBLIC mnm-main-menu)",
                    "target_link_libraries(mnm-pure-native-battle PUBLIC mnm-main-menu mnm-world-rolling)",
                ),
                encoding="utf-8",
            )
            bad_cmake = audit.run_s8_readiness_audit(base, media_root=media)
            self.assertFalse(bad_cmake["checks"]["cmake_targets"]["passed"])
            self.assertEqual(bad_cmake["verdicts"]["wine_dependency"]["status"], "FAIL")

            # Remove LiveMultiplayerController from main.cpp -> legacy multiplayer check fails!
            main_cpp = base / "apps/qt-shell/main.cpp"
            main_cpp.write_text("// multiplayer removed\n", encoding="utf-8")
            bad_mp = audit.audit_legacy_multiplayer_routing(base)
            self.assertFalse(bad_mp["passed"])
            self.assertGreaterEqual(len(bad_mp["violations"]), 4)

            # CLI --strict must exit non-zero on failing repo.
            proc = subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "tools/audit-s8-readiness.py"),
                    "--root",
                    str(base),
                    "--media",
                    str(media),
                    "--strict",
                ],
                text=True,
                capture_output=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 1)

    def test_missing_media_denominator_negative_control(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            media = Path(td) / "media"
            _make_minimal_media(media)
            (media / "Realms/Medieval/MedievalScript16.CFG").unlink()
            (media / "FMV/Medieval.avi").unlink()
            (media / "CFG/Encrypted/objects.cfg").unlink()

            rep = audit.audit_installed_media_denominator(media)
            self.assertFalse(rep["passed"])
            self.assertEqual(rep["campaign_scripts"]["found"], 35)
            self.assertEqual(rep["campaign_fmvs"]["found"], 4)
            self.assertEqual(rep["encrypted_cfgs"]["found"], 10)
            self.assertIn("Realms/Medieval/MedievalScript16.CFG", rep["missing"])
            self.assertIn("FMV/Medieval.avi", rep["missing"])
            self.assertIn("CFG/Encrypted/objects.cfg", rep["missing"])

    def test_elf_binary_audit_positive_and_negative(self) -> None:
        # Mock clean native ELF vs Wine-linked ELF.
        clean_res = audit.audit_elf_binaries(
            [Path("/fake/mnm-native")],
            inspector=lambda _: (["libc.so.6", "libstdc++.so.6", "libQt6Widgets.so.6"], None),
        )
        self.assertTrue(clean_res["passed"])

        wine_res = audit.audit_elf_binaries(
            [Path("/fake/mnm-leaked")],
            inspector=lambda _: (["libc.so.6", "libwine.so.1", "ddraw.dll"], None),
        )
        self.assertFalse(wine_res["passed"])
        self.assertEqual(len(wine_res["violations"]), 2)

        # Real system ELF smoke check (readelf/ldd on /bin/true or python executable).
        real_elf = Path(shutil.which("true") or sys.executable)
        real_res = audit.audit_elf_binaries([real_elf])
        self.assertTrue(real_res["passed"], real_res["violations"])


if __name__ == "__main__":
    unittest.main()
