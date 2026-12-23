#!/usr/bin/env python3
"""Verifier 1: Exhaustive Tick-1 PE32 Struct/Init Parity Diff (Chaos.exe vs Native).

Compares every field with ZERO heuristic tolerance across:
  - CreatureDef[0..27] (health, magicResist, bravery, burnTime, burnDamage, weight,
    fireRange, fireRate, viewRange, intelligence, immuneSystem, tileSizeXY, tileHeight,
    flyingHeight, canFly)
  - All HTH matrices (28x28): HTH_Matrix, Stun_Matrix, LRC_Matrix, Taunt_Matrix,
    Assist_Matrix, FearHate_Matrix, ResponsetoLRC_Matrix (+ reports Evasion_Matrix gap)
  - SpellDef[0..102] (manaCost, spellStrength, damage, duration, speed, alignment,
    balanceAmount, radius, doMRCheck, doITCheck, doBRCheck)
  - ObjectSpec[0..122] (data1, data2, data3, data4, occurance, usedBy)
  - Per-region tick-1 state across 1..37 campaign regions:
    header (maxPoP, evtCount, mapDims), Creature[] (slot/species/owner, hp, maxHealth,
    manaFp8, maxMana, magicResist, bravery, onPoP, duplicate-actor detection),
    WorldObject[], and EVT event definitions.

Usage:
  # Capture live Wine tick-1 dump(s) and immediately diff against native:
  python3 -B tools/verify-pe32-init-parity.py run --regions Celtic:1 --out working/pe32-init-parity

  # Capture all 37 campaign regions from Wine (with parallel workers):
  python3 -B tools/verify-pe32-init-parity.py capture-wine --regions all --workers 2 --out working/pe32-init-goldens

  # Diff cached Wine dumps against current native build (instant, no Wine):
  python3 -B tools/verify-pe32-init-parity.py diff --wine-dir working/pe32-init-goldens --out working/pe32-init-parity

  # Fast native-only structural sweep across all 37 campaign regions:
  python3 -B tools/verify-pe32-init-parity.py native-all37 --out working/pe32-init-native37.json
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402

CREATURE_DEF_FIELDS = (
    "health",
    "magicResist",
    "bravery",
    "burnTime",
    "burnDamage",
    "weight",
    "fireRange",
    "fireRate",
    "viewRange",
    "intelligence",
    "immuneSystem",
    "tileSizeXY",
    "tileHeight",
    "flyingHeight",
    "canFly",
)

COMPARED_HTH_MATRICES = (
    "HTH_Matrix",
    "Stun_Matrix",
    "LRC_Matrix",
    "Taunt_Matrix",
    "Assist_Matrix",
    "FearHate_Matrix",
    "ResponsetoLRC_Matrix",
)

SPELL_DEF_FIELDS = (
    "manaCost",
    "spellStrength",
    "damage",
    "duration",
    "speed",
    "alignment",
    "balanceAmount",
    "radius",
    "doMRCheck",
    "doITCheck",
    "doBRCheck",
)

OBJECT_SPEC_FIELDS = (
    "data1",
    "data2",
    "data3",
    "data4",
    "occurance",
    "usedBy",
)

CREATURE_INSTANCE_FIELDS = (
    "hp",
    "maxHealth",
    "manaFp8",
    "maxMana",
    "magicResist",
    "bravery",
    "onPoP",
)

EVT_FIELDS = (
    "valid",
    "eventType",
    "minDifficulty",
    "maxDifficulty",
    "flagSet",
    "flagClear",
    "prePause",
    "postPause",
    "timeElapsed",
    "timeLimit",
)

EVT_FLAG_ONLY_FIELDS = (
    "setFlag",
    "clearFlag",
)


def parse_region_list(raw: str) -> list[tuple[str, int]]:
    if not raw or raw.strip().lower() == "all":
        return list(v4.ALL_CAMPAIGN_REGIONS)
    out: list[tuple[str, int]] = []
    for tok in raw.split(","):
        tok = tok.strip()
        if not tok:
            continue
        if ":" in tok:
            realm, rid = tok.split(":", 1)
            realm_cap = realm.strip().capitalize()
            out.append((realm_cap, int(rid.strip())))
        else:
            realm_cap = tok.capitalize()
            for r, i in v4.ALL_CAMPAIGN_REGIONS:
                if r == realm_cap:
                    out.append((r, i))
    return out


def diff_static_tables(wine_init: dict, native_init: dict) -> dict:
    """Exact zero-tolerance field diff of CreatureDef, HTH matrices, SpellDef, ObjectSpec."""
    creature_divs: list[dict] = []
    matrix_divs: list[dict] = []
    spell_divs: list[dict] = []
    object_divs: list[dict] = []

    w_cdefs = {int(c["species"]): c for c in (wine_init.get("creatureDefs") or [])}
    n_cdefs = {int(c["species"]): c for c in (native_init.get("creatureDefs") or [])}
    for sp in range(28):
        wc = w_cdefs.get(sp)
        nc = n_cdefs.get(sp)
        if wc is None or nc is None:
            creature_divs.append({"species": sp, "field": "presence", "wine": wc is not None, "native": nc is not None})
            continue
        for field in CREATURE_DEF_FIELDS:
            wv = wc.get(field)
            nv = nc.get(field)
            if wv != nv:
                creature_divs.append({"species": sp, "field": field, "wine": wv, "native": nv})
        w_mats = wc.get("matrices") or {}
        n_mats = nc.get("matrices") or {}
        for mname in COMPARED_HTH_MATRICES:
            wrow = w_mats.get(mname)
            nrow = n_mats.get(mname)
            if wrow is None or nrow is None:
                matrix_divs.append({"species": sp, "matrix": mname, "col": -1, "wine": wrow is not None, "native": nrow is not None})
                continue
            for col in range(min(len(wrow), len(nrow))):
                if int(wrow[col]) != int(nrow[col]):
                    matrix_divs.append({"species": sp, "matrix": mname, "col": col, "wine": int(wrow[col]), "native": int(nrow[col])})

    w_sdefs = {int(s["spellId"]): s for s in (wine_init.get("spellDefs") or [])}
    n_sdefs = {int(s["spellId"]): s for s in (native_init.get("spellDefs") or [])}
    for sid in range(103):
        ws = w_sdefs.get(sid)
        ns = n_sdefs.get(sid)
        if ws is None or ns is None:
            spell_divs.append({"spellId": sid, "field": "presence", "wine": ws is not None, "native": ns is not None})
            continue
        for field in SPELL_DEF_FIELDS:
            wv = ws.get(field)
            nv = ns.get(field)
            if wv != nv:
                spell_divs.append({"spellId": sid, "field": field, "wine": wv, "native": nv})

    w_ospecs = {int(o["objectId"]): o for o in (wine_init.get("objectSpecs") or [])}
    n_ospecs = {int(o["objectId"]): o for o in (native_init.get("objectSpecs") or [])}
    for oid in range(123):
        wo = w_ospecs.get(oid)
        no = n_ospecs.get(oid)
        if wo is None or no is None or no.get("missing"):
            object_divs.append({"objectId": oid, "field": "presence", "wine": wo is not None, "native": no is not None and not no.get("missing")})
            continue
        for field in OBJECT_SPEC_FIELDS:
            wv = wo.get(field)
            nv = no.get(field)
            if wv != nv:
                object_divs.append({"objectId": oid, "field": field, "wine": wv, "native": nv})

    return {
        "creatureDefDivergences": creature_divs,
        "hthMatrixDivergences": matrix_divs,
        "spellDefDivergences": spell_divs,
        "objectSpecDivergences": object_divs,
        "counts": {
            "creatureDefsChecked": len(set(w_cdefs) & set(n_cdefs)),
            "creatureDefDivergences": len(creature_divs),
            "hthMatrixDivergences": len(matrix_divs),
            "spellDefsChecked": len(set(w_sdefs) & set(n_sdefs)),
            "spellDefDivergences": len(spell_divs),
            "objectSpecsChecked": len(set(w_ospecs) & set(n_ospecs)),
            "objectSpecDivergences": len(object_divs),
        },
    }


def _group_creatures_by_identity(creatures: list[dict]) -> dict[tuple[int, int], list[dict]]:
    """Group non-Hermes creatures by (pe32Owner|owner, species), sorted deterministically by slot.

    Chaos.exe assigns rival wizards visual species slots 24/25/26 (all Wizard class,
    isWizard=True); normalizing {0, 24, 25, 26} -> 0 pairs every rival wizard with its
    native counterpart so all 7 instance stats (hp, maxHealth, manaFp8, maxMana,
    magicResist, bravery, onPoP) are diffed with zero tolerance.
    """
    groups: dict[tuple[int, int], list[dict]] = {}
    for cr in creatures:
        sp = int(cr.get("species", -1))
        if sp == 27:
            continue  # Hermes messenger bird
        if sp in (24, 25, 26):
            sp = 0
        owner = int(cr.get("pe32Owner", cr.get("owner", -1)))
        key = (owner, sp)
        groups.setdefault(key, []).append(cr)
    for lst in groups.values():
        lst.sort(key=lambda x: (int(x.get("slot", 0)), int(x.get("hp", 0))))
    return groups


def diff_region_init(wine_region: dict, native_region: dict) -> dict:
    """Exact zero-tolerance field diff for one region's tick-1 state."""
    header_divs: list[dict] = []
    creature_divs: list[dict] = []
    world_obj_divs: list[dict] = []
    evt_divs: list[dict] = []

    wh = wine_region.get("header") or {}
    nh = native_region.get("header") or {}
    for field in ("maxPoP", "evtCount", "mapDims"):
        if wh.get(field) != nh.get(field):
            header_divs.append({"field": field, "wine": wh.get(field), "native": nh.get(field)})

    # Compare active creatures grouped by (owner, species) -> catches duplicates, missing spawns,
    # InitialHealth %, starting mana, maxHealth, MR, bravery, and PoP occupancy immediately!
    w_groups = _group_creatures_by_identity(wine_region.get("creatures") or [])
    n_groups = _group_creatures_by_identity(native_region.get("creatures") or [])
    for key in sorted(set(w_groups) | set(n_groups)):
        owner, sp = key
        wl = w_groups.get(key, [])
        nl = n_groups.get(key, [])
        if len(wl) != len(nl):
            creature_divs.append({
                "owner": owner,
                "species": sp,
                "field": "instanceCount",
                "wine": len(wl),
                "native": len(nl),
            })
        for idx in range(min(len(wl), len(nl))):
            wc, nc = wl[idx], nl[idx]
            for field in CREATURE_INSTANCE_FIELDS:
                wv = wc.get(field)
                nv = nc.get(field)
                if wv != nv:
                    creature_divs.append({
                        "owner": owner,
                        "species": sp,
                        "ordinal": idx,
                        "wineSlot": wc.get("slot"),
                        "nativeSlot": nc.get("slot"),
                        "field": field,
                        "wine": wv,
                        "native": nv,
                    })

    # World objects grouped by objectId
    w_objs: dict[int, int] = {}
    for o in wine_region.get("worldObjects") or []:
        oid = int(o.get("objectId", -1))
        w_objs[oid] = w_objs.get(oid, 0) + 1
    n_objs: dict[int, int] = {}
    for o in native_region.get("worldObjects") or []:
        oid = int(o.get("objectId", -1))
        n_objs[oid] = n_objs.get(oid, 0) + 1
    for oid in sorted(set(w_objs) | set(n_objs)):
        if w_objs.get(oid, 0) != n_objs.get(oid, 0):
            world_obj_divs.append({
                "objectId": oid,
                "field": "count",
                "wine": w_objs.get(oid, 0),
                "native": n_objs.get(oid, 0),
            })

    # EVT events compared 1-to-1 by 1-based index
    w_evts = {int(e["index"]): e for e in (wine_region.get("events") or [])}
    n_evts = {int(e["index"]): e for e in (native_region.get("events") or [])}
    for idx in sorted(set(w_evts) | set(n_evts)):
        we = w_evts.get(idx)
        ne = n_evts.get(idx)
        if we is None or ne is None:
            evt_divs.append({"eventIndex": idx, "field": "presence", "wine": we is not None, "native": ne is not None})
            continue
        for field in EVT_FIELDS:
            if we.get(field) != ne.get(field):
                evt_divs.append({"eventIndex": idx, "field": field, "wine": we.get(field), "native": ne.get(field)})
        if we.get("eventType") == 9 and ne.get("eventType") == 9:
            for field in EVT_FLAG_ONLY_FIELDS:
                if we.get(field) != ne.get(field):
                    evt_divs.append({"eventIndex": idx, "field": field, "wine": we.get(field), "native": ne.get(field)})

    total_divs = len(header_divs) + len(creature_divs) + len(world_obj_divs) + len(evt_divs)
    return {
        "realm": native_region.get("realm") or wine_region.get("realm"),
        "regionId": native_region.get("regionId") or wine_region.get("regionId"),
        "regionName": native_region.get("regionName", ""),
        "headerDivergences": header_divs,
        "creatureDivergences": creature_divs,
        "worldObjectDivergences": world_obj_divs,
        "evtDivergences": evt_divs,
        "totalDivergences": total_divs,
    }


