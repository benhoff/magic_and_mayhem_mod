# Native wizard AI

NS87 adds a bounded native admission after the ordinary NS86 skirmish. The end-to-end path
covers wizard decisions, spell/target selection, mana admission, cast delivery,
owned effects and portable continuation. Independent component recovery and native
composition have separate evidence; completion of one component does not establish
full original wizard behavior or full campaign integration.

All original addresses refer to No-CD Chaos.exe SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
Preferred-image addresses identify build-specific routines, never native pointers.

## Discovery

[Task-family discovery](wizard-task-discovery-ns87-20261017.json) retains
constructor kind IDs 14–59, their seven original virtual-table slots and literal
spell arguments at availability/readiness call sites. Kind 21 references Cure
(41); kind 17 references Gooey Blob (33); other spells have individual evaluators.
Kinds 14, 15, 37, 58 and 59 have no literal at those two inspected call sites;
that is an unresolved mapping, not evidence that they cannot cast. Kind 15's
retained body enumerates summoned-creature choices. Static exports under
`/var/tmp/magic-and-mayhem-ns87-lab` include read-only pseudocode and bounded
assembly, with original manifest verification before and after. New Ghidra bodies
are discovery candidates; the central binary inventory is not silently broadened.

## Shared spell readiness

`51e530` first compares configured cost with maximum mana as unsigned whole units.
It multiplies cost by 256 and the requested count as DWORD arithmetic, compares
current fixed-point mana as signed, and scans all 42 inventory slots when that
initial balance is insufficient. Each available kind-19 entry contributes its
magnitude shifted by eight; the separate item count is not multiplied here.
The actor and inventory are unchanged by this query.

A nonpositive signed deficit returns zero. Otherwise, kinds 0/24/25/26 can use a
positive configured production rate. Active, eligible, producing actors of the
same owner each add rate shifted by eight. Positive accumulated income yields
the original signed ceiling division multiplied by the configured period.
Other cases return `INT_MAX`. Original DWORD wrapping and signed interpretation
are preserved. Producer predicate `412aa0`, resource generation/consumption and
configuration provenance remain independent contracts.

`wizardSpellAvailability` separately projects `40a950`'s present first wizard and
minimum across observed peers. An observed spell with an infinite wait remains
distinct from an unknown spell. The separate PE32 runtime executes the
complete resident traversal and observed wait calculation.
[PE32 availability contract](wizard-spell-availability-pe32.md)
The spell-control comparison executes whole `51e530`; its native availability
assertions do not claim execution of whole `40a950`.

## Original composition boundaries

Original wizard source registration and queue admission, full per-spell
scoring and replacement control, survival and full repertoire
remain outstanding. The native decision-to-effect admission below composes
selected independently recovered contracts with explicit native policies; it
does not close the original whole-controller gap. Commander features, veterancy
and mana balance changes remain separate.

## Actor-target task execution

`wizard_target_task.*` projects eight complete bodies for spell IDs
41/42/74/78/79/83/84/85. Cure retires when its target is dead or at maximum health;
other task families use their respective target-status admission. Issued tasks
retain their continuing flag without issuing again. A zero mana wait precedes the
actual mana check and inventory-use branch. Spell 74 continues through positioning
after inventory use; the other seven return to await another visit. Spell 79 omits
the second target-health check that the other seven perform. Lower callbacks may
change health/mana, so these ordering differences are observable.

The positioning helper and cast delivery remain explicit services. The original
bodies initialize descriptor words 0 and 7–11; source/target fine-coordinate
production belongs to cast admission. Incidental uninitialized descriptor words
1–6 are excluded from task-body comparison. The source/target IDs, mode 1,
attribution sentinel and final control word are compared with ordered lower calls.
The prospectively bound NS87 run matches65,536 original/native fixtures and379,624
checks under sanitizers. Evidence is scoped to these task bodies and supplied
lower services.

The historical fixture observed execution through cast submission. The PE32
comparison also observes spell 79's two post-cast engine calls. It verifies
the target reload between `0x51f5b0` and `0x50fef0`, the actor flag and the
issued-byte timing. [PE32 execution contract](wizard-task-execution-pe32.md)

## Portable Cure and Magic Sphere evaluators

The evaluator vtables for kinds 21 and 38 at `0x5c5480` and `0x5c5528`
link slots 0–4 to
preparation, fresh creation, next candidate, winner save and lifetime setup.
Slot 5 uses the existing portable execution functions. Slot 6 shares the
original `0x419910` return-only expiry entry. The new C++17 methods carry
logical actor, list and iterator IDs and install the existing
`WizardTargetTask` and `WizardProjectileTask` execution states.

Cure preserves the order of the two maximum-health reads, the unsigned injury
and urgency tests, and the cast-position check. An urgent wizard bypasses the
five context features. Other qualifying actors use the ordered context
features when the provider finds observations. The capped healing contribution
includes recent damage and the conditional 50-point priority. The lifetime
counts World propagation steps or estimates a height-dependent delay.

Magic Sphere admits a resumed stand probe before reading the remaining budget.
Each new target receives a grant of 25. Prediction uses normalized fine
coordinates, bounded motion steps, bounce and miss charges, self-hit veto,
defense rules and signed collateral damage before scoring. A hit on any wizard
adds an eighth to the candidate score. Installing the saved winner captures
the previous command, moves the caster and accounts for turning, travel, mana
readiness and flight. World list construction, stand probe internals, trajectory
stepping, feature construction and score combination remain supplied services.
The Sphere's temporary target feature flag remains a provider input while its
original producer is unresolved.

The comparison checks both factories and preparation paths, candidate deadline,
exclusion and budget continuation, both winner copies and both lifetime
setups using original entry bytes with lower endpoints supplied. Native
fixtures cover positive scoring and the installed cast handoff. Formal dispatch
updates await the pinned whole-image inventory. The
`run-wizards` encounter still uses the authored policies described below.
[Original and native fixture report](portable-campaign-wizard-check-20261202.json)

## Portable ally status evaluators

Kinds 43 and 48 use spells 78 and 84. Their vtables at `0x5c5624` and
`0x5c5640` have independent factory, preparation, candidate, winner and
lifetime entries. The portable methods share the typed ally scan and
height calculation with Cure and install their existing `WizardTargetTask`
execution state.

