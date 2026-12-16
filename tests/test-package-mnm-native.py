#!/usr/bin/env python3
"""Unit tests for tools/package-mnm-native.py."""

from __future__ import annotations

import importlib.util
import json
import os
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools/package-mnm-native.py"


def load_module():
    spec = importlib.util.spec_from_file_location("package_mnm_native", TOOL_PATH)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class PackageMnmNativeTests(unittest.TestCase):
    def test_stage_bundle_and_launcher_dispatch(self) -> None:
        mod = load_module()
        with tempfile.TemporaryDirectory(prefix="mnm-pkg-test-") as td:
            tmp = Path(td)
            fake_bin = tmp / "mnm-native"
            fake_bin.write_text(
                "#!/usr/bin/env bash\n"
                "echo \"ARGS:$*\"\n"
                "echo \"MUSIC:${MNM_MUSIC_CATALOG:-}\"\n",
                encoding="utf-8",
            )
            fake_bin.chmod(0o755)

            assets_dir = tmp / "game-nocd"
            assets_dir.mkdir()
            saves_dir = tmp / "saves"
            saves_dir.mkdir()
            music_dir = tmp / "music"
            music_dir.mkdir()
            (music_dir / "manifest.json").write_text("{}", encoding="utf-8")

            dest = tmp / "bundle"
            manifest = mod.stage_bundle(
                repo_root=REPO_ROOT,
                binary=fake_bin,
                dest=dest,
                default_assets=assets_dir,
                default_saves=saves_dir,
                default_music=music_dir,
                skip_audit=True,
            )

            self.assertEqual(manifest["schema"], 1)
            self.assertTrue((dest / "bin/mnm-native").is_file())
            self.assertTrue((dest / "play-mnm-native.sh").is_file())
            self.assertTrue((dest / "mnm-native.desktop").is_file())
            self.assertTrue((dest / "bundle-manifest.json").is_file())

            # Executable bits set on binary and launcher.
            self.assertTrue(bool((dest / "play-mnm-native.sh").stat().st_mode & stat.S_IXUSR))
            self.assertTrue(bool((dest / "bin/mnm-native").stat().st_mode & stat.S_IXUSR))

            # Manifest round-trip matches returned dict.
            on_disk = json.loads((dest / "bundle-manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(on_disk["binary"]["sha256"], manifest["binary"]["sha256"])

            # Default launch injects --battle-assets and --campaign-saves and exports MNM_MUSIC_CATALOG.
            clean_env = {k: v for k, v in os.environ.items() if not k.startswith("MNM_")}
            proc = subprocess.run(
                [str(dest / "play-mnm-native.sh"), "--smoke-test"],
                capture_output=True,
                text=True,
                env=clean_env,
                check=True,
            )
            self.assertIn(f"--battle-assets {assets_dir}", proc.stdout)
            self.assertIn(f"--campaign-saves {saves_dir}", proc.stdout)
            self.assertIn("--smoke-test", proc.stdout)
            self.assertIn(f"MUSIC:{music_dir}", proc.stdout)

            # Battle mode launch injects --battle-assets but omits --campaign-saves.
            proc_battle = subprocess.run(
                [str(dest / "play-mnm-native.sh"), "--native-battle", "realm"],
                capture_output=True,
                text=True,
                env=clean_env,
                check=True,
            )
            self.assertIn(f"--battle-assets {assets_dir}", proc_battle.stdout)
            self.assertNotIn("--campaign-saves", proc_battle.stdout)

            # --help passes directly through without extra args.
            proc_help = subprocess.run(
                [str(dest / "play-mnm-native.sh"), "--help"],
                capture_output=True,
                text=True,
                env=clean_env,
                check=True,
            )
            self.assertIn("ARGS:--help", proc_help.stdout)

    def test_refuses_external_dest_without_flag(self) -> None:
        with tempfile.TemporaryDirectory(prefix="mnm-pkg-ext-") as td:
            proc = subprocess.run(
                [
                    "python3",
                    "-B",
                    str(TOOL_PATH),
                    "--dest",
                    str(Path(td) / "out"),
                    "--skip-audit",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("allow-external-dest", proc.stderr)


if __name__ == "__main__":
    unittest.main()
