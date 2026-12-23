# PE32 Register Backfill and Runtime/Legacy Classification (`nocd-40209ca7`)

This document records the static reverse-engineering register backfill and
explicit non-gameplay function classifications added to
`research/runtime/coverage/register.json` against the refreshed No-CD `Chaos.exe`
inventory (`research/runtime/pe32-live-parity-20261223/binary-nocd-20261223.json`,
SHA-256 `9df3bb87c04916e66b0e8644de2f027b75527c8602d920769fb770641ab15eac`,
source executable SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`).

## Scope and Validation Boundary

- **Accounting backfill only:** links already-recovered PE32 functions from
  `tools/verify-pe32-*.py`, `research/runtime/pe32-*.md`,
  `research/runtime/portable-campaign-task-methods.md`, and verified native PE32
  implementation files into new `recovered` register behaviors.
- **No existing behavior contracts modified:** existing `recorded`, `headless`,
  `live_observation`, and `live_equivalence` behaviors remain untouched so pinned
  `contract_sha256` digests and existing evidence freshness are preserved.
- **No live validation promotions:** every backfilled behavior uses
  `confidence: "provisional"`, `status.comparison: "none"`,
  `status.integration: "none"`, and `status.replacement: "none"`.
  Static byte verification and pure-native tests do not establish live
  equivalence or live replacement.

## Coverage Impact Summary

- **Total Ghidra-discovered functions (`binary-nocd-20261223.json`):** 6,871 (1,442,725 B)
- **Game-code region (`< 0x005974d0`, up through Mythos x86 ASM rasterizer `0x00597086`):** 3,575 functions (1,285,930 B)
- **Behavior-linked game-region functions:** 1,220 (604,161 B, 47.0%) -> **1,578 (871,011 B, 67.7%)** (+358 functions / +266,850 B)
- **Explicit `classifications`:** 0 -> **3,337 functions (189,060 B)**
- **Total accounted whole-image functions (behaviors + classifications):** 1,244 (18.1%) -> **4,939 / 6,871 (71.9%, 1,061,129 / 1,442,725 B = 73.6%)**

## 1. Backfilled PE32 Recovery Behaviors

| Behavior ID | Newly Linked Functions | Linked Code Bytes |
| --- | ---: | ---: |
| `AI.pe32-doors-traps-ai-formulas` | 46 | 67,394 |
| `AI.pe32-ai-mana-formulas` | 4 | 6,456 |
| `AI.pe32-campaign-task-methods` | 72 | 46,913 |
| `SP.pe32-spell-handlers` | 57 | 26,899 |
| `SP.pe32-provider-spell-matrix` | 12 | 4,333 |
| `CB.pe32-combat-and-speech-formulas` | 4 | 3,834 |
| `CB.pe32-creature-status-fsm` | 4 | 1,060 |
| `CB.pe32-los-projectile-and-terrain-blast` | 19 | 14,309 |
| `GP.pe32-artifact-object-dispatch` | 20 | 8,448 |
| `GP.pe32-evt-script-vm` | 22 | 40,006 |
| `GP.pe32-difficulty-research-progression` | 11 | 11,470 |
| `GP.pe32-quickbattle-mitems` | 10 | 9,182 |
| `WORLD.pe32-world-tick-order` | 16 | 5,776 |
| `MP.pe32-multiplayer-lockstep` | 12 | 6,747 |
| `AS.pe32-original-save-format` | 9 | 3,058 |
| `AU.pe32-music-cd-fmv` | 16 | 4,121 |
| `AU.pe32-sound-dispatch-table` | 4 | 741 |
| `RE.pe32-map-fow-lighting` | 4 | 949 |
| `RE.pe32-iso-projection-and-palette-lut` | 6 | 248 |
| `FX.pe32-vfx-particles-blood` | 10 | 4,906 |
| **Total** | **358** | **266,850** |

## 2. Explicit Function Classifications

Exact `.text` transition verified by disassembly at `0x00597086..0x005975d0` and
string/symbol inspection across `0x005974d0..0x005c4fff`:
- `0x00594508..0x005974cf`: Mythos Games hand-written x86 ASM rasterizer (kept in game-code region; mapped to `RS.*`/`RI.*`).
- `0x005974d0..0x005977cf`: PE32 IAT import jump thunks (`jmp dword ptr ds:[IAT]`).
- `0x005977d0..0x0059beff`: MicroQuill SmartHeap allocator (`SmartHeap Library`, `Out of memory...`).
- `0x0059bf00..0x005ba0ff`: Microsoft Visual C++ 6.0 CRT/stdlib (`LIBCMT`/`LIBCP`, PE `entry` at `0x0059e61f`, `___timet_from_ft`, `__amsg_exit`, `__CallSettingFrame`, iostreams/locale/string/math/stdio).
- `0x005ba100..0x005c4fff`: MSVC 6.0 C++ exception-handling unwind funclets / SEH cleanup stubs.

Additional hand-audited and string-evidenced classifications below `0x005974d0`
(strictly disjoint from all behavior-linked functions):
- `runtime_support` (`crt_static_init`): `0x004c02a0` (static `OwnerBrain` singleton ctor + `_atexit(0x4c0920)`) and `0x00406290` (`_atexit` Task-54 prototype dtor).
- `legacy_only` (`legacy_ui_ddraw`): `0x0056d540` & `0x0056d3b0` (2D UI scroll/slideshow slide animator + `IDirectSoundBuffer::SetPan` audited from `CScroll::Update` `0x4dac90` and RealmViewer `0x56da70`), plus string-evidenced Win32/DirectDraw/DirectSound 2D screen/dialog routines (`Interface\*`, `Grimoire.CPP`, `RealmView.cpp`, `speechbox.cfg`, `text\scrolls.txt`, DirectSound error strings).
- `legacy_only` (`directplay_mp`): string-evidenced DirectPlay lobby/session/buffer/error and `MultiplayerBattleSetup`/`NetLoad.cpp` routines.
- `legacy_only` (`legacy_sav`): legacy `Save\*.sav` file-dialog browser routines (`0x004aa6c0`, `0x004ab640`).

| Bucket | Category | Functions | Code Bytes |
| --- | --- | ---: | ---: |
| `iat_thunks` | `runtime_support` | 3 | 18 |
| `smartheap` | `runtime_support` | 108 | 14,413 |
| `msvc_crt` | `runtime_support` | 772 | 113,365 |
| `eh_unwind` | `runtime_support` | 2,389 | 27,941 |
| `crt_static_init` | `runtime_support` | 2 | 1,209 |
| `directplay_mp` | `legacy_only` | 32 | 10,510 |
| `legacy_ui_ddraw` | `legacy_only` | 29 | 21,020 |
| `legacy_sav` | `legacy_only` | 2 | 584 |
| **Total** | — | **3,337** | **189,060** |

## 3. Follow-Up Tightening: `>= 500 B` STL/Legacy Classifications, IAT Bindings, and `spell-effects` Dispatch Table

Follow-up static accounting pass tightening three register dimensions without
modifying any existing behavior contracts or claiming live promotions:

- **Additional `>= 500 B` explicit `classifications`:** +89 functions (+81,858 B) -> **3,426 total classifications** (`unclassified_functions` `>= 500 B` reduced from 152 to **63**; whole-image accounted functions **5,028 / 6,871 = 73.2%**):
  - `msvc_stl_templates` (`runtime_support`): 36 byte-verified MSVC 6.0 STL template instantiations (`std::_Tree::_Erase` 975 B clones, `std::_Tree::_Insert` 649 B clones, `std::vector::insert`/`operator=` clones, `std::deque::erase` 828 B clones, `std::use_facet` `0x480080`, `std::basic_string::assign` `0x4bd250`; 27,094 B).
  - `legacy_cfg_loaders` (`legacy_only`): 19 audited legacy Win32 INI/CFG/MAP/WZD/PLC loaders replaced by native `assets/` loaders (21,269 B).
  - `legacy_ui_ddraw` (`legacy_only`): 23 audited legacy Win32/DirectDraw/DirectSound 2D UI screens, Grimoire/SpeechBox/Scrollbar/FPS/Version/Mixer widgets, `0x470020` UI camera-cycle helper, and `0x5705e0` dead-code retail idle-audio helper (20,500 B).
  - `legacy_sav_mp` (`legacy_only`): 11 audited legacy mid-battle `.SAV` binary serialization, map-save, and DirectPlay `CreatureDump.txt` helpers (12,995 B).
- **Win32/DirectX/DLL `api_bindings`:** +55 static callsite bindings -> **65 / 190 IAT slots bound** (covering 100% of IAT imports directly invoked by behavior-linked functions, including `DDRAW.dll!DirectDrawCreate`, `DSOUND.dll!Ordinal_1`, `GDI32.dll`, `KERNEL32.dll`, `USER32.dll`, and `WINMM.dll`).
- **`spell-effects` dispatch table (`0x0048b0f0`):** linked all 29 previously empty configuration IDs (`27..103`) to their existing `SP.0xx` behaviors and `SP.pe32-spell-handlers` and marked `spell-effects` `complete: true` (**30 / 100** dispatch tables complete; `unmapped_dispatch_entries` reduced by 29).

## 4. `>= 1,000 B` Closeout (100% Accounted Across `Chaos.exe`)

Audited and resolved all 14 remaining unclassified `>= 1,000 B` functions (20,822 B)
so every function `>= 1,000 B` in `binary-nocd-20261223.json` (257 / 257 game-region
plus all CRT `>= 1,000 B`) is now accounted for in `register.json`:

- **5 new provisional `recovered` behaviors linking 6 already-documented `>= 1,000 B` functions (8,268 B):**
  - `PF.pe32-map-occupancy-placement`: `0x004f5230` (2,019 B) + `0x004f13f0` (1,182 B)
  - `FX.pe32-3d-trail-lines`: `0x004dfd00` (1,743 B, `Lines.spr` 3D trail/lightning rasterizer)
  - `RE.pe32-minimap-leaf-raster`: `0x00556380` (1,159 B, 2D minimap pixel leaf)
  - `AU.pe32-ambient-water-volume`: `0x004ff1d0` (1,130 B, ambient water audio volume from SM10 `nonWaterCount`)
  - `AI.pe32-whole-brain-reset`: `0x004156b0` (1,035 B, `OwnerBrain::Reset`)
- **8 new explicit `classifications` (12,554 B):**
  - `runtime_support` (1): `0x0042f480` (1,217 B, MSVC 6.0 `std::deque` erase/shift template)
  - `legacy_only` (5): `0x00477380` (2,334 B, Win32 `.DAT` temp-file extractor), `0x005548d0` (1,324 B) & `0x005553f0` (1,437 B, DirectDraw 2D minimap scanner init), `0x00593560` (1,310 B, `.SAV` wizard reader), `0x0052c160` (1,210 B, `.SAV` creature-pool reader)
  - `unused_candidate` (2): `0x00584ca0` (1,861 B) & `0x00585510` (1,861 B, zero-reference 16-bit DirectDraw RGB shade-LUT builders)
- **Updated whole-image totals:** **5,042 / 6,871 functions (73.4%, 1,163,809 / 1,442,725 B = 80.7%)**; remaining unclassified `>= 1,000 B`: **0 / 257**.

## 5. `500–999 B` Closeout (100% of All `>= 500 B` Functions Accounted)

Audited and resolved all 49 remaining unclassified `500–999 B` functions (33,190 B)
so every function `>= 500 B` in `binary-nocd-20261223.json` (660 / 660 whole-image,
614 / 614 game-region, 904,186 B) is now accounted for in `register.json`:

- **6 new provisional `recovered` behaviors linking 12 engine/documented `500–999 B` functions (8,006 B):**
  - `FX.pe32-3d-trail-dispatch`: `0x004e0480` (972 B) + `0x004df9a0` (864 B)
  - `PF.pe32-creature-cell-and-spawn-placement`: `0x0051f270` (825 B) + `0x00518140` (658 B) + `0x00520c70` (503 B)
  - `AI.pe32-owner-snapshot-and-army-setup`: `0x00428f80` (749 B) + `0x004661c0` (603 B) + `0x004665b0` (524 B)
  - `SP.pe32-cast-voxel-occupancy-check`: `0x0048a270` (709 B)
  - `AU.pe32-creature-motion-audio`: `0x00570e80` (523 B)
  - `RE.pe32-world-cell-producer-and-realm-state`: `0x004eadf0` (520 B) + `0x0054e7e0` (556 B)
- **37 new explicit `classifications` (25,184 B):**
  - `runtime_support` (6, 4,063 B): 2 MSVC 6.0 STL templates (`0x00472b30` `std::deque::push_back`, `0x004bcfb0` `std::basic_string` helper) + 4 CRT `_initterm` static singleton constructors (`0x004c16e0`, `0x004c1390`, `0x004d5830`, `0x0046f0b0`).
  - `legacy_only` (31, 21,121 B): 5 legacy `.DAT` archive helpers (`0x47a0e0`, `0x475e60`, `0x47c7d0`, `0x479700`, `0x480eb0`), 2 mid-battle `.SAV` binary serializers (`0x544350`, `0x544020`), 1 legacy `AS.persistence` stream helper (`0x4a2440`), and 23 legacy DirectDraw/2D UI/HUD/minimap/SpellBox/RealmViewer/menu/blitter routines.
- **Updated whole-image totals:** **5,091 / 6,871 functions (74.1%, 1,196,999 / 1,442,725 B = 83.0%)**; remaining unclassified `>= 500 B`: **0 / 660**.

## 6. `< 100 B` Obvious Runtime, Legacy, and Unreferenced Classifications

Classified **267** machine-verified `< 100 B` functions (10,917 B)
using strict byte-signature and call-graph proofs (leaving all ambiguous
gameplay getters, setters, and virtual methods unclassified: 676 remaining, 28,190 B):

- **`runtime_support`:** 172 functions (5,866 B) — MSVC 6.0 STL templates (`std::vector::~vector`, `std::_Tree::~_Tree`, `std::_Tree::iterator::_Inc/_Dec`, `std::_Tree::begin`, `std::_Tree/_list::_Buynode`, `std::list::erase/~list`, `std::vector::size/capacity`, `std::_Construct`, `std::pair`, scalar deleting destructors, trivial `<=36 B` SmartHeap free wrappers, `_atexit` registrars, and helpers invoked exclusively by `runtime_support`).
- **`legacy_only`:** 38 functions (1,691 B) — `< 100 B` helpers invoked exclusively by already-classified `legacy_only` functions (DirectPlay/2D UI/Grimoire/Minimap/`.SAV`/`.DAT`) with zero external data references.
- **`unused_candidate`:** 57 functions (3,360 B) — `< 100 B` functions with 0 direct calls/jumps in `.text` and 0 raw 4-byte pointer references anywhere in `Chaos.exe`.
- **Updated whole-image totals:** **5,358 / 6,871 functions (78.0%, 1,207,916 / 1,442,725 B = 83.7%)**; total classifications: **3,738**.

## 7. Final `>= 500 B` Legacy Classification Closeout

Classified the remaining 5 unaccounted `>= 500 B` functions (10,655 B) in
`research/runtime/coverage/register.json` as `legacy_only` after inspecting
their decompiled C/disassembly and caller/callee boundaries (no behavior
contracts modified and no live validation claims added):

| Address | Size | Category | Role & Boundary |
| --- | ---: | --- | --- |
| `0x004bd810` | 877 B | `legacy_only` | DirectX 6 SDK `GetDXVersion()` Win32 startup probe called by `WinMain` (`0x004e8d80`); queries `GetVersionExA` and loads `ddraw.dll`/`dinput.dll` via `LoadLibraryA`/`GetProcAddress` for `< 0x600` check; replaced by native OpenGL/Qt startup. |
| `0x004c3a40` | 5,437 B | `legacy_only` | Legacy 2D DirectDraw/Win32 `Grimoire::Load` screen initializer/asset loader (called by classified `0x004ca300`); loads `Interface\Grimoire\Grimoire.cfg`, `Icons.spr`, `PageTurns.spr`, 640x480/800x600 `ClosedBook.{JPG,BMP}`, and `Grimoiretooltips` with `MessageBoxA` error dialog; replaced by native Qt Grimoire widget. |
| `0x004c5520` | 1,258 B | `legacy_only` | Legacy 2D DirectDraw `Grimoire::DrawPage` renderer (called exclusively by classified `0x004c6910`, `0x004c6db0`, `0x004c72d0`); loads `Interface\Grimoire\%ix%i\C%cS%02i_P%c*.*` / `Generic%c%02i.*` page art and blits queued 16-byte page entries; replaced by native Qt Grimoire widget. |
| `0x00555990` | 1,128 B | `legacy_only` | Legacy DirectDraw 2D software `Minimap::UpdateAndDraw` blitter (called by classified `0x0046ec30`; profiled in `research/runtime/minimap-pixel-takeover.md`); computes rotated toroidal camera center, advances 5-frame blink/anim counters, locks 16-bit RGB555/RGB565 backbuffer (`0x0058b660`), and dispatches minimap pixel sub-passes (`0x00552550..0x00556380`); replaced by native OpenGL/Qt minimap. |
| `0x00572f30` | 1,955 B | `legacy_only` | Legacy DirectDraw 2D `SpeechBox::Render` overlay renderer (called by classified `0x004b50d0`, `0x005514a0`, `0x00578db0` and `0x00574730`; callee `0x005736e0` is `legacy_only`); projects speaker 3D world position (`0x004f80f0`), clamps to 640x480/800x600 HUD bounds, loads `Speechbox\%ix%i\Speech%ix%i_%i.jpg`, and draws bubble/text onto DirectDraw surface; replaced by native Qt/OpenGL HUD dialogue overlay. |

- **Updated whole-image totals:** **6,808 / 6,871 functions (99.08%, 1,432,838 / 1,442,725 B = 99.31%)**; total classifications: **4,902**; remaining unaccounted `>= 500 B`: **0 / 660** (63 remaining unaccounted functions overall, all in `100–249 B`, 9,887 B).

## 8. Final `100–249 B` Closeout & 100.00% Whole-Binary Accounting (`6,871 / 6,871`)

Following Batches R1 (`05de7f2ae`, 13 AI funcs / 2,032 B), R2 (`2b144e741`, 14 combat/spell funcs / 2,235 B), R3 (`1edcf4ae7`, 14 nav/world funcs / 2,357 B), and Slice 1F (`0x00570a90`), the final **21** unaccounted `100–249 B` functions (**3,035 B**) were closed by backfilling **19** verified helpers (**2,699 B**, `tools/verify-pe32-final-100b-helpers.py`) across `RS.json`, `RE.json`, `FX.json`, `AU.json`, and `GP.json`, and classifying the final **2** Win32/DirectDraw-only functions (**336 B**) as `legacy_only`:

| Address | Size | Category | Role & Boundary |
| --- | ---: | --- | --- |
| `0x00557370` | 225 B | `legacy_only` | Win32 `PeekMessageA`/`GetMessageA`/`TranslateMessage`/`DispatchMessageA` main event pump routing `MM_MCINOTIFY` (`0x3b9` -> `0x00482250`), idle frame render (`0x004e3e40`), and `screen->vtable[+0x10]`; replaced by native Qt/OpenGL event loop. |
| `0x00574730` | 111 B | `legacy_only` | Legacy DirectDraw 2D `SpeechBox::InitAndRender` wrapper allocating the `0x46`-byte `SpeechBox` struct, binding DirectDraw surface/font globals (`0x656680`/`0x6b0400`/`0x6a49e0`), and calling already-classified `legacy_only` `SpeechBox::Render` (`0x00572f30`); replaced by native Qt/OpenGL HUD dialogue overlay. |

- **Final whole-image accounting (`nocd-40209ca7`):** **6,871 / 6,871 functions (100.00%, 1,442,725 / 1,442,725 B = 100.00%)** accounted across behavior links and explicit classifications (`0` unaccounted functions remaining in any size band). Live paired `Chaos.exe` equivalence and live replacement remain separate milestones tracked per behavior.
