# Native asset access

Chunks 2 and 3 implement path resolution and owned read-only file handles for
installed loose assets using Qt Core and C++17. The public APIs in
`path_resolver.hpp` and `asset_file.hpp` use standard C++ types, allowing native
loaders to consume them without Qt types entering reconstructed algorithms.

The complete six-chunk read-only asset milestone is implemented. Run the
combined workflow from the repository root:

```bash
python3 tools/validate-native-assets.py
python3 tools/validate-native-assets.py --fixtures-only
```

The default runs raw installed-file comparison, decoded-WAV comparison, and
the Windows file API audit, retaining a summary and step logs under
`working/tests/native-assets/run-*/`. Each artifact-consuming runner verifies
originals before/after, including failure paths. It assumes existing clean and
No-CD working installations and the recorded original manifest; it does not
install, launch, or modify the game. The audit additionally requires objdump.
Fixture-only mode needs no game/original files and builds the combined audio
suite plus synthetic audit tests. A failing step stops the workflow and records
its exit status/log; a complete report requires every step to pass.

```bash
cmake -S assets -B working/build/assets
cmake --build working/build/assets --parallel 4
ctest --test-dir working/build/assets --output-on-failure
```

Requires Qt 6.8+ Core, CMake, and a C++17 compiler; tests/validation also require
Python 3. No Wine, display server,
application event loop, game installation, or original artifacts are needed for
the fixture tests. Test fixtures use QTemporaryDir and are removed on exit.

Call `PathResolver::create(installationRoot, windowsPrefixes)` and inspect its
`Result<PathResolver>` variant. Prefixes such as `C:\\MagicMayhem` explicitly
map that installation to the configured host root. `resolve(request)` returns
`Result<ResolvedAsset>` containing both the matched host spelling and canonical
target, or a structured `Error`. Paths do not grant access outside that root.
No file handles, buffers, or original-game pointer values are exposed.

Matching folds ASCII case component by component. Collisions fail even for an
exact spelling. Requests must use ASCII names, though host installation roots
can contain Unicode. Traversal, reserved names, unsupported absolute paths,
and escaping symlinks fail explicitly. Prefix configuration accepts trailing
and repeated separators but rejects dot/parent components and overlapping
prefixes. See the [complete contract](../research/formats/asset-file-interface.md).

Qt handles host path/name representation through QFileInfo. Checked C++
filesystem iteration, canonicalization, and metadata queries retain operating
system errors; directory enumeration must not silently turn permission or I/O
failures into `notFound`. No directory listings are cached.

Tests cover relative and aliased Windows paths, nested mixed-case names,
Unicode roots, missing paths, file/directory types, name rejection, collisions,
contained/escaping/broken/looped symlinks, current-directory independence,
fresh listings, diagnostics, and denied directory enumeration. Collision tests
skip on case-insensitive fixture filesystems; permission tests skip when the
process can enumerate a mode-000 directory. Symlink fixtures require a host
that permits creating links. Linux fixture validation is confirmed; other host
platforms and original-game path compatibility remain unvalidated. The root
must remain trusted and stable during resolution.

## Read-only handles

Create an `AssetStore` with the same root/prefix configuration, then call
`open(request)`. It returns `Result<std::unique_ptr<AssetFile>>`; inspect the
variant for an `Error` before taking ownership. Handles are noncopyable, have
independent positions, close on destruction, and can outlive the store.

`AssetFile` exposes `size()`, `position()`, absolute `seek(offset)`, and
`read(destination, capacity)`. Sizes/counts/offsets are signed 64-bit integers.
Size and position return `Result<std::int64_t>`; seek returns `Status` (a
`Result<std::monostate>`). Read returns `ReadResult` with a transferred count
and optional error. The caller owns the destination; the backend retains no
pointers. Negative counts/offsets, null nonempty destinations, and seeks past
EOF fail before changing position. Seeking to EOF and null zero-length reads
are allowed. Thread confinement applies to every handle.

`readExact` loops over successful short reads, preserving partial counts and
I/O errors. EOF before the requested count returns `unexpectedEof`. Failed
reads leave any transferred bytes in the caller's destination. `readWhole`
requires an explicit size limit, allocates an owned byte vector, seeks to zero,
and reads the entire reported size. It returns complete output or an error;
successful output remains valid after the file closes. Rejecting a limit occurs
before allocation/seek. The generic helpers work with any `AssetFile` backend.

