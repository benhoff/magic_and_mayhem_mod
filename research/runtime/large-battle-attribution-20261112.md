# Large-battle rendering versus original-engine cost

The current native rendering path is the first optimization target for this
reproduced slowdown. A four-owner Quick Battle with twelve ordinary player
Zombie summons completed its movement/contact/battle probe and recorded 89
cross-owner melee damage events. Movement periods observed 42 living actors and
up to 26 actors changing positions. In the final melee periods,29–34 actors remained
alive and the original source cadence fell to 6.6–9.9 Hz, averaging 8.18 Hz.

| Same production run | Source updates/s | Native wall time/world | Submission/world | Original ACK wait |
| --- | ---: | ---: | ---: | ---: |
| Initial quieter period,18 living actors |19.97|16.96 ms|12.13 ms|4.7 ms|
| Movement and approach |11.31|66.51 ms|62.64 ms|54.6 ms|
| Six melee periods combined |8.18|97.92 ms|93.42 ms|91.0 ms|

These are source updates, not repeated Qt paints. Native values come from exact
cumulative profile counter differences:64→192,1280→1856and1920→2240respectively.
Their publication boundaries differ slightly from the actor/input periods;
source rates and ACK durations use consecutive completed shared-channel headers
within those periods. Native timings include CPU/driver waits and can overlap
other pipeline work; they are not GPU execution counters or additive simulation
self-time. Individual movement/battle periods and all raw boundaries are retained.

The original pacing wait drops from 19.3 ms in the initial period to zero in the
melee periods. The producer spends about 91 ms waiting for native acknowledgement
while native submission consumes about 93 ms per world. The original main thread's
92%of one core is not proof of expensive AI: the adapter's `continuous_wait`
loop uses `Sleep(0)` while awaiting that acknowledgement. CPU samples include
translation, bridge work, polling and game work. No original AI self-time is
claimed. Native thread runnable delays, audio request/reply samples and host
pressure observations are retained separately.

## Replay without the original engine

After stopping the owned test, one verified completed packet remained available:
World 2274, SHA256
`58873c3ba289c2defd11020c816b77619561063ebbbf0335ce5761108965df75`.
Source/request CRC32C and stable header checks pass; its matching request and
actual return bytes are retained. This is a complete individual packet, not a
complete preceding World history.

The existing `combat-world-replay` test renders that packet independently on
Apple M1 (G13G B1). It compares the existing serial path with current small-colour
batches on an authored RGB565 background. All50 full-image comparisons match.
After five warmup passes per mode:

| Native mode | Mean submit | Mean synchronized completion | Draw calls | Texture uploads |
| --- | ---: | ---: | ---: | ---: |
| Current batches |63.33 ms|64.29 ms(range61.98–67.38)|694|0|
| Serial control |207.94 ms|209.03 ms|1880|206|

Even the warm current replay exceeds the50 ms budget for20 FPS without running
original simulation or issuing sound requests. Completion includes a diagnostic
readback after ordinary submission; ordinary drawing itself adds no readback.
This is independent evidence of native draw/compositing overhead, not a claim of
original pixels, original history or physical scanout equivalence. Existing
batching helps substantially, but does not close the large-scene budget.

The retained source has 1434 colour-rectangle requests, mostly 2×2blends, and1315
sprite/effect raster requests. Binding produces 2746 draw commands. The live melee
profile averages1370.59 native draw calls and104.52 texture uploads(1.405MB) per
world, versus123.41 draw calls and2.13uploads in the initial period. Frozen replay
has less cache churn and different pipeline contention; its difference from live
time cannot be assigned entirely to texture uploads. Reduce native draw/pass
and destination-synchronization overhead first, then investigate animated-frame
cache/upload churn. Reassess original-engine costs after removing this bottleneck.
A native instruction/GPU-counter profile is still needed to split driver CPU,
GPU execution and synchronization precisely. No optimization is shipped here.

## Preserved failures and limits

The initial setup routed to the old input helper because its PATH was wrong.
It was stopped and is not accepted. The corrected runner checks its exact
viewport-only helper before launch and refuses the global combat-input fallback;
all accepted mouse actions require acknowledgements from `nativeGameViewport`.

