# Static PE32 Recovery: Original `EVT` / `Script*.CFG` VM & Trigger/Action Dispatcher (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Installed campaign scripts audited:** `working/game-nocd/Realms/*/*Script*.CFG` (all 36 campaign regions + realm script files)
- **Verification tool:** `tools/verify-pe32-evt-vm.py`
- **Automated tests:** `tests/test-pe32-evt-vm.py`
- **Native comparison reference:** `game/simulation/scenario_runner.{hpp,cpp}`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored script-corpus verification only.** This document does **not** claim live Wine/Win32 runtime observation (`live_equivalence`) or `live_replacement`.

## 1. Architecture & Event Record Layout (`stride = 0x47c = 1,148` bytes)

`Chaos.exe` (`40209ca7`) loads mission scripts (`\realms\...Script*.CFG`, sections `[EVENT_1]..[EVENT_N]`) using Win32 `GetPrivateProfileStringA` (`0x005c507c`) in `0x0055aa58..0x005606c0`, validates/links references in `0x00560f45..0x00564874`, evaluates trigger/condition predicates in **`CheckEventConditions` (`0x005654e0..0x00566cfc`)**, dispatches actions in **`ExecuteEvent` (`0x00566d80..0x00566e24`)**, and manages repeat/pause completion in **`CompleteEvent` (`0x00564d60..0x00564e89`)**.

Each loaded event occupies **`0x47c` (`1,148`) bytes** (indexed via `(9*idx << 5) - idx` * 4 = `287 * 4 = 1148`). Key recovered offsets:

| Offset | Field | Semantics |
| --- | --- | --- |
| `+0x000` | `valid` | Non-zero if `Valid = True` |
| `+0x004` | `eventType` | `EventType` enum (`0..9`, note **`7` is an unassigned gap**) |
| `+0x008` | `state` | `0 = IDLE/READY`, `1 = PAUSED/ACTIVE` (used by both `PrePause` at `0x00566d9e` and `PostPause`/`SoundDelay` at `0x00564e82`), `2 = COMPLETED` |
| `+0x00c` | `remainingActions` | `NumberOfActions` (`-1 = 0xffffffff` means **infinite repeat**; `> 0` decrements on each completion) |
| `+0x010` / `+0x014` | `prePause` / `initPrePause` | Pre-action delay timer and reload value |
| `+0x018` / `+0x01c` | `postPause` / `initPostPause` | Post-action delay timer and reload value |
| `+0x030` / `+0x034` | `soundDelay` / `initSoundDelay` | Sound-delay timer and reload value |
| `+0x038` / `+0x03c` | `timeElapsed` / `timeLimit` | Unsigned tick window against `g_gameTick (0x006c4830)` |
| `+0x040` / `+0x054` | `completeDeps[5]` / `allComplete` | Up to 5 `Complete1..5` event IDs + AND (`1`) vs OR (`0`) flag |
| `+0x058` / `+0x06c` | `incompleteDeps[5]` / `allIncomplete` | Up to 5 `InComplete1..5` event IDs + AND (`1`) vs OR (`0`) flag |
| `+0x070` / `+0x074` | `minDifficulty` / `maxDifficulty` | Signed inclusive gate against `g_difficulty (0x00689924)` (`-1` = unconstrained) |
| `+0x078` / `+0x07c` | `flagSet` / `flagClear` | Index into 60-byte flag table `0x006f3808` (`-1` = unconstrained) |
| `+0x080` / `+0x084` | `regionComplete` / `regionIncomplete` | Index into campaign region-completion table `0x006f3844` (`-1` = unconstrained) |
| `+0x0a8` | `dependentCharStatus` | `DependentCharacterStatus` enum (`0..7`) |
| `+0x110` / `+0x13c` | `dependentArtefactStatus` | `DependentArtefactStatus` enum (`0..6`) |
| `+0x27c` | `interfaceCommand` | `InterfaceCommand` enum (`0..9`, tutorial watch) |
| `+0x2cc` / `+0x2d0` | `setFlag` / `clearFlag` | `FLAG` action indices (`0..59`, `cmp $0x3c`) |

---

## 2. Exact `EventType` Enum & Runtime Execution Dispatch (`0x00566d80` / `0x00566e24`)

