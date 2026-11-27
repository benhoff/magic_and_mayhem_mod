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

## Greek Plains temple passage

In the Greek Plains temple, the level-4 lane runs between the raised dais and
the stone wall. The ordinary-input replay stages the two zombies on one side
and parks the idle crocodile across the two-cell mouth at `(21,43,4)`. Start
from the original `crowdfixture.sav` and use the retained `controller.py` in
the run reports with the existing harness's `--controller` option. Use the
same seed companions, viewport, host, prefix configuration and controller for
`--arm spread` (yielding off) and `--arm yield` (on). The controller checks
the blocker pose before releasing the two admitted crossing goals.

The two runs matched in command inputs and coarse starting poses. Slot 19
had different fine coordinates inside the same cell and was already in
behavior 11 when the crossing order was issued. Both zombies reached their
unchanged goals in both arms. The crocodile moved to the raised dais at
`(19,42,5)` without a player command to it during the crossing. The off run
shows that this relocation can occur with native yielding disabled. The
completed traces contain zero occupied-point samples in either arm, and
the enabled arm records zero native sidestep appends.
[Yielding off](navigation-narrow-mouth-off-20261126.json) ·
[Yielding on](navigation-narrow-mouth-on-20261126.json) ·
[Paired analysis](navigation-narrow-analysis-20261126.json)

The original Save UI also produced `narrow01.sav` and both companions from
the staged passage. Independent reloads observed the crocodile already
moving at the mouth or already idle on the dais. The controller rejected
both starts before any crossing command. The save and failed preparations
are retained for reproduction.
[Save and initial crossing](navigation-narrow-explore-20261126.json) ·
[Reload](navigation-narrow-off-20261126.json) ·
[Reload with Stop](navigation-narrow-off02-20261126.json)

For the reverse setup with yielding off, the blocker was parked again after
the forward crossing. By the pre-command check, one zombie had shifted from
`(22,45,4)` to `(21,45,4)` and was already moving. The controller rejected
the reverse setup before issuing a move. The report's forward crossing
completed normally. [Reverse setup](navigation-narrow-reverse-off-20261126.json)

A live recovery comparison still needs a yielding-off route that sustains
contact with one eligible idle outsider. That setup would also allow a
player Stop during an observed native sidestep.

## Opposing traffic through the temple

One crocodile moved north while two zombies moved south. Each direction
first reached its goals with the other side parked. The paired captures
started in separate restores with the same settled cells, seed, host and
ordinary input. The controller issued both orders before resuming the
same paused World counter in each capture.

| Actor | Paired starting cell | Solo goal | Final pose in both paired arms |
| --- | --- | --- | --- |
| Crocodile 1 | `(20,47,5)` | `(20,39,4)` | Idle at goal |
| Zombie 19 | `(19,42,5)` | `(21,46,4)` | Idle at goal |
| Zombie 20 | `(22,38,4)` | `(22,45,4)` | Idle at `(19,42,5)` after reaching its goal |

In both arms there were five sampling passes with active movement in
both directions inside the floor strip. All three creatures reached their
goals. Zombie 20 reached its goal in idle behavior, then left without a
further player movement order and settled on the dais. The paired
zombie route traces report zero occupied-point samples. The enabled
arm recorded zero native sidestep appends. The cause of the
post-arrival departure remains unverified.
[Solo controls](opposition-off03-20261126.json) ·
[Yielding off](opposition-paired-off-20261126.json) ·
[Yielding on](opposition-paired-on-20261126.json) ·
[Paired analysis](opposition-analysis-20261126.json)

For replay, use the original seed companions and retained `controller.py`
from either paired report with `tools/test-crowd-navigation-live.py`.
Use `--arm spread` or `--arm yield` and the same 1100×850 viewport.
After the original camera setup, park the crocodile with `(735,265)`
and stage the upper pair with `(385,435)`. The measured commands are
`(430,467)` for group 1 and `(675,290)` for group 2. The crocodile's
destination is verified by solo replay and gameplay poses. The route
observer traces the two-member zombie group.