The next run observed 43 living actors and52 cross-owner melee hits, maintaining
19.89–20.01 Hz in its warm five-second windows, then stopped at original exit 95.
The partial unacknowledged source records failure 43,tag 14,caller`0x54a563` in
attempted World 657(after 656 completed worlds). This is a separate native raster
admission gap. It remains unadmitted and its failure is preserved. The later
successful battle uses the same unchanged production renderer/guards.

Both recording-free runs use production ELF
`d91146e94040430a491fc5edf005f2f7eab2ae9e05332b41c44122291e8a2be0`
from source revision`fee84e6265a5623ca1939bf216eaed30304ce223`, ordinary map 2
Quick Battle rules(mana 200,health 800,control 30), current audio handoff, and owned
private prefixes. No game clock, original AI, balance, graphics admission or user
save changes occur. Original2927-file manifests pass before/after each run and
the asset replay. Tests end by diagnostic cancellation, not normal Quit.

Battle03 did not retain the requested terminal per-turn trace on cancellation;
its live aggregate reports, passive headers and thread/actor observations survive.
The per-turn-window analyzer's refusal is retained. Battle02's terminal trace
survives, but does not substitute for fresh per-turn data in the slower run.
Different placements, finite scenarios and observer/sampling uncertainty limit
generalization. Preserve historical milestones and source hashes independently.

[Machine-readable results](large-battle-results-20261112/attribution01.json) are
SQLite-backed. Raw inputs, exact scripts, failures, packet and tested replay ELF
are held in `working/battle-attribution-20261112/` with verified SQLite backups;
the unchanged production ELF reuses its previously retained exact backup.

## Native optimization: ordered pixel chains

The selected change replaces the small-colour renderer's overlap-split snapshots
with one ordered operation chain per destination pixel. A maximum of 512 small
rectangles expands to at most 2048 pixel operations. Stable grouping preserves
all per-pixel copy/half/quarter blend steps and integer rounding. One destination
snapshot and one instanced draw evaluate the group; non-small primitives and
existing caller budgets remain barriers. No game timing, AI or balance changes
are involved.

On the same retained World 2274, warm completion falls from **64.29 ms to
52.83 ms** (17.8% less time); submission falls from 63.33 ms to 51.25 ms and
submitted draws from 694 to 596. The 50 complete image comparisons pass with the
same `6b53563bcc7377224bffc54df90fcb2f01d5aef1880997476239e3251b33bf25`
output hash. This still exceeds the 50 ms budget before live simulation and
resource changes. The result is a bounded improvement, not a 20 FPS guarantee.

Fourteen scalar/serial colour comparisons per backend pass on llvmpipe and Apple
M1, including a 512-write dense overlapping chain, clipped geometry, mixed blend
modes, hidden/larger primitive barriers, incremental budgets, invalid input and
undefined destination refusal. Cache, sprite-atlas and retained-image reuse
regressions also pass on both backends; the retained-image test includes 92
destination-dependent repeats and verifies no ordinary readback.

A broader disjoint-sprite blend candidate passed 27 serial comparisons per
backend but did not reduce the optimized battle's 596 draws or improve its
completion time (53.91 ms). It was withdrawn; those candidate sources, binaries,
results and its initial recursive-snapshot allocation failure remain retained.
The earlier shader compile refusal is also preserved. Neither prototype failure
was exercised in a live game. The final production changes are confined to the
small-colour shader and its bounded CPU/GPU operation buffers.

### Moving battle with pixel chains

The first optimized live run (`battle04`, native ELF
`971783872b514cb1e8b10d6db0f5b628d243b00e972b380fccee3b22505ad75f`)
accepts 12 ordinary Zombie casts, samples 28 living actors and 26 moving actors,
and records 163 original cross-owner melee hits. Movement/approach averages
19.90 source FPS and melee averages **19.66 FPS**. During the melee aggregate,
native submission averages 8.58 ms/world, total native work 13.89 ms/world and
original ACK wait 3.27 ms. The user reports **no visible artifacts** in this run.

This scene is substantially lighter than `battle03`: about 329 native draws and
9 texture uploads per melee World versus 1371 draws and 105 uploads. Different
creature populations, effects and trajectories prevent attributing that entire
live FPS difference to the code change. The retained-frame replay above supplies
the controlled performance comparison. This live run ends by intentional
diagnostic cancellation after its movement/melee proof, not normal Quit; its
source, timings, input acknowledgments and original manifests are retained.