Both candidates prefetch a target before the deadline check and require
a clear motion status, the two shared actor gates and cast positioning.
Spell 84 also checks the actor flag, profile index and stance. The caster
can bypass the stance requirement when targeting itself. The tile above
must fit below the map height and be open and empty or occupied by the target.

Spell 78 seeds the target score for a wizard when the target context is
nonempty. Spell 84 seeds it for the caster before checking context. Both
look up opponents and allies around the target from the caster's owner and
gate the area pass on the opponent count. The isolated fixture compares
the selected branch, score seeds, signed feature IDs and original double
weights with controlled scoring endpoints, including spell 84's weight 8
for feature 2. The descriptor's temporary flag remains a provider input
pending provenance. The whole scoring kernel and live campaign wiring
remain open. The earlier Cure and Sphere comparison is source-bound to
the pre-extraction layout, and its native suite was rerun with the shared
helpers. [Status evaluator comparison](portable-campaign-status-check-20261202.json)

## Portable ally effect evaluators

Kinds 39 and 51 plan spells 74 and 85. At No-CD vtables `0x5c55ec` and
`0x5c57c8`, slots 0–4 map to the five portable evaluator operations.
Both use the singleton ally scan and install `WizardTargetTask` for the
existing cast execution.

Spell 74 skips allies with nonzero defense status or a blocked target
flag. A nonempty target context seeds a wizard candidate. The target
feature pass still runs for empty context. Candidates with an empty
opponent area advance the scan. Lifetime uses readiness plus eight ticks.
It adds propagation steps in mode 0 or the height estimate in mode 3.
The original uses indeterminate scratch in other modes, which the
portable API rejects.

Spell 85 requires stance 2 and rereads the effect flag after positioning.
The caster gets a self-target seed, then the regional metric in category
0 contributes to feature 55 at weight 2. The target features run before
the count check. An empty target context triggers the area pass. Both
families use the caster's owner to build lists around the target at the
maximum configured range for spells 93, 94 and 95. Spell 85 lifetime
always uses the installed winner's height, readiness and five fixed ticks.

The original fixture checks both successful score argument sequences,
refusals and lifetime paths with supplied World and score endpoints.
The temporary descriptor flag remains a provider input. Regional metric
production, full score equivalence and live planner wiring remain open.
[Ally effect comparison](portable-campaign-effects-combined-check-20261202.json)

## Portable Lucifer's Farewell and Blood Lust evaluators

Kinds 44 and 52 plan spells 79 and 42. No-CD vtables `0x5c5560` and
`0x5c5800` map slots 0–4 to prepare, factory, candidate, winner save and
lifetime. Both reuse the existing portable `WizardTargetTask` execution.

Spell 79 always scans the ordinary ally list. Its target gates include
the wizard profile and stances 6 and 8. A candidate that passes positioning
starts with the target's health as a cost. Damage above 150 adds its excess
to that cost. The evaluator visits eligible World actors in order, measures
distance with the shared wrapped metric, checks terrain connection, then
applies the defense and protection adjustments, health cutoff and wizard
multiplier. Positive net damage triggers the local feature pass when the
target context is populated and contributes feature 129 at weight one.

Spell 42 uses the caster's alternate list when selected. With a populated
target context, half of each signed status duration divided by its configured
duration contributes to a seed that starts at minus one quarter. An empty
context seeds plus 0.6 for an active kind-6 task and minus 0.6 otherwise.
Ordinary creature targets contribute a separate weighted pass. The category-1
regional metric feeds feature 55 at weight two, followed by the weighted
ally and opponent area pass using the maximum of the three configured ranges.

Both lifetimes add five ticks to readiness, plus propagation steps in mode 0
or the height estimate in mode 3. The portable API takes logical World state
and leaves line admission, target context, feature scoring and propagation
behind typed service calls. The fixture compares the arithmetic and ordered
score inputs. The original scoring services, temporary descriptor flag
producer, arbitrary x87 inputs and live binding remain open.
[Scoped comparison](portable-campaign-enchant-check-20261202.json)

## Portable Excalibur and Haste evaluators

Excalibur is spell 83 and kind 47. No-CD vtable `0x5c5608` precedes
the existing actor-target execution with preparation, factory, candidate,
winner save and lifetime. The evaluator checks the target's motion status
before treatment flags and cast positioning. A populated target context
enables the local feature pass and seeds a wizard target. The area pass
uses the maximum of the three configured observation ranges and runs for
a positive opponent count. Either list may be empty. Mode 3 uses readiness,
five ticks and the saved target's height estimate. The other original modes
add the evaluator address to the wait, so the portable lifetime accepts
mode 3.

Haste is spell 82 and kind 53. No-CD vtable `0x5c581c` has a shared
return-only winner slot at `0x4181c0`. The port covers its five substantive
entries. Preparation reads the first source member and snapshots its move
order before checking the singleton root and finite spell wait. The candidate
uses active kinds 1 and 12 and the two urgency flags for score bonuses. It
consumes the prepared visit when it tests travel distance. Wrapped XY and raw
Z feed the stock distance metric. Travel must exceed the maximum observation
range. The candidate contributes a quarter of the excess as an integer to
feature 128 and optionally applies the ordered area pass.

Haste lifetime adds five ticks and propagation in mode 0 or a height estimate
in mode 3. Execution continues while waiting or after requesting mana
inventory. When ready and funded, it reloads the order, casts on the wizard
if the current order is a move to a different cell, and sets the issued
latch. A nonzero active status makes the next execution visit retire.

The isolated comparison checks method returns, ordered inputs and saved
state with supplied World, scoring and cast endpoints. Live planner wiring,
the Excalibur descriptor flag producer, complete scoring and spell effects
remain open. [Scoped comparison](portable-campaign-movement-check-20261202.json)

## Portable mana planning

Unsummon is spell 60 and kind 30. No-CD vtable `0x5c5694` has six
substantive entries. Preparation requires the singleton root, a finite
spell wait and a mana score above minus one. That score uses the whole
mana units and the integer half of capacity. The resulting threshold
normally admits mana below half capacity. Preparation selects the
ordinary ally list and acquires owner context and nearby observations.