Both the parser (`0x0055aadd..0x0055aef2`) and the runtime action dispatcher (`0x00566d80..0x00566e24`) encode the 9 event types into slots `0..9` with **slot `7` unassigned**:

| Enum | Keyword | Parser VA | Runtime Handler VA | Runtime Notes |
| --- | --- | --- | --- | --- |
| `0` | `NULL` | `0x0055aaf3` | `0x00566e1b` → `0x00564d60` | Immediately completes event (`CompleteEvent`) |
| `1` | `COMMAND` | `0x0055ab17` | `0x00566d8c` → `0x0056b590` | **Bypasses `PrePause (0x10)`** before switch at `0x00566d87` |
| `2` | `DIALOGUE` | `0x0055ab40` | `0x00566db4` → `0x00566e60` | Opens dialogue/speech box + camera scroll |
| `3` | `DEPLOYMENT` | `0x0055ab69` | `0x00566dbd` → `0x005685a0` | Spawns wizard/creature/artefact |
| `4` | `PORTAL` | `0x0055aba6` | `0x00566dc6` → `0x005695c0` | Opens/activates region exit portal |
| `5` | `TRAP` | `0x0055ac3d` | `0x00566dcf` → `0x00569c80` | Fires trap spell/terrain/door effect with triggering actor |
| `6` | `DIPLOMACY` | `0x0055ad09` | `0x00566ddd` → `0x0056a8d0` | Updates army hostility/visibility matrix |
| `7` | *(unused gap)* | — | `0x00566e21` (no-op) | Dead jump-table slot in parser, validator, and executor |
| `8` | `EXPERIENCE` | `0x0055ae31` | `0x00566de6` → `0x0056b1e0` | Awards campaign experience points (`ExperiencePoints`) |
| `9` | `FLAG` | `0x0055aef2` | `0x00566def` (inline) → `0x00564d60` | **Clears `ClearFlag` first, then sets `SetFlag` (`0..59`)** |

### Critical `FLAG` Execution-Order Quirk (`0x00566def..0x00566e1b`)
- Flag storage lives at `0x006f3808` with strict bounds `0 <= idx < 60` (`cmp $0x3c`).
- `ClearFlag (0x2d0)` writes `0` **before** `SetFlag (0x2cc)` writes `1`. If a script sets both to the same index, `SetFlag` wins; out-of-range indices (`< 0` or `>= 60`) are silently ignored.
- Falls straight through into `CompleteEvent (0x00564d60)`.

---

## 3. Exact Condition Evaluator (`CheckEventConditions`, `0x005654e0..0x00566cfc`)

Conditions are checked in strict short-circuit order:

1. **Time window (`0x005654eb..0x00565515`):** Unsigned compare against `g_gameTick (0x006c4830)`:
   - Pass requires `(timeElapsed == 0 || tick >= timeElapsed) && (timeLimit == 0 || tick <= timeLimit)`.
2. **`Complete1..5` (`0x00565515..0x0056558c`) & `InComplete1..5` (`0x0056558c..0x00565603`):**
   - Each non-zero 1-based event ID is checked for `state == 2` (`COMPLETED`).
   - When `AllComplete != 0`, **every** referenced event must have `state == 2` (`AND`); when `AllComplete == 0`, **at least one** referenced event must have `state == 2` (`OR`).
   - Symmetrically, `AllInComplete != 0` requires every referenced event to have `state != 2`, else at least one has `state != 2`.
3. **Difficulty gate (`0x00565603..0x00565629`):**
   - Signed inclusive check against `g_difficulty (0x00689924)`: `(minDiff == -1 || diff >= minDiff) && (maxDiff == -1 || diff <= maxDiff)`.
4. **Campaign flag gate (`0x00565629..0x00565655`):**
   - `(flagSet == -1 || flags[flagSet] != 0) && (flagClear == -1 || flags[flagClear] == 0)` on `0x006f3808`.
5. **Cross-region completion gate (`0x00565655..0x00565687`):**
   - `(regionComplete == -1 || regions[regionComplete] != 0) && (regionIncomplete == -1 || regions[regionIncomplete] == 0)` on `0x006f3844` (immediately after the 60-byte flag table: `0x006f3808 + 60 = 0x006f3844`).