The QFile backend uses binary ReadOnly/Unbuffered mode and caps each read at
64 KiB, so callers must handle short reads or use `readExact`. It performs no
text conversion, exposes no write operation, and caches no file size. On Linux,
Qt may report a denied open as generic OpenError; immediately captured errno
provides the permission/missing/resource category without parsing error text.
Unknown backend failures remain `ioError`. Non-Linux error mapping remains
unvalidated. Files must remain stable during normal use; this is not a snapshot.

`asset-file-io` verifies binary bytes (including NUL, CRLF, and high bytes),
positions, independent handles, empty files, EOF/partial exact reads, seek
bounds, size limits, multi-read files, source preservation, store/handle/buffer
lifetimes, permission-denied opens, and truncation without stale read-ahead.
A controlled `AssetFile` fixture checks repeated short reads, partial I/O
failure counts, premature EOF after a size query, and size/seek failures.
Allocation-limit rejection is checked, but actual memory exhaustion is not
forced. Real device failures and descriptor exhaustion are not induced.

## Raw installed-file comparison

Chunk 4 provides `mnm-asset-compare` and an installed-validation runner:

```bash
python3 tools/test-asset-files.py
```

The runner verifies the original manifest before/after (also on failures),
builds the assets targets, runs the five CTests, inventories all regular loose
files in `working/game-nocd`, and compares them against independent binary
reads of the same files. Alternating requests use mixed-case relative Windows
paths or mixed-case `C:\\MagicMayhem` paths through an explicit alias. It hashes
both inventories before/after the full run and fails on mutation or differences.
This checks interface fidelity; it does not certify clean-media provenance or
decode proprietary formats. No game is launched or hooked.

Use `--root DIRECTORY --reference-root REFERENCE_DIRECTORY` to compare a
different installation/reference pair. Their union of relative filenames is
compared, so either side's missing files cause failure. The runner rejects
symlinks and non-ASCII relative names rather than silently omitting them.
Fixture tests exercise the resolver's supported symlink behavior separately.
Treat installations as stable during comparison.

Evidence is generated under `working/tests/asset-files/run-*/`:

- `manifest.json`: requests paired with absolute host reference paths.
- `comparison.json`: per-asset sizes, first differing offset, SHA-256 hashes,
  seek counts, completion flags, input stability, and errors; aggregate counts.
- `report.json`: full-run input inventories, binary hash, validation scope,
  file/byte counts, and overall input stability.
- `original-before.log` / `original-after.log`: immutable-artifact checks.
- `comparison.stderr`: CLI failure diagnostics.

The comparison CLI also accepts a standalone JSON manifest, for example:

```json
[{"path":"sOuNdS\\Spell click.wav","reference":"/absolute/reference/Sounds/Spell click.wav"}]
```

```bash
working/build/assets/mnm-asset-compare --root working/game-nocd \
  --manifest working/tests/assets-manifest.json \
  --report working/tests/assets-comparison.json
```

`--prefix PREFIX` is repeatable. Omit `--report` for JSON on stdout. Reports
cannot overwrite the installation tree, manifest, or listed references. The
CLI does not independently invoke repository original-manifest verification;
use the runner for experiments consuming original artifacts.

References are read using binary `std::ifstream`, independently of AssetStore.
Sequential reads compare every byte in 32 KiB blocks and hash the interface's
output. A second pass seeks through every block in reverse order and compares
all bytes again, including short final blocks. It explicitly seeks to EOF and
checks the next read. Empty files also pass through the EOF check. Memory is
bounded by fixed-size byte buffers plus manifest/report metadata.

Exit codes: 0 means every pair is equal and stable; 1 means stable differences;
2 means errors, changed inputs, invalid configuration, or report-writing failure.
Completed rows report `equal`, `different`, or `changed`; failed rows report
`error` with structured category/operation/path/detail. First differing offsets
are zero-based and include the first missing byte for length mismatches; equal
rows use JSON null. Input stability is independent of whether interface bytes
match the source. Snapshot checks cannot detect a transient change fully
reverted between reads, and do not provide a transactional filesystem snapshot.

The Python comparison CTest verifies hashes against Python hashlib, equality,
binary and empty files, first differences across block boundaries, unequal
lengths, earliest differences with reverse reads, missing files/references,
ambiguous paths, invalid manifests, exit codes, and protected output paths.
Concurrent mutation is detected by implementation guards but is not forced in
fixture tests. See [recorded installed validation](../research/formats/asset-file-comparison.md).

