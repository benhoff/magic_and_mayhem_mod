# Native single player engine completion plan

Reviewed against local master `02a07b2b6aa99b8342842e141fa789efcd90cf08` on
2026-11-09. This is a planning baseline, not new engine execution or a status
promotion. The [behavior register](../research/runtime/coverage/register.json)
and its source-bound evidence remain authoritative for demonstrated behavior.

The target is native ownership of original single-player gameplay, delivered in
playable increments using the existing native renderer and recovered libraries.
Multiplayer stays on the existing original/Wine implementation. Rehosting the
original executable without Wine is a separate project and is not a prerequisite.

## Completion scope and retained implementations

The baseline is the pinned No-CD build already used by reconstruction, with
installed original assets and classic rules. Complete single-player means the
original campaign from new game to final completion, its playable wizard and
difficulty choices, and single-player Quick Battle. Phase S0 must enumerate the
actual maps, creature profiles, spells, objects, objectives and branch conditions
before assigning a closed denominator. A small crop or an authored campaign is
an intermediate milestone, not the release domain. Unknown required content
remains a gap. Changes to this target require an explicit scope amendment.

| Responsibility | Final owner or policy |
| --- | --- |
| World state, scheduling, entity lifetimes, navigation, combat, AI, spells, scenario and campaign progress | Native single-player simulation; no original simulation callback or hidden fallback in an accepted native session |
| Rendering and scene presentation | Reuse native renderer and SceneSession; preserve their independent rendering acceptance requirements |
| Native checkpoints and campaign continuation | Native, with complete resource and continuation restoration |
| Multiplayer, networking and original multiplayer saves | Existing original/Wine backend; retain its current supported scope without adding a networking rewrite |
| Existing original saves | Remain usable through the legacy backend. Native import/export is optional follow-up; structural decoding does not establish playable restoration |
| Audio output, movies, menus and asset decoding | Reuse current services and backends. Declare each dependency; Windows-backed peripheral services may remain isolated where they do not own gameplay decisions or state |
| Reference execution and diagnostics | Original executable and Wine may remain research tools |
| Commander enhancements, veterancy and revised mana economy | Deferred until the classic baseline is validated; separate rule profile and balance work |
| Other executable builds, native networking, broader platform support | Separate milestones |

Select native single-player or legacy/multiplayer before session creation. Each
backend owns its whole session, save namespace and lifecycle. Do not switch a
running world between engines. Unsupported native content must refuse before
starting or terminate with a retained diagnosis, without silently continuing in
the original engine. Keep existing legacy launch behavior available explicitly.

Track three different verdicts: **native simulation complete**, **integrated
native single-player accepted**, and **Wine-free single-player deployment**.
The first requires no original gameplay execution; the second additionally
requires usable presentation/input/media and full journeys; the third requires
retiring any remaining Wine-backed peripheral services. Multiplayer may continue
using Wine after any of these verdicts.

## Assessment of existing structure

The architecture already separates native state, build-specific reconstruction,
services, presentation and injected adapters. Preserve those boundaries. The
missing structure is a complete composition and acceptance contract: which
provider supplies every required consequence, who owns its continuation, and how
all supported content reaches native execution.