6. **`DependentCharacterStatus` (`0x0055b8be..0x0055b9b4`, runtime switch `0x0056576b` / `0x00566d08`):**
   - `0 = NULL`, `1 = ALIVE_IN_BATTLE`, `2 = DEAD_IN_BATTLE`, `3 = ALIVE_IN_CAMPAIGN`, `4 = EXITED_FROM_BATTLE`, `5 = DEAD_IN_CAMPAIGN`, `6 = DEPLOYED_IN_BATTLE`, `7 = NOT_ALIVE_IN_BATTLE`.
7. **`DependentArtefactStatus` (`0x0055bea8..0x0055bf79`, runtime switch `0x00565f4f` / `0x00566d24`):**
   - `0 = NULL`, `1 = EXISTS`, `2 = POSSESSED`, `3 = NOT`, `4 = AT_LOCATION`, `5 = USED`, `6 = PICKED_UP`.
8. **`InterfaceCommand` (`0x0055d0c8..0x0055d21a`, runtime switch `0x0056694a` / `0x00566d3c`):**
   - `0 = NULL`, `1 = SPELL_SELECTED`, `2 = SPELL_CAST`, `3 = CREATURE_SELECTED`, `4 = MOVEMENT_ORDER`, `5 = FLYING_ORDER`, `6 = ATTACK_ORDER`, `7 = DRAG_SELECTION`, `8 = ROOF_REMOVAL`, `9 = MAP_ROTATED`.

---

## 4. Event Lifecycle & Repeat Semantics (`CompleteEvent`, `0x00564d60..0x00564e89`)

1. If `postPause (0x18) != 0` or `soundDelay (0x30) != 0`, transitions `state = 1` (`PAUSED/ACTIVE`, `0x00564e82: movl $0x1, 0x8(%eax)`) and returns without decrementing `remainingActions`.
2. If `remainingActions (0x0c) == -1` (**infinite repeat**), resets `state = 0`, reloads `prePause = initPrePause`, `postPause = initPostPause`, `soundDelay = initSoundDelay`, and keeps the event eligible to re-fire.
3. If `remainingActions > 0`, decrements `remainingActions`:
   - If the decremented count is still `> 0`, resets `state = 0` and reloads timers (`0x00564e16`).
   - If it reaches `0` (or was already `0`), sets **`state = 2` (`COMPLETED`)** (`0x00564db9` / `0x00564e3a`) and recomputes the manager's active tutorial-watch flag `0x20(%ecx)`.

---

## 5. Parity Audit Against Native `ScenarioRunner` & Shipped Campaign Scripts

- **Shipped script corpus (`Realms/*/*Script*.CFG`):** Uses all 9 `EventType` values (`DEPLOYMENT`, `TRAP`, `DIALOGUE`, `COMMAND`, `PORTAL`, `EXPERIENCE`, `NULL`, `DIPLOMACY`, `FLAG`), plus 1 author typo (`EventType = False`) and 6 occurrences of `DependentCharacterStatus = ALIVE_IN BATTLE` (missing underscore — silently falls through to `0 = NULL` in `Chaos.exe`!).
- **Known static boundary vs `game/simulation/scenario_runner.hpp`:**
  - `ScenarioCharacterStatus` models the 5 states used in shipped scripts (`aliveInBattle`, `deadInBattle`, `exitedFromBattle`, `aliveInCampaign`, `deadInCampaign`); PE32 slots `6 = DEPLOYED_IN_BATTLE` and `7 = NOT_ALIVE_IN_BATTLE` have `0` occurrences in the shipped corpus.
  - `COMMAND` events bypassing `PrePause` (`0x00566d87`), the 60-slot flag array (`0..59`) with `ClearFlag`-before-`SetFlag` ordering, and `remainingActions == -1` infinite timer reload are documented here as authoritative static targets for future simulation parity checks.

---

## 6. Post-Load Script Initialization (`ScriptManager::PostLoadInit`, `0x005606f0..0x00560e6a`)

Invoked immediately after `Script::Load` (`0x0055a650`) during level entry (`0x00470950`):

