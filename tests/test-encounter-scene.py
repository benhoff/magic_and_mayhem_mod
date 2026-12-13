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


def check_overlap(build, install, pending_attack, root):
    live, cold = root / "overlap-live", root / "overlap-cold"
    live.mkdir()
    cold.mkdir()
    test = build / "encounter-scene-test"
    overlap = json.loads(run(test, "--overlap", install, pending_attack, live))
    replay = json.loads(run(test, "--overlap", install, live / "overlap.mnw", cold))
    require(overlap == replay, "Cold resume changed the overlap tick or displayed picks")
    require(overlap["tick"] > 0 and
            {tuple(overlap["front"]), tuple(overlap["rear"])} == {(0, 1), (1, 1)},
            "The ordered encounter did not find a two-Crocodile overlap")
    hashes = {name: sha(live / name) for name in ("overlap.mnw", "overlap.png", "panned.png")}
    require(all(sha(cold / name) == digest for name, digest in hashes.items()),
            "Cold resume changed the saved World or the frame at the same camera")
    require(hashes["overlap.png"] != hashes["panned.png"],
            "The paused pan did not change the rendered image")
    overlap["sha256"] = hashes
    overlap["cold_resume_identical"] = True
    return overlap


def check_overlap_attack(build, install, overlap_checkpoint, root):
    live, cold = root / "overlap-attack-live", root / "overlap-attack-cold"
    live.mkdir()
    cold.mkdir()
    test = build / "encounter-scene-test"
    attack = json.loads(run(test, "--overlap-attack", install, overlap_checkpoint, live))
    replay = json.loads(run(test, "--resume-overlap-attack", install, live / "pending.mnw", cold))
    require(attack == replay, "Cold resume changed the overlap Attack target or timing")
    milestones = ("pending", "step", "hit")
    hashes = {f"{name}.{ext}": sha(live / f"{name}.{ext}")
              for name in milestones for ext in ("mnw", "png")}
    require(all(sha(cold / name) == digest for name, digest in hashes.items()),
            "Cold resume changed the overlap Attack checkpoints or rendered frames")
    headless_step = root / "overlap-attack-headless-step.mnw"
    run(build / "encounter/native-encounter", "resume", live / "pending.mnw", "1", headless_step)
    require(sha(headless_step) == hashes["step.mnw"],
            "Headless resume committed different state on the first step")
    attack["sha256"] = hashes
    attack["cold_resume_identical"] = True
    return attack


def check_queued_attack(build, install, initial, root):
    live, cold = root / "queued-attack-live", root / "queued-attack-cold"
    live.mkdir()
    cold.mkdir()
    test = build / "encounter-scene-test"
    sequence = json.loads(run(test, "--queued-attack", install, initial, live))
    replay = json.loads(run(test, "--queued-attack", install, live / "mid-move.mnw", cold))
    require(sequence == replay, "Cold resume changed the queued target or delivery timing")
    require(sequence["mid_tick"] < sequence["arrival_tick"] <= sequence["attack_tick"] <
            sequence["hit_tick"], "The queued Attack did not follow the Move")
    hashes = {f"{stage}.{ext}": sha(live / f"{stage}.{ext}")
              for stage in ("mid-move", "attack", "hit") for ext in ("mnw", "png")}
    require(all(sha(cold / name) == digest for name, digest in hashes.items()),
            "Cold resume changed the sequence checkpoints or rendered frames")
    headless = root / "queued-attack-headless.mnw"
    elapsed = sequence["attack_tick"] - sequence["mid_tick"]
    run(build / "encounter/native-encounter", "resume", live / "mid-move.mnw", str(elapsed), headless)
    require(sha(headless) == hashes["attack.mnw"], "Headless resume changed queued Attack delivery")
    sequence["sha256"] = hashes
    sequence["cold_resume_identical"] = True
    return sequence


