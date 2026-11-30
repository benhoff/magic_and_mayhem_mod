# Normal-session terrain lighting

The existing finite file-capture experiment is independent of this
normal launch path. `MNM_TERRAIN_LIGHTING=observe` or `native` adds a checked
lighting DLL and one persistent native worker to the normal menu preparation
and game runner. The normal player entry points now select `native` when no
lighting mode is supplied; `MNM_TERRAIN_LIGHTING=original` opts out. Shared
diagnostic preparation retains its `original` default. The original world scheduler,
clock, loader and renderer keep their existing owners. Native graphics selection
and lighting selection are separate. Default selection is intentional launch
policy and does not establish long-duration/arbitrary-map acceptance.

The fixed little-endian `MNMLS001` file has a128-byte header and three8MiB lanes
for source, reply and optional observed result. There are no shared pointers or
C++ object layouts. A fresh64-bit nonce, monotonic sequence, input checksum,
explicit lengths and complete cycle state identify each transaction. One engine
thread owns requests; the host owns replies. Acquire/release phases transfer
ownership. Refusal, timeout, sequence exhaustion or invalid reply closes the
channel permanently for that session. A late reply cannot revive it. The
original updater handles fallback. Unavailable or unsupported source snapshots
remain original and do not consume an admitted sequence.

Normal mode keeps fixed storage and no per-update trace. Optional diagnostics
retain at most32 complete source/reply/result records and64MiB, while the worker
continues past that recording budget. `first32` begins immediately; `reload32`
starts at caller00472201 only after the host selects the named original saved
row and arms capture. Original-active observation precedes current-source native
replacement comparisons. No selection flag or successful worker startup counts
as a replacement or original-equivalence result.

The normal supervisor verifies staged binary and compiler-source identities,
starts the worker before Wine, and stops/reaps it after the admitted original
process wait returns. Lighting requires that DirectPlay-profile process-wait
boundary so early Wine desktop return cannot end the worker while the game is
still active. The child authorizer passes only the checked channel, including
inside the existing private graphics boundary. Outcomes and failures are stored
in SQLite; a selected backend with zero admitted updates makes no live claim.
All binary staging checks the original executable hash and expected updater
entry bytes. Source installations and original artifacts remain read-only.

Recorded-input controls, installed live equivalence, launcher integration and
production rollout remain distinct evidence dimensions. Current execution and
remaining limitations belong in the central register and coverage ledger.

A diagnostic mailbox is available only after CLOSED. It requests one original
fallback input/result witness, without reviving the worker or applying a reply.
This permits independent original-code comparison after deliberate worker loss.
The host records worker PID/start-tick identity in the session SQLite lifecycle;
this is operational bookkeeping rather than a shared pointer contract.

## Combined strict native Qt acquisition — 2026-10-26

The bounded combined driver `tools/test-terrain-light-qt-session.py` uses the
existing strict private-display owner and public Qt campaign actions. It runs
original-active lighting before native replacement, retains32pointer-free
source/reply/result records, and independently compares them with unchanged
PE32 code and an ASan/UBSan reconstruction. Normal completion additionally
requires native-only outcome checks, original exit0 and worker reaping.
The Save/Load journey attempts same-session named Save/Load followed by two
original resolution changes and Main Load to reconstruct the World renderer;
this does not establish a different campaign-map transition.

The first actual Save attempt failed after62original-active lighting updates
with zero lighting refusals/mismatches. Submitting native Save caused strict
glyph refusal reason15 and original exit124 before a nonempty save was written.
Reason15 in `glyph_live_enter`, original entry581ec0, groups global canvas/clip/
coverage admission and glyph-frame extent checks; the exact failing subcondition
is unresolved. The negative acquisition retains the32-byte refusal, original
process/Qt outcomes and staged source/binary identities in SQLite. It is not a
lighting equivalence failure or a successful Save/Load/reconstruction milestone.

A separate original-active campaign without Save completed275updates, both
Mini/Cancel and Quit No/resume/Yes, original exit0 and worker reaping. All32
retained source/results matched unchanged PE32 and sanitized reconstruction;
max observed wait22ms and max compute14389us. Longer native replacement and
peer-loss results are recorded separately below. The default remains original.

