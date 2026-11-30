# Separate native World GPU production

Experimental native policy, selected by `MNM_ASYNC_WORLD_GPU=1` / campaign
`--async-world`, requires independent resident delivery and retained World images.
A dedicated native GPU owner consumes the same strict owned-V5 source sequence.
The presentation owner polls completed immutable GPU snapshots and can present
the previous World while production runs. Both original source credits and the
two immutable GPU export slots remain bounded; original verified return follows
ordered command import. No simulation clock, balance, wire, original drawing or
DirectDraw fallback changes. Platform targets are created on the GUI thread.

The producer retains GPU slot ownership until all consumer leases return.
Application shutdown releases command imports before World frames and joins the
producer before destroying platform surfaces. Production exceptions close the
queue; sequence gaps and exhausted admission refuse. Joining requires callers
to return all consumer leases, and callbacks must finish; arbitrary driver hangs
are outside this bounded policy. Stage capture profiling remains a separate mode.

## TITAN controls and remaining live boundary

Source-bound TITAN controls will exercise presentation during an authored blocked
producer, slot leases, two outstanding jobs, ordering, terminal failure and joined
cleanup. A contiguous captured prefix will compare every imported native word
with same-input synchronous production. Diagnostic readbacks are controls only.
Full live casting/combat/spells/portraits/menu resumes/normal Quit, balanced source
and GPU counts, ordinary zero readbacks and performance remain pending. This is
not original equivalence, interpolation, scanout or sustained60FPS evidence.

`run-cfe19qzn` passes on TITAN RTX/Zink with source/input/original manifests
stable: all128 real consecutive World frames match every imported native word
against synchronous production, with zero ordinary producer readbacks. An
authored100ms producer delay permits17 consumer presentations of the prior
immutable frame. Two simultaneous output leases preserve old pixels and prevent
reuse; the two-job bound, skipped sequence refusal, terminal exception refusal
and joined owner cleanup pass. Default and asynchronous worker controls both
pass172 native presentations,25 diagnostic framebuffer hashes, two export leases,
movie-pause behavior and malformed-source refusal. Existing GPU presentation
controls pass. These controls prove the declared handoff, not live gameplay FPS.

Earlier `run-y5ic6ij5` retains the same128-word-comparison/queue successes but
fails the worker trace assertion because the runner omitted required trace
settings. The corrected runner enables the fixture trace and cadence settings.
That failed result receives no successful execution claim.

Production wall time includes immutable GPU export and driver waits; its first
job also includes cold native asset/session setup. The presentation owner's
`active_world_poll` now measures admission/completion bookkeeping rather than
native World execution. These are different spans; compare their scope rather
than treating a smaller poll time as reduced total World work.

## First complete public result (historical source)

Candidate `run-q5jyiyuf` / experiment `run-f1z4k53x` passes the complete TITAN
journey: casting/combat, movement, spell/portrait checks, three menu resumes,
Quit-No resume and normal Quit. All5268 native Worlds/image captures/imports/
verified returns/GPU submissions/productions/completions balance. Both source
and GPU outstanding counts retire to zero, high-water bounds are two, immutable
producer allocations are two, and ordinary readbacks are zero. Source/shell
identity, original manifest checks and private Wine cleanup pass. The retained
lifecycle log contains no GAP or copy-order timeout.

Engine delivery is19.58158 updates/s and native World presentation57.18977FPS
(visible trace57.72239FPS). The246 gameplay windows average72.56326 native
presentations and72.57122 GUI paints/s; their worst window is52.89421FPS.
These UI counts include native presentation events beyond World refreshes and
do not establish stable60FPS World delivery, animation interpolation or scanout.

World production averages13.83526ms including immutable export and cold setup;
render-owner active World poll averages0.007502ms, maximum0.044728ms. Repeated
World frame access averages0.000382ms, while native UI composition averages
1.21234ms. Moving work off the presentation owner does not remove World work.
A same-build synchronous baseline is still pending; previous live inputs differ
and cannot support a causal FPS percentage. Original simulation/UI production
remains retained as reported; native command fallback is false.

## Synchronous retirement regression found by the paired baseline

`run-5352r9gj` completes its scripted gameplay flow but fails the native normal-
Quit gate. Its5108 World/import/verified-return/accepted/returned counts are
balanced and no work is outstanding; this is not a successful lifecycle result.
The new asynchronous GPU-count guard was accidentally applied to the synchronous
path, whose absent GPU queue has zero counts. Consequently any nonzero completed
World count was rejected. This is a confirmed error in this experimental change,
not an unexplained OS/notification race. The mode-specific retirement predicate
now applies GPU counts only to the asynchronous owner, while both modes retain
all accepted-Quit, source/import/return and pending-work checks.

