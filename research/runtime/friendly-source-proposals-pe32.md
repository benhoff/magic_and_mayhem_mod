# Friendly split and merge proposal generation in PE32

The resident No-CD controls bridge hooks three parts of the proposal loop in
`0x423590`. Set `MNM_FRIENDLY_SOURCE_PROPOSALS=1` with full RTS controls.

| Hook | Native work |
| --- | --- |
| `0x423be0` | Scan eligible same-owner roots, insert their distances in engine order, and sample one of the nearest two distinct distances with the shared strategic RNG. |
| `0x423fcb` | Rank distinct adjusted speeds, build the first partition mask, and construct temporary actor leaves and both sides of the split. |
| `0x4245d6` | Attach the current and selected sources to the temporary merge root, preserving active cursors through vector growth. |

Equal distance or speed keys keep the first source or member in traversal
order. The merge shortlist consumes a draw for a nonempty list, including
a single candidate. The split uses the faster half of the distinct speed
keys, rounded up. The pinned executable has a cap of one proposal for each
path. The hook forwards when either cap differs. If split leaf allocation
fails, the engine’s cleanup path discards the partial temporary proposal.

The planner uses its engine services for source traversal, distance, speed,
and tree and vector storage. It still chooses the starting stage, calculates
merge bias, and owns budget continuation and temporary cleanup. The
`MNM_ENEMY_TASK_SELECTION` and `MNM_FRIENDLY_SOURCE_COMMIT` flags independently
control evaluation and commit.

Set `MNM_FRIENDLY_SOURCE_PROPOSALS_OBSERVE=1` to write
`friendly-source-proposals.bin`. The `MNMFSP01` signature precedes eight
little-endian 32-bit counters for shortlist passes, eligible roots, RNG
draws, split proposals, temporary leaves, merge assembly visits, forwarded
hook calls, and allocation refusals.
[Recovered source decisions](owner-source-decisions.md)

The isolated fixture and release DLL in Wine each matched 1,338 slices across
768 paired planner cases. Half used the native selector. The generated proposals
reached the planner’s commit paths for 374 splits and 338 merges. Checks covered
the full packed fixture, budgets, tree and vector mutations, shared RNG,
allocator and callback order, x87 stack and control word, and LastError. Both
native allocation refusal controls passed. The fixture supplies evaluator and
task lifecycle endpoints. Campaign execution and performance remain unverified.
[Original and release comparison](friendly-source-proposals-pe32-release.json)

The installer passed 226 synthetic checks, including incompatible instruction
bytes and cache publication rollback at all three sites. The same release DLL
reproduced the accepted formation, grouped selector, and split/merge commit
fixtures. The first Wine attempt produced an isolated match but exited without
a successful release result. An owned tmpfs-backed staging drive supported the
successful release run.
[Installer checks](friendly-source-proposals-pe32-adapter-guard.json)
[Formation regression](friendly-source-proposals-pe32-friendly-source-formation-regression.json)
[Grouped selector regression](friendly-source-proposals-pe32-grouped-selector-regression.json)
[Split/merge commit regression](friendly-source-proposals-pe32-friendly-source-commit-regression.json)
[First Wine attempt](friendly-source-proposals-pe32-wine.json)
