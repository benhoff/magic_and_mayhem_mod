# Evidence acceptance and finite retention

User approved 2026-11-15. This is the repository-wide retention policy. It
supersedes indefinite retention, mandatory backup/checkpoint creation at each
finish, perpetual pins and replacement/restore requirements for intentional
expiry in older instructions, including machine-local notes. Acceptance and
retention are separate decisions. Existing storage receipts remain historical
facts; their original hashes are never rewritten.

## Acceptance

Every commit requires appropriate evidence for its exact change: focused tests,
source and contract review, census/accounting and the normal staged hook. Ordinary
prose needs proportionate review, not an engine run. New engine validation or
status promotions require fresh, scope-bound execution/comparison proof. Explicit
pending validation never claims equivalence or substitutes for required checks.
The exact combined candidate is checked again before integration. Missing proof
required for that candidate blocks acceptance; unrelated historical payloads do
not. No cached gate pass is authoritative.

Keep the supporting reports, necessary inputs/raw observations, configuration,
source state and tested executables through integration plus **14 days**. Start
the clock when integration is observed, not from the source commit's timestamp.
Pending integration does not expire by age. A custom promotion must record its
clock with `tools/evidence-lifecycle.py integrated --commit <exact-commit>` after
releasing admission. The standard integration wrapper records candidate and tip
clocks automatically. Recording an older integration today starts its window
today; never backdate custody from a Git author/committer date.

`tools/evidence-lifecycle.json` is the authored configuration: a 14-day review
window, 2 GiB maximum unique new/changed report payloads in one accepted source batch and no
automatic finish snapshots. Reused retained reports are verified without charging them as newly retained
bytes. This report limit is not a total disk-usage quota;
raw captures/builds need the machine's producer reservation and working budget.
Narrow acquisitions or explicitly review a budget change before exceeding it.
Existing archive pairs retain their verified-copy semantics when selected;
finite lifetime does not silently weaken an explicit two-copy operation.

Finish verifies consumed/new report payloads and records exact commit, tree,
base, review receipts, result/limitations and payload identities in shared ignored
SQLite storage. Git retains the exact source and accepted active review exports and immutable archive reference identities.
This compact acceptance record does not preserve deleted supporting bytes.
Do not automatically snapshot every review database, duplicate every source
batch, seal every execution tree or retain every historical executable forever.
Backups and external archives are optional deliberate recovery choices.

### Review storage without deleting it

```sh
python3 tools/evidence-lifecycle.py show --commit <exact-commit>
python3 tools/evidence-lifecycle.py review --limit 20
python3 tools/evidence-lifecycle.py review --inspect-worktree <linked-path>
```

New acceptances share ordered payload lists and individual path, SHA-256
and size tuples in the lifecycle database. The reader verifies the list hash
and expands it in order. Existing inline acceptances remain readable and
unchanged. The shared references carry no validation or recovery credit.

Review groups accepted payloads by digest, counts logical bytes once and uses
the latest applicable deadline. A pending integration holds every alias. Review
lists the largest elapsed registered objects needing consumer checks separately
from unclassified objects that may include operational metadata. Missing
acceptances, stores and untracked inputs make the inventory incomplete.
Check live consumers, pins and original payload availability before planning
retirement. A declaration still needs normal integration before pruning.

The default checkout scan reads Git registrations and ancestry. Repeat
`--inspect-worktree` for owned checkouts to inspect local changes, ignored
files, pins, activity and allocated file blocks. A clean result still needs
owner review and the exact [closeout procedure](storage-consolidation.md).
Shared extents and compression affect actual savings. Neither review command
changes registrations, starts clocks, exports declarations or deletes bytes.

## Expiry and holds

Expiry permits review; it never deletes data automatically. A reference, evidence
ID, successful test, pin or merged branch does not grant perpetual custody.
Longer retention requires a named purpose, owner, estimated allocation, storage
budget and review/release date. Examples are an unresolved regression, an active
consumer or a selected comparison witness. Revisit holds; unavailable storage is
not an instruction to create more backup copies. Keep acquisitions small and use
one active task checkout on constrained machines unless concurrency has a budget.

