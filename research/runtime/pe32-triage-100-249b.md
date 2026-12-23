# PE32 Static Triage — `100–249 B` Band (`nocd-40209ca7`)

This document records the complete static disassembly and call-graph triage of
all **462** previously unaccounted `100–249 B` functions (**78,173 B**) in the
No-CD `Chaos.exe` inventory
(`research/runtime/pe32-live-parity-20261223/binary-nocd-20261223.json`, SHA-256
`9df3bb87c04916e66b0e8644de2f027b75527c8602d920769fb770641ab15eac`, executable
SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
following the 100% closeout of all functions `>= 250 B` (`b72d44788`).

## 1. Executive Summary & Accounting Totals

Every one of the **462** unaccounted `100–249 B` functions (**78,173 B**) was
audited via `binary-nocd-20261223.json` call/data flows, `.rdata`/`.data`
string and vtable scans, `objdump -d -M intel` disassembly of `Chaos.exe`,
and cross-checks against native `game/`, `apps/`, `audio/`, `reconstruction/`,
and `research/runtime/`:

| Triage Category | Functions | Code Bytes | Share (Funcs / Bytes) | Register Action |
| --- | ---: | ---: | ---: | --- |
| **Already implemented in native (`game/` / `apps/`)** | **7** | **1,079 B** | 1.5% / 1.4% | Backfilled into 4 provisional `recovered` behaviors (`AI`, `CB`, `SP`, `GP`) |
| **Priority 1 — Actionable gameplay / spell / EVT / AI / audio micro-rules** | **18** | **3,080 B** | 3.9% / 3.9% | Kept unlinked as high-signal recovery targets (documented below) |
| **Priority 2 — Documented / mirrored active helpers** | **61** | **9,551 B** | 13.2% / 12.2% | Kept unlinked pending scoped review/backfill (documented below) |
| **Non-gameplay noise (`runtime_support`)** | **158** | **28,229 B** | 34.2% / 36.1% | Explicitly classified in `register.json` |
| **Non-gameplay noise (`legacy_only`)** | **179** | **30,019 B** | 38.7% / 38.4% | Explicitly classified in `register.json` |
| **Non-gameplay noise (`unused_candidate`)** | **39** | **6,215 B** | 8.4% / 8.0% | Explicitly classified in `register.json` |
| **Total triaged (`100–249 B`)** | **462** | **78,173 B** | **100.0% / 100.0%** | **383 accounted (7 backfilled + 376 classified); 79 active gameplay/helper targets left (`12,631 B`)** |

Post-pass accounting impact on `nocd-40209ca7`:
- **`100–249 B` whole image:** `960 / 1039` functions (**92.4%**), `161,782 / 174,413 B` (**92.8%**).
- **`100–249 B` game-code region (`< 0x005974d0`):** `720 / 799` functions (**90.1%**), `123,608 / 136,239 B` (**90.7%**).
- **Whole image (`6,871` functions / `1,442,725 B`):** `6,116 / 6,871` functions (**89.0%**), `1,401,904 / 1,442,725 B` (**97.2%**).
- **Game-code region (`3,575` functions / `1,285,930 B`):** `2,820 / 3,575` functions (**78.9%**), `1,245,109 / 1,285,930 B` (**96.8%**).

> **Scope note:** This pass performs static disassembly triage, non-gameplay
> classification, and provisional backfill of 7 already-implemented helpers
> only. No existing behavior contracts were modified, and no `live_equivalence`
> or `live_replacement` claims are introduced.

---

## 2. Priority-1 Actionable Gameplay / Spell / EVT / AI / Audio Micro-Rules (18 Functions, 3,080 B)

### 2.1 Spells & World Effects (6 Functions, 1,246 B)

| Entry VA | Size | Callers | Disassembly-Verified PE32 Behavior |
| --- | ---: | --- | --- |
| `0x00521580` | 238 B | `0x00492de0` (Tornado full vortex) | **`Creature::EnterTornadoAirborneState`:** Hermes (`species == 27`) vanishes (`0x50ab30`); skips dead (`+0x5f0 == 8`); clears movement/combat flags (`+0xb8b`, `+0xde3`, `+0x962/3`, `+0x722/3`, `+0x164`); decrements melee (`0xa`) / ranged (`0x14`) target attacker count `+0x668`; enters action state **`0x0f` (15)** via `0x50aa30(0xf)`. |
| `0x00493e20` | 249 B | `0x00494ab0` (`0x4954a8`) | **Spell-vs-`EffectType 0x1a` (26) counter-interaction:** Walks cell (or `z+1` above full block) effect list for `type == 0x1a`, subtracts `[0x6bde8d]` from remaining lifetime `+0x1d2`, and resets animation via `0x464cb0`. |
| `0x00543f30` | 231 B | `0x004ec8b0` (`0x4ec975`, terrain collapse) | **`WorldObject::ConvertToFallingEffect3D`:** Spawns **`EffectType 0x3d` (61)** at `(x*32+16, y*32+16, z*16)` copying `+0x2a/+0x6a/+0x6e/+0x72/+0x76` via `0x493f20`, then destroys the static `WorldObject` (`0x543c60`). |
| `0x00493010` | 170 B | `0x00492de0`, `0x004970e0` | **Vertical multi-tile effect sway:** 8-phase sinusoidal sway (`table_5dfed4 * table_5dfefc`) applied to sub-effect `subX`/`subY`. |
| `0x004937c0` | 240 B | `0x0048b0f0` | **`Effect::StepUpOneZCell`:** Unlinks (`0x488330`), increments `z` (`< mapZ`), updates `subZ = z*16`, refreshes cell/`TerrainDef`, relinks. |
| `0x004882b0` | 118 B | `0x0048b0f0`, `0x00494ab0` | **`Effect::LinkToMapCell`:** Appends effect index to `cell+2`/`effect+0x1a0` singly-linked list and clears `cell+8` bit `0x80`. |

### 2.2 EVT Script VM & Traps (5 Functions, 997 B — Implemented via `GP.pe32-evt-traps-group2-100b`)

| Entry VA | Size | Callers | Disassembly-Verified PE32 Behavior |
| --- | ---: | --- | --- |
| `0x0056b690` | 242 B | `0x005654e0` (`CheckEventConditions`) | **`EventManager::IsPointInNamedRegion`:** Matches `0x48`-byte named region boxes (`[0x6cbb52]`) with toroidal X/Y wrap (`min > max`) and Z bounds. Implemented in `game/simulation/pe32_evt_vm.{hpp,cpp}` (`pe32EvtIsPointInNamedRegion`) and wired into `ScenarioAreaBox::contains`. |
| `0x0056bea0` | 233 B | `0x005654e0` (`CheckEventConditions`) | **`EventManager::ArmyHasSpellCount`:** Scans all alive creatures (`+0x178 != 0`) of named army across 42 inventory/spellbook slots (`+0x14 != 0 && id == target`) for `count > 0 && count >= minCount`. Implemented in `game/simulation/pe32_evt_vm.{hpp,cpp}` (`pe32EvtArmyHasSpellCount`) and wired into `ScenarioRunner` `PossessingArmy` + `ArtefactNumber`. |
| `0x0056c1b0` | 181 B | `0x004fdc97` | **Tutorial / command restriction gate:** Checks active `ScriptEvent`s (`type==2, state==1, +0x470 != 0`) across 7 restriction kinds (jump table `0x56c268`) matching `+0x474`/`+0x478`. Implemented in `game/simulation/pe32_evt_vm.{hpp,cpp}` (`pe32EvtIsInterfaceCommandRestricted`) and wired into `ScenarioRunner`, `CampaignMissionSession`, and `EncounterScene::cast*`. |
| `0x00568100` | 240 B | `0x00568266` | **`EventManager::ProcessTriggerType10`:** Scans `0x47c`-byte `ScriptEvent`s for trigger type `0x0a`, evaluates `0x565180` + `0x5654e0`, and dispatches `0x564d60`/`0x568290` (skip-chain `[+0x24]!=0`) or `0x566d80` (normal chain). Implemented in `game/simulation/pe32_evt_vm.{hpp,cpp}` (`pe32EvtProcessTriggerType10`) and wired into `ScenarioRunner::processDialogueChain` / `CampaignMissionSession::acknowledgeDialogueAndChain`. |
| `0x004f2eb0` | 101 B | `0x00569c80` (EVT trap) | **`Map::RemoveAnimatedTile`:** Unlinks `MapCell*` from `[edi+0x7e8]` list, clears `cell+0xa` bit `0x08`, calls `0x4eb710`. Implemented in `game/simulation/pe32_doors_traps_ai.{hpp,cpp}` (`pe32MapRemoveAnimatedTile`) and wired into `CampaignMissionSession::applyTerrainTrap`. |

### 2.3 AI, Wizard & Audio Micro-Rules (7 Functions, 837 B) — Implemented & Accounted

All 7 functions below are implemented in pure-native `game/simulation/` and `audio/`
(with native wiring in `apps/native-encounter/` and `apps/qt-shell/`), byte-anchor
verified by `tools/verify-pe32-ai-wizard-audio-micro-rules.py`, and registered under
`AI.pe32-ai-task-micro-rules-100b`, `GP.pe32-wizard-unique-active-spells-100b`,
`AU.pe32-special-order-sound-100b`, and `WORLD.pe32-find-first-object-of-type-100b`:

| Entry VA | Size | Callers | Disassembly-Verified PE32 Behavior |
| --- | ---: | --- | --- |
| `0x0040a600` | 164 B | `0x00423590` (AI task queue) | **AI task abandonment probability test:** Evaluates `pow((((+0x2f+1)/(+0x33+1)) * (+0x2b + 0.001)) / ((wiz[+0x922]/(wiz[+0x926]+1)) + 0.001), (now - +0xc)/(+0x10 - +0xc)) < 0.001f`. |
| `0x0043ef20` | 123 B | vtable `0x005c5928` | **AI Task execute (attack):** Checks target visibility `[target+owner*4+0x24]` & alive, calls `0x50ad10`, returns `50 + (R250(0x6a29d8) & 0x7fffffff) % 100` (AI PRNG `0x6a29d8`, not sim PRNG `0x6e1ac8`). |
| `0x0043fed0` | 120 B | vtable `0x005c5960` | **AI Task execute (move):** Calls `0x50fae0` if idle (`0x51e470 == 0`), returns `+0x16b + int(0x40b3f0(species_stat))`. |
| `0x0040a860` | 110 B | `0x0043c66c` | **AI sole-wizard group check:** Returns `1` iff observation group has count `1` and species in `{0, 24, 25, 26}`. |
| `0x00509dd0` | 114 B | `0x005097b0` | **`Wizard::CountUniqueActiveSpellsPlusBase`:** Deduplicates active spell IDs across all 42 spellbook slots (`+0x17c`, stride `0x18`), adds `[+0x56c]`, caps at `26` (`0x1a`). |
| `0x00570e10` | 105 B | `0x004fe2b2` | **Player-owned special order sound:** Plays `284` (`0x11c`, `'Hero ok'`) for species `5` (Hero) and **`263` (`0x107`, `'Faun OK'`) for species `19` (Faun)** (now wired in `audio/sound_catalog.{hpp,cpp}` and `apps/qt-shell/pure_native_battle_{audio,input}.cpp`). |
| `0x0056bf90` | 101 B | `0x00440c3d`, `0x004469cc` | **`WorldObjectManager::FindFirstObjectOfType`:** Scans `0x6b1248` (`0x544d60`) for `obj+0x2a == type` and returns `(x, y, z)`. |

---

## 3. Backfilled Already-Implemented Helpers (7 Functions, 1,079 B)

| Behavior ID | Functions | Native Implementation |
| --- | --- | --- |
| `AI.pe32-spell-ai-helpers-100b` | `0x00448f70` (175 B), `0x00522610` (118 B) | `game/simulation/pe32_spell_ai_scoring.hpp`, `apps/native-encounter/strategic_ai_wizard_tactics.cpp`, `apps/native-encounter/strategic_ai_wizard_offense.cpp` |
| `CB.pe32-combat-los-helpers-100b` | `0x0050efc0` (207 B), `0x00513c20` (159 B) | `game/simulation/pe32_los_projectile.hpp`, `apps/native-encounter/combat.cpp`, `apps/command-session/native_providers.cpp` |
| `SP.pe32-spell-aura-helpers-100b` | `0x0051fb30` (111 B), `0x0052b230` (173 B) | `game/simulation/pe32_spell_handlers.hpp`, `apps/native-encounter/spell_catalog_effects.cpp` |
| `GP.pe32-realm-arena-setup-100b` | `0x005926f0` (136 B) | `apps/native-encounter/realm_battle_arena_setup.cpp` |

---

## 4. Priority-2 Documented / Mirrored Active Helpers (61 Functions, 9,551 B)

Kept unlinked pending scoped review/backfill:

- **AI Brain, Strategic Planner & Owner Knowledge (13) (2,032 B):** `0x00407b10`, `0x0040ac70`, `0x0040f910`, `0x004149f0`, `0x00415220`, `0x00415550`, `0x00416b80`, `0x00416ca0`, `0x00418a90`, `0x00418cd0`, `0x004297f0`, `0x0043ff90`, `0x0044d970`
- **Creature Combat, Orders, Execution & Spells (18) (2,841 B):** `0x00465370`, `0x00507c20`, `0x00509ad0`, `0x0050af10`, `0x0050cc10`, `0x005141e0`, `0x00517820`, `0x0051d570`, `0x0051e6c0`, `0x00522250`, `0x005240b0`, `0x0052b2e0`, `0x0052d110`, `0x0056c650`, `0x0056cfe0`, `0x00574390`, `0x00590310`, `0x00593b10`
- **Pathfinding, Navigation, Mapgen & World Setup (16) (2,661 B):** `0x00465570`, `0x00483f80`, `0x004a0d70`, `0x004e1110`, `0x004ead30`, `0x004ef5e0`, `0x004f45b0`, `0x004f5a40`, `0x005318e0`, `0x00531980`, `0x00533250`, `0x00534310`, `0x0053aa30`, `0x00543de0`, `0x00544e00`, `0x0055a4c0`
- **World-Cell Rendering & Particle/VFX Producers (10) (1,355 B):** `0x0049bd20`, `0x004e0f50`, `0x00505aa0`, `0x0051faa0`, `0x00520540`, `0x0052b0c0`, `0x00534640`, `0x00546030`, `0x00555e20`, `0x0057d560`
- **Creature Combat/Order Audio Wrappers (4) (662 B):** `0x00570480`, `0x00570510`, `0x00570a90`, `0x00570da0`

---

## 5. Classified Non-Gameplay Noise (376 Functions, 64,463 B)

All 376 entries below are explicitly recorded in `research/runtime/coverage/register.json` under `classifications` with `build: "nocd-40209ca7"`:

### 5.1 `runtime_support` (158 Functions, 28,229 B)

- **AI Task-prototype zero-constant ctors / `Clone()` factories / base ctor (46 funcs):** `0x0041af10`, `0x0041b220`, `0x0041b2f0`, `0x0041b3d0`, `0x0041b4d0`, `0x0041b6e0`, `0x0041b900`, `0x0041b9d0`, `0x0041bd40`, `0x0041bf50`, `0x0041c020`, `0x0041c120`, `0x0041c1f0`, `0x0041c7b0`, `0x0041c980`, `0x0041ca50`, `0x0041cdc0`, `0x0041ce90`, `0x0041cf90`, `0x0041d1a0`, `0x0041dc20`, `0x0041dd20`, `0x0041e8f0`, `0x0041eb10`, `0x0041ebe0`, `0x0041ef50`, `0x0041f020`, `0x0041f360`, `0x0041f570`, `0x0041faa0`, `0x0041fcb0`, `0x0041fec0`, `0x004200d0`, `0x00420790`, `0x00420c10`, `0x00421380`, `0x00421850`, `0x00421a60`, `0x00421c70`, `0x00421e80`, `0x00422a60`, `0x00422b30`, `0x00422ec0`, `0x00423360`, `0x00425d00`, `0x00429420`
- **CRT `_initterm` static singleton ctors & `_atexit` dtors (`0x4bdd00..0x4c029f` callers, 40 funcs):** `0x00465be0`, `0x00474c70`, `0x004812c0`, `0x00486020`, `0x004860c0`, `0x00487a10`, `0x004a06a0`, `0x004a9b40`, `0x004a9c10`, `0x004aab80`, `0x004aac50`, `0x004aed20`, `0x004afc10`, `0x004b0b90`, `0x004b2730`, `0x004b3a30`, `0x004b8b10`, `0x004bb2d0`, `0x004bb390`, `0x004bed00`, `0x004beda0`, `0x004bfb80`, `0x004bfcf0`, `0x004c01a0`, `0x004c0d50`, `0x004c1090`, `0x004d81c0`, `0x004d8250`, `0x004d9060`, `0x004da070`, `0x004da130`, `0x004dab10`, `0x004daba0`, `0x004db550`, `0x004ddfa0`, `0x004de7f0`, `0x005364c0`, `0x005397c0`, `0x00573850`, `0x005738d0`
- **MSVC 6.0 STL templates (`std::deque`/`std::_Tree`/`std::vector`/`std::list`/`std::basic_string`/iostream/scalar dtors, 48 funcs):** `0x0042acc0`, `0x0042af40`, `0x0042b170`, `0x0042b6f0`, `0x0042d4d0`, `0x0042da00`, `0x0042f330`, `0x0042f410`, `0x0042f950`, `0x0042fa50`, `0x004302d0`, `0x00430770`, `0x00430800`, `0x00430ca0`, `0x00431940`, `0x004319c0`, `0x0043e0a0`, `0x00440080`, `0x004629f0`, `0x00472a80`, `0x00473040`, `0x00473330`, `0x004737d0`, `0x00473890`, `0x0047ad00`, `0x0047b8d0`, `0x0047be20`, `0x0047bef0`, `0x0047cb20`, `0x0047cce0`, `0x0047d180`, `0x0047d500`, `0x0047d630`, `0x0047d6e0`, `0x0047dfb0`, `0x0047e330`, `0x0047e9d0`, `0x0047ea50`, `0x0047f650`, `0x0047fd80`, `0x0047ffb0`, `0x004811d0`, `0x004bcef0`, `0x004bdbc0`, `0x004c0630`, `0x00502840`, `0x00556a00`, `0x0058fa30`
- **Exclusive `runtime_support` callees (24 funcs):** `0x0042e540`, `0x0042f9d0`, `0x00431b30`, `0x00462550`, `0x00462ea0`, `0x00473200`, `0x00473720`, `0x00476b40`, `0x00476c30`, `0x00476d30`, `0x0047d7e0`, `0x0047d8a0`, `0x0047da40`, `0x0047f8c0`, `0x0047fbb0`, `0x00480790`, `0x004bd7a0`, `0x004c0550`, `0x004c0770`, `0x004c0800`, `0x004c0890`, `0x004dc410`, `0x005432f0`, `0x005433a0`

### 5.2 `legacy_only` (179 Functions, 30,019 B)

- **Legacy 2D UI / `Intrface.cpp` / DirectDraw / DirectSound / DirectPlay / SpellBox / RealmViewer / Cursor (92 funcs):** `0x0040a150`, `0x00463e20`, `0x00464080`, `0x00469ab0`, `0x0046a150`, `0x0046a2a0`, `0x0046fdb0`, `0x00472800`, `0x00472890`, `0x004764d0`, `0x00479d40`, `0x00482b60`, `0x00482c00`, `0x0049e6c0`, `0x0049e760`, `0x0049e860`, `0x004a15d0`, `0x004a1e80`, `0x004a9670`, `0x004aa550`, `0x004ab5c0`, `0x004ad4b0`, `0x004b3390`, `0x004b5f90`, `0x004b6290`, `0x004b6df0`, `0x004b7aa0`, `0x004ba2d0`, `0x004bbbf0`, `0x004bbca0`, `0x004c76c0`, `0x004c79f0`, `0x004ca370`, `0x004cb100`, `0x004cb4b0`, `0x004cb8c0`, `0x004cd570`, `0x004cd600`, `0x004cdac0`, `0x004ce9d0`, `0x004cea90`, `0x004cefa0`, `0x004cfa70`, `0x004cfb40`, `0x004d0150`, `0x004d01f0`, `0x004d13b0`, `0x004d16a0`, `0x004d1d10`, `0x004d1ed0`, `0x004d1ff0`, `0x004d2800`, `0x004d29a0`, `0x004d2a40`, `0x004d4260`, `0x004d5bc0`, `0x004d6320`, `0x004d6db0`, `0x004d6e90`, `0x004d7f30`, `0x004d8630`, `0x004d9140`, `0x004d96d0`, `0x004d9770`, `0x004dac90`, `0x004dca40`, `0x004dd040`, `0x004dd160`, `0x004ddd60`, `0x005206e0`, `0x005365b0`, `0x00536680`, `0x005378a0`, `0x00539ab0`, `0x00549230`, `0x005496b0`, `0x00549b20`, `0x0054ad50`, `0x0054fa40`, `0x00550130`, `0x00554840`, `0x00556fb0`, `0x00557460`, `0x0056d820`, `0x0056fae0`, `0x00574800`, `0x005748b0`, `0x00575560`, `0x00577580`, `0x0057ce70`, `0x0058a480`, `0x0058d0e0`
- **Legacy 2D UI Screen widget vtable methods (9 funcs):** `0x00474ef0`, `0x004861d0`, `0x004a7ca0`, `0x004a9d30`, `0x004aff90`, `0x004b1f40`, `0x004b29e0`, `0x004bb4b0`, `0x004bc100`
- **String- and debug-log-evidenced UI/CFG/DirectPlay routines (21 funcs):** `0x00464290`, `0x00470410`, `0x004813b0`, `0x00485a80`, `0x00487a90`, `0x004ccfe0`, `0x004d82f0`, `0x004d83b0`, `0x004dadb0`, `0x004db650`, `0x004db710`, `0x004ddcc0`, `0x004de6c0`, `0x004eab00`, `0x0052ed20`, `0x0053a270`, `0x0054cfa0`, `0x00550050`, `0x00557130`, `0x005703c0`, `0x00592600`
- **Win32 / MMIO / COM / UI IAT routines (13 funcs):** `0x00482ac0`, `0x00482d60`, `0x004afc90`, `0x004d1060`, `0x0052ada0`, `0x00534a30`, `0x005357c0`, `0x00577240`, `0x00577320`, `0x0058fb30`, `0x0058ff10`, `0x005900d0`, `0x00590140`
- **Legacy `.SAV` binary serialization helpers (19 funcs):** `0x00464120`, `0x004641b0`, `0x004652a0`, `0x004669c0`, `0x0049f3f0`, `0x0049f490`, `0x004a0ea0`, `0x004e0fd0`, `0x004e1050`, `0x004ffcb0`, `0x0052c620`, `0x0052c9d0`, `0x0052ca70`, `0x005334b0`, `0x00533550`, `0x00544ee0`, `0x00544fb0`, `0x005904c0`, `0x00590800`
- **Exclusive `legacy_only` callees (25 funcs):** `0x00463d70`, `0x004761c0`, `0x0047d250`, `0x0047d2f0`, `0x004810e0`, `0x00481160`, `0x0049f020`, `0x004a12a0`, `0x004a20d0`, `0x004ba340`, `0x004cae60`, `0x004cafa0`, `0x004ce050`, `0x004cfbf0`, `0x004d05d0`, `0x004d1d80`, `0x004d1f60`, `0x004d30e0`, `0x00509190`, `0x0052c6e0`, `0x0054ea10`, `0x005746b0`, `0x00574ad0`, `0x00579710`, `0x005898e0`

### 5.3 `unused_candidate` (39 Functions, 6,215 B)

- **Zero-reference unreachable routines (`0` `.text` calls/jmps and `0` PE pointer refs, 35 funcs):** `0x0040a1f0`, `0x0040a8d0`, `0x0047edf0`, `0x0047fe38`, `0x00482ca0`, `0x00484760`, `0x00484b30`, `0x004869d0`, `0x00487b20`, `0x00487b90`, `0x00489e90`, `0x004a16f0`, `0x004aeb00`, `0x004ba440`, `0x004bbf00`, `0x004bbfe0`, `0x004cbb90`, `0x004cc000`, `0x004d2720`, `0x004f0fd0`, `0x00513700`, `0x00519840`, `0x0051d190`, `0x00522440`, `0x0052c850`, `0x0052d1d0`, `0x00533620`, `0x00547ae0`, `0x00557ef0`, `0x005581b0`, `0x0056be10`, `0x0056ee80`, `0x00574e90`, `0x0057d250`, `0x0058bde0`
- **Exclusive `unused_candidate` callees (4 funcs):** `0x0054adc0`, `0x0054b100`, `0x0058bd10`, `0x0058be90`