1. **6-slot script character roster (`0x00560728..0x0056094c`, `0x006f37f8`, stride `0x40`):** Scans `DependentCharacter (+0x88)`, `RangeCharacter (+0xe4)`, the primary event-type character (`+0x2cc` / `+0x2d0` / `+0x3d8`), `DestinationCharacter (+0x2fc)` / `DeployNextToCharacter (+0x318)`, and `TargetCharacter (+0x35c)` across all valid events, seeding each entry at status `3` (`ALIVE_IN_CAMPAIGN`) / actor `-1` and propagating `DEPLOYMENT.Temporary (+0x2ec)` into roster `+0x38`.
2. **`ChangedLocation (+0x184)` baseline tile-ID snapshot (`0x0056094c..0x00560b30`):** Caches up to **`100`** (`0x64` at `0x00560a4b`) initial map tile IDs (`*(uint16*)(cell + 0)`) into `scriptMgr + 0x28` (start index recorded at `event + 0x20`) so live terrain edits trigger `Change=True` events.
3. **Tutorial watch flag (`0x00560b34`):** Sets `scriptMgr + 0x20 = 1` when any valid event has `InterfaceCommand (+0x27c) != 0` or any `DIALOGUE` event has `TutorialCommand (+0x470) != 0`.
4. **`TriggerLocation (+0x1d4)` cell marker (`0x00560b6e..0x00560d1f`):** Sets `flags8 |= 0x4000` (`cell + 8`) across every cell in each `TriggerLocation` area.
5. **Pre-deployed `KeyCharacter (+0x3c8)` alliance lock & script-control flag (`0x00560d20..0x00560e6a`):**
   - For any `DEPLOYMENT` with `KeyCharacter = True` whose character already exists on load (`0x00466900`), calls `0x00465650(DAT_00644520, 1)` to symmetrically set `Army + 0x28[player]` (protecting friendly alliances from friendly-fire betrayal in `0x004656c0`).
   - Marks already-present roster actors as status `1` (`ALIVE_IN_BATTLE`) and invokes `0x00564a40(actorId)` to set `actor + 0x8e5 = 1` iff any uncompleted `COMMAND` (`eventType == 1`) event targets that character.

---

## 7. Post-Dialogue Hermes Departure (`ScriptManager::DispatchHermesDeparture`, `0x00568290..0x00568599`)

Invoked at `0x00568171` immediately after `CompleteEvent` (`0x00564d60`) when a dialogue event finishes:

1. **Guards (`0x005682b2..0x005683a6`):** Matches `event->speakerName (+0x2cc)` against active `ScriptState` character entries (`0x006f37f8`, stride `0x40`). Proceeds only if the matched character name is literally `"Hermes"` (`0x005ed8dc`), `event->hermesWait (+0x368) == 0`, and Hermes's creature handle (`entry+0x28`) resolves to a valid slot in `0x006def58`.
2. **Default & neighbor-region destination (`0x005683ac..0x0056858d`):**
   - Defaults destination to `(hermes.x, hermes.y, mapZ - 1)`.
   - Queries Hermes's current regional navigation node via `0x0053d7d0` (`0x006eaf08`, stride `0x294`) and scans up to `18` (`0x12`) outgoing connections (stride `0x1c`), admitting the first active link (`cost != 0`) passing Hermes's clearance checks (ground `+0x08`, flying `+0x0b` when `creature+0x104 != 0`, or `moveCategory (+0x44)` `1`/`2`/`3` at `+0x14`/`+0x0e`/`+0x11`, with category `1` also requiring `clearance[+0x16 + width] <= height`) whose target node has `parameter (+0x20c) != 0`.
   - On a match, replaces `(destX, destY)` with `(targetNode.x, targetNode.y)` while keeping `destZ = mapZ - 1`, then calls `Creature::MoveTo` (`0x0050fae0`).
3. **Native port:** Pure-native rule implemented in `game/simulation/pe32_evt_vm.hpp/.cpp` (`pe32EvtEvaluateHermesDeparture`) and wired into `CampaignMissionSession::acknowledgeDialogue` / auto-acknowledged `applyDialogue` in `apps/native-encounter/campaign_mission.cpp` and `apps/native-encounter/campaign_mission_actions.cpp`.
---

