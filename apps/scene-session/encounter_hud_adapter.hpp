#pragma once

#include "encounter_scene.hpp"
#include "../gameplay-hud/hud_snapshot.hpp"
#include "../native-encounter/encounter.hpp"
#include <QPoint>
#include <QRectF>
#include <QString>
#include <optional>
#include <vector>

class QPainter;

namespace mnm::scene {

// Presentation/control state held by the viewer shell outside the simulation.
struct EncounterHudViewState {
  std::uint64_t revision = 0;
  encounter::BattleMode mode = encounter::BattleMode::standard;
  bool paused = true;
  double speedMultiplier = 1.0;
  bool commanderEnabled = false;
  hud::Formation formation = hud::Formation::line;
  hud::Stance stance = hud::Stance::aggressive;
  hud::CommanderDirective directive = hud::CommanderDirective::none;
  std::optional<unsigned> aimingSpellId;
  std::vector<SceneIdentity> selection;
  std::optional<SceneIdentity> hoveredUnit;
  QPoint hoverScreenPos;
  QString feedbackMessage;
  std::optional<hud::HudDialogueCard> dialogue;
};

// Conversions between SceneIdentity and semantic hud::UnitId.
inline hud::UnitId toHudUnitId(SceneIdentity id) {
  return {static_cast<std::uint32_t>(id.family), id.slot, id.generation};
}

inline SceneIdentity fromHudUnitId(hud::UnitId id) {
  return {static_cast<game::Family>(id.family), id.slot, id.generation};
}

inline encounter::Formation toEncounterFormation(hud::Formation f) {
  return f == hud::Formation::column ? encounter::Formation::column : encounter::Formation::line;
}

inline encounter::Directive toEncounterDirective(hud::CommanderDirective d) {
  switch (d) {
  case hud::CommanderDirective::guard:
    return encounter::Directive::guard;
  case hud::CommanderDirective::patrol:
    return encounter::Directive::patrol;
  case hud::CommanderDirective::none:
  case hud::CommanderDirective::stop:
  default:
    return encounter::Directive::automatic;
  }
}

// Read-only hover cursor and tooltip hint for a viewport pixel (actors,
// open mission portals, chests, pickups, destructible world objects, ground).
struct EncounterHoverHint {
  hud::CursorKind cursor = hud::CursorKind::normal;
  QString label;
};

EncounterHoverHint resolveEncounterHoverHint(const EncounterScene &scene, int x, int y,
                                             bool hasFriendlySelection = false);

// Build a read-only semantic HudSnapshot from the committed EncounterScene state.
// Never mutates or steps the simulation.
hud::HudSnapshot buildEncounterHudSnapshot(const EncounterScene &scene,
                                           const EncounterHudViewState &view);

// Active order line categories for selected living owned units (wizard and creatures).
enum class NativeOrderLineKind : std::uint8_t {
  move = 1,
  attack = 2,
  follow = 3,
};

struct NativeOrderLine {
  std::uint32_t slot = 0;
  NativeOrderLineKind kind = NativeOrderLineKind::move;
  QPointF from;
  QPointF to;
};

// Collect active move/attack/follow order lines for selected living owned units
// in scene coordinates using the active camera projection and interpolated fine
// anchors. Read-only: never mutates or steps the simulation.
std::vector<NativeOrderLine> collectNativeOrderLines(
    const EncounterScene &scene,
    const std::vector<SceneIdentity> &selection);

// Draw battlefield unit health bars, power-site diamond, veterancy/Blood Lust pips,
// selected-unit order lines, and selection rings over either native scene coordinates
// (empty targetRect) or a scaled viewport imageRect.
void paintEncounterOverlays(QPainter &painter, const EncounterScene &scene,
                            const std::vector<SceneIdentity> &selection,
                            encounter::BattleMode mode,
                            const QRectF &targetRect = {},
                            bool showCreatureTitles = false);

} // namespace mnm::scene
