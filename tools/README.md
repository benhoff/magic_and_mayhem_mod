# Tools directory guide

`tools/` contains both active daily-use workflows and historical
reverse-engineering campaign scripts. Because 2,757 existing flat `tools/*`
files are exact-path-pinned by historical evidence records in
`research/runtime/coverage/register.json` and `change_scope_index`, those
historical files stay in place until their evidence retires or a path-alias
layer is introduced.

Use `make help` from the repository root or the curated index below instead of
listing `tools/` directly. Put **new** one-off investigation, export, or
campaign scripts under [tools/campaigns/](campaigns/README.md).

## Active daily-use tools

### Launch, replay and inspection
- `tools/run-game.sh` — launch, check, or smoke-test the prepared original game
- `tools/run-native-game.py` — native-renderer game launcher (invoked by `./run-native.sh`)
- `tools/run-qt-shell.sh` — configure, build, and launch the native Qt/OpenGL shell
- `tools/prepare-working.sh` — prepare a local working installation from `original/`
- `tools/original-manifest.sh` — verify immutable `original/` hashes (`verify`)
- `tools/render-replay.py` — record and replay deterministic renderer workloads
- `tools/serve-coverage-ui.py` — serve the local coverage atlas (`http://127.0.0.1:8786`)

### Worktrees, review and integration
- `tools/add-task-worktree.py` — preview or create a lightweight owned task worktree
- `tools/finish-work.py` — refresh census, record exact review, and commit an owned batch
- `tools/integrate-work.py` — preview or prepare/check/promote ready tips to `master`
- `tools/with-integration-lock.py` — wrap custom checked `master` promotions
- `tools/review-integration.py` — reconcile metadata unions and committed-history gaps
- `tools/review-task-worktrees.py` — read-only inventory of linked worktrees and holds
- `tools/install-coverage-hook.py` — install `.githooks/pre-commit` and `reference-transaction`

### Coverage, pre-commit tiers and evidence
- `tools/pre-commit-tier.py` — classify staged changes (`fast-prose`, `scoped-fast`, `contract-full`) and run fast hygiene checks
- `tools/check-re-coverage.py` — scoped (`--base HEAD`, `--staged`) or `--full` coverage gate
- `tools/coverage-bookkeeping.py` — SQLite-backed review preparation and receipt recording
- `tools/index-coverage-sources.py` — refresh the SQLite-backed source census
- `tools/index-coverage-evidence.py` — refresh the `change_scope_index` dependency map
- `tools/evidence-applicability.py` — plan targeted revalidation before re-running original captures
- `tools/audit-re-coverage.py` — intentional full-corpus coverage audit
- `tools/register-shards.py` — inspect, query, or verify per-subsystem shards of `register.json` (`make register-stats`)
- `tools/layout-inventory.py` — classify active vs. historical campaign files and check migration readiness

### Storage, retention and optional transfers
- `tools/evidence-lifecycle.py` — inspect custody/expiry windows and record integration clocks
- `tools/evidence-store.py` — fetch (`fetch --verify`) or export SQLite evidence payloads
- `tools/working-retention.py` — enforce free-space reservations around large builds/runs
- `tools/backup-evidence.py` — explicit optional private evidence backup
- `tools/sync-evidence.py` — explicit optional GitHub Releases publication
