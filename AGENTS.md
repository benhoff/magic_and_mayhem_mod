# Magic & Mayhem Reverse Engineering

## Start here

Read `AGENTS.local.md` beside this file when present (in a linked worktree,
find the main checkout via `git worktree list --porcelain` and read its
supplement). Apply its machine capabilities, storage limits, paths and build
preferences; keep it untracked and machine-local. Run `make help` for the common
local commands.

Detailed procedures (authoritative when applicable):

- [Evidence lifecycle](docs/evidence-retention.md): approved 2026-11-15;
  supersedes older perpetual/hybrid retention and conflicting local exceptions.
- [Integration workflow](docs/integration-workflow.md): owned worktrees,
  exact-candidate acceptance and promotion admission.
- [Binary-to-behavior accounting](research/runtime/coverage/README.md) and
  [targeted revalidation](docs/evidence-applicability.md): coverage and proof scope.
- [Storage consolidation](docs/storage-consolidation.md): closeout, worktree
  retirement and explicit recovery migrations.
- [Project architecture](docs/architecture.md): current boundaries and proposed
  structure (proposed components do not imply implementation or validation).

## Goal and architecture

Build a documented, reproducible reverse-engineering toolkit for Magic & Mayhem
(1998), incrementally modernizing selected engine systems. Offline
reconstruction, synthetic tests, observation and live replacement are separate
milestones; record evidence and remaining boundaries in the matching
per-subsystem ledger under `research/runtime/ledger/` (indexed by
`research/runtime/coverage-ledger.md`).

- Keep QWidget presentation separate from session orchestration/adapters; widgets
  express semantic actions while adapters/application code own addresses, wire
  offsets, Wine/X11 details and executable staging.
- Native services must not depend on widgets or build-specific reconstruction;
  recovered contracts may use native storage/backend interfaces.
- Keep native simulation/rules independent of Qt presentation and legacy hooks.
- Shared channels are versioned wire contracts, never host pointers or C++ object
  layouts.

## Repository map and experiment rules

| Location | Responsibility |
| --- | --- |
| `original/` | Immutable source media and supplied binaries/scripts |
| `working/` | Generated installations, builds, worktrees and experiment output |
| `tools/`, `patches/` | Preparation, launch, validation and patch tools/specs (never patched binaries) |
| `game/`, `renderer/`, `assets/`, `audio/` | Native simulation, OpenGL rendering/replay, read-only asset access, PCM/audio |
| `apps/`, `compat/`, `protocols/` | Qt/native apps and labs, host-side legacy adapters, versioned wire contracts |
| `reconstruction/`, `runtime/` | Build-specific recovered behavior; injected PE32 observation hooks/adapters |
| `research/`, `tests/`, `docs/` | Format/runtime findings and coverage; automated/manual checks; architecture/policies |

- Never modify `original/`. Run `./tools/original-manifest.sh verify` before and
  after experiments consuming it.
- Script every binary modification after verifying expected original bytes or
  executable hash; prefer data/config changes and isolated hooks over rewrites.
- Keep experiments small, reversible and independently testable; distinguish
  confirmed findings from hypotheses and re-verify addresses across relaunches.
- Launch prepared installations with `./run-native.sh` or `./tools/run-game.sh`.

## Engine-loop benchmarks

- Measure **time to pacer** in every engine-loop benchmark: elapsed wall time
  from an accepted, advancing World update's entry to the following pacer entry
  on the same engine thread, matching workload and boundaries across arms.
  Report sample count, median and p95.
- Report time inside the pacer separately alongside relevant subsystem/frame
  timings. Record any missing observation boundary or scope limitation.

## Worktree, acceptance and integration

