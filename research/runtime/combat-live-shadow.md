# Read-only combat intent and shadow observation

This native observation bridge extends the frozen-map approach provider without
submitting movement orders. It is opt-in and build-specific to No-CD
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
It adds no original-function semantic coverage mapping; the unavailable historical
inventory remains a separate limitation.

The existing RTS reset counters are exposed through a fixed 1088-byte read-only
query. The query preserves LastError and does not adopt a thread, initialize
counters, capture a selection or call game helpers. The observer combines these
counters with activation checkpoint `5063a1`, after the original active store,
to distinguish observed reuse without reset. Its epoch also changes on RTS
session, pool or backwards-tick changes. The initial pre-World load and orders precede hook publication and receive no
observed accepted-intent credit. These are owned observation identities,
not a universal recovered original handle contract.

Target commits are observed at the successful normal `50aef2` and duplicate
`50ada6` branches. Move commits use `50fc67` and `50fc99`; coordinate attack uses
`50cb85`. Producer entry `537bd0` records an attempt only. It fences old intent
until a matching accepted commit; unknown requests conservatively fence every
actor. An unmatched autonomous/older attack cannot acknowledge a pending move.
S is the existing RTS move-to-current-cell policy, not a recovered Stop opcode.
The `50cdc0` death/cleanup entry conservatively cancels the source and attackers
of it even if the original later refuses the request; it does not prove freeing.

All eight stubs preserve GPRs, flags, x87, SSE and MXCSR around the callback and
replay their displaced instructions. The normal target probe retains the
original CALL return address and callee stack cleanup. Installation waits for the first verified World callback after DLL initialization,
then guards every site again before patching and shares five protected pages and restores original bytes on
instruction-cache failure. Published stubs remain loaded if protection restoration
fails. Exceptions/unwind and concurrent installation are unqualified.

`MNMLIV01` records fixed 128-DWORD events/frames with checksums and a completion
footer. `MNMCLW01` carries at most sixteen frozen MNMWLD01 inputs, each at most
32 MiB and 64 MiB total, joined by event sequence, source generation, accepted
order, target generation and epoch. Reserved fields, checksums, bounds, thread,
serials, projections and both footers are checked by `tools/combat_live.py`.
Partial files guide private input timing only and never qualify final evidence.

Only living player-owned ordinary ground type17 actors and separately qualified
stationary hostile targets are admitted. Owner/profile/type changes, death,
activation/reset/session changes, newer move/coordinate orders, unsupported
pending requests and observation gaps fence stale intent. Accepted attack intent
may explicitly admit original idle behavior1 after an approach failure; the
provider's default still requires attack behavior3. Moving/form states retain no
current route certificate. Source and target projections are rechecked after
world copying; atomicity of every map writer is not claimed.

The native `combat-live-shadow-replay` keeps the existing approach controller,
charges at most4096 expansions per snapshot and emits destinations only for full
route certificates. Every frozen byte plus source/target/context bindings enters
the environment revision. Reusing a revision for different bytes/bindings is an
error in the native consumer itself. Any intervening unsampled World frame or
observed order/lifecycle event clears its current-world certificate. This trades
reuse for conservative validity while the observer remains bounded.

Enable through staged native combat tracing with `MNM_COMBAT_LIVE_ACTIVE=1`
and `MNM_COMBAT_LIVE_SLOT=0..255`. The launcher assigns fresh output paths and
requires RTS controls with crowd navigation, yield and navigation profiling off.
The producer hook also guards against an already installed incompatible detour.
The native consumer has no game process access, input or command API.

Synthetic controls distinguish reset, activation without reset, death/cleanup,
load/session, pending submission and accepted orders. Original live qualification
is limited to events actually witnessed in its retained trace. Multi-actor combat
scheduling, moving targets, original weighted-search equivalence and gameplay
replacement remain separate work.


## Qualification recorded 2026-11-25

CLIVE.controls-20261125 records 283 identity checks, 273 production
installer/adapter checks, all eight i386 ABI probes, 122 RTS adapter/getter checks,
43 frozen-provider fixtures and strict wire/native replay controls, with normal
and ASan/UBSan native execution. CLIVE.host-controls-20261125 checks the existing
default capture/Qt staging path with the new module disabled.

CLIVE.live-20261125 retains a successful private 512-update original trace and
751 completed live records. Five large attackers target one hostile creature.
For selected slot5, accepted attack order4 is witnessed by frame/event210;
ordinary S reaches move commit224/order9 and an ineligible move frame; a later
ordinary attack reaches new order18 and frozen input273. Fifteen joined worlds
were evaluated while the original private session remained open. Fresh normal
and sanitized retained replay outputs agree: every frozen conservative graph
exhausts after75 expansions with `blocked` and no destination. This proves no
successful original/live route or temporary/global blockage diagnosis. The
synthetic stair fixtures separately exercise positive complete certificates.