| Area and existing starting points | Remaining gap and consequence |
| --- | --- |
| [World and persistence](../game/README.md), `WORLD.owned`, `NP.checkpoints` | Native handles, staged ticks and snapshots exist. Their native policies do not complete original tick scheduling or entity lifetimes (`GP.tick`, `GP.lifetime`). |
| [Command session](../apps/command-session/README.md), `AI.native-command-session` | Canonical commands and providers compose real recovered bodies. Dense fixed actors, supplied consequences, profile refusals and opaque backend continuation still limit general worlds. |
| [Installed encounter](../apps/native-encounter/README.md), `NP.native-owner-skirmish`, `NP.native-wizard-encounter` | Ordinary battles and selected wizard effects execute natively. Species, strategic families, dynamic factories and full World services are not covered by these bounded encounters. |
| [SceneSession](../apps/scene-session/README.md), [scene renderer](../renderer/scenes/README.md) | An owned semantic presentation interface exists. Complete original world extraction, visual providers, picking side effects and lifecycle composition still need scoped proof. |
| [Cell production](../research/runtime/native-world-cell-producer-20261020.md), [actor lifecycle](../research/runtime/native-actor-lifecycle-20261020.md) | Recovered orchestration is reusable, but external animation, occupancy, owner, resource and other callbacks still supply behavior. Native entry execution is not complete service ownership. |
| [Campaign applications](../apps/skirmish/README.md), `NP.campaign-session`, `NP.campaign-graph` | Native persistence and authored objectives/graphs exist. Original scenario semantics, rewards and full campaign progression (`GP.progression`) need implementation and comparison. |
| [Original persistence research](../research/runtime/persistence-progression.md), [saved world decoder](../assets/save_world.hpp) | Envelope/block decoding and byte retention are not semantic restoration of active tasks, identities, resources or pending events. Keep legacy saves on the legacy backend until an explicit importer is proved. |
| [Simulation dashboard](../apps/coverage-ui/tracks.json) | Fifteen capability milestones provide useful indexing, not a release checklist. Broad GP entries and narrower successful components must both remain visible. |

## Gaps to close explicitly

These planning gaps are not new behavior claims. Each implementation batch must
link or seed precise behavior IDs before changing an engine contract.

| Gap | Required resolution | Existing accounting anchors |
| --- | --- | --- |
| G1 Content denominator | Enumerate required content and branch families; bind each to an implementation, scenario and evidence or a pending gap | `GP.ai`, `GP.combat`, `GP.cast`, `GP.progression` |
| G2 Provider dependency closure | Inventory supplied, original-forwarded, native-policy and native-recovered services; identify reads, writes, allocations, failure paths and remaining original callers | `AI.native-command-session`, `NP.native-owner-skirmish`, `NP.native-wizard-encounter` |
| G3 Time and randomness | Establish authoritative admission, pause, alternate modes, work budgets, update order and RNG consumption; separate presentation clocks from gameplay | `GP.tick`, `GP.threading`, `MV.pause-clock` |
| G4 General ownership | Replace fixed encounter assumptions with validated factories, map membership, cleanup/release, observer invalidation and resource retirement | `GP.lifetime`, `WORLD.owned`, `RS.actor-pool-storage`, `RS.actor-release-cascade` |
| G5 Original rules versus lab policies | Label and retire or explicitly retain each authored cadence, scoring, allocation, movement and summon policy; preserve original balance | `NP.native-owner-skirmish`, `NP.native-wizard-encounter`, `AI.wizard-controller` |
| G6 Full continuation | Persist every timer, queue, RNG stream, task, animation event, ownership relation and resource binding; define upgrade/refusal rules | `NP.checkpoints`, `NP.command-continuation`, `NP.campaign-persistence` |
| G7 Original campaign semantics | Recover mission scripting/dispatch, triggers, learning, inventory, rewards, defeat/retry and transitions across all required content | `GP.progression`, campaign `CP.*` contracts |
| G8 Integration and authority | One simulation owner, semantic commands, explicit presentation snapshot and event publication; no double tick or dual authoritative state | `WORLD.sandbox`, `AI.native-command-session` |
| G9 End-to-end proof | Original/native differential execution, cold continuation, full campaign journeys, resource conservation and original-call absence | Relevant component IDs plus `GP.tick`, `GP.lifetime`, `GP.progression` |

## Ownership and the scene boundary

```mermaid
flowchart LR
    UI[Native UI and semantic input] --> Session[Session controller]
    Session --> Native[Native single player simulation]
    Session --> Legacy[Legacy or multiplayer session]
    Native --> Snapshot[Owned scene snapshot and committed events]
    Legacy --> Adapter[Legacy observation adapter]
    Adapter --> Snapshot
    Snapshot --> Scene[SceneSession]
    Scene --> Renderer[Native renderer]
```

The shared snapshot path from the legacy adapter is a target integration to prove,
not a claim that all current legacy modes already use SceneSession. Retain the
current working rendering route while establishing it.

