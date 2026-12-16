# Static PE32 Recovery: Original 1998 `.SAV` Campaign & Battle Save Semantics (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Companion structural specs:** `research/formats/save-game.md`, `research/runtime/save-world-serialization.md`
- **Verification & offline `.sav` parser tool:** `tools/verify-pe32-original-save.py`
- **Automated tests:** `tests/test-pe32-original-save.py`
- **Native loader cross-reference:** `assets/save_campaign.cpp`, `game/persistence/campaign_import.cpp`
- **Scope & evidence status:** **Static PE32 disassembly and offline `.sav` container/block verification only.** This document closes the remaining unnamed-block semantic gaps left open in `research/formats/save-game.md` and does **not** claim `live_equivalence` or `live_replacement`.

## 1. Outer Container & No-CD Remainder-Byte Quirk (`0x004a1c00`)

Original saves live at `Save\<stem>.sav` (staged via unpacked `Save\__temp.vas` at `0x005e4154`). The outer container shares the 20-byte header layout of encrypted `.CFG` files:

| Offset | Bytes | Field |
| --- | ---: | --- |
| `0x00` | 4 | PRNG seed (`GetTickCount() ^ 0x5a2387c3` on write) |
| `0x04` | 4 | Decoded byte length |
| `0x08` | 4 | Packed-payload alternating XOR/add checksum |
| `0x0c` | 4 | Decoded-payload alternating XOR/add checksum |
| `0x10` | 4 | Compression mode (`0 = raw`, `1 = RLE`, `2 = LZSS`) |
| `0x14` | var | Payload |

- **No-CD remainder-byte quirk (`0x004a1c90..0x004a1caf`):** After XORing every complete 32-bit DWORD (`4..len`) with `CipherGenerator(seed)`, the remainder loop (`rem = (len - 4) % 4`) executes `mov al, [esi]; xor al, cl; mov [esi], al; dec edi; jnz loop` **without incrementing `esi`**. Thus `buf[off]` is XORed `rem` times with successive low bytes of the PRNG stream while trailing bytes `buf[off+1..]` remain untouched.

---

## 2. Complete Ordered Block Layout & Newly Recovered Semantics (`0x004ea3c0..0x004ea860`)

| Sequence / Offset | Size | PE32 Global / Serializer | Recovered Semantic Meaning |
| --- | ---: | --- | --- |
| `0x00` | `0x0c` | Stack header (`0x004ea3c0`) | Magic `'SAV\0'`, version `20` (`0x14`, strictly checked at `0x004ea3db`), byte-accounting DWORD (non-exact; never use for framing) |
| `0x0c` | `0x200` | `0x006ddd58` (`0x004ea3e6`) | Two 256-byte NUL-terminated strings: **`+0x000` (`0x006ddd58`) = realm `.CFG` path** (e.g. `realms\Celtic\Celtic.CFG`), **`+0x100` (`0x006dde58`) = current realm name** (e.g. `Celtic`) |
| `0x20c` | `W` | `0x0065b250` (`0x00594290`/`0x005942d0`) | 80 variable wizard records (`0x14a` prefix + `entryCount*20` start objects + `10*100` records + `listHeader[3]` + `listCount*4` unlocked spells + `extFlag` + optional `0x57c` Grimoire) |
| `0x20c + W` | `0x13dc` | `0x00659e51` (`0x0054e720`) | Packed realm state (wizard locations, region owners, realm progression) |
| Next | `0x16c` | `0x006f2aa0` (`0x00577610`) | SpellBox controller: `3` talisman counts + `63` (`3*21`) talisman slots + `25` shelf slots |
| Next | `0x18` | `0x00689910` (`0x004ea440`) | 6 global DWORDs (see §3) |
| Next | `0x3268` | `0x006f37f8` (`0x0056d200`/`0x0056d270`) | **Campaign `ScriptState`:** `200 * 0x40` character roster + `60` campaign flags + `44` region-completion flags (see §4) |
| Next | `4` | `0x006e2034` (`0x004ea46b`) | **`g_campaignMaxPossibleXP_x4`** (`+= maxRegionXP * 4` at `0x0047458b`; `CalcCampaignRating` quarter-threshold = `val >> 2`) |
| Next | `4` | `0x006e2038` (`0x004ea482`) | **`g_campaignWeightedEarnedXP`** (`+= earnedXP * (difficulty + 1)` at `0x00474587..0x0047459a`) |
| Next | `4` | Stack marker (`0x004ea498`) | **`0x17` (`23`)** when active battle world (`0x006c54dc != 0`) follows; **`0x00`** for campaign-only saves |
| If `0x17` | `0x18` | `0x00656620` (`0x004ea4b5`) | 6 active-battle header DWORDs starting with **`g_currentRegionId` (`0x00656620`)** and **`g_battlePrngSeed` (`0x00656624`)** |
| If `0x17` | var | `0x006cbb78` (`0x004713a0`/`0x00471af0`) | Full serialized battle world (`assets/save_world.cpp`) |