Chunk 5 connects this interface to `audio::loadWave(AssetFile&)` and the offline
reconstructed static-upload pipeline. The audio build also runs these asset
tests; installed WAV checks retain independent Python PCM comparisons. See
[audio usage](../audio/README.md). Chunk 6 completes the combined workflow and
documentation review. The [Windows file API audit](../research/runtime/windows-file-api-audit.md)
records remaining writes, save lifecycle, profiles, enumeration/metadata,
path/drive policy, resources, and delegated loaders. This milestone does not
replace the game's full filesystem subsystem or remove Wine from live play.

## Native SPR loading

`mnm-sprite-loader` provides `loadSprite(AssetFile&, SpriteLimits)` and
`decodeSprite(bytes, SpriteLimits)` in `sprite_loader.hpp`. The public result
uses standard C++ types and owns its palettes, pixels, masks and frame metadata.
Version-4 SPR supports indexed byte pixels with embedded palettes,
or little-endian RGB565 words for palette-free sprites. Empty records remain
empty. Transparent runs have a separate mask, so opaque colour zero is preserved.

The loader validates file/frame/row extents, palette indices, run widths and
explicit aggregate input/decoded/work budgets. It uses the existing Qt-backed
AssetFile implementation, but decoding has no Qt or original-binary dependency.
Errors include a frame/byte location; input failures preserve asset diagnostics.

```bash
working/build/assets/mnm-sprite-inspect --root working/game-clean \
  --path 'Creatures\RedCap.spr' --frame 0
python3 tools/compare-mmsprite-binary.py \
  --native-inspector working/build/assets/mnm-sprite-inspect
```

The inspector closes input before emitting selected owned output as JSON; the
comparison runner validates all installed SPRs and selected original i386 draw/
conversion results with original-manifest checks before/after. The runner needs
the pinned external reader, known executable builds and a 32-bit compiler/runtime.
The new `sprite-loader` CTest uses generated fixtures only. See the
[contract, limits and evidence](../research/formats/spr-native-loading.md).

This rendering chunk decodes assets offline. Renderer integration, original
lighting/effects/palette construction, fonts, ANI and live replacement remain
separate work.

The following chunk now supplies a separate [native sprite renderer adapter
and preview](../research/runtime/native-sprite-rendering.md). It owns RGB565/mask
uploads and applies signed origins; the assets library remains independent of
the renderer and application widgets.


## Native ANI tables

`mnm-animation-loader` reads owned version-3/4/5 ANI header/offset/record data through
AssetFile; metadata and signed arguments are preserved without interpreting
unknown fields. Older records expand to 44-byte records with zero-filled absent
fields; the source version remains available. All installed ANI files are supported.
The native service has no dependency on the recovered player or application
widgets. See [layout, limits and installed byte evidence](../research/formats/ani-native-loading.md).

The separate [No-CD forward player](../research/runtime/animation-forward-contract.md)
recovers selected sprite/delay/repeat/jump/event/stop behavior through bounded
original-code comparisons. It has no asserted wall-clock rate or live replacement.

## Persistence and progression readers

`mnm-persistence-loader` exposes read-only owned loaders in `persistence.hpp`
for plaintext/packed CFG, RealmView configuration, region names, packed `.sav`,
decoded `.vas` and extracted realm state. The container codec supports raw,
RLE and LZSS data with checksums and limits. Save loaders parse the campaign
blocks and retain the unresolved world tail as opaque bytes.

See the [API policies, inspector and validation](../research/formats/persistence-native-loading.md).
These are offline readers; real save compatibility, writers, world restoration
and application integration remain unvalidated. Animation and audio loaders
remain separate services.

## WZD wizard definitions

`mnm-wizard-loader` exposes `decodeWizard`/`loadWizard` in `wizard.hpp` for
owned typed stats, AI weights, sparse starting spells/objects/magic items,
item flags and action records. Missing optional fields stay absent; exact source
bytes and unknown properties are retained. `mnm-wizard-inspect ROOT PATH.wzd`
prints all decoded values and the source hash as JSON.

See [WZD schema, policies and validation](../research/formats/wzd-native-loading.md).
All 101 installed files have offline reference comparisons. Original defaults,
resource binding and live gameplay application remain separate milestones.

## CUR cursor assets

