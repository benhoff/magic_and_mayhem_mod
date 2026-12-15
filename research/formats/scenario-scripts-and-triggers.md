# Scenario Scripts, Realm Diplomacy & MPS/EVT Trigger Inventory

Reviewed 2026-12-15. Offline native parser, cross-reference inspector, and
complete installed-corpus inventory for Magic & Mayhem (1998) scenario data
(`Realms/*/*Script*.CFG`, `Realms/*/{Celtic,Greek,Medieval,Multiplayer}.cfg`,
`Realms/**/*.mps`, and `Realms/**/*.evt`).

Scope and provenance boundary: this milestone covers read-only owned C++
parsing, static dependency/location cross-checking, and installed-asset
inventory verification. Original PE32 script VM execution, runtime trigger
evaluation, entity spawning, and `live_equivalence` / `live_replacement` remain
separate S7 runtime work.

## Corpus Totals (Verified Against Installed Media)

All counts below were independently confirmed by both native
`mnm-scenario-inspect inventory` (C++17, Clang 22.1.8) and
`tests/test-scenario-inventory.py` against `working/game-nocd` with all 2,927
immutable originals passing `./tools/original-manifest.sh verify`:

| Asset family | Files | Records / entries | Key finding |
| --- | ---: | ---: | --- |
| `Realms/**/*.mps` | 683 | 9,464 placements | 100% fall in kinds 1–6 (0 undefined, 0 unknown) |
| `Realms/**/*.evt` | 685 | 2,020 trigger areas | 1,606 unique area names |
| `Realms/*/*Script*.CFG` | 60 | 4,055 `[EVENT_N]` sections | 9 `EventType`s, 164 distinct keys, 0 dangling `Complete*`/`Incomplete*` deps |
| `Realms/*/{Celtic,Greek,Medieval,Multiplayer}.cfg` | 4 | 85 `[REGIONN]` sections | 203 `Army_N` diplomacy rows, 0 malformed values |

## 1. MPS Placement Semantics (`MpsKind` 1–6)

Raw binary decoding remains owned by [assets/mps.hpp](../../assets/mps.hpp)
(`mnm-mps-loader`; see [mps-native-loading.md](mps-native-loading.md)).
`classifyMpsPlacement()` and `summarizeMpsAsset()` in
[assets/scenario_script.hpp](../../assets/scenario_script.hpp) provide a
read-only semantic projection over all 9,464 installed records:

| Kind | Semantic name | Installed records | Observed `parameters[0..5]` distribution |
| ---: | --- | ---: | --- |
| 1 | `friendly_wizard` | 408 | `p[0]=0`; `p[1]∈{1,50,100}` (chance/weight); `p[2]∈{0,1}`; `p[3]∈{0,10}`; `p[4..5]=0` |
| 2 | `enemy_wizard` | 261 | `p[0]=0`; `p[1]∈{1,100}`; `p[2]∈{0,1,2,3}` (army/slot hint; 244 are `2`); `p[3..5]=0` |
| 3 | `multiplayer_wizard` | 821 | `p[0]=0`; `p[1]∈{1,50,100}`; `p[2]∈{0,1}`; `p[3..5]=0` |
| 4 | `creature` | 1,572 | `p[0]` = 19 distinct `creature.cfg` species IDs; `p[1]∈[15..100]` (spawn chance); `p[2]∈[0..6]` (army/group); `p[3]∈[0..50]` (wander radius); `p[4],p[5]∈{0,1}` |
| 5 | `artifact` | 3,101 | `p[0]` = 88 distinct item IDs (`0..121`, top: `19`×966, `61`×781); `p[1]∈[1..100]` (spawn chance); `p[2]` (35 values); `p[3]∈{-1,0,2,4,5}`; `p[4]=0`; `p[5]∈{0,1}` |
| 6 | `place_of_power` | 3,301 | `p[0]=0`; `p[1]∈{1,50,100}`; `p[2]∈{0,1,19}`; `p[3]∈{-1,0,5}`; `p[4..5]=0` |

Installed creature species IDs observed in `kind == 4` `parameters[0]` (19 IDs):
`1, 2, 3, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 23`.

## 2. Scenario Event Scripts (`Realms/*/*Script*.CFG`)

The 60 installed script files span Celtic (`CelticScript1..9.CFG`), Greek
(`GreekScript1..12.CFG`), Medieval (`MedievalScript1..16.CFG`), and Multiplayer
(`23` `MultiplayerScript*.CFG` files).

### Grammar and multi-line continuations

- Plain Latin-1 text with `[EVENT_N]` section headers (positive decimal `N`)
  and `Key = Value` lines (ASCII case-insensitive keys).
- **Multi-line continuations:** 527 lines across the installed corpus omit `=`
  and continue the immediately preceding `Speech` (325 lines), `COMMENT` (124
  lines), or `Comments` (78 lines) value. The native parser joins these with
  `\n` into the preceding field while still rejecting stray non-`=` lines after
  any other key.
