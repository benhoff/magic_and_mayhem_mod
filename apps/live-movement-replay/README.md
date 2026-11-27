# Captured World native tile planning

`mnm-live-movement-replay` runs the existing native tile search against a frozen
`MNMWLD01` capture from the No-CD game. It uses the position and ground profile
in the captured creature and takes an explicit movement destination. It keeps
the captured terrain and occupancy and uses wrapped XY neighbors. Goal tiles
receive the same occupancy check as other tiles. Each slice can consume 53
frontier entries, with up to 128 slices per invocation.

The adapter accepts canonical maps through 256×256×32 and currently admits
living, active Redcap or Crocodile ground profiles. A reached path reports the
ordered cells after the start and the cost under the captured step provider.
Blocked means the frontier exhausted for that capture. Pending means the
supplied slice limit was reached.

```sh
cmake -S apps/live-movement-replay -B working/build/live-movement-replay
cmake --build working/build/live-movement-replay -j4
ctest --test-dir working/build/live-movement-replay --output-on-failure
working/build/live-movement-replay/mnm-live-movement-replay WORLD.bin X Y Z
python3 -B tools/test-live-movement-capture.py \
  working/build/live-movement-replay/mnm-live-movement-replay
```

The retained replay uses four 100×100×25 original World captures collected
during an earlier Crocodile attack experiment. It supplies two adjacent
movement destinations and tests the four captured search goals under
ordinary occupancy checks. The result describes replay on captured geometry.
The original World continues to own live input, route publication and motion.

[Live integration sequence](../../docs/native-simulation-plan.md#ordinary-movement-replacement)

## Shadow an accepted ordinary Move

In an owned No-CD RTS session with resident World rendering and crowd control
disabled, enable `MNM_COMBAT_TRACE_ACTIVE=1`, `MNM_COMBAT_LIVE_ACTIVE=1`,
`MNM_COMBAT_LIVE_SLOT=<slot>` and `MNM_ORDINARY_MOVE_SHADOW=1`. Use a single
player-owned ground Redcap or Crocodile slot. The launcher creates
`ordinary-move-shadow.bin` in the session directory. The private capture
harness also accepts `--live-slot <slot> --ordinary-move`.

```sh
python3 tools/observe-live-move-shadow.py OWNED_SESSION/ordinary-move-shadow.bin \
  BUILD/mnm-live-movement-replay --seconds 120
```

The observer matches an ordinary player producer submission to the original
Move commit at `0x50fc67` or `0x50fc99`. It copies the accepted destination,
World, and actor after an original update. The host prints one bounded
53-entry planning result per admitted order and a retirement event when its
identity or order ends. The existing RTS S action commits a Move to the
actor's current cell. It retires a preceding result when the accepted
destination matches the actor's cell at the commit.

The versioned stream uses a 64-byte header and 64-byte little-endian record
headers. Capture records include a bounded, checksummed `MNMWLD01` payload
with the committed target. The outer key is World epoch, actor slot, observer
generation, and accepted order. A replacement, pending submission, actor
reset, World boundary, or closure retires that key. The original game
continues to execute its own routes. A one-slice `pending` result is an
incomplete diagnostic. Capture is capped at eight snapshots and 32 MiB
of payload. Sampling overhead and the original lower search caller at
`0x54b800` are outside this measurement.
