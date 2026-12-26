SHELL := /usr/bin/env bash
.DEFAULT_GOAL := help

PYTHON ?= python3 -B
PRESET ?= game
APPLY ?= 0
BEFORE ?=

.PHONY: help run doctor run-original qt-shell \
	configure build test-native \
	verify-originals test-effect-stress test-land-branch \
	prune-branches git-gc-loose

help:
	@printf '%s\n' \
		'Magic & Mayhem repository front door' \
		'' \
		'Build & run (CMake presets in CMakePresets.json):' \
		'  make configure [PRESET=game]    Configure a CMake preset (game, native-core, qt-shell, skirmish, ...)' \
		'  make build [PRESET=game]        Configure and build a CMake preset into working/build/<preset>' \
		'  make test-native [PRESET=game]  Run CTest for a built CMake preset' \
		'  make run                        Launch the pure-native Wine-free game (./run-native.sh)' \
		'  make doctor                     Check pure-native asset, audio, and toolchain readiness (./run-native.sh --doctor)' \
		'  make run-original               Launch the prepared original 1998 game via Wine (./tools/run-game.sh)' \
		'  make qt-shell                   Build and launch the native Qt host (./tools/run-qt-shell.sh)' \
		'' \
		'Verify & test:' \
		'  make verify-originals           Verify immutable original/ manifest hashes' \
		'  make test-effect-stress         Run the native effect stress harness' \
		'  make test-land-branch           Run 8-way concurrency tests for tools/land-branch.py' \
		'' \
		'Maintenance:' \
		'  make prune-branches             Dry-run merged local branch pruning (APPLY=1 to delete, BEFORE=YYYY-MM-DD optional)' \
		'  make git-gc-loose               Pack loose Git objects without touching refs or reflogs'

configure:
	cmake --preset "$(PRESET)"

build:
	cmake --preset "$(PRESET)"
	cmake --build --preset "$(PRESET)"

test-native:
	ctest --preset "$(PRESET)"

run:
	./run-native.sh

doctor:
	./run-native.sh --doctor

run-original:
	./tools/run-game.sh

qt-shell:
	./tools/run-qt-shell.sh

verify-originals:
	./tools/original-manifest.sh verify

test-effect-stress:
	$(PYTHON) tests/test-effect-stress.py

test-land-branch:
	$(PYTHON) tests/test-land-branch.py

prune-branches:
	@APPLY="$(APPLY)" BEFORE="$(BEFORE)" $(PYTHON) -c 'import os, subprocess, sys; \
	apply_flag = os.environ.get("APPLY") == "1"; \
	before = os.environ.get("BEFORE", ""); \
	wt_out = subprocess.check_output(["git", "worktree", "list", "--porcelain"], text=True); \
	wt = {l[18:] for l in wt_out.splitlines() if l.startswith("branch refs/heads/")}; \
	rows = subprocess.check_output(["git", "branch", "--merged", "master", "--format=%(refname:short)|%(objectname)|%(committerdate:short)|%(upstream:short)"], text=True).splitlines(); \
	targets = [(n, o, d) for n, o, d, u in (r.split("|") for r in rows) if n != "master" and n not in wt and not u and not n.startswith(("archive/", "backup/")) and (not before or d < before)]; \
	print(f"Found {len(targets)} prunable merged local branch(es)" + (f" before {before}" if before else "") + "."); \
	[print(f"  {d}  {n}") for n, _, d in targets[:40]]; \
	(print(f"  ... ({len(targets) - 40} more)") if len(targets) > 40 else None); \
	(sys.exit(0) if (not apply_flag or not targets) else subprocess.run(["git", "update-ref", "--stdin"], input="".join(f"delete refs/heads/{n} {o}\n" for n, o, _ in targets), text=True, check=True)); \
	print(f"Deleted {len(targets)} merged local branch(es).")'

git-gc-loose:
	git maintenance run --no-detach --task=loose-objects