def check_queued_move(build, install, pending_move, root, first_arrival):
    live, cold = root / "queued-move-live", root / "queued-move-cold"
    live.mkdir()
    cold.mkdir()
    encounter = build / "encounter/native-encounter"
    test = build / "encounter-scene-test"
    mid_move = root / "move-only-tick12.mnw"
    run(encounter, "resume", pending_move, "12", mid_move)
    sequence = json.loads(run(test, "--queued-move", install, mid_move, live))
    replay = json.loads(run(test, "--resume-queued-move", install, live / "queued.mnw", cold))
    require(sequence == replay, "Cold resume changed the queued Move handoff or arrivals")
    require(sequence["first_arrival_tick"] == first_arrival,
            "Queueing moved the first arrival compared with the Move-only run")
    hashes = {f"{stage}.{ext}": sha(live / f"{stage}.{ext}")
              for stage in ("queued", "first", "second") for ext in ("mnw", "png")}
    require(all(sha(cold / name) == digest for name, digest in hashes.items()),
            "Cold resume changed the queued Move checkpoints or frames")
    for stage in ("first", "second"):
        headless = root / f"queued-move-headless-{stage}.mnw"
        elapsed = sequence[f"{stage}_arrival_tick"] - sequence["queue_tick"]
        run(encounter, "resume", live / "queued.mnw", str(elapsed), headless)
        require(sha(headless) == hashes[f"{stage}.mnw"], f"Headless {stage} arrival differs")
    sequence["input_checkpoint_sha256"] = sha(mid_move)
    sequence["sha256"] = hashes
    sequence["cold_resume_identical"] = True
    return sequence


def check_move_move_attack(build, install, queued_moves, root, move_only):
    live, cold = root / "move-move-attack-live", root / "move-move-attack-cold"
    live.mkdir()
    cold.mkdir()
    test = build / "encounter-scene-test"
    sequence = json.loads(run(test, "--move-move-attack", install, queued_moves, live))
    replay = json.loads(run(test, "--resume-move-move-attack", install, live / "queued.mnw", cold))
    require(sequence == replay, "Cold resume changed the Move, Move, Attack sequence")
    require(all(sequence[key] == move_only[key] for key in ("first_arrival_tick", "second_arrival_tick")),
            "Appending the Attack changed either Move's arrival")
    hashes = {f"{stage}.{ext}": sha(live / f"{stage}.{ext}")
              for stage in ("queued", "first", "second", "hit") for ext in ("mnw", "png")}
    require(all(sha(cold / name) == digest for name, digest in hashes.items()),
            "Cold resume changed the staged sequence checkpoints or frames")
    headless = root / "move-move-attack-headless-hit.mnw"
    elapsed = sequence["hit_tick"] - sequence["queue_tick"]
    run(build / "encounter/native-encounter", "resume", live / "queued.mnw", str(elapsed), headless)
    require(sha(headless) == hashes["hit.mnw"], "Headless resume changed the first hit")
    sequence["input_checkpoint_sha256"] = sha(queued_moves)
    sequence["sha256"] = hashes
    sequence["cold_resume_identical"] = True
    return sequence


def check_move_redirect(build, install, mid_move, root, mode="move-redirect"):
    live, cold = root / f"{mode}-live", root / f"{mode}-cold"
    live.mkdir()
    cold.mkdir()
    test = build / "encounter-scene-test"
    redirect = json.loads(run(test, f"--{mode}", install, mid_move, live))
    replay = json.loads(run(test, f"--resume-{mode}", install, live / "redirected.mnw", cold))
    require(redirect == replay, "Cold resume changed the new stand or arrival timing")
    hashes = {f"{stage}.{ext}": sha(live / f"{stage}.{ext}")
              for stage in ("redirected", "arrived", "later") for ext in ("mnw", "png")}
    require(all(sha(cold / name) == digest for name, digest in hashes.items()),
            "Cold resume changed the redirect checkpoints or rendered frames")
    for stage, tick in (("arrived", redirect["arrival_tick"]), ("later", redirect["checked_through_tick"])):
        headless = root / f"{mode}-headless-{stage}.mnw"
        elapsed = tick - redirect["redirect_tick"]
        run(build / "encounter/native-encounter", "resume", live / "redirected.mnw", str(elapsed), headless)
        require(sha(headless) == hashes[f"{stage}.mnw"], f"Headless resume changed {stage} state")
    redirect["sha256"] = hashes
    redirect["cold_resume_identical"] = True
    return redirect