---

## 3. Global Block (`0x00689910`, `0x18` Bytes, Init at `0x004bf7a0`)

| Offset | VA | Role | Observed Campaign Value |
| --- | --- | --- | --- |
| `+0x00` | `0x00689910` | Counter incremented at `0x004b543f` | `0` |
| `+0x04` | `0x00689914` | SpellBox active slot / state (`-1` when closed at `0x00577219`) | `0` |
| `+0x08` | `0x00689918` | Mission / UI counter incremented at `0x00551ab6` | `0` |
| `+0x0c` | `0x0068991c` | Scenario/mode flag (`0` = campaign) | `0` |
| `+0x10` | `0x00689920` | **`g_gameMode`** (`1`/`2` = multiplayer/skirmish bypassing AI randomness at `0x004239ff`; **`5` = single-player campaign**) | `5` |
| `+0x14` | `0x00689924` | **`g_difficulty`** (`0` Initiate, `1` Apprentice, `2` Adept, `3` Wizard) | `1` |

---

## 4. Campaign `ScriptState` Block (`0x006f37f8`, `0x3268 = 12,904` Bytes)

Serialized verbatim by `WriteScriptState (0x0056d200)` and `ReadScriptState (0x0056d270)`:

1. **`200 * 0x40` (`0x3200 = 12,800` bytes) at `*0x006f37f8` — Campaign Character Roster:**
   Initialized by `InitCampaignChars (0x0056cf00)`. Each 64-byte slot holds:
   - `+0x00` (`u32`): `valid` (`1` = populated, `0` = empty)
   - `+0x04` (`char[32]`): NUL-terminated character name (e.g., `Cornelius`, `Hermes`, `Camulos`, `Redcap1_1`)
   - `+0x24` (`i32`): `campaignStatus` (`1 = ALIVE_IN_BATTLE`, `2 = DEAD_IN_BATTLE`, `3 = ALIVE_IN_CAMPAIGN`, `4 = EXITED_FROM_BATTLE`, `5 = DEAD_IN_CAMPAIGN`)
   - `+0x28` (`i32`): live `creatureId` (`-1` when not deployed in battle)
   - `+0x2c..+0x3f` (`5 * u32`): zero-initialized auxiliary fields
2. **`0x3c` (`60` bytes) at `0x006f3808` (`this + 0x10`) — Campaign EVT Boolean Flags (`0..59`):**
   Directly read by `FlagSet`/`FlagClear` (`0x00565629..0x00565655`) and mutated by `FLAG` events (`0x00566def..0x00566e1b`).
3. **`0x2c` (`44` bytes) at `0x006f3844` (`this + 0x4c`) — Campaign Region-Completion Flags (`0..43`):**
   Directly read by `RegionComplete`/`RegionIncomplete` (`0x00565655..0x00565687`) and written by **`MarkRegionComplete (0x0056d160..0x0056d1fd)`** using `g_currentRegionId (0x00656620)` plus a realm offset determined by case-sensitive `strcmp` on `0x006dde58`:
   - `"greek"` (`0x005e1930`) → **`regionId + 8`**
   - `"medieval"` (`0x005e1924`) → **`regionId + 20`** (`0x14`)
   - otherwise (`"Celtic"`) → **`regionId + 0`**

---

## 5. Offline Verification Against Real `Chaos.exe` `.sav` Files

Running `tools/verify-pe32-original-save.py` offline against two real `Chaos.exe`-generated saves (`forest-post-load-presentation.sav`, `366,304 → 2,555,453 B` LZSS mode 2; `forest-combat-particles.sav`, `366,242 → 2,554,935 B` LZSS mode 2) confirmed every recovered field boundary:
- Header `SAV\0`, version `20`, paths `'realms\\Celtic\\Celtic.CFG'` + `'Celtic'`.
- Active wizard `0 = 'Cornelius'` (`3` unlocked spells in `30`-slot list, Grimoire extension present).
- `globals (0x00689910) = (0, 0, 0, 0, 5, 1)` (`g_gameMode = 5`, `g_difficulty = 1`).
- `ScriptState`: `32` active campaign character records (`Cornelius`, `Hermes`, `Camulos`, `Redcap1_1`, ...), `flags60 = []`, `regions44 = []`.
- Rating accumulators `0x006e2034 = 0`, `0x006e2038 = 0`, `world_marker = 0x17`, `world_globals = (1, 43309901, 0, 1, 1, 0)` (`g_currentRegionId = 1`).