The regression control uses4498 completed synchronous Worlds with no GPU queue
and requires successful production retirement. Async missing/outstanding/taken-
gap/error states refuse; matched counts pass. Final source-bound controls and
both full live paths must be rerun after this correction. Earlier successful
asynchronous results remain historical rather than receiving refreshed hashes.

Final controls `run-5glxwuyn` rerun all128 native-word comparisons and ownership/
worker/presentation checks on the corrected source. Mode-specific retirement
controls pass:4498 completed synchronous Worlds with no GPU queue are allowed,
and four authored asynchronous missing/outstanding/gap/error cases refuse.
The initial added retirement fixture runner `run-m3knv7jx` used the retained-image
environment for non-independent sessions and correctly refused that unsupported
mode; its failed result is retained without a successful claim. The final runner
selects fixture modes explicitly. Original manifests, inputs and sources remain
stable. Both complete public paths are being rerun; earlier public source and
contract fingerprints retain their historical limitations.

## Ownership boundaries

```mermaid
flowchart LR
  E[Original engine] --> S[Owned source capture and validation]
  S --> W[Native World GPU owner]
  W --> F[Two immutable World frame slots]
  F --> U[Native UI presentation owner]
  U --> G[Qt viewport and GUI frame leases]
  U -->|Ordered import / verified return| S
  S -->|Return original source credit| E
```

The generic renderer queue has no widgets or build-specific reconstruction
dependencies. The application callback owns recovered World replay and assets
on the producer. Shared native contexts and metadata are local process services;
no C++ pointers/layouts enter the existing versioned original/native wire.
The GUI creates both platform surfaces before either rendering owner starts.
Source credits and immutable GPU slots bound separate lifetimes; GUI output
has its existing independent two-lease bound. Shutdown returns GUI output,
command-import World leases, then the World session's own frame, and joins the
World producer before destroying platform surfaces.

Final-source synchronous `run-l4egvl9q` now passes balanced5393 World/import/
verified-return retirement and normal Quit with no native error, proving the
retirement regression is corrected. It still fails the unchanged19FPS gate: engine
17.78094Hz, native World47.31881FPS, native CPU12.78842ms/World. This is a
retained performance failure, not a fully successful paired baseline. The final
asynchronous candidate is running independently; no threshold is weakened.

## Final source result and limits

Final TITAN candidate `run-435f6o9s` / experiment `run-x2yqifzn` passes the full
casting/combat/spell/portrait/movement/three-menu/Quit-No/normal-Quit protocol at
the unchanged19FPS gate. All5250 Worlds/image captures/imports/verified returns/
GPU submissions/productions/completions balance, source/GPU outstanding counts
are zero, immutable allocations/high-water bounds are two, and ordinary
readbacks remain zero. Source/shell identity, original manifests and private
Wine cleanup pass. Native lifecycle records contain no GAP/copy-order timeout.

The final-source paired analysis pins the same shell binary, common source hashes
and test parameters. Its synchronous baseline retires correctly but fails engine
performance17.78094Hz; candidate passes19.27881Hz. Native World FPS is
47.31881 versus56.25228 (visible trace47.68842 versus56.72522). These are distinct
live game states, so this is observational comparison rather than a causal FPS
percentage. The independent128-World controls prove exact new handoff pixels.

Presentation-owner active World poll falls from12.9170ms to0.007889ms; actual
World production remains13.7390ms including export/driver waits/cold setup.
Gameplay GUI paint averages59.18038 versus71.18858FPS, but the final candidate
has a17.27273FPS window (baseline8.85827). The earlier historical candidate's
52.89421 worst window must not be substituted for this final result. Source
engine19FPS success is not a per-window paint or stable60FPS guarantee.

The final trace records max World poll4.728ms, extra World/UI9.731ms, export
3.816ms, status3.271ms and wait6.222ms; its sole33ms+ turn is cold turn0
with command setup55.85ms. These aggregate owner timings do not establish the
cause of the later early-gameplay paint hitch. Bounded owner/GUI tails overwrite
early samples, and the report omits an absolute host origin for precise
correlation with gameplay windows. Preserve targeted hitch windows and correlate
UI readiness, source/completion gates, output leases and GUI/driver work next.
Arbitrary driver/lease misuse, broad inputs, original equivalence, interpolation
and scanout remain outside validated scope. This mode remains opt-in.

## Celtic Forest with command catch-up and separate World rendering (2026-11-30)

