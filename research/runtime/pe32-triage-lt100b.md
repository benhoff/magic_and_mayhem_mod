# PE32 Static Triage — `< 100 B` Band (`nocd-40209ca7`)

This document records the complete static disassembly and call-graph triage of
all **676** previously unaccounted `< 100 B` functions (**28,190 B**) in the
No-CD `Chaos.exe` inventory
(`research/runtime/pe32-live-parity-20261223/binary-nocd-20261223.json`, SHA-256
`9df3bb87c04916e66b0e8644de2f027b75527c8602d920769fb770641ab15eac`, executable
SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
following the 100% closeout of all functions `>= 250 B` (`b72d44788`) and the
triage of the `100–249 B` band (`70990c657`).

## 1. Executive Summary & Accounting Totals

Every one of the **676** unaccounted `< 100 B` functions (**28,190 B**) was
audited via `binary-nocd-20261223.json` call/data flows (including unassigned
executable-range call sites), `.rdata`/`.data` string and vtable scans,
`llvm-objdump -d --x86-asm-syntax=intel` disassembly of `Chaos.exe`, and
cross-checks against native `game/`, `apps/`, `audio/`, `reconstruction/`,
and `research/runtime/`:

| Triage Category | Functions | Code Bytes | Share (Funcs / Bytes) | Register Action |
| --- | ---: | ---: | ---: | --- |
| **Already implemented in native (`game/` / `apps/` / `reconstruction/`)** | **15** | **916 B** | 2.2% / 3.2% | Backfilled into 4 provisional `recovered` behaviors (`AI`, `CB`, `SP`, `RE`) |
| **Priority 1 — Actionable gameplay / spell / AI / world micro-rules** | **12** | **850 B** | 1.8% / 3.0% | **Implemented, wired & byte-anchored** in 4 provisional `recovered` behaviors (`SP`, `AI`, `GP`, `WORLD`) |
| **Priority 2 — Documented / mirrored active getters, setters & helpers** | **179** | **5,931 B** | 26.5% / 21.0% | Kept unlinked pending scoped review/backfill (documented below) |
| **Non-gameplay noise (`runtime_support`)** | **228** | **9,685 B** | 33.7% / 34.4% | Explicitly classified in `register.json` |
| **Non-gameplay noise (`legacy_only`)** | **241** | **10,769 B** | 35.7% / 38.2% | Explicitly classified in `register.json` |
| **Non-gameplay noise (`unused_candidate`)** | **1** | **39 B** | 0.1% / 0.1% | Explicitly classified in `register.json` |
| **Total triaged (`< 100 B`)** | **676** | **28,190 B** | **100.0% / 100.0%** | **485 accounted (15 backfilled + 470 classified); 191 active helpers left (`6,781 B`)** |

Post-pass accounting impact on `nocd-40209ca7`:
- **`< 100 B` whole image:** `4,250 / 4,441` functions (**95.7%**), `103,818 / 110,599 B` (**93.9%**).
- **`< 100 B` game-code region (`< 0x005974d0`):** `1,316 / 1,507` functions (**87.3%**), `52,785 / 59,566 B` (**88.6%**).
- **Whole image (`6,871` functions / `1,442,725 B`):** `6,601 / 6,871` functions (**96.1%**), `1,423,313 / 1,442,725 B` (**98.7%**).
- **Game-code region (`3,575` functions / `1,285,930 B`):** `3,305 / 3,575` functions (**92.4%**), `1,266,518 / 1,285,930 B` (**98.5%**).

> **Scope note:** This pass performs static disassembly triage, non-gameplay
> classification, and provisional backfill of 15 already-implemented helpers
> only. No existing behavior contracts were modified, and no `live_equivalence`
> or `live_replacement` claims are introduced. Notably, scanning unassigned
> executable call sites (`owner == null` in `flows`) verified **0** remaining
> truly zero-reference functions among the 676 (all 57 zero-ref `< 100 B`
> functions were already classified in `d989ef77f`).

---

## 2. Priority-1 Actionable Gameplay / Spell / AI / World Micro-Rules (12 Functions, 850 B — Implemented & Byte-Anchored)

All 12 Priority-1 `< 100 B` micro-rules (`850 B`) are implemented in pure-native
C++17 under `game/simulation/`, wired into `apps/native-encounter/` where
active gameplay gaps existed, verified byte-for-byte against `Chaos.exe` via
`tools/verify-pe32-priority1-lt100b-rules.py` (`12/12` full-body `.text`
anchors, `850 / 850 B`), and registered under 4 provisional `recovered`
behaviors (`SP.pe32-forced-move-and-blast-lt100b`,
`AI.pe32-priority1-ai-army-pop-lt100b`, `GP.pe32-wizard-add-base-spell-lt100b`,
`WORLD.pe32-waterline-and-terrain-morph-lt100b`):

| Entry VA | Size | Callers | Disassembly-Verified PE32 Behavior | Native Status / Implementation |
| --- | ---: | --- | --- | --- |
| `0x00522970` | 87 B | 0x0048b0f0 (Terror `SPELL_76`), 0x004908a0 (Totem of Fear) | **`Creature::ApplyTimedForcedMove(durationTicks, x, y, z)`:** Returns `0` immediately for **Spying Eye (`species == 22 / 0x16`)** or when already in forced-move (`+0xde3 != 0`). Otherwise writes `durationTicks` to `+0x963`, calls `IssueMoveOrder(x,y,z)` (`0x0050fae0`), and sets `+0xde3 = 1` and `+0x6ac = 1`. | **Implemented & wired:** `pe32ApplyTimedForcedMove` (`game/simulation/pe32_spell_handlers.{hpp,cpp}`) wired into `pulseTerrorZone` & `pulseTotemOfFear` (`apps/native-encounter/spell_catalog_effects.cpp`). |
| `0x005229d0` | 74 B | 0x004908a0 (Lorelei / spell lure forced-move) | **`Creature::ApplyFlaggedForcedMove(x, y, z)`:** Skips if `+0xde3 != 0`; sets `byte [+0x962] = 1`, calls `IssueMoveOrder(x,y,z)` (`0x0050fae0`), and sets `+0xde3 = 1`, `+0x6ac = 1`. | **Implemented & wired:** `pe32ApplyFlaggedForcedMove` (`game/simulation/pe32_spell_handlers.{hpp,cpp}`) wired into `pulseLoreleiTotem` (`apps/native-encounter/spell_catalog_effects.cpp`). |
| `0x00522a20` | 44 B | 0x00492de0 (Tornado / forced-move flag toggle) | **`Creature::SetForcedMoveFlag(int val)`:** Writes `val` to `+0xde3`; if `val != 0`, sets `+0x6ac = 1`; if `val == 0`, clears both `byte [+0x962] = 0` and `dword [+0x963] = 0`. | **Implemented & wired:** `pe32SetForcedMoveFlag` (`game/simulation/pe32_spell_handlers.{hpp,cpp}`) wired into `enterStunOrTangleState` & `enterTornadoAirborneState` (`apps/native-encounter/spell_catalog_effects.cpp`). |
| `0x0049f650` | 71 B | 0x0048b0f0, 0x005141e0 (delayed mine/trap blast) | **`Blast::TickCountdownAndDetonate()`:** No-op if `+0x14 <= 0`; decrements `+0x14` and on reaching `0` calls `0x0049f6e0` (radial DDA blast) + `0x004a02e0` (effect/terrain damage), emits sound **`1013` (`0x3f5`, Explode)** at `(x,y,z)` via `0x00571310`, and clears active flag `[esi] = 0`. | **Implemented:** `pe32TickBlastCountdown` + `kPe32SoundBlastExplode = 0x3f5` (`game/simulation/pe32_spell_handlers.{hpp,cpp}`). |
| `0x0043f180` | 82 B | vtable `0x005c5944` (AI Task move execute) | **`AITask5c5944::ExecuteMove()`:** Grabs first creature in group `[esi+8]`, calls `IssueMoveOrder` (`0x0050fae0`) to `(+0x15a, +0x15e, +0x162)` if non-null, and always draws from AI PRNG `0x006a29d8` returning **`50 + (R250(0x006a29d8) & 0x7fffffff) % 100`**. | **Implemented:** `pe32AiExecuteSimpleMoveTask` (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`). |
| `0x004f3930` | 95 B | 0x005076f0 (`ApplyHealthChange`), `0x005076b0` | **`Map::CountHostileOccupiedPoPs(int ownerIdx)`:** Loops over `[ecx+0x7f4]` Places of Power; increments once per PoP where any active (`Army[esi].active != 0`) non-self army (`esi != ownerIdx`) has occupancy slot `[ecx + 4*(edi+esi)] != -1`. | **Implemented:** `pe32MapCountHostileOccupiedPoPs` (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`). |
| `0x0052a0f0` | 92 B | 0x00431ce0 (AI regional support evaluator) | **`Creature::ComputeSupportDeltaRatioVsWizard(int arg)`:** Looks up owner wizard via `0x00466870`; returns `0.0f` (`[0x005c5bb0]`) if null or `wizard == this`, else `float(0x00529e40(arg, owner) - [+0x92a]) / float([+0x922] + 1)`. | **Implemented:** `pe32AiComputeSupportDeltaRatioVsWizard` (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`). |
| `0x0052a410` | 28 B | 0x00432900 (Kind 6), 0x00433cd0 (Kind 7) | **`Creature::HasMeleePowerAndNotDragon()`:** Returns `1` iff melee combat power `[+0x90e] > 0 && species (+0xa8) != 18` (`0x12`, **Dragon**), else `0`. | **Implemented:** `pe32AiCreatureHasMeleePowerAndNotDragon` (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`). |
| `0x00509b60` | 88 B | 0x00592780 @ `0x00592dda` (`Wizard::Init`) | **`Wizard::AddBaseSpell(int spellId)`:** Ignores excluded IDs `{0, 24, 25, 26}`; appends up to `30` (`0x1e`) base spell IDs to `+0x570[+0x56c]` incrementing `+0x56c` and marks `SpellDef[spellId].ownerKnown[owner][owner] = 1` at `0x006b13ed + spellId*0x2d1 + owner*36`. | **Implemented:** `pe32WizardAddBaseSpell` (`game/simulation/pe32_gameplay_rules.{hpp,cpp}`). |
| `0x004f3230` | 35 B | 0x00470950 @ `0x00470b97` (level/EVT world setup) | **`Map::SetWaterlineClamped(int z)`:** Clamps `z` into `[0, mapZ - 1]` (returning `0` if `mapZ <= 0` or `z < 0`) and stores at `map+0x7f0`. | **Implemented & wired:** `pe32ClampMapWaterline` (`game/simulation/pe32_world_tick.hpp`) wired into `realm_battle_decode.cpp`. |
| `0x00466980` | 62 B | 0x00423590 (`OwnerBrain::Replan` @ `0x00423a18`) | **`ArmyManager::HasActiveHostileArmy(int ownerIdx)`:** Scans all 8 armies (`stride 0x154`) and returns `1` iff any active (`[+0]!=0 && [+4]!=0`) army has relation byte `[+0x18 + ownerIdx] == 0` (**hostile**; non-zero = allied per `0x0051e4a0`). | **Implemented & wired:** `pe32ArmyManagerHasActiveHostileArmy` (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`) wired into `evaluateCautiousAttack` (`apps/native-encounter/strategic_ai_candidates.cpp`). |
| `0x00472e30` | 92 B | 0x0046f5d0 (`World::Tick` @ `0x0046f391`/`0x0046f7f1`/`0x0046fa07`) | **`TerrainCatalog::HasIndestructibleInMorphChain(int terrainId)`:** Walks `TerrainDef[cur].destroyedMorphKind (+0xa4)` on `0x656608` (stride `0x164` / 356 B) until `blastResistance (+0x9c) == 0xff` or self-loop (`next == cur`, returns `1`), else `0` on morph `0` (air). | **Implemented:** `pe32TerrainMorphChainHasIndestructibleOrCycle` (`game/simulation/pe32_world_tick.{hpp,cpp}`). |

---

## 3. Backfilled Already-Implemented Helpers (15 Functions, 916 B)

| Behavior ID | Functions | Native Implementation |
| --- | --- | --- |
| `AI.pe32-owner-group-and-budget-lt100b` | `0x00407600` (78 B), `0x004078a0` (77 B) | `reconstruction/creature-ai/owner_planning_budget.hpp`, `game/simulation/pe32_spell_ai_scoring.hpp` |
| `CB.pe32-anim-ignite-and-terrain-helpers-lt100b` | `0x00464c10` (57 B), `0x0049a560` (36 B), `0x0050d9f0` (93 B) | `apps/native-encounter/combat.cpp`, `apps/native-encounter/combat_damage.cpp`, `game/simulation/pe32_los_projectile.cpp`, `game/simulation/pe32_creature_status_fsm.cpp`, `reconstruction/rendering/actor_service_world.hpp` |
| `SP.pe32-lightning-shock-and-glow-lt100b` | `0x00493790` (24 B), `0x005227e0` (71 B) | `apps/native-encounter/spell_catalog_terrain_lightning.cpp` |
| `RE.pe32-world-cell-actor-pick-helpers-lt100b` | `0x0049aa30` (91 B), `0x00506220` (20 B), `0x00509aa0` (34 B), `0x00513ff0` (77 B), `0x005437f0` (59 B), `0x00543ee0` (74 B), `0x00570440` (54 B), `0x0057ddb0` (71 B) | `reconstruction/rendering/world_cell_producer.hpp`, `reconstruction/rendering/actor_service_effects.hpp`, `reconstruction/rendering/actor_frontier_providers.hpp`, `reconstruction/rendering/screen_acquisition.hpp`, `reconstruction/rendering/scene_picking_state.h` |

---

## 4. Priority-2 Documented / Mirrored Active Helpers (179 Functions, 5,931 B)

Kept unlinked pending scoped review/backfill:

- **AI Brain, Owner Groups, Strategic Planner & Toroidal Math (50) (1,650 B):** `0x00407710`, `0x004078f0`, `0x00407990`, `0x00407bc0`, `0x0040a710`, `0x0040abd0`, `0x0040ac20`, `0x0040e7d0`, `0x0040eda0`, `0x0040fd90`, `0x004114c0`, `0x004114f0`, `0x00411500`, `0x00411530`, `0x00411540`, `0x00412ab0`, `0x00413310`, `0x00414860`, `0x00414870`, `0x00414880`, `0x004152d0`, `0x00417300`, `0x00418a10`, `0x00418b20`, `0x00418b40`, `0x00418d40`, `0x0042ed30`, `0x0042fce0`, `0x0042fd00`, `0x00430d10`, `0x00442090`, `0x004420a0`, `0x0044ccf0`, `0x0044cd00`, `0x0044d110`, `0x00461550`, `0x00477020`, `0x00477040`, `0x00484040`, `0x00484450`, `0x0051f5b0`, `0x0052b190`, `0x0052b1a0`, `0x0052b210`, `0x0052b880`, `0x0053a230`, `0x0053a240`, `0x0053a250`, `0x0053a260`, `0x0057c6e0`
- **Creature Combat, Spells, Effects & Orders (49) (1,321 B):** `0x00464b90`, `0x00466a80`, `0x00468ad0`, `0x0048eb70`, `0x0048eb80`, `0x0048eb90`, `0x0048ebe0`, `0x0048ebf0`, `0x0048ec20`, `0x0048ecc0`, `0x004906e0`, `0x00491270`, `0x00491280`, `0x00493780`, `0x004938b0`, `0x004970d0`, `0x0049a590`, `0x0049a5f0`, `0x0049a8b0`, `0x0049cec0`, `0x0049cef0`, `0x0049cf90`, `0x0049cfb0`, `0x0049d010`, `0x0049d020`, `0x0049e250`, `0x0049e3f0`, `0x0049e400`, `0x0049e410`, `0x0049e420`, `0x0049f610`, `0x004c1d40`, `0x004c1d70`, `0x004c1d80`, `0x004c1e10`, `0x00505b40`, `0x00505b80`, `0x005075a0`, `0x00509bc0`, `0x0050bd40`, `0x005155d0`, `0x005183e0`, `0x0051bc90`, `0x0051fef0`, `0x00520650`, `0x00522830`, `0x0052b0b0`, `0x0054de10`, `0x0057b640`
- **Pathfinding, Navigation, Map, TerrainGen & World Setup (41) (1,393 B):** `0x004a0d10`, `0x004a0d40`, `0x004a0e10`, `0x004a0e30`, `0x004a0e50`, `0x004a0e80`, `0x004a2c30`, `0x004a2cb0`, `0x004a2cf0`, `0x004e3b90`, `0x004e3ba0`, `0x004e3be0`, `0x004e3bf0`, `0x004e3c00`, `0x004e3c10`, `0x004e3c50`, `0x004e3c60`, `0x004e3c70`, `0x004e3c80`, `0x004ead10`, `0x004eb010`, `0x004eb030`, `0x004ecda0`, `0x004f3010`, `0x004f3210`, `0x004f38b0`, `0x004f7670`, `0x005024c0`, `0x0052d320`, `0x0052d400`, `0x0052d480`, `0x0052f3a0`, `0x00531880`, `0x00532d70`, `0x00532d80`, `0x00542ca0`, `0x00543480`, `0x005437b0`, `0x00544d60`, `0x00545570`, `0x0055a5b0`
- **World-Cell Rendering, Animations & VFX Producers (14) (601 B):** `0x004a5850`, `0x004a5860`, `0x0052b360`, `0x0052b3b0`, `0x0052b400`, `0x0052b450`, `0x0052b4a0`, `0x0052b4f0`, `0x00546cd0`, `0x00549210`, `0x00549690`, `0x00549b00`, `0x0054e6d0`, `0x0058f7d0`
- **Audio, Wizard Pool, Campaign & Multiplayer Helpers (25) (966 B):** `0x0046ee20`, `0x0046ee60`, `0x004725a0`, `0x00472960`, `0x00473850`, `0x00473870`, `0x004a9ca0`, `0x004bc7a0`, `0x004c3600`, `0x004de610`, `0x00533fa0`, `0x005396d0`, `0x0053a160`, `0x00553a30`, `0x005755d0`, `0x00578c90`, `0x00590bd0`, `0x005925c0`, `0x00593ba0`, `0x00593be0`, `0x00593ff0`, `0x00594050`, `0x00594200`, `0x00594230`, `0x00594260`

---

## 5. Classified Non-Gameplay Noise (470 Functions, 20,493 B)

All 470 entries below are explicitly recorded in `research/runtime/coverage/register.json` under `classifications` with `build: "nocd-40209ca7"`:

### 5.1 `runtime_support` (228 Functions, 9,685 B)

- **MSVC 6.0 STL / `std::_Tree` / `std::deque` / `std::vector` / `std::list` / `std::basic_string` / iostream / locale templates (166 funcs, 6,912 B):** `0x00429530`, `0x00429580`, `0x00429740`, `0x004298d0`, `0x004298e0`, `0x00429a40`, `0x00429aa0`, `0x00429b10`, `0x00429b30`, `0x00429b50`, `0x0042a140`, `0x0042a550`, `0x0042a590`, `0x0042a5a0`, `0x0042ab50`, `0x0042af30`, `0x0042b7c0`, `0x0042cdb0`, `0x0042d0a0`, `0x0042d0f0`, `0x0042d7d0`, `0x0042d820`, `0x0042d8a0`, `0x0042d8c0`, `0x0042dd00`, `0x0042dfe0`, `0x0042e320`, `0x0042e380`, `0x0042e3b0`, `0x0042e3e0`, `0x0042e520`, `0x0042e700`, `0x0042e750`, `0x0042e7a0`, `0x0042e7f0`, `0x0042e840`, `0x0042e870`, `0x0042ed50`, `0x0042f200`, `0x0042f220`, `0x0042f290`, `0x0042fac0`, `0x0042fb00`, `0x0042fd90`, `0x0042fda0`, `0x0042fde0`, `0x00430180`, `0x004301d0`, `0x00430220`, `0x00430270`, `0x00430290`, `0x004302b0`, `0x004307e0`, `0x00430e50`, `0x00430e80`, `0x00431a40`, `0x00431a70`, `0x00431aa0`, `0x0043de00`, `0x0043de30`, `0x0043e060`, `0x0043e080`, `0x0043e110`, `0x0043e130`, `0x0043e160`, `0x0043e1a0`, `0x0043e1b0`, `0x0043e320`, `0x0043ec90`, `0x0043ff70`, `0x00440040`, `0x00440060`, `0x004400f0`, `0x00440110`, `0x00440140`, `0x00440180`, `0x00440190`, `0x004401f0`, `0x00440470`, `0x004623b0`, `0x004623e0`, `0x00462a60`, `0x00462a90`, `0x00462ac0`, `0x00462e20`, `0x00462e60`, `0x00463c90`, `0x00463d40`, `0x00464460`, `0x00464480`, `0x004730c0`, `0x00473270`, `0x004736e0`, `0x0047a490`, `0x0047a4c0`, `0x0047a4d0`, `0x0047a510`, `0x0047a550`, `0x0047a5d0`, `0x0047a840`, `0x0047a870`, `0x0047a890`, `0x0047a8f0`, `0x0047ab40`, `0x0047ac30`, `0x0047ac90`, `0x0047acd0`, `0x0047b2a0`, `0x0047b720`, `0x0047b890`, `0x0047b9d0`, `0x0047bdd0`, `0x0047bee0`, `0x0047c2d0`, `0x0047c2e0`, `0x0047c4c0`, `0x0047c500`, `0x0047c790`, `0x0047c7a0`, `0x0047cdc0`, `0x0047d3c0`, `0x0047d5e0`, `0x0047d6c0`, `0x0047d770`, `0x0047d780`, `0x0047d880`, `0x0047db30`, `0x0047e2e0`, `0x0047ed70`, `0x0047ef40`, `0x0047efd0`, `0x0047f0a0`, `0x0047fc90`, `0x0047fca0`, `0x00480570`, `0x00480580`, `0x00480770`, `0x00480bb0`, `0x00480c10`, `0x00480ca0`, `0x00480cd0`, `0x00486d70`, `0x00486de0`, `0x00486e40`, `0x00486fd0`, `0x0049e2c0`, `0x0049e300`, `0x0049e4b0`, `0x004bfeb0`, `0x004c1130`, `0x004ce650`, `0x004ce660`, `0x00502420`, `0x00502490`, `0x00502820`, `0x0052cbb0`, `0x0052cc10`, `0x00535470`, `0x00543450`, `0x00543470`, `0x0054be50`, `0x00556ac0`, `0x0058a030`, `0x0058a070`, `0x0058a0a0`, `0x00590ab0`
- **Exclusive `runtime_support` callees (zero data/orphan refs) (40 funcs, 1,598 B):** `0x0042e4c0`, `0x0042e4f0`, `0x004317e0`, `0x0043ebc0`, `0x0043ec00`, `0x0043ec30`, `0x00440400`, `0x00440440`, `0x0047c540`, `0x0047db10`, `0x0047db40`, `0x0047ee80`, `0x0047eeb0`, `0x0047ef10`, `0x0047ef70`, `0x0047f000`, `0x0047f060`, `0x0047f080`, `0x0047f290`, `0x0047f2c0`, `0x0047f2e0`, `0x0047f8b0`, `0x0047fb00`, `0x0047fb10`, `0x0047fb30`, `0x0047fb40`, `0x0047fb50`, `0x0047fb70`, `0x0047fc70`, `0x0047fee0`, `0x004802f0`, `0x004805a0`, `0x00480750`, `0x00480950`, `0x00481280`, `0x0049e370`, `0x0049e6b0`, `0x004bce71`, `0x00556e00`, `0x00556e40`
- **CRT `_initterm` / `_atexit` static singleton ctors & dtors (called solely from `0x4bdd00..0x4c02ff`) (17 funcs, 989 B):** `0x00485b70`, `0x00485ec0`, `0x004a8560`, `0x004b8410`, `0x004bf830`, `0x004bf8c0`, `0x004c1170`, `0x004c11d0`, `0x004db5e0`, `0x004dde40`, `0x004de7b0`, `0x005342c0`, `0x005342e0`, `0x00535780`, `0x00539790`, `0x00557540`, `0x00570370`
- **MSVC 6.0 C++ EH catch/cleanup handlers (referenced solely from `.rdata` TryBlockMap `0x5d0000..0x5d3fff`) (5 funcs, 186 B):** `0x0047edc9`, `0x0047fe0b`, `0x00480015`, `0x00480248`, `0x004bce48`

### 5.2 `legacy_only` (241 Functions, 10,769 B)

- **Legacy 2D UI / `Intrface.cpp` / Screen & Widget vtable methods / DirectDraw surfaces / debug-cheat hotkeys (166 funcs, 7,220 B):** `0x0046ae90`, `0x0046f020`, `0x0046f070`, `0x0046fd60`, `0x004726f0`, `0x00474e70`, `0x00474eb0`, `0x004757c0`, `0x00483f00`, `0x00485ef0`, `0x00485f00`, `0x00485f20`, `0x00486150`, `0x00486190`, `0x00486630`, `0x00486660`, `0x004a6a10`, `0x004a7950`, `0x004a8410`, `0x004a9b00`, `0x004a9cb0`, `0x004a9cf0`, `0x004aa850`, `0x004aa870`, `0x004aaa10`, `0x004aace0`, `0x004aad20`, `0x004abad0`, `0x004abc80`, `0x004aeb80`, `0x004aebe0`, `0x004aedd0`, `0x004aee40`, `0x004aee60`, `0x004afac0`, `0x004afd00`, `0x004afd30`, `0x004afd60`, `0x004b08e0`, `0x004b0a60`, `0x004b0db0`, `0x004b0dd0`, `0x004b1d20`, `0x004b1eb0`, `0x004b1ed0`, `0x004b23a0`, `0x004b2700`, `0x004b2960`, `0x004b2990`, `0x004b38c0`, `0x004b3ae0`, `0x004b3b10`, `0x004b6040`, `0x004b6080`, `0x004b6a60`, `0x004b8350`, `0x004b8390`, `0x004b8930`, `0x004b8990`, `0x004b89f0`, `0x004b91b0`, `0x004b9270`, `0x004b9460`, `0x004b9bd0`, `0x004bb1d0`, `0x004bb230`, `0x004bb420`, `0x004bb470`, `0x004bbb60`, `0x004bbe80`, `0x004bc080`, `0x004bc0c0`, `0x004bc590`, `0x004c2160`, `0x004ca300`, `0x004ca460`, `0x004ca8e0`, `0x004ca930`, `0x004ca950`, `0x004caf60`, `0x004cb560`, `0x004cb7d0`, `0x004cb7f0`, `0x004cb810`, `0x004cb9c0`, `0x004ccd80`, `0x004cdd60`, `0x004cdd90`, `0x004cdff0`, `0x004ce690`, `0x004ce6d0`, `0x004ce700`, `0x004cee40`, `0x004cef40`, `0x004cfbd0`, `0x004cfbe0`, `0x004d1360`, `0x004d1720`, `0x004d1df0`, `0x004d2220`, `0x004d2a20`, `0x004d2a30`, `0x004d2b20`, `0x004d2b30`, `0x004d2b70`, `0x004d3680`, `0x004d37c0`, `0x004d3800`, `0x004d39c0`, `0x004d3a00`, `0x004d3a10`, `0x004d3c60`, `0x004d3c70`, `0x004d4760`, `0x004d6c50`, `0x004d83a0`, `0x004d85f0`, `0x004d9200`, `0x004d94f0`, `0x004d9840`, `0x004d9d60`, `0x004d9da0`, `0x004da200`, `0x004da210`, `0x004da770`, `0x004da780`, `0x004dad50`, `0x004dad60`, `0x004dad90`, `0x004db4f0`, `0x004db6d0`, `0x004db980`, `0x004db9d0`, `0x004dba20`, `0x004dba40`, `0x004dc0f0`, `0x004dc6e0`, `0x004dc830`, `0x004dc870`, `0x004dcce0`, `0x004dcd20`, `0x004dd010`, `0x004dd1e0`, `0x004dd1f0`, `0x004dd9a0`, `0x004de1c0`, `0x004de5a0`, `0x004de5c0`, `0x004de860`, `0x004de8d0`, `0x00539b20`, `0x0054fce0`, `0x00554830`, `0x00555ea0`, `0x00555eb0`, `0x0056c960`, `0x0056d4e0`, `0x0056d930`, `0x00572400`, `0x00573960`, `0x00574980`, `0x005767d0`, `0x005767f0`, `0x0057dc40`, `0x00581700`, `0x0058d4b0`
- **Legacy Win32 / DirectPlay / DirectSound / WinMM (`mixerClose`, `timeSetEvent`/`timeKillEvent`) / `GetPrivateProfileStringA` / `MessageBoxA` / `EXPERIEN.DAT` wrappers (36 funcs, 1,541 B):** `0x00433ca0`, `0x004389d0`, `0x004796f0`, `0x00479d30`, `0x00481d70`, `0x00481d90`, `0x00482e00`, `0x00482e40`, `0x004831c0`, `0x00483e70`, `0x00487310`, `0x00487330`, `0x00487350`, `0x00487370`, `0x00487390`, `0x004873d0`, `0x004873f0`, `0x00487410`, `0x00487430`, `0x00487450`, `0x00487470`, `0x00487490`, `0x0049c280`, `0x0049e6a0`, `0x00534aa0`, `0x00534ad0`, `0x00534b60`, `0x00535910`, `0x00535970`, `0x005361e0`, `0x00536230`, `0x00536a00`, `0x00537b80`, `0x00539710`, `0x00572120`, `0x0058fa10`
- **Exclusive `legacy_only` callees (zero data/orphan refs) (26 funcs, 1,257 B):** `0x00463e00`, `0x00475c90`, `0x0049cf20`, `0x004a2c40`, `0x004b7bc0`, `0x004b7ef0`, `0x004b8960`, `0x004b89b0`, `0x004ba150`, `0x004bcb00`, `0x004cad60`, `0x004d39e0`, `0x004d39f0`, `0x004d97e0`, `0x004d9df0`, `0x004db500`, `0x004dc3c0`, `0x004dea20`, `0x004deab0`, `0x005349f0`, `0x0056d910`, `0x0056da70`, `0x0056dab0`, `0x005790b0`, `0x005797e0`, `0x00593a80`
- **Legacy `CFile` / stdio `.SAV` binary serialization & LZSS wrappers (13 funcs, 751 B):** `0x00466a30`, `0x004a1550`, `0x004a1590`, `0x004a1690`, `0x004a1760`, `0x004a1790`, `0x004a17c0`, `0x004ffc50`, `0x00501940`, `0x00501970`, `0x0054e750`, `0x0057b670`, `0x0057b6c0`

### 5.3 `unused_candidate` (1 Function, 39 B)

- **Exclusive `unused_candidate` callee (invoked solely by `0x00533620`) (1 func, 39 B):** `0x00533850`