[The longer native attempt](terrain-light-qt-results-20261026/native-timeout-analysis01.json)
applied1,877updates without a byte mismatch. Request1,878exceeded the100ms
guest budget:106ms observed wait,175466us late worker wall-clock measurement.
One121.827-second physical stress phase with599actions completed; the second
phase and normal Quit were interrupted by the harness after the unexpected
timeout. All32retained native results matched unchanged PE32 and sanitized
replay. A late processed reply did not revive application: processed1,878,
applied1,877,disabled1. These timing fields do not distinguish computation
from host scheduling delay. No performance or longer-session acceptance passes.

[The deliberate worker-loss control](terrain-light-qt-results-20261026/worker-loss01.json)
passes128native updates and32independent comparisons before the checked worker
is killed. It then runs117original fallback updates and exits the original game
normally, reaping the worker. The selected backend and strict launcher report
exit1as expected. This is recovery acceptance and a bounded native prefix;
it does not turn the spontaneous timeout into a successful native session.

[The live Qt executable](terrain-light-qt-results-20261026/live-qt-provenance01.json)
and386linked compiler sources are retained and checked against the successful
observation. The renderer was llvmpipe with four Mesa threads. Original media
checks bracket each original-consuming acquisition/replay. Raw channels,32source
cohorts, failures, staged binaries, saved prefix registries and exact driver
versions are retained in SQLite. The supported executable was restored only in
the isolated fixture after the shared working installation failed source-hash
admission. Installation manifest/prefix and private tmpfs/XKB setup failures are
preserved separately. No engine behavior or lighting default was changed.

At this historical checkpoint, rollout was blocked on the strict Save glyph
refusal and spontaneous lighting deadline overrun. Their fixed-code acquisition
and remaining acceptance boundaries are recorded in the fix batch below. The
old timing fields do not establish the sole cause of the deadline overrun.

TLQT26.abnormal-worker-lifetime additionally records an owned lighting worker
left alive after the failed strict Save acquisition: original exit124, host parent1,
started-only lifecycle and no worker outcome. Closeout verified exact PID/start
ticks/executable and terminated only that orphan. Abrupt Qt/launcher cleanup
remains unaccepted despite normal-Quit and deliberate worker-loss success.

## Fix batch — 2026-10-26

The persistent worker now calls the one-shot replay's checked byte decoder
directly. The two reusable memfds and per-update file streams are removed.
A single derived-kernel cache is keyed by width, height, layers, ambient, ramp
and inherited single-cell value. A key change replaces the cached model. Every
request still restores all five mutable buffers and both cycle states before
stepping; no original process pointers or mutable producer state are cached.
The100ms guest deadline, sequence/nonce/checksum checks and permanent CLOSED
fallback latch are unchanged. Eliminating repeated kernel construction reduces
worker cost; historical timing alone cannot separate computation from host
scheduling and does not prove that this was the sole cause of the old overrun.

The supervisor installs scoped SIGTERM/SIGINT handlers so cancellation unwinds
through stop/reap and SQLite outcome recording. Cleanup ignores repeat signals
until it has reaped the child and restores prior handlers afterward. The native
worker additionally sets Linux PR_SET_PDEATHSIG(SIGKILL) and checks its expected
parent immediately afterward, covering both parent death before setup and
SIGKILL after setup. Abrupt supervisor SIGKILL can prevent its final SQLite
outcome; absence of that row is not a successful session. The worker cannot
survive that parent. Both cancellation paths have actual-process regression
controls, including adoption/reaping by a controlled subreaper.


The repaired combined acquisition passes original-active Save/Load264updates and
native Save/Load240updates. Both include two original resolution changes, Main
Load with a new World renderer, normal original exit0, strict native-only
outcomes,32unchanged-original/sanitized lighting comparisons and worker reaping.
The sustained native run completes both120-second physical phases, MiniCancel
and QuitNo/resume/Yes:2,434applied updates, zero fallback/refusal/mismatch,
max17mswait and5252usworker compute. The expected worker-loss run applies
128native updates, then continues
190original fallback updates with the latch
closed and normal original exit0; the selected backend correctly reports1.
All32retained native-prefix comparisons pass. The running Qt ELF and387compiler
sources are retained and checked against the successful observation.

