# ARM64 minimap terrain

The No-CD terrain pass at `0x553a6f` publishes prepared colour words, boolean
hidden flags, camera centre and orientation in one V1 request. PE32 resolves
the current owned planes and applies the original signed visibility test.
The ARM64 worker calls `drawMinimapTerrain` with owned destination and background
storage. It returns ordered byte offsets and packed colour words. PE32 commits
those words through the existing checked batch provider before resuming the
original Unlock tail at `0x5547f3`. The original marker and camera outline passes
run in their established order. Click-to-world remains in the game.

Hidden cells read a separate prepared background. The original resource
loader at `0x554e00` creates that surface, loads the selected bitmap and tiles it
for map sizes that use the general path. A signature-checked entry observes the
rebuild before replaying the original stack adjustment. PE32 assigns a new
background ID after that boundary or a change of backing or geometry.
It supplies the prepared source once, on the first request that needs it.
The host drops the old background on a new ID, including when a same-size
reload reuses surface memory. The background comes exclusively from the
prepared auxiliary surface.

The [V1 channel](../formats/minimap-terrain-v1.md) uses one fixed-size shared file
per launched game. The launcher checks the staged worker and prepares the file
before Wine opens it. The launcher supervises the worker until the original
process exits.
The DLL keeps the current destination and background Locks during the request.
The checked surface provider consumes the acknowledged wire pairs directly
under one lifetime lease, avoiding a PE32 scratch copy of each reply. It
validates every offset and value before the first store. Older providers use
the converted PE32-local batch. A rejected reply or destination store uses the
existing PE32 writer.
If a request times out, PE32 uses that writer for the rest of the session
so a late reply cannot race with a reused slot.

The public player, `./run-native.sh`, defaults to the worker on Linux ARM64
with normal batch stores. `MNM_MINIMAP_HOST=off` selects the PE32 writer and
explicit batch-store diagnostics skip the ARM64 default. On the lower-level
resident launcher, `MNM_MINIMAP_HOST=native` still explicitly selects the worker
with the minimap writers, batch stores and supplied DirectPlay process wait.
`MNM_MINIMAP_HOST=compare` checks every admitted host offset and word against
the existing PE32 planner before commit.
`MNM_MINIMAP_HOST=timing` interleaves the two writers in the same game using
the balanced tick selection from the batch-store diagnostic.

The bounded profile records the PE32 snapshot copy, request preparation,
round trip, checked surface commit and ARM64 raster duration. Round trip
includes host wake, decode, raster, reply encoding and the PE32 wait.
The saved-battle diagnostic joins the profile to original minimap call CPU and
wall time and successive advancing engine ticks.

```sh
MNM_MENU_DIRECTPLAY_DX6=1 MNM_MINIMAP_HOST=native \
  tools/run-native-owned.py --native-only --prefix working/path-to-private-prefix \
  -- --independent-world

python3 tools/test-minimap-host.py \
  --output working/tests/minimap-host-controls \
  --report research/runtime/minimap-host-controls-new.json
```

The release and sanitizer controls each compare 102 replies and 2,908,224
ordered words against the PE32 terrain planner. They vary fog masks across
all four orientations and both packed formats, replace a background with
different words at the same dimensions, and refuse 12 invalid requests per
build. The independent i386 fixture matches the original terrain instructions
in 63 admitted fallback cases and one refused case, with physical words and
caller state checked.

The launcher tests cover the Linux ARM64 default, explicit modes and the
PE32 batch diagnostics. The current i386 fixture also exercises direct wire
stores on public and guarded surfaces, including repeated offsets and padding.
A malformed value or offset rejects the entire batch before pixels or dirty
state change. [Current i386 fixture](arm64-minimap-wire-i386-20261128.json)

The live comparison loaded the 12-actor battle, rotated through views
`2 → 1 → 0 → 3 → 2`, and used the game menu to reload the save. All 651
admitted updates matched the existing PE32 planner, for 6,510,000 compared
words. The reload created a second background ID and uploaded 20,000
background words. The save held 1,301 hidden cells throughout this run.
Changing fog masks were exercised by the worker controls.
The separate signal-specific World timing assertion failed on this launch.
[Live comparison](arm64-minimap-live-compare-20261128.json)

## Saved-battle timing

Before the direct reply commit, an interleaved run of the same 12-actor save
joined 141 completed advancing ticks per arm. All sampled terrain updates
committed 10,000 words.
CPU means come from the engine thread clock. Tick wall times include pacing,
World handoff and the rest of the original update.

| Mean per advancing update | PE32 batch | ARM64 pilot |
| --- | ---: | ---: |
| Snapshot copy | 0.23 ms | 0.22 ms |
| Host round trip, including raster | | 2.65 ms |
| ARM64 raster | | 0.33 ms |
| Checked PE32 commit | | 1.06 ms |
| Minimap call engine CPU | 3.90 ms | 4.54 ms |
| Minimap call wall | 6.24 ms | 9.95 ms |
| Engine tick wall | 120.98 ms | 124.11 ms |

The host round-trip p95 was 5.53 ms. In this instrumented polling session,
the pilot consumed 0.64 ms more engine CPU per minimap call and added 3.70 ms
to its wall time. The cadence result describes this saved route under the
recorded host load.
[Live timing](arm64-minimap-live-timing-retry-20261128.json)

With the direct reply commit, a later run joined 324 advancing ticks per
writer in one process. The host completed all 372 selected replies across the
session. The timed window used orientation 2 and the same 1,301 hidden cells.

| Mean per advancing update | PE32 batch | ARM64 |
| --- | ---: | ---: |
| Snapshot copy | 0.062 ms | 0.060 ms |
| Host round trip, including raster | | 1.060 ms |
| ARM64 raster | | 0.145 ms |
| Checked PE32 commit | | 0.176 ms |
| Minimap call engine CPU | 1.08 ms | 1.39 ms |
| Minimap call wall | 1.50 ms | 2.50 ms |
| Engine tick wall | 50.63 ms | 50.52 ms |

The host arm still used 0.31 ms more engine CPU per minimap call. Mean tick
cadence stayed near 50.6 ms in both arms. These two runs had different
overall cadence, so the tables cannot isolate the gain from removing the
reply copy. Two earlier remeasurement attempts hit the workstation's disk
floor during startup and produced no timing data.
[Feature-branch timing](arm64-minimap-wire-timing-20261128.json)
[First stopped attempt](arm64-minimap-default-timing-20261128.json)
[Second stopped attempt](arm64-minimap-default-timing-retry-20261128.json)

The combined-tree replay joined 327 advancing ticks per writer and all 374
selected ARM64 replies completed. Mean minimap CPU was 1.35 ms on PE32 and
1.41 ms on ARM64. Mean minimap wall time was 1.24 and 2.25 ms respectively,
with a 1.01 ms host round trip including 0.12 ms of raster time. Both arms
averaged 50.00 ms per advancing tick with orientation 2 and fixed fog.
[Combined-tree timing](arm64-minimap-default-combined-timing-20261128.json)
