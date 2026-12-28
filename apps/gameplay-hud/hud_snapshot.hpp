#pragma once

#include <QColor>
#include <QImage>
#include <QMetaType>
#include <QPoint>
#include <QRectF>
#include <QString>
#include <array>
#include <cstdint>
#include <optional>
#include <tuple>
#include <vector>

namespace mnm::hud {

// Pure read-only semantic presentation values. Never carry engine pointers,
// PE32 addresses, Wine window handles, or C++ wire layouts across this boundary.

struct UnitId {
  std::uint32_t family = 0;
  std::uint32_t slot = 0;
  std::uint32_t generation = 0;

  bool operator==(const UnitId &other) const {
    return std::tie(family, slot, generation) ==
           std::tie(other.family, other.slot, other.generation);
  }
  bool operator!=(const UnitId &other) const { return !(*this == other); }
  bool operator<(const UnitId &other) const {
    return std::tie(family, slot, generation) <
           std::tie(other.family, other.slot, other.generation);
  }
};

struct CellCoord {
  int x = 0;
  int y = 0;
  int z = 0;

  bool operator==(const CellCoord &other) const {
    return x == other.x && y == other.y && z == other.z;
  }
  bool operator!=(const CellCoord &other) const { return !(*this == other); }
};

enum class Faction : std::uint8_t { friendly = 0, enemy = 1, neutral = 2 };

enum class Formation : std::uint8_t { line = 0, column = 1, wedge = 2, box = 3 };

enum class Stance : std::uint8_t { aggressive = 0, defensive = 1, holdGround = 2 };

enum class CommanderDirective : std::uint8_t { none = 0, guard = 1, patrol = 2, stop = 3 };

enum class BattleOutcome : std::uint8_t { playing = 0, victory = 1, defeat = 2 };

enum class SpellAlignment : std::uint8_t { law = 0, neutral = 1, chaos = 2 };

enum class AlertSeverity : std::uint8_t { info = 0, warning = 1, critical = 2, victory = 3, defeat = 4 };

enum class MinimapPingKind : std::uint8_t {
  order = 0,
  attackAlert = 1,
  placeOfPowerAlert = 2,
  info = 3,
  allyAlert = 4
};

struct HudMinimapPing {
  CellCoord cell;
  MinimapPingKind kind = MinimapPingKind::info;
  std::uint64_t createdMs = 0;
  std::uint32_t durationMs = 2400;
};

enum class CursorKind : std::uint8_t {
  normal = 0,
  select,
  move,
  attack,
  cast,
  invalidTarget,
  noMana,
  guard,
  patrol,
  dragBox,
  scrollLeft,
  scrollRight,
  scrollUp,
  scrollDown,
  scrollUpLeft,
  scrollUpRight,
  scrollDownLeft,
  scrollDownRight,
  noFire,
  pickupObject,
  openChest,
  hidden
};

struct HudStatusEffect {
  QString id;
  QString name;
  std::uint32_t remainingTicks = 0;
  bool beneficial = true;
  QColor badgeColor;
};

struct HudVeterancy {
  unsigned rank = 0;          // 0=Recruit, 1=Blooded, 2=Veteran, 3=Elite
  unsigned xp = 0;
  unsigned nextThreshold = 0; // 0 when at max rank
  QString rankName;
};

struct HudOrderSummary {
  QString activeText;
  std::vector<QString> queuedTexts;
  std::optional<UnitId> guardTarget;
  bool patrolling = false;
  bool pending = false;
};

struct HudUnitSnapshot {
  UnitId id;
  std::uint32_t type = 0;
  QString name;   // e.g. "Crocodile"
  QString title;  // e.g. "Your Crocodile #6"
  Faction faction = Faction::friendly;
  bool isWizard = false;
  bool selectable = true;
  bool selected = false;
  bool alive = true;
  unsigned health = 0;
  unsigned maxHealth = 1;
  CellCoord cell;
  QImage portrait;
  std::vector<HudStatusEffect> statuses;
  std::optional<HudVeterancy> veterancy;
  std::optional<HudOrderSummary> orders;
  Stance stance = Stance::aggressive;
};

struct HudPlaceOfPower {
  CellCoord cell;
  Faction owner = Faction::neutral;
  bool contested = false;
  std::optional<UnitId> holder;
  unsigned rate = 0;
  unsigned period = 0;
  unsigned nextPulse = 0;
  QString label;
};

inline constexpr unsigned kHudInventorySlotBase = 0x10000u;

struct HudSpellSlot {
  unsigned spellId = 0;
  QString name;
  QString hotkey;
  QString description;
  QString talismanName;
  SpellAlignment alignment = SpellAlignment::neutral;
  unsigned manaCost = 0;
  unsigned cooldownTicks = 0;
  unsigned cooldownTotal = 0;
  bool visible = true;
  bool unlocked = true;
  bool ready = true;
  bool hasEnoughMana = true;
  bool requiresTarget = true;
  bool targetsGround = false;
  QString targetPrompt;
  QImage icon;
  bool isItem = false;
  unsigned chargeCount = 0;
  unsigned inventoryIndex = 0;
  unsigned objectId = 0;
  unsigned castTicks = 0;
};

struct HudTalismanSlot {
  QString id;
  QString name;
  QString ingredientName;
  SpellAlignment alignment = SpellAlignment::neutral;
  std::vector<unsigned> spellIds;
};

struct HudRivalWizard {
  std::uint32_t owner = 0;
  QString name;
  Faction faction = Faction::enemy;
  bool alive = true;
  unsigned health = 0;
  unsigned maxHealth = 1;
  std::optional<unsigned> remainingLives;
};

struct HudPendingCast {
  unsigned spellId = 0;
  QString spellName;
  unsigned remainingTicks = 0;
  unsigned totalTicks = 0;
};

struct HudWizardSnapshot {
  std::optional<UnitId> id;
  QString name;
  QImage portrait;
  QImage manaOrb;
  unsigned health = 0;
  unsigned maxHealth = 1;
  unsigned mana = 0;
  unsigned maxMana = 1;
  int manaRegenPerPulse = 0;
  unsigned manaPulsePeriod = 0;
  unsigned nextManaPulse = 0;
  unsigned controlledCreatures = 0;
  unsigned controlLimit = 0;
  std::optional<unsigned> remainingLives;
  std::optional<unsigned> maxLives;
  unsigned enemyWizardHealth = 0;
  unsigned enemyWizardMaxHealth = 0;
  bool spellbookEnabled = false;
  int alignmentBalance = 0; // [-1000, 1000]: >0 Law, 0 Neutral, <0 Chaos
  std::optional<HudPendingCast> pendingCast;
  unsigned castInterruptions = 0;
  std::vector<HudRivalWizard> rivals;
  std::vector<HudTalismanSlot> talismans;
  std::vector<HudSpellSlot> spells;
  std::optional<unsigned> tutorialHighlightSpellId;
};

struct HudMinimapSnapshot {
  int mapWidth = 0;
  int mapHeight = 0;
  unsigned orientation = 0; // 0..3 matching TerrainCamera::view
  // Row-major mapWidth * mapHeight RGB565 terrain colors.
  std::vector<std::uint16_t> terrainRgb565;
  // Optional row-major mapWidth * mapHeight visibility: 0=unexplored, 1=explored, 2=visible.
  // Empty means full visibility.
  std::vector<std::uint8_t> visibility;
  // Camera viewport footprint in map cell coordinates (fractional).
  QRectF cameraViewportCells;
  // Exact 4 viewport screen corners (TL, TR, BR, BL) projected into fractional map cells.
  std::optional<std::array<QPointF, 4>> cameraViewportQuad;
  CellCoord cameraCenter;
};

struct HudDialogueCard {
  std::uint32_t sequence = 0;
  std::uint32_t conversation = 0;
  std::uint32_t page = 0;
  QString speaker;
  QString text;
  QImage portrait;
  bool canSkip = true;
};

struct HudObjective {
  QString id;
  QString text;
  bool completed = false;
  bool failed = false;
  bool primary = true;
  std::optional<std::uint32_t> remainingTicks;
};

struct HudAlert {
  std::uint64_t id = 0;
  QString text;
  AlertSeverity severity = AlertSeverity::info;
};

struct HudSnapshot {
  std::uint64_t revision = 0;
  std::uint32_t tick = 0;
  bool paused = true;
  double speedMultiplier = 1.0;
  BattleOutcome outcome = BattleOutcome::playing;
  QString outcomeTitle;
  QString outcomeDetail;
  QString missionTitle;
  HudWizardSnapshot wizard;
  HudMinimapSnapshot minimap;
  std::vector<HudUnitSnapshot> units;
  std::vector<HudPlaceOfPower> placesOfPower;
  std::vector<UnitId> selection;
  std::optional<HudUnitSnapshot> hoveredUnit;
  QPoint hoverScreenPos;
  std::optional<HudDialogueCard> dialogue;
  std::vector<HudObjective> objectives;
  std::optional<std::uint32_t> missionTimerTicks;
  QString missionTimerLabel;
  std::optional<HudAlert> activeAlert;
  bool commanderEnabled = true;
  Formation activeFormation = Formation::line;
  Stance activeStance = Stance::aggressive;
  std::optional<unsigned> aimingSpellId;
  CommanderDirective activeDirective = CommanderDirective::none;
  QString feedbackMessage;
  std::array<unsigned, 9> controlGroupCounts{};
  std::array<unsigned, 9> controlGroupHealthPct{};
  std::array<QString, 9> controlGroupSummaries{};
  std::optional<int> activeControlGroup;
  unsigned idleCreatureCount = 0;
};

} // namespace mnm::hud

Q_DECLARE_METATYPE(mnm::hud::UnitId)
Q_DECLARE_METATYPE(mnm::hud::CellCoord)
Q_DECLARE_METATYPE(mnm::hud::Formation)
Q_DECLARE_METATYPE(mnm::hud::Stance)
Q_DECLARE_METATYPE(mnm::hud::CommanderDirective)
Q_DECLARE_METATYPE(mnm::hud::CursorKind)
