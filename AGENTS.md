# Magic & Mayhem Reverse Engineering & Native Port

## Start here

Read `AGENTS.local.md` beside this file when present (in a linked worktree,
find the main checkout via `git worktree list --porcelain` and read its
supplement). Apply its machine capabilities, storage limits, paths, and build
preferences; keep it untracked and machine-local. Run `make help` for the common
local commands.

See [Project architecture](docs/architecture.md) for current module boundaries
and [Intentional native fixes for historic retail bugs](docs/retail-bug-fixes.md)
before changing any intentional native-vs-PE32 divergence (never revert
documented retail bug fixes during parity sweeps; use their `strictPe32...`
opt-in flags for oracle verification).

## Goal and architecture

Build a clean, reproducible native port and reverse-engineering toolkit for
Magic & Mayhem (1998). Verify behavior with executable tests (unit/invariant
checks, fuzzers, campaign verifiers, differential PE32 runs, and ASan/UBSan)
rather than static paper ledgers. (The historical reverse-engineering ledger and
coverage register were retired at Git tag `archive/re-ledger-final`.)

- Keep QWidget presentation separate from session orchestration/adapters; widgets
  express semantic actions while adapters/application code own addresses, wire
  offsets, Wine/X11 details, and executable staging.
- Native services must not depend on widgets or build-specific reconstruction;
  recovered contracts may use native storage/backend interfaces.
- Keep native simulation/rules independent of Qt presentation and legacy hooks.
- Shared channels are versioned wire contracts, never host pointers or C++ object
  layouts.

## Repository map and experiment rules

| Location | Responsibility |
| --- | --- |
| `original/` | Immutable source media and supplied binaries/scripts |
| `working/` | Generated installations, builds, worktrees, and experiment output |
| `tools/`, `patches/` | Preparation, launch, validation, and patch tools/specs (never patched binaries) |
| `game/`, `renderer/`, `assets/`, `audio/` | Native simulation, OpenGL rendering/replay, read-only asset access, PCM/audio |
| `apps/`, `compat/`, `protocols/` | Qt/native apps and labs, host-side legacy adapters, versioned wire contracts |
| `reconstruction/`, `runtime/` | Build-specific recovered behavior; injected PE32 observation hooks/adapters |
| `research/`, `tests/`, `docs/` | Format/runtime reference notes; automated/manual checks; architecture/guides |

- Never modify `original/`. Run `./tools/original-manifest.sh verify` before and
  after experiments consuming it.
- Script every binary modification after verifying expected original bytes or
  executable hash; prefer data/config changes and isolated hooks over rewrites.
- Keep changes small, reversible, and independently testable; distinguish
  confirmed findings from hypotheses and re-verify addresses across relaunches.
- Launch prepared installations with `./run-native.sh` or `./tools/run-game.sh`.

## Engine-loop benchmarks

- Measure **time to pacer** in every engine-loop benchmark: elapsed wall time
  from an accepted, advancing World update's entry to the following pacer entry
  on the same engine thread, matching workload and boundaries across arms.
  Report sample count, median, and p95.
- Report time inside the pacer separately alongside relevant subsystem/frame
  timings. Record any missing observation boundary or scope limitation.

## Git & development workflow

- Isolate parallel work in linked Git worktrees:
  `git worktree add -b task/<name> working/worktrees/<name> master`
  Never edit `master` directly while parallel agents are running.
- Build and run focused native tests (and sanitizers where relevant) inside your
  worktree, commit cleanly on your task branch, then land onto `master` through
  the serialized `flock` helper so concurrent agents never thrash `master`:
  `python3 -B tools/land-branch.py --root "$WT" --test-cmd "<fast check>" --clean-build --retire`
  If `master` moved, `land-branch.py` rebases onto `master`, re-runs `--test-cmd`,
  fast-forwards `master`, cleans `working/build`, and retires the worktree. On a
  rebase conflict (exit 3), it aborts cleanly so you can resolve and retry.
- Clean up temporary build/staging output and stop owned background processes
  before finishing; never clean another task's active worktree or output.