def check_attack_redirect(build, install, mid_move, root, queued):
    live, cold = root / "attack-redirect-live", root / "attack-redirect-cold"
    live.mkdir()
    cold.mkdir()
    test = build / "encounter-scene-test"
    direct = json.loads(run(test, "--attack-redirect", install, mid_move, live))
    replay = json.loads(run(test, "--resume-attack-redirect", install, live / "pending.mnw", cold))
    require(direct == replay, "Cold resume changed the selected target or Attack timing")
    require(direct["request_tick"] < direct["activation_tick"] < queued["attack_tick"] and
            direct["hit_tick"] < queued["hit_tick"] <= direct["checked_through_tick"],
            "The direct Attack did not take over from the old Move and queued Attack")
    hashes = {f"{stage}.{ext}": sha(live / f"{stage}.{ext}")
              for stage in ("pending", "active", "hit", "later") for ext in ("mnw", "png")}
    require(all(sha(cold / name) == digest for name, digest in hashes.items()),
            "Cold resume changed the direct Attack checkpoints or rendered frames")
    headless = root / "attack-redirect-headless-hit.mnw"
    elapsed = direct["hit_tick"] - direct["request_tick"]
    run(build / "encounter/native-encounter", "resume", live / "pending.mnw", str(elapsed), headless)
    require(sha(headless) == hashes["hit.mnw"], "Headless resume changed the direct Attack hit")
    direct["sha256"] = hashes
    direct["cold_resume_identical"] = True
    return direct


