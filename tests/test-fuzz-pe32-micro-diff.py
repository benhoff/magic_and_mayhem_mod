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


def check_command_syntax(lines: tuple[str, ...]) -> None:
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
        elif op == "attack":
            assert len(toks) == 4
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

    # 1. Deterministic generation & syntax check across 30 seeds.
    for seed in range(1, 31):
        c1 = mod.generate_random_case(seed, ticks=70, num_commands=8)
        c2 = mod.generate_random_case(seed, ticks=70, num_commands=8)
        assert c1 == c2, f"generator not deterministic for seed {seed}"
        assert c1.arena in mod.ARENAS
        assert len(c1.commands) == 9
        check_command_syntax(c1.commands)

    # 2. Motif cases cover all 3 arenas and valid syntax.
    motifs = mod.generate_motif_cases()
    assert len(motifs) >= 8
    seen_arenas = {m.arena for m in motifs}
    assert seen_arenas == set(mod.ARENAS.keys()), f"missing arena coverage: {seen_arenas}"
    for m in motifs:
        check_command_syntax(m.commands)
        script = m.command_script()
        assert "reseed 1 " in script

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

    print("test-fuzz-pe32-micro-diff: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
