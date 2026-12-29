#!/usr/bin/env python3
"""Unit tests for tools/fuzz-pe32-micro-diff.py (generator, syntax, arenas, minimizer)."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[1]


def load_fuzzer():
    spec = importlib.util.spec_from_file_location(
        "fuzz_pe32_micro_diff", REPO / "tools" / "fuzz-pe32-micro-diff.py"
    )
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def check_command_syntax(lines: tuple[str, ...], *, allow_any_reseed_tick: bool = False) -> None:
    if allow_any_reseed_tick:
        assert lines and lines[0].startswith("reseed "), f"expected reseed first, got {lines[:1]}"
    else:
        assert lines and lines[0].startswith("reseed 1 "), f"expected reseed first, got {lines[:1]}"
    for line in lines:
        toks = line.split()
        op = toks[0]
        if op == "reseed":
            assert len(toks) == 3
        elif op == "move":
            assert len(toks) == 6
        elif op == "stop":
            assert len(toks) == 3
        elif op == "move_portal":
            assert len(toks) == 3
        elif op == "move_item":
            assert len(toks) == 4
        elif op == "move_nearest_item":
            assert len(toks) == 4
        elif op == "attack":
            assert len(toks) == 4
        elif op == "use_item":
            assert len(toks) == 4
        elif op == "give_item":
            assert len(toks) == 4
        elif op == "save":
            assert len(toks) in (4, 5, 6)
        elif op == "cast":
            assert len(toks) == 11
            spell = int(toks[2])
            assert 1 <= spell <= 92
        else:
            raise AssertionError(f"unexpected op {op!r} in {line!r}")
        for tok in toks[1:]:
            int(tok)


def main() -> int:
    mod = load_fuzzer()

    # 1. Deterministic generation, syntax, and blind-spot coverage across 160 seeds.
    seen_ai_duel_random: set[str] = set()
    seen_use_item_pairs: set[tuple[int, int]] = set()
    seen_sav_cutovers = 0
    for seed in range(1, 161):
        c1 = mod.generate_random_case(seed, ticks=70, num_commands=8)
        c2 = mod.generate_random_case(seed, ticks=70, num_commands=8)
        assert c1 == c2, f"generator not deterministic for seed {seed}"
        assert c1.arena in mod.ARENAS
        action_cmds = [
            ln for ln in c1.commands
            if not (ln.startswith("reseed ") or ln.startswith("save ") or ln.startswith("give_item "))
        ]
        assert len(action_cmds) == 8, f"expected 8 action commands for seed {seed}, got {len(action_cmds)}"
        check_command_syntax(c1.commands)
        if mod.ARENAS[c1.arena].ai_duel:
            seen_ai_duel_random.add(c1.arena)
        for ln in c1.commands:
            if ln.startswith("use_item "):
                _, _t, actor_s, inv_s = ln.split()
                seen_use_item_pairs.add((int(actor_s), int(inv_s)))
        if c1.sav_save_tick is not None:
            seen_sav_cutovers += 1
            st = c1.sav_save_tick
            assert 18 <= st <= 35, f"unexpected sav_save_tick={st} for seed {seed}"
            assert f"save {st} 0 0 1" in c1.commands
            assert any(ln.startswith(f"reseed {st} ") for ln in c1.commands)
            save_idx = c1.commands.index(f"save {st} 0 0 1")
            for ln in c1.commands[:save_idx]:
                if not (ln.startswith("reseed ") or ln.startswith("give_item ")):
                    assert mod.parse_cmd_tick(ln) <= st - 4, f"pre-save cmd too close to save: {ln}"
            for ln in c1.commands[save_idx + 2 :]:
                assert mod.parse_cmd_tick(ln) >= st + 2, f"post-save cmd too close to save: {ln}"
    assert len(seen_ai_duel_random) >= 2, f"expected ai_duel arenas in random generator, got {seen_ai_duel_random}"
    assert any(actor != 0 for actor, _ in seen_use_item_pairs), (
        f"expected non-zero use_item actor slot, got {seen_use_item_pairs}"
    )
    assert any(inv != 0 for _, inv in seen_use_item_pairs), (
        f"expected non-zero use_item inventory slot, got {seen_use_item_pairs}"
    )
    assert seen_sav_cutovers >= 10, f"expected random mid-fuzz .sav cutovers, got {seen_sav_cutovers}"
    # Verify include_ai_duel=False opt-out still excludes ai_duel arenas.
    for seed in range(1, 60):
        c_no_ai = mod.generate_random_case(seed, ticks=70, num_commands=6, include_ai_duel=False)
        assert not mod.ARENAS[c_no_ai.arena].ai_duel

    # 2. Motif cases cover all arenas (including multi-realm Medieval, Greek, bridge, artifact & AI duel arenas).
    assert mod.SUMMON_SPELLS == tuple(range(1, 24)), f"expected all 23 playable summons, got {mod.SUMMON_SPELLS}"
    motifs = mod.generate_motif_cases()
    assert len(motifs) >= 49
    gap_motifs = [m for m in motifs if m.name.startswith("motif_gap_")]
    assert len(gap_motifs) == 8, f"expected 8 spell/projectile gap motifs, got {len(gap_motifs)}"
    dpa_motifs = [m for m in motifs if m.name.startswith("motif_dpa_")]
    assert len(dpa_motifs) == 13, f"expected 13 diff-pickup-ally motifs, got {len(dpa_motifs)}"
    art_motifs = [m for m in motifs if m.name.startswith("motif_art_")]
    assert len(art_motifs) == 10, f"expected 10 artifact-use motifs, got {len(art_motifs)}"
    assert "celtic1_artifact_lab" in mod.ARENAS, "missing celtic1_artifact_lab arena"
    for seed in range(1, 16):
        a1 = mod.generate_random_artifact_case(seed, ticks=95)
        a2 = mod.generate_random_artifact_case(seed, ticks=95)
        assert a1 == a2, f"artifact generator not deterministic for seed {seed}"
        assert a1.arena in mod.ARENAS
        check_command_syntax(a1.commands)
        assert any(c.startswith("give_item ") for c in a1.commands)
        assert any(c.startswith("use_item ") for c in a1.commands)
    evt_motifs = [m for m in motifs if m.name.startswith("motif_evt_")]
    assert len(evt_motifs) == 8, f"expected 8 evt-traps-diplomacy motifs, got {len(evt_motifs)}"
    twf_motifs = [m for m in motifs if m.name.startswith("motif_twf_")]
    assert len(twf_motifs) == 8, f"expected 8 terrain-water-flying motifs, got {len(twf_motifs)}"
    for seed in range(1, 12):
        t1 = mod.generate_random_terrain_water_flying_case(seed, ticks=95)
        t2 = mod.generate_random_terrain_water_flying_case(seed, ticks=95)
        assert t1 == t2, f"terrain-water-flying generator not deterministic for seed {seed}"
        assert t1.arena in mod.ARENAS
        check_command_syntax(t1.commands)
    nav_motifs = [m for m in motifs if m.name.startswith("motif_nav_")]
    assert len(nav_motifs) == 12, f"expected 12 creature-nav-melee motifs, got {len(nav_motifs)}"
    dpa_diffs = {m.difficulty for m in dpa_motifs}
    assert dpa_diffs == {0, 1, 2, 3}, f"expected difficulties {{0,1,2,3}} in dpa motifs, got {dpa_diffs}"
    seen_arenas = {m.arena for m in motifs}
    assert seen_arenas == set(mod.ARENAS.keys()), f"missing arena coverage: {seen_arenas}"
    for req_arena in (
        "celtic1_difficulty_gated_skirmish",
        "celtic1_ally_ff_unlocked",
        "medieval1_ally_ff_key_locked",
        "medieval3_chest_pickup",
        "celtic1_evt_diplomacy_flip",
        "celtic1_evt_chains_flags_health_waves",
        "celtic1_evt_command_and_spell_traps",
        "celtic5_evt_terrain_creation_destruction_doors",
        "greek10_evt_collapse_doors_and_portal_exit",
        "celtic1_evt_boss_death_portal_exit",
        "medieval1_evt_drawbridge_collapse_and_gates",
        "celtic4_water_croc_flyer_nav",
        "medieval9_camelot_stairs_and_gates",
        "greek6_styx_island_bridges_wraiths",
        "celtic1_melee_surround_special_traits",
        "celtic1_2x2_crowd_bottleneck",
        "greek8_door_chokepoint_crowd",
    ):
        assert req_arena in mod.ARENAS, f"missing arena {req_arena}"
    ai_duel_arenas = {k for k, a in mod.ARENAS.items() if a.ai_duel}
    assert ai_duel_arenas == {
        "celtic1_enemy_wizard_duel",
        "greek1_multi_wizard_duel",
        "greek12_labyrinth_boss_trio",
        "medieval1_castle_wizard_duel",
        "medieval16_overlord_finale_clash",
        "medieval16_overlord_multi_wizard_boss_duel",
        "medieval16_overlord_finale_clash",
    }, f"unexpected ai_duel arenas: {ai_duel_arenas}"
    realms = {mod.ARENAS[a].realm for a in mod.ARENAS}
    assert realms == {"Celtic", "Greek", "Medieval"}, f"expected all 3 realms, got {realms}"
    assert any(any(c.startswith("use_item ") for c in m.commands) for m in motifs), "expected use_item motif"
    for m in motifs:
        assert 0 <= m.difficulty <= 3
        check_command_syntax(m.commands)
        script = m.command_script()
        assert "reseed 1 " in script

    # 2d. Verify random case generation works across difficulty/pickup/friendly-fire arenas.
    for diff_tier, arena_name in (
        (0, "celtic1_difficulty_gated_skirmish"),
        (2, "celtic1_ally_ff_unlocked"),
        (3, "medieval1_ally_ff_key_locked"),
        (1, "medieval3_chest_pickup"),
    ):
        rc = mod.generate_random_case(77 + diff_tier, arena_name=arena_name, ticks=90, num_commands=8)
        assert rc.arena == arena_name
        check_command_syntax(rc.commands)

    # 2a. Verify summarize_ai_duel_wizards detects casts, summons, movement, and spam/lockout.
    mock_trace = {
        "simSnapshots": [
            {
                "tick": 1,
                "creatures": [
                    {"slot": 0, "owner": 0, "species": 0, "hp": 205, "manaFp8": 51200, "fine": [320, 2272, 65]},
                    {"slot": 1, "owner": 1, "species": 24, "hp": 100, "manaFp8": 11520, "fine": [416, 2016, 65]},
                ],
            },
            {
                "tick": 4,
                "creatures": [
                    {"slot": 0, "owner": 0, "species": 0, "hp": 205, "manaFp8": 51200, "fine": [320, 2272, 65]},
                    {"slot": 1, "owner": 1, "species": 24, "hp": 100, "manaFp8": 8704, "fine": [448, 2016, 65]},
                    {"slot": 4, "owner": 1, "species": 11, "hp": 30, "fine": [416, 2048, 65]},
                ],
            },
        ]
    }
    wiz_sum = mod.summarize_ai_duel_wizards(mock_trace)
    assert list(wiz_sum.keys()) == ["(13,63)"]
    assert wiz_sum["(13,63)"]["startHp"] == 100 and wiz_sum["(13,63)"]["startMana"] == 45
    assert wiz_sum["(13,63)"]["manaDrops"] == [(4, 11)] and wiz_sum["(13,63)"]["summons"] == [(4, 11)]
    assert wiz_sum["(13,63)"]["moved"] is True

    # 2b. Verify artifact arena generates valid use_item commands across random seeds.
    saw_use_item = False
    for seed in range(1, 40):
        ac = mod.generate_random_case(seed, arena_name="celtic1_artifact_courier_clash", ticks=90, num_commands=8)
        check_command_syntax(ac.commands)
        if any(c.startswith("use_item ") for c in ac.commands):
            saw_use_item = True
    assert saw_use_item, "expected random generator to emit use_item on artifact arena"

    # 2c. Verify trace-pe32-campaign-diff.py interactive play-trace presets have valid syntax.
    trace_spec = importlib.util.spec_from_file_location(
        "trace_pe32_campaign_diff", REPO / "tools" / "trace-pe32-campaign-diff.py"
    )
    assert trace_spec and trace_spec.loader
    trace_mod = importlib.util.module_from_spec(trace_spec)
    trace_spec.loader.exec_module(trace_mod)
    assert len(trace_mod.PLAY_TRACE_PRESETS) >= 4
    for pname, preset in trace_mod.PLAY_TRACE_PRESETS.items():
        lines = tuple(ln.strip() for ln in preset["commands"].splitlines() if ln.strip() and not ln.strip().startswith("#"))
        check_command_syntax(lines)

    # 2d. Verify sav-continue motifs and deterministic random sav-continue generator.
    sav_motifs = mod.generate_sav_continue_motifs()
    assert len(sav_motifs) == 6, f"expected 6 sav-continue motifs, got {len(sav_motifs)}"
    for sm in sav_motifs:
        assert sm.sav_save_tick is not None and 0 < sm.sav_save_tick < sm.ticks
        assert sm.arena in mod.ARENAS
        check_command_syntax(sm.commands)
        assert f"save {sm.sav_save_tick} 0 0 1" in sm.commands
        assert any(c.startswith(f"reseed {sm.sav_save_tick} ") for c in sm.commands)
    for seed in range(1, 21):
        s1 = mod.generate_random_sav_continue_case(seed, ticks=86, num_commands=6)
        s2 = mod.generate_random_sav_continue_case(seed, ticks=86, num_commands=6)
        assert s1 == s2, f"sav-continue generator not deterministic for seed {seed}"
        assert s1.sav_save_tick is not None and 0 < s1.sav_save_tick < s1.ticks
        assert s1.arena in mod.ARENAS
        check_command_syntax(s1.commands)
        assert f"save {s1.sav_save_tick} 0 0 1" in s1.commands

    # 2e. Verify deterministic random evt-traps-diplomacy generator & compare_evt diffing.
    for seed in range(1, 21):
        e1 = mod.generate_random_evt_traps_diplomacy_case(seed, ticks=95, num_commands=6)
        e2 = mod.generate_random_evt_traps_diplomacy_case(seed, ticks=95, num_commands=6)
        assert e1 == e2, f"evt-traps-diplomacy generator not deterministic for seed {seed}"
        assert e1.arena in mod.ARENAS
        check_command_syntax(e1.commands)

    # 2f. Verify deterministic spells-totems-summons motifs & random generator cover all 23 summons.
    sts_motifs = [m for m in mod.generate_motif_cases() if m.name.startswith("motif_sts_")]
    assert len(sts_motifs) == 8, f"expected 8 motif_sts_* cases, got {len(sts_motifs)}"
    for sm in sts_motifs:
        assert sm.arena in mod.ARENAS
        check_command_syntax(sm.commands)
    for seed in range(1, 21):
        r1 = mod.generate_random_spells_totems_summons_case(seed, ticks=100, num_commands=6)
        r2 = mod.generate_random_spells_totems_summons_case(seed, ticks=100, num_commands=6)
        assert r1 == r2, f"spells-totems-summons generator not deterministic for seed {seed}"
        assert r1.arena in mod.ARENAS
        check_command_syntax(r1.commands)

    # 2g. Verify deterministic boss-progression-xp motifs & random generator.
    bpx_motifs = [m for m in mod.generate_motif_cases() if m.name.startswith("motif_bpx_")]
    assert len(bpx_motifs) == 7, f"expected 7 motif_bpx_* cases, got {len(bpx_motifs)}"
    for bm in bpx_motifs:
        assert bm.arena in mod.ARENAS
        check_command_syntax(bm.commands)
    for seed in range(1, 21):
        b1 = mod.generate_random_boss_progression_xp_case(seed, ticks=105, num_commands=6)
        b2 = mod.generate_random_boss_progression_xp_case(seed, ticks=105, num_commands=6)
        assert b1 == b2, f"boss-progression-xp generator not deterministic for seed {seed}"
        assert b1.arena in mod.ARENAS
        check_command_syntax(b1.commands)

    # 2h. Verify statue-pickup motifs cover all 23 Summoning Statues (28..49, 58) + Dragon's Teeth (12)
    #     via ground DeployedArtefact + move_item pickup + use_item activation.
    statue_motifs = [m for m in mod.generate_motif_cases() if m.name.startswith("motif_statue_")]
    assert len(statue_motifs) == 8, f"expected 8 motif_statue_* cases, got {len(statue_motifs)}"
    covered_ground_statues: set[int] = set()
    for sm in statue_motifs:
        assert sm.arena in mod.ARENAS
        check_command_syntax(sm.commands)
        assert any(c.startswith("move_item ") for c in sm.commands), f"{sm.name} missing move_item"
        assert any(c.startswith("use_item ") for c in sm.commands), f"{sm.name} missing use_item"
        arena_script = mod.ARENAS[sm.arena].script
        for line in arena_script.splitlines():
            if line.strip().startswith("DeployedArtefact"):
                oid = int(line.split("=", 1)[1].strip())
                covered_ground_statues.add(oid)
    expected_all_statues = set(range(28, 50)) | {58, 12}
    assert expected_all_statues.issubset(covered_ground_statues), (
        f"missing ground statues: {sorted(expected_all_statues - covered_ground_statues)}"
    )

    micro_mod = mod._load_micro_diff_module()
    base_trace = {
        "simSnapshots": [{"tick": 1, "maxPoP": 1, "creatures": []}, {"tick": 10, "maxPoP": 1, "creatures": []}],
        "evtTransitions": [{"tick": 10, "index": 3, "eventType": 5, "state": 2}],
        "victory": True,
        "defeat": False,
        "victoryTick": 10,
        "defeatTick": None,
        "totalExperience": 50,
    }
    assert micro_mod.diff_micro_traces(base_trace, base_trace, compare_prng=False, compare_evt=True)["exactMatch"]
    bad_evt_trace = dict(base_trace, evtTransitions=[{"tick": 10, "index": 3, "eventType": 5, "state": 1}])
    d_evt = micro_mod.diff_micro_traces(base_trace, bad_evt_trace, compare_prng=False, compare_evt=True)
    assert not d_evt["exactMatch"] and d_evt["firstEvtDivergence"]["field"] == "evtTransitions"
    bad_xp_trace = dict(base_trace, totalExperience=25)
    d_xp = micro_mod.diff_micro_traces(base_trace, bad_xp_trace, compare_prng=False, compare_evt=True)
    assert not d_xp["exactMatch"] and d_xp["firstEvtDivergence"]["field"] == "totalExperience"
    bad_vic_trace = dict(base_trace, victoryTick=12)
    d_vic = micro_mod.diff_micro_traces(base_trace, bad_vic_trace, compare_prng=False, compare_evt=True)
    assert not d_vic["exactMatch"] and d_vic["firstEvtDivergence"]["field"] == "victoryTick"

    # 3. Delta-minimizer shrinks a 6-command stream down to the 2 commands that trigger a synthetic bug.
    synthetic = mod.FuzzCase(
        name="synthetic_bug",
        arena="skirmish_mixed",
        seed=42,
        ticks=70,
        commands=(
            "reseed 1 42",
            "move 4 1 12 71 4",
            "cast 6 71 0 3 10 71 4 11 64 4",
            "stop 10 2",
            "cast 14 43 0 3 10 71 4 11 64 4",
            "attack 22 1 4",
            "move 50 0 13 71 4",
        ),
    )

    def mock_eval(cand):
        cmds = set(cand.commands)
        # Bug requires BOTH cast 71 at tick 6 AND cast 43 at tick 14, and ticks >= 18.
        hit = (
            "cast 6 71 0 3 10 71 4 11 64 4" in cmds
            and "cast 14 43 0 3 10 71 4 11 64 4" in cmds
            and cand.ticks >= 18
        )
        return {
            "exactMatch": not hit,
            "ticksCompared": cand.ticks,
            "firstDivergence": (
                {"tick": 18, "category": "actor", "field": "hp", "wine": 100, "native": 90}
                if hit
                else None
            ),
        }

    min_case, min_diff, evals = mod.minimize_fuzz_case(synthetic, 18, mock_eval, max_steps=20)
    assert not min_diff["exactMatch"]
    assert min_case.ticks == 20, f"expected ticks=20, got {min_case.ticks}"
    assert min_case.commands == (
        "reseed 1 42",
        "cast 6 71 0 3 10 71 4 11 64 4",
        "cast 14 43 0 3 10 71 4 11 64 4",
    ), f"unexpected minimized commands: {min_case.commands}"
    assert evals <= 10

    # 4. Verify compare_inventory in verify-pe32-micro-diff.py flags slot/charge mismatches.
    verify_spec = importlib.util.spec_from_file_location(
        "verify_pe32_micro_diff", REPO / "tools" / "verify-pe32-micro-diff.py"
    )
    assert verify_spec and verify_spec.loader
    verify_mod = importlib.util.module_from_spec(verify_spec)
    sys.modules[verify_spec.name] = verify_mod
    verify_spec.loader.exec_module(verify_mod)
    base_snap = [{"tick": 1, "creatures": []}, {"tick": 2, "creatures": []}]
    w_inv = {
        "simSnapshots": base_snap,
        "prngDraws": [],
        "commandsInjected": [{"index": 0, "tick": 2, "kind": "give_item", "accepted": True}],
        "playerItems": [{"tick": 2, "source": "inventory", "slotOrIndex": 0, "itemId": 7, "charges": 3}],
    }
    n_inv_ok = {
        "simSnapshots": base_snap,
        "prngDraws": [],
        "commandsInjected": [{"index": 0, "tick": 2, "kind": "give_item", "accepted": True}],
        "playerItems": [{"tick": 2, "source": "inventory", "slotOrIndex": 0, "itemId": 7, "charges": 3}],
    }
    n_inv_bad = {
        "simSnapshots": base_snap,
        "prngDraws": [],
        "commandsInjected": [{"index": 0, "tick": 2, "kind": "give_item", "accepted": True}],
        "playerItems": [{"tick": 2, "source": "inventory", "slotOrIndex": 0, "itemId": 7, "charges": 2}],
    }
    d_ok = verify_mod.diff_micro_traces(w_inv, n_inv_ok, compare_inventory=True)
    assert d_ok["exactMatch"], f"expected identical inventory match, got {d_ok['firstDivergence']}"
    d_bad = verify_mod.diff_micro_traces(w_inv, n_inv_bad, compare_inventory=True)
    assert not d_bad["exactMatch"] and d_bad["firstInventoryDivergence"] is not None

    # 5. Verify compare_evt normalizes 1-2 tick Wine DIALOGUE (eventType=2) UI-pan lag
    #    when trigger tick matches, while still flagging mismatched trigger ticks.
    evt_snaps = [{"tick": t, "creatures": []} for t in (1, 2, 3, 4)]
    w_evt = {
        "simSnapshots": evt_snaps,
        "prngDraws": [],
        "commandsInjected": [],
        "evtTransitions": [
            {"tick": 2, "index": 1, "eventType": 2, "state": 1},
            {"tick": 3, "index": 1, "eventType": 2, "state": 2},
        ],
    }
    n_evt_ok = {
        "simSnapshots": evt_snaps,
        "prngDraws": [],
        "commandsInjected": [],
        "evtTransitions": [
            {"tick": 2, "index": 1, "eventType": 2, "state": 2},
        ],
    }
    n_evt_late = {
        "simSnapshots": evt_snaps,
        "prngDraws": [],
        "commandsInjected": [],
        "evtTransitions": [
            {"tick": 3, "index": 1, "eventType": 2, "state": 2},
        ],
    }
    de_ok = verify_mod.diff_micro_traces(w_evt, n_evt_ok, compare_evt=True)
    assert de_ok["exactMatch"], f"expected DIALOGUE UI-pan normalization match, got {de_ok['firstDivergence']}"
    de_late = verify_mod.diff_micro_traces(w_evt, n_evt_late, compare_evt=True)
    assert not de_late["exactMatch"] and de_late["firstEvtDivergence"] is not None

    # Verify fuzzer wiring of the 3 extra oracle channels (effectPositions, animSequences, sounds2d)
    # including CLI acceptance (--compare-all-channels) and AI-duel opening propagation.
    import copy
    import inspect

    sig_run = inspect.signature(mod.run_paired_case)
    for param in ("compare_effect_positions", "compare_anim_sequences", "compare_sounds_2d"):
        assert param in sig_run.parameters, f"run_paired_case missing {param}"
    sig_duel = inspect.signature(mod.evaluate_ai_duel_parity)
    for param in ("compare_effect_positions", "compare_anim_sequences", "compare_sounds_2d"):
        assert param in sig_duel.parameters, f"evaluate_ai_duel_parity missing {param}"

    # Negative/positive check on evaluate_ai_duel_parity with compare_anim_sequences enabled
    duel_arena = mod.ARENAS["celtic1_enemy_wizard_duel"]
    duel_case = mod.FuzzCase(
        name="synthetic_extra_channels",
        arena="celtic1_enemy_wizard_duel",
        seed=1,
        ticks=3,
        commands=("reseed 1 1",),
        difficulty=2,
    )
    duel_snaps = [
        {"tick": t, "maxPoP": 1, "creatures": [
            {"slot": 0, "owner": 0, "species": 0, "isWizard": True, "hp": 200, "manaFp8": 2560, "cell": [1, 1, 1], "fine": [32, 32, 16], "onPoP": 0, "airborne": False, "behavior": 0, "action": 1, "targetSlot": -1, "statusMask": 0, "magicResist": 0, "animSeq": 68},
        ]}
        for t in (1, 2, 3)
    ]
    w_duel = {
        "simSnapshots": duel_snaps,
        "prngDraws": [],
        "commandsInjected": [],
        "animSequences": [{"tick": 2, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 68}],
        "effectPositions": [{"tick": 2, "effectType": 30, "spellId": 85, "cell": [8, 67, 6], "fine": [272, 2160, 97]}],
        "sounds2d": [{"tick": 2, "soundId": 1044, "callerVa": "0x00496741"}],
    }
    n_duel_ok = {
        "simSnapshots": duel_snaps,
        "prngDraws": [],
        "commandsInjected": [],
        "animSequences": [{"tick": 2, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 68}],
        "effectPositions": [{"tick": 2, "effectType": 30, "spellId": 85, "cell": [8, 67, 6], "fine": [272, 2160, 97]}],
        "sounds2d": [{"tick": 2, "soundId": 1044, "source": "portal_open"}],
    }
    res_ok = mod.evaluate_ai_duel_parity(
        w_duel, n_duel_ok, micro_mod=verify_mod, arena=duel_arena, case=duel_case,
        compare_effect_positions=True, compare_anim_sequences=True, compare_sounds_2d=True,
    )
    assert res_ok["passed"] and res_ok["openingExact"], f"expected extra-channel duel pass, got {res_ok}"
    n_duel_bad = copy.deepcopy(n_duel_ok)
    n_duel_bad["effectPositions"][0]["cell"] = [10, 68, 5]
    res_bad = mod.evaluate_ai_duel_parity(
        w_duel, n_duel_bad, micro_mod=verify_mod, arena=duel_arena, case=duel_case,
        compare_effect_positions=True, compare_anim_sequences=True, compare_sounds_2d=True,
    )
    assert not res_bad["passed"] and not res_bad["openingExact"], "expected effectPositions mismatch to fail opening"

    # Opt-in OwnerBrain AI PRNG (0x006a29d8) diff check on evaluate_ai_duel_parity
    w_duel_br = copy.deepcopy(w_duel)
    n_duel_br = copy.deepcopy(n_duel_ok)
    w_duel_br["prngDraws"] = [{"seq": 1, "tick": 2, "instance": "0x006a29d8", "callerVa": "0x0042888a", "value": 12345}]
    n_duel_br["prngDraws"] = [{"seq": 1, "tick": 2, "stream": "brain", "value": 99999}]
    assert mod.evaluate_ai_duel_parity(
        w_duel_br, n_duel_br, micro_mod=verify_mod, arena=duel_arena, case=duel_case,
        compare_brain_prng=False,
    )["passed"], "expected brain PRNG mismatch ignored when compare_brain_prng=False"
    res_br_bad = mod.evaluate_ai_duel_parity(
        w_duel_br, n_duel_br, micro_mod=verify_mod, arena=duel_arena, case=duel_case,
        compare_brain_prng=True,
    )
    assert not res_br_bad["passed"] and not res_br_bad["openingExact"], "expected brain PRNG mismatch to fail when enabled"
    n_duel_br["prngDraws"][0]["value"] = 12345
    assert mod.evaluate_ai_duel_parity(
        w_duel_br, n_duel_br, micro_mod=verify_mod, arena=duel_arena, case=duel_case,
        compare_brain_prng=True,
    )["passed"], "expected matching brain PRNG stream to pass"

    # 6. Verify evaluate_ai_duel_parity supports min_tick for ai_duel + mid-fuzz .sav cutovers.
    duel_sav_snaps = [
        {"tick": t, "maxPoP": 1, "creatures": [
            {"slot": 0, "owner": 0, "species": 0, "isWizard": True, "hp": 200, "manaFp8": 2560, "cell": [1, 1, 1], "fine": [32, 32, 16], "onPoP": 0, "airborne": False, "behavior": 0, "action": 1, "targetSlot": -1, "statusMask": 0, "magicResist": 0},
            {"slot": 1, "owner": 1, "species": 24, "isWizard": True, "hp": 100, "manaFp8": 11520 if t == 25 else 8704, "cell": [13, 63, 4], "fine": [416, 2016, 65], "onPoP": 0, "airborne": False, "behavior": 0, "action": 1, "targetSlot": -1, "statusMask": 0, "magicResist": 0},
        ]}
        for t in (25, 26, 27)
    ]
    w_duel_sav = {"simSnapshots": duel_sav_snaps, "prngDraws": [], "commandsInjected": []}
    duel_sav_case = mod.FuzzCase(
        name="synthetic_duel_sav",
        arena="celtic1_enemy_wizard_duel",
        seed=1,
        ticks=27,
        commands=("reseed 1 1", "save 25 0 0 1", "reseed 25 99"),
        sav_save_tick=25,
        difficulty=1,
    )
    res_duel_sav = mod.evaluate_ai_duel_parity(
        w_duel_sav, w_duel_sav, micro_mod=verify_mod, arena=duel_arena, case=duel_sav_case, min_tick=25
    )
    assert res_duel_sav["passed"] and res_duel_sav["openingStartTick"] == 25 and res_duel_sav["openingExact"]

    # 7. Verify minimize_fuzz_case preserves save/reseed commands & sav_save_tick on mid-fuzz .sav cases.
    syn_sav = mod.FuzzCase(
        name="synthetic_sav_bug",
        arena="skirmish_mixed",
        seed=42,
        ticks=80,
        sav_save_tick=24,
        commands=(
            "reseed 1 42",
            "move 6 1 12 71 4",
            "save 24 0 0 1",
            "reseed 24 999",
            "cast 28 71 0 3 10 71 4 11 64 4",
            "stop 32 2",
        ),
    )

    def mock_sav_eval(cand):
        hit = (
            cand.sav_save_tick == 24
            and "save 24 0 0 1" in cand.commands
            and "cast 28 71 0 3 10 71 4 11 64 4" in cand.commands
            and cand.ticks >= 30
        )
        return {
            "exactMatch": not hit,
            "ticksCompared": max(0, cand.ticks - 24),
            "firstDivergence": (
                {"tick": 30, "category": "actor", "field": "hp", "wine": 80, "native": 70}
                if hit
                else None
            ),
        }

    min_sav_case, min_sav_diff, _ = mod.minimize_fuzz_case(syn_sav, 30, mock_sav_eval, max_steps=16)
    assert not min_sav_diff["exactMatch"]
    assert min_sav_case.sav_save_tick == 24
    assert min_sav_case.commands == (
        "reseed 1 42",
        "save 24 0 0 1",
        "reseed 24 999",
        "cast 28 71 0 3 10 71 4 11 64 4",
    ), f"unexpected minimized sav commands: {min_sav_case.commands}"

    # 8. Verify 37-region real-mission anchor discovery, perturbed generator, helpers & parity grading.
    assert len(mod.parse_regions_filter("all")) == 37
    assert mod.parse_regions_filter("Celtic:8,Greek_R4,medieval:16") == [
        ("Celtic", 8), ("Greek", 4), ("Medieval", 16)
    ]
    assert mod._pick_saved_milestone_sav(["/tmp/anchor.sav", "/tmp/ms_0.sav"]).name == "ms_0.sav"
    aligned = mod._align_native_tape_for_speechbox(
        "reseed 25 18\nmove 30 0 10 10 4\nsave 40 0 0 1\n",
        [{"tick": 30}, {"tick": 30}, {"tick": 40}, {"tick": 40}],
        base_tick=25,
    )
    assert "move 29 0 10 10 4" in aligned and "save 40 0 0 1" in aligned

    anchors_37 = mod.discover_real_mission_anchors(prefer_mid_mission=True)
    assert len(anchors_37) == 37, f"expected 37/37 real-mission anchors, got {len(anchors_37)}"
    assert {a.realm for a in anchors_37} == {"Celtic", "Greek", "Medieval"}
    # Confirm mid-mission ms_1.sav is preferred on multi-milestone regions like Celtic_R8.
    c8_anchor = next(a for a in anchors_37 if a.region_key == "Celtic_R8")
    assert c8_anchor.slot_id >= 1 and c8_anchor.base_tick >= 200, f"expected mid-mission Celtic_R8 anchor, got {c8_anchor}"

    syn_state = mod.RealMissionState(
        base_tick=220,
        player_owner=0,
        wizard_slot=0,
        wizard_cell=(80, 9, 3),
        wizard_mana=45,
        ally_slots=(0, 12, 13),
        hostile_slots=(2, 3, 18, 19),
        slot_cells={
            0: (80, 9, 3),
            12: (79, 10, 3),
            13: (81, 10, 3),
            2: (81, 9, 4),
            3: (24, 45, 3),
            18: (76, 12, 3),
            19: (75, 13, 3),
        },
        hostile_wizard_slots=(2, 3),
        object_cells=((78, 11, 3), (82, 8, 3)),
        inventory_count=1,
        map_dims=(100, 100, 28),
    )
    rm_sav_count = 0
    rm_use_item_pairs: set[tuple[int, int]] = set()
    for seed in range(1, 51):
        r1 = mod.generate_perturbed_real_mission_case(
            seed, anchor=c8_anchor, state=syn_state, ticks=75, num_commands=8
        )
        r2 = mod.generate_perturbed_real_mission_case(
            seed, anchor=c8_anchor, state=syn_state, ticks=75, num_commands=8
        )
        assert r1 == r2, f"real-mission generator not deterministic for seed {seed}"
        assert r1.real_mission and r1.base_tick == 220 and r1.ticks == 295
        assert r1.realm == "Celtic" and r1.region_id == 8 and r1.load_sav_path == str(c8_anchor.sav_path)
        assert r1.commands[0].startswith("reseed 220 ")
        check_command_syntax(r1.commands, allow_any_reseed_tick=True)
        if r1.sav_save_tick is not None:
            rm_sav_count += 1
            assert 238 <= r1.sav_save_tick <= 271
            assert f"save {r1.sav_save_tick} 0 0 1" in r1.commands
        for ln in r1.commands:
            if ln.startswith("use_item "):
                _, _t, a_s, i_s = ln.split()
                rm_use_item_pairs.add((int(a_s), int(i_s)))
    assert rm_sav_count >= 3, f"expected mid-fuzz .sav cutovers in real-mission cases, got {rm_sav_count}"
    assert rm_use_item_pairs, "expected use_item commands in real-mission perturbed cases"

    # Verify evaluate_real_mission_parity passes exact & flags SAV_LOAD_FAIL and EXTRA_CHANNEL_FAIL.
    rm_ok = mod.evaluate_real_mission_parity(
        w_duel,
        n_duel_ok,
        micro_mod=verify_mod,
        core_diff={"exactMatch": True, "ticksCompared": 3, "winePrngDrawsTotal": 0, "nativePrngDrawsTotal": 0},
        base_tick=1,
        end_tick=3,
        compare_effect_positions=True,
        compare_anim_sequences=True,
        compare_sounds_2d=True,
    )
    assert rm_ok["passed"] and rm_ok["status"] == "PASS"
    rm_ex_bad = mod.evaluate_real_mission_parity(
        w_duel,
        n_duel_bad,
        micro_mod=verify_mod,
        core_diff={"exactMatch": True, "ticksCompared": 3, "winePrngDrawsTotal": 0, "nativePrngDrawsTotal": 0},
        base_tick=1,
        end_tick=3,
        compare_effect_positions=True,
        compare_anim_sequences=True,
        compare_sounds_2d=True,
    )
    assert not rm_ex_bad["passed"] and rm_ex_bad["status"] == "EXTRA_CHANNEL_FAIL"

    # Opt-in FOW grid hash check on evaluate_ai_duel_parity
    w_duel_fw = copy.deepcopy(w_duel)
    n_duel_fw = copy.deepcopy(n_duel_ok)
    w_duel_fw["fowHashes"] = [{"tick": 2, "shroudHash": "0x11111111", "fowHash": "0x22222222", "shroudExplored": 100, "fowLit": 120, "fowSubTick": 1, "localPlayer": 0, "visByOwner": [1, 0, 0, 0, 0, 0, 0, 0]}]
    n_duel_fw["fowHashes"] = [{"tick": 2, "shroudHash": "0x99999999", "fowHash": "0x22222222", "shroudExplored": 140, "fowLit": 120, "fowSubTick": 1, "localPlayer": 0, "visByOwner": [1, 0, 0, 0, 0, 0, 0, 0]}]
    assert mod.evaluate_ai_duel_parity(
        w_duel_fw, n_duel_fw, micro_mod=verify_mod, arena=duel_arena, case=duel_case,
        compare_fow=False,
    )["passed"]
    assert not mod.evaluate_ai_duel_parity(
        w_duel_fw, n_duel_fw, micro_mod=verify_mod, arena=duel_arena, case=duel_case,
        compare_fow=True,
    )["passed"]

    # Verify live_targeting + mix_player_wzds in generate_random_case.
    seen_live_casts = 0
    seen_nearest_foe = 0
    seen_move_nearest_item = 0
    seen_wzds: set[str] = set()
    for seed in range(741, 821):
        lc1 = mod.generate_random_case(
            seed, ticks=200, num_commands=16, live_targeting=True, mix_player_wzds=True
        )
        lc2 = mod.generate_random_case(
            seed, ticks=200, num_commands=16, live_targeting=True, mix_player_wzds=True
        )
        assert lc1 == lc2, f"live_targeting generator not deterministic for seed {seed}"
        check_command_syntax(lc1.commands)
        seen_wzds.add(lc1.player_wzd or mod.ARENAS[lc1.arena].player_wzd)
        for ln in lc1.commands:
            if ln.startswith("cast ") and " -1 -1 -1 " in ln:
                seen_live_casts += 1
            if ln.startswith("cast ") and " 0 -2 -1 -1 -1 -1 -1 -1" in ln:
                seen_nearest_foe += 1
            if ln.startswith("move_nearest_item "):
                seen_move_nearest_item += 1
    assert seen_live_casts >= 50, f"expected live -1/-1/-1 casts, got {seen_live_casts}"
    assert seen_nearest_foe >= 10, f"expected -2 nearest-foe casts, got {seen_nearest_foe}"
    assert seen_move_nearest_item >= 1, f"expected move_nearest_item commands, got {seen_move_nearest_item}"
    assert seen_wzds == set(mod.MIXED_PLAYER_WZDS), f"expected all 3 player WZD tiers, got {seen_wzds}"

    # Verify _merge_pre_cutover_diff propagates pre-cutover failures onto passing post-cutover diffs.
    post_ok = {"exactMatch": True, "ticksCompared": 50, "totalDivergences": 0, "firstDivergence": None}
    pre_ok = {"exactMatch": True, "ticksCompared": 20, "totalDivergences": 0, "firstDivergence": None}
    m_ok = mod._merge_pre_cutover_diff(pre_ok, post_ok)
    assert m_ok["exactMatch"] is True and m_ok["preCutoverExactMatch"] is True
    pre_bad = {
        "exactMatch": False,
        "ticksCompared": 20,
        "totalDivergences": 2,
        "firstDivergence": {"tick": 12, "category": "fow", "field": "fowGrid", "wine": 1, "native": 2},
    }
    m_bad = mod._merge_pre_cutover_diff(pre_bad, post_ok)
    assert m_bad["exactMatch"] is False and m_bad["preCutoverExactMatch"] is False
    assert m_bad["firstDivergence"]["tick"] == 12 and m_bad["firstDivergence"]["phase"] == "pre_cutover"
    assert m_bad["totalDivergences"] == 2

    # Verify evaluate_real_mission_parity catches spellSounds / sounds3d divergences on bit-locked prefix.
    w_snd = copy.deepcopy(w_duel)
    n_snd = copy.deepcopy(n_duel_ok)
    w_snd["spellSounds"] = [{"tick": 2, "spellId": 71}]
    n_snd["spellSounds"] = [{"tick": 2, "spellId": 72}]
    rm_snd_bad = mod.evaluate_real_mission_parity(
        w_snd,
        n_snd,
        micro_mod=verify_mod,
        core_diff={"exactMatch": True, "ticksCompared": 3, "winePrngDrawsTotal": 0, "nativePrngDrawsTotal": 0},
        base_tick=1,
        end_tick=3,
        compare_spell_sounds=True,
    )
    assert not rm_snd_bad["passed"] and rm_snd_bad["status"] == "EXTRA_CHANNEL_FAIL"

    # Verify evaluate_real_mission_parity catches v4 sim-channel (magicMist) divergence on bit-locked prefix.
    w_mm = copy.deepcopy(w_duel)
    n_mm = copy.deepcopy(n_duel_ok)
    w_mm["magicMistHashes"] = [{"tick": 2, "activeFlag": True, "cellCount": 4, "activeCols": 4, "geomHash": "0x11111111"}]
    n_mm["magicMistHashes"] = [{"tick": 2, "activeFlag": True, "cellCount": 4, "activeCols": 4, "geomHash": "0x22222222"}]
    rm_mm_bad = mod.evaluate_real_mission_parity(
        w_mm,
        n_mm,
        micro_mod=verify_mod,
        core_diff={"exactMatch": True, "ticksCompared": 3, "winePrngDrawsTotal": 0, "nativePrngDrawsTotal": 0},
        base_tick=1,
        end_tick=3,
        compare_magic_mist=True,
    )
    assert not rm_mm_bad["passed"] and rm_mm_bad["status"] == "EXTRA_CHANNEL_FAIL"

    print("test-fuzz-pe32-micro-diff: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
