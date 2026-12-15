# Native In-World Gameplay HUD (`mnm-gameplay-hud`)

Composable Qt6 gameplay HUD and native input router driven strictly by a
read-only semantic HUD snapshot (`mnm::hud::HudSnapshot`).

## Ownership Boundaries

- **Presentation-only library:** `mnm-gameplay-hud` depends only on `Qt6::Widgets`
  and never references PE32 addresses, Wine/X11 handles, `Chaos.exe` wire layouts,
  or simulation internals (`World`, `Continuation`).
- **Read-only snapshot contract:** `hud_snapshot.hpp` defines immutable value
  structs for wizard vitals, talismans/spells, minimap terrain/visibility,
  selected units, commander state, dialogue cards, objectives, alerts, and
  battle outcomes.
- **Semantic intents:** widgets emit typed Qt signals (camera pan/rotate/minimap
  move, actor/box select, move/attack/guard/patrol/stop orders, spell cast,
  dialogue skip, play/pause/speed, outcome handoff). The session/application
  adapter validates and commits commands against the native simulation.

## Components

| File | Responsibility |
| --- | --- |
| `hud_snapshot.hpp` | Read-only semantic snapshot and value contract |
| `minimap_widget.*` | Terrain + fog/visibility + unit/wizard/Place-of-Power markers; left-click/drag camera move, right-click orders |
| `wizard_spell_bar.*` | Wizard HP/mana/regen/Place-of-Power badge, control limit, equipped talismans, castable spell bar with cooldown/mana gating & hotkeys |
| `selection_panel.*` | Single-unit portrait/HP/statuses/veterancy/orders, multi-selection roster, commander orders (formation/stance/guard/patrol/stop), floating hover tooltip |
| `mission_overlay.*` | Pause/speed/tick controls, objectives & timer readout, alert/feedback strip, in-world dialogue card with skip, victory/defeat banner handoff |
| `native_input_router.*` | Bounded Windows `.cur` loader + direct Qt mouse/keyboard router (click, box-drag, hover, contextual cursors, pan/rotate, hotkeys, focus/suspension lifecycle) |
| `gameplay_hud.*` | Top-level `GameplayHudWidget` composing all HUD widgets around a viewport |

## Build and Test

```sh
cmake --preset gameplay-hud
cmake --build --preset gameplay-hud
ctest --preset gameplay-hud
```

The standalone widget/input suite (`tests/gameplay-hud-test.cpp`) runs under
`QT_QPA_PLATFORM=offscreen` with synthetic snapshots and mock adapters. Native
simulation integration lives in `apps/scene-session/` (`EncounterHudAdapter` and
`BattleViewer`).