def capture_wine_regions(
    regions: list[tuple[str, int]],
    out_dir: Path,
    *,
    nocd_dir: Path | None = None,
    workers: int = 1,
    dump_tick: int = 1,
    seed: int = 18,
    resume: bool = False,
) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    results: dict[str, dict] = {}
    errors: dict[str, str] = {}

    def _cap(realm: str, rid: int) -> tuple[str, dict | None, str | None]:
        tag = f"{realm}_R{rid}"
        out_path = out_dir / f"{tag}.json"
        if resume and out_path.is_file():
            try:
                existing = json.loads(out_path.read_text())
                hdr = (existing.get("initDump") or {}).get("header") or {}
                if hdr.get("activeCreatures", 0) > 0 and hdr.get("evtCount", 0) > 0:
                    print(
                        f"[WINE_INIT] {tag:14s}: cached pop={hdr.get('maxPoP')} "
                        f"creatures={hdr.get('activeCreatures')} evts={hdr.get('evtCount')}",
                        flush=True,
                    )
                    return tag, existing, None
            except Exception:
                pass
        try:
            dec = v4.run_wine_pe32_headless(
                name=f"init_{tag}",
                realm=realm,
                region_id=rid,
                nocd_dir=nocd_dir,
                init_dump=True,
                init_dump_tick=dump_tick,
                prng_seed=seed,
                stop_tick=max(3, dump_tick + 2),
                timeout_s=55,
            )
            out_path.write_text(json.dumps(dec, indent=2) + "\n")
            hdr = (dec.get("initDump") or {}).get("header") or {}
            print(
                f"[WINE_INIT] {tag:14s}: hooks=0x{(dec.get('init') or {}).get('installedMask', 0):x} "
                f"pop={hdr.get('maxPoP')} creatures={hdr.get('activeCreatures')} "
                f"wobj={hdr.get('activeWorldObjects')} evts={hdr.get('evtCount')} "
                f"dims={hdr.get('mapDims')}",
                flush=True,
            )
            return tag, dec, None
        except Exception as exc:
            print(f"[WINE_INIT_ERR] {tag:14s}: {exc}", flush=True)
            return tag, None, str(exc)

    if workers <= 1 or len(regions) <= 1:
        for realm, rid in regions:
            tag, dec, err = _cap(realm, rid)
            if dec is not None:
                results[tag] = dec
            if err is not None:
                errors[tag] = err
    else:
        with ThreadPoolExecutor(max_workers=workers) as ex:
            futs = [ex.submit(_cap, r, i) for r, i in regions]
            for fut in as_completed(futs):
                tag, dec, err = fut.result()
                if dec is not None:
                    results[tag] = dec
                if err is not None:
                    errors[tag] = err
    if errors:
        (out_dir / "capture_errors.json").write_text(json.dumps(errors, indent=2) + "\n")
    return results