Keep original artifacts immutable, unique source changes, reachable source
history and user saves/configuration. Current source census, dependency index,
active accepted review journal and other operational gate inputs must remain readable
while those versions are in use. They have a current consumer: superseded physical
snapshots, complete bookkeeping schemas, drafts and caches do not all inherit
that obligation. Accepted receipts must be exported before a cache is discarded;
keep unexported/unfinished unique work. Unchanged archived review shards are
checked by their exact accepted reference identities during scoped checks, without
reopening their historical bodies. New/changed shards and active receipts still
require their bytes. Full journal/audit operations require the original shards. A future replacement for operational
metadata must migrate its consumers explicitly rather than treating missing data
as a gate pass.

For expired supporting evidence:

1. Review the exact accepted source/evidence identity, integration clock, pins,
   active tasks, process/file consumers and remaining comparisons. Discharge
   consumers or record a budgeted hold. A plan's reviewer statement is part of
   this review; automated ancestry and open-file checks cannot infer ownership.
2. Preserve an accepted compact declaration with original ID/hash, definition,
   result, source/integration identity, reproduction command/inputs, owner,
   retirement reason and lost verification capability. Prepare observations/plans
   in SQLite; export the declaration as the authored retirement control journal.
3. Commit and integrate the declaration with the normal gate while original
   reports are still available. New declarations verify the unchanged original
   report. Subsequent scoped checks retain historical results, mark retired
   evidence unavailable and grant it no current validation credit.
4. Remove the reviewed bytes outside admission. Intentional expiry needs neither
   a replacement copy nor a restore of bytes deliberately relinquished. Keep
   exact hashes/results, distinguish missing data from intentional retirement,
   and record actual allocated bytes reclaimed. Unknown files remain held.

Unavailable unchanged historical reports are distinct from accepted retirement.
Scoped accounting may preserve their exact base definitions and report the gap,
but grants them no current validation credit or deletion permission. New/changed
reports still need original bytes. Unchanged original inventories may be missing
only while original build/mapping metadata remains exactly accepted; those mapping
checks and associated validation remain explicitly incomplete. New mappings and
validation promotions require their appropriate original proof. Available corrupt
payloads are errors, never treated as absent. Missing historical applicability
reports grant no preservation credit.

A complete evidence audit still requires original payloads and fails when they
are unavailable. Retired proof cannot establish a new validation claim or status
promotion. Recover exact original bytes or acquire a new evidence ID for new
proof. A historic pass remains a historic result; present replay/reanalysis and
whole-corpus reproducibility are explicitly relinquished after expiry.

## Commands

From an owned checkout, after the window and consumer review:

```sh
python3 tools/evidence-lifecycle.py prepare --commit <integrated-commit> \
  --evidence <id> --owner '<owner>' --reason '<why evidence can expire>' \
  --consumer-review '<tasks, pins, processes and comparisons discharged>' \
  --result '<original result and limits>' \
  --reproduction '<exact source, inputs, configuration and command>'
python3 tools/evidence-lifecycle.py export --plan <printed-plan-sha256>
```

The exported `research/runtime/coverage/evidence-retirements.json` is an authored
append-only control journal, like accepted change reviews, not a replacement for
the reports. Review, commit and integrate it before physical removal. Clocks,
acceptances, plans and cleanup receipts live outside retiring worktrees in the
main checkout's `working/coverage/evidence-lifecycle.sqlite3`.

For a stopped plain pending report store, preview and then execute:

```sh
python3 tools/evidence-lifecycle.py prune-store --database <absolute-pending-db> \
  --consumer-review '<all writers and live checkouts reviewed>'
python3 tools/evidence-lifecycle.py prune-store --database <absolute-pending-db> \
  --consumer-review '<same review>' --execute
```

A pin additionally requires `--pin-review '<owner and release decision>'`.
Only payloads declared retired on master and discharged by all live checkouts
are selected. All other objects and surviving version bindings are preserved
and hash-verified. Unknown tables, symlinks/hardlinks, live sidecars and consumers,
shared object pairs and hash-named release containers are refused. Those formats
need a source-specific retirement operation; never label a repacked database
with an old container hash. Raw acquisition trees likewise need their exact
ownership, unique-input and consumer review before scripted removal. The tool
never follows directory trees or blanket-deletes evidence databases.