## 8. Group 1 (250–499 B Band) Mission Outcome, Area Center & Tutorial Dispatch (`0x0056ba90`, `0x0056c060`, `0x0056c290`, `0x0056c7a0`)

Recovered from static disassembly of `Chaos.exe` (`40209ca7`) and anchored in `tools/verify-pe32-evt-vm.py`:

1. **`ScriptManager::FindLocationCenter` (`0x0056ba90..0x0056bbb0`):**
   - Searches named EVT areas (`0x006cbb52`, stride `0x48`) after `0x004ef2c0` endpoint reordering + toroidal XY wrap.
   - Computes X midpoint as `(x0 + x1) / 2` when `x0 <= x1`, or `(x0 + x1 + mapW) / 2` minus `mapW` while `>= mapW` when `x0 > x1` (seam wrap); symmetrically for Y with `mapH`.
   - **Z (`0x0056bba1`):** always returns floor endpoint **`z0`** (`[ebp + 0x08]`), never `(z0 + z1) / 2` (affects `361/2,020` shipped `.evt` areas).
2. **`ScriptManager::OnInterfaceCommand` (`0x0056c060..0x0056c185`, jump table `0x0056c188`):**
   - Scans valid active (`state == 1`) `DIALOGUE` (`type == 2`) events whose `TutorialCommand (+0x470) == cmd` and applies the exact `0x0056c188` per-command argument gate:
     - `1 (SPELL_SELECTED)`, `2 (SPELL_CAST)`: `tutorialSpell (+0x474) == -1 || arg1 == tutorialSpell`.
     - `3 (CREATURE_SELECTED)`, `4 (MOVEMENT_ORDER)`, `6 (ATTACK_ORDER)`, `7 (DRAG_SELECTION)`: `tutorialSelected (+0x478) == -1 || arg2 == tutorialSelected`.
     - `5 (FLYING_ORDER)`, `8 (ROOF_REMOVAL)`, `9 (MAP_ROTATED)`: unconditional match (ignores both arguments).
   - Completes matching active dialogue (`state = 2`), recomputes tutorial-watch flag `[this + 0x20]` (`0x0056c125..0x0056c169`), and transiently dispatches `0x00564e90(eventClass=9, 0, -1, cmd, arg1, arg2)` (matching `CheckEventConditions` switch `0x00566928` / `0x00566d3c`).
3. **`ScriptManager::OnActorDeath` (`0x0056c290..0x0056c3a7`):**
   - Species `27` (`0x1b` Hermes) early-outs (`0x51f5e0(0)` + `0x506d30()`) returning `1` without mission defeat.
   - Roster entries already at status `4` (`EXITED_FROM_BATTLE`) preserve status `4`, fire `0x00564e90(3, actor)`, and return `1` without defeat.
   - Otherwise marks status `2` (`DEAD_IN_BATTLE`), fires `0x00564e90(3, actor)`, and if `status == 2 && keyCharacter (+0x3c) != 0` sets **mission defeat (`0x006dbc27 = 1`)** formatting `CFG/battle defeat messages.cfg` `STR_01` (`"You let %s die."`, `0x00474b40(1)`).
4. **`ScriptManager::CheckCorneliusExit` (`0x0056c7a0..0x0056c952`, called by `0x004934f1`):**
   - Invoked when Cornelius finishes entering an exit portal (`0x004933d0`).
   - Scans valid `IDLE (state == 0)` `DIALOGUE (type == 2)` events with `DependentCharacter == "Cornelius"`, `DependentCharacterStatus == EXITED_FROM_BATTLE (4)`, and `SpeakingCharacter == "Cornelius"`.
   - Evaluates `CheckEventConditions` (`0x005654e0`), sets `canExit = 0` and concatenates `Speech + " "` on each passing gate, and unconditionally marks every matched gate event `COMPLETED (state = 2)` (`0x0056c8f9`).
   - If `canExit == 0`, sets **mission defeat (`0x006dbc27 = 1`)**, copies the concatenated defeat text via `0x00474b10`, and returns `0` so `0x004934fa` blocks victory (`0x006dbc25`).

---

## 9. Group 2 (100–249 B Band) EVT Script VM & Trap Helpers (`0x0056b690`, `0x0056bea0`, `0x0056c1b0`, `0x00568100`, `0x004f2eb0`)