### Rejected texture-barrier variant

A separate experimental path used the single-read/single-write, same-texel rule
in [ARB_texture_barrier](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_texture_barrier.txt)
to avoid explicit small-colour snapshots. Both the enabled and forced-snapshot
paths passed 14 scalar/serial comparisons on each backend and 50 full retained
battle-frame comparisons per policy. However, Apple M1 warm completion regressed
to 76.15 ms, versus 53.70 ms for the forced snapshot fallback in the same build.
Its 43.33 ms submission time alone would have hidden that regression. The
candidate was withdrawn in full. Final code retains the tested snapshot-based
pixel chains; no texture-barrier capability path or new environment flag remains.

## 2026-12-01 rerun on the standard resident path

The Apple M1 OpenGL rerun uses the renderer and original gameplay at
`232ff997e54552bf0fe290e7f4eac717b5d51f11`. It enables the current automatic
view-zero one-way terrain handoff and keeps the standard scheduler. Celtic
Forest Two has four starting owners, 200% mana, 800 wizard health and AI control
30. The bounded acquisition ends through the diagnostic close. The trace-only
PE32 guard admits Quick Battle to the existing stage probes. The timed native
binary and original gameplay input policy use the production source.

The profiled run reaches **19.82 updates/s** across 198
complete updates in its strongest ten seconds. There are 27
original damaging cross-owner melee returns in that window and
40 in the wider tagged interval. The window samples
38–39 living actors and
19 distinct sampled actor slots with position changes.
Original spell returns verify 12 player
Zombie summons before the selected window and 13 in
the full session. A separate capture with the stock observer records
19.86 updates/s and 30 hits in its strongest
ten seconds. The old run used twelve player summons and recorded 89 cross-owner
hits across six melee periods at 8.18 Hz. Starting positions, actor trajectories
and visible rendering work vary between runs.

| PE32 span | Mean ms | Median ms | p95 ms | Mean thread CPU ms |
| --- | ---: | ---: | ---: | ---: |
| Accepted update to animation | 3.54 | 1.47 | 10.30 | 3.08 |
| Animation to World queue | 3.51 | 2.97 | 5.89 | 2.42 |
| World queue body | 4.00 | 4.02 | 4.84 | 2.37 |
| World return to pacer | 5.10 | 4.98 | 5.89 | 3.59 |
| Accepted update to pacer | 16.15 | 14.15 | 22.81 | 11.46 |
| Pacer body | 34.19 | 35.77 | 38.16 | 33.89 |
| Pacer return to next update | 0.12 | 0.09 | 0.46 | 0.10 |
| Outside the pacer | 16.27 | 14.26 | 22.99 | 11.57 |
| Full tick | 50.46 | 50.00 | 50.42 | 45.45 |

The PE32 World queue contains a mean **3.65 ms**
waiting for ownership acknowledgement. Native World polling averages
**10.41 ms** and native submission
averages **6.47 ms** in the matched turns.
Native elapsed time can overlap PE32 work. The native intervals include driver
time. The ownership reply precedes native rendering.

The whole profiled session verified 1,275 World returns and
1,869,945 one-way terrain draws. It averaged
269.7 kB from PE32 per World including the
closed source stream, request header, closing records and batch descriptors.
The native reply was 80 bytes per World with zero pixel payload.
Separate source prefixes total 21,316,212 bytes for the
session. These are session-wide transfer counters. The diagnostic does not
assign them to the peak melee slice.
[Measured spans and replay inputs](four-owner-quick-battle-20261201.json).

### Pre-animation attribution

The retained setup trace places the original 128.14 ms hitch at World tick 589.
The engine spent 114.12 ms before animation with approximately 110 ms of
engine-thread CPU. Animation to World queue took 4.55 ms, the queue body took
4.31 ms, and the rest of the update took 5.16 ms. The recorded setup markers
bracket the pre-animation interval as a whole.
[Original replay inputs](four-owner-quick-battle-20261201-inputs.bin).