Twelve actual worker controls include supervisorSIGTERM cleanup with a failed
SQLite outcome and supervisorSIGKILL with kernel worker termination/reaping.
The reproduced pre-fix Save failure also leaves no surviving worker under the
new parent-death guard. Its killed supervisor has no final outcome; that negative
acquisition remains a failure. Strict unsupported-glyph exit124controls still
pass. All new raw evidence, failures and reports use SQLite. These results close
the three observed blockers within their bounded controls; different maps,
arbitrary saves, hour-long execution, hardware/FPS and default rollout remain
separate acceptance. The normal lighting default remains original.


## Player default policy — 2026-10-26

The public player launchers now select native lighting when no mode is supplied.
Explicit original/observe/native modes retain precedence, and capture remains
none unless requested. Lighting options are validated before prefix preparation
and reach both preparation and the owned runner. Shared diagnostic preparation
still defaults to original. The 100 ms deadline, original fallback latch and
nonzero selected-session failure reporting remain unchanged.

`TL.player-lighting-default` records this intentional launch policy separately
from recovered lighting behavior. `TLDF26.player-controls` passes eighteen
current-source launcher controls, including actual Bash routing and original
worker bypass, with Wine/prefix/owner operations mocked. No new live-game
acceptance or engine status promotion follows from changing the default.
Combined-master map/save journeys, hour-long stability and hardware performance
remain pending; earlier execution evidence keeps its original hashes.

## Stateful delta session

Standard little-endian Linux ARM64 launches select the V2 wire when native
lighting runs with capture disabled. `MNM_TERRAIN_LIGHT_DELTA=0` selects the
dense wire. Other hosts can opt in with `MNM_TERRAIN_LIGHT_DELTA=1`.
Original-active observation and diagnostic capture use the dense protocol.

The PE32 adapter seeds the worker with a full five-buffer snapshot. Later
calls still capture the same live actor and object records, controls and cycle
state. They send field changes in 256-byte blocks against the last committed
result. Width, height, layers, lighting configuration, replacement buffer
addresses and the known post-load updater call can trigger a new generation.
Skipped captures also force a fresh seed on the next admitted step. PE32
compares all five live buffers, including changes made by original code
outside the replacement updater.

The worker builds the same logical input, runs the existing lighting model
and returns field changes relative to that call's input. Dense form is used
whenever the bitmap and changed blocks would reach the dense byte count.
The reply binds the request sequence, nonce, checksum and generation. Only
a fully valid reply is applied to the game's buffers and cycle state.
A stale baseline requests one dense retry under the same sequence and
deadline. Timeout, invalid reply or worker loss retains the original fallback.
PE32 keeps the complete current buffers for the original updater and other
readers.

The session outcome records submitted request and accepted reply bytes,
their dense equivalents, and seed and resync counts. The counters cover the
lighting step only. The separately published World and minimap field still
comes from PE32. See the [V2 codec](../../protocols/include/mnm/terrain_light_delta_v2.h).

### ARM64 default candidate

The candidate passed the stock campaign Save and Load journey with 181 V2
updates, two generation seeds, zero fallback and 398 verified World returns.
A worker kill in Quick Battle triggered 73 original lighting calls after
16 native calls. The original game reached normal Quit and the launcher
reported the selected worker failure. These journeys used the pre-optimization
worker. [Reload](terrain-light-default-final-reload-20261130.json) · [Worker loss](terrain-light-default-final-loss-20261130.json).

The first 139 matched Celtic Forest tick intervals had medians of 51.9 ms
with dense lighting and 85.8 ms with V2. Reversing the run order gave 60.6 ms
and 79.2 ms. Host polling observes completed original game-thread lighting
calls and includes scheduling and the rest of each game tick.
[First pair](terrain-light-default-paired-20261130.json) · [Reverse pair](terrain-light-default-paired-reverse-20261130.json).

