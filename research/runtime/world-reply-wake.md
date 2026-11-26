# Blocking World reply wait

The optional `MNM_WORLD_REPLY_WAKE=1` route waits for file-change notifications
from the native owner. The resident channel creates a fresh versioned sidecar
inside the existing shared session directory. The native owner writes its
notification byte after release-publishing a reply or cancellation. Wine's
directory notification can cross the existing bind mount with the private
network, PID and IPC namespaces intact.

The original engine uses the notification only to recheck the acquired slot
state. Rearming precedes that check. The original generation, extent, nonce,
checksum and backing checks still decide whether the reply is usable. A 20 ms
bounded wait slice preserves cancellation checks and the original overall
deadline even if no notification arrives. The existing source-chunk and
slot-reuse waits continue to use their existing paths. Polling is the default
when the sidecar is absent.

## Saved battle timing

The [timing run](world-reply-wake-abba01-20261126.json) used one No-CD process,
the twelve-actor saved battle, the same Qt host and PE32 observer, and four
ordinary order legs in each epoch. Each epoch used the same two endpoints in
the same order. F11 markers bound accepted updates. Both arms had the same
coarse clock probes and both published the native notification. The dense
per-callback probe was disabled. The original game, save companions and
source hashes were verified around acquisition.

| Epoch | Worlds timed | Delivered notifications | Reply CPU ms | Reply wall p95 ms | CPU outside pacer ms | Advancing Hz | Intervals over 50 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Poll | 488 | 0 | 7.15 | 18.31 | 35.46 | 19.89 | 247 / 487 |
| Signal | 491 | 491 | 0.02 | 11.31 | 28.11 | 19.99 | 248 / 490 |
| Signal | 483 | 483 | 0.08 | 12.19 | 24.18 | 19.66 | 237 / 482 |
| Poll | 492 | 0 | 6.44 | 14.53 | 32.10 | 19.97 | 237 / 491 |

The measured mean engine CPU per reply was 6.80 ms with polling and 0.05 ms
with signaling. The two CPU estimates are quantized. The 3.36 ms spread
between the polling controls' mean CPU outside the pacer fails the 0.5 ms
stability criterion. The nominal 7.64 ms outside-pacer difference therefore
describes this run. It cannot establish a general effect size. The observed
share of advancing intervals over 50 ms changed by about 0.4 percentage points
using the mean of each arm's epoch shares. Cadence stayed near 20 Hz.

## Replay and return state

Each first-World capture used the same seed, host and scene DLL. The
[paired replay](world-reply-wake-result02-20261126.json) matched all 3,123
entry and exit rows, all 3,732 draw calls, all 24 interleaved clip changes,
and the captured caller-visible queue state. The two native CPU and software
OpenGL outputs produced the same complete 480,000-word RGB565 plane in each
arm and the same RGB565 digest across arms.

[Raw comparison](world-reply-wake-result-20261126.json) recorded the absolute
archive sequence difference of 258 and four differences in unused saved
stack words on the three-argument `0x57e540` drawing path. The paired replay
binds each absolute sequence to its own archive before comparing relative
order and actual arguments. It uses recorded raster AX and captures queue
fields at return. Independent original pixels and complete simulation state
remain outside this scope.

The [focused controls](world-reply-wake-controls-20261126.json) pass the native
channel test including cancellation notification, five queue-probe tests, and
the PE32 observer selftest build.

## Reproduction

Build the Qt shell from `apps/qt-shell` and use its exact binary in the private
navigation harness. Supply the retained save and companion bytes pinned by
`tests/fixtures/navigation-active-route.json`. The timing arm uses
`--arm original --profile-stages --world-queue-probe 1 --reply-wake compare`
with `tools/world-queue-controller.py` and that fixture. Use separate output and
SQLite report paths for the bounded first-World captures. Both captures use
`--arm original --world-queue-probe 2`, and the signalled capture also uses
`--reply-wake capture`. The [queue replay instructions](world-queue-attribution.md)
apply to both captures. Build the optional native pixel target and use
`tools/analyze-world-queue-probe.py` for each arm, then join them with the timing
run using `tools/compare-world-reply-wake.py`.