A new four-owner Celtic Forest Two replay used the same native renderer binary,
Apple M1 OpenGL, one-way terrain delivery and standard pacing. The original
engine accepted 12 player Zombie summons, and the marked interval recorded 91
cross-owner melee damage returns. The finite diagnostic yielded 1,110 complete
advancing partitions, with 15–32 sampled living actors. All measured updates
used the two budgeted `0x415c40` calls in notional mode with allocation 30. The
observer uses original AI inference on this route. The replay's own tick 589
spent 3.43 ms before animation with 31 living actors.

| Pre-animation work | Mean elapsed, all updates | Mean elapsed, 41 updates with at least 25 ms before animation | Mean thread CPU, same 41 updates |
| --- | ---: | ---: | ---: |
| Both AI planners, `0x415c40` | 4.78 ms | 27.10 ms | 23.90 ms |
| Input and command dispatch, `0x4a5070` and `0x537fe0` | 0.31 ms | 2.75 ms | 0.24 ms |
| Creature upkeep and action loop, `0x509e50` per active actor | 1.37 ms | 13.15 ms | 3.41 ms |
| Other work and marker overhead outside those spans | 0.39 ms | 0.64 ms | 0.00 ms |
| **Total before animation** | **6.85 ms** | **43.64 ms** | **27.56 ms** |

The timings are inclusive and the thread CPU clock advanced in 10 ms steps.
The distinct scripted scenario dispatch at `0x564b40` runs after animation
entry. The following individual updates separate large elapsed stalls from
coarse engine-thread CPU advances.

| Replay tick | Full update | Before animation | Largest pre-animation span | Engine-thread CPU in that span |
| --- | ---: | ---: | --- | ---: |
| 275 | 188.42 ms | 171.59 ms | Creature loop, 158.02 ms | 140 ms |
| 684 | 212.22 ms | 143.09 ms | Creature loop, 140.95 ms | 0 ms recorded |
| 314 | 105.85 ms | 91.26 ms | Input dispatch, 90.22 ms | 0 ms recorded |
| 759 | 100.07 ms | 79.42 ms | Primary planner, 78.97 ms | 70 ms |