def check_attack_cleanup(build, install, checkpoint, root):
    live, cold = root / "cleanup-live", root / "cleanup-cold"
    live.mkdir()
    cold.mkdir()
    test = build / "encounter-scene-test"
    cleanup = json.loads(run(test, "--attack-cleanup", install, checkpoint, live))
    replay = json.loads(run(test, "--attack-cleanup", install, live / "pre-lethal.mnw", cold))
    require(cleanup == replay, "Cold resume changed cleanup clicks or Move timing")

    scene = build / "native-scene-session"
    milestones = {
        "pre-lethal": (cleanup["pre_lethal_tick"], {(0, 1), (1, 1)}),
        "lethal": (cleanup["lethal_tick"], {(0, 1), (1, 1)}),
        "last-corpse": (cleanup["removal_tick"] - 1, {(0, 1), (1, 1)}),
        "removed": (cleanup["removal_tick"], {(0, 1)}),
        "move-pending": (cleanup["removal_tick"], {(0, 1)}),
        "move-arrived": (cleanup["move_arrived_tick"], {(0, 1)}),
    }
    cleanup["milestones"] = {}
    for name, (tick, actors) in milestones.items():
        checkpoint_sha = sha(live / f"{name}.mnw")
        require(checkpoint_sha == sha(cold / f"{name}.mnw"),
                f"Cold resume changed the {name} checkpoint")
        frames = [json.loads(run(scene, "--encounter", install, arm / f"{name}.mnw",
                                 arm / f"{name}.png")) for arm in (live, cold)]
        frame_sha = sha(live / f"{name}.png")
        require(frames[0] == frames[1] and frame_sha == sha(cold / f"{name}.png"),
                f"Cold resume changed {name} draws or pixels")
        require(frames[0]["tick"] == tick and
                {(a["slot"], a["generation"]) for a in frames[0]["actors"]} == actors,
                f"Wrong displayed handles or tick at {name}")
        cleanup["milestones"][name] = {
            "checkpoint_sha256": checkpoint_sha,
            "frame_sha256": frame_sha,
            "frame": frames[0],
        }
    require(cleanup["milestones"]["last-corpse"]["frame_sha256"] !=
            cleanup["milestones"]["removed"]["frame_sha256"],
            "Native removal did not change the displayed pixels")
    cleanup["cold_resume_identical"] = True
    return cleanup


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
        pending_move = root / "pending-move.mnw"
        arrived_move = root / "arrived-move.mnw"
        move = json.loads(run(build / "encounter-scene-test", "--move", install,
                              checkpoints[0], pending_move, arrived_move))
        require(move["pending_tick"] == 0 and move["destination"] == [1, 4, 3],
                "Wrong saved Move request")
        cold_move = root / "cold-move.mnw"
        run(encounter, "resume", pending_move, str(move["arrived_tick"]), cold_move)
        move["arrived_checkpoint_sha256"] = sha(arrived_move)
        require(sha(cold_move) == move["arrived_checkpoint_sha256"],
                "Cold resume of pending Move changed committed state")
        move_image = root / "move.png"
        cold_move_image = root / "cold-move.png"
        live_draws = json.loads(run(scene, "--encounter", install, arrived_move, move_image))
        cold_draws = json.loads(run(scene, "--encounter", install, cold_move, cold_move_image))
        move["arrived_frame_sha256"] = sha(move_image)
        require(sha(cold_move_image) == move["arrived_frame_sha256"] and live_draws == cold_draws,
                "Cold resume of pending Move changed scene pixels or placements")
        move["pending_checkpoint_sha256"] = sha(pending_move)
        move["cold_resume_identical"] = True
        pending_attack = root / "pending-attack.mnw"
        hit_attack = root / "hit-attack.mnw"
        attack = json.loads(run(build / "encounter-scene-test", "--attack", install,
                                checkpoints[0], pending_attack, hit_attack))
        require(attack["pending_tick"] == 0 and attack["attacker"] == [0, 1]
                and attack["target"] == [1, 1]
                and 0 < attack["pursuit_tick"] < attack["hit_tick"],
                "Wrong saved Attack or no ordered pursuit")
        cold_attack = root / "cold-attack.mnw"
        hit = json.loads(run(encounter, "resume", pending_attack,
                             str(attack["hit_tick"]), cold_attack))
        attack["hit_checkpoint_sha256"] = sha(hit_attack)
        require(sha(cold_attack) == attack["hit_checkpoint_sha256"]
                and hit["actors"][attack["target"][0]]["health"] == attack["target_health"],
                "Cold resume of pending Attack changed the hit state")
        control = root / "untouched-attack-control.mnw"
        control_result = json.loads(run(encounter, "resume", checkpoints[0],
                                        str(attack["hit_tick"]), control))
        require(hit["actors"][0]["behavior"] != control_result["actors"][0]["behavior"]
                and attack["target_health"] < control_result["actors"][1]["health"],
                "Ordered pursuit and hit did not differ from the untouched encounter")
        attack["control"] = control_result
        attack["ordered"] = hit
        hit_image = root / "hit-attack.png"
        cold_hit_image = root / "cold-attack.png"
        live_hit_draws = json.loads(run(scene, "--encounter", install, hit_attack, hit_image))
        cold_hit_draws = json.loads(run(scene, "--encounter", install, cold_attack, cold_hit_image))
        attack["hit_frame_sha256"] = sha(hit_image)
        require(sha(cold_hit_image) == attack["hit_frame_sha256"] and live_hit_draws == cold_hit_draws,
                "Cold resume of pending Attack changed pixels or actor placement")
        attack["pending_checkpoint_sha256"] = sha(pending_attack)
        attack["cold_resume_identical"] = True
        cleanup = check_attack_cleanup(build, install, checkpoints[0], root)
        overlap = check_overlap(build, install, pending_attack, root)
        overlap_attack = check_overlap_attack(build, install, root / "overlap-live/overlap.mnw", root)
        queued_attack = check_queued_attack(build, install, checkpoints[0], root)
        require(queued_attack["arrival_tick"] == move["arrived_tick"],
                "Queueing the Attack changed when the first Move reached its stand")
        redirect = check_move_redirect(build, install, root / "queued-attack-live/mid-move.mnw", root)
        attack_redirect = check_attack_redirect(build, install, root / "queued-attack-live/mid-move.mnw",
                                                root, queued_attack)
        queued_move = check_queued_move(build, install, pending_move, root, move["arrived_tick"])
        move_move_attack = check_move_move_attack(build, install,
                                                  root / "queued-move-live/queued.mnw",
                                                  root, queued_move)
        staged = root / "move-move-attack-live/queued.mnw"
        sequence_redirect = check_move_redirect(build, install, staged, root, "sequence-redirect")
        require(sequence_redirect["arrival_tick"] == redirect["arrival_tick"],
                "Clearing another waiting order changed the direct Move's arrival")
        require(sequence_redirect["checked_through_tick"] == move_move_attack["hit_tick"],
                "The redirect did not run through the discarded Attack's first hit")
        sequence_redirect["input_checkpoint_sha256"] = sha(staged)
        print(json.dumps({
            "success": True,
            "controls": controls,
            "frames": frames,
            "frame_sha256": hashes,
            "checkpoint_sha256": {tick: sha(path) for tick, path in checkpoints.items()},
            "cold_resume_identical": True,
            "move": move,
            "attack": attack,
            "attack_cleanup": cleanup,
            "overlap": overlap,
            "overlap_attack": overlap_attack,
            "queued_attack": queued_attack,
            "move_redirect": redirect,
            "attack_redirect": attack_redirect,
            "queued_move": queued_move,
            "move_move_attack": move_move_attack,
            "sequence_redirect": sequence_redirect
        }, indent=2))


if __name__ == "__main__":
    main()
