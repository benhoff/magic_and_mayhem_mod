SHELL := /usr/bin/env bash
.DEFAULT_GOAL := help

PYTHON ?= python3 -B
BASE ?= master
PRESET ?= game
SUBSYSTEM ?=
NAME ?=
APPLY ?= 0
BEFORE ?=

TOOLING_TESTS := \
	tests/test-integration-tools.py \
	tests/test-merge-queue.py \
	tests/test-candidate-promotion.py \
	tests/test-evidence-lifecycle.py \
	tests/test-scoped-coverage.py \
	tests/test-commit-retention.py \
	tests/test-worktree-report-compaction.py \
	tests/test-parallel-agent-tools.py \
	tests/test-working-retention.py \
	tests/test-evidence-applicability.py \
	tests/test-re-coverage.py \
	tests/test-coverage-gate.py \
	tests/test-coverage-bookkeeping.py \
	tests/test-evidence-store.py \
	tests/test-evidence-blocks.py \
	tests/test-local-evidence-workflow.py \
	tests/test-private-evidence-backup.py \
	tests/test-coverage-merge-history.py \
	tests/test-coverage-evidence-imports.py \
	tests/test-effect-stress.py \
	tests/test-pre-commit-tier.py \
	tests/test-coverage-register.py

.PHONY: help run run-original qt-shell coverage-ui \
	configure build test-native \
	verify-originals check-coverage check-staged test-tooling \
	worktree worktree-create review-worktrees queue-status drain-queue prune-branches install-hooks \
	register-stats register-show layout-inventory evidence-review git-gc-loose

help:
	@printf '%s\n' \
		'Magic & Mayhem repository front door' \
		'' \
		'Build & run (CMake presets in CMakePresets.json):' \
		'  make configure [PRESET=game]    Configure a CMake preset (game, native-core, qt-shell, skirmish, ...)' \
		'  make build [PRESET=game]        Configure and build a CMake preset into working/build/<preset>' \
		'  make test-native [PRESET=game]  Run CTest for a built CMake preset' \
		'  make run                        Launch the game with the native renderer (./run-native.sh)' \
		'  make run-original               Launch the prepared original game (./tools/run-game.sh)' \
		'  make qt-shell                   Build and launch the native Qt host (./tools/run-qt-shell.sh)' \
		'  make coverage-ui                Serve the local coverage atlas (http://127.0.0.1:8786)' \
		'' \
		'Verify & test:' \
		'  make verify-originals   Verify immutable original/ manifest hashes' \
		'  make check-coverage     Run scoped coverage check against HEAD' \
		'  make check-staged       Run the staged pre-commit coverage check against HEAD' \
		'  make test-tooling       Run the isolated CI accounting/evidence/workflow test suite' \
		'' \
		'Worktrees & branches:' \
		'  make worktree NAME=<n>          Preview a lightweight task worktree (BASE=master)' \
		'  make worktree-create NAME=<n>   Create a lightweight task worktree (BASE=master)' \
		'  make review-worktrees           List linked worktrees and retirement holds (read-only)' \
		'  make queue-status               Inspect the local multi-agent merge queue (read-only)' \
		'  make drain-queue                Drain queued ready tips and retire authorized worktrees' \
		'  make prune-branches             Dry-run merged local branch pruning (APPLY=1 to delete, BEFORE=YYYY-MM-DD optional)' \
		'  make install-hooks              Install repository-local coverage and master-guard hooks' \
		'' \
		'Storage & maintenance:' \
		'  make register-stats             Show per-subsystem breakdown of register.json' \
		'  make register-show SUBSYSTEM=AI Inspect one register subsystem without opening register.json' \
		'  make layout-inventory           Classify active vs. campaign files in tools/ and tests/' \
		'  make evidence-review    Inspect evidence custody/expiry windows (read-only)' \
		'  make git-gc-loose       Pack loose Git objects without touching refs or reflogs'

configure:
	cmake --preset "$(PRESET)"

build:
	cmake --preset "$(PRESET)"
	cmake --build --preset "$(PRESET)"

test-native:
	ctest --preset "$(PRESET)"

run:
	./run-native.sh

run-original:
	./tools/run-game.sh

qt-shell:
	./tools/run-qt-shell.sh

coverage-ui:
	$(PYTHON) tools/serve-coverage-ui.py

verify-originals:
	./tools/original-manifest.sh verify

check-coverage:
	$(PYTHON) tools/check-re-coverage.py --base HEAD

check-staged:
	$(PYTHON) tools/check-re-coverage.py --staged --base HEAD

test-tooling:
	@set -euo pipefail; \
	for t in $(TOOLING_TESTS); do \
		printf '==> %s\n' "$$t"; \
		$(PYTHON) "$$t"; \
	done; \
	printf '==> tests/test-finish-performance.py\n'; \
	TMPDIR=/dev/shm $(PYTHON) tests/test-finish-performance.py

worktree:
	@test -n "$(NAME)" || { echo 'Usage: make worktree NAME=<task-name> [BASE=master]' >&2; exit 2; }
	$(PYTHON) tools/add-task-worktree.py "$(NAME)" --base "$(BASE)"

worktree-create:
	@test -n "$(NAME)" || { echo 'Usage: make worktree-create NAME=<task-name> [BASE=master]' >&2; exit 2; }
	$(PYTHON) tools/add-task-worktree.py "$(NAME)" --base "$(BASE)" --execute

review-worktrees:
	$(PYTHON) tools/review-task-worktrees.py

queue-status:
	$(PYTHON) tools/drain-merge-queue.py

drain-queue:
	$(PYTHON) tools/drain-merge-queue.py --execute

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

install-hooks:
	$(PYTHON) tools/install-coverage-hook.py

register-stats:
	$(PYTHON) tools/register-shards.py --stats

register-show:
	@test -n "$(SUBSYSTEM)" || { echo 'Usage: make register-show SUBSYSTEM=<prefix> (e.g. AI, GP, NR, TOOL)' >&2; exit 2; }
	$(PYTHON) tools/register-shards.py --subsystem "$(SUBSYSTEM)"

layout-inventory:
	$(PYTHON) tools/layout-inventory.py

evidence-review:
	$(PYTHON) tools/evidence-lifecycle.py review --limit 20

git-gc-loose:
	git maintenance run --no-detach --task=loose-objects