- **Semicolons:** zero installed script lines contain `;`; leading-`;` lines are
  skipped as comments without truncating dialogue punctuation.
- **No NUL bytes:** rejected strictly as `malformedData`.

### Event types (4,055 sections)

| `EventType` | Count | Primary purpose |
| --- | ---: | --- |
| `DIALOGUE` | 1,515 | Character/Hermes speech scrolls, portraits, camera illumination, sound cues |
| `DEPLOYMENT` | 877 | Spawn wizards/creatures/artefacts into armies with HP/mana/buffs/ranks/wander |
| `TRAP` | 774 | Cast spells (`TrapSpell`) or mutate terrain (`DESTRUCTION` / `CREATION`) at `.evt` areas |
| `NULL` | 286 | Sync/gate nodes (includes 2 empty MP sections + 1 swapped `Valid`/`EventType` record) |
| `COMMAND` | 279 | Move/target/spell/artefact orders issued to named characters |
| `DIPLOMACY` | 149 | Army alliance changes (`Hostile`, `FirstArmy`/`SecondArmy`) or unit army transfer (`NewArmy`) |
| `EXPERIENCE` | 115 | Award XP (`ExperiencePoints`) and display objective text (`ExperienceText`) |
| `PORTAL` | 54 | Open/countdown exit portals at `.evt` locations or characters |
| `FLAG` | 6 | Set or clear persistent campaign/region flags (`SetFlag`, `ClearFlag`) |

### Trigger conditions & dependency DAG

Every `[EVENT_N]` may gate activation on:
- **Event DAG dependencies:** `Complete1..5` (`AllComplete`) and
  `Incomplete1..4` (`AllIncomplete`). Static validation across all 60 installed
  files finds **0 dangling event references and 0 self-references**.
- **Timing & difficulty:** `TimeElapsed`, `PrePause`, `PostPause`,
  `MinimumDifficulty`, `MaximumDifficulty`, `NumberOfActions`.
- **Spatial & entity triggers:** `TriggerLocation` / `DependentLocation`
  (`NotAtLocation`), `TriggerTarget` (`CREATURE_TYPE` / `CHARACTER`),
  `TriggerArmy`, `TriggerCharacter`, `TriggerCreatureType`,
  `ExcludeCreatureType`, `RangeCharacter` / `Range` / `OutOfRange`,
  `DependentCharacter` / `DependentCharacterStatus`, `MinimumHealth` /
  `MaximumHealth`, `MinimumMana` / `MaximumMana`, `ArtefactStatus` /
  `DependentArtefactStatus`, `CharacterDiscovered`, `ViewArmy` / `CanView`,
  `FlagSet`, `RegionComplete` / `RegionIncomplete`, `IsAligned` / `NotAligned`,
  and tutorial/interface predicates (`InterfaceCommand`, `TutorialCommand`,
  `TutorialSelected`, `TutorialSpell`, `CreatureSelected`).
- **Deployment status buffs are integer tick durations**, not booleans:
  `Bloodlust` (e.g. `5000`), `GorgonStare` (`10000`, `5000000`), `Haste`
  (`10000`), `Invisibility` (`10000`), `IronSkin` (`3000`, `10000`), and
  `MaxSpeed` (`300`).

### Documented shipped authoring quirks (438 diagnostics, 0 unrecognized keys)

The native parser preserves lossless `rawFields` and records structured
`ScenarioDiagnostic` entries for every shipped quirk rather than failing on
real game files:

| Diagnostic code | Count | Shipped examples |
| --- | ---: | --- |
| `typo_key_alias` | 412 | `Comments` (400), `Temporay` (7), `Hermes Wait` (3), `InitalMana` (1), `Completion Dependencies` (1) |
| `typo_enum_alias` | 14 | `SpeakerStatus = AILIVE_IN_BATTLE` (8), `DependentCharacterStatus = ALIVE_IN BATTLE` (6) → normalized to `ALIVE_IN_BATTLE` |
| `duplicate_event_id` | 5 | `Medieval/MedievalScript5.CFG` repeats `EVENT_48..52` (retained in file order) |
| `empty_field_value` | 3 | `MedievalScript9.CFG EVENT_1` (`Complete5 =`), `GreekScript3.CFG EVENT_37` (`Range =`), `CelticScript9.CFG` (`Completion Dependencies =`) |
| `empty_event_section` | 2 | `MultiplayerScript10.CFG EVENT_2` and `MultiplayerScript32.CFG EVENT_4` (marked `valid = false`) |
| `swapped_valid_and_event_type` | 2 | `Greek/GreekScript8.CFG EVENT_49` has `Valid = NULL` and `EventType = False` (marked `valid = false`) |

## 3. Script-to-EVT Location Cross-Reference Audit