Recovered from static disassembly of `Chaos.exe` (`40209ca7`) and anchored in `tools/verify-pe32-evt-vm.py`:

1. **`EventManager::IsPointInNamedRegion` (`0x0056b690..0x0056b781`, 242 B; callers `0x00565ff7`, `0x0056bdc8`):**
   - Scans `0x48`-byte map region boxes at `[0x006cbb52]` (count `[0x006cbb56]`), comparing `box+0x18` against `regionName`.
   - Applies inclusive toroidal wrap on X (`+0x00/+0x0c`: `[min, max]` when `min <= max`, else `x >= min || x <= max`), symmetric toroidal wrap on Y (`+0x04/+0x10`), and non-wrapping inclusive Z bounds (`+0x08/+0x14`).
   - Returns `1` on the first matching box containing `(x, y, z)`, else `0`. Ported in `pe32EvtPointInRegionBox` / `pe32EvtIsPointInNamedRegion` and wired into `ScenarioAreaBox::contains`.
2. **`EventManager::ArmyHasSpellCount` (`0x0056bea0..0x0056bf88`, 233 B; callers `0x005660a7` POSSESSED, `0x00566101` NOT):**
   - Resolves `armyName` via `0x00466900` (`0x00643a80`, stride `0x154`), scans all creatures in `0x006def58` (`0x0052a670`) requiring `active (+0x04) != 0`, `health (+0xe4) != 0`, `armyIndex (+0x174) == targetArmy`, and `slotCount (+0x178) != 0`.
   - Scans up to `42` (`0x2a`) inventory/spellbook slots via `0x00509790` (`+0x17c`, stride `0x18`), counting slots with `slot+0x14 != 0 && slot+0x00 == targetId`.
   - **Exact `0x0056bf6b` boundary:** returns `1` iff `count != 0 && count >= minCount` (even if `minCount <= 0`, `count == 0` returns `0`). Ported in `pe32EvtArmyHasSpellCount` and wired into `ScenarioRunner` `PossessingArmy` + `ArtefactNumber` evaluation.
3. **`ScriptManager::IsInterfaceCommandRestricted` (`0x0056c1b0..0x0056c283`, 181 B + jump table `0x0056c268`; caller `0x004fdc97` for `SPELL_CAST`):**
   - Scans `ScriptEvent`s for the first event with `valid != 0`, `state == 1` (`Active/Paused`), `eventType == 2` (`DIALOGUE`), and `tutorialCommand (+0x470) != 0`. Returns `0` (allowed) if none exists.
   - Otherwise returns `1` (restricted) if `tutorialCommand != cmd`, or switches on `cmd - 1` across the 7-slot jump table `0x0056c268`:
     - `1 (SPELL_SELECTED)`, `2 (SPELL_CAST)` (`0x0056c20e`): allows (`0`) iff `tutorialSpell (+0x474) == -1 || arg1 == tutorialSpell`.
     - `3 (CREATURE_SELECTED)`, `4 (MOVEMENT_ORDER)`, `6 (ATTACK_ORDER)`, `7 (DRAG_SELECTION)` (`0x0056c22b` / `0x0056c248`): allows (`0`) iff `tutorialSelected (+0x478) == -1 || arg2 == tutorialSelected`.
     - `5 (FLYING_ORDER)` (`0x0056c260`) and `> 7` (`ROOF_REMOVAL`, `MAP_ROTATED`): returns `1` (restricted).
   - Ported in `pe32EvtIsInterfaceCommandRestricted` and wired into `ScenarioRunner::isInterfaceCommandRestricted`, `CampaignMissionSession::isInterfaceCommandRestricted`, and `EncounterScene::cast` / `castAtCell`.
