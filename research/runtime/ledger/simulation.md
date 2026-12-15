# Native Simulation & Spells Coverage Ledger

Record new native simulation, spell dispatch/effects, campaign persistence, and
world-state milestones here (newest first).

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