The paired runs restored the seed again because the return leg after
the solo controls failed to restore both starting positions. The earlier
floor-only and unsettled-start attempts were
stopped before opposing travel. The optional order-observer combination
refused at Wine startup with an RTS DLL initialization failure, so the
valid captures use the established route and gameplay observers.
[Setup attempt 1](opposition-off-20261126.json) ·
[Setup attempt 2](opposition-off02-20261126.json) ·
[Startup refusal](opposition-calibrate-refused-20261126.json)

## Why zombie 20 leaves its goal

In two fresh restores, zombie 20 reached `(22,45,4)`, became idle, and
then pursued a world object at `(19,42,5)`. The same transition
occurred with the crocodile moving north and with it parked. Both
replays used the same southbound inputs, coarse starting cells and
test binaries with native yielding disabled.

At original World tick 17681, the probe recorded the entry to
`0x51c3a0` with substate 9 and return address `0x518597`. The actor
was idle at the ordered cell, its movement destination and home were
both `(22,45,4)`, and its chosen destination was already `(19,42,5)`.
The pinned original controller calls selector `0x51db30`, tests its
success, then requests substate 9 at `0x518592`. The selector admits
kind-61 world objects and publishes the chosen cell. The World return
at tick 17681 shows behavior 11 and substate 9. At tick 17682 the
movement destination is the chosen cell, with home still at the old
goal. The zombie ends idle at the dais.
[Original branches, state rows and source provenance](goal-departure-analysis-20261126.json)

The fresh solo control expected the zombie to stay at its goal and
reported an endpoint mismatch after the complete measurement. The
earlier solo leg held its goal after the crocodile had made a round
trip. Which condition made that earlier leg differ remains
unresolved. The probe observes the chosen cell and original branch.
The identity of the specific world object and its eligibility inputs
remain unobserved.
[Opposing replay](goal-departure-opposing-20261126.json) ·
[Fresh solo replay](goal-departure-solo-20261126.json)

The analysis includes the exact disposable probe patch and source
archives. Apply the patch in an owned checkout and replay the retained
controllers with `tools/test-crowd-navigation-live.py --arm spread
--goal-transition-slot 20` and the usual seed, host and output flags.
The optional observer records one actor and preserves original
arguments and control flow. A complete detach footer is required for
the result.

## Stop during the held-blocker sidestep

The live replay at `452348d8e` joined the verified sidestep
append at World tick 17859 to zombie 19 walking from `(21,46,4)`. The
player selected the zombie group and pressed Stop. The command released
zombie 20's hold at tick 17866. Zombie 20 had stayed idle at `(22,45,4)`
through the sidestep and until that new group order. Zombie 19 briefly
entered the sidestep cell `(22,46,4)` while still walking, then returned
and stopped at `(21,46,4)`.

A subsequent ground Move admitted `(21,39,4)` and `(22,38,4)` as the
zombies' two actual goals. Both arrived and settled at those goals. The
controller flagged a mismatch against a goal from an earlier staging leg. Independent review binds the actual recorded orders and original
poses. These observations cover one interruption and replacement on this
campaign setup.
[Retained passage and scale analysis](held-blocker-passage-scale-review-20261126.json)

## North approach with completed Move holds

The original camera replay parked the held zombies at `(20,40,4)` and
`(21,39,4)` and left one crocodile at each end of the approach. Both zombies
were idle at their recorded goals. The first measured angle rejected twenty
candidate crossing clicks at the picking-class guard before a two-crocodile
route was recorded. A follow-up changed camera angle with the same setup.
The follow-up selected both crocodiles and recorded ten group destinations,
all on roof layers 13–17. The controller ended the test before releasing
those orders to the simulation. Ground crossing and recovery at the north
approach remain unverified.
[Retained passage and scale analysis](held-blocker-passage-scale-review-20261126.json)