4. **`EventManager::ProcessTriggerType10` (`0x00568100..0x005681ef`, 240 B; caller `0x00568266` in dialogue-close callback `0x005681f0`):**
   - Evaluates `0x00565180(ev, 0x0a, 0)` (handler `0x00565220`: `valid != 0 && state == 0 && eventType == 2 (DIALOGUE)`) and `CheckEventConditions` (`0x005654e0`).
   - When `skipDialogueChain ([this+0x24]) != 0` (set at `0x0046c49a`), repeatedly completes the first matching idle `DIALOGUE` with `prePause (+0x10) == 0` via `CompleteEvent` (`0x00564d60`) + `DispatchHermesDeparture` (`0x00568290`), restarting from index `0` while `postPause (+0x18) == 0` and returning `0`.
   - When `[this+0x24] == 0`, executes the first matching idle `DIALOGUE` via `ExecuteEvent` (`0x00566d80`) and returns `1` iff `prePause == 0` (keep dialogue box open), else `0`.
   - Ported in `pe32EvtProcessTriggerType10` and wired into `ScenarioRunner::processDialogueChain` and `CampaignMissionSession::acknowledgeDialogueAndChain`.
5. **`Map::RemoveAnimatedTile` (`0x004f2eb0..0x004f2f14`, 101 B; callers `0x0056a385` CREATION, `0x0056a542` DESTRUCTION in `0x00569c80`):**
   - Searches circular doubly-linked animated-tile list `[map+0x7e8]` for `MapCell*`; if present, clears animated bit `0x0008` (`and word [cell+0xa], 0xfff7`), calls `MapCell::SetTerrain` (`0x004eb710`), unlinks/frees node (`0x00597870`), and decrements `[map+0x7ec]`.
   - Ported in `pe32MapRemoveAnimatedTile` (`game/simulation/pe32_doors_traps_ai.{hpp,cpp}`) and wired into `CampaignMissionSession::applyTerrainTrap` (`apps/native-encounter/campaign_mission_traps.cpp`) to clear `kPe32MapCellFlagAnimated` (`0x0008`).

---

## 10. Slice 1B Complete EVT Script VM Switch Audit (13 Core + 4 Helper Switches)

Exhaustive jump-table audit of `Chaos.exe` (`40209ca7`) across `0x0055a650..0x0056c960`, anchored in `tools/verify-pe32-evt-vm.py` and implemented in `game/simulation/pe32_evt_vm.{hpp,cpp}`, `game/simulation/scenario_runner.{hpp,cpp}`, and `apps/native-encounter/campaign_mission*.cpp`:

| # | Function | Jump VA → Table VA | Switched Field (Slots) | Key Verified Semantics |
|---|---|---|---|---|
| 1 | `0x0055a650` `Script::Load` | `0x0055d465` → `0x005606c8` | `EventType - 1` (`1..9`, 9) | Per-type INI key loader; enum tokens matched via case-sensitive `strstr` (`0x0059dac0`), so `MAGIC_SWORD`→`SWORD`, `MAGIC_WINGS`→`WINGS`, and `TrapTarget = CREATURE_TYPE`→`6` (`0x0055fc73`). |
| 2 | `0x00560eb0` `ValidateEvent` | `0x00560f6b` → `0x00564874` | `EventType` (`0..9`, 10) | Load-time semantic validation per `EventType`. |
| 3 | `0x00560eb0` `ValidateEvent` | `0x005611c7` → `0x0056489c` | Command `DestinationType - 1` (`1..5`, 5) | `1=CHARACTER, 2=LOCATION, 3=ARTEFACT, 4=RANDOM, 5=PORTAL`. |
| 4 | `0x00560eb0` `ValidateEvent` | `0x005626cf` → `0x005648b0` | Trap `TrapTarget - 1` (`1..7`, 7) | `1=CHARACTER, 2=LOCATION, 3..5=invalid, 6=CREATURE_TYPE, 7=ACTIVE`. |
| 5 | `0x00564e90` `DispatchTrigger` | `0x00564ead` → `0x00565158` (+idx `0x00565168`) | `triggerClass - 1` (`1..9`, 9) | `1..3` general scan; `6..7` artefact pickup/use (`0x00564feb`, increments `event+0x24`); `9` UI command (`0x00564f1a`); `4,5,8` no-op. |
| 6 | `0x00565180` `CheckTriggerPrecond` | `0x005651b0` → `0x005654b8` | `triggerClass - 1` (`1..10`, 10) | `1` tick poll (`COMMAND` `%20==0`; excludes spatial/UI/`USED`/`PICKED_UP`); `2` tile entry (`DeathActivate==0`); `3` actor death (`PORTAL` or `DeathActivate!=0`); `4` idle `COMMAND`; `5,8` false; `6/7` artefact `PICKED_UP`/`USED`; `9` `InterfaceCommand!=0`; `10` `DIALOGUE`. |
| 7 | `0x005654e0` `CheckEventConditions` | `0x0056576b` → `0x00566d08` | `DependentCharacterStatus - 1` (`1..7`, 7) | Strict `1..5`; `6 (DEPLOYED_IN_BATTLE)` admits `{1, 2, 4}`; **`7 (NOT_ALIVE_IN_BATTLE)` at `0x005657ea` has an original `Chaos.exe` bug** (`cmpl $1; jne return_0`, checking `== 1` instead of `!= 1`; 0 occurrences in shipped scripts). |
| 8 | `0x005654e0` `CheckEventConditions` | `0x00565f4f` → `0x00566d24` | `ArtefactStatus (+0x13c) - 1` (`1..6`, 6) | `1 (EXISTS)` ground-only `count >= ArtefactNumber`; `2/3 (POSSESSED/NOT)` empty-`PossessingArmy` pass-through else `0x0056bea0`; `4 (AT_LOCATION)` `0x0056b690` `>= ArtefactNumber`; `5/6 (USED/PICKED_UP)` `triggerClass 7/6` + `event+0x24 >= ArtefactNumber`. |
| 9 | `0x005654e0` `CheckEventConditions` | `0x0056694a` → `0x00566d3c` | `InterfaceCommand (+0x27c) - 1` (`1..7` + `8..9`, 7) | `1,2` check spell (`+0x280`); `3,4,6,7` check creature (`+0x284`); `5,8,9` ignore args. |
| 10 | `0x005654e0` `CheckEventConditions` | `0x00566c30` → `0x00566d58` | `DIALOGUE` `SpeakerStatus (+0x30c) - 1` (`1..7`, 7) | Non-roster speakers pass unconditionally (`0x00566bfc`); literal `"Hermes"` bypass (`0x00566c37`) applies **only** to case `1 (ALIVE_IN_BATTLE)`; strict `2..5`; `6` admits `{1,2,4}`; `7` shares `0x00566c70` (`== 1`, same original bug). |
| 11 | `0x00566d80` `ExecuteEvent` | `0x00566dad` → `0x00566e24` | `EventType` (`0..9`, 10) | `COMMAND` bypasses `PrePause`; slot `7` gap; `FLAG` clears then sets `0x006f3808[0..59]`. |
| 12 | `0x00569c80` `ExecuteTrap` | `0x00569cde` → `0x0056a898` | `TrapTarget (+0x330) - 1` (`1..7`, 7) | `1 (CHARACTER)` uses live pos or cached death/exit coords (`+0x2c..+0x34`) for statuses `2/4`; `2 (LOCATION)` `0x0056ba90`; `3..5` no-op; `6 (CREATURE_TYPE)` & `7 (ACTIVE)` use triggering actor. `TrapSpell != -1` (`0x00569cc4`), `TerrainEvent != 0` (`0x0056a1cd`), and `Poison/Promotion` (`0x0056a6ae`) are mutually exclusive `if / else if / else` arms (only Poison + Promotion run sequentially in the final `else`). |
| 13 | `0x00569c80` `ExecuteTrap` | `0x0056a429` → `0x0056a8b4` | Stitched section orientation (`0..3`, 4) | Selects `terrainDef` variant `0→+0x84, 1→+0x90, 2→+0x8c, 3→+0x88` via section lookup `0x0053f980`; clears `0xfe7f` (never sets `0x4000`). |
| *14–15* | *`0x005606f0` `PostLoadInit`* | `0x0056074b` → `0x00560e6c`, `0x00560781` → `0x00560e84` | Roster slot (`0..5`), `EventType-1` (`1..8`) | Seeds 6-slot script roster at `ALIVE_IN_CAMPAIGN (3)`. |
| *16–17* | *`0x0056c060`, `0x0056c1b0`* | `0x0056c0a0` → `0x0056c188`, `0x0056c207` → `0x0056c268` | `TutorialCommand (+0x470) - 1` (`1..7`) | Active tutorial dialogue dismissal & command restriction gate. |
