# Native Simulation & Spells Coverage Ledger

Record new native simulation, spell dispatch/effects, campaign persistence, and
world-state milestones here (newest first).

## Full installed map + MPS loader & resident `LiveSession` hot-path removal, 2026-12-15

Removed the `32×32` `CPsec01` crop lock, added full installed multi-realm `.map` +
`.mps` loading (`MNMMAP01`), and eliminated per-tick `CMD1` encode/decode and
O(W×H×Z) per-query geometry refresh on the native simulation hot path:

- **O(1) cell-epoch geometry sync & resident `LiveSession`
  (`apps/command-session/{native_state.hpp,native_geometry.{hpp,cpp},native_regional_graph.cpp,runtime.{hpp,cpp},codec.cpp}`):**
  - Added transient `NativeProviderState::cellEpoch` and `NativeCreatureGeometry::sync()`
    / `syncCell(idx)` so `view()` / `snapshot()` avoid rescanning all `W×H×Z`
    cells when occupancy/terrain has not changed, while `reserve()` and
    `editNativeTerrain()` keep geometry synchronized incrementally.
  - Added `command_session::LiveSession` holding resident `Continuation` and
    bound `Hooks` across ticks, with in-place transactional command rollback
    (preserving `continuation()` address stability) and on-demand `CMD1`
    `exportState()` producing byte-identical `game::State` snapshots to
    `CreatureRuleSession`.
  - Raised `CMD1` cell vector limits from `65,536` to `524,288` cells
    (`128×128×32`) and encoded continuation payload limit from `1 MiB` to
    `16 MiB` to serialize full `100×100×23..25` worlds.
- **Full-map navigation projection & cross-realm `.map`/`.mps` loader
  (`apps/world-scene/map_navigation.{hpp,cpp}`,
  `apps/native-encounter/{realm_map.{hpp,cpp},encounter.hpp,profile.cpp,combat.cpp,navigation.cpp,main.cpp,CMakeLists.txt}`):**
  - Added `scene::projectFullMapNavigation` (up to `256×256×32` / `524,288`
    cells, preserving `projectMapNavigation` unchanged for bounded crop callers).
  - Added portable `MNMMAP01` input pack (`loadRealmMapSkirmishInputs` /
    `decodeRealmMapSkirmishInputs`), `.mps` wizard/creature/artifact/power-point
    parsing, connected walkable-component placement around MPS anchors, optional
    world-scale tiling, `encounter::createLive(...)`, and `native-encounter run-map`.
- **Headless verification (Clang 22.1.8, zero Qt/OpenGL/Wine):**
  - `native-full-map-test` (Release): `6/6` installed realms across Celtic, Greek,
    and Medieval (`CFsec01` `40×40×19`, `CPsec01` `40×40×23`, `CSsec00`
    `40×40×23`, `GPsec01` `40×40×24`, `MCsec00` `40×40×15`, `MFsec01` `20×20×25`,
    `128` MPS anchors, `2,304` ticks, `65` hits, byte-for-byte cold resume on
    every realm); `LiveSession` vs `CreatureRuleSession` byte-for-byte identical
    on full `40×40×23` `CPsec01` with `14.8×` speedup (`395 ms` → `26 ms`);
    `100×100×23` (`230,000`-cell) 8-actor world benchmark ran `256` ticks in
    `18 ms` (`14,222 ticks/sec`) with `5,489 KiB` cold checkpoint round-trip.
  - ASan + UBSan: `native-full-map-test`, `native-species-skirmish-test`,
    `native-command-session-test`, and `native-creature-providers-test` all
    passed cleanly.
  - Regression checks: `native-species-skirmish-test` (`9/9` species),
    `native-encounter-test`, `native-owner-skirmish-test` (`28,149` checks),
    `native-wizard-encounter-test` (`426,277` checks), all 5 `command-session`
    unit suites, `native-encounter run-map` → `resume`, and `apps/scene-session`
    (`mnm-encounter-scene`, `mnm-battle-viewer`, `native-encounter-viewer`,
    `347/347`) all passed.
  - Scope boundary: ordinary living physical ground melee species and headless
    native sessions; dynamic actor pools, flying/ranged/undead species, full
    wizard spellbook, and `live_equivalence` / `live_replacement` remain unpromoted.

## Data-driven ordinary ground species roster & headless multi-species test rig, 2026-12-15

Added a data-driven ordinary ground species loader (`apps/native-encounter/species.{hpp,cpp}`,
portable `MNMSPC01` input format) and fast headless multi-species test rig
(`tests/native-species-skirmish-test.cpp`, `native-encounter run-species`) without
rendering or Wine:

- **Species loader & catalog (`apps/native-encounter/species.{hpp,cpp}`,
  `apps/native-encounter/encounter.hpp`, `apps/command-session/native_wizard_state.hpp`):**
  loads all 9 installed ordinary living physical ground melee species (`1` Brownie,
  `2` Centaur, `3` Elf, `5` Hero, `7` Unicorn, `16` Basilisk, `17` Crocodile,
  `19` Faun, `21` Troll) directly from installed `CFG/Encrypted/creature.cfg`,
  `CFG/Encrypted/HTH.cfg`, and `Creatures/*.ani` (covering `1×3`, `1×4`, `2×2`,
  `2×3`, and `2×4` footprints and swimming modes `1` and `3`), failing closed on
  flyers, ranged, undead/non-physical, and malformed inputs.
- **Generalized encounter combat & navigation (`apps/native-encounter/{profile,combat,navigation,main}.cpp`):**
  routed `MNMSPC01` through `decodeInputs`, per-actor `maximumHealth` / `HTH_Matrix` /
  `Stun_Matrix` melee lookup, footprint-aware stand placement, regional navigation /
  owner visibility config loading, and `native-encounter run-species` + `resume`.
- **Headless verification (Clang 22.1.8, zero Qt/OpenGL/Wine):**
  - `native-species-skirmish-test` (Release): `9/9` species across `6` matchups
    (mixed footprints + 3v3 with regional navigation/owner visibility + ordered
    attacks on timid species + cold installation-free checkpoint resume +
    determinism + `21` negative controls), `3,915` ticks, `96` hits, `6` deaths,
    `17` stuns, `5` knockbacks (`491 ticks/sec`).
  - `native-species-skirmish-test` (ASan + UBSan): clean pass (`288 ticks/sec`).
  - Regression checks: `native-installed-encounter`, `native-owner-skirmish-test`
    (`28,149` checks), `native-wizard-encounter-test` (`426,277` checks), all 5
    `command-session` unit suites, `native-encounter run-species` → `resume`, and
    `apps/scene-session` (`mnm-encounter-scene`, `mnm-battle-viewer`,
    `native-encounter-viewer`, `345/345`) all passed.
  - Scope boundary: ordinary physical ground melee species on bounded `CPsec01`
    crops only; flyers, ranged/undead species, full-map `.mps` loading, dynamic
    actor pools, and `live_equivalence` / `live_replacement` remain unpromoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