The updated worker validates the V2 wire envelope before expansion. It reuses
the private expansion buffer and decodes it without recomputing its checksum.
The 80-reply synthetic comparison at the Forest field size matched byte for
byte and reduced median worker compute from 5.13 ms to 1.47 ms. The updated
PE32 adapter was byte-identical to the prior adapter. The optimized V2 live
arm recorded 153 accepted calls without fallback and a 92.4 ms median tick
interval. The storage guard stopped its dense control before gameplay.
That run left the rollout pending. [Worker controls](terrain-light-default-optimized-controls-20261130.json) · [Optimized live result](terrain-light-default-optimized-rollout-hold-20261130.json).

On the combined source with the optimized worker, the stock campaign applied
176 V2 updates and rendered 373 verified Worlds. The same 80×80×24 lighting
geometry seeded a new generation at the post-load call site. The session
finished normally with zero fallback. Killing the live Quick Battle worker
after 16 V2 updates left the original updater running for 181 calls, with
186 verified Worlds and normal original Quit. The launcher reported failure
for the selected worker. [Combined campaign](terrain-light-default-combined-reload-20261130.json) · [Combined worker loss](terrain-light-default-combined-loss-20261130.json).

After the host restart, the reverse-order Forest pair passed the pacing target.
V2 recorded a median of 50.7 ms and a 95th percentile of 66.8 ms, versus
55.6 ms and 67.4 ms for dense. In the prior run order, CPU pressure was higher
during V2 and the tail missed the bound. On the exact combined source, both
arms ran under heavier host load. Over 139 matched intervals, V2 recorded
89.4 ms median and 129.0 ms at the 95th percentile, versus 91.8 ms and
177.5 ms for dense. In that V2 window, 153 accepted updates sent 14.64 MB
round trip versus 209.29 MB in dense equivalents, a 93.0% reduction on the
lighting channel. This pacing observation is scoped to the retained save and
the measured ARM64 host conditions. [Quiet-host reverse pair](terrain-light-default-paired-idle-reverse-20261130.json) · [Combined pair](terrain-light-default-paired-combined-20261130.json).

## Published-field shadow comparison

`MNM_TERRAIN_LIGHT_DELTA=1 MNM_LIGHT_PUBLICATION_SHADOW=1 ./run-native.sh`
enables an opt-in comparison with the shared World and minimap publication.
It requires V2 native lighting and the shared cached-map/minimap route. The
native worker writes its completed first light field into the unused V2
result lane with the lighting generation, sequence, original tick and
geometry. PE32 records the accepted sequence after applying the reply.

Each admitted shared-publication acquisition checks the accepted sequence,
original tick and geometry, then compares the worker's field byte for byte
against the original field at map offset `0x7cc`. The bounded journal
records the terrain generation, both tick and sequence identities, the
publication serial, the consumer and the outcome. The cached World planner
and minimap each record their own acquisition. A distinct outcome tracks an unavailable
worker sample, another tick, another geometry, a match or differing bytes.
The journal holds 4,096 observations and counts later observations as
dropped. The lighting outcome SQLite database includes its results.

The existing publication supplies rendering data throughout the probe.
Lighting and terrain generations are recorded as separate identities. A
worker snapshot can only supply consumers after the lifetime and mapping
between those identities are established.

The stock campaign matched 938 of 941 acquisitions across both consumers.
All three disagreements occurred at tick 100 across the two same-size
map generations, with matching accepted sequences, ticks and geometry.
The Quick Battle cell reset matched all 160 acquisitions. Killing the
worker in a separate campaign run produced 743 unavailable observations
as the native consumers continued to use PE32's publication. The original
updater handled 177 fallback calls and the game reached normal Quit.
[Save/Load](terrain-light-publication-shadow-both-reload-20261130.json) · [Cell reset](terrain-light-publication-shadow-both-reset-20261130.json) · [Worker loss](terrain-light-publication-shadow-both-loss-20261130.json).

The stock campaign's first Hermes dialogue has `Illuminate = True` at
elapsed tick 100. Turning off only that event's illumination in a disposable
script cleared the three original differences when the same identities were
rechecked. All 138 differences in that control came from repeated acquisitions
at tick 101, when the following Hermes event can start. Turning off that
event's illumination as well matched all 709 acquisitions, including both
consumers at tick 101 in both generations. The controls identify scripted
dialogue illumination as a compatibility boundary for native publication.
Those controls left the original write unresolved.
[First flag control](terrain-light-publication-shadow-dialogue-control-20261130.json) · [Both flags control](terrain-light-publication-shadow-dialogue-both-control-20261130.json).

