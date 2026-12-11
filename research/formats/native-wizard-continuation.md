# Native wizard continuation

NS87's opt-in wizard encounter uses the existing native command session and
snapshot envelope. This is a native wire contract, not an original executable or
save-game layout. See [wizard admission and evidence](../runtime/wizard-ai.md).

## Immutable profile: MNMWIZ01

All counts are little-endian32-bit unsigned integers. A blob is a count followed
by exactly that many bytes (at most8MiB each). The layout is:

1. Eight literal bytes `MNMWIZ01`.
2. Inner `MNMENC02` encounter blob, scenario10/eight creature slots.
3. Installed WZD blob (`Greek41.wzd`).
4. Installed wizard ANI blob (`Greek Male.ani`).
5. Packed/encrypted `spells.cfg` blob.
6. Packed/encrypted `effectani.cfg` blob.
7. Effect ANI file count, matching the decoded effect animation recipe catalog.
8. One ANI blob per catalog asset, in ordinal order (13 in the pinned fixture).

Trailing bytes refuse. The inner profile owns encrypted creature/HTH rules,
Crocodile ANI, MAP/TTD and crop. Asset path case is resolved uniquely while loading;
the portable profile stores bytes, not installation paths. The profile also
selects the native authored three-spell policy and learned fixture. Gaea's WZD
provides stats; the fixture learned list is independent of WZD starting spells.
All inputs are in the snapshot campaign/profile bytes, so mixed encounter resume
requires no installation, Wine, Qt or original PE.

## Mutable command state: CMD1v20

Version20 retains the version19 continuation layout and appends an optional
wizard state to `NativeProviderState`; older versions omit it. The exact ordered
field definitions are in `apps/command-session/codec.cpp` and the owning structs
in `native_wizard_state.hpp`. Integers use the existing explicit scalar codec;
Boolean/optional/vector tags are validated, vector lengths are bounded, and
scores preserve32-bit float bits. The total command-state limit remains1MiB.
Writing wizard state with an older version is refused, never truncated.

The wizard state owns:

- Frame/next task serial and cast/heal/impact/summon/retirement/decision/mana/
  regeneration/refusal/bounce/expiry counters.
- Planning/production/effect-capacity inputs and ordered controllers. Each
  controller retains actor identity, maximum mana, producer flag,104 learned
  bits, selector, cursor, candidate/best plan, active spell/target/stand/aim/
  score/start/expiry/serial/issued state and next think clock.
-104 spell definitions and recovered cast admission state: costs/modes, observed
  matrix,124 learned bits per owner, notices, fixed-point resources, directional
  muzzle offsets, facing and admission counters.
- Separate250-word strategic RNG state and cursor pair.
- Fixed owned effect slots and generation, selected ANI asset/sequence and
  interpreter state, Cure or projectile state, placement parameters/position/
  sentinels, trajectory and collision caches.
- Eight first-use summon-slot flags and chosen Cure/Sphere animation identities.

Existing creature inventories, health/maintenance, action/motion/route state,
terrain reservations and backend combat state remain in their existing owned
continuation sections. The wizard model contains IDs and values; operation-local
services/verifiers do not enter the wire representation.

Decode/publication checks configuration bounds, clocks, actor/mana identity,
selector validity, plan coordinates/score/serials, effect references/coordinates/
lifetimes and `retirements + active tasks == nextSerial - 1`. Runtime restore also
binds immutable wizard/spell/muzzle/actor definitions to the selected profile.
Exact ANI sequence restoration occurs before wizard work on the next staged step.
Unsupported spell families, polymorph and reused creature identities are excluded.
Any provider/verifier exception discards the entire staged frame.

## Mixed planner state in CMD1v21

Version 21 introduced the combined scheduler. Each wizard plan appends the
readiness wait used to install a summon. Each controller appends a task
execution-complete flag. The optional mixed driver record appends the
recovered count driver's clock, source phase, current source, execution
queue and pending roots. Roots name creature slots and execution entries
name task serials. The ordinary planner's next serial allocates identities
for both families, while the wizard counter tracks wizard installations.

The codec validates source membership, serial uniqueness and the pending
phase. A completed summon remains attached to its wizard until the common
driver retires it. Earlier version 20 snapshots retain their separate
schedulers on resume. Encoding a mixed driver as version 20 is refused.

## Summoned ordinary sources in CMD1v22

Version 22 added summoned ordinary sources. After the wizard record it
appends an optional vector of ordinary singleton planner continuations,
ordered by actor slot. Each source keeps its own selector, search, random
state and active task. Sources use the primary planner's inference model
and next task serial. The optional marker distinguishes a new encounter
before its first birth from an older checkpoint.

When a kind 15 cast activates a reserved AI summon slot, the encounter
registers that slot as a source in the same World update. It enters the
shared driver's root traversal when the driver next refills the root
queue. The driver uses the same root and task serial fields for resumed
planning and execution. Cleanup removes dead summon sources and their
pending roots. This encounter uses each reserved slot once.

Version 21 snapshots keep their original source membership on resume.
Encoding a version 22 source registry as version 21 is refused.