The first candidate visit caches two area features, category-1 regional
metric 55 and a doubled scoring input. The scan skips the caster and
allies with the identified active effects. A kind-8 task on the caster also
blocks proposals. The scan compares
half the wrapped distance metric with twice the profile distance.
Order code 6 admits the target independently and adds 0.1 up to one.
Feature 128 measures one quarter of the wrapped distance. The saved target
survives later candidate visits. Lifetime adds five ticks and the height
estimate. Execution checks the saved actor's health and caster readiness
before publishing one cast intent.

No-CD vtable `0x5c550c` uses kind 59 for a mana reserve assessment.
The portable factory, preparation, candidate and forty-tick lifetime
cover its substantive methods. Preparation accepts the wizard profile,
treatment flag and nonzero capacity and queries the ally and context
services. The score considers same-owner living mana producers and all
42 inventory slots, using active kind-19 entries for reserve mana.
Pressure and the summon-count ratio apply separate penalties. Four
thresholds use the signed ratio of actor words `0x922` and `0x926 + 1`.
The resulting score is bounded to minus one through one. Each successful
visit debits one count and clears eligibility. The vtable's winner and
execution entries are return-only.

The isolated fixture exercises both planners with controlled lists,
inventory, scoring and cast endpoints. Unsummon effects, complete World
scoring and live planner binding remain open.
[Scoped comparison](portable-campaign-mana-check-20261202.json)
[Task lookup receiver diagnostic](portable-campaign-mana-caster-lookup-diagnostic-20261202.json)

## Portable Magic Mist and Terror evaluators

Magic Mist is spell 77 and task kind 42 (No-CD vtable `0x5c56e8`). Terror
is spell 76 and task kind 41 (vtable `0x5c5704`). Their five mapped
planner slots cover preparation, candidate iteration, winner save,
lifetime installation and execution. The native C++17 implementation is
`owner_campaign_area.cpp`.

Both candidates move the aim one cell toward the caster on each wrapped
horizontal axis. They inspect the three adjacent height choices in order
and test the first admissible tile against the squared casting radius.
A stand probe starts with a grant of 50 and can continue against the
same opponent after running out of time. A successful probe debits one
candidate count before the affected-opponent list is checked. Magic Mist
rejects blocked columns and uses the caster context if no allies are
affected. Terror skips wizard profiles and excluded targets. It uses
its prepared radius-six ally list and includes the distance and
caster pressure terms.

The winner retains aim, stand and travel. Installation saves the previous
order and starts movement. The lifetime is the greater of the travel and
rotation estimate and the readiness wait, plus 30 ticks. Execution waits
for readiness, checks mana and the exact stand, and uses the terrain
offset when emitting the fine-coordinate cast. It then restores the
previous order and latches the cast.

The [isolated No-CD fixture](portable-campaign-area-check-20261202.json)
exercised the ten pinned bodies and verified the ordered scoring inputs,
budget and saved state, and the cast descriptor and order handoff. The
native and original fixtures supply the World observation, lower stand
search, timing, scoring and cast endpoints. The planner factories, live
World binding and spell effects remain open.

## Portable Earthbind and Levitate evaluators

Earthbind is spell 44 and task kind 23 (No-CD vtable `0x5c55b4`).
Levitate is spell 80 and kind 45 (vtable `0x5c557c`). The mapped slots
cover preparation, candidate iteration, winner save, lifetime and execution.
Both scan nearby opponents with a resumable stand grant of 100. A time yield
keeps the active target and grant. A completed stand refusal resets the
search, while a target that subsequently fails admission can be skipped
without resetting the saved grant.

Earthbind admits three airborne indicators, including stance 15. If the
primary indicator is set, it searches downward past nonempty terrain and
passes estimated fall damage to feature 129. The score uses the prepared
owner context and an extra feature pass for wizards. Levitate excludes
wizards and requires the tile above to contain no terrain and no other
occupant. It estimates a six-level fall, caps the input at twice the
target's health, and adds local-context features and caster pressure.
The fall metric respects the minimum landing row, a ten-level drop cap,
and the original terrain category adjustment.

Both winners retain the target and casting stand. Earthbind adds flight
time to its lifetime and restores the previous order when a dead target
causes retirement. Levitate adds the target's height estimate to the
lifetime. Its height term stays outside the movement call. Both spells
check readiness, mana and the saved stand before calling cast admission.
A successful cast restores the previous order and sets the issued latch.

The [isolated comparison](portable-campaign-ground-check-20261202.json)
executes ten pinned bodies with supplied observation lists, lower stand
search, timing, scoring, movement and cast endpoints. It uses the stock
fall-damage and Earthbind distance helpers in the original fixture. The
[earlier comparison](portable-campaign-ground-move-diagnostic-20261202.json)
caught the Levitate fixture's incorrect movement-argument expectation.
The Levitate target feature flag remains a provider input. The factories,
complete scoring, live World binding and spell effects remain open.

## Portable Gorgon Stare and Subversion evaluators

Gorgon Stare is spell 46 and kind 24 (No-CD vtable `0x5c5464`).
Subversion is spell 54 and kind 27 (vtable `0x5c5544`). The five mapped
slots per spell cover preparation, candidate iteration, winner save,
lifetime and execution. The actor stand search uses a grant of 100 and
retains the current target and frontier across a time yield.

Gorgon Stare skips petrified targets. Airborne ordinary targets contribute
their health to feature 129. For a grounded ordinary target the evaluator
traverses a filtered list, tests whether twice a prospective damage value
exceeds the configured threshold, then checks for the spell-72 alternative
and finite readiness. Two feature passes and a wrapped distance penalty
finish the candidate. The temporary target descriptor flag remains a
provider input.

Subversion checks conversion capacity and retains a population score
derived from the two owner contexts. It skips wizards and debits one
candidate count on a completed stand. The integer success percentage
uses strength and resistance. The weighted benefit includes target
health, four conditional status terms and the selected protection mode.
The candidate also passes the raw success chance, wrapped distance
and a mana contribution below half capacity to the scoring services.

Both lifetimes preserve the prior order and start movement to the saved
stand. They combine rotation, travel, readiness and flight. Gorgon Stare
also advances two ordered propagation records. Both execute one actor-target
cast after readiness, mana and cast-position gates. A dead target restores
the order and retires the visit. Gorgon Stare also retires on petrification.

The [isolated comparison](portable-campaign-control-pair-check-20261202.json)
executes all ten entry bodies. It supplies World lists, the lower search,
scoring, propagation and cast endpoints, and runs the original wrapping and
distance helpers. The [earlier comparison](portable-campaign-control-pair-feature-diagnostic-20261202.json)
caught Subversion's feature-70 weight. The factories, complete scoring,
live World binding and spell effects remain open.