1. Inspect read-only first, then create or reuse an exclusively owned task
   worktree/branch **before editing or producing output** (including docs and
   tooling). Never develop in `master` or another task's checkout. Default to one
   active checkout on constrained machines. Use
   `python3 -B tools/add-task-worktree.py <name> --execute` from a durable
   checkout (see [sparse checkout limits](docs/integration-workflow.md#lightweight-task-worktrees)).
2. Complete implementation, focused checks, exact source/contract accounting and
   required local evidence outside admission. Commit via `tools/finish-work.py`
   with the normal staged hook (never `--no-verify`); prose needs proportionate
   review, while engine validation promotions require fresh scope-bound proof.
3. Reconcile dependencies/conflicts against observed `master` in the owned
   checkout, run combined-tree checks and staged hook outside admission, and pin
   the exact commit/tree/base from the invocation-bound finish result.
4. Promote only ready candidates via `tools/integrate-work.py` (or wrap custom
   checked promotion in `tools/with-integration-lock.py --execute --expected-master <base>`).
   When multiple agents are active, avoid racing `master`: after `finish-work.py`,
   hand off the ready tip to the single-leader local merge queue instead via
   `python3 -B tools/enqueue-ready.py --root "$WT" --reason "<why>" --validation-reason "<checks>" --retire-on-land --clean-build --drain`
   (use `tools/drain-merge-queue.py` to inspect or drain/retire; see
   [multi-agent ready queue](docs/integration-workflow.md#multi-agent-ready-queue-and-single-leader-drainer)).
   Never develop, validate, acquire evidence, back up, debug or wait under
   admission. Current hooks and the inherited lease are mandatory for `master`
   updates.
5. After release, ensure integration is recorded (`tools/evidence-lifecycle.py
   integrated --commit <exact-commit>` for custom promotions; standard wrapper
   does this automatically) and complete storage/worktree closeout before
   reporting completion.

## Reverse-engineering coverage and SQLite evidence

- Before changing an engine contract, inspect the sharded behavior register
  (`research/runtime/coverage/register.json` manifest +
  `research/runtime/coverage/subsystems/<SUBSYSTEM>.json`, read/written via
  `tools/coverage_register.py`) and update touched behavior IDs, links,
  statuses, evidence IDs and gaps in the same change. Keep understanding,
  implementation, comparison, integration and live replacement statuses
  independent; preserve unknowns and gaps.
- Before re-running the original game for an existing claim, run
  `python3 tools/evidence-applicability.py plan --evidence <id> --behavior <id>`
  (use `--require-applicable` when consuming unchanged accepted parent proof) and
  reuse retained inputs. Recollect only affected evidence—never a full matrix just
  to refresh hashes.
- **Bookkeeping workflow:** `.githooks/pre-commit` uses `tools/pre-commit-tier.py`
  (`fast-prose` skips the heavy gate for standalone unlinked `.md`/`.gitignore`
  edits unless `MM_PRECOMMIT_STRICT=1`; `scoped-fast` and `contract-full` run
  `check-re-coverage.py --staged --base HEAD`). For changes needing accounting,
  run `python3 tools/coverage-bookkeeping.py prepare --base HEAD`
  (adding `--index-review-reason <reason>` after source-link/census review), then
  `record` with concrete `--reason` and `--validation-reason`, then verify with
  `python3 tools/check-re-coverage.py --staged --base HEAD`. Validation is
  `pending`, `recorded` or `not_required` (engine/protocol changes cannot use
  `not_required`). Install hooks with `python3 tools/install-coverage-hook.py`.
  See [coverage README](research/runtime/coverage/README.md) for committed-history
  gap reviews and full audits (`tools/audit-re-coverage.py`).
- **SQLite storage default:** immutable reports under `research/runtime/` or
  `research/formats/` must be written through `coverage_evidence.write_report`
  (default store `working/coverage/evidence-pending.sqlite3`) and read through
  `coverage_evidence` readers—never create expanded report JSON there. Keep
  editable registers, active review journal, baseline, configs, schemas, fixtures
  and retirement journal as JSON. Source clones need not fetch the full corpus;
  use `python3 tools/evidence-store.py fetch --verify` only for full audits.

## Retention, closeout and optional transfers

- Keep supporting evidence through **observed integration plus 14 days**; pending
  integration never expires by age. Preserve `original/`, unique source/history,
  saves/config and current operational gate inputs while consumed.
- After expiry, review consumers/pins and integrate an exact retirement
  declaration while original reports are still available; then reviewed bytes may
  be deleted without replacement/restore. Retired proof supplies no fresh
  validation credit. Longer holds require owner, purpose, budget and review date.
- Clean up reviewed temporary build/staging output and stop owned processes
  regardless of free space. Retire clean, inactive, integrated owned checkouts
  per [storage consolidation](docs/storage-consolidation.md#task-closeout-and-worktree-retirement)
  via `git worktree remove` (without force) after preserving unique files and
  handing off in-window evidence. Never clean another task's output.
- Explicit archive/migration operations promising recovery retain their exact
  copy/restore contracts (`mm.evidencePrimary`/`mm.evidenceReplica`). Private
  backup (`tools/backup-evidence.py`) and GitHub Releases publication
  (`tools/sync-evidence.py`) are optional, separate from local completion, and
  must never run from hooks.