Simulation owns gameplay animation events, positions, health, visibility knowledge,
collision, entity generations, command eligibility and RNG. Presentation owns
camera composition, visual-only channels, decoded visual resources and GPU state.
Rendering an unchanged snapshot must not advance gameplay. Keep render occlusion
separate from AI perception and fog knowledge. A click returns a stable candidate
identity and coordinates; simulation revalidates eligibility at command admission.

Snapshots must bind session epoch, tick, entity/resource generations, map revision,
authoritative animation displays, attachments and lighting inputs. Values crossing
the boundary are owned or explicitly leased; original pointers never become native
entity handles. Inventory any recovered drawing-time history, RNG, picking or
visibility mutations and assign an explicit owner and ordering before bypassing
the original producer. A read-only snapshot alone does not reproduce those effects.

Keep `game/` independent of Qt, Wine and build addresses. Keep recovered bodies in
`reconstruction/`; compose them through native interfaces. Extract reusable portions
of `apps/command-session` as concrete consumers need them, preserving standalone
tests. A directory reshuffle or root CMake project is not a prerequisite for the
first vertical slice. Avoid maintaining a new parallel implementation of the
already recovered command, navigation, combat or scene libraries.

## Ordered delivery stages

Every stage delivers a runnable artifact and a bounded pass/fail decision. S0 and
S1 establish the initial contract; S2 and S3 can then progress independently.
Later systems may be investigated earlier, but their integration gates depend on
the stages listed. Existing applicable proof should supply inputs whenever possible.

| Stage | Work and dependencies | Deliverable and exit condition |
| --- | --- | --- |
| S0 Scope and service inventory | Inventory the fixed single-player content domain, provider callbacks, lab policies and applicable evidence. Follow the actual production composition, not only header declarations. | Reviewed content/provider matrix with owner, original entry/build, state, continuation, implementation, scenario, evidence and pending gap for each required service. Every unknown is assigned a closing task. Freeze the release denominator before claiming coverage. |
| S1 Executable comparison and continuation harness | Reuse native encounter, command and original replay tools. Normalize identities without hiding ordering, RNG draws or state differences. | One existing encounter executes with repeatable input, seed and initial state; native uninterrupted and fresh-process resumed outcomes agree. Original comparison states exactly which lower services are real versus supplied and retains the first divergence. No whole-world promotion. |
| S2 Scene boundary pilot | Use S0/S1 and existing SceneSession; bind one installed map/profile to semantic state. Keep simulation ownership unchanged. | Same identified world produces repeatable frames and picking through the native boundary. Camera redraw does not tick gameplay; destruction/reuse, pause and restored epochs retire old visual state. Compare original order, required mutations and final output within the declared scene. This is a scene milestone only. |
| S3 World scheduling and dynamic ownership | Close G3/G4 using recovered scheduler, actor lifecycle and map services. Integrate ordinary movement and native command publication. | Headless map creation, spawn, command, tick, cleanup, release, reuse, save and cold resume. Compare original scheduling/lifetime events and relevant state, including budget exhaustion, pause, target deletion and occupied movement. Remove fixed-actor and authored-cadence assumptions for this slice. |
| S4 First playable native encounter | Compose S2/S3 with recovered ordinary AI, health, melee, movement, assets and input; select one representative installed map/profile. | Launch without original gameplay execution; move, fight, die, pause, save/resume and quit. Produce a dependency/call audit showing no original gameplay callbacks. Use current renderer; this bounded playable milestone does not close the campaign. |
| S5 Creature and world service breadth | Extend S4 through every required creature/action/motion/interaction family, world object, terrain and perception branch from S0. | Required families have original comparisons and integrated scenarios covering interactions, dynamic ownership and continuation. Explicitly cover rare/special movement, ranged/action branches and environmental consequences; no silent generic substitute. |
| S6 Wizard strategy and complete spell families | Build on S4; integrate onto S5 as world families become available. Recover selection/scoring, mana, inventories, factories and effects through retirement. | Every required spell family and wizard task maps from candidate/admission to consequence and cleanup. Mixed encounters cover summoning, resource depletion, interruption, caster/target death and saving during effects. Baseline values and RNG order are checked. |
| S7 Original campaign and Quick Battle | Compose S5/S6 with original scenario initialization, objectives, scripts, rewards, transitions and native campaign persistence. | New-game paths through campaign completion plus defeat/retry and all required Quick Battle configurations. Missions and unique branch families are individually accounted for; one complete playthrough cannot cover every branch. Cold resumes work before/after settlement and map transitions without duplicate rewards. |
| S8 Supported native player acceptance | Join S7 with current rendering/input/audio/menu evidence and backend routing. | Complete single-player journeys, practical responsiveness, bounded storage/memory, normal and failed-session retirement, content coverage and no original gameplay calls. Verify legacy multiplayer selection still routes to its existing backend. Publish the separate simulation, player and Wine-dependency verdicts. |