## Portable Bury and Disenchant evaluators

Bury is spell 38 and kind 20 (No-CD vtable `0x5c5720`). Disenchant is
spell 43 and kind 22 (vtable `0x5c5758`). Each has five mapped slots for
preparation, candidate iteration, winner save, lifetime and execution.

A candidate moves the observation's aim one wrapped cell toward the caster
in each horizontal axis, tries three elevations and checks range at the
first eligible tile. Both planners retain the observation and a stand-search
grant of 50 across time-budget yields. A completed stand search leaves the
candidate count unchanged and supplies the success flag in the target score
descriptor. Magic Mist and Terror share the horizontal aim, range and fine
cast-coordinate helpers.

Both spells scan affected opponents and then allies using a radius capped
at nine. Prediction traces through the effect grid from its center to each
actor's wrapped offset, adjusted for half its coarse height. Bury totals
expected damage to non-wizard opponents and subtracts ally damage.
Disenchant combines a counter-dependent health term, resistance-adjusted
status values and health lost to allied removals. It requires a positive net
impact. Both pass that impact into feature 129 and apply two ordered feature
passes. The second uses the caster context when the prepared list is empty.

Installing the winner saves the caster's prior order and starts movement.
The lifetime adds 50 ticks for Bury or 60 for Disenchant after the larger of
readiness time and movement time, including rotation. Execution waits for
readiness, mana, arrival and cast admission. It submits a single terrain-
adjusted cast and restores the prior order. Disenchant clears its counter
between the cast and order restoration.

The [isolated comparison](portable-campaign-terrain-spells-check-20261202.json)
runs the ten pinned entry bodies and the original wrapping and range helpers.
The fixture provides World lists, the lower stand search, line stepping,
attenuation, scoring and cast endpoints. The factory, complete scoring,
effect dispatch and live World binding remain open.

## Portable Storm Lightning and Meteor Shower evaluators

Storm Lightning is spell 88 and kind 50 (No-CD vtable `0x5c54b8`).
Meteor Shower is spell 34 and kind 18 (vtable `0x5c54d4`). Both expose
five recovered slots for preparation, candidate iteration, winner save,
lifetime and execution.

Preparation checks the singleton source and finite readiness. The caster’s
regional observations take priority as the admission test. An in-range
opposing Totem of Life or Guardian can admit an empty regional list.
The candidate scan first consumes a snapshot of observed effects in reverse
order. It admits active opposing Totems and Guardians with clear overhead
terrain. It then continues through the regional observation iterator.

Both paths check cast admission, separation from the active centers of
the same spell and the caster’s exposure. The effect path scores a
candidate before charging its count. The regional path charges after both
affected-list queries, including a location with no affected opponents.
The score weighs damage to opposing and allied effects. Regional candidates
add a metric bonus and apply stance adjustments in opponent-then-ally
order. Meteor Shower uses its own regional feature weights and clamps the
adjusted score to the interval from −1 to 1.

Installing the aim clears the cast latch and adds ten ticks to readiness.
Both spells cast once from the caster’s current position at the saved
cell center, after readiness, mana and cast admission. They issue no
movement order.

The [isolated comparison](portable-campaign-bombardment-check-20261202.json)
executes all ten original bodies. It supplies the observation, affected-list,
exposure, scoring and cast services. The original coordinate helpers and
effect-vector reset run inside the fixture. The exact in-game observation
producer, self-exposure and count providers, complete scoring, spell effects
and live planner binding remain open.

## Portable Guardian and Totem of Life evaluators

Guardian is spell 70 and kind 35 (No-CD vtable `0x5c5854`).
Totem of Life is spell 69 and kind 34 (vtable `0x5c5870`). Each maps
five slots for preparation, candidate iteration, winner save, lifetime
and execution.

Guardian scans regional observations and then owned observations. Totem
of Life uses owned observations. After the range and overlap checks,
the lower placement service supplies a cast cell and a separate height
for scoring nearby actors. Both retain their current observation and a
stand-search grant of 50 across a time-budget yield. The candidate count
stays unchanged. Guardian fetches the next observation as soon as it
scores a candidate. Totem of Life advances on the following visit.

An overlapping allied effect of the same spell can rule out a placement.
Totem of Life adds five cells to its effect radius for this exclusion.
Guardian uses different weights for regional and owned observations and
adds a Lorelei overlap bonus. Totem of Life scores Lorelei, allied and
opposing Guardians, and Pestilence separately. Its healing metric counts
all missing wizard health and half the missing health of other owned
actors. The original actor status flag adds a separate contribution.
Both add a low-mana metric when the configured threshold applies.

Installing a winner saves the caster’s current order and starts movement
to the saved stand. The lifetime is 30 ticks plus the greater of readiness
and movement time, including rotation. Execution waits for readiness,
mana, arrival and cast admission. It casts once at the terrain-adjusted
aim and restores the saved order.

The [isolated comparison](portable-campaign-summon-effects-check-20261202.json)
runs all ten pinned original bodies and the original range and wrapping
helpers. The fixture supplies observation, placement, stand search,
scoring and cast services. The
[earlier comparison](portable-campaign-summon-effects-radius-diagnostic-20261202.json)
caught Totem of Life’s exclusion margin. The
[shared-code regression comparison](portable-campaign-summon-effects-extended-check-20261202.json)
repeats the fixture with the Totem of Fear and Lorelei additions.
The factories, lower placement
and path search, complete scoring, spell effects and live planner
binding remain open.

## Portable Totem of Fear and Lorelei evaluators

Totem of Fear is spell 91 and kind 55 (No-CD vtable `0x5c588c`).
Lorelei is spell 92 and kind 56 (vtable `0x5c58a8`). The C++17
evaluator maps preparation, candidate iteration, winner save,
lifetime installation and execution for each spell.

Totem of Fear scans regional observations before owned observations
and advances immediately after scoring. It rejects a site within
twice the spell radius of another Totem of Fear, regardless of
allegiance. Either an ally or an opponent inside the effect area can
admit a score. The observation source selects the feature weights,
and the score applies low mana before the caster-pressure bonus.

