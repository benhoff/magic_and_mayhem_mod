# Default SSE2 source-keyed WORD copies

The native DirectDraw provider and the renderer's CPU mirror use one SSE2
row kernel for eligible full-source copies. Each path keeps its existing
surface admission, key validation and geometry checks. Dispatch requires
SSE2 support from Windows, two-byte alignment, a complete 16-bit source
at least 64 pixels wide, and disjoint backing. The provider uses the
kernel for equal-format, unscaled, unclipped copies with a single source
key. The renderer uses it for its complete borrowed source and target
snapshots. The scalar implementation handles the remaining layouts and
processors. Source-key holes retain their previous destination values,
even when the destination's current image is GPU-owned.

The No-CD secondary spell-bar call at `0x4d6c17` goes through the whole
keyed copy wrapper at `0x58c140` and the BltFast return at `0x58c279`.
Its 596×140 source uses key 31. The retained game command suffix showed
a new World import to the whole target between consecutive copies. The
copy still runs in that order. The changed loops skip transparent blocks
and copy opaque WORDs in both CPU producers.

The private same-process benchmark alternated the scalar and SSE2 paths
in four-update blocks with 448 matched updates per path. The copy dropped
from 0.714 to 0.268 ms of engine CPU and from 0.888 to 0.371 ms elapsed.
The CPU difference was 0.446 ms, with a 0.112–0.781 ms moving-block
bootstrap interval. That measurement applies to the instrumented saved
battle. The production replay exercises the default build. Whole-loop speedup
remains unmeasured. The diagnostic window close acknowledged the render
command END and reported World cancellation after all accepted imports
returned. The i386 checks compare all 83,440
captured source pixels and destination padding against the scalar paths,
sweep 256 opaque block patterns and 1,025 widths, and use no-access
pages to check that transparent lanes never touch their destination.

[Production builds, replay, and checks](keyed-word-rows-20261127/default-feature-live.json).

The combined candidate repeated the saved-battle route with byte-identical
producer DLLs and fresh i386 parity checks.
[Combined-tree evidence](keyed-word-rows-20261127/default-combined-live.json).