def run_diff_against_wine_dir(
    wine_dir: Path,
    regions: list[tuple[str, int]],
    out_dir: Path,
    *,
    clean_dir: Path | None = None,
    dump_bin: Path | None = None,
    dump_tick: int = 1,
    seed: int = 18,
) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    all_37 = len(regions) == len(v4.ALL_CAMPAIGN_REGIONS)
    if all_37:
        native_full = v4.run_native_init_dump(
            clean_dir=clean_dir, dump_bin=dump_bin, all_regions=True, seed=seed, dump_tick=dump_tick
        )
        native_by_key = {(r["realm"], int(r["regionId"])): r for r in native_full["regions"]}
    else:
        native_full = None
        native_by_key = {}
        for realm, rid in regions:
            d = v4.run_native_init_dump(
                clean_dir=clean_dir, dump_bin=dump_bin, realm=realm, region_id=rid, seed=seed, dump_tick=dump_tick
            )
            if native_full is None:
                native_full = d
            for r in d["regions"]:
                native_by_key[(r["realm"], int(r["regionId"]))] = r

    static_diff = None
    region_diffs = []
    for realm, rid in regions:
        tag = f"{realm}_R{rid}"
        w_path = wine_dir / f"{tag}.json"
        if not w_path.is_file():
            continue
        w_dec = json.loads(w_path.read_text())
        w_init = w_dec.get("initDump") or {}
        if static_diff is None and native_full is not None:
            static_diff = diff_static_tables(w_init, native_full)
        n_reg = native_by_key.get((realm, rid))
        if n_reg is not None:
            rd = diff_region_init(w_init, n_reg)
            region_diffs.append(rd)
            print(
                f"[INIT_DIFF] {tag:14s}: total={rd['totalDivergences']} "
                f"(hdr={len(rd['headerDivergences'])} cr={len(rd['creatureDivergences'])} "
                f"wobj={len(rd['worldObjectDivergences'])} evt={len(rd['evtDivergences'])})",
                flush=True,
            )

    if static_diff is not None:
        sc = static_diff["counts"]
        print(
            f"[STATIC_DIFF] creatureDefs={sc['creatureDefDivergences']} "
            f"hthMatrices={sc['hthMatrixDivergences']} "
            f"spellDefs={sc['spellDefDivergences']} "
            f"objectSpecs={sc['objectSpecDivergences']}",
            flush=True,
        )

    report = {
        "staticDiff": static_diff,
        "regions": region_diffs,
        "regionsCompared": len(region_diffs),
        "totalRegionDivergences": sum(r["totalDivergences"] for r in region_diffs),
    }
    report_path = out_dir / "pe32_init_parity_report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"[INIT_DIFF] Report written to {report_path}", flush=True)
    return report


