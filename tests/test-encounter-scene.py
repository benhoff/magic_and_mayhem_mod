#!/usr/bin/env python3
"""Exercise the installed Plains encounter through native SceneSession."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path


def run(*command):
    result = subprocess.run(command, capture_output=True, text=True, timeout=300)
    if result.returncode:
        raise RuntimeError(f"{command[0]} failed ({result.returncode})\n{result.stderr}")
    return result.stdout


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("install", type=Path)
    args = parser.parse_args()
    build, install = args.build.resolve(), args.install.resolve()
    encounter = build / "encounter/native-encounter"
    scene = build / "native-scene-session"
    with tempfile.TemporaryDirectory(prefix="encounter-scene-") as scratch:
        root = Path(scratch)
        checkpoints = {}
        frames = {}
        hashes = {}
        for tick in (0, 24):
            checkpoint = root / f"tick-{tick}.mnw"
            image = root / f"tick-{tick}.png"
            run(encounter, "run", install, "0", "0", "12", "12", "17",
                str(tick), checkpoint)
            checkpoints[tick] = checkpoint
            frames[tick] = json.loads(run(scene, "--encounter", install, checkpoint, image))
            hashes[tick] = sha(image)
            require(frames[tick]["tick"] == tick and
                    {(actor["slot"], actor["generation"]) for actor in frames[tick]["actors"]}
                    == {(0, 1), (1, 1)},
                    f"Wrong rendered actor handles at tick {tick}")

        saved = root / "saved.mnw"
        controls = run(build / "encounter-scene-test", install, checkpoints[0],
                       checkpoints[24], saved).strip()
        require(sha(saved) == sha(checkpoints[24]), "Live Save differs from headless run")

        resumed = root / "resumed.mnw"
        run(encounter, "resume", saved, "0", resumed)
        resumed_image = root / "resumed.png"
        resumed_frame = json.loads(run(scene, "--encounter", install, resumed, resumed_image))
        require(sha(resumed) == sha(saved) and sha(resumed_image) == hashes[24]
                and resumed_frame == frames[24],
                "Cold resume changed world bytes, actor draws or frame pixels")
        require(hashes[0] != hashes[24] and frames[0]["actors"] != frames[24]["actors"],
                "Movement did not change draws and pixels")
        print(json.dumps({
            "success": True,
            "controls": controls,
            "frames": frames,
            "frame_sha256": hashes,
            "checkpoint_sha256": {tick: sha(path) for tick, path in checkpoints.items()},
            "cold_resume_identical": True
        }, indent=2))


if __name__ == "__main__":
    main()