The combined Wraith terrain-adapter tree reproduced all three stock tick-100
differences and matched the other 864 acquisitions. Its cell-reset
run matched 230 of 230 checks. Its worker-loss run
recorded 908 unavailable acquisitions, 175 original
fallback updates and normal Quit. The controlled Hermes script changes above
are recorded on their original source phase.
[Combined reload](terrain-light-publication-shadow-combined-reload-20261130.json) · [Combined reset](terrain-light-publication-shadow-combined-reset-20261130.json) · [Combined loss](terrain-light-publication-shadow-combined-loss-20261130.json).

### Scripted illumination after the worker update

On the pinned No-CD build, the parser looks up `Illuminate` at
`0x55e2c3`, compares the value to `True` and writes the event flag at
event `+0x360` at `0x55e315`. Four branches use that flag to call the
original maximum stamp at `0x4f2140` with map column, row, layer and source
index 33. Index 33 selects the established size-17 kernel. Immediately after
the stamp, these branches copy the entire working field at map `+0x7d8`
into the published field at `+0x7cc`.

| Stamp call | Position source | Stores to the published field |
|---|---|---|
| `0x5670b1` | Selected record `+8/+0xc/+0x10` after the player visibility check | `0x5670cd`, `0x5670d4` |
| `0x567533` | Resolved event position | `0x56754f`, shared tail `0x56762e` |
| `0x56760b` | Matching named record `+8/+0xc/+0x10` | `0x567627`, `0x56762e` |
| `0x567c7f` | Matching named record `+8/+0xc/+0x10` | `0x567c9b`, `0x567ca2` |

The shadow option uses the `LPS2` diagnostic lane. The PE32 adapter checks
the original call bytes and forwards each call with its original arguments.
The observation sends the coordinates and accepted worker sequence, map
generation and tick. The worker starts from its own committed buffers,
applies the existing native size-17 maximum stamp and publishes its working
field into a separate diagnostic snapshot. Further stamps against the same
accepted update apply in original order. The next accepted update clears
that candidate. The first committed
field remains available for the raw comparison, so the journal can show
when a dialogue snapshot resolves a raw difference at either consumer.
The original stamping and publication still supply both consumers' render
bytes.

The diagnostic uses one bounded worker request per admitted scripted stamp.
Standard launches retain the ordinary V2 exchange. A production handoff
still needs snapshot lifetime and invalidation tied to asynchronous World and
minimap consumption. Other original field writers remain open.
[Selected original instructions](terrain-light-dialogue-writer-20261130.json).

The combined stock campaign explicitly waited for the opening illumination
after Save and again after Load. The resolved-position call at `0x567533`
ran at ticks 100 and 101 in both same-size lighting generations, with map
coordinates `(13, 63, 7)`. All 935 acquisitions matched the appropriate
native field. Replaying the tick-100 stamp resolved the three raw differences
seen by minimap before Load and by World and minimap after Load. At tick 101,
both the raw field and the scripted snapshot already matched across 254
acquisitions. The game completed normal Quit.
[Verified stock Save/Load](terrain-light-dialogue-shadow-reload-verified-20261130.json).

The earlier RAM-backed journey quit before tick 100. A first attempt to hold
the journey for the original stamp witnessed the first generation but
mistook a physical Mini retry for the post-Load checkpoint. The final harness
waits on the active lighting generation and verifies a new generation before
crediting the post-Load acquisition.
[Early Save/Load](terrain-light-dialogue-shadow-reload-ram-20261130.json) ·
[Mini retry witness](terrain-light-dialogue-shadow-reload-combined-20261130.json).

The Quick Battle cell reset matched all 196 acquisitions and
both consumers matched after the edit. This reset fixture had no active
scripted illumination. When the worker was killed in the separate campaign
case, both consumers recorded 771 unavailable acquisitions, the
original updater completed 195 fallback calls, and the game quit
normally.
[Verified cell reset](terrain-light-dialogue-shadow-reset-verified-20261130.json) ·
[Verified worker loss](terrain-light-dialogue-shadow-loss-verified-20261130.json).