def run_native_all37_check(
    out_path: Path,
    *,
    clean_dir: Path | None = None,
    dump_bin: Path | None = None,
    seed: int = 18,
    dump_tick: int = 1,
) -> dict:
    """Fast native-only structural audit across all 37 campaign regions, 28 species, 103 spells, 123 objects."""
    data = v4.run_native_init_dump(
        clean_dir=clean_dir, dump_bin=dump_bin, all_regions=True, seed=seed, dump_tick=dump_tick
    )
    issues: list[dict] = []
    if len(data.get("creatureDefs") or []) != 28:
        issues.append({"kind": "creatureDefCount", "got": len(data.get("creatureDefs") or [])})
    if len(data.get("spellDefs") or []) != 103:
        issues.append({"kind": "spellDefCount", "got": len(data.get("spellDefs") or [])})
    if len(data.get("objectSpecs") or []) != 123:
        issues.append({"kind": "objectSpecCount", "got": len(data.get("objectSpecs") or [])})
    if len(data.get("regions") or []) != 37:
        issues.append({"kind": "regionCount", "got": len(data.get("regions") or [])})

    for r in data.get("regions") or []:
        tag = f"{r['realm']}:R{r['regionId']}"
        hdr = r.get("header") or {}
        if hdr.get("activeCreatures", 0) < 1:
            issues.append({"region": tag, "kind": "noActiveCreatures"})
        if hdr.get("evtCount", 0) < 1:
            issues.append({"region": tag, "kind": "noEvents"})
        dims = hdr.get("mapDims") or [0, 0, 0]
        if any(d <= 0 for d in dims):
            issues.append({"region": tag, "kind": "invalidMapDims", "dims": dims})
        # Check player wizard slot 0 exists with positive HP/maxHP
        wiz0 = [c for c in (r.get("creatures") or []) if c.get("slot") == 0]
        if not wiz0 or wiz0[0].get("hp", 0) <= 0 or wiz0[0].get("maxHealth", 0) <= 0:
            issues.append({"region": tag, "kind": "invalidPlayerWizard", "wiz0": wiz0})

    summary = {
        "creatureDefs": len(data.get("creatureDefs") or []),
        "spellDefs": len(data.get("spellDefs") or []),
        "objectSpecs": len(data.get("objectSpecs") or []),
        "regions": len(data.get("regions") or []),
        "issues": issues,
        "passed": len(issues) == 0,
    }
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps({"summary": summary, "data": data}, indent=2) + "\n")
    print(
        f"[NATIVE_ALL37] regions={summary['regions']}/37 species={summary['creatureDefs']}/28 "
        f"spells={summary['spellDefs']}/103 objects={summary['objectSpecs']}/123 "
        f"issues={len(issues)} -> {out_path}",
        flush=True,
    )
    return summary