Lorelei uses regional observations and advances on the following
visit. The first nearby start site can move the proposed origin
through wrapped cells. An owner-specific metric of 60 or more
leaves the origin in place. Otherwise the related owner determines
the clearance radius. Lorelei requires placement beyond its own
effect radius from the caster and within casting range. An overlapping
Lorelei or opposing Guardian rules out a placement. Allied Guardian,
Pestilence, the caster’s follow-up spell list and caster pressure
contribute bonuses before the low-mana metric. Lorelei queries the
allied list after finding an opponent.

Both spells preserve the current observation and search grant when the
time budget expires. The saved plan contains the aim, stand and travel
time. Lifetime adds 50 ticks to the greater of readiness and movement
time, including rotation. Execution waits for arrival and cast
admission, casts once at the terrain-adjusted aim and restores the
caster’s previous order.

The [isolated comparison](portable-campaign-totem-lorelei-check-20261202.json)
runs the ten pinned task bodies, their range and wrapping helpers,
and the Lorelei preparation switch table. The fixture provides the
observation and start-site inputs, lower placement and stand search,
list and scoring services and cast delivery. The foreign-site walk,
the coincident-site fallback, full scoring, factories, spell effects
and live World binding still need broader execution evidence.

## Portable Fireball and Chain Lightning evaluators

Fireball is spell 71 and task kind 36 (No-CD vtable `0x5c5410`).
Chain Lightning is spell 87 and task kind 49 (vtable `0x5c5678`).
Both take an ordered nearby-opponent list, cache score contexts and
resume a search for a casting stand. Fireball starts each search
with a grant of 100 and Chain Lightning starts with 50.

Fireball caps its damage metric at twice the target’s health. It
uses target and group feature weights and checks a wizard target’s
health against the caster’s mana and the spell’s damage and cost.
The affordable wizard branch returns a score of one. The other
wizard branch adds a quarter before calling the final scorer.

Chain Lightning starts at the selected target and predicts each
subsequent jump from the ordered actor list. It chooses the nearest
eligible unvisited actor using wrapped cell distance and retains
the first actor on ties. The scan counts up to twenty actors that
pass the visibility and line-of-sight tests. Damage falls with each
jump and includes defenses and a penalty for allied hits. Each
completed prediction costs one candidate count. Positive net
damage continues to scoring, with a bounded base score from
wizard hits and mana affordability. The portable simulation
also bounds the path to the original visited array’s capacity.

The winner stores a target, stand and travel time. Installation
saves the caster’s order and moves to the stand. Fireball adds
flight time. Chain Lightning adds five ticks per configured
jump. Both cast once after readiness, mana, arrival and cast
admission. Fireball restores the order and retires on target death
even after issuing. Chain Lightning checks target death before issuing.

The [isolated comparison](portable-campaign-bolts-check-20261202.json)
executes all ten original methods and the original jump-distance
and coordinate helpers. The fixture supplies observations, actor
visibility, lower stand search, line of sight, score services,
fine-distance inputs and cast delivery. Whole factories, complete
score services, the wider jump-search and defense input space,
spell effects and live World binding remain open.
The score callback also receives a caller-supplied Chain Lightning
descriptor flag. Its original producer remains unresolved.
[Descriptor diagnostic](portable-campaign-bolts-descriptor-diagnostic-20261202.json)

## Portable Pestilence and Judgement evaluators

Pestilence is spell 65 and kind 32 (No-CD vtable `0x5c5598`).
Judgement is spell 81 and kind 46 (vtable `0x5c573c`). Each has
portable preparation, candidate iteration, winner save,
lifetime installation and execution.

Pestilence requires regional observations and a start-site entry
matching the caster’s owner. It rejects proposed origins within
its effect radius of the caster or twice that radius of an active
Pestilence. The placement service resolves the cast cell before
stand search. A placement needs affected opponents. The score
uses a different feature set when owned actors are also in range,
applies a low-mana metric and adds a bonus when the caster knows Cure.

Judgement scans nearby opponents, omits wizard targets and
checks range before searching for a stand. It estimates impact on
nonwizard opponents near the target, using the spell power and
each creature’s resistance to scale its current health. It
truncates the percentage before multiplying by health. A zero
total advances the scan. Group scoring uses the filtered opponent
context when available.

Both spells keep the current target and search grant on a time
budget yield. Pestilence starts a stand search with a grant of
100 and Judgement starts with 50. The lifetime adds 50 ticks for
Pestilence and 30 for Judgement to the greater of readiness and
movement time, including rotation. Both cast once from the saved
stand and restore the caster’s previous order.

The [isolated comparison](portable-campaign-area-damage-check-20261202.json)
executes all ten pinned bodies and the original range and
coordinate helpers. The fixture supplies observations, start-site
data, lower placement and stand search, affected actors, score
services and cast delivery. The factories, complete scoring,
spell effects and live World binding remain open. A separate
run caught Pestilence’s feature weight for `-13`.
[Score-weight diagnostic](portable-campaign-area-damage-weight-diagnostic-20261202.json)

## Portable Fire and Super Fireball evaluators

The No-CD vtables at `0x5c5774` and `0x5c5790` identify Fire
(spell 58, kind 29) and Super Fireball (spell 62, kind 31). Each has
five portable C++17 methods. Both move the aim one cell toward the
caster along each wrapped horizontal axis, try up to three terrain
layers in order, and retain the stand search frontier when the
shared budget yields. They save the aim, stand and travel time, then
add 60 ticks to the greater of readiness or travel plus any rotation.
Execution checks mana, the saved stand and cast admission before
issuing a terrain-adjusted ground cast and restoring the wrapped
previous order.

Fire admits susceptible targets and rejects an aim inside the
prediction radius plus one or on the caster's predicted path. It
counts exposed enemies and allied collateral using the Fire profile.
A positive forecast with an affordable wizard target returns 1
directly. Otherwise the evaluator supplies the wizard count and
predicted benefit to the weighted score.

Super Fireball can prepare when opposing effects are the only
nearby targets. It snapshots effect identities, visits the newest
eligible hostile effect first, and keeps that effect pending across a
budget yield. It uses the ray's remaining power and the target's
health, including a larger penalty when the caster would lose at
least half their health. Storm Lightning and Meteor Shower effects
contribute signed weight according to allegiance. Effect candidates
skip actor-specific scoring features. The producer of the temporary
actor descriptor flag remains unresolved. The stand provider supplies
it to the portable evaluator.