Both arms enabled `MNM_WORLD_COMMAND_CATCHUP=1`. They used the same pinned save,
instrumented host and PE32 render DLL built from `7685e9b20`, and four-thread
llvmpipe under ARM64/FEX
and Xvfb. The first arm rendered World and consumed commands on the same
thread. The second enabled `MNM_ASYNC_WORLD_GPU=1` and used the separate
World GPU owner. The pending-image redraw option was off in both arms.

The two settled windows joined 542 synchronous
updates at 19.42/s and 553
separate-owner updates at 19.81/s.
Each measured World command imported in order. Both arms used two
source slots and sent the 80-byte native ownership acknowledgement.
Both windows used complete World requests.

| Measured span | Statistic | Synchronous (ms) | Separate owner (ms) |
| --- | --- | ---: | ---: |
| World request to ACK | p95 | 20.57 | 17.06 |
| Full engine update | p95 | 50.17 | 50.69 |
| Import to observed Qt swap | p95 | 71.85 | 79.57 |
| Wait for a World import slot | mean | 2.91 | 1.84 |
| Snapshot pickup to render completion | mean | 20.62 | 29.65 |
| Command polling overlapping snapshot production | mean | 0.00 | 20.16 |

The Qt row samples the last ten seconds of each window. The retained GUI
trace observed a swap for 199 of 201
selected synchronous imports and 200 of
200 separate-owner imports. The command-overlap
row intersects render-owner command polling with the interval from snapshot
pickup to completed native output. The asynchronous completion stamp comes
from the production owner after its immutable frame export. This interval
also includes any wait for the production owner to start the snapshot.

The World ACK p95 fell from 20.57 to 17.06 ms
in the observed pair. The successive seven-second World ACK p95 values
were 38.03 / 28.60 / 2.50 / 1.96 ms for synchronous production and 2.40 / 2.57 / 2.78 / 27.60 ms for the
separate owner. The runs executed sequentially with a software driver.
The result characterizes this fixture and driver. Hardware renderer effects
and repeatability across additional workloads remain open.
[Paired measurements](world-async-overlap-20261130.json) ·
[Retained traces and replay](world-async-overlap-inputs-20261130.bin).

## Celtic Forest hardware OpenGL baseline (2026-11-30)

The private KWin Xwayland display and all three native players reported
the Apple M1 hardware OpenGL renderer. These sequential runs used the same
Celtic Forest save and the same instrumented host and PE32 DLL built from
`2e3542afe`. The diagnostic fixture used a 1280×960 virtual output and the
independent resident World path on ARM64/FEX.

The standard scheduler ran with both experimental switches off. The second
arm enabled `MNM_WORLD_COMMAND_CATCHUP=1`. The third kept catch-up enabled and
added `MNM_ASYNC_WORLD_GPU=1`. The three settled windows joined
556, 556 and
556 engine updates to ordered native World imports.
Presentation times use the last ten seconds of each joined window.

Timing cells give mean / p95 in milliseconds.

| Metric | Standard | Synchronous catch-up | Separate worker + catch-up |
| --- | ---: | ---: | ---: |
| Engine updates/s | 19.89 | 19.89 | 19.89 |
| Full update | 50.28 / 50.03 | 50.28 / 50.04 | 50.28 / 50.03 |
| PE32 pacer | 36.11 / 41.07 | 36.21 / 40.93 | 36.44 / 40.99 |
| Elapsed outside the pacer | 14.16 / 19.24 | 14.07 / 19.06 | 13.84 / 18.49 |
| World queue call | 2.90 / 3.53 | 3.03 / 3.77 | 2.90 / 3.46 |
| World request to ACK | 1.09 / 1.71 | 1.11 / 1.77 | 1.13 / 1.69 |
| World import to Qt swap | 70.62 / 86.35 | 77.00 / 80.11 | 72.57 / 87.91 |
| Snapshot pickup to native render completion | 6.81 / 10.07 | 6.69 / 10.71 | 4.95 / 5.61 |

PE32 sent a mean of 113.98 /
115.69 / 113.19 kB per World in
arm order. Each ownership ACK was 80 B. The separate worker overlapped
0.06 ms
of mean command polling with the snapshot production interval. In that arm,
the interval includes queueing before work starts and immutable frame export
after production. The replay retains engine-stage medians, the per-generation
command join, Qt presentation spans and the four successive seven-second
ACK distributions for each run.

These results characterize the instrumented Forest scenario on Apple M1.
Its virtual desktop and sequential runs define the timing scope.
[Hardware timing report](world-hardware-baseline-20261130.json) ·
[Retained traces and replay](world-hardware-baseline-inputs-20261130.bin).
