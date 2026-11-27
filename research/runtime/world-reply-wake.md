# Blocking World reply wait

The Linux native-only launcher enables file-change notifications on its
independent resident World path. Set `MNM_WORLD_REPLY_WAKE=0` to use polling.
Set `MNM_WORLD_REPLY_WAKE=1` to request signalling explicitly. The native
owner creates a versioned sidecar in the shared session directory and writes
a byte after publishing the reply or cancellation. Wine notifications cross
the existing bind mount with the private network, PID and IPC namespaces.

Both transports validate the slot generation, extent, nonce, checksum and
backing. If the sidecar or watcher cannot be opened, the engine uses polling.
A failed native notification write publishes polling mode. The guest rechecks
that mode within a 20 ms wait slice. Wait and rearm failures also resume
polling within the original overall deadline. Source chunks and slot reuse
use their existing wait paths.

## Default-on acceptance

[The November 26 startup comparison](world-reply-default-acceptance-20261126.json)
uses the same Qt and scene binaries, No-CD installation, save companions,
Wine template and input sequence across three fresh launches. The
[fixture](../../tests/fixtures/world-reply-wake-route.json) keeps all twelve
actors and uses three-second waits between orders.

| Launch | Advancing Hz | Reply CPU ms | Reply wall p95 ms |
| --- | ---: | ---: | ---: |
| Opening polling control | 19.82 | 5.782 | 12.18 |
| Signalling by default | 19.88 | 0.043 | 10.53 |
| Closing polling control | 19.88 | 5.782 | 12.95 |

Cadence uses each full marked window. Reply figures use the first 467
matched queue samples in each window. The default run received all 467
notifications. The polling endpoints stayed within the 2% cadence control
limit. Two mid-process comparisons had first signalling epochs below
19 Hz. The first longer attempt rejected the changed actor population.
Those results stay recorded. The stable startup comparison supports the
scoped default and does not establish a universal CPU or cadence gain.

The paired focused controls force optional sidecar setup and notification
write failures. The successful live Save/Load journey resumed World play
and verified the owned save. The restart journey recovered from an injected
producer failure. Both used the dedicated render owner, processed World
notifications and completed original normal Quit. The explicit polling
override loaded and advanced the saved game without a sidecar.

For a fixed-mode comparison, omit `--reply-wake` to exercise the default or
pass `--reply-wake poll` to select polling from startup. Use
`--profile-stages --world-queue-probe 1` with the shorter fixture above. A
verified stopped template under the owned checkout can be passed with
`--prefix-template`.

## Prototype saved battle timing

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
`--arm original --world-queue-probe 2`. Use `--reply-wake poll` for the
polling capture and `--reply-wake capture` for the signalled capture. The [queue replay instructions](world-queue-attribution.md)
apply to both captures. Build the optional native pixel target and use
`tools/analyze-world-queue-probe.py` for each arm, then join them with the timing
run using `tools/compare-world-reply-wake.py`.

## Native ingestion before the acknowledgement (2026-11-27)

The owned V5 snapshot path now decodes the single producer envelope directly
into the records that the render owner will consume. Each packet-local
source reference indexes an earlier record only after its sequence and
definition type have been checked. The decoder reads each complete
little-endian record header as one block and reserves bounded space using
the request's record-count hint. It checks the actual record sequence and
the request's count independently.

The handoff moves the owned record vector into the validated stream and
appends the same checkpoint and return records. Snapshot ownership, payload
extents, descriptor and source checksums, observed AX, order and slot
return checks still apply. The ACK is still published after those admission
checks and before rendering. Source-only chunks and incremental producer
streams keep the existing decoder and source map.

The comparison interleaves the two ingestion paths in balanced
eight-generation blocks in one saved battle. Host timestamps split successful
slot acquisition, decoding, handoff preparation and reply publication.
The engine clocks measure request-to-reply elapsed time and the full accepted
update. Join the two traces by World generation. Time while the native owner
is waiting for a request or for a free import credit lies outside the host
acquisition timestamp. Reply publication includes writing the wake
notification.

The combined-source live test supplied 383 previous-path updates and
380 optimized updates. The queue probe starts at World 48, so the analysis
excludes the seven leading updates that precede it. The host imported all
819 accepted snapshots in order before the harness closed its window.
Values are milliseconds.