The [paired fixture](portable-campaign-fire-spells-check-20261202.json)
checks all ten original bodies and their vtables, including original
aim placement, Fire susceptibility, opposing effect count and range
helpers. It passed 543 native checks and 558 isolated original checks.
The reference uses supplied observation lists, route and ray services,
score callbacks and cast delivery. Lower World implementations,
dispatcher binding and live cast outcomes remain open.

## Portable Sloth and Tornado evaluators

The No-CD vtables at `0x5c57ac` and `0x5c57e4` identify Sloth
(spell 68, kind 33) and Tornado (spell 75, kind 40). Each has
five portable C++17 methods. Both require an eligible singleton
wizard and a nonempty nearby opponent list, then acquire a filtered
caster context and nearby allies. Each aim starts one wrapped cell
toward the caster along each horizontal axis. The candidate tries
three layers in order using tile occupancy, support, validity and
boundary checks. The first admitted layer goes through the range
checks. The stand search keeps its grant and frontier across a budget
yield. A successful stand consumes one candidate from the shared
budget even if scoring rejects it.

Sloth excludes the actor state represented by the original `+0x77c`
field. It scores affected allies and opponents within its configured
radius, the weighted distance to the aim and a caster pressure bonus.
Tornado excludes the two original actor flags at `+0xde3` and `+0x723`.
It checks the caster's projected path against the observation with
radius five and excludes aims within seven cells of the caster.
Tornado scans the aim column for terrain runs and uses the open tile
above the last completed run as its scoring center. The saved aim
remains the tile selected for casting. Tornado weighs opposing and
owned actor health or fixed values by creature type and rejects a
nonpositive total.

Both tasks save aim, stand and travel. The lifetime adds 50 ticks for
Sloth or 60 for Tornado to the greater of readiness or travel plus
rotation. Execution checks readiness, mana and cast admission at the
saved stand, then issues one terrain-adjusted ground cast and restores
the previous wrapped order.

The [paired fixture](portable-campaign-sloth-tornado-check-20261202.json)
passed 545 native checks and 569 isolated original checks across all
ten entry bodies and both vtables. It executes original coordinate,
range, distance and pressure helpers. The fixtures supply the lower
terrain admission, World lists, stand search, score reduction and cast
delivery. Factory and live dispatcher binding and in-game effect
outcomes remain open.

## Portable Gooey Blob and Tangle Vine evaluators

The No-CD vtables at `0x5c542c` and `0x5c55d0` identify Gooey
Blob (spell 33, kind 17) and Tangle Vine (spell 35, kind 19).
Each has five portable C++17 methods. Both prepare a singleton
wizard from regional observations, select the nearest actor in
each group and search from that actor toward the caster. The
portable search keeps signed priorities, ordered equal-priority
entries, predecessors and the closest node. It refunds unused
units to both budgets and retries the queue entry whose expansion
used the final unit.

Gooey Blob checks the group for the original actor exclusion and
tries the approach aim before the group-center aim. Nearby allies,
the caster's projected path and existing effects can veto either
placement. The evaluator can yield both candidates in the same
group. It chooses the actor-target stand search when the aim tile
admits a creature target. Gooey Blob checks its stand before spell
readiness and continues to cast admission after requesting mana.

Tangle Vine checks caster pressure during preparation and execution.
When the proposed aim falls within the helper's distance limit,
Tangle Vine rejects placement strictly inside twice its radius of
an existing vine. It uses one candidate per group and ground cast
admission. The lifetime margins are 50 ticks for Gooey Blob and
12 for Tangle Vine. Both restore the previously captured order.

The [paired fixture](portable-campaign-entangling-check-20261202.json)
passed 503 native checks and 540 isolated original checks across
all ten bodies and both vtables. The original comparison exercises
priority relaxation, a budget yield and resume, path reconstruction,
the ordered scoring inputs and cast handoff. World grouping, movement
expansion, route-to-aim placement, effect lookup, stand search, score
reduction and cast delivery are supplied services. Factory and live
dispatch binding and in-game outcomes remain open.

## Portable Lure and Illusion evaluators

The No-CD vtables at `0x5c56b0` and `0x5c58c4` identify Lure
(spell 50, kind 25) and Illusion (spell 86, kind 57). The five
C++17 methods for each preserve preparation, resumable candidate
evaluation, winner storage, lifetime installation and execution.
Both carry the selected target, cast stand and travel time between
evaluation and execution.

Lure checks hostile sentry sight lines using wrapped coordinates and
definition heights. The candidate score uses different ordered features
depending on nearby allied support. Its movement lifetime includes a
target-height estimate and half the effect delay. A dead selected target
ends the task and restores the previous order even after a cast.

Illusion requires more than two free capacity units and builds its
candidate list from both local observation pools. Two qualifying wizard
members of the owner's population disable wizard targets for the scan.
Illusion checks the wrapped distance inclusively, debits one budget
unit before scoring a candidate and applies ordered player penalties
with a floor of −1. At execution it rechecks that the target is
active and alive.

The paired fixture passed 232 native checks and 309 isolated
No-CD checks. It exercises both vtables, the exact ten entry bodies,
the original distance predicate, budget yield and resume, the ordered
scoring terms and call arguments through cast and order restoration.
Observation production, line tracing, stand search, score reduction
and World effects use supplied services. Factory and live dispatch
binding and in-game outcomes remain open.
[Paired fixture](portable-campaign-utility-check-20261202.json)

## Portable Spying Eye and Raise Dead evaluators

The No-CD vtables at `0x5c56cc` and `0x5c54f0` identify Spying Eye
(spell 22, kind 16) and Raise Dead (spell 52, kind 26). Each has five
portable C++17 methods covering preparation, candidate evaluation,
winner storage, lifetime installation and execution.

Spying Eye checks creature capacity, the owned population and sight lines
to observed opponents. It traverses the column range across the map seam
and resumes the current column when the budget expires before cast
admission. It checks upper placements above a solid run, compares sight
lines to existing Eyes and applies the original height and terrain terms.
The accepted cast probe consumes two budget units.

Raise Dead visits observed corpses in reverse order and filters activity,
health, creature profile, owner relation, range and placement. It preserves
the cast-position search state on a budget pause. After the corpse list it
can inspect up to 100 terrain entries and choose a prospective creature
profile from the original three-way random mapping. Both branches debit
one budget unit per accepted candidate. Execution rechecks the target at
the saved stand and restores the prior order after issuing the cast.

