# Tooling & Accounting Coverage Ledger

Record new coverage accounting, evidence storage, repository layout, and
integration/worktree tooling milestones here (newest first).

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).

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