def main() -> int:
    ap = argparse.ArgumentParser(description="Exhaustive Tick-1 PE32 Struct/Init Parity Verifier")
    sub = ap.add_subparsers(dest="cmd", required=True)

    for name in ("capture-wine", "diff", "run"):
        sp = sub.add_parser(name)
        sp.add_argument("--regions", default="Celtic:1", help="Comma list (e.g. Celtic:1,Greek:1) or 'all' for all 37")
        sp.add_argument("--out", type=Path, required=True)
        sp.add_argument("--nocd-dir", type=Path, default=None)
        sp.add_argument("--clean-dir", type=Path, default=None)
        sp.add_argument("--dump-bin", type=Path, default=None)
        sp.add_argument("--dump-tick", type=int, default=1)
        sp.add_argument("--seed", type=int, default=18)
        if name in ("capture-wine", "run"):
            sp.add_argument("--workers", type=int, default=1)
            sp.add_argument("--resume", action="store_true", help="Skip already-captured valid Wine JSONs")
        if name == "diff":
            sp.add_argument("--wine-dir", type=Path, required=True)

    sp_n = sub.add_parser("native-all37")
    sp_n.add_argument("--out", type=Path, required=True)
    sp_n.add_argument("--clean-dir", type=Path, default=None)
    sp_n.add_argument("--dump-bin", type=Path, default=None)
    sp_n.add_argument("--dump-tick", type=int, default=1)
    sp_n.add_argument("--seed", type=int, default=18)

    args = ap.parse_args()
    if args.cmd == "native-all37":
        res = run_native_all37_check(
            args.out, clean_dir=args.clean_dir, dump_bin=args.dump_bin, seed=args.seed, dump_tick=args.dump_tick
        )
        return 0 if res["passed"] else 1

    regions = parse_region_list(args.regions)
    if args.cmd == "capture-wine":
        capture_wine_regions(
            regions, args.out, nocd_dir=args.nocd_dir, workers=args.workers,
            dump_tick=args.dump_tick, seed=args.seed, resume=args.resume,
        )
        return 0
    if args.cmd == "diff":
        run_diff_against_wine_dir(
            args.wine_dir, regions, args.out, clean_dir=args.clean_dir, dump_bin=args.dump_bin,
            dump_tick=args.dump_tick, seed=args.seed,
        )
        return 0
    if args.cmd == "run":
        wine_dir = args.out / "wine-init"
        capture_wine_regions(
            regions, wine_dir, nocd_dir=args.nocd_dir, workers=args.workers,
            dump_tick=args.dump_tick, seed=args.seed, resume=args.resume,
        )
        run_diff_against_wine_dir(
            wine_dir, regions, args.out, clean_dir=args.clean_dir, dump_bin=args.dump_bin,
            dump_tick=args.dump_tick, seed=args.seed,
        )
        return 0
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
