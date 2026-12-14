# Contributing to Magic & Mayhem Reverse Engineering

Thank you for contributing! Whether you are fixing documentation, polishing the Qt UI, building native simulation systems, or reverse-engineering original 1998 engine behaviors, this guide summarizes the repository rules and workflows.

For authoritative agent/contributor rules, see **[AGENTS.md](AGENTS.md)** and **[docs/architecture.md](docs/architecture.md)**.

## Quick orientation

* **Architecture boundaries:**
  * Keep QWidget presentation separate from session orchestration and legacy adapters.
  * Keep native simulation/rules (`game/`, `assets/`, `audio/`, `renderer/`) independent of Qt widgets and build-specific PE32 reconstruction.
  * Keep intentional gameplay enhancements (commander orders, veterancy, mana economy) isolated from recovered baseline behavior.
  * Shared cross-process channels (`protocols/`) use versioned wire contracts, never host pointers or C++ object layouts.
* **Separate milestones:** Implementation, original comparison, integration, and live replacement are tracked independently in the [coverage ledger](research/runtime/coverage-ledger.md) and sharded behavior register (`research/runtime/coverage/register.json`). Preserve unknowns and gaps; documentation or directory edits never establish new behavior validation.

## Setup for contributors

1. Install repository-local Git hooks (`pre-commit` and `reference-transaction`):
   ```sh
   make install-hooks
   ```
2. Develop in an exclusively owned task worktree rather than directly on `master` (see [docs/integration-workflow.md](docs/integration-workflow.md)):
   ```sh
   make worktree NAME=<your-task>
   make worktree-create NAME=<your-task>
   cd working/worktrees/<your-task>
   ```
3. Run focused checks for what you changed:
   * Native C++ presets: `make build PRESET=game && make test-native PRESET=game` (or `native-core`, `qt-shell`, `skirmish`).
   * Tooling/accounting tests: `make test-tooling`.

## Original inputs and working storage

Never modify `original/`. Verify its manifest before and after experiments that consume it:

```sh
./tools/original-manifest.sh verify
```

Respect the machine's configured free-space floor (`working/storage-policy-local.json` when present, falling back to `tools/working-retention.json`), and run large builds or storage-producing experiments through the storage guard:

```sh
python3 tools/working-retention.py run --reserve-gib <estimated-output> -- <command>
```

Keep native host builds separate from injected PE32 build tooling (`clang`, `lld-link`, `llvm-dlltool`, `llvm-readobj`).

## Pre-commit tiers and coverage accounting

`.githooks/pre-commit` classifies staged changes with `tools/pre-commit-tier.py`:

* **`fast-prose`:** Standalone, unlinked Markdown files (outside `research/`, not control files, not linked in `register.json`) and `.gitignore` run fast hygiene checks and skip the heavy coverage gate unless `MM_PRECOMMIT_STRICT=1`.
* **`scoped-fast` & `contract-full`:** Code, tests, research, control files, or register-linked documents run `python3 tools/check-re-coverage.py --staged --base HEAD`.

For changes requiring coverage accounting, follow the [coverage accounting workflow](research/runtime/coverage/README.md):

1. Inspect affected behaviors via `make register-stats` or `make register-show SUBSYSTEM=<PREFIX>`, and update touched behavior IDs, links, statuses, evidence IDs, and gaps in the same change.
2. Before re-running the original game for an existing claim, check targeted applicability with `python3 tools/evidence-applicability.py plan --evidence <id> --behavior <id>` (see [docs/evidence-applicability.md](docs/evidence-applicability.md)).
3. Commit with `tools/finish-work.py` (never `--no-verify`), and promote ready candidates to `master` via `tools/integrate-work.py` (see [docs/integration-workflow.md](docs/integration-workflow.md)).

## Evidence storage and finite retention

Git stores small SQLite evidence references and a SHA-256-pinned archive manifest rather than thousands of expanded JSON reports:

* Immutable reports under `research/runtime/` or `research/formats/` must be written through `coverage_evidence.write_report` (default store `working/coverage/evidence-pending.sqlite3`) and read through `coverage_evidence` readers.
* Routine source clones and local checks do not need to fetch the full corpus. Run `python3 tools/evidence-store.py fetch --verify` only when performing a full-corpus audit.
* Export an individual report when inspecting it directly:
  ```sh
  python3 tools/evidence-store.py export <research-path> --output <new-file>
  ```
* Supporting evidence is kept through **observed integration plus 14 days** under the [finite retention policy](docs/evidence-retention.md); pending integration does not expire by age. Clean up reviewed temporary output and retire integrated owned worktrees per [docs/storage-consolidation.md](docs/storage-consolidation.md) and [docs/working-retention.md](docs/working-retention.md).

See [the SQLite evidence storage workflow](research/runtime/coverage/README.md#sqlite-evidence-and-automated-bookkeeping) for full details.
