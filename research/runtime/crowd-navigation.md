# Incremental crowd navigation

This is intentional gameplay policy, separate from the recovered No-CD baseline.
The first increment removes overlapping group-move destinations. It does not
replace route search, change creature collision, or solve opposing passage traffic.

## Playable adapter

Use the normal native launcher with explicit activation:

```sh
MNM_CROWD_NAVIGATION=1 ./run-native.sh
```

The normal launcher supplies the selection-only controls adapter. If overriding
that setting, use `MNM_RTS_CONTROLS=selection` or `1`. `MNM_RTS_CONTROLS=0` refuses
crowd activation. Omit the crowd variable, or set it to `0`, for original move
destinations. No settings or saves are rewritten by this feature.

This first adapter admits unmodified ordinary right-click ground moves for
2..32 selected living player-owned creatures in a settled campaign World. It
accepts ground profiles with widths1/2, heights1..5 and no flying/special-state
override, on canonical toroidal maps up to256x256x32. Mixed profiles can participate
within those bounds. Queued orders, spells, force attacks, actor clicks, other
command modes, single-creature commands and unsupported profiles retain their
original command bytes. Quick Battle and multiplayer are outside this adapter.

The original engine already adjusts group destinations through517a50. Its
4fdad0 callback emits ordinary21-byte opcode5 records, with slot at12, XYZ WORDs
at13/15/17 and two mode bytes at19/20. The adapter lets this callback execute once,
then inspects only its newly appended batch. Original non-overlapping goals remain
unchanged. Conflicts reserve larger footprints first, then assign nearby goals
within six XY cells on the same layer. Approach distance breaks candidate ties.

Every modified plan must pass original terrain legality4f4900, footprint
occupancy4f47d0 and local terrain connection4f4ba0 from that actor's original goal.
The last check prevents placing an arrival point across an intervening wall merely
because the destination itself is legal. It does not establish a complete route
from the actor's current position. Original search and movement still decide that.
At most512 candidate-provider calls are allowed per batch. Insufficient space or
budget preserves the entire original batch, with no partial formation publication.

Staging verifies the source executable hash40209ca7…b7168 and helper entry bytes.
Runtime guards verify the preferred image base, settled World/input thread,
profile/map dimensions and canonical tables. Before publication the complete
append, command lengths/counts, buffer identity and actor generation/ownership/
profile are rechecked. Only the six destination bytes in each admitted record
can change; timestamps, command order, count, modes and all other bytes survive.
Live map contents remain original-owned inputs, not a separately reconstructed
World. The adapter does not retain game pointers across callbacks.

## Reusable policy and diagnostics

`game/navigation/crowd_navigation.*` owns allocation and progress observation
over numeric snapshots. It has no executable offsets, Qt, Wine, original-memory
layout or pathfinding-library dependency. Build it independently:

```sh
cmake -S game/navigation -B working/build/crowd-navigation
cmake --build working/build/crowd-navigation --parallel 2
ctest --test-dir working/build/crowd-navigation --output-on-failure
```

`runtime/crowd-navigation/adapter.h` is the build-specific binding, composed with
the existing controls DLL and staged launch authorization. The build cache also
pins both native input and navigation policy sources. Future native simulation
can consume the same policy with its own standing/connection provider.

An activated session writes at most524304 bytes to `crowd-navigation.bin` beside
its staged session metadata. The file uses16-byte `<8sII` header
`MNMCRWD1`, version1, row size128, followed by at most4096 little-endian32-DWORD
rows. No existing file is overwritten. Diagnostic failure does not alter commands.

| DWORDs | Meaning |
| --- | --- |
| 0..7 | Sequence, kind1 plan/2 sample, game tick, session, order ordinal, actor slot, generation, owner |
| 8..13 | Original goal XYZ, assigned goal XYZ |
| 14..22 | Observed cell XYZ, fine XYZ, current engine destination XYZ |
| 23..27 | Policy/observation result, provider calls, changed-goal count, width, height |
| 28..31 | Route count, behavior, last observed progress tick, reserved zero |

Progress samples run only on input callbacks, at most once per five game ticks.
The current group retains numeric order/lifetime identities; a new right click
retires the previous diagnostic cohort. Pending, moved, quiet, arrived, replaced
and identity-changed outcomes are separate. An identity-changed row's raw actor
fields cannot be attributed to the former lifetime. Quiet samples establish
neither blocking nor deadlock; absence of input supplies no continuous observation.

```sh
python3 tools/crowd_navigation_trace.py /path/to/session/crowd-navigation.bin --summary
```

## Acceptance and next increments

`tools/test-crowd-navigation.py` binds both new contracts prospectively, runs
native/sanitized/freestanding32 policy checks, the actual configured adapter
against synthetic service peers, and the same adapter with unchanged original
terrain/occupancy/line helper bytes on an authored map. It also builds the PE32
DLL, checks default controls/launch/configuration and trace decoding, stages a
guarded import-only executable and verifies immutable originals before/after.
Generated reports and tested artifacts remain SQLite-backed.

The fixtures cover overlapping group arrival, mixed footprints, narrow legal
arrival space, a separating wall, toroidal seams, insufficient space, work-budget
exhaustion, order replacement and lifetime changes. Adapter cases cover malformed
and duplicate records, ownership/profile changes, producer rotation/count drift,
modifier preservation, one original callback, original result/LastError and
bounded diagnostic failure. Existing distinct formations are unchanged.

The [final bound result](crowd-navigation-launch-path-bounded-20261125.json) passes17517
policy checks on native64, ASan/UBSan and freestanding32;760 synthetic adapter
checks and187 checks with unchanged original map helpers. Each adapter run also
passes104 existing controls checks. The standalone CTest, nine configuration
checks, two trace-reader checks, public-launch regressions and PE32/import staging
pass. Final tested DLL SHA-256 is
`886d32c44463f42220d2d7ec0b17cf05db75e5c7597c513ba244d52a93f1e340`.
The earlier bound results retain their original hashes before the final publication
rechecks and explicit Wine trace-path authorization; they supply no final-source
validation credit. The current launcher maps the trace explicitly through Wine Z:.

These are bounded offline checks. Live campaign input, completed group movement,
performance, save/load lifecycle and longer sessions remain pending. No broad
live navigation or gameplay-equivalence status is claimed. Playback acceptance
should compare group arrival, an idle doorway blocker, same-direction passage
traffic and opposing traffic; this increment improves only destination conflicts.
The remaining scenarios expose the next work rather than promise automatic
recovery. A running user's other session is not stopped for this validation.

Next add verified tick-bound progress/blocker observations, bounded friendly idle
yielding that preserves prior intent, then stable passage priority and circular-wait
recovery. Reuse the numeric identities, admission provider and bounded publication;
keep each intervention separate from recovered baseline rules.
