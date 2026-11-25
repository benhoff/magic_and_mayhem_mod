# Navigation checkpoint and player Stop

The original-created checkpoint now restores fixed roles in independent
processes. It is a repeatable navigation input, **not yet a congestion fixture**.
The calibrated yielding-on/off crossing completes in both arms without a
qualifying idle outside-group contact. No recovery benefit is established.

| Role | Slot/type | Owner / HP | Initial cell |
| --- | --- | --- | --- |
| Idle blocker, group1 | 1 / crocodile17 | 1 /206 | 21,44,4 |
| Moving group2 | 19 / zombie11 | 1 /19 | 19,41,4 |
| Moving group2 | 20 / zombie11 | 1 /6 | 19,42,5 |

The original Save UI produced `crowdfixture.sav` and its `.mnm` / `.mnt`
companions. Their exact identities and retained SQLite references are in
[the analysis](crowd-fixture-analysis-20261125.json); the save hash is
`01a376955ca32ead238c476d57bde2b608673eacac4a2debd4d7971028b27391`.
Preparation and checkpoint bytes are retained in
[prepare02](crowd-fixture-prepare02-20261125.json). No simulation or save fields
were edited. The harness retains the original's staged `game/Save` files as
well as its private persistent store: closing the backend can precede the host's
store merge, so the latter alone cannot prove that a save was captured.

## Calibrated ordinary input

Restore the three checkpoint payloads through `coverage_evidence.Reader` into an
owned `working/` directory. Run `tools/test-crowd-navigation-live.py` with
`--main-root`, fresh `--output` / `--report`, `--seed-save` pointing to that
`.sav`, and `--shell` pointing to an owned built host. Add `--yielding` for the
on arm; omission explicitly pins yielding off. Every arm copies its own prefix,
saves and exact retained host. The control queue and exact ordinary-input
`scenario.py` are artifacts in the reports, allowing reproduction without
reconstructing exploratory UI actions.

In this1100x850 private viewport, recall group2, focus with F4, then rotate the
original camera twice with comma. The view2 right click at675,290 produces
original goals21,46,4 and22,45,4. Inspect those actual command goals before
unpausing. The earlier view0 click selected roofs at heights13..17. A picking
class2 refusal produces no group plan and must not be counted as a failed route.
These coordinates are tied to this saved camera and viewport, not general
world-to-screen picking or a new projection contract.

[On07](crowd-fixture-on07-20261125.json) and
[off03](crowd-fixture-off03-20261125.json) have the same seed, native sources,
host, ordinary-input script and initial template configurations. Each records
two unchanged plans,26 moved/two arrived samples, and zero eligible idle
outsider contacts. The blocker moves in both arms without a native sidestep
append. This cannot demonstrate native yielding or controlled blockage.
Other actors fight elsewhere on the map; this is not an enemy-free whole-world
fixture. Local actor identities/health and actual goals remain separate checks.

## Stop reaches the game

The Qt viewport's default WASD panning previously mapped S to Down before the
full RTS adapter could handle its configured Stop binding. Session preparation
now reserves configured action/spell WASD chords using the exact hash-admitted
staged configuration. Default S sends Stop, W/A/D still pan, and custom/Shift
bindings reserve their exact chords. Selection-only/disabled controls retain
WASD panning. See [input policy](qt-input-forwarding.md).

[Focused Qt/X11 checks](crowd-fixture-input-20261125.json) pass at normal and
1.5 DPI. [On06](crowd-fixture-on06-20261125.json) observes S's held/released
polling generation with Down unchanged. In
[on08](crowd-fixture-on08-20261125.json), Stop during an admitted move retires
both original group orders as replaced; sampled creatures subsequently become
idle at the replacement goals instead of the crossing destinations. This
verifies that bounded moving-order interruption. No native yield occurred, so
interruption of an active sidestep remains pending.

The input-only prefix diagnostic permits checking command goals before a
crossing. Unfinished prefixes never supply completion/recovery credit. Normal
detach footers, actual original goals, poses and explicit failed preparation
outcomes remain authoritative. The earlier server-pointer theory was withdrawn:
the cited QCursor polling positions hover labels; game input uses the forwarded
input channel. The temporary server-pointer query and sandboxed X11 failures
are retained as setup failures, not pathfinding findings.

Next, find a passage whose yielding-off run actually holds a mover against one
eligible idle blocker. Reuse these input/restore checks, then compare actual
sidestep completion and resumed movement, and interrupt an active sidestep with a
player order. General opposing traffic, broad live integration and original
gameplay equivalence remain unverified.
