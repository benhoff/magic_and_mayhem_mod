# Tooling & Accounting Coverage Ledger

Record new coverage accounting, evidence storage, repository layout, and
integration/worktree tooling milestones here (newest first).

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).

## Lossless unpublished journal storage rewrite — 2026-12-16

Unpublished `origin/master..master` history (`d5bb5dc77..3b6512bec`, 581 commits)
contained 181 historical `research/runtime/coverage/change-reviews.json` blobs
(98.4–124.6 MB) and 1 raw `research/runtime/coverage/frozen-change-reviews.jsonl`
blob (124.1 MB) exceeding GitHub's 100 MiB file limit and 50 MiB warning
threshold.

Reconstructed those 581 unpublished commits losslessly onto
`2936d863271b9a8e6e8dc19d023b847cdd30b434`:
- Sharded all 181 oversized `change-reviews.json` blobs (<= 32 MiB active shard,
  4 deduplicated SQLite-backed `research/runtime/coverage/review-archives/<sha>.json`
  shards verified for exact logical review equality).
- Replaced the 124,135,910-byte raw `frozen-change-reviews.jsonl` blob with its
  existing 104-byte SQLite pointer (`79b1e1f4...`) after storing and verifying
  its exact raw bytes in `working/coverage/evidence-pending.sqlite3`.
- Preserved every non-journal blob/tree/mode, author, committer, timestamp,
  commit message, and the final `HEAD` tree OID (`0db36a5cbda9bcf00bb2645edc597cbd5e823036`
  identical to `3b6512bec`). Max blob in `origin/master..HEAD` is now 33,498,741
  bytes (zero blobs > 50 MiB); `tools/evidence-store.py verify-push` passes
  (`776,536` pointers).
- Pinned original pre-rewrite local `master` at
  `archive/master-before-journal-rewrite-20261216` (`3b6512bec`), recorded all
  581 old-to-new commit mappings in `.evidence-commits.json`, and stored the
  machine-readable verification summary at
  `research/runtime/journal-storage-rewrite-20261216/rewrite-verification.json`.

This is a storage-only history reconstruction for GitHub publication; `origin/master`
remains an ancestor (normal fast-forward push), and no engine behavior statuses,
source files, equivalence claims, or validation proofs were renewed or altered.

## Sharded coverage register, directory-indexed review receipts, and per-subsystem ledgers — 2026-12-14

Sharded the three high-contention accounting monoliths so concurrent tasks stop
colliding on the same files during commits and rebases:

1. **Behavior register (`research/runtime/coverage/register.json`):** converted
   the 28.5 MB monolithic file into a 369 KB manifest plus 32 lossless subsystem
   shards under `research/runtime/coverage/subsystems/<SUBSYSTEM>.json` (all
   2,141 behaviors, 6,764 evidence entries, and 1,865 scenarios round-trip
   identically with zero contract-hash drift). Added `write_register`,
   `update_register_metadata`, and `load_register_from_git` in
   `tools/coverage_register.py`, excluded `subsystems/*.json` from SQLite
   pointerification in `tools/coverage_evidence.py`, and updated active tools
   and tests to load via `load_register`.
2. **Review journal (`research/runtime/coverage/change-reviews.json`):** enabled
   `receipt_index_mode: "directory"` (`tools/coverage_reviews.py --directory-mode`).
   Commits now append only a new per-commit receipt under
   `research/runtime/coverage/review-receipts/<sha>.jsonl` without modifying
   `change-reviews.json`, while preserving all 569 historically pinned receipts.
3. **Coverage ledger (`research/runtime/coverage-ledger.md`):** preserved the
   existing 43,275-line historical log verbatim at
   `research/runtime/ledger/archive-2026-10-to-12.md`, replaced
   `coverage-ledger.md` with a concise index pointing to seven per-subsystem
   ledgers under `research/runtime/ledger/`, and updated historical anchor links.

This is a lossless storage/layout refactor only; no engine behavior statuses,
equivalence claims, or original evidence hashes were altered.