`mnm-cursor-loader` exposes `decodeCursor`/`loadCursor` in `cursor.hpp` for
owned indexed 1/8-bpp cursor images, palettes, AND/XOR planes and per-image
hotspots. It retains every directory variant and does not flatten XOR operations
into alpha transparency. `mnm-cursor-inspect ROOT PATH.cur` prints image metadata
and palette/plane hashes as JSON.

See [CUR format, policies and validation](../research/formats/cur-native-loading.md).
All 20 installed files/22 images match the independent offline decoder.
Presentation, game-driven selection and live cursor integration remain separate.

## PCX indexed images

`mnm-pcx-loader` provides `decodePcx`/`loadPcx` in `pcx.hpp`: owned top-down
8-bit indices, a 256-entry RGB palette, dimensions and header metadata.
Version 5 RLE single-plane files are supported with bounded decoding.
`mnm-pcx-inspect ROOT PATH.pcx` reports metadata and pixel/palette hashes.
See [format, validation and remaining integration](../research/formats/pcx-native-loading.md).

## BMP RGB images

`mnm-bmp-loader` provides `decodeBmp`/`loadBmp` in `bmp.hpp`: owned top-down
RGB pixels from core/information headers, indexed and direct uncompressed
rows, 16/32-bit RGB masks, and bottom-up RLE4/RLE8.
Both source orientations and padded rows are handled with bounded decoding.
`mnm-bmp-inspect ROOT PATH.bmp` reports metadata and a complete RGB hash.
See [format, validation and remaining integration](../research/formats/bmp-native-loading.md).

## JPEG RGB images

`mnm-jpeg-loader` provides `decodeJpeg`/`loadJpeg` in `jpeg.hpp`: owned,
tightly packed RGB pixels using Qt's JPEG codec behind standard-library types.
Input, dimensions, exported RGB and codec images have explicit limits.
Codec readiness checks the explicitly selected JPEG handler, avoiding unrelated
format enumeration on first use. See the [native hotspot review](../research/runtime/native-render-hotspots-20261113.md)
for the current discovery/error/pixel controls.
EXIF orientation and ICC color transforms are not applied.
`mnm-jpeg-inspect ROOT PATH.jpg` reports dimensions and a complete RGB hash.
Qt Gui/JPEG support is required; comparison tests also require Python Pillow.
See [policies, validation and remaining integration](../research/formats/jpeg-native-loading.md).

## MPS map placements

`mnm-mps-loader` provides `decodeMps`/`loadMps` in `mps.hpp`: owned version-1
placement lists with x/y/z, numeric/named kinds and six preserved parameters.
The original reader confirms 40-byte records; the header size word is metadata.
`mnm-mps-inspect ROOT PATH.mps` reports every field as JSON.
See [layout, original evidence and validation](../research/formats/mps-native-loading.md).
Kind 6 and complete per-kind meanings remain unrecovered; no world application.

## EVT event areas

`mnm-evt-loader` provides `decodeEvt`/`loadEvt` in `evt.hpp`: owned version-1
event areas with two signed coordinate triples and all 48 raw name bytes.
The original reader/writer confirms 72-byte records and the separate size word.
`mnm-evt-inspect ROOT PATH.evt` reports every field as JSON; name display uses
Latin-1 while raw hex preserves all bytes. No trigger execution or transforms.
See [layout, original evidence and validation](../research/formats/evt-native-loading.md).

## TAG sprite-name tables

`mnm-tag-loader` provides `decodeTag`/`loadTag` in `tag.hpp`: owned headerless
12-byte records with eight raw name bytes and a DWORD occurrence index.
Every installed table matches its companion SPR frame order.
`mnm-tag-inspect ROOT PATH.tag` reports names, full raw hex and indices as JSON.
No original TAG reader or runtime use is established; lookup is a consumer boundary.
See [layout, correlation and validation](../research/formats/tag-native-loading.md).

## FP Realm Viewer flag paths

`mnm-fp-loader` provides `decodeFp`/`loadFp` in `fp.hpp`: owned version-2
116-byte metadata and flat x/y payloads with preserved eight-slot path ranges
and four flag positions. Active ranges and allocations are bounded.
`mnm-fp-inspect ROOT PATH.FP` reports all header words and points as JSON.
No flag allocation, movement, drawing or live UI integration is supplied.
See [layout, original evidence and validation](../research/formats/fp-native-loading.md).

## SFT fonts

