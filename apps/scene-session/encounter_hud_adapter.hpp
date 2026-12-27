#pragma once

#include "encounter_scene.hpp"
#include "../gameplay-hud/hud_snapshot.hpp"
#include "../native-encounter/encounter_types.hpp"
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
  std::vector<int> wizardPortraitIndices;
  std::vector<int> wizardColourIndices;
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
  std::optional<game::Point> destinationCell;
  bool queued = false;
};

struct NativeGroupedOrderLine {
  NativeOrderLineKind kind = NativeOrderLineKind::move;
  QPointF from;
  QPointF to;
  unsigned memberCount = 1;
  bool queued = false;
};

// Collect active move/attack/follow order lines for selected living owned units
// in scene coordinates using the active camera projection and interpolated 3D
// center-of-mass anchors. Read-only: never mutates or steps the simulation.
std::vector<NativeOrderLine> collectNativeOrderLines(
    const EncounterScene &scene,
    const std::vector<SceneIdentity> &selection);

// Collapse selected-unit order lines into clean presentation arrows:
// - Move orders whose destination cells form an adjacent cluster (Chebyshev
//   XY <= 2, |dz| <= 2, covering Line/Column formations of 1x1 and 2x2 units)
//   merge into a single line from group center of mass to formation center.
// - Attack and Follow orders merge when sharing the exact projected target.
std::vector<NativeGroupedOrderLine> groupNativeOrderLines(
    const std::vector<NativeOrderLine> &lines,
    int mapWidth = 0,
    int mapHeight = 0);

// Autonomous retreat / escape / return status badges for living owned units
// (behavior == 11 with substate 2=retreat, 6=escape, 7=return).
enum class NativeCreatureStatusKind : std::uint8_t {
  retreat = 1,
  escape = 2,
  returning = 3,
};

struct NativeCreatureStatus {
  std::uint32_t slot = 0;
  NativeCreatureStatusKind kind = NativeCreatureStatusKind::retreat;
  std::uint32_t type = 0;
  std::uint32_t targetType = 0; // threat species + 1, or 0 if none/hidden
  QPointF anchor;               // projected actor center of mass in scene coords
  bool selected = false;
};

struct NativeStatusOverlayState {
  std::optional<QPointF> cursorScenePos; // hover position in scene coordinates
  std::uint64_t sessionNonce = 0;
  std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint8_t>, qint64> startedMs;
  qint64 nowMs = 0;
  bool anyPulsing = false;
};

// Collect autonomous retreat/escape/return status entries for all living owned
// units (regardless of selection). Read-only: never mutates or steps simulation.
std::vector<NativeCreatureStatus> collectNativeCreatureStatuses(
    const EncounterScene &scene,
    const std::vector<SceneIdentity> &selection);

// Player-facing explanation label for a status badge (never invents fear cause).
QString nativeCreatureStatusLabel(const NativeCreatureStatus &status);

// Draw battlefield unit health bars, power-site diamond, veterancy/Blood Lust pips,
// selected-unit order lines, autonomous status badges, and selection rings over either
// native scene coordinates (empty targetRect) or a scaled viewport imageRect.
void paintEncounterOverlays(QPainter &painter, const EncounterScene &scene,
                            const std::vector<SceneIdentity> &selection,
                            encounter::BattleMode mode,
                            const QRectF &targetRect = {},
                            bool showCreatureTitles = false,
                            NativeStatusOverlayState *statusState = nullptr,
                            const std::vector<int> *wizardColourIndices = nullptr);

} // namespace mnm::scene