The paired fixture passed 198 native checks and 309 isolated
No-CD checks across all ten bodies and both vtables. The original fixture
exercises the wrapped distance predicate, column scan and upper placement,
budget pause and resume, corpse and terrain scoring, lifetime and cast
handoff. Observation production, terrain and sight queries, lower stand
search, feature reduction and spell effects use supplied services. Factory
and live dispatch binding and in-game outcomes remain open.
[Paired fixture](portable-campaign-summoning-check-20261202.json)

## Portable regional movement and final spell evaluators

The final C++17 batch covers 24 task methods across the following No-CD
vtables. Callers supply typed observations, World queries, model scoring
and command delivery.

| Kind | Vtable | Task | Recovered decisions |
| --- | --- | --- | --- |
| 11 | `0x5c59f8` | Group regional movement | Five random region attempts, friendly sight and claim checks, per-member search continuation, risk aggregation and installed movement. |
| 28 | `0x5c565c` | Teleport, spell 55 | Move-order placement, mode and distance gates, danger features and one cast from the live move order. Four substantive slots and a shared return-only save slot. |
| 37 | `0x5c5448` | Lightning, spell 72 | Reverse effect scan, actor damage and wizard priority, distinct installed target forms and one-shot delivery. |
| 54 | `0x5c5838` | Group Haste, spell 82 | Source and move-order scoring, save-time queue rebuild, refused casts retried at the tail and ten-tick cooldown. |
| 58 | `0x5c549c` | Script-requested casting | Request binding, conditions and placement, known-spell scan, optional mana funding, completion and previous-order restoration. |

The group Haste candidate filters restricted members while save rebuilds
the queue using activity, health, owner and existing Haste. The script
ground candidate updates installed target and stand fields before the
separate save callback copies the pending fields. The native fixture
checks both field updates and the save overwrite, matching their order in
the original fixture.

The native fixture exercises budget suspension and resumed kind 11 route
scoring through typed edge expansion. The original fixture checks region
deadline and sight rejection, winner copy, lifetime, risk stop and movement
handoff. It also covers Teleport placement and live order execution,
Lightning actor and effect gates, group Haste queue retry and cooldown,
and script request completion. Whole-image dispatch, stock World service
bindings, installed gameplay and live replacement remain open.
[Paired fixture](portable-campaign-final-recheck-20261203.json)
[Method catalog](portable-campaign-task-methods.md)

## Native decision-to-effect admission (NS87)

`native-encounter run-wizards INSTALL 0 0 32 32 SEED TICKS NEW.snapshot`
activates an opt-in, headless, eight-slot mixed encounter. Slots0/3 are wizards,
1/2/4/5 are initial Crocodiles, and6/7 are one-time summon destinations. The
immutable profile uses installed `Greek41.wzd` (Gaea:700 health,145 mana),
`Greek Male.ani`, encrypted creature/HTH/spell/effect-animation definitions,
Crocodile ANI and the Celtic Plains MAP/TTD crop. Both factions receive authored
mid-game knowledge of Crocodile17, Cure41 and Magic Sphere73. Cure is an explicit
fixture input; these three bits are **not** a reconstruction of Gaea's starting
WZD repertoire. Original spell costs remain intact: Crocodile costs51, which
exceeds Cornelius's50 maximum and was the reason to choose Gaea for this fixture.

The shared recovered count selector visits four native families (fallback, Cure,
Sphere, summon), with four candidate visits per controller/frame. It checkpoints
partial selection, cursor, best candidate and strategic RNG. Utility values,
healing thresholds, current-position target choice, task admission/cadence and
positioning are native policies. Cure prefers injured allies, with priority for
an endangered wizard; Sphere selects enemies with a physically clear predicted
shot; summoning fills an unused same-owner Crocodile slot, up to three living
creatures. None of those utility scores asserts recovery of the original
per-spell inference/evaluator pipeline. The existing ordinary owner source
planner is excluded from this mode; ordinary creature autonomy still runs.

Actual cast admission debits fixed-point mana and records observed/learned
spell state. Source and target centers use the owned size/height definition,
with actual installed directional `LRCOffsets` and current motion direction.
The initial development profile omitted centers, causing shots to hit terrain
at the caster's feet; a second adapter correction translates native one-based
occupancy identities to zero-based effect collision ordinals. Both corrections
are application bindings, independently of the original task/effect comparisons.
Prediction and delivery now share normalized launch setup, the actual owned
terrain catalog, trajectory stepping and creature footprints. Prediction admits
only a shot whose first current-position collision is the intended enemy; moving
target prediction and binding the recovered `44a500` evaluator to this
encounter remain pending. A target can move after selection; cast-time prediction rechecks before
spending mana.

Cure executes the recovered41 task, cast admission, selected type11-to77
transition and the actual installed Cure animation. Animation completion applies
recovered healing/status cleanup to the owned health/maintenance projections.
Magic Sphere executes its recovered73 task, type3 admission, trajectory/motion
initialization, terrain/creature collision and defended actor damage, including
recent-attacker/time updates. Effects use16 owned slots and generation counters.
The native host releases bounced/resolved projectiles instead of owning their
original impact/bounce visuals, and supplies logical audio without a sound backend.
Summoning uses a native legal-ground search and first-use identity activation;
original `48f490`/`48f690` allocation/factory and full summoned-creature creation
are excluded. Corpse slots are retained and never recycled by this admission.

Producer eligibility is an explicit controller input, false for both ordinary
mixed journeys. The authored care test enables same-owner production using
file defaults5 units per5 ticks (pinned `5e1908`/`5e1904`); this is not recovery
of original power-point ownership or `412aa0`. Native inventory consumption uses
one available kind19 item, decrements its count and credits its configured
magnitude; whole original `51d570` inventory use remains pending. These are
native resource policies, separate from the independently compared `51e530`
readiness arithmetic. No spell cost or balance configuration was changed.

Wizard health, ordinary melee/reach/stun and reservation cleanup run through the
owned encounter. Wizard defeat retires its native tasks and releases occupancy
through the fixed-pool lifetime policy. Campaign loss, scripts, transformations,
owner transfer, special wizard death effects and progression remain outstanding.
This is native decision-to-effect integration for three admitted spells, **not
completion of full original wizard AI or its entire repertoire**.