## World-owned summon sources in CMD1v23

The combined encounter now appends a World summon generation table.
Zero entries identify slots outside the reserved pool. Each nonzero entry
must match the actor generation published in the World snapshot. The
immutable encounter profile determines which slots belong to the pool.

The World registers living AI summons and removes dead sources at its
update boundaries. Removing a source removes its pending root, any visit
in progress, and its installed serial from the pending execution queue.
After actor removal, a later cast can reuse the slot once its outstanding
target references permit it. Reuse advances the handle generation,
restores the actor's initial profile state and starts a fresh singleton.
Older versions preserve their source and slot admission policies.

## Mixed group source in CMD1v24

The grouped encounter appends two preplaced creature slots to define
the base membership. The ordinary planner's existing member list stores
the live roster. A reserved summon from the same owner can fill a third
place. The World reconciles membership with actor life and the summon
generation table. A joined summon has one source through the group.

A membership change restarts partial selection and per-member path
work. The installed group task stays with living members and retains its
serial. If the first member dies, the next live member becomes the source
root and the World removes the old pending root. An empty group loses
its installed task. The remaining wizard and singleton sources keep
their entries on the shared driver.

The grouped mode writes version 24 and refuses downconversion. Earlier
versions keep their original singleton and summon admission policies.

## Automatic mixed source graph in CMD1v25

Version 25 permits the existing owner source graph and wizard records to
appear together. It retains the version 24 field layout. The owner source
graph owns the driver clock, current visit, queues, proposal scratch and
shared serial sequence. Its wizard leaves participate in root traversal.
Wizard spell plans stay in their controller records and ordinary kind 6
tasks bind to graph roots through the recipient table. The optional mixed
wizard record identifies the shared task policy and keeps its old driver
and pending roots empty. The separate summon registry also stays empty.

The World uses the existing summon generation table. Each living admitted
ordinary creature enters the graph as an independent leaf. A merge can
bind one task to their shared root and retire the previous bindings and
execution entries. The decoder checks the combined roster, root ownership,
task serial uniqueness across the two families and absence of a second
driver. Writing or reading a combined graph under versions 1–24 is refused.

## Automatic mixed source splitting in CMD1v26

Version 26 adds an optional detached root to the owner source record and
a split-admission flag to the native provider record. The graph stores
the existing split proposal stage, member order, partial evaluator and
recipient bindings. The flag enables the recovered split-first decision
in the mixed graph. Version 25 snapshots resume with their merge policy.

After a split, the old root retains the selected members and the winning
proposal. The detached root gets a normal planning visit for its own
members before it participates in another topology decision. Its pending
root ID persists even when that visit takes more than one tick. Completing
the visit or removing the empty root clears the ID. The split retires any
obsolete task binding and removes its pending execution serial.

## Mixed retreat planning in CMD1v27

Version 27 appends optional retreat state to the owner source record.
The state identifies the wizard-led root and its task recipient, and
stores the kind 12 inference model. A pending general queue visit stores
the prepared evaluator, ordered connection slots, visited and selected
regions, the current member's regional probe and the members' origin
regions. Budget, serial allocation and random state stay in the shared
driver and source records.

Once installed, the task stores its serial, lifetime, risk, destination
and member IDs. Restore validates the binding against the source graph
and validates the shared scheduler state. Versions 25 and 26 resume
their existing policies. Writing retreat state with an older version is
refused.

## Commander guard planning in CMD1v28

Version 28 extends the optional defence source record. A kind 14 visit
stores its prepared evaluator, commander slot, member order, origin
regions and partial regional probe. The presence of this scan resumes
the secondary evaluator. The completed primary interaction count records
that the kind 5 visit already finished. The fixture has an empty
interaction book, so the primary visit has no partial candidate to save.

Kind 14 uses the shared source binding, task serial and lifetime fields.
Execution reads the commander's current position. Kind 12 still defaults
to version 27. A version 28 guard state cannot be written as version 27.

## Scripted coordinate interaction in CMD1v29

Version 29 extends the optional general-task source record with one
authored coordinate interaction. The record stores the scout slot,
target and interaction status. A pending task stores the primary
interaction scan, member cursor and partial regional probe. An installed
task retains its winner with the scout's original source, the destination
and execution timing. The shared source record still owns the task serial,
lifetime and binding.

The fixture reconstructs the fixed coordinate record from its typed
continuation fields. The finished state survives task retirement so the
one-shot interaction stays complete on resume. Guard defaults to version
28 and retreat to version 27. Writing interaction state with an earlier
version is refused.

## General evaluator bank in CMD1v30

Version 30 appends the optional bank configuration and the installed kind
to the general-task source record. The existing model field owns the
kind 12 inference data and the bank adds the kind 14 model. The three
possible pending scans identify their evaluator and queue phase. Only one
scan or installed task can own the source at a time.

The installed kind selects the execution adapter independently of the
coordinate record's completed state. Restoring a guard scan resumes the
secondary visit. Restoring a retreat scan resumes the primary visit.
Separate interaction, guard and retreat profiles keep their existing
default versions. Writing bank state with an earlier version is refused.
