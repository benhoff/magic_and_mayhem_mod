#!/usr/bin/env python3
"""Verifier 2: Deterministic PRNG-Seeded, Command-Queue Headless Micro-Diff (Chaos.exe vs Native).

Executes paired Wine (Chaos.exe + MnmOracle.dll v4) and Native (native-pe32-parity-dump --micro-diff)
simulation runs with:
  - Identical R250 PRNG seed (MNM_ORACLE_PRNG_SEED + synchronized tick-2 reseed)
  - Full PRNG draw logging (tick, instance, caller VA, exact 32-bit word)
  - Direct engine command-queue injection (NetClient 0x006a2898 / 0x00537bd0 opcodes 4, 5, 7)
    — ZERO gameplay XTest, ZERO time.sleep, ZERO screenshots/filmstrips
  - Exact per-tick, per-actor, per-field comparison asserting the EXACT first tick,
    first actor/stream, and first field that diverges (zero heuristic tolerance).

Usage:
  python3 -B tools/verify-pe32-micro-diff.py run --scenarios celtic1_idle_reseed --out working/pe32-micro-diff
  python3 -B tools/verify-pe32-micro-diff.py diff --wine-dir working/pe32-micro-wine --out working/pe32-micro-diff
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402

# Minimal deterministic EVT scripts using authentic CelticScript1.CFG keys & locations
# (no dialogue pause, deterministic unit layout in both Chaos.exe and Native).
SCRIPT_MOVE_STOP = """\
[EVENT_1]
COMMENT = Deploy controllable Brownie near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MicroBrownie
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1
"""

SCRIPT_MELEE_ENGAGE = """\
[EVENT_1]
COMMENT = Deploy player Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy hostile Brownie nearby
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 1
"""

SCRIPT_CAST_FIREBALL = """\
[EVENT_1]
COMMENT = Deploy hostile Redcap target in range of Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TargetRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
"""

SCRIPT_MELEE_KILL = """\
[EVENT_1]
COMMENT = Deploy player Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy adjacent low-HP hostile Redcap for melee exchange and kill
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 5
"""

SCRIPT_CAST_SUMMON = """\
[EVENT_1]
COMMENT = Deploy distant hostile Redcap so Cornelius can summon freely
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TargetRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap2
CreatureType = 10
"""

SCRIPT_POP_MANA_REGEN = """\
[EVENT_1]
COMMENT = Deploy friendly Redcap on CF52 Place of Power for mana regeneration
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PopGuard
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10
"""

SCRIPT_STATUS_TIMERS = """\
[EVENT_1]
COMMENT = Deploy friendly Redcap with Bloodlust, Invisibility, IronSkin, and Haste timers
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BuffRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
Bloodlust = 10
Invisibility = 12
IronSkin = 14
Haste = 18
"""

SCRIPT_POISON_DOT = """\
[EVENT_1]
COMMENT = Deploy friendly Redcap with InitialPoison for DoT cadence and expiry verification
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PoisonRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialPoison = 8
"""

SCRIPT_CORPSE_BLOODSIP = """\
[EVENT_1]
COMMENT = Deploy wounded player Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 50