`mnm-sft-loader` provides `decodeSft`/`loadSft` and raw-byte `sftGlyphIndex`
in `sft.hpp`: owned version-3 palettes, glyph bitmaps and row contour profiles.
The private frame decoder is shared with SPR; native font input is Qt-independent.
`mnm-sft-inspect ROOT PATH.sft [ATLAS.png]` emits complete JSON and an optional
transparent diagnostic atlas. Original text spacing and UI font use are separate.
See [layout and validation](../research/formats/sft-native-loading.md).

## NOD navigation input

`mnm-nod-loader` provides `decodeNod`/`loadNod` in `nod.hpp`: owned version-1
node positions, 18 packed connection slots per node, opaque metadata/tail words
and trailer. `mnm-nod-inspect ROOT PATH.nod` reports every field as JSON.
No section transforms, graph assembly or pathfinding integration are supplied.
See [layout and validation](../research/formats/nod-native-loading.md).

## TXT and WBT input

`mnm-text-loader` provides `decodeText`/`loadText` and typed
`decodeScrollText`/`loadScrollText` in `text.hpp`; `wbt.hpp` adds
`decodeWbt`/`loadWbt` for the installed automation-command subset.
Output owns exact bytes, line terminators and parsed values. WBT statements
are never executed. `mnm-text-inspect ROOT PATH [text|scrolls|wbt]` emits JSON.
See [syntax, limits and validation](../research/formats/txt-wbt-native-loading.md).

## DAT AI input

`mnm-dat-loader` provides `decodeBrainDat`/`loadBrainDat` and
`decodeExperienceDat`/`loadExperienceDat` in `dat.hpp`. Explicit schema selection
loads owned model/layer/state/matrix records or experience vectors/parameters,
with all numeric DWORD bits preserved and bounded counts/storage.
`mnm-dat-inspect brain|experience ROOT PATH.dat` emits complete JSON.
Training, inference and live gameplay use remain separate.
See [layout and validation](../research/formats/dat-native-loading.md).

## Legacy ANI and SPR

ANI loading accepts source versions 3/4/5 and normalizes 28-/36-byte old records
into the existing 44-byte representation with zero-filled absent fields.
SPR loading accepts v4 and single-palette v2, including the shorter file/frame
headers and an owned optional `legacyPaletteWord`. All installed ANI/SPR files
are supported; original runtime integration remains separate.
See [legacy schemas and validation](../research/formats/legacy-ani-spr-loading.md).

## Saved battle/world structures

`save_world.hpp` adds explicit `decodeWorldState`/`loadWorldState` and
`decodeSavedWorld`: owned raw bytes and named nested ranges for maps, creature,
missile/effect pools and optional state. The persistence inspector adds `world`,
`sav-world` and `vas-world` types; existing envelope inspection remains available.
This structural reader does not restore resources, pointers or simulation state.
See [grammar, validation and limits](../research/formats/save-world-native-loading.md).


The 2026-10-25 [native BMP extension](../research/runtime/rendering-twentyfifth-ten-20261025.md)
adds ten scoped input domains to the existing decoder: indexed1/4/8, RGB555,
BGRX32, 16/32-bit masks, RLE4/8 and the core header. ResourceManager and the
renderer consume the same owned RGB result; no additional loader path is needed.
These native policies expand support beyond the observed installed24-bit set.

## Scenario scripts, realm diplomacy and MPS/EVT cross-checks

`mnm-scenario-script-loader` provides `decodeScenarioScript`/`loadScenarioScript`,
`decodeRealmScenarioCatalog`/`loadRealmScenarioCatalog`,
`collectScenarioLocationRefs`, `validateScenarioDependencies`,
`crossCheckScenarioLocations`, `classifyMpsPlacement`, and `summarizeMpsAsset`
in `scenario_script.hpp`. It parses all 60 installed `*Script*.CFG` files
(4,055 `[EVENT_N]` sections across all 9 event types, including multi-line
speech/comment continuations and structured diagnostics for shipped typos),
extracts realm army diplomacy matrices and deploy offsets from the 4 realm
`.cfg` catalogs (85 regions, 203 army rows), and classifies decoded MPS records
including kind 6 (`place_of_power`). `mnm-scenario-inspect script|realm|inventory`
emits deterministic JSON without executing scripts or modifying runtime state.
See [format spec and installed corpus inventory](../research/formats/scenario-scripts-and-triggers.md).
