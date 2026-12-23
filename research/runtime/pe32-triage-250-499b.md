# PE32 Static Triage — `250–499 B` Band (`nocd-40209ca7`)

This document records the complete static disassembly and call-graph triage of
all **374** previously unaccounted `250–499 B` functions (**128,219 B**) in the
No-CD `Chaos.exe` inventory
(`research/runtime/pe32-live-parity-20261223/binary-nocd-20261223.json`, SHA-256
`9df3bb87c04916e66b0e8644de2f027b75527c8602d920769fb770641ab15eac`, executable
SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
following the landing of Group 1 (EVT), Group 3 (combat/terrain), Group 4
(strategic/tactical spell AI), and the `>= 1,000 B` register closeout.

## 1. Executive Summary & Accounting Totals

Every one of the **374** unaccounted `250–499 B` functions (**128,219 B**) was
audited via `binary-nocd-20261223.json` call/data flows, `.rdata`/`.data`
string and vtable scans, `llvm-objdump -d -M intel` disassembly of `Chaos.exe`,
and cross-checks against native `game/`, `apps/`, `audio/`, and `reconstruction/`:

| Triage Category | Functions | Code Bytes | Share of 374 | Register Action |
| --- | ---: | ---: | ---: | --- |
| **Already implemented (Groups 1 / 3 / 4)** | **28** | **9,432 B** | 7.5% | Backfilled into 3 provisional `recovered` behaviors (`GP`, `CB`, `AI`) |
| **Priority 1a — Group 2 spell/hazard micro-rules** | **6** | **2,283 B** | 1.6% | **Landed in `581843174`** (`SP.pe32-spell-handlers`, `pe32-spell-handlers-complete.md`) |
| **Priority 1b — Remaining AI / artifact / species-sound rules** | **6** | **2,141 B** | 1.6% | Kept unlinked as high-signal recovery targets (documented below) |
| **Priority 2 — Documented / mirrored active gameplay & VFX helpers** | **29** | **9,986 B** | 7.8% | Kept unlinked pending scoped review/backfill (documented below) |
| **Non-gameplay noise (`runtime_support`)** | **166** | **55,701 B** | 44.4% | Explicitly classified in `register.json` |
| **Non-gameplay noise (`legacy_only`)** | **122** | **42,677 B** | 32.6% | Explicitly classified in `register.json` |
| **Non-gameplay noise (`unused_candidate`)** | **17** | **6,179 B** | 4.5% | Explicitly classified in `register.json` |
| **Total triaged (`250–499 B`)** | **374** | **128,219 B** | **100.0%** | **339 accounted (6 landed in `581843174` + 28 backfilled + 305 classified); 35 active gameplay targets left (`12,127 B`)** |

Key takeaways:
- **81.6% (305 / 374 functions, 104,557 B)** of the unaccounted `250–499 B` band
  is verifiable non-gameplay noise (58 `_atexit` AI Task-prototype destructors,
  59 zero-constant Task-prototype ctors/`Clone()` factories, 43 MSVC 6.0 STL
  template instantiations, 6 global singleton/EH dtors, 122 legacy Win32/DDraw/
  DSound/INI/CFG/SAV/DirectPlay routines, and 17 zero-reference dead routines
  including 6 unused Mythos 16-bit ASM RLE blitters).
- **7.5% (28 / 374 functions, 9,432 B)** were already implemented in Groups 1,
  3, and 4 and are now backfilled into `register.json` without modifying any
  existing behavior contract digests.
- **1.6% (6 / 374 functions, 2,283 B)** — all 6 Priority-1a spell/hazard
  micro-rules (`0x0052a150`, `0x0050cf30`, `0x0048a770`, `0x0048a0c0`,
  `0x00492890`, `0x004919d0`) — landed concurrently on `master` in commit
  `581843174` (`SP.pe32-spell-handlers`).
- **9.4% (35 / 374 functions, 12,127 B)** are the **entire remaining unlinked
  active gameplay/simulation/audio/VFX surface** in `250–499 B` after
  `581843174` + this commit, anchored by **6 remaining Priority-1b targets**
  (4 AI/artifact micro-rules + 2 complete species sound dispatch tables) and
  **29 Priority-2 documented/mirrored active helpers**.
- All 3 unlinked VFX particle helpers (`0x0049a350`, `0x0051fba0`,
  `0x005467a0`) were verified by disassembly to draw strictly from the
  **visual-only PRNG `0x006574c8`**, never the world simulation PRNG
  `0x006e1ac8`, confirming zero lockstep PRNG drift from VFX.

---

## 2. Priority-1 Actionable Gameplay / Spell / AI / Audio Micro-Rules (12 Functions, 4,424 B)

These 12 active routines contain concrete PE32 gameplay, spell-hazard, AI,
artifact, or species-sound rules with confirmed differences or missing wiring
against native `apps/native-encounter/` / `game/simulation/` / `audio/`.

### 2.1 Spell & Hazard Micro-Rules (Group 2 / Stragglers — 6 Functions, 2,283 B; Landed in `581843174`)

> **Status update:** While this triage was prepared, all 6 routines below were
> implemented in `game/simulation/pe32_spell_handlers.cpp` /
> `apps/native-encounter/` and linked under `SP.pe32-spell-handlers` in
> `581843174` (`Implement Group 2 PE32 spell and hazard mechanics parity`). The
> disassembly findings and pre-`581843174` gaps are retained below for audit
> traceability.

| Entry VA | Size | Callers | Disassembly-Verified PE32 Contract | Current Native Status / Parity Gap |
| --- | ---: | --- | --- | --- |
| `0x0052a150` | 445 B | `0x0052b230` (`<- 0x004930c0` Sloth `SP.068` aura) | **`Creature::ApplySlothCone(x,y,z,dirX,dirY,dirZ,range)`:** 3D range check via `0x004e1400`, toroidal delta `(dx,dy,dz)`, forward cone check `dot >= 0 && 4 * dot^2 >= |d|^2 * |dir|^2` (**exact 60° half-angle cone, `cos(theta) >= 0.5`**). Applies to **all** creatures in the cone (no ally exclusion): sets `+0x77c = [0x006bd34d]`, clears `+0x778 = 0`, adds PRINTFX `1` (`0x0054dcb0`), sets `+0x92e = 1`. | **Gap in `apps/native-encounter/spell_catalog_effects.cpp:663` (`pulseSlothZone`):** native uses a sphere (`withinRadius`), excludes allies (`isAllied`), and hardcodes `200u` ticks instead of the 60° 3D cone + `[0x006bd34d]` duration. (AI collector `0x00412630` in `strategic_ai_wizard_offense.cpp:678` already models the 60° cone and allied hits.) |
| `0x0050cf30` | 289 B | `0x00494ab0` (`0x495503` Gooey Blob), `0x004970e0` (`0x497dca`/`0x497dde` Tangle Vine) | **`Creature::EnterEntangledOrBlobTrappedState()`:** If `species == 27` (Hermes), calls `0x0050ab30` (vanish) and returns. Skips if `action (+0x5f0) == 8` (dead), `+0xa0 != 0`, `species == 22` (Gooey Blob immune), or levitating non-flyer (`+0x798 != 0 && CreatureDef+0x3c == 0 && +0x7cd != 3`). Clears `+0xb8b/+0xde3/+0x962/+0x963/+0x164`, decrements melee (`0x0a`) / ranged (`0x14`) target's attacker count `+0x668` if `+0x664 != 0`, and if alive (`+0xe4 != 0`) and `+0x5ec != 6`, calls `0x0050aa30(6)`. | **Gap in `apps/native-encounter/spell_catalog_effects.cpp:543` (`immobilizeStickyHazardTargets`):** native skips wizards and allies, lacks Hermes vanish, lacks Gooey Blob species-22 immunity, lacks the non-flying levitation immunity guard, and does not decrement target attacker count `+0x668`. |
| `0x0048a770` | 465 B | `0x00494ab0` (`0x4950f0` hazard init) | **`Effect::ValidateHazardGroundCell()`:** Returns `0` if `z + 1 >= mapZ`. Drops through empty air cells (`terrainId == 0`) downward (`z--`) relinking map cell. Rejects if `(cell.flags_b2 & 0x30) != 0` (existing fire/blob), `TerrainDef+0xc4 <= 0`, or `z < [0x006c5c80]` (waterline). If `TerrainDef+0xb0 & 0x20`, rejects if cell `(x,y,z+1)` also has `TerrainDef+0xb0 & 0x20` (submerged). | **Gap in `apps/native-encounter/spell_catalog_effects.cpp:609` (`pulseStickyHazardZone`):** Tangle Vine spread currently uses a 4-way flat `base.z` placeholder without `0x0048a770` ground drop, `0x30` no-stack check, `TerrainDef+0xc4`, waterline, or submerged-liquid validation. |
| `0x0048a0c0` | 292 B | `0x0048b0f0` (`0x48d5e0`, `0x48e8d2`), `0x00493530`, `0x00494ab0` (`0x495d9f`, `0x4961fd`, `0x4969c9`) | **`Effect::SnapToGroundOrDespawn()`:** Drops downward through air cells (`terrainId == 0`) while `z > 0`; if the solid cell has `TerrainDef+0x94 == 0x10` (full block), increments `z += 1`. If `z >= mapZ`, destroys effect via `0x004943f0`. Otherwise relinks cell and sets `subZ = z*16 + (height != 16 ? height : 0)`. | **Gap:** ground-snap and out-of-ceiling `z >= mapZ` despawn are not factored into a shared PE32 helper across spell delivery/hazard init. |
| `0x00492890` | 452 B | `0x00492360` (`0x49242e`, `0x492436`), `0x00492450` (`0x492825`) | **`Effect::SpawnBurningFireSpread(int dirIndex)`:** Steps toroidally (`0x40e650`/`0x4132e0`) by `0x005dfdf8[dirIndex]`, probes `z+1, z, z-1` (`z >= 1`) for either an air cell above a full-height (`+0x94 == 0x10`) flammable (`TerrainDef+0xb0 & 0x08`) block or a partial-height flammable block, and spawns `EffectType 0x38` (56) at `(nx*32, ny*32, nz*16)` with direction `dirIndex`. | **Gap:** native `spell_catalog_effects.cpp:462` implements `0x0048a540` (`TickFireSpread` using `TTD+0xa0`), but does not yet mirror the separate `0x00492360`/`0x00492450` -> `0x00492890` directional `EffectType 0x38` fire propagation (`TerrainDef+0xb0 & 0x08`). |
| `0x004919d0` | 340 B | `0x004970e0` (`0x498cba`, anim event `2`, 30-tick cooldown `0x498c87`) | **`Effect::FireGuardianTotemProjectile()`:** Allocates Effect (`0x49cdb0`), builds `Spell 98` (`0x62` = Magic Arrow) projectile params (`EffectType 4`), gates on `0x004e1db0` (ballistic/LOS check on `0x5fe220`), spawns via `0x00493f20(4, &params)`, and plays sound `0x407` (`1031`). | **Gap in `apps/native-encounter/spell_catalog_effects.cpp:849` (`pulseGuardianTotem`):** native currently deals instant hitscan damage instead of spawning a LOS-gated `Spell 98` projectile with sound `0x407`. |

### 2.2 AI & Artifact World-Interaction Micro-Rules (4 Functions, 1,513 B)

| Entry VA | Size | Callers | Disassembly-Verified PE32 Contract | Current Native Status / Parity Gap |
| --- | ---: | --- | --- | --- |
| `0x00414eb0` | 317 B | AI task code (`0x43480e`, `0x435b31`, `0x43a647`) | **`OwnerBrain::IsPlaceOfPowerOccupiedByAlly(int ownerIdx, int popIdx)`:** Resolves PoP `popIdx` via `0x004f3840`, iterates living creatures (`0x52a710` with `0x412aa0`), filters PoP-stationed (`0x522690`), `owner != ownerIdx`, **allied** byte `[army + owner + 0x18] != 0` (confirmed via `0x465462`/`0x46651b`/`0x51e4f2`), and returns `1` iff any such allied creature satisfies `0x004e1380(popPos, creaturePos, 3, 0)` (within radius `3`). | **Wired** via `pe32AiPlaceOfPowerOccupiedByAlly` in `game/simulation/pe32_spell_ai_scoring.*` and `powerPointOccupiedByAlly` in `apps/native-encounter/strategic_ai*.cpp` (`0x43480e` Kind 8 candidate, `0x435b31` Kind 8 lifecycle, `0x43a647` Kind 12 retreat filter). |
| `0x00417350` | 321 B | AI task code (`0x442827`, `0x442adf`, `0x442db0`) | **`OwnerBrain::StepOneCellTowardCreature(int* x, int* y, int* z, Creature* target)`:** Steps `(*x, *y)` by ±1 along shortest toroidal delta toward `target`, then scans `z-1, z, z+1` for a non-void (`!(b3 & 0x40)`), unoccupied (`cell+4 == 0xffff`), air (`terrainId == 0`), non-full-block cell. | **Wired** via `pe32AiStepOneCellTowardTarget` in `game/simulation/pe32_spell_ai_scoring.*` and `stepOneCellTowardCreature` in `apps/native-encounter/strategic_ai.cpp` & `strategic_ai_wizard_tactics.cpp` (`0x4426d0` Kind 15 summon aim search). |
| `0x00469170` | 403 B | `0x00469000`, `0x0049a0b0`, `0x0049a240` (`artifact.cpp`) | **`ArtifactManager::SpawnWorldObjectOrTriggerPedestal(...)`:** When `checkFlag != 0` and `(x,y,z)` already holds a `WorldObject` of type `0x32` (50 = pedestal), scans 4 cardinal neighbors (`0x5d992c..0x5d994c`) for `TerrainDef+0xb0 & 0x10`, checks cell above for terrain IDs `0xd9..0xdc` (`+8`), invokes `0x004f2f20`, and writes `itemType` to `worldObj+0x6a`. Otherwise allocates a new `WorldObject` (`0x544cf0`/`0x502aa0`/`0x543970`) and sets `+0x76 = 1` for types `0x35..0x38`. | **Wired** via `pe32EvaluateSpawnWorldObjectOrTriggerPedestal` in `game/simulation/difficulty_artifacts.*` and `spawnWorldObjectOrTriggerPedestal` in `apps/native-encounter/combat_world_artifacts.cpp` & `campaign_mission_actions.cpp`. |
| `0x004694e0` | 472 B | `0x00469000`, `0x004970e0`, `0x005685a0` (`artifact.cpp`) | **`ArtifactManager::FindDropCell(int* x, int* y, int* z)`:** Searches 25-entry spiral offset table (`0x5d994c..0x5d9a18`, 5x5 neighborhood) across 5 Z levels (`z+2` down to `z-2`) with toroidal wrap for a non-void cell containing no object (`0xffff`) or object type `0x3d` (61) that is air over a full-height standable block (`+0x94 == 0x10 && +0xb0 & 0x08`) or a partial-height standable block. | **Wired** via `pe32FindArtifactDropCell` in `game/simulation/difficulty_artifacts.*` and `findArtifactDropCell` in `apps/native-encounter/combat_world_artifacts.cpp` & `campaign_mission_actions.cpp`. |

### 2.3 Creature Species Sound Dispatch Tables (2 Functions, 628 B)

Both functions gate on `[0x006b01b4] != 0`, dispatch `species = creature+0xa8`
(`0..26`) via 27-entry switch tables (routing wizard species `0, 24, 25, 26` to
a 5-entry `creature+0x95e` voice sub-switch `0..4`), and invoke `0x00571310`:

- **`0x005708e0` (299 B, called by `0x0050f590` action callbacks — species action/hurt sound, table `0x00570a0c`, wizard sub-table `0x00570a78`):**
  - Wizard voices `0..4`: `0x1c3` (451), `0x1d2` (466), `0x1e1` (481), `0x44d` (1101), `0x4b1` (1201).
  - Species `1..23`: `1:211`, `2:72`, `3:231`, `4:142`, `5:271`, `6:331`, `7:22`, `8:2`, `9:92`, `10:52`, `11:none`, `12:311`, `13:none`, `14:122`, `15:171`, `16:292`, `17:112`, `18:32`, `19:251`, `20:382`, `21:191`, `22:none`, `23:392`.
- **`0x00570bd0` (329 B, called by `0x0050cdc0` `Creature::Die`, `0x0050f090`, `0x00514990` — species death sound, table `0x00570d1c`, wizard sub-table `0x00570d88`):**
  - Wizard voices `0..4`: `0x1ef` (495), `0x1f0` (496), `0x1f1` (497), `0x44e` (1102), `0x4b2` (1202).
  - Species `1..23`: `1:214`, `2:76`, `3:232`, `4:142`, `5:273`, `6:333`, `7:22`, `8:5`, `9:97`, `10:55`, `11:371`, `12:311`, `13:351`, `14:122`, `15:171`, `16:294`, `17:112`, `18:36`, `19:253`, `20:383`, `21:196`, `22:125`, `23:393`.
- **Status:** Fixed in `audio/sound_catalog.{hpp,cpp}` (`pe32SpeciesFlinchSoundId`, `pe32SpeciesDeathSoundId`, `builtinSpeciesProfiles()` flinch/death alignment including silent flinch for species `11/13/22`, and `WizardVoiceStage` `3 = enemy`, `4 = female` matching `creature+0x95e`).

---

## 3. Priority-2 Documented / Mirrored Active Gameplay & VFX Helpers (29 Functions, 9,986 B)

These 29 active functions are already mirrored in native or documented in
existing research/reconstruction files, or are pure-VFX/lifecycle helpers
verified not to touch lockstep simulation PRNG (`0x006e1ac8`):

| Subsystem | Functions | Summary of Disassembly Findings |
| --- | --- | --- |
| **Creature Combat / Orders (6)** | `0x0050cdc0` (361 B), `0x0050fd50` (416 B), `0x0050fef0` (286 B), `0x005178c0` (397 B), `0x0051e310` (348 B), `0x00520b30` (308 B) | `Creature::Die` (`0x50cdc0`: `0x56c290` script intercept, `species != 11` death sound `0x570bd0`, Hermes `0x50ab30` vanish, target `+0x668` decrement, action `0x10`/`0x05`); `IssueMoveOrder` (`0x50fd50`: duplicate-order dedup via `0x520790`, island/task-kind `0x0c`/`0x0e` gate, MP opcode `5`); `IssueStopAtWaypoint` (`0x50fef0`, `wizard-ai.md`); `ReleaseAllCombatEngagements` (`0x5178c0`, `alias_target_services.hpp`); `MoveToNearbyDoorOrObject50` (`0x51e310`, `creature-ai-combat-spells.md`); `DispatchAIOrder` (`0x520b30`: order `2` move, `3` attack/MP opcode `7`, `4` `0x50cc10`). |
| **Spell Effect Tracking & EVT VFX (6)** | `0x00489500` (432 B), `0x004898a0` (423 B), `0x00487c40` (283 B), `0x0049a600` (367 B), `0x0049cc80` (289 B), `0x0049d720` (491 B) | `Effect::TrackCreatureOffsetXY` (`0x489500`) & `TrackCreatureExactXYZ` (`0x4898a0`, toroidal wrap + map-cell relink); world-cell producers `0x487c40`/`0x49a600` (`world_cell_producer.hpp`); `EffectManager::Reset` (`0x49cc80`, `entity-lifetimes.md`); `EffectManager::SpawnFloatingNumber` (`0x49d720`, EVT 1/2/3-digit `EffectType 0x52` visual counter). |
| **AI Brain / Navigation / `.DAT` Math (8)** | `0x00413e70` (257 B), `0x00417f20` (292 B), `0x00428e40` (268 B), `0x00476590` (273 B), `0x00476e30` (488 B), `0x00479f80` (349 B), `0x004ec780` (295 B), `0x005426f0` (267 B) | `DestroyTaskSubtree` (`0x413e70`), `Task::Task` (`0x417f20`), `OwnerSnapshot` helper (`0x428e40`, `owner-snapshot-pe32.md`), `.DAT` AI Bayesian loader/queue helpers (`0x476590`, `0x476e30` 100-slot inference queue, `0x479f80` `InverseNormalCDF(float p)` erfc + Newton refinement), `Map::OctileCellDistance` (`0x4ec780`, `route_search.hpp`), `RegionGraph::MapWorldToRegionLocalCoords` (`0x5426f0`, 4-way orientation jump table `0x5427fc`). |
| **World / ScriptEvent Init (4)** | `0x00466420` (387 B), `0x00559d80` (326 B), `0x00559ed0` (313 B), `0x0055a010` (384 B) | `ArmyManager::InitArmies` (`0x466420`: 8-slot army reset, `%s%d` defaults, symmetric alliance matrix); `ScriptEvent` union-field default initializers (`0x559d80`, `0x559ed0`, `0x55a010`, called by `0x55a650`). |
| **Audio Voice Retirement (2)** | `0x004ff9a0` (295 B), `0x004ffad0` (376 B) | World-screen audio voice shutdown/retirement helpers (`world_screen_retirement.hpp`). |
| **Pure-VFX Particle Helpers (3)** | `0x0049a350` (325 B), `0x0051fba0` (436 B), `0x005467a0` (254 B) | Cure sparkle burst (`0x49a350`, `cure-effect.md`), blood spray (`0x51fba0`), particle RGB jitter (`0x5467a0`). All 3 verified to call `R250::Next` on visual-only PRNG `0x006574c8` (zero simulation PRNG effect). |

---

## 4. Already-Implemented Groups 1 / 3 / 4 Backfill (28 Functions, 9,432 B)

Linked into three new provisional `recovered` behaviors (`confidence:
"provisional"`, `comparison/integration/replacement: "none"`, preserving all
existing behavior contracts untouched):

- **`GP.pe32-evt-outcome-parity-250b` (4 functions, 1,304 B — Group 1 EVT):**
  `0x0056ba90` (291 B), `0x0056c060` (296 B), `0x0056c290` (282 B), `0x0056c7a0` (435 B).
- **`CB.pe32-group3-combat-terrain-250b` (7 functions, 2,285 B — Group 3 Combat/Terrain):**
  `0x004e3990` (499 B), `0x004f0e70` (335 B), `0x004f61f0` (412 B), `0x00501810` (290 B),
  `0x00509630` (292 B), `0x0050ec80` (254 B), `0x00513af0` (303 B).
- **`AI.pe32-group4-spell-ai-250b` (17 functions, 5,843 B — Group 4 Strategic/Tactical AI):**
  `0x0040f9e0` (274 B), `0x0040fb30` (261 B), `0x0040ff50` (351 B), `0x004100b0` (362 B),
  `0x00410220` (361 B), `0x00410390` (361 B), `0x00410ea0` (361 B), `0x00411ab0` (294 B),
  `0x00411be0` (305 B), `0x00411d20` (304 B), `0x00412500` (304 B), `0x00414bc0` (254 B),
  `0x00414cc0` (488 B), `0x00415300` (492 B), `0x004378d0` (254 B), `0x00448e60` (270 B),
  `0x00523360` (267 B).

---

## 5. Verified Non-Gameplay Classifications (305 Functions, 104,557 B)

All 305 functions below are strictly disjoint from every behavior-linked
function (including the 6 Group-2 anchors landed in `581843174`) and from the
35 remaining active gameplay targets above:

| Bucket | Category | Functions | Code Bytes | Verification Basis |
| --- | --- | ---: | ---: | --- |
| `atexit_task_dtors` (`0x401040..0x407440`) | `runtime_support` | 58 | 21,036 B | All 58 verified to match exact `entry - 7` `mov ecx, <static>; jmp <dtor>` `_atexit` thunk pattern tearing down static AI Task-prototype singletons (same as `0x00406290`). |
| `task_ctor_clone_boilerplate` (`0x41b100..0x428210`) | `runtime_support` | 59 | 17,457 B | Automated disassembly sweep confirmed **0** non-trivial immediate writes across all 59: pure `_initterm` default ctors and virtual `Clone()` allocators (`new` + zero-init + `kind` + `vtable`). |
| `msvc_stl_templates` | `runtime_support` | 43 | 14,789 B | Byte-verified MSVC 6.0 STL template instantiations: 10× `std::_Tree::insert` (264 B calling already-classified 649 B `_Insert`), `std::vector::insert/assign/copy`, `std::deque::_Growmap` (`0x1000` chunk alloc), `std::remove<deque::iterator>` (`0x431840`), `std::locale`/`basic_string` (`missing locale facet` at `0x47e410`, `0x4bd460`), and `Minimap` `std::vector<pair<int,int>>::insert` (`0x556820`). |
| `eh_and_static_init` | `runtime_support` | 6 | 2,419 B | SEH unwind `TaskObservationSet` destructors (`0x419aa0` called by 185 unwind funclets, `0x419bb0` called by 61 funclets) + `_initterm`/`_atexit` global `EffectManager` (`0x49bdc0`, `0x49bf90`) and `RegionGraph` (`0x53a660`, `0x53a840`) ctors/dtors. |
| `legacy_ui_ddraw` | `legacy_only` | 73 | 25,404 B | Legacy Win32/DirectDraw/GDI32 2D UI screens, `Intrface.cpp` widgets, SpellBox (`0x575400`, `0x5759c0`, `0x5773d0`), QuickBattle setup sliders/opponent icons (`0x4acf30`, `0x4ad120`, `0x4ad240`), Scrollbar/Grimoire/RealmViewer/TimerHUD/HUD cursor feedback (`0x57cf40`), `rdtsc` blitter FPS benchmark (`0x484930`), and debug-cheat water-level hotkey (`0x4f3040`, guarded by `[0x006e2032]`). |
| `legacy_cfg_resource_loaders` | `legacy_only` | 21 | 7,863 B | Legacy Win32 `GetPrivateProfileStringA` / `MessageBoxA` / `FindResourceA("WAVE")` / `mmio*` / `mixer*` / `Map::AllocateGrid` (`0x4ed8f0`) / `cfg\prefs.cfg` / `Realms\*\regionNames.txt` / `terrain` / `.DAT` writer (`0x475d50`) loaders replaced by native `assets/` and `audio/` backends. |
| `legacy_sav_mp` | `legacy_only` | 28 | 9,410 B | Legacy `.SAV` binary serialization (`save-world-serialization.md`), LZSS save-file compressor/decompressor (`0x4a2190`, `0x4a22e0`, `0x4a2750`), DirectPlay lobby/session wrappers (`0x4b6610..0x4b9290`, `0x537780`, `0x537a50`), PCX writer (`0x54afe0`), and `CreatureDump.txt` logger (`0x52a480`). |
| `unused_asm_and_dead_helpers` | `unused_candidate` | 17 | 6,179 B | Zero-reference routines verified against both `flows` and full-binary 32-bit pointer / `E8`/`E9` rel32 scans: 6 Mythos 16-bit ASM RLE sprite blitters (`0x5945ec..0x595980`, 2,650 B), 2 unused `Effect` trackers (`0x489a50`, `0x48afc0`), 3 duplicate `"VERTICAL"/"HORIZONTAL"` stubs (`0x4dd570`, `0x4dd860`, `0x4ddbb0`), `0x4836c2` (`CfgRead`), `0x485bd0` (expression tokenizer), `0x49f100` (`.evt` writer), `0x532d90` (`Map Genration.log`), `0x54a8d0` (`Particle::CleanupSpriteCache`), and `0x54ae90` (640×480 PCX screenshot capture). |
| **Total classified** | — | **305** | **104,557 B** | Strictly disjoint from behaviors and from the 35 remaining gameplay targets. |

---

## 6. Final Closeout of the Remaining 35 `250–499 B` Functions (`731 / 731 = 100.0%` Accounted)

All **35** remaining `250–499 B` functions (**12,127 B**) are now accounted in
`research/runtime/coverage/register.json` (`0` unaccounted across all `731`
`250–499 B` functions in `binary-nocd-20261223.json`, `0` overlap between
behaviors and classifications), keeping all unwired parity gaps explicit and
leaving `comparison`, `integration`, and `replacement` at `"none"`:

- **8 verified non-gameplay classifications (`2,719 B`):**
  - `3` `runtime_support` (`838 B`): `0x00413e70` (`DestroyTaskSubtree`),
    `0x00417f20` (`Task::Task`), `0x0049cc80` (`EffectManager::Reset`).
  - `5` `legacy_only` (`1,881 B`): `0x00476590` / `0x00476e30` / `0x00479f80`
    (`AI/EXPERIEN.DAT` online training loader/buffer/probit re-trainer, unused
    during static `Brain.dat` inference) and `0x004ff9a0` / `0x004ffad0`
    (legacy Win32/DirectSound world-screen voice shutdown/retirement helpers).
- **27 active functions linked across 7 provisional `recovered` subsystem behaviors (`9,408 B`):**
  - `AI.pe32-brain-pop-step-snapshot-250b` (`3`: `0x00414eb0`, `0x00417350`,
    `0x00428e40` — `0x00414eb0` & `0x00417350` implemented and wired in
    `pe32_spell_ai_scoring.*` and `strategic_ai*.cpp`).
  - `AU.pe32-species-action-death-sound-tables-250b` (`2`: `0x005708e0`,
    `0x00570bd0` — species action/hurt and death sound dispatch tables; full
    wizard voice `0..4` and species `11/13/22` audit noted as open).
  - `CB.pe32-creature-death-and-order-dispatch-250b` (`6`: `0x0050cdc0`,
    `0x0050fd50`, `0x0050fef0`, `0x005178c0`, `0x0051e310`, `0x00520b30`).
  - `FX.pe32-effect-tracking-and-vfx-emitters-250b` (`8`: `0x00487c40`,
    `0x00489500`, `0x004898a0`, `0x0049a350`, `0x0049a600`, `0x0049d720`,
    `0x0051fba0`, `0x005467a0`).
  - `GP.pe32-artifact-pedestal-drop-and-evt-defaults-250b` (`5`: `0x00469170`,
    `0x004694e0`, `0x00559d80`, `0x00559ed0`, `0x0055a010` — `0x00469170` &
    `0x004694e0` implemented and wired in `difficulty_artifacts.*`,
    `combat_world_artifacts.cpp`, and `campaign_mission_actions.cpp`).
  - `PF.pe32-octile-heuristic-and-region-coords-250b` (`2`: `0x004ec780`,
    `0x005426f0`).
  - `WORLD.pe32-army-init-250b` (`1`: `0x00466420`).