[EVENT_2]
COMMENT = Deploy adjacent low-HP hostile Redcap for kill, corpse, and blood-sipping check
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 5
"""

SCRIPT_DRAGON_MELEE = """\
[EVENT_1]
COMMENT = Deploy player Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy adjacent hostile Dragon (2x2 flying creature) for multi-tile HTH & fire checks
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 18
"""

MICRO_SCENARIOS: dict[str, dict] = {
    "celtic1_idle_reseed": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 20,
        "customScript": None,
        "commands": "# Deterministic PRNG sync right before tick 1\nreseed 1 18\n",
    },
    "celtic1_move_stop": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 25,
        "customScript": SCRIPT_MOVE_STOP,
        "commands": (
            "# Reseed PRNG before tick 1, issue opcode-5 Move near Cornelius (10,71,4 -> 14,71,4), then Stop at tick 12\n"
            "reseed 1 18\n"
            "move 4 0 14 71 4\n"
            "stop 12 0\n"
        ),
    },
    "celtic1_attack_engage": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 30,
        "customScript": SCRIPT_MELEE_ENGAGE,
        "commands": (
            "# Reseed PRNG before tick 1 and issue opcode-7 Attack from slot 1 -> slot 2\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_ranged_impact": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 55,
        "customScript": SCRIPT_MELEE_ENGAGE,
        "commands": (
            "# Extended ranged exchange: AllyRedcap vs FoeBrownie through stone impact and retaliation\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_melee_kill": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_MELEE_KILL,
        "commands": (
            "# Adjacent HTH melee exchange, kill, and corpse state transition\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_cast_fireball": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 25,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Reseed PRNG before tick 1 and issue opcode-4 Cast spell 71 (Fireball) from slot 0 near (10,71,4)\n"
            "reseed 1 18\n"
            "cast 4 71 0 1 10 71 4 13 71 4\n"
        ),
    },
    "celtic1_fireball_impact": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Direct Fireball (spell 71) aimed at TargetRedcap (7,67,4) for impact damage and burn status\n"
            "reseed 1 18\n"
            "cast 4 71 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_cast_summon": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Brownie (spell 1) at (12,71,4): mana deduction, summonThrow arc, and creature spawn\n"
            "reseed 1 18\n"
            "cast 4 1 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_pop_mana_regen": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_POP_MANA_REGEN,
        "commands": (
            "# PopGuard holds CF52 PoP while Cornelius casts Brownie (spell 1) so manaFp8 regenerates\n"
            "reseed 1 18\n"
            "cast 4 1 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_status_timers": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 25,
        "customScript": SCRIPT_STATUS_TIMERS,
        "commands": (
            "# Buffed Redcap moves while Hasted and expires Bloodlust(10), Invis(12), IronSkin(14), Haste(18)\n"
            "reseed 1 18\n"
            "move 4 1 11 67 4\n"
        ),
    },
    "celtic1_poison_dot": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_POISON_DOT,
        "commands": (
            "# Poisoned Redcap (InitialPoison=8) drains HP on PoisonDelay=4 cadence and expires\n"
            "reseed 1 18\n"
        ),
    },
    "celtic1_corpse_bloodsip": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 60,
        "customScript": SCRIPT_CORPSE_BLOODSIP,
        "commands": (
            "# Wounded AllyRedcap kills adjacent FoeRedcap, enters corpse/blood-sipping lifecycle\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_dragon_melee": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "customScript": SCRIPT_DRAGON_MELEE,
        "commands": (
            "# Adjacent AllyRedcap vs 2x2 FoeDragon melee exchange\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
}

EXACT_ACTOR_FIELDS = (
    "hp",
    "manaFp8",
    "cell",
    "onPoP",
    "behavior",
    "action",
    "targetSlot",
    "statusMask",
    "magicResist",
)


def _actors_by_key(creatures: list[dict]) -> dict[tuple[int, int, int], dict]:
    """Index non-Hermes active actors by (owner, species, ordinal_within_pair)."""
    grouped: dict[tuple[int, int], list[dict]] = {}
    for cr in creatures:
        if int(cr.get("species", -1)) == 27:
            continue
        k = (int(cr.get("owner", -1)), int(cr.get("species", -1)))
        grouped.setdefault(k, []).append(cr)
    out: dict[tuple[int, int, int], dict] = {}
    for (owner, sp), lst in grouped.items():
        lst.sort(key=lambda x: int(x.get("slot", 0)))
        for idx, cr in enumerate(lst):
            out[(owner, sp, idx)] = cr
    return out


def diff_micro_traces(
    wine_trace: dict,
    native_trace: dict,
    *,
    max_ticks: int | None = None,
    compare_prng: bool = True,
    compare_fine: bool = False,
) -> dict:
    """Exact tick-by-tick diff pinpointing the first tick, first actor/stream, and first field divergence."""
    w_snaps = {int(s["tick"]): s for s in (wine_trace.get("simSnapshots") or [])}
    n_snaps = {int(s["tick"]): s for s in (native_trace.get("simSnapshots") or [])}
    common_ticks = sorted(set(w_snaps) & set(n_snaps))
    if max_ticks is not None:
        common_ticks = [t for t in common_ticks if t <= max_ticks]

    # Filter out Chaos.exe's cosmetic/visual particle R250 instance (0x006574c8, e.g.
    # fireball smoke/sparks at 0x546b15/0x546715/0x497186) when comparing the
    # deterministic simulation PRNG stream (0x006e1ac8).
    w_sim_prng_draws = [
        d for d in (wine_trace.get("prngDraws") or [])
        if str(d.get("instance", "")).lower() != "0x006574c8"
    ]
    w_prng_by_tick: dict[int, list[dict]] = {}
    for d in w_sim_prng_draws:
        w_prng_by_tick.setdefault(int(d["tick"]), []).append(d)
    n_prng_by_tick: dict[int, list[dict]] = {}
    for d in native_trace.get("prngDraws") or []:
        n_prng_by_tick.setdefault(int(d["tick"]), []).append(d)

    actor_fields = list(EXACT_ACTOR_FIELDS) + (["fine"] if compare_fine else [])

    all_divergences: list[dict] = []
    first_state_div = None
    first_prng_div = None

    for tick in common_ticks:
        # 1. Exact PRNG draw stream comparison at tick
        if compare_prng:
            wd = w_prng_by_tick.get(tick, [])
            nd = n_prng_by_tick.get(tick, [])
            if len(wd) != len(nd):
                div = {
                    "tick": tick,
                    "category": "prng",
                    "field": "drawCount",
                    "wine": len(wd),
                    "native": len(nd),
                    "wineCallers": sorted({x.get("callerVa", "") for x in wd[:8]}),
                }
                all_divergences.append(div)
                if first_prng_div is None:
                    first_prng_div = div
            for i in range(min(len(wd), len(nd))):
                if int(wd[i]["value"]) != int(nd[i]["value"]):
                    div = {
                        "tick": tick,
                        "category": "prng",
                        "field": f"draw[{i}].value",
                        "wine": int(wd[i]["value"]),
                        "native": int(nd[i]["value"]),
                        "wineInstance": wd[i].get("instance"),
                        "wineCallerVa": wd[i].get("callerVa"),
                        "nativeStream": nd[i].get("stream"),
                    }
                    all_divergences.append(div)
                    if first_prng_div is None:
                        first_prng_div = div
                    break  # First divergent PRNG draw on this tick is sufficient

        # 2. Exact per-actor simulation field comparison at tick
        ws = w_snaps[tick]
        ns = n_snaps[tick]
        if int(ws.get("maxPoP", 0)) != int(ns.get("maxPoP", 0)):
            div = {
                "tick": tick,
                "category": "world",
                "field": "maxPoP",
                "wine": int(ws.get("maxPoP", 0)),
                "native": int(ns.get("maxPoP", 0)),
            }
            all_divergences.append(div)
            if first_state_div is None:
                first_state_div = div

        w_actors = _actors_by_key(ws.get("creatures") or [])
        n_actors = _actors_by_key(ns.get("creatures") or [])
        w_slot_to_key = {int(cr.get("slot", -1)): k for k, cr in w_actors.items()}
        n_slot_to_key = {int(cr.get("slot", -1)): k for k, cr in n_actors.items()}
        for key in sorted(set(w_actors) | set(n_actors)):
            owner, sp, ordinal = key
            wa = w_actors.get(key)
            na = n_actors.get(key)
            if wa is None or na is None:
                div = {
                    "tick": tick,
                    "category": "actor",
                    "actor": {"owner": owner, "species": sp, "ordinal": ordinal},
                    "field": "presence",
                    "wine": wa is not None,
                    "native": na is not None,
                }
                all_divergences.append(div)
                if first_state_div is None:
                    first_state_div = div
                continue
            for field in actor_fields:
                wv = wa.get(field)
                nv = na.get(field)
                if field == "targetSlot":
                    # Compare logical target actor identity (owner, species, ordinal) rather than
                    # raw creature pool slot index (Native reserves slots 1..3 for dormant wizards/planner).
                    w_tgt = int(wv) if wv is not None else -1
                    n_tgt = int(nv) if nv is not None else -1
                    wv = list(w_slot_to_key[w_tgt]) if w_tgt in w_slot_to_key else w_tgt
                    nv = list(n_slot_to_key[n_tgt]) if n_tgt in n_slot_to_key else n_tgt
                if wv != nv:
                    div = {
                        "tick": tick,
                        "category": "actor",
                        "actor": {
                            "owner": owner,
                            "species": sp,
                            "ordinal": ordinal,
                            "wineSlot": wa.get("slot"),
                            "nativeSlot": na.get("slot"),
                        },
                        "field": field,
                        "wine": wv,
                        "native": nv,
                    }
                    all_divergences.append(div)
                    if first_state_div is None:
                        first_state_div = div

    first_div = None
    for cand in (first_state_div, first_prng_div):
        if cand is not None and (first_div is None or cand["tick"] < first_div["tick"]):
            first_div = cand

    return {
        "ticksCompared": len(common_ticks),
        "firstTick": common_ticks[0] if common_ticks else None,
        "lastTick": common_ticks[-1] if common_ticks else None,
        "winePrngDrawsTotal": len(w_sim_prng_draws),
        "wineCosmeticPrngDrawsSkipped": len(wine_trace.get("prngDraws") or []) - len(w_sim_prng_draws),
        "nativePrngDrawsTotal": len(native_trace.get("prngDraws") or []),
        "wineCommandsInjected": wine_trace.get("commandsInjected") or [],
        "nativeCommandsInjected": native_trace.get("commandsInjected") or [],
        "exactMatch": len(all_divergences) == 0 and len(common_ticks) > 0,
        "firstDivergence": first_div,
        "firstStateDivergence": first_state_div,
        "firstPrngDivergence": first_prng_div,
        "totalDivergences": len(all_divergences),
        "sampleDivergences": all_divergences[:64],
    }


def select_micro_scenarios(raw: str | None) -> list[tuple[str, dict]]:
    if not raw or raw.strip().lower() == "all":
        return list(MICRO_SCENARIOS.items())
    out = []
    for tok in raw.split(","):
        k = tok.strip()
        if not k:
            continue
        if k not in MICRO_SCENARIOS:
            raise ValueError(f"Unknown micro-scenario '{k}'; valid: {', '.join(MICRO_SCENARIOS)}")
        out.append((k, MICRO_SCENARIOS[k]))
    return out


def run_micro_suite(
    scenarios: list[tuple[str, dict]],
    out_dir: Path,
    *,
    capture_wine: bool,
    wine_dir: Path | None = None,
    nocd_dir: Path | None = None,
    clean_dir: Path | None = None,
    dump_bin: Path | None = None,
    command_delay_ticks: int = 2,
    compare_fine: bool = False,
) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    w_dir = wine_dir or (out_dir / "wine-micro")
    w_dir.mkdir(parents=True, exist_ok=True)

    rows = []
    for name, sc in scenarios:
        w_path = w_dir / f"{name}.json"
        if capture_wine:
            w_trace = v4.run_wine_pe32_headless(
                name=f"micro_{name}",
                realm=sc["realm"],
                region_id=sc["regionId"],
                nocd_dir=nocd_dir,
                custom_script=sc.get("customScript"),
                init_dump=False,
                prng_seed=sc["seed"],
                log_prng=True,
                command_script=sc["commands"],
                stop_tick=sc["ticks"] + 2,
                timeout_s=45,
            )
            w_path.write_text(json.dumps(w_trace, indent=2) + "\n")
        else:
            if not w_path.is_file():
                raise FileNotFoundError(f"Missing cached Wine micro trace: {w_path}")
            w_trace = json.loads(w_path.read_text())

        n_trace = v4.run_native_micro_diff(
            clean_dir=clean_dir,
            dump_bin=dump_bin,
            realm=sc["realm"],
            region_id=sc["regionId"],
            seed=sc["seed"],
            ticks=sc["ticks"],
            command_delay_ticks=command_delay_ticks,
            script_override=sc.get("customScript"),
            command_script=sc["commands"],
        )
        (out_dir / f"{name}_native.json").write_text(json.dumps(n_trace, indent=2) + "\n")

        diff = diff_micro_traces(
            w_trace, n_trace, max_ticks=sc["ticks"], compare_fine=compare_fine
        )
        diff["scenario"] = name
        rows.append(diff)

        fd = diff["firstDivergence"]
        if diff["ticksCompared"] == 0:
            fd_str = "NO_TICKS_COMPARED"
        elif fd:
            fd_str = (
                f"FIRST_DIV tick={fd['tick']} {fd['category']}.{fd['field']} "
                f"(W={fd['wine']} N={fd['native']})"
            )
        else:
            fd_str = "EXACT_MATCH"
        print(
            f"[MICRO_DIFF] {name:24s}: ticks={diff['ticksCompared']} "
            f"prng(W/N)={diff['winePrngDrawsTotal']}/{diff['nativePrngDrawsTotal']} "
            f"cmds(W/N)={len(diff['wineCommandsInjected'])}/{len(diff['nativeCommandsInjected'])} "
            f"divs={diff['totalDivergences']} {fd_str}",
            flush=True,
        )

    report = {
        "scenarioCount": len(rows),
        "exactMatches": sum(1 for r in rows if r["exactMatch"]),
        "commandDelayTicks": command_delay_ticks,
        "compareFine": compare_fine,
        "scenarios": rows,
    }
    report_path = out_dir / "pe32_micro_diff_report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"[MICRO_DIFF] Report written to {report_path}", flush=True)
    return report


def main() -> int:
    ap = argparse.ArgumentParser(description="Deterministic PRNG + Command-Queue PE32 Micro-Diff Verifier")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("run", "diff", "native-only"):
        sp = sub.add_parser(name)
        sp.add_argument("--scenarios", default="celtic1_idle_reseed", help="Comma list or 'all'")
        sp.add_argument("--out", type=Path, required=True)
        sp.add_argument("--nocd-dir", type=Path, default=None)
        sp.add_argument("--clean-dir", type=Path, default=None)
        sp.add_argument("--dump-bin", type=Path, default=None)
        if name in ("run", "diff"):
            sp.add_argument(
                "--command-delay-ticks",
                type=int,
                default=2,
                help="Shift native non-reseed commands by N ticks to align with Chaos.exe NetClient turn buffer (default: 2)",
            )
            sp.add_argument(
                "--compare-fine",
                action="store_true",
                help="Also compare exact sub-tile fine coordinates [fx, fy, fz] on every tick",
            )
        if name == "diff":
            sp.add_argument("--wine-dir", type=Path, required=True)

    args = ap.parse_args()
    scenarios = select_micro_scenarios(args.scenarios)

    if args.cmd == "native-only":
        args.out.mkdir(parents=True, exist_ok=True)
        for name, sc in scenarios:
            t1 = v4.run_native_micro_diff(
                clean_dir=args.clean_dir, dump_bin=args.dump_bin, realm=sc["realm"],
                region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
                script_override=sc.get("customScript"), command_script=sc["commands"],
            )
            t2 = v4.run_native_micro_diff(
                clean_dir=args.clean_dir, dump_bin=args.dump_bin, realm=sc["realm"],
                region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
                script_override=sc.get("customScript"), command_script=sc["commands"],
            )
            self_diff = diff_micro_traces(t1, t2, max_ticks=sc["ticks"], compare_fine=True)
            print(
                f"[NATIVE_DETERMINISM] {name:24s}: ticks={self_diff['ticksCompared']} "
                f"prng={self_diff['nativePrngDrawsTotal']} exact={self_diff['exactMatch']}",
                flush=True,
            )
            if not self_diff["exactMatch"]:
                return 1
            (args.out / f"{name}_native.json").write_text(json.dumps(t1, indent=2) + "\n")
        return 0

    report = run_micro_suite(
        scenarios,
        args.out,
        capture_wine=(args.cmd == "run"),
        wine_dir=getattr(args, "wine_dir", None),
        nocd_dir=args.nocd_dir,
        clean_dir=args.clean_dir,
        dump_bin=args.dump_bin,
        command_delay_ticks=getattr(args, "command_delay_ticks", 2),
        compare_fine=getattr(args, "compare_fine", False),
    )
    if any(r["ticksCompared"] == 0 for r in report["scenarios"]):
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
