# Palette cache across player launches

The native player's exact-byte palette cache now optionally keeps its 128 slots
in `<owned Wine prefix>/.mnm-palette-cache/tables-v1.bin`. The normal native launch enables this
by default. The first encounter with an uncached palette still runs the original
constructor; later player processes can reuse that exact completed result.
`MNM_PALETTE_CACHE_PERSIST=0` selects the existing memory-only cache, and
`MNM_PALETTE_CACHE_BASELINE=1` selects the original uncached path.

Application launch code supplies the owned path and an identity derived from
`MNMPLC01`, the pinned original executable SHA-256, exact staged executable SHA-256 and actual menu adapter
SHA-256. An executable or adapter change invalidates the saved file. The DLL never selects a
user save or executable path itself. The launcher strips inherited cache-path/
identity settings, refuses redirected cache paths and authorizes only owned
native drawing/presentation sessions. The directory stays within the already
writable persistent prefix; no additional writable mount is exposed through
the private output boundary. Failure to create/open the cache does not
prevent play. No QWidget owns these settings or file operations.

## Private file contract

This is a disposable runtime cache, not retained validation evidence. All integer
fields are little-endian DWORDs; serialization never uses C object layouts or
pointers. The 96-byte header contains `MNMPLC01`, version 1, header size 96,
128 slots, slot stride 132096, key size 944, zero reserved fields and the 32-byte
build identity at offset 32. The largest possible extent is 16,908,384 bytes.

Slot `i` starts at `96 + i*132096`. Its 32-byte header contains `MNMPTBL1`, CRC32
at offset 8, key size at 12, initialized-payload size at 16 and three zero reserved
DWORDs. The body is the 944-byte key (mode, count, output format, x87 CW, 160
profile bytes and 768 source RGB bytes), 16 power-result bytes, then initialized
node bytes. The CRC32 covers the complete expected global header followed by
this body, binding each slot to its build independently of the global header.
Counts, modes, CW, normalized profile-result fields, exact payload size, reserved
fields, file extent and checksum are validated before an entry becomes usable.
The original fresh allocator still supplies every returned game node.

The file handle denies Windows sharing; an unavailable handle leaves the normal
memory cache active. Each replacement invalidates its slot header, writes the
body, then publishes the header/checksum. A partial or damaged entry becomes a
miss; a malformed/stale global header resets this disposable file. Writes occur
when original misses populate the memory cache, so reuse does not depend on a
normal Quit or DLL detach. Cache writes preserve the original call's LastError.
No crash-durability, authenticity against deliberate local tampering, arbitrary
exceptional-profile, floating-status/condition-flag or whole-player equivalence
claim is made. The checksum is an integrity check, not a signature.

Optional loader timing uses `MNMMLP01` version 2 with the existing 16-byte rows.
Statistics event `fffffffc` records entries restored from disk and committed slot
writes; the other two statistics rows are unchanged. The analyzer reads both
versions 1 and 2. These diagnostics measure original loading boundaries and
exclude final presentation and disk-cache restore before the map is selected.

## Validation boundaries

Fresh separate-process constructor comparisons, malformed-file/failure controls
and native-only game observations are recorded separately with exact source and
build identities. Historical original comparison and whole-player claims remain
unchanged. The applicability planner still fails on an unrelated archived-body
hash mismatch; this change assumes no applicability or full-audit credit from it.

The [fresh constructor controls](palette-persistence-20261125/fixture01.json)
pass the existing 256-case/16,588,800-byte matrix plus 18 separate-process
persistence controls. All four variants restore 128 entries per half in a new
PE32 process and compare against original allocations. Corrupted RGB/power/node
bytes, valid-checksum invalid modes/counts/CW/profile keys, oversized records,
partial publication, truncated/foreign-build files, locking and missing output
locations all preserve original allocations. Three [additional controls](palette-persistence-20261125/additional-controls.json)
verify 128 persistent evictions, reloaded replacement entries and the whole-file
size ceiling. Eight [launcher/timing controls](palette-persistence-20261125/launch-controls01.json)
cover default activation, executable/adapter invalidation, path/prefix isolation,
opt-outs and timing versions.

The [feature acceptance](palette-persistence-20261125/feature-acceptance01.json)
pins current before/after sources and a fresh native-only process that restores
62 entries, records 125 hits/zero misses and passes original Save/Load plus two
restarts. No dialogue assistance was used in that successful route. The first
map loader stage measured 6.787s on cache fill and 3.598s in the next process
(about 47% less). A memory-only control measured 6.810s. These observations are
not a multi-map distribution or full launch-to-visible-frame measurements.
The cache-fill run later failed only because its optional dialogue helper
required unavailable tesseract; it supplies no full-route pass. Earlier warm
runs encountered a visible Hermes dialogue and exhausted Mini Escape retries.
Their raw diagnostics remain retained; they are not restart passes. The first
read-only-repository cache location was rejected by live testing and replaced
by the already writable private prefix.

The combined tree also passes a fresh native-only entry, Save/Load and two
restarts with 62 restored slots and zero palette
misses. First-map loader time was 3.556 seconds in this run. The incoming
combat provider and optional navigation diagnostics use separate paths. The
launch source closure includes the updated RTS authorization, with its controls
inactive for this route. The original constructor and file controls retain their
exact source identities. [Combined execution](palette-persistence-20261125/combined-acceptance01.json).