| Timing | Previous | Optimized |
| --- | ---: | ---: |
| Native slot acquire, mean | 1.90 | 1.90 |
| Native decode, mean | 2.51 | 1.36 |
| Native handoff preparation, mean | 3.32 | 2.86 |
| Native reply publication, mean | 0.05 | 0.06 |
| Engine request-to-reply elapsed, mean | 8.71 | 7.33 |
| Engine request-to-reply elapsed, p95 | 14.78 | 12.03 |
| Engine elapsed before pacer, mean | 40.82 | 39.11 |
| Engine elapsed before pacer, p95 | 70.69 | 66.98 |

The earlier run on the same route measured 10.23 to 8.95 ms mean ACK elapsed,
with pre-pacer mean near 50.5 ms in each arm. The ACK improvement repeated
across both captures. The full-update timing varied between runs. Both
reports preserve the host-window close and raw engine and host timestamps.
[Combined timing](world-ack-combined-analysis-20261127.json)
· [Earlier timing](world-ack-paired-analysis-20261127.json).

The default-path capture produced one World archive after the original
return. Against the retained baseline it matched 3,123 normalized rows,
3,732 ordered raster payloads and the recorded caller AX and clip.
Native CPU and software OpenGL replays matched all 480,000 RGB565 words.
The native controls compared the two ingestion outputs and exercised
queue limits, altered requests, refusal and legacy decoder paths.
[Default replay](world-ack-default-replay-20261127.json)
· [Native controls](world-ack-controls-20261127.json).

## Source-indexed checksum validation (2026-11-27)

The owned World decoder retains the checked source-definition sequence in
private native metadata. During batch validation, a bounded array caches
CRC-32C by that sequence. Inline rasters compute their own checksum. The
descriptor checksum and each draw's sequence, extent, backend, AX and
payload checksum are verified before ACK publication. The original return
and import credit checks still apply.

The retained first World produces identical ordered operations, payloads and
batch descriptors with both checksum lookups. Both refuse a changed source
digest even when the enclosing descriptor-table checksum is recalculated.
Three same-process component runs compared 64 handoffs per arm after warm-up.
The two lower-latency runs measured median handoff time of 1.25 to 1.14 ms
and 1.22 to 1.10 ms. The other run measured 2.08 to 1.12 ms.
[Native controls](world-ack-source-index-controls-20261127.json)

The saved twelve-actor battle used the owned decoder in both arms and
alternated the cache implementation in balanced eight-generation blocks.
The successful run used the signalled resident route on ARM64/FEX under
substantial workstation load. This table reports wall time.

| Metric | Pointer map | Source index |
| --- | ---: | ---: |
| Complete updates | 172 | 168 |
| Mean native handoff | 7.63 ms | 6.55 ms |
| Mean request to ACK | 17.45 ms | 17.02 ms |
| Request to ACK p95 | 30.80 ms | 31.16 ms |
| Pre-pacer p95 | 192.39 ms | 194.71 ms |
| Full updates over 51 ms | 171 of 172 | 167 of 168 |

The measured gain covers the handoff and mean ACK in this run. The update
tail remains unqualified. Two other attempts ended before the controller
obtained a complete World timing window. Reproduce the comparison with
`--arm original --world-queue-probe 1 --profile-stages --world-ack-compare
source-index` and the existing saved-battle controller and fixture.
[Completed comparison](world-ack-source-index-confirm-20261127.json) ·
[Startup deadline](world-ack-source-index-paired-20261127.json) ·
[Incomplete repeat](world-ack-source-index-repeat-20261127.json).

The combined candidate reproduced the retained timing analysis and snapshot
controls with the same host binary after the launcher enabled Move holds for
normal play. The diagnostic launcher ran the host directly with holds off.
The retained capture keeps its original source hashes.
[Combined check](world-ack-source-index-combined-20261127.json)

The resumed-route candidate repeats the checks with the same host.
The recorded manifest has no ordinary-route worker or budget fixture,
and the disabled staging path returns the input image byte for byte.
[Resumed-route combined check](world-ack-source-index-combined-resumed-20261127.json)

## Versioned CRC for World draw descriptors (2026-11-27)

The owned snapshot comparison alternates batch version 5 FNV-1a with
version 6 CRC-32C. Both cover the canonical 96-byte little-endian draw
header followed by the existing payload CRC. Each participant checks its
own bytes. The descriptor table digest, outer transport CRCs, draw order,
caller AX, return verification and import credits continue to apply. The
guest adapter writes version 5 in normal play.