## Portable state and failure boundary

[Wizard continuation format](../formats/native-wizard-continuation.md) records
CMD1v20 and the immutable `MNMWIZ01` profile. Active selectors/candidates/tasks,
issued latches, start/expiry/serials, learned/observed state, resources, inventories,
producer input, effects, ANI interpreter, trajectory/collision caches and strategic
RNG are portable values. No Qt/Wine callback, original address or host pointer is
serialized. Old CMD1v1–19 hosts keep their layouts; writing wizard state as v19 or
older refuses. Static wizard/configuration/actor inputs are checked against the
selected immutable profile on restore. Bounds and task conservation are checked
before publication; active ANI state is also restored against its exact sequence
before the next wizard update. Invalid sequence-specific interpreter state refuses
the staged step. An optional operation-local verifier runs after wizard work;
exceptions discard the complete staged frame, including mana/effects/commands.

First-use activation also resets the summoned creature's execution wander home
to its spawn point, with an explicit verifier assertion.

The bounded native test runs two2048-frame mixed seeds, an authored512-frame
injured-ally/inventory/producer fixture and a512-frame wizard projectile-defeat
fixture. Care/duel modifications are explicit test inputs; public cold-process
continuation is checked against the unmodified mixed profiles. Independent
original task/effect tests supply their lower services and do not claim a whole
original mixed encounter. Development failures and superseded binaries remain
under `/var/tmp/magic-and-mayhem-ns87-lab`.

## Reproduction and remaining original work

Run `tools/test-wizard-spell-control.py`, `test-wizard-target-task.py`,
`test-wizard-projectile-task.py`, `test-wizard-ground-profile.py --asset ANI`,
`test-cure-effect.py` and `test-projectile.py` with new output paths and prospective
`--claims` declarations for source-bound original/native/sanitizer comparisons.
`tools/test-wizard-ai-integration.py --install INSTALL --build-root NEW_BUILD
--output NEW_OUTPUT --claims CLAIMS` performs clean native/sanitized builds,
legacy/core regressions and cold/public CLI restores. Use the main checkout's
retention guard before producing storage. These comparisons bracket immutable
original use with manifest verification; no original file is patched.

`tools/export-wizard-ai.py` reproduces204 pinned read-only disassembly ranges and
optional Ghidra pseudocode. `export-wizard-ai-inventory.py` seeds the nine compared
wizard task entries; `review-wizard-ai-inventory.py` admits only their exact
reviewed body boundaries/hashes, retaining the prior6692 functions, flows and
unknowns. The resulting6701-function inventory does not infer semantic coverage
for every function. Static constructor/vtable mapping of46 wizard task kinds and
the confirmed execution dispatch slots remain separate from native implementation.

`AI.wizard-controller` remains partial understanding with no whole-controller
implementation/comparison/integration promotion. Remaining work includes original
source/brain admission and scheduling, availability peer traversal, every original
per-spell prepare/next/save/scoring/lifetime/replacement/survival branch, other
spells and secondary/status/area effects, original resource/item/factory ownership,
script/campaign consequences and a captured original candidate-to-cast pipeline.
Commander orders, veterancy and mana economy changes remain outside this work.


## Additional collision boundary discovered during NS87

A broader first collision experiment increased per-visit steps from0–4 to0–16
for moving types3/13/22/24/36 with spell73. Fixture297's second visit returned4
in the original and3 in the native model. Read-only disassembly at488b19–488b53
shows a post-motion normal spell allowance of metadata distance+32, compared
with the signed trajectory counter divided by2 (truncation toward zero).
Types3 and71 explicitly continue past that condition; other moving types return4.
This newly exposed nonprojectile branch is `FX.motion-distance-stop`, with no
implementation/comparison promotion. The failed experiment and its exact source,
claims and executed binary remain at `collision-accepted-v1/failed-source` under
the NS87 raw evidence root. Subsequent comparison restricts the moving record
to actual type3; it does not erase or validate the excluded branch. Wider catalogs,
nonzero distance metadata and type71 remain separate original-comparison gaps.


The initial native integration build completed clean native64 and ASan/UBSan/LSan
compilation and native/core/ordinary runs, but was stopped before full sanitizer
acceptance to correct the summoned wander-home input. That v1 run is explicitly
superseded, not accepted evidence. The final v3 validation uses the same configured
build trees incrementally, rebuilding changed source and test inputs; its
`clean_rebuilds` field is false and `incremental_rebuilds` true. All declared and
compiler dependency hashes must remain stable across that execution, and exact
executed binaries and portable artifacts are retained separately. A clean
bootstrap is not substituted for current-source integration evidence.


The expanded motion bounds are restricted to actual type3. Other previously
admitted moving types retain their old iteration<=8/counter<=64 limits, and the
new spell73 creature-collision admission refuses non-type3 records. This preserves
prior bounds while `FX.motion-distance-stop` remains unresolved. V2's native
summon-fix journey passed, but that integration run was superseded before final
acceptance to apply this restriction; v3 carries the current source bindings.
The initial import hashes in `wizard-effects-import-ns87-20261017.json` describe
the import event, before these subsequent local admission guards.


## Accepted current execution

`NS87.native-wizard-encounter` binds341 current compiler/build inputs and the
headless three-spell scenario. Native64 and ASan/UBSan/LSan agree on5120 frames,
426277 checks,116 sliced restores,27 refusals and4 complete-frame rollbacks;
63 casts,28 heals,27 actor impacts,4 summons, one mana-item use,204 production
visits,9 health-to-zero transitions and3 wizard defeats. All portable wizard
snapshots/traces match across builds. Seventeen cold-process restores and the
public `run-wizards`/`resume` path produce identical snapshots with `PATH` set
to a nonexistent directory during resume. Ordinary skirmish/encounter and both
sets of core command regressions pass. Installed/original inputs and declared/
compiler source hashes remain unchanged; exact executed binaries are retained.
The final run is explicitly incremental after the retained clean bootstrap.

The current type3 collision result is `NS87.projectile-collision-original-v3`;
the earlier passing source version is retained under its original evidence ID.
Historical records are not rehashed to match subsequent admission guards.
The independent component records promote only their stated original scopes;
headless integration promotes only `NP.native-wizard-encounter`. Full original
`AI.wizard-controller` remains partial/unimplemented/uncompared.