The largest CPU-heavy hitch makes the active-actor maintenance caller at
`0x46b735` the first target for peak latency. The earlier moving-creature probe
measured individual `0x509e50` calls up to 229.58 ms elapsed. A follow-up can
record per-actor durations, slot, type and action, then bracket the indirect
action callback at `0x50a8b7` against the preceding upkeep work. The original
engine visits actors in slot order and can change health, expire effects or
execute actions in that pass. A candidate needs matched ordered effects before
changing that work. The primary planner accounts for 25.90 ms of the 27.10 ms
planner mean in the slower cohort. Its grouped evaluator and the existing
SSE2 inference path are the next targets for recurring CPU cost, with a
production-mode comparison before estimating savings.
[New timing results](quick-battle-early-update-20261201.json) ·
[Capture and replay inputs](quick-battle-early-update-20261201-inputs.bin) ·
[Earlier individual-call timing](combat-slowdown-followup-20261112.md#private-original-timing-probe) ·
[Maintenance and action path](creature-ai-combat-spells.md#execution-and-dependency-map) ·
[Inference benchmark](navigation-call-bodies.md#campaign-inference-acceleration-on-arm64-fex).

### Work between World return and pacing

A private Apple M1 OpenGL Quick Battle with the same four-owner Celtic Forest
Two settings used the original No-CD update and standard resident scheduler.
The guarded observer enabled the existing post-World and scene-follow-up
markers. Output from the default polling minimap compositor joins the
corresponding engine tick. The run verified 1,009 World returns and recorded
48 cross-owner melee hits in the marked interval. All 910 complete advancing
updates in that interval had one ordered set of post-World markers and one
committed minimap reply. The 124-update melee window maximizes damaging
cross-owner returns in ten seconds after the recorded player summons. It
contains 13 hits and 26–27 sampled living actors. A separate cohort contains
the 591 marked updates that took at most 51 ms overall.

| Span | All marked, elapsed / CPU ms | At most 51 ms, elapsed / CPU ms | Melee window, elapsed / CPU ms |
| --- | ---: | ---: | ---: |
| World return to pacer entry | 10.53 / 6.77 | 7.70 / 5.72 | 14.46 / 9.19 |
| First interface group | 3.93 / 2.89 | 2.97 / 2.42 | 5.64 / 4.35 |
| Minimap call at `0x555990` | 3.61 / 2.12 | 2.91 / 1.96 | 4.87 / 2.42 |
| Queue return through surface and overlay cleanup | 1.23 / 1.07 | 0.92 / 0.76 | 1.81 / 1.69 |

The first interface group accounts for 42% of aggregate engine CPU after World
return in the at-most-51-ms cohort. The minimap round trip averages 1.12 ms
elapsed there and 1.43 ms in the melee window, including native raster work.
Its checked surface commit averages 0.64 ms elapsed in the melee window.
The stock-stage measurement averaged 5.10 ms elapsed after World return in its
own melee window. The new marked interval advances at 15.82 updates/s and
contains different trajectories and additional timing stamps. Use these
details for attribution within the replay. They establish no speedup or
observer-overhead estimate against the 19.82 updates/s capture.

The first interface window runs from `0x46ece0` to `0x46ed99`. An earlier
[per-call profile](navigation-performance.md#first-interface-group) puts most of
that group's CPU in the virtual draw at `0x46ed96` and the spell panel at
`0x4d69e0` on a separate saved battle. Pinned No-CD disassembly follows the
standard child installed at gameplay offset `+0x100b3`. The constructor at
`0x4cb4b0` writes final vtable `0x5c6bd0`, whose `+0x10` entry is the
standard image-button draw at `0x4cb5a0`. The initialization at `0x471124`
passes the main surface wrapper `0x6a49e0`. The draw acquires its surface at
`0x4cb5df`, runs the selected sprite path and unlocks via the slot at
`0x4cb74f`. The next comparison can verify that receiver on the battle loop and
time surface acquire, raster and unlock separately. This trace has group
boundaries only, so the live cost of each inner step remains open.

[Profile and replay inputs](quick-battle-post-world-20261201.json) ·
[Retained trace, observer and replay scripts](quick-battle-post-world-20261201-inputs.bin) ·
[Exact native host](quick-battle-post-world-pilot-20261201-host.bin).

### Image-button and spell panel costs

The extra caller probes identify the first interface group's two large draws
in the same four-owner Quick Battle setup. The engine routes the child draw
at `0x46ed96` to the original PE32 button at `0x4cb5a0`. All 255 samples use
vtable `0x5c6bd0`, the main surface wrapper `0x6a49e0` and the PE32 direct-word
raster at `0x596cb8`. The observed surface methods belong to the PE32
`MnmRender.dll` bridge. Its Unlock publishes updates to the native renderer.
The following table uses the 159 sampled updates that finished within 51 ms.

| Observed call | Mean elapsed ms | Mean engine CPU ms |
| --- | ---: | ---: |
| Spell panel with the shared HUD worker off | 3.55 | 2.77 |
| Image-button draw | 2.26 | 1.45 |
| Button lock | 0.12 | Below clock resolution |
| Button paint and workspace | 0.54 | 0.50 |
| Button unlock | 1.29 | 0.88 |

The spell panel times its original PE32 wrapper, slot updates, paint and
surface operations. The profiling harness used the lower-level owned launcher
with the shared HUD worker off. The public launcher requests that worker
automatically. A strictly staged comparison initially stopped during the
ARM64 worker build because GCC rejects the mixed enum and unsigned operands
under `-Wextra -Werror`. Expressing the existing upper bound as an unsigned
word restores the build. The fixed GCC worker passed the Control Limit and
combat HUD pixel controls. A separate Clang build passed native UI
composition controls. [GCC refusal and fixed build](battle-hud-worker-gcc-20261201.json).

With the worker staged, a second Quick Battle alternated the spell-slot
paint branch in four-tick subgroups. The native arm used the existing
synchronous request after the original slot Lock. The PE32 arm executed
the original sprite path. Both arms retained the worker for other HUD
operations. There were 70 complete balanced blocks with 140 samples per
arm and 138 native commits over 276 slot attempts.

| Spell panel paint path | Mean panel elapsed ms | Mean panel engine CPU ms | Mean first interface group elapsed ms |
| --- | ---: | ---: | ---: |
| PE32 | 4.81 | 2.00 | 10.41 |
| Native slot worker | 5.40 | 1.79 | 11.52 |

The worker saved 0.21 ms of engine CPU inside the spell panel and added
0.60 ms of panel elapsed time in this run. This compares the existing
handoff, including guest preparation, the reply wait and publication.
The full-update difference also contains changing work outside the panel.
Both traces end by diagnostic close. Worker pixel controls are independent
of the live timing comparison.

The image-button path is the stronger candidate for a new native handoff.
Its selected sprite can be represented as an ordered draw on the resident
surface. Preserve the original control and input state, clip, sprite
workspace and paint order. A focused live comparison must check the pixels
and subsequent surface consumers before removing the button's guest surface
lease. Another synchronous per-sprite worker reply would leave the measured
Unlock cost on the critical path. For the spell panel, consolidating slot
publication targets the repeated handoff while retaining original timers
and slot state.

[Image-button timing and receiver proof](battle-image-button-cost-20261201.json) ·
[Paired spell panel timing](battle-spell-panel-comparison-20261201.json).

### Native cutover for the battle image button and spell slots

The image button currently pays for a CPU surface lease on the main canvas.
The measured branch at `0x4cb64d` uses the direct-word raster at `0x596cb8`.
The original object supplies the selected frame, origin and clip. Its
bridge Unlock turns the painted CPU bytes into resident surface commands.
The current `MASKED_UPDATE` command carries those completed pixels and
coverage. The World raster channel consumes ordered source records under
its World admission. A post-World button draw needs its own ordered
resident command before the next UI consumer.

The first image-button cutover can submit the selected immutable frame,
signed origin, clip, raster mode and destination surface identity to the
native render owner. That owner can execute the command in the same order
as surface copies, minimap writes and presentation. A PE32 adapter still
needs the original selection and clip state and the affected raster
workspace. Start with the observed direct RGB565 branch and a current,
unborrowed resident surface. The indexed, blend, grayscale, alternate
surface and failed-admission paths require their own controls. Compare
the covered words, transparent holes, clipping, caller workspace and the
first subsequent copy or CPU reader. A safe native draw could retire the
button's guest lock and unlock on admitted turns, which is the main
performance opportunity measured for this button.

For spell slots, the host already builds the selected layers and count
digits into an RGB565 patch. A substantial cutover needs to combine
eligible post-update slot descriptors into one ordered publication to
owned surfaces. The command should bind the slot surface generation and
keep the native canvas current for following copies. Before deferring a
draw, observe intervening reads, locks and writes in the original slot
loop. Each such dependency must see the same intermediate pixels and
original lifecycle. Preserve both grayscale clip branches and the
spell-count badge order. Keep slot selection, timer advancement and input
state in the engine through this rendering milestone. Moving those
decisions later requires an original state and timer comparison.

The immediate optimization reuses completed native spell patches in a
four-entry, process-local cache. The key covers the exact ordered
artwork and badge records, including their logical byte ranges,
positions, formats and clip. The native worker computes misses. Each
reused patch still goes through the current surface lease check and
the engine still restores its raster workspace for that call.
The existing comparison mode requests fresh worker output.

A four-owner Quick Battle on Apple M1 alternated reuse and fresh native
composition within 57 balanced tick blocks, with 114 sampled panel calls
per arm. Both arms used the same ARM64 worker and checked guest surface
publication.

| Spell-panel measure | Fresh native replies | Cache enabled |
| --- | ---: | ---: |
| Posted worker requests | 113 | 73 |
| Successful slot commits | 113 | 113 |
| Mean PE32 CPU per panel call | 3.07 ms | 2.89 ms |
| Mean panel elapsed | 7.71 ms | 7.65 ms |
| Median panel elapsed | 7.43 ms | 6.68 ms |
| p95 panel elapsed | 10.99 ms | 11.94 ms |
| Mean first interface group elapsed | 16.25 ms | 16.55 ms |

The cache avoided 35% of the worker round trips in these sampled calls.
The panel's mean elapsed time changed by 0.06 ms and the first interface
group's mean rose by 0.30 ms. This run verifies less worker traffic.
It leaves recurring pre-pacer elapsed headroom and tail latency open.
The engine-thread CPU timer is quantized. Focused cache controls cover
key identity, output ownership and bounded eviction.
[Measured calls and replay inputs](native-hud-cache-20261201.json).