The retained replay recovered all 8,580 descriptor hashes across two
Worlds. The portable and hardware CRCs matched on all inputs. Native queue
controls verify unchanged ordered operations and 16 completed imports across
the two versions. The validator refuses a changed CRC even when the enclosing
table checksum is recomputed, and refuses a V5 request relabelled V6.

| Retained component, median elapsed per World | FNV-1a | CRC-32C |
| --- | ---: | ---: |
| ARM64 hash loop | 0.489 ms | 0.033 ms |
| i386/FEX hash loop | 0.608 ms | 0.307 ms |
| Native full handoff, first repeat | 1.177 ms | 0.890 ms |
| Native full handoff, second repeat | 1.665 ms | 1.245 ms |
| Native full handoff, third repeat | 1.955 ms | 1.049 ms |

The hash loops cover two captured Worlds. The full-handoff runs each compare
64 rounds per arm on the first World. Both arms use the index-based payload
checksum lookup. These component timings characterize the retained workload.
[Native and i386 controls](world-descriptor-crc-controls-final-20261127.json)

One complete same-process comparison on the twelve-actor saved battle joined
the guest and native clocks by World generation. The host verified every
accepted return and import before the diagnostic window closed.

| Saved-battle wall time | FNV-1a | CRC-32C |
| --- | ---: | ---: |
| Complete updates | 394 | 388 |
| Mean original walk and callbacks | 7.50 ms | 6.86 ms |
| Mean native handoff | 2.14 ms | 1.34 ms |
| Mean request to ACK | 6.17 ms | 5.07 ms |
| Mean World queue call | 15.39 ms | 13.55 ms |
| Pre-pacer p95 | 69.30 ms | 59.43 ms |
| Full updates over 51 ms | 55 of 394 | 39 of 388 |

Median full-update elapsed was 50.00 ms in both arms. The retained data
qualify one route on ARM64/FEX. The storage guard ended two earlier launches
before the measured window. The comparison stays opt-in. Use
`--arm original --world-queue-probe 1 --profile-stages
--world-ack-compare descriptor-crc` with the World reply route controller.
[Completed timing comparison](world-descriptor-crc-measured-analysis-20261127.json)
· [First launch](world-descriptor-crc-paired-20261127.json)
· [Guarded retry](world-descriptor-crc-confirm-20261127.json).

## Automatic World descriptor version selection (2026-11-27)

At startup, an accelerated native host offers CRC-32C for an owned World
channel by writing a 24-byte `.descriptor-crc-v1` file next to the mapping.
It contains the `MNMDCR01` marker, batch version 6, its length and the
mapping's session nonce. The host finishes the offer before publishing its
role in the existing channel header.

An accelerated guest checks the offer once while opening the channel and
confirms support by submitting version 6 batches. Both peers check the
same descriptor digest on each World. A missing, malformed or stale offer
leaves the guest on version 5. An older guest ignores the offer and can
submit version 5 to a newer host. The session uses version 5 if either
peer lacks CRC acceleration. The alternating measurement mode still
requires explicit activation.

The same PE32 guest used version 6 with the current host and version 5
with the retained older host in both test pairs. Each launch captured
the first two World requests. The first pair verified 43 acknowledged
returns per launch. The repeat verified 41 with the current host and
35 with the older host. Replay matched 3,732 ordered draw calls,
including recorded AX, and the queue and clip state in the first World
of each launch. Native controls also exercised mixed versions, stale
offers and corrupted descriptors. These checks cover the saved-battle
launch on ARM64/FEX.
[Initial pair](world-descriptor-negotiation-validation-20261127.json) ·
[Confirmed result and source fingerprints](world-descriptor-negotiation-confirmed-20261127.json).

## ARM64 World envelope checksum

The native ARM64 host validates large World envelopes with three independent
CRC-32C chains and the same Castagnoli join used by the PE32 producer.
The hardware capability check, reflected checksum, short-input loop and
portable fallback retain their existing contracts. The wire format and
descriptor negotiation are unchanged.

An Apple M1 benchmark over four retained World source buffers (5.22–5.94 MB)
matched the serial and portable checksums. Median thread CPU fell from
1.06 to 0.52 ms per World checksum in the first Clang run, from 1.07 to
0.38 ms in its repeat, and from 1.11 to 0.43 ms with GCC. The benchmark
measures checksum computation on owned source bytes. Live acknowledgement
and frame cadence remain unmeasured for this change.
[Retained-buffer timing and controls](world-arm64-envelope-crc-20261127.json).
