#!/usr/bin/env python3
"""Exercise the body export CLI with independently encoded v2 observations."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from scene_actor_observation import crc32c


def words(values):
    return struct.pack(f"<{len(values)}I", *values)


class BodyExport(unittest.TestCase):
    def setUp(self):
        self.actor = [0] * 200
        self.actor[:9] = [3, 10, 0xffffffff, 1, 180, 0, 10, 11, 2]
        self.actor[12:14] = [1, 1]
        self.actor[16] = 1
        self.actor[28:32] = [0, 999, 4, 0xfffffffb]
        self.actor[160] = 240
        self.actor[172] = 0
        self.context = dict(session="1030303000000002", generation="0000000300000004",
                            tick=11, actors=[dict(slot=3, allocation=7, fine=[322, 350, 33])])

    def run_export(self, complete=True):
        payload = words(self.actor)
        frame = [0] * 32
        frame[:14] = [128 + len(payload), 1, 4, 3, 2, 0x10303030, 9,
                      2000, 88, 3, 1, 19, 256, 1]
        frame[16:20] = [22, 7, 640, 480]
        frame[22:25] = [3, 1, crc32c(payload)]
        data = (b"MNMSAO02" + words([2, 64, 0x40209ca7, 8192, 800, 80, 256 * 1024**2]
                                    + [0] * 7) + words(frame) + payload)
        if complete:
            data += b"MNMSAOE2" + words([2, 64, 1, len(data), 0, 9] + [0] * 8)
        with tempfile.TemporaryDirectory() as directory:
            observation, context = (Path(directory) / p for p in ("actor.bin", "context.json"))
            observation.write_bytes(data)
            context.write_text(json.dumps(self.context))
            return subprocess.run(
                [sys.executable, "-B", str(ROOT / "tools/export-redcap-body-frame.py"),
                 str(observation), str(context)], capture_output=True, text=True)

    def test_body_frame_and_signed_offset(self):
        result = self.run_export()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout), dict(
            version=1, session=self.context["session"], generation=self.context["generation"],
            view=3, tick=11, actors=[dict(slot=3, allocation=7, owner=-1, health=180,
                                         cell=[10, 11, 2], fine=[322, 350, 33],
                                         frame=0, offset=[4, -5])]))

    def test_wrong_generation_and_session(self):
        self.context["generation"] = "0000000300000005"
        self.assertIn("Missing observed source generation", self.run_export().stderr)
        self.context["session"] = "1030303000000003"
        self.assertIn("session/version", self.run_export().stderr)

    def test_duplicate_actor_and_unsupported_body(self):
        self.context["actors"] *= 2
        self.assertIn("Missing ordinary Redcap body", self.run_export().stderr)
        self.context["actors"].pop()
        self.actor[1] = 2
        self.assertIn("Missing ordinary Redcap body", self.run_export().stderr)

    def test_incomplete_capture_refuses(self):
        self.assertIn("Missing actor terminal closure", self.run_export(complete=False).stderr)


if __name__ == "__main__":
    unittest.main()