The original trace does not newly qualify death/cleanup, activation without reset,
or cancellation of an active attack across a load. Those lifecycle fences have
synthetic coverage. The initial load precedes hook publication. The two early
failed attempts are retained: DLL loader refusal exposed the original-byte guard
load order, and an input-readiness timeout ended preparation before admission.
Neither supplies successful gameplay evidence. The missing palette-cache source
declaration in the old default-capture test was reconciled and its check rerun.
See the SQLite-backed [analysis](combat-live-analysis-20261125.json),
[controls](combat-live-controls02-20261125.json),
[default controls](combat-live-host-controls03-20261125.json),
[private capture](combat-live-session03-20261125.json) and
[input exercise](combat-live-exercise03-20261125.json).


The acquisition used the retained pre-metadata-fix input driver
([source](combat-live-exercise03-source-20261125.bin)). Its inherited top-level
`shadow_allocation_executed:false` field was not updated by the optional shadow
branch. The nested `shadow` result and retained native stdout establish the actual
fifteen evaluations; CLIVE.live analysis checks those outputs directly. The driver
now sets the top-level flag/scope after successful native evaluation. This output
metadata correction changes no input timing, hook, decoder or native algorithm;
the acquisition's original source fingerprint remains historical, not rewritten.
Fresh current controls account for the repaired driver; no fresh original run or
universal live milestone is claimed for this metadata correction.

## Combined candidate verification, 2026-11-26

The combined build passed the native and sanitized fixtures, all eight i386
probes, the guarded installer, the RTS identity getter and Qt staging. The
private original session completed 512 updates. Five large attackers targeted a
single enemy. Slot 5 witnessed attack order 4 at event 207, S move order 9 at
event 221 and reattack order 18 at event 270. The move invalidated shadow
admission before the new attack. The native consumer evaluated 16 frozen worlds
while the private session remained open. Every evaluation returned blocked, and
replaying the retained input under sanitizers produced the same results.

The run establishes cancellation and read-only replay for this encounter.
Death, slot reuse and cancellation across load have synthetic coverage. The
frozen graph result leaves route availability in a changing World unresolved.
See the [combined analysis](combat-live-combined-analysis-20261126.json) and
[combined controls](combat-live-combined-controls-20261126.json).

## Reachable approach and peer occupancy, 2026-11-26

A private original run used ordinary input to send five large attackers at one
hostile creature with crowd travel and yielding disabled. The tracked attacker,
slot 11 on the target's layer, kept accepted attack order 6. Two frozen Worlds
certified a four-node route from `(79, 26, 6)` to `(77, 24, 6)`. The endpoint
passed the full standing-footprint and melee-reach checks. The original unit
reached that tile under its own control. The remaining 14 sampled Worlds
reported holding there. The target pose stayed fixed across these samples.
Normal and sanitized shadow replays agreed. Unsampled frames still clear the
current-World certificate. The run reused the previously verified Qt host
binary. The retained source fingerprints predate the optional resident World
reply wake code and this batch's CTest registration.
[Result](combat-reachable-live-result-20261126.json) ·
[Route and standing checks](combat-reachable-analysis01-20261126.json)

In a counterfactual replay of the first frozen World, adding an occupant to
`(78, 26, 6)` forced a six-node detour around the changed cell. The full path
was certified again under the new environment revision, and the fighting tile
stayed `(77, 24, 6)`. Removing the occupant restored the four-node route.
Source pose, target pose and attack order were fixed throughout. The two
private peer-move runs captured accepted move orders for slot 9 and retained
slot 11's attack identity. One move arrived after the last admitted World and
the other arrived before the first, leaving live crossing revalidation open.
[Counterfactual](combat-reachable-crossing-fixture-20261126.json) ·
[Accepted move timing](combat-reachable-live-result-20261126.json)

Both cohort captures observed five attackers in the original encounter. The
stationary, same-layer geometry replay admitted at most one assignment at a time
across eleven paired samples. The five-attacker regression exercises the
production controller and one frozen provider per attacker on a synthetic map.
Four attackers get full routes to distinct 2×2×2 standing volumes, and the fifth
waits for space. An identical request keeps the assignments and spends zero
additional route work. Normal and ASan/UBSan CTest runs pass. The fixture uses
fixed peer occupancy. Live simultaneous assignment, active crossing and a
reduction in visible combat churn remain unverified.
[Geometry run 04](combat-reachable-cohort-observed04-20261126.json) ·
[Geometry run 06](combat-reachable-cohort-observed06-20261126.json) ·
[Regression results](combat-reachable-cohort-controls-20261126.json)