The selected instruction bytes are pinned to the verified No-CD executable.
The original function-range associations remain open pending access to
the historical No-CD inventory.

The combined candidate with native loading progress and clipped World
effects matched all 829 stock Save/Load acquisitions. The
scripted snapshot resolved 3 raw differences and matched the
already matching raw field at 168 acquisitions. The
separate terrain cell reset matched all 353 acquisitions.
Worker loss produced 689 unavailable acquisitions and 178
PE32 fallback calls through normal Quit.
[Stock Save/Load](terrain-light-dialogue-shadow-reload-current-20261130.json) ·
[Cell reset](terrain-light-dialogue-shadow-reset-current-20261130.json) ·
[Worker loss](terrain-light-dialogue-shadow-loss-current-20261130.json).

## Lighting and view preparation on Apple M1 OpenGL (2026-11-30)

Two current-policy replays surround an existing worker snapshot shadow replay
on the same Celtic Forest save, before its deployment at tick 500. All three
verified Apple M1 OpenGL and used the same instrumented host and PE32 binaries
with the standard scheduler. The comparison joins ticks 300–480 to V2
sequence, terrain plan turn and World generation. Each matched tick applied
one native lighting reply and consumed direct terrain. The harness closed
the private session after its measurement window.

Timing cells give milliseconds for 362 baseline observations. The lighting
total includes its caller rows. The service row is inside the lighting reply
wait. The minimap reacquires the same field after the World queue.

| Span | Mean | Median | p95 |
| --- | ---: | ---: | ---: |
| PE32 lighting input capture | 0.086 | 0.091 | 0.115 |
| PE32 V2 encode and publish | 0.196 | 0.196 | 0.208 |
| PE32 lighting reply wait | 1.007 | 1.007 | 1.010 |
| PE32 validate and apply lighting reply | 0.011 | 0.011 | 0.012 |
| Lighting call total | 1.302 | 1.308 | 1.343 |
| Native lighting worker service within reply wait | 0.399 | 0.463 | 0.581 |
| PE32 World light publication | 0.021 | 0.021 | 0.022 |
| PE32 terrain request preparation excluding light publication | 0.265 | 0.263 | 0.277 |
| Terrain plan submit to return | 1.797 | 2.013 | 3.019 |
| Rest of scene view build | 0.215 | 0.212 | 0.259 |
| Other animation and setup | 0.602 | 0.586 | 0.716 |
| Animation entry to World queue | 4.201 | 4.376 | 5.393 |
| Post-queue minimap light recheck | 0.014 | 0.014 | 0.015 |

The native worker service includes request acquisition and validation, V2
expansion and model execution, and reply publication. PE32 spent
0.609 ms of its mean lighting wait
outside that worker span. Both channels use polling. Terrain submit to return
includes the native planner work and completion pickup. The replay verifies
the disjoint view breakdown against the original `0x4fcf50` call markers.
Mean sampled PE32 CPU for animation entry to World queue was
1.602 ms. The CPU clock only supports a cohort
mean at this resolution.

The baseline sent 67.99 kB to lighting,
received 0.276 kB and sent
12.05 kB to the terrain planner per
matched step. It published 76.80 kB of render light separately
per update, or 1.54 MB/s at the observed rate.
The current PE32 publication consumes 0.021
ms of the animation-to-queue interval, about 0.50% of the
mean. Including the later minimap recheck, the measured gross removal budget
is 0.035 ms per matched update.

The worker shadow matched all 362 acquisitions by the
terrain planner and minimap in the timed window. Creating the worker snapshot
took 0.004 ms
on average. Both consumers still used the existing PE32 publication. The
current copy and recheck times provide the available savings before the
future native lease and fallback costs. The larger timing targets are the
synchronous terrain plan round trip and the lighting reply wait.
[Joined timing report](forest-lighting-prep-timings-20261130.json) · [Trace inputs and replay](forest-lighting-prep-timings-20261130-inputs.bin).