## Superseded coverage indexes

Only content-addressed source censuses and evidence dependency maps qualify.
Keep their Git pointers, exact hashes, original acceptance and integration
clocks. A retired index can prevent historical replay or an old-base audit.
The active census, provenance map and review receipts remain required.

The reviewed SQLite inventory must identify each approved digest in
`followup(sha, review)` under `Review historical index retirement`, the exact
store in `copies(sha, store)` and the reviewed master commit in
`metadata(key, value)`. Review aliases, active registers, replay and report
consumers, merge bases, ownership, pins and recovery obligations first.
The ordinary lifecycle review alone cannot authorize a retirement.

```sh
python3 tools/evidence-lifecycle.py prepare-indexes --review <inventory> \
  --owner '<owner>' --reason '<why>' --consumer-review '<reviewed consumers>' --export
python3 tools/evidence-lifecycle.py prune-indexes --review <inventory> --batch <digest>
```

Integrate the append-only declaration in `tools/index-retirements.json`
through the normal workflow before using the second command. Its batch digest
pins the reviewed terms, every index and the inventory hash. The local
lifecycle database records plans and individual results. Recheck holds
before adding `--execute` outside admission. Repeat `--database <absolute-path>`
to narrow the reviewed list. A later acceptance, missing integration clock
or new register selection takes precedence over an earlier declaration.

Only idle plain stores qualify. Small stores use a private compacted copy.
Larger stores require filesystem copy-on-write support and hole punching of
zero-filled ranges. Free SQLite pages can remain reusable within the file.
The replacement must preserve the schema, metadata, surviving version bindings
and verified payloads. Inspect each receipt for holds and allocated block
changes. Shared extents and other activity affect filesystem free space.
`prune-store` uses this same copy-on-write and hole-punching rewrite for large
pending stores so expiry does not require a full second copy of the store.

## Supporting artifacts, orphan GC, clocks and task-retention manifests

Elapsed non-register supporting captures under `research/runtime/` and
`research/formats/` (excluding operational inputs, coverage indexes and formal
register evidence IDs) may be retired through the append-only journal
`tools/artifact-retirements.json`:

```sh
python3 tools/evidence-lifecycle.py prepare-artifacts \
  --owner '<owner>' --reason '<why>' --consumer-review '<reviewed consumers>' --export
python3 tools/evidence-lifecycle.py prune-artifacts --batch <digest> [--execute]
```

New plain-store writes record `first_seen_at` in a companion
`<store>.provenance.sqlite3` file without changing the 4-table pending-store
schema. To preview or prune blobs unreferenced by `acceptances`, `master`,
local branch tips and live worktrees (respecting `--min-age-days`, default 7):

```sh
python3 tools/evidence-lifecycle.py gc-orphans --database <absolute-pending-db> \
  --consumer-review '<reviewed consumers>' [--min-age-days 7] [--include-untracked-age] [--execute]
```

To observe forward-only integration clocks for master-reachable acceptances
missing an `integrations` row (never backdating), and to stamp compact
`manifest.json` metadata surfaced by `evidence-lifecycle.py review` under
`working/task-retention/`:

```sh
python3 tools/evidence-lifecycle.py sync-clocks [--execute]
python3 tools/evidence-lifecycle.py write-retention-manifest \
  --directory working/task-retention/<task> --task <task> --owner '<owner>' \
  --purpose '<purpose>' [--commit <sha>] [--hold-until <iso-utc>]
```

## Worktrees, caches and migration

Clean, inactive, integrated source checkouts may retire through Git without
force after unique files/settings are preserved and evidence still inside its
review window has been handed to surviving storage. Reachable committed source
is reconstructible: another full checkout, source bundle and independent restore
are not prerequisites merely to remove its expanded copy. Keep normal source
backup practice separate from each task's closeout. Stop owned processes and
remove reviewed temporary output at closeout regardless of free space.

For a storage migration promising continued recovery, continue verifying complete
survivors/replacements and the required actual restores. The same operation may
expire reviewed evidence and migrate survivors, but it must name the distinction
and prove the survivors. Older compaction/archive tools retain their stricter
contracts; use them only when that preservation is intended, not to implement
expiry by pretending lost bytes survive elsewhere.