### Ordinary movement replacement

1. Build and validate the native tile planner over a stable, directed movement
   graph. Compare against an independent shortest-path oracle and verify that
   splitting a search across ticks preserves its route and work.
2. Connect it to the native Move and Stop lifecycle. Supply terrain/profile
   legality through the navigation provider. Bind pending search to the actor
   generation, accepted order and terrain revision. Checkpoint in-progress
   work, and use current occupancy and reservations to admit each step.
3. Use the terrain-derived regional graph to choose corridors for long trips.
   Refine local segments with the tile planner and repair affected connections
   after terrain edits. Widen the tile search when a corridor cannot be refined.
4. Drive one supported ground creature on installed Celtic Plains terrain
   through ordinary input. Cover a slope, narrow passage, new blocker, Stop,
   replacement Move and cold resume while planning or moving. Record
   command-to-first-step latency, arrival and planner work per tick before
   widening creature and map coverage.

The authored headless proof for step 3 is available through
`mnm-native-tile-sandbox --regional move MAP OUTPUT SX SY SZ TX TY TZ TICKS`.
Use the same `--regional` flag before `resume` or `stop` for checkpoints
from this mode. The existing CMake target lives under
`game/navigation/tile-movement`. See the
[regional coverage entry](../research/runtime/ledger/archive-2026-10-to-12.md#native-regional-corridors-and-terrain-repair)
for the tested terrain, repair and replay scope.

Step 4 runs the same native planner through the Qt scene preview on the
installed Celtic Plains crop with the configured Redcap ANI. The
[installed scene instructions](../apps/world-scene/README.md#native-routing-on-celtic-plains)
include the interactive entry point and tested passage.

The live launcher still runs the original World for gameplay. The
[captured World adapter](../apps/live-movement-replay/README.md) runs the
native tile planner on full-size recorded terrain with original occupancy.
It verifies the input boundary for a live integration.

The [accepted Move shadow](../apps/live-movement-replay/README.md#shadow-an-accepted-ordinary-move)
uses the pinned No-CD commits at `0x50fc67` and `0x50fc99`. A private session
runs one native planning slice for each admitted Move and retires its
diagnostic result when the original order, actor, or World changes.

The [original search comparison](../apps/live-movement-replay/README.md#compare-the-original-search-call)
pairs an accepted Move with initialized calls to `0x54b800` through
`0x5131b3`. It replays each entry World through the native tile planner
and the recovered No-CD search. The captured calls distinguish a reached
route from the prefixes returned at budget exhaustion.

The [guarded route delivery](../apps/live-movement-replay/README.md#deliver-a-complete-route-in-the-original-campaign)
uses the recovered search for complete routes on the cached caller. The
original caller retains its budget debit, route copy and markers. The
original search handles declined requests and owns search continuation.

The [continuation observer](../apps/live-movement-replay/README.md#observe-a-cached-search-across-gameplay-ticks)
retains the recovered planner's queue across original budget exhaustion for
one accepted cached Move. It compares each observed slice and withdraws its
pending diagnostic result when the original order or World changes.

The [resumed delivery path](../apps/live-movement-replay/README.md#deliver-a-resumed-route-in-the-original-campaign)
follows a cache that the original search has confirmed. Under a private
five-expansion fixture, the original game consumed a native route
completed on the second World tick. The private stock-budget campaign
also reached the accepted destination. Group activity left two expansions
for the first slice. The native worker spent eight on the next tick and
the original caller published the complete route.

The [automatic candidate](../research/runtime/ledger/archive-2026-10-to-12.md#windowed-automatic-ordinary-move-delivery)
tracks accepted player orders without a configured creature slot. Its compact
World capture and bounded worker have a first matched V4 and crowd comparison
in the full-controls profile. This candidate is selectable with
`MNM_ORDINARY_ROUTE=auto` while default-on qualification continues.

#### Qualification for default ordinary pathfinding

1. Expand the stock-budget proof beyond the accepted Crocodile Move in
   [the coverage ledger](../research/runtime/ledger/archive-2026-10-to-12.md#resumed-ordinary-move-at-the-stock-world-budget).
   Include a reachable case where one actor spends all 53 expansions in
   its first slice. Keep the five-expansion test fixture as a focused
   handoff control.
2. Measure World capture cost, worker compute, reply wait, and
   command-to-first-step and arrival latency in matched original and native
   sessions. Repeat sustained movement workloads across more than one save.
   Use the existing campaign cadence and observer controls. Keep tuning
   until timing includes the cost of failed replies and ordinary fallback.
3. Qualify the native route guard for representative ground actors and
   ordinary group movement, other supported campaign maps and the other
   ordinary Move caller if it is included in the default. Exercise moving
   blockers, Stop, a replacement Move, actor reuse, and reload while a
   result is pending. Check exact stock behavior on unsupported and stale
   requests, a dead or delayed worker, and a refused install.
4. Integrate default actor selection, lifetime tracking and supervised
   worker startup with the normal launcher. Verify coexistence with the
   enabled crowd and attack-movement modes and optional completed Move
   holds. The
   production path needs bounded work without bulk diagnostic capture,
   a documented opt-out, and clean automatic fallback on unsupported
   builds and sessions. Repeat the matched campaign checks on that exact
   default-launch candidate before switching the setting.

The first scheduling task is the actual tick/admission contract, not a chosen
fixed frequency. The first ownership task is a real spawn-to-release journey,
not just allocation of generation handles. Native rollback protects internal
state; publish audio/UI/filesystem effects only after successful commit and check
that replay or restore does not duplicate them.

## Acceptance and evidence discipline

For each stage, keep understanding, implementation, isolated original comparison,
headless integration, presented integration and live replacement separate. A test
with supplied callbacks proves its caller's contract only. Final integration must
close the real transitive providers for its supported content.

Use an acceptance matrix with rows for content/behavior families and columns for
initialization, ordinary execution, interruption/failure, save/resume, teardown,
original comparison and native integration. Each cell names evidence or an explicit
pending obligation. Keep this as authored contract data once a real tooling/UI
consumer is added; generated observations and reports belong in SQLite. Do not
manufacture a completion percentage from line counts or broad GP entries.

Require these cross-cutting scenarios as they become meaningful: command on a
stale target; death during an action; summon into occupied terrain; actor/effect
reuse; pause with pending events; exhausted planning budget; save during movement,
combat and casting; missing/mismatched resource at restore; mission outcome with
queued work; repeated map transitions; normal Quit and failed startup/teardown.
Retain corruption/refusal tests and native policy boundaries separately from
original valid-state equivalence.

Choose numeric performance, response and resource bounds against named supported
hosts and content during S0/S1, before acceptance runs. Distinguish simulation
tick progress from render FPS; benchmark realistic populations and long-lived
queues. Do not infer performance from a copied-state lab or render smoothness.
Full-state per-tick copies and replay-based restoration need measurement before
admitting the full content domain.

For every implementation batch, update exact behavior/source/scenario links and
the coverage ledger. Inspect evidence applicability before new original runs;
prefer retained-data comparisons for analyzer changes. Preserve every failed run
and original source phase. Run the audit and change gate for the owned changes;
do not reset historical hashes or rerun unrelated matrices to make them fresh.
No new original-game execution budget is granted by this plan.

## First bounded work packages

1. **Provider audit:** trace `CreatureRuleSession` through command-session native
   providers, encounter profile construction and wizard/owner consequences.
   Produce S0's matrix, naming every original callback and supplied policy.
2. **Content audit:** enumerate installed single-player content and scenario
   dispatch; classify unsupported branches. Use retained inventories first.
   Required unknowns block full completion, without blocking the first slice.
3. **Continuation audit:** inspect CMD1 and world/campaign codecs against the
   provider matrix. Identify state outside snapshots and nontransactional effects.
4. **Harness baseline:** select existing original/native encounter evidence,
   review applicability, and establish S1's state/event comparison and cold resume.
5. **Pilot selection:** choose S2/S3 cases from that inventory with explicit
   scope, inputs, failure cases, resource budget and exit conditions. Re-estimate
   later work from these measured batches; the earlier conversational effort
   multipliers are not a schedule or a completion baseline.

Complete each package with an inspectable result before enlarging its scope.
Reuse the renderer and current services throughout; a parallel engine rewrite
would discard useful recovered contracts without resolving the missing behavior.

## Supporting combat observation (2026-11-25)

The bounded [combat request/reset diagnostic](../runtime/combat-observe/decisions-README.md)
now records the original failure-to-idle path and replays its result dispatch
with supplied lower services. This supports S1's behavior accounting; it closes
no native ownership, complete provider, live replacement or campaign stage.
Search rejection reasons and evidence for an intent-preserving retry remain
open. Combat endpoint policy stays separate from cohort travel scheduling.

The lower-search extension now captures initialization/resumption and frozen world
inputs. Its first four captured search results match native replay, including
the queue-empty failure. This further supports S1 accounting; inaccessible attack
approaches, stable blocked intent and reachability-aware position selection remain
separate policy work. It promotes no native ownership or full simulation stage.

The [native combat-approach controller](../game/combat-approach/README.md) now
composes the stationary same-layer position allocator with persistent enemy/order
intent. Completed blocked/capacity-waiting results remain stable for identical
semantic inputs; changed bindings trigger fresh checks. Pending route work is
separate from completed blockage, and positive complete route certificates admit
fighting positions. Shared route-work limits bound one explicit update.
CAPP.offline-20261125 records normal and sanitized authored-provider tests only.
This advances the native policy foundation; authoritative live identities/orders,
environment revisions, cross-layer providers and an intent-preserving adapter
remain outstanding. It closes no live campaign or complete-simulation stage.

The [frozen-map combat approach provider](../apps/combat-approach-replay/README.md)
now composes actual recovered support, clearance, full occupancy, movement and
melee reach with a bounded resumable native feasibility search. Explicit
cross-layer mode admits other starting heights while new fighting endpoints stay
at target Z; usable current-height contact can be held. A retained layer1-to-layer6
case admits five standing/melee candidates but exhausts its conservative graph
without a path. Budget-limited work stays pending. Authored stair fixtures admit
small and large actors. This is headless provider/controller validation only,
separate from original weighted-search equivalence, dynamic travel or live fixes.
Live identity/order/environment ownership and the engine-thread adapter remain open.

The [read-only combat shadow bridge](../research/runtime/combat-live-shadow.md)
now observes accepted low-level orders separately from producer attempts and
combines RTS reset counters with activation checkpoints and conservative lifecycle
fences. It installs after DLL initialization, invalidates stale attack certificates
on cancellation/context changes, and evaluates bounded frozen-map inputs without
issuing orders. Explicit retained attack intent may survive original idle fallback;
move-to-current-cell S cancels it. Synthetic lifecycle, ABI, installer, wire and
native replay validation are distinct from events actually witnessed in a private
original session. Universal lifetime coverage and an opt-in movement adapter
remain open, as do multi-actor scheduling and moving-target pursuit. This work
does not modify crowd travel or establish a gameplay improvement.