Across all 60 scripts, **2,624** location fields (`DeploymentLocation`,
`TriggerLocation`, `TrapTargetLocation`, `SourceLocation`, `SpeechLocation`,
`DestinationLocation`, `DependentLocation`, `PortalLocation`,
`ArtefactLocation`, `ChangedLocation`) name `.evt` trigger boxes.
Case-insensitive matching against all 2,020 areas in the 685 installed `.evt`
files resolves **2,612 / 2,624 (99.54%)**.

The remaining **12** references are real shipped authoring omissions/mismatches
that S7 runtimes must tolerate without crashing:

| Script | Event | Field | Unresolved location name |
| --- | ---: | --- | --- |
| `Realms/Celtic/CelticScript7.CFG` | `EVENT_18` | `TrapTargetLocation` | `CF05 Hut Door` |
| `Realms/Medieval/MedievalScript14.CFG` | `EVENT_114` | `DependentLocation` | `MV26 Door Trigger 1` |
| `Realms/Medieval/MedievalScript14.CFG` | `EVENT_114` | `TrapTargetLocation` | `MV26 Door 1` |
| `Realms/Medieval/MedievalScript14.CFG` | `EVENT_115` | `DependentLocation` | `MV26 Door Trigger 2` |
| `Realms/Medieval/MedievalScript14.CFG` | `EVENT_115` | `TrapTargetLocation` | `MV26 Door 2` |
| `Realms/Multiplayer/MultiplayerScript36.CFG` | `EVENT_9` | `TriggerLocation` | `MV21 Door Trigger 1` |
| `Realms/Multiplayer/MultiplayerScript36.CFG` | `EVENT_9` | `TrapTargetLocation` | `MV21 Door 1` |
| `Realms/Multiplayer/MultiplayerScript37.CFG` | `EVENT_10` | `TriggerLocation` | `MV21 Door Trigger 1` |
| `Realms/Multiplayer/MultiplayerScript37.CFG` | `EVENT_10` | `TrapTargetLocation` | `MV21 Door 1` |
| `Realms/Multiplayer/MultiplayerScript39.CFG` | `EVENT_13` | `TrapTargetLocation` | `MC14 PoP Button Graphic 4` |
| `Realms/Multiplayer/MultiplayerScript39.CFG` | `EVENT_14` | `TrapTargetLocation` | `MC14 PoP Button Graphic 5` |
| `Realms/Multiplayer/MultiplayerScript39.CFG` | `EVENT_15` | `TrapTargetLocation` | `MC14 PoP Button Graphic 6` |

## 4. Realm Scenario & Diplomacy Metadata (`*.cfg`)

Complementing [assets/region_recipe.hpp](../../assets/region_recipe.hpp)
(terrain layout tuples), `decodeRealmScenarioCatalog()` /
`loadRealmScenarioCatalog()` parse scenario-level region settings across all
four realm catalogs (85 `[REGIONN]` entries total):

| File | Regions | `Army_N` rows | Diagnostics |
| --- | ---: | ---: | --- |
| `Realms/Celtic/Celtic.cfg` | 10 (`REGION0..9`) | 42 | 0 |
| `Realms/Greek/Greek.cfg` | 13 (`REGION0..12`) | 65 | 1 (`REGION9` line 365: `SptitePath`) |
| `Realms/Medieval/Medieval.cfg` | 17 (`REGION0..16`) | 96 | 0 (note `REGION1` line 75 uses leading `+`: `ArtefactDeployOffset_19 = +20`) |
| `Realms/Multiplayer/Multiplayer.cfg` | 45 (`REGION1..45`) | 0 | 1 (`REGION38` line 967: `SpritPath`) |

Each `Army_N` row follows `Name, ControlCode, Rel_0, Rel_1, ...` where each
relation token is `X` (self), `F` (friendly), or `E` (enemy); optional trailing
commas (such as Celtic `REGION2` `Army_3`) are ignored cleanly.

## Native API, Inspector & Validation

- Library: `mnm-scenario-script-loader` ([assets/scenario_script.hpp](../../assets/scenario_script.hpp),
  [assets/scenario_script.cpp](../../assets/scenario_script.cpp))
- CLI inspector: `mnm-scenario-inspect` ([assets/scenario_script_inspect_main.cpp](../../assets/scenario_script_inspect_main.cpp))
- Unit & corpus tests: [tests/scenario-script-loader-test.cpp](../../tests/scenario-script-loader-test.cpp),
  [tests/test-scenario-inventory.py](../../tests/test-scenario-inventory.py)

```bash
cmake -S assets -B working/build/assets -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build working/build/assets --target scenario-script-loader-test mnm-scenario-inspect --parallel 4
ctest --test-dir working/build/assets -R "scenario-script-loader|scenario-inventory-comparison" --output-on-failure
working/build/assets/scenario-script-loader-test working/game-nocd
python3 tests/test-scenario-inventory.py working/build/assets/mnm-scenario-inspect --installation working/game-nocd
working/build/assets/mnm-scenario-inspect inventory working/game-nocd
```
