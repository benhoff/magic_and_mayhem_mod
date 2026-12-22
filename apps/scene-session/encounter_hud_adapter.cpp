#include "encounter_hud_adapter.hpp"
#include "../native-encounter/spell_catalog.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygon>
#include <QPolygonF>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace mnm::scene {
namespace {

std::uint16_t packRgb565(int r, int g, int b) {
  const unsigned r5 = unsigned(std::clamp(r, 0, 255) >> 3);
  const unsigned g6 = unsigned(std::clamp(g, 0, 255) >> 2);
  const unsigned b5 = unsigned(std::clamp(b, 0, 255) >> 3);
  return std::uint16_t((r5 << 11) | (g6 << 5) | b5);
}

QString describeOrder(const EncounterOrderTarget &order) {
  if (const auto *actor = std::get_if<SceneIdentity>(&order))
    return QStringLiteral("Attack #%1").arg(actor->slot);
  const auto p = std::get<game::Point>(order);
  return QStringLiteral("Move (%1, %2)").arg(p.x).arg(p.y);
}

QString speciesName(unsigned type) {
  if (type == 0)
    return QStringLiteral("wizard");
  return QString::fromLatin1(encounter::creatureName(type));
}

bool ownerIsAlliedToLocal(int owner, const std::optional<BattleStatus> &status) {
  if (owner == 0)
    return true;
  if (status && !status->wizards.empty() && owner > 0 &&
      std::size_t(owner) < status->wizards.size()) {
    return status->wizards[std::size_t(owner)].team == status->wizards[0].team;
  }
  return false;
}

QColor ownerFactionColor(int owner, bool alliedToLocal) {
  if (owner <= 0)
    return QColor(QStringLiteral("#4fcaff")); // Player Cyan-Blue
  if (alliedToLocal)
    return QColor(QStringLiteral("#5ee0a0")); // Allied Teammate Emerald
  static constexpr const char *kHostilePalette[7] = {
      "#ff675a", // Owner 1: Crimson
      "#c678ff", // Owner 2: Violet
      "#ffd166", // Owner 3: Gold
      "#42d9c8", // Owner 4: Teal
      "#ff944d", // Owner 5: Orange
      "#d0d8e4", // Owner 6: Silver
      "#9be043", // Owner 7: Lime
  };
  return QColor(QString::fromLatin1(kHostilePalette[unsigned(owner - 1) % 7u]));
}

hud::HudMinimapSnapshot buildMinimap(const EncounterScene &scene) {
  hud::HudMinimapSnapshot minimap;
  const auto &state = scene.committed();
  const auto d = state.world.dimensions;
  const auto &profile = scene.profile();
  minimap.mapWidth = d.x;
  minimap.mapHeight = d.y;
  minimap.orientation = scene.scene().camera().view & 3u;

  if (d.x <= 0 || d.y <= 0 || d.z <= 0)
    return minimap;

  struct MinimapTerrainCache {
    std::uint64_t auxSessionId = 0;
    std::uint64_t cellEpoch = 0;
    const void *profilePtr = nullptr;
    int dx = 0, dy = 0, dz = 0;
    std::size_t cellsSize = 0;
    std::vector<std::uint16_t> rgb565;
    bool valid = false;
  };
  thread_local MinimapTerrainCache cache;
  const bool cacheHit = cache.valid &&
                        cache.auxSessionId == state.auxSessionId &&
                        cache.cellEpoch == state.native.cellEpoch &&
                        cache.profilePtr == static_cast<const void *>(profile.get()) &&
                        cache.dx == d.x && cache.dy == d.y && cache.dz == d.z &&
                        cache.cellsSize == state.native.cells.size();
  if (cacheHit) {
    minimap.terrainRgb565 = cache.rgb565;
  } else {
    minimap.terrainRgb565.assign(std::size_t(d.x) * std::size_t(d.y), packRgb565(28, 46, 30));
    for (int y = 0; y < d.y; ++y) {
      for (int x = 0; x < d.x; ++x) {
        int topZ = -1;
        std::uint16_t topKind = 0;
        for (int z = d.z - 1; z >= 0; --z) {
          const std::size_t idx = (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) *
                                      std::size_t(d.x) +
                                  std::size_t(x);
          if (idx >= state.native.cells.size())
            continue;
          const auto kind = state.native.cells[idx].kind;
          if (kind != 0) {
            topZ = z;
            topKind = kind;
            break;
          }
        }
        int r = 24, g = 42, b = 28;
        if (topZ >= 0) {
          const int elev = std::clamp(topZ, 0, 12);
          const int cls = (profile && topKind < profile->terrain.size())
                              ? int(profile->terrain[topKind].classification_94)
                              : 16;
          if (cls == 16) {
            // Walkable ground: shaded Celtic plains green-olive by elevation.
            const int checker = ((x + y) & 1) ? 4 : -4;
            r = 46 + elev * 7 + checker;
            g = 78 + elev * 10 + checker;
            b = 42 + elev * 5 + checker;
          } else if (cls == 0) {
            // Water / depressed terrain.
            r = 26 + elev * 4;
            g = 56 + elev * 6;
            b = 88 + elev * 7;
          } else {
            // Obstacles, slopes, stones, props.
            r = 88 + elev * 6;
            g = 82 + elev * 5;
            b = 64 + elev * 4;
          }
        }
        minimap.terrainRgb565[std::size_t(y) * std::size_t(d.x) + std::size_t(x)] =
            packRgb565(r, g, b);
      }
    }
    cache.auxSessionId = state.auxSessionId;
    cache.cellEpoch = state.native.cellEpoch;
    cache.profilePtr = static_cast<const void *>(profile.get());
    cache.dx = d.x;
    cache.dy = d.y;
    cache.dz = d.z;
    cache.cellsSize = state.native.cells.size();
    cache.rgb565 = minimap.terrainRgb565;
    cache.valid = true;
  }

  const auto &cam = scene.scene().camera();
  const int camCellX = std::clamp(int(cam.column), 0, d.x - 1);
  const int camCellY = std::clamp(int(cam.row), 0, d.y - 1);
  const int camCellZ = std::clamp(int(cam.cutLevel), 0, d.z - 1);
  minimap.cameraCenter = {camCellX, camCellY, camCellZ};
  minimap.visibility = scene.minimapVisibility();

  // Compute exact visible viewport cell footprint from the active viewport
  // dimensions and camera orientation instead of a hardcoded 640x480 box.
  const auto &vp = scene.viewport();
  if (vp.right > vp.left && vp.bottom > vp.top) {
    const auto fp =
        reconstruction::terrainViewportFootprint(std::uint32_t(d.x), std::uint32_t(d.y), cam, vp);
    minimap.cameraViewportQuad = std::array<QPointF, 4>{
        QPointF(fp.corners[0][0], fp.corners[0][1]),
        QPointF(fp.corners[1][0], fp.corners[1][1]),
        QPointF(fp.corners[2][0], fp.corners[2][1]),
        QPointF(fp.corners[3][0], fp.corners[3][1]),
    };
    minimap.cameraViewportCells =
        QRectF(fp.minX, fp.minY, std::max(1.0, fp.maxX - fp.minX),
               std::max(1.0, fp.maxY - fp.minY));
  }
  return minimap;
}

} // namespace

EncounterHoverHint resolveEncounterHoverHint(const EncounterScene &scene, int x, int y,
                                             bool hasFriendlySelection) {
  EncounterHoverHint hint;
  if (const auto actor = scene.pickActor(x, y)) {
    const auto &creatures = scene.committed().world.creatures;
    if (actor->slot < creatures.size()) {
      const auto &ai = creatures[actor->slot].ai;
      const QString name = speciesName(ai.type);
      if (ai.owner != 0 && hasFriendlySelection) {
        hint.cursor = hud::CursorKind::attack;
        hint.label = QStringLiteral("Attack Enemy %1").arg(name);
      } else {
        hint.cursor = hud::CursorKind::select;
        hint.label = QStringLiteral("%1 %2")
                         .arg(ai.owner ? QStringLiteral("Enemy") : QStringLiteral("Your"), name);
      }
      return hint;
    }
  }
  if (const auto portal = scene.pickPortal(x, y)) {
    hint.cursor = hasFriendlySelection ? hud::CursorKind::move : hud::CursorKind::select;
    hint.label = portal->locationName.empty()
                     ? QStringLiteral("Enter Open Mission Portal")
                     : QStringLiteral("Enter Open Portal (%1)")
                           .arg(QString::fromStdString(portal->locationName));
    return hint;
  }
  if (const auto door = scene.pickDoor(x, y)) {
    const QString doorName = door->name.empty()
                                 ? QStringLiteral("Gate")
                                 : QString::fromStdString(door->name);
    if (door->state == game::DoorState::open || door->state == game::DoorState::opening) {
      hint.cursor = hasFriendlySelection ? hud::CursorKind::openChest : hud::CursorKind::select;
      hint.label = QStringLiteral("Close %1").arg(doorName);
    } else if (door->lockMode == game::DoorLockMode::scriptSealed) {
      hint.cursor = hud::CursorKind::invalidTarget;
      hint.label = QStringLiteral("%1 (Sealed)").arg(doorName);
    } else if (door->lockMode == game::DoorLockMode::keyObject && door->requiredObjectNum) {
      const bool hasKey = scene.missionSession() &&
                          scene.missionSession()->actorHasDoorKey(0u, *door->requiredObjectNum);
      if (hasKey) {
        hint.cursor = hasFriendlySelection ? hud::CursorKind::openChest : hud::CursorKind::select;
        hint.label = QStringLiteral("Unlock & Open %1").arg(doorName);
      } else {
        hint.cursor = hud::CursorKind::invalidTarget;
        hint.label = QStringLiteral("%1 (Locked — Key Required)").arg(doorName);
      }
    } else {
      hint.cursor = hasFriendlySelection ? hud::CursorKind::openChest : hud::CursorKind::select;
      hint.label = QStringLiteral("Open %1").arg(doorName);
    }
    return hint;
  }
  if (const auto obj = scene.pickWorldObject(x, y)) {
    if (obj->destructible) {
      hint.cursor = hud::CursorKind::attack;
      hint.label = obj->maximumHealth > 0
                       ? QStringLiteral("Attack %1 (%2/%3 HP)")
                             .arg(QString::fromStdString(obj->label))
                             .arg(obj->health)
                             .arg(obj->maximumHealth)
                       : QStringLiteral("Attack %1").arg(QString::fromStdString(obj->label));
    } else if (obj->category == command_session::NativeWorldObjectKind::chest) {
      hint.cursor = hud::CursorKind::openChest;
      hint.label = QStringLiteral("Open %1").arg(QString::fromStdString(obj->label));
    } else {
      hint.cursor = hud::CursorKind::pickupObject;
      hint.label = QStringLiteral("Collect %1").arg(QString::fromStdString(obj->label));
    }
    return hint;
  }
  if (const auto actor = scene.pickActorPe32(x, y)) {
    const auto &creatures = scene.committed().world.creatures;
    if (actor->slot < creatures.size()) {
      const auto &ai = creatures[actor->slot].ai;
      const QString name = speciesName(ai.type);
      if (ai.owner != 0 && hasFriendlySelection) {
        hint.cursor = hud::CursorKind::attack;
        hint.label = QStringLiteral("Attack Enemy %1").arg(name);
      } else {
        hint.cursor = hud::CursorKind::select;
        hint.label = QStringLiteral("%1 %2")
                         .arg(ai.owner ? QStringLiteral("Enemy") : QStringLiteral("Your"), name);
      }
      return hint;
    }
  }
  if (hasFriendlySelection && scene.pickGround(x, y).has_value()) {
    hint.cursor = hud::CursorKind::move;
    hint.label = QStringLiteral("Move");
  }
  return hint;
}

hud::HudSnapshot buildEncounterHudSnapshot(const EncounterScene &scene,
                                           const EncounterHudViewState &view) {
  hud::HudSnapshot snap;
  snap.revision = view.revision;
  snap.tick = scene.tick();
  snap.paused = view.paused;
  snap.speedMultiplier = view.speedMultiplier;
  snap.commanderEnabled = view.commanderEnabled;
  snap.activeFormation = view.formation;
  snap.activeStance = view.stance;
  snap.aimingSpellId = view.aimingSpellId;
  snap.activeDirective = view.directive;
  snap.feedbackMessage = view.feedbackMessage;
  snap.dialogue = view.dialogue;
  snap.hoverScreenPos = view.hoverScreenPos;
  snap.minimap = buildMinimap(scene);

  const auto &state = scene.committed();
  const auto status = scene.battle();
  const auto mission = scene.missionStatus();

  if (mission) {
    snap.missionTitle = QStringLiteral("%1 • Campaign Mission")
                            .arg(QString::fromStdString(mission->regionName));
    if (mission->pendingDialogue) {
      const auto &dlg = *mission->pendingDialogue;
      hud::HudDialogueCard card;
      card.sequence = dlg.eventId;
      card.conversation = dlg.eventId;
      card.page = 0;
      const std::string speaker = !dlg.action.speakerName.empty()
                                      ? dlg.action.speakerName
                                      : (!dlg.action.speakingCharacter.empty()
                                             ? dlg.action.speakingCharacter
                                             : std::string("Messenger"));
      card.speaker = QString::fromStdString(speaker);
      card.text = QString::fromStdString(dlg.action.speech);
      const std::string portraitKey = !dlg.action.portrait.empty() ? dlg.action.portrait : speaker;
      card.portrait = scene.artAtlas().dialoguePortrait(portraitKey);
      card.canSkip = true;
      snap.dialogue = std::move(card);
      if (dlg.action.tutorialSpell && !dlg.action.tutorialCommand.empty()) {
        std::string cmdUpper = dlg.action.tutorialCommand;
        for (char &ch : cmdUpper)
          ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (cmdUpper == "SPELL_SELECTED") {
          snap.wizard.tutorialHighlightSpellId = static_cast<unsigned>(*dlg.action.tutorialSpell);
        }
      }
    }
    if (mission->pausedForDialogue) {
      snap.paused = true;
      snap.activeAlert = hud::HudAlert{
          mission->pendingDialogue ? mission->pendingDialogue->eventId : 1u,
          QStringLiteral("Mission dialogue active • Click Skip or press Space to continue"),
          hud::AlertSeverity::info};
    } else if (mission->latestReward) {
      const auto &rew = *mission->latestReward;
      const auto sev = rew.kind == encounter::MissionRewardKind::portalExited
                           ? hud::AlertSeverity::victory
                           : hud::AlertSeverity::info;
      snap.activeAlert = hud::HudAlert{
          std::uint64_t(mission->rewardHistory.size()),
          QString::fromStdString(rew.label),
          sev};
    }
  } else if (status && !status->realmLabel.empty()) {
    snap.missionTitle =
        QStringLiteral("%1 • Realm battle").arg(QString::fromStdString(status->realmLabel));
  } else {
    switch (view.mode) {
    case encounter::BattleMode::roster:
      snap.missionTitle = QStringLiteral("Celtic Plains • Multi-species roster");
      break;
    case encounter::BattleMode::veterancy:
      snap.missionTitle = QStringLiteral("Celtic Plains • Creature veterancy");
      break;
    case encounter::BattleMode::power:
      snap.missionTitle = QStringLiteral("Celtic Plains • Place of Power");
      break;
    case encounter::BattleMode::standard:
    default:
      snap.missionTitle = QStringLiteral("Celtic Plains • Wizard battle");
      break;
    }
  }

  for (const auto &sel : view.selection) {
    if (scene.selectable(sel))
      snap.selection.push_back(toHudUnitId(sel));
  }

  const auto &art = scene.artAtlas();
  const auto &minimapVis = scene.minimapVisibility();
  const auto dims = state.world.dimensions;
  unsigned friendlyLivingCreatures = 0;
  unsigned friendlyCreatureCapacity = 0;
  for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
    const auto &actor = state.world.creatures[slot];
    const auto &ai = actor.ai;
    const SceneIdentity sid{game::Family::creature, slot, state.generations.at(slot)};
    if (ai.owner == 0 && encounter::isCombatCreature(ai.type))
      ++friendlyCreatureCapacity;
    if (!scene.selectable(sid))
      continue;
    if (ai.owner == 0 && encounter::isCombatCreature(ai.type))
      ++friendlyLivingCreatures;
    // Respect fog-of-war and stealth for hostile units on the HUD & minimap.
    const bool allied = ownerIsAlliedToLocal(ai.owner, status);
    if (!allied && state.native.ownerVisibility) {
      bool visibleToPlayer = ai.visible[0];
      if (!visibleToPlayer && actor.specialVision == 0 &&
          !minimapVis.empty() && dims.x > 0 && dims.y > 0 &&
          ai.position.x >= 0 && ai.position.x < dims.x &&
          ai.position.y >= 0 && ai.position.y < dims.y) {
        const std::size_t idx =
            std::size_t(ai.position.y) * std::size_t(dims.x) + std::size_t(ai.position.x);
        if (idx < minimapVis.size() && minimapVis[idx] == 2u)
          visibleToPlayer = true;
      }
      if (!visibleToPlayer)
        continue;
    }

    hud::HudUnitSnapshot u;
    u.id = toHudUnitId(sid);
    u.type = ai.type;
    u.name = speciesName(ai.type);
    u.portrait = art.unitPortrait(ai.type);
    u.faction = allied ? hud::Faction::friendly : hud::Faction::enemy;
    QString ownerPrefix = ai.owner == 0 ? QStringLiteral("Your")
                          : allied      ? QStringLiteral("Allied")
                                        : QStringLiteral("Enemy");
    if (status && status->wizards.size() > 2u && ai.owner > 0 &&
        std::size_t(ai.owner) < status->wizards.size()) {
      const auto &ws = status->wizards[std::size_t(ai.owner)];
      if (!ws.name.empty()) {
        ownerPrefix = allied ? QStringLiteral("Ally %1").arg(QString::fromStdString(ws.name))
                             : QString::fromStdString(ws.name);
      } else {
        ownerPrefix = allied ? QStringLiteral("Ally #%1").arg(ai.owner + 1)
                             : QStringLiteral("Rival #%1").arg(ai.owner + 1);
      }
    }
    u.title = QStringLiteral("%1 %2 #%3").arg(ownerPrefix, u.name).arg(slot);
    u.isWizard = ai.type == 0;
    u.selectable = true;
    u.alive = true;
    u.selected = std::find(view.selection.begin(), view.selection.end(), sid) != view.selection.end();
    u.health = unsigned(ai.health);
    u.maxHealth = std::max(1u, unsigned(ai.maximumHealth));
    u.cell = {ai.position.x, ai.position.y, ai.position.z};
    u.stance = view.stance;

    if (slot < state.maintenance.size()) {
      const auto &maint = state.maintenance[slot];
      const auto &exec = state.execution.at(slot);
      if (ai.bloodLust && maint.timer94) {
        u.statuses.push_back({QStringLiteral("blood_lust"), QStringLiteral("Blood Lust"),
                              maint.timer94, true, QColor(QStringLiteral("#ff5b52"))});
      }
      if (exec.mitigation90 > 0) {
        u.statuses.push_back({QStringLiteral("iron_skin"), QStringLiteral("Iron Skin"),
                              exec.mitigation90, true, QColor(QStringLiteral("#8eb8d9"))});
      }
      if (maint.status780 > 0) {
        u.statuses.push_back({QStringLiteral("haste"), QStringLiteral("Haste"),
                              maint.status780, true, QColor(QStringLiteral("#ffd166"))});
      }
      if (exec.valueScale8ed > 0) {
        u.statuses.push_back({QStringLiteral("excalibur"), QStringLiteral("Excalibur"),
                              maint.status821, true, QColor(QStringLiteral("#ffe086"))});
      }
      if (maint.status8c5 > 0) {
        u.statuses.push_back({QStringLiteral("scythian_bow"), QStringLiteral("Scythian Bow"),
                              maint.status8c5, true, QColor(QStringLiteral("#5ee0a0"))});
      }
      if (maint.flight809 > 0 || actor.flag104) {
        u.statuses.push_back({QStringLiteral("ornithopter"), QStringLiteral("Ornithopter"),
                              maint.flight809, true, QColor(QStringLiteral("#78dafa"))});
      }
      if (actor.specialVision > 0) {
        u.statuses.push_back({QStringLiteral("invisibility"), QStringLiteral("Invisibility"),
                              actor.specialVision, true, QColor(QStringLiteral("#b5e8ff"))});
      }
      if (maint.status8cd != 0) {
        u.statuses.push_back({QStringLiteral("gorgon_stare"), QStringLiteral("Petrified"),
                              maint.status8cd > 0 ? std::uint32_t(maint.status8cd) : 0u, false,
                              QColor(QStringLiteral("#b0a89f"))});
      }
      if (maint.status744 > 0) {
        u.statuses.push_back({QStringLiteral("burning"), QStringLiteral("Burning"),
                              maint.status744, false, QColor(QStringLiteral("#ff7b3b"))});
      }
      if (maint.status819 > 0) {
        u.statuses.push_back({QStringLiteral("levitate"), QStringLiteral("Levitate"),
                              maint.status819, false, QColor(QStringLiteral("#c894ff"))});
      }
      if (maint.status8d5 > 0) {
        u.statuses.push_back({QStringLiteral("poison"), QStringLiteral("Poison"),
                              maint.status8d5, false, QColor(QStringLiteral("#7ae556"))});
      }
      if (maint.status114 > 0) {
        u.statuses.push_back({QStringLiteral("bound"), QStringLiteral("Bound"),
                              maint.status114, false, QColor(QStringLiteral("#e09b52"))});
      }
      if (ai.flying > 0) {
        u.statuses.push_back({QStringLiteral("flying"), QStringLiteral("Flying"),
                              0, true, QColor(QStringLiteral("#90d4ff"))});
      }
      if (maint.lifespan > 0) {
        u.statuses.push_back({QStringLiteral("illusion"), QStringLiteral("Illusion"),
                              std::uint32_t(maint.lifespan), true,
                              QColor(QStringLiteral("#d6b8ff"))});
      }
    }

    if (const auto progress = encounter::veterancy(state, {slot, sid.generation})) {
      static constexpr const char *kRanks[] = {"Recruit", "Blooded", "Veteran", "Elite"};
      const unsigned r = std::min(progress->rank, 3u);
      u.veterancy = hud::HudVeterancy{r, progress->xp, progress->next, QString::fromLatin1(kRanks[r])};
    }

    if (const auto orders = scene.ordersFor(sid)) {
      hud::HudOrderSummary summary;
      summary.pending = orders->pending;
      summary.patrolling = orders->patrol;
      if (orders->guard)
        summary.guardTarget = toHudUnitId(*orders->guard);
      if (orders->active)
        summary.activeText = describeOrder(*orders->active);
      for (const auto &q : orders->queued)
        summary.queuedTexts.push_back(describeOrder(q));
      u.orders = std::move(summary);
    }

    if (view.hoveredUnit && *view.hoveredUnit == sid)
      snap.hoveredUnit = u;

    snap.units.push_back(std::move(u));
  }

  if (status) {
    snap.outcome = status->result == BattleResult::victory ? hud::BattleOutcome::victory
                   : status->result == BattleResult::defeat ? hud::BattleOutcome::defeat
                                                            : hud::BattleOutcome::playing;
    if (snap.outcome == hud::BattleOutcome::victory) {
      snap.outcomeTitle = QStringLiteral("VICTORY");
      snap.outcomeDetail = QStringLiteral("The enemy wizard has fallen on tick %1.").arg(scene.tick());
    } else if (snap.outcome == hud::BattleOutcome::defeat) {
      snap.outcomeTitle = QStringLiteral("DEFEAT");
      snap.outcomeDetail = QStringLiteral("Your wizard has fallen on tick %1.").arg(scene.tick());
    }

    snap.wizard.id = toHudUnitId(status->wizard);
    snap.wizard.name = QStringLiteral("Wizard");
    snap.wizard.portrait = art.unitPortrait(0);
    snap.wizard.health = status->health;
    snap.wizard.maxHealth = std::max(1u, unsigned(state.world.creatures.at(0).ai.maximumHealth));
    snap.wizard.mana = status->mana;
    snap.wizard.maxMana = std::max(1u, status->maximumMana);
    snap.wizard.enemyWizardHealth = status->enemyHealth;
    snap.wizard.enemyWizardMaxHealth =
        std::max(1u, unsigned(state.world.creatures.at(status->enemyWizardSlot).ai.maximumHealth));
    if (status->wizards.size() > 1u) {
      const unsigned localTeam = status->wizards[0].team;
      snap.wizard.rivals.reserve(status->wizards.size() - 1u);
      for (std::size_t i = 1; i < status->wizards.size(); ++i) {
        const auto &w = status->wizards[i];
        if (w.slot >= state.world.creatures.size())
          continue;
        const auto &ai = state.world.creatures[w.slot].ai;
        // Skip dormant unspawned campaign wizards before their DEPLOYMENT event fires.
        if (mission && !ai.active && ai.health == 0)
          continue;
        hud::HudRivalWizard rival;
        rival.owner = std::uint32_t(ai.owner);
        rival.name = w.name.empty() ? QStringLiteral("Wizard %1").arg(i)
                                    : QString::fromStdString(w.name);
        rival.faction = (w.team == localTeam) ? hud::Faction::friendly : hud::Faction::enemy;
        rival.alive = w.alive && ai.active && w.health > 0u;
        rival.health = rival.alive ? w.health : 0u;
        rival.maxHealth = std::max(1u, w.maxHealth);
        snap.wizard.rivals.push_back(std::move(rival));
      }
    }
    snap.wizard.controlledCreatures = friendlyLivingCreatures;
    snap.wizard.controlLimit = status->controlLimit > 0
                                   ? status->controlLimit
                                   : std::max(friendlyLivingCreatures, friendlyCreatureCapacity);
    snap.wizard.spellbookEnabled = status->spellbookEnabled;
    snap.wizard.alignmentBalance = status->alignmentBalance;
    snap.wizard.castInterruptions = status->interruptions;
    if (status->pendingCast) {
      snap.wizard.pendingCast = hud::HudPendingCast{
          status->pendingCast->spellId,
          QString::fromStdString(status->pendingCast->name),
          status->pendingCast->remainingTicks,
          status->pendingCast->totalTicks};
    }

    // Equipped talismans & slotted ingredients.
    if (status->spellbookEnabled) {
      static constexpr const char *kIds[3] = {"law", "neutral", "chaos"};
      static constexpr const char *kTitles[3] = {
          "Talisman of Law", "Talisman of Neutrality", "Talisman of Chaos"};
      static constexpr hud::SpellAlignment kAligns[3] = {
          hud::SpellAlignment::law, hud::SpellAlignment::neutral, hud::SpellAlignment::chaos};
      for (unsigned a = 0; a < 3; ++a) {
        QStringList slottedNames;
        for (unsigned s = 0; s < 21; ++s) {
          const int ing = status->talismanAssignments[a * 21u + s];
          if (ing >= 0 && ing < 21)
            slottedNames.push_back(QString::fromLatin1(ingredientName(unsigned(ing))));
        }
        std::vector<unsigned> alignSpells;
        for (const auto &sp : status->learnedSpells) {
          if (sp.alignment == a)
            alignSpells.push_back(sp.spellId);
        }
        QString label;
        if (slottedNames.isEmpty()) {
          label = QStringLiteral("×%1").arg(status->talismanCounts[a]);
        } else if (slottedNames.size() == 1) {
          label = QStringLiteral("%1 (×%2)").arg(slottedNames.front()).arg(status->talismanCounts[a]);
        } else {
          label = QStringLiteral("%1 +%2 (×%3)")
                      .arg(slottedNames.front())
                      .arg(slottedNames.size() - 1)
                      .arg(status->talismanCounts[a]);
        }
        snap.wizard.talismans.push_back({QString::fromLatin1(kIds[a]),
                                         QString::fromLatin1(kTitles[a]),
                                         label,
                                         kAligns[a],
                                         std::move(alignSpells)});
      }
    } else {
      std::vector<unsigned> summonIds;
      if (!status->summonSpells.empty()) {
        for (const auto &sp : status->summonSpells)
          summonIds.push_back(sp.spellId);
      } else if (status->roster) {
        summonIds = {17, 19};
      } else {
        summonIds = {17};
      }
      snap.wizard.talismans.push_back({QStringLiteral("neutral_summon"),
                                       QStringLiteral("Talisman of Neutrality"),
                                       !status->summonSpells.empty()
                                           ? QStringLiteral("Realm Bestiary")
                                           : status->roster ? QStringLiteral("Summon & Beasts")
                                                            : QStringLiteral("Reptile Tooth"),
                                       hud::SpellAlignment::neutral,
                                       std::move(summonIds)});
      snap.wizard.talismans.push_back({QStringLiteral("law_cure"),
                                       QStringLiteral("Talisman of Law"),
                                       QStringLiteral("Ginseng Root"),
                                       hud::SpellAlignment::law,
                                       {41}});
      snap.wizard.talismans.push_back({QStringLiteral("chaos_arcane"),
                                       QStringLiteral("Talisman of Chaos"),
                                       status->roster ? QStringLiteral("Brimstone & Fury")
                                                      : QStringLiteral("Brimstone"),
                                       hud::SpellAlignment::chaos,
                                       status->roster ? std::vector<unsigned>{42, 73}
                                                      : std::vector<unsigned>{73}});
    }

    auto addSpell = [&](unsigned id, const QString &name, const QString &hotkey,
                        hud::SpellAlignment align, const char *talisman, unsigned cost,
                        bool visible, bool requiresTarget, bool targetsGround,
                        const QString &prompt, const QString &desc) {
      hud::HudSpellSlot slot;
      slot.spellId = id;
      slot.name = name;
      slot.hotkey = hotkey;
      slot.alignment = align;
      slot.talismanName = QString::fromLatin1(talisman);
      slot.manaCost = cost;
      slot.visible = visible;
      slot.unlocked = visible;
      slot.ready = !status->pendingCast.has_value();
      slot.hasEnoughMana = status->mana >= cost;
      slot.requiresTarget = requiresTarget;
      slot.targetsGround = targetsGround;
      slot.targetPrompt = prompt;
      slot.description = desc;
      slot.icon = art.spellIcon(id);
      snap.wizard.spells.push_back(std::move(slot));
    };

    if (status->spellbookEnabled && !status->learnedSpells.empty()) {
      unsigned keyIndex = 1;
      for (const auto &sp : status->learnedSpells) {
        const auto sname = QString::fromStdString(sp.name);
        QString hk;
        if (sp.spellId == 41)
          hk = QStringLiteral("C");
        else if (sp.spellId == 42)
          hk = QStringLiteral("B");
        else if (sp.spellId == 73)
          hk = QStringLiteral("M");
        else if (keyIndex <= 9)
          hk = QString::number(keyIndex++);
        const hud::SpellAlignment align =
            sp.alignment == 0u   ? hud::SpellAlignment::law
            : sp.alignment == 2u ? hud::SpellAlignment::chaos
                                 : hud::SpellAlignment::neutral;
        const char *talName = sp.alignment == 0u   ? "Talisman of Law"
                              : sp.alignment == 2u ? "Talisman of Chaos"
                                                   : "Talisman of Neutrality";
        const bool needsTarget = sp.targetsActor || sp.targetsGround;
        QString prompt;
        if (sp.targetsGround)
          prompt = QStringLiteral("%1 • Click ground target").arg(sname);
        else if (sp.targetsActor)
          prompt = sp.hostile ? QStringLiteral("%1 • Click an enemy").arg(sname)
                              : QStringLiteral("%1 • Click a friendly unit").arg(sname);
        QString desc = sp.targetsGround
                           ? QStringLiteral("Cast %1 at a ground location.").arg(sname)
                           : sp.targetsActor
                                 ? (sp.hostile
                                        ? QStringLiteral("Cast %1 on an enemy target.").arg(sname)
                                        : QStringLiteral("Cast %1 on a friendly target.").arg(sname))
                                 : QStringLiteral("Summon an allied %1 beside your wizard.")
                                       .arg(QString::fromLatin1(encounter::creatureName(sp.spellId)));
        if (sp.castWindup > 0)
          desc += QStringLiteral(" (Windup: %1t)").arg(sp.castWindup);
        addSpell(sp.spellId, sname, hk, align, talName, sp.cost, true, needsTarget,
                 sp.targetsGround, prompt, desc);
      }
    } else if (!status->summonSpells.empty()) {
      unsigned keyIndex = 1;
      for (const auto &sp : status->summonSpells) {
        const auto cname = QString::fromStdString(sp.name);
        const auto hk = keyIndex <= 9 ? QString::number(keyIndex++) : QString();
        addSpell(sp.spellId, QStringLiteral("Summon %1").arg(cname), hk,
                 hud::SpellAlignment::neutral, "Talisman of Neutrality", sp.cost,
                 true, false, false, QString(),
                 QStringLiteral("Summon an allied %1 beside your wizard.").arg(cname));
      }
      addSpell(42, QStringLiteral("Blood Lust"), QStringLiteral("B"),
               hud::SpellAlignment::chaos, "Talisman of Chaos", status->bloodLustCost,
               true, true, false, QStringLiteral("Blood Lust • Click a friendly creature"),
               QStringLiteral("Enrage a friendly creature to deal extra melee damage."));
      addSpell(41, QStringLiteral("Cure"), QStringLiteral("C"),
               hud::SpellAlignment::law, "Talisman of Law", status->cureCost, true,
               true, false, QStringLiteral("Cure • Click an injured ally"),
               QStringLiteral("Restore health to an allied unit."));
      addSpell(73, QStringLiteral("Magic Sphere"), QStringLiteral("M"),
               hud::SpellAlignment::chaos, "Talisman of Chaos", status->sphereCost,
               true, true, false, QStringLiteral("Magic Sphere • Click an enemy"),
               QStringLiteral("Launch an arcane missile at an enemy target."));
    } else {
      addSpell(17, QStringLiteral("Summon Crocodile"), QStringLiteral("1"),
               hud::SpellAlignment::neutral, "Talisman of Neutrality",
               status->summonCost, true, false, false, QString(),
               QStringLiteral("Summon an allied Crocodile beside your wizard."));
      addSpell(19, QStringLiteral("Summon Faun"), QStringLiteral("2"),
               hud::SpellAlignment::neutral, "Talisman of Neutrality",
               status->faunCost, status->roster, false, false, QString(),
               QStringLiteral("Summon an allied Faun beside your wizard."));
      addSpell(42, QStringLiteral("Blood Lust"), QStringLiteral("3"),
               hud::SpellAlignment::chaos, "Talisman of Chaos",
               status->bloodLustCost, status->roster, true, false,
               QStringLiteral("Blood Lust • Click a friendly creature"),
               QStringLiteral("Enrage a friendly creature to deal extra melee damage."));
      addSpell(41, QStringLiteral("Cure"), QStringLiteral("4"),
               hud::SpellAlignment::law, "Talisman of Law", status->cureCost, true,
               true, false, QStringLiteral("Cure • Click an injured ally"),
               QStringLiteral("Restore health to an allied unit."));
      addSpell(73, QStringLiteral("Magic Sphere"), QStringLiteral("5"),
               hud::SpellAlignment::chaos, "Talisman of Chaos",
               status->sphereCost, true, true, false,
               QStringLiteral("Magic Sphere • Click an enemy"),
               QStringLiteral("Launch an arcane missile at an enemy target."));
    }

    // Populate authentic 128-slice radial mana orb (ManaYellow / ManaDullYellow / manablack)
    // reflecting the armed spell's mana cost preview when selecting a spell to cast.
    unsigned armedManaCost = 0u;
    if (view.aimingSpellId) {
      bool found = false;
      for (const auto &sp : snap.wizard.spells) {
        if (sp.spellId == *view.aimingSpellId) {
          armedManaCost = sp.isItem ? 0u : sp.manaCost;
          found = true;
          break;
        }
      }
      if (!found && state.native.wizards &&
          *view.aimingSpellId < state.native.wizards->admission.spells.size()) {
        armedManaCost = state.native.wizards->admission.spells[*view.aimingSpellId].cost;
      }
    }
    snap.wizard.manaOrb = art.manaOrbIcon(snap.wizard.mana, snap.wizard.maxMana, armedManaCost);

    auto appendPowerSite = [&](const BattlePower &site) {
      const bool blue = site.player >= 0;
      const bool red = site.enemy >= 0;
      const bool contested = site.contested || (blue && red);
      const bool ownerKnown = site.controllingOwner >= 0;
      const bool friendlyOwned =
          !contested && (ownerKnown ? ownerIsAlliedToLocal(site.controllingOwner, status) : blue);
      const bool enemyOwned =
          !contested && (ownerKnown ? !ownerIsAlliedToLocal(site.controllingOwner, status) : red);
      hud::HudPlaceOfPower pop;
      pop.cell = {site.stand.x, site.stand.y, site.stand.z};
      pop.contested = contested;
      pop.owner = contested      ? hud::Faction::neutral
                  : friendlyOwned ? hud::Faction::friendly
                  : enemyOwned    ? hud::Faction::enemy
                                  : hud::Faction::neutral;
      if (blue && !contested)
        pop.holder = hud::UnitId{static_cast<std::uint32_t>(game::Family::creature),
                                 unsigned(site.player), state.generations.at(unsigned(site.player))};
      else if (red && !contested)
        pop.holder = hud::UnitId{static_cast<std::uint32_t>(game::Family::creature),
                                 unsigned(site.enemy), state.generations.at(unsigned(site.enemy))};
      pop.rate = site.rate;
      pop.period = site.period;
      pop.nextPulse = site.nextPulse;
      pop.label = QStringLiteral("Place of Power");
      snap.placesOfPower.push_back(std::move(pop));
      if (!contested && (site.controllingOwner == 0 || (!ownerKnown && blue))) {
        snap.wizard.manaRegenPerPulse += int(site.rate);
        snap.wizard.manaPulsePeriod = site.period;
        snap.wizard.nextManaPulse = site.nextPulse;
      }
    };
    if (!status->realmPowerSites.empty()) {
      for (const auto &site : status->realmPowerSites)
        appendPowerSite(site);
    } else if (status->power) {
      appendPowerSite(*status->power);
    }

    // Mission objectives readout.
    if (mission) {
      const QString heroName = mission->playerName.empty()
                                   ? QStringLiteral("Cornelius")
                                   : QString::fromStdString(mission->playerName);
      hud::HudObjective survive;
      survive.id = QStringLiteral("mission_survive");
      survive.text = QStringLiteral("Protect %1").arg(heroName);
      survive.primary = true;
      survive.completed = mission->outcome == encounter::MissionOutcome::victory;
      survive.failed = mission->outcome == encounter::MissionOutcome::defeat;
      snap.objectives.push_back(std::move(survive));

      const encounter::MissionPortal *openPortal = nullptr;
      for (const auto &p : mission->portals) {
        if (p.open) {
          openPortal = &p;
          break;
        }
      }

      hud::HudObjective goal;
      goal.id = QStringLiteral("mission_goal");
      goal.primary = true;
      goal.completed = mission->outcome == encounter::MissionOutcome::victory;
      goal.failed = mission->outcome == encounter::MissionOutcome::defeat;
      if (openPortal) {
        const QString loc = openPortal->locationName.empty()
                                ? QStringLiteral("(%1, %2)")
                                      .arg(openPortal->arenaPosition.x)
                                      .arg(openPortal->arenaPosition.y)
                                : QString::fromStdString(openPortal->locationName);
        goal.text = QStringLiteral("Enter open Portal at %1").arg(loc);
        if (openPortal->countdown && *openPortal->countdown > 0) {
          goal.remainingTicks = std::uint32_t(*openPortal->countdown);
          snap.missionTimerTicks = goal.remainingTicks;
        }
      } else if (mission->rivalActivated && !mission->rivalName.empty()) {
        goal.text = QStringLiteral("Defeat %1 or open the exit portal")
                        .arg(QString::fromStdString(mission->rivalName));
      } else {
        goal.text = QStringLiteral("Explore %1 and complete mission events")
                        .arg(QString::fromStdString(mission->regionName));
      }
      snap.objectives.push_back(std::move(goal));

      hud::HudObjective xpObj;
      xpObj.id = QStringLiteral("mission_xp");
      xpObj.text = QStringLiteral("Scripted Mission XP: %1").arg(qint64(mission->totalExperience));
      xpObj.primary = false;
      xpObj.completed = mission->totalExperience > 0;
      snap.objectives.push_back(std::move(xpObj));

      if (!mission->awardedIngredients.empty()) {
        QStringList ingNames;
        for (std::uint32_t ingId : mission->awardedIngredients)
          ingNames.push_back(QString::fromLatin1(ingredientName(ingId)));
        hud::HudObjective ingObj;
        ingObj.id = QStringLiteral("mission_ingredients");
        ingObj.text = QStringLiteral("Acquired Ingredients: %1").arg(ingNames.join(QStringLiteral(", ")));
        ingObj.primary = false;
        ingObj.completed = true;
        snap.objectives.push_back(std::move(ingObj));
      }

      if (mission->outcome == encounter::MissionOutcome::victory) {
        snap.outcome = hud::BattleOutcome::victory;
        snap.outcomeTitle = QStringLiteral("Mission Complete — %1")
                                .arg(QString::fromStdString(mission->regionName));
        if (mission->exitedViaPortal) {
          snap.outcomeDetail =
              mission->awardedIngredients.empty()
                  ? QStringLiteral("%1 exited through the portal (+%2 scripted XP).")
                        .arg(heroName)
                        .arg(qint64(mission->totalExperience))
                  : QStringLiteral("%1 exited through the portal (+%2 scripted XP, %3 ingredient(s)).")
                        .arg(heroName)
                        .arg(qint64(mission->totalExperience))
                        .arg(mission->awardedIngredients.size());
        } else {
          snap.outcomeDetail = QStringLiteral("%1 completed the mission (+%2 scripted XP).")
                                   .arg(heroName)
                                   .arg(qint64(mission->totalExperience));
        }
      } else if (mission->outcome == encounter::MissionOutcome::defeat) {
        snap.outcome = hud::BattleOutcome::defeat;
        snap.outcomeTitle = QStringLiteral("Mission Failed — %1")
                                .arg(QString::fromStdString(mission->regionName));
        snap.outcomeDetail = QStringLiteral("%1 fell during the mission.").arg(heroName);
      }
    } else {
      hud::HudObjective defeatEnemy;
      defeatEnemy.id = QStringLiteral("defeat_enemy_wizard");
      if (status->wizards.size() > 2u) {
        unsigned livingHostiles = 0u;
        unsigned livingAllies = 0u;
        const unsigned localTeam = status->wizards[0].team;
        for (std::size_t i = 1; i < status->wizards.size(); ++i) {
          if (!status->wizards[i].alive)
            continue;
          if (status->wizards[i].team == localTeam)
            ++livingAllies;
          else
            ++livingHostiles;
        }
        if (livingAllies > 0u) {
          defeatEnemy.text = QStringLiteral("Defeat rival wizards (%1 rivals, %2 allies alive)")
                                 .arg(livingHostiles)
                                 .arg(livingAllies + (status->wizards[0].alive ? 1u : 0u));
        } else {
          defeatEnemy.text = QStringLiteral("Defeat rival wizards (%1 rivals alive of %2)")
                                 .arg(livingHostiles)
                                 .arg(status->wizards.size() - 1u);
        }
      } else {
        defeatEnemy.text = QStringLiteral("Defeat the enemy wizard");
      }
      defeatEnemy.primary = true;
      defeatEnemy.completed = status->result == BattleResult::victory;
      defeatEnemy.failed = status->result == BattleResult::defeat;
      snap.objectives.push_back(std::move(defeatEnemy));

      if (status->power) {
        hud::HudObjective holdPower;
        holdPower.id = QStringLiteral("hold_place_of_power");
        holdPower.text = QStringLiteral("Control the Place of Power at (%1, %2)")
                             .arg(status->power->stand.x)
                             .arg(status->power->stand.y);
        holdPower.primary = false;
        holdPower.completed = status->power->player >= 0 && status->power->enemy < 0;
        snap.objectives.push_back(std::move(holdPower));
      }
    }
  }

  return snap;
}

std::vector<NativeOrderLine> collectNativeOrderLines(
    const EncounterScene &scene,
    const std::vector<SceneIdentity> &selection) {
  std::vector<NativeOrderLine> lines;
  if (selection.empty())
    return lines;

  const auto &committed = scene.committed();
  const auto dims = committed.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return lines;

  const auto status = scene.battle();
  const auto &actors = committed.world.creatures;
  const int localOwner = committed.world.localOwner;
  if (localOwner < 0 || localOwner >= 8)
    return lines;

  const auto &fowVis = scene.minimapVisibility();
  const bool hasFowVis =
      scene.inWorldFogOfWar() &&
      fowVis.size() == std::size_t(dims.x) * std::size_t(dims.y);
  const auto cellVisible = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
  };

  const reconstruction::TerrainViewProjection proj(unsigned(dims.x), unsigned(dims.y),
                                                   scene.scene().camera());
  const auto projectFine = [&](int fx, int fy, int fz) -> QPointF {
    const auto p = proj.project(fx, fy, fz);
    return QPointF(double(p[0]), double(p[1]));
  };
  const auto projectCell = [&](command_session::model::Cell cell) -> QPointF {
    return projectFine(cell.x * 32 + 16, cell.y * 32 + 16, cell.z * 16);
  };
  const auto validScreenPoint = [](const QPointF &pt) -> bool {
    return std::isfinite(pt.x()) && std::isfinite(pt.y()) &&
           pt.x() >= -65536.0 && pt.x() <= 65536.0 &&
           pt.y() >= -65536.0 && pt.y() <= 65536.0;
  };
  const auto resolveTargetPoint = [&](int targetSlot, unsigned sourceSlot) -> std::optional<QPointF> {
    if (targetSlot < 0 || std::size_t(targetSlot) >= actors.size() ||
        unsigned(targetSlot) == sourceSlot ||
        std::size_t(targetSlot) >= committed.generations.size())
      return std::nullopt;
    const SceneIdentity targetId{game::Family::creature, unsigned(targetSlot),
                                 committed.generations[unsigned(targetSlot)]};
    if (!scene.selectable(targetId))
      return std::nullopt;
    const auto &targetActor = actors[unsigned(targetSlot)];
    if (!targetActor.ai.active || targetActor.ai.health == 0)
      return std::nullopt;
    const bool allied = ownerIsAlliedToLocal(targetActor.ai.owner, status);
    if (!allied) {
      if (targetActor.specialVision > 0 && !targetActor.ai.visible[unsigned(localOwner)])
        return std::nullopt;
      if (committed.native.ownerVisibility) {
        bool visible = targetActor.ai.visible[unsigned(localOwner)];
        if (!visible && targetActor.specialVision == 0)
          visible = cellVisible(targetActor.ai.position.x, targetActor.ai.position.y);
        if (!visible)
          return std::nullopt;
      }
      if (!cellVisible(targetActor.ai.position.x, targetActor.ai.position.y))
        return std::nullopt;
    }
    const auto targetFine = scene.interpolatedActorFineCenter(targetId);
    if (!targetFine)
      return std::nullopt;
    const QPointF pt = projectFine(targetFine->x, targetFine->y, targetFine->z);
    if (!validScreenPoint(pt))
      return std::nullopt;
    return pt;
  };

  std::vector<bool> seen(actors.size(), false);
  for (const auto &sid : selection) {
    if (sid.family != game::Family::creature || sid.slot >= actors.size() || seen[sid.slot])
      continue;
    seen[sid.slot] = true;
    if (!scene.selectable(sid))
      continue;
    const auto &actor = actors[sid.slot];
    const auto &ai = actor.ai;
    if (!ai.active || ai.health == 0 || ai.owner != localOwner || ai.type >= 28u)
      continue;

    const auto fromFine = scene.interpolatedActorFineCenter(sid);
    if (!fromFine)
      continue;
    const QPointF from = projectFine(fromFine->x, fromFine->y, fromFine->z);
    if (!validScreenPoint(from))
      continue;

    const unsigned effBehavior = (ai.pending != 0u) ? ai.pending : ai.behavior;
    const int followSlot =
        sid.slot < committed.execution.size() ? committed.execution[sid.slot].follow : -1;

    NativeOrderLineKind kind = NativeOrderLineKind::move;
    QPointF to;
    std::optional<game::Point> destinationCell;
    if (effBehavior == 3u) {
      kind = NativeOrderLineKind::attack;
      const auto targetPt = resolveTargetPoint(ai.target, sid.slot);
      if (!targetPt)
        continue;
      to = *targetPt;
    } else if ((effBehavior == 1u || effBehavior == 2u) && followSlot >= 0) {
      kind = NativeOrderLineKind::follow;
      const auto targetPt = resolveTargetPoint(followSlot, sid.slot);
      if (!targetPt)
        continue;
      to = *targetPt;
    } else if (effBehavior == 2u) {
      kind = NativeOrderLineKind::move;
      const auto &dest = actor.destination;
      if (dest.x < 0 || dest.x >= dims.x || dest.y < 0 || dest.y >= dims.y ||
          dest.z < 0 || dest.z >= dims.z)
        continue;
      to = projectCell(dest);
      if (!validScreenPoint(to))
        continue;
      destinationCell = game::Point{dest.x, dest.y, dest.z};
    } else {
      continue;
    }

    lines.push_back({sid.slot + 1u, kind, from, to, destinationCell});
  }
  return lines;
}

std::vector<NativeGroupedOrderLine> groupNativeOrderLines(
    const std::vector<NativeOrderLine> &lines) {
  std::vector<NativeGroupedOrderLine> result;
  if (lines.empty())
    return result;

  // 1. Cluster Move orders by connected components of adjacent destination cells
  //    (Chebyshev XY <= 2, |dz| <= 2) so Line/Column formation moves of 1x1 and
  //    2x2 units collapse into one clean arrow while genuinely split destinations
  //    remain distinct.
  std::vector<std::size_t> moveIndices;
  moveIndices.reserve(lines.size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].kind == NativeOrderLineKind::move)
      moveIndices.push_back(i);
  }
  const auto moveAdjacent = [](const NativeOrderLine &a, const NativeOrderLine &b) -> bool {
    if (a.destinationCell && b.destinationCell) {
      const int dx = std::abs(a.destinationCell->x - b.destinationCell->x);
      const int dy = std::abs(a.destinationCell->y - b.destinationCell->y);
      const int dz = std::abs(a.destinationCell->z - b.destinationCell->z);
      return std::max(dx, dy) <= 2 && dz <= 2;
    }
    return int(std::lround(a.to.x())) == int(std::lround(b.to.x())) &&
           int(std::lround(a.to.y())) == int(std::lround(b.to.y()));
  };
  std::vector<bool> visited(moveIndices.size(), false);
  std::vector<std::size_t> stack;
  for (std::size_t i = 0; i < moveIndices.size(); ++i) {
    if (visited[i])
      continue;
    visited[i] = true;
    stack.clear();
    stack.push_back(i);
    QPointF fromSum(0.0, 0.0);
    QPointF toSum(0.0, 0.0);
    unsigned count = 0;
    while (!stack.empty()) {
      const std::size_t cur = stack.back();
      stack.pop_back();
      const auto &curLine = lines[moveIndices[cur]];
      fromSum += curLine.from;
      toSum += curLine.to;
      ++count;
      for (std::size_t j = 0; j < moveIndices.size(); ++j) {
        if (!visited[j] && moveAdjacent(curLine, lines[moveIndices[j]])) {
          visited[j] = true;
          stack.push_back(j);
        }
      }
    }
    result.push_back({NativeOrderLineKind::move,
                      fromSum / double(count),
                      toSum / double(count),
                      count});
  }

  // 2. Group Attack and Follow orders by exact projected destination and kind.
  struct ExactGroup {
    QPointF fromSum;
    QPointF toSum;
    unsigned count = 0;
  };
  std::map<std::tuple<std::uint8_t, int, int>, ExactGroup> exactGrouped;
  for (const auto &line : lines) {
    if (line.kind == NativeOrderLineKind::move)
      continue;
    auto &group = exactGrouped[{static_cast<std::uint8_t>(line.kind),
                                int(std::lround(line.to.x())),
                                int(std::lround(line.to.y()))}];
    group.fromSum += line.from;
    group.toSum += line.to;
    ++group.count;
  }
  for (const auto &[key, group] : exactGrouped) {
    const auto kind = static_cast<NativeOrderLineKind>(std::get<0>(key));
    result.push_back({kind,
                      group.fromSum / double(group.count),
                      group.toSum / double(group.count),
                      group.count});
  }

  // Deterministic draw order independent of selection iteration order.
  std::sort(result.begin(), result.end(),
            [](const NativeGroupedOrderLine &a, const NativeGroupedOrderLine &b) {
              return std::make_tuple(static_cast<std::uint8_t>(a.kind),
                                     int(std::lround(a.to.x())),
                                     int(std::lround(a.to.y())),
                                     int(std::lround(a.from.x())),
                                     int(std::lround(a.from.y()))) <
                     std::make_tuple(static_cast<std::uint8_t>(b.kind),
                                     int(std::lround(b.to.x())),
                                     int(std::lround(b.to.y())),
                                     int(std::lround(b.from.x())),
                                     int(std::lround(b.from.y())));
            });
  return result;
}

QString nativeCreatureStatusLabel(const NativeCreatureStatus &status) {
  if (status.kind == NativeCreatureStatusKind::returning)
    return QStringLiteral("Returning to position");
  if (status.kind == NativeCreatureStatusKind::escape)
    return QStringLiteral("Escaping danger");
  if (status.kind != NativeCreatureStatusKind::retreat)
    return {};
  QString label = QStringLiteral("Retreating");
  if (status.targetType > 0u) {
    const unsigned t = status.targetType - 1u;
    QString targetName;
    if (t == 0u || t == 24u || t == 25u || t == 26u)
      targetName = QStringLiteral("Wizard");
    else if (t < 27u)
      targetName = QString::fromLatin1(encounter::creatureName(t));
    if (!targetName.isEmpty())
      label += QStringLiteral(" from ") + targetName;
  }
  return label;
}

std::vector<NativeCreatureStatus> collectNativeCreatureStatuses(
    const EncounterScene &scene,
    const std::vector<SceneIdentity> &selection) {
  std::vector<NativeCreatureStatus> out;
  const auto &committed = scene.committed();
  const auto dims = committed.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return out;

  const auto status = scene.battle();
  const auto &actors = committed.world.creatures;
  const int localOwner = committed.world.localOwner;
  if (localOwner < 0 || localOwner >= 8)
    return out;

  const auto &fowVis = scene.minimapVisibility();
  const bool hasFowVis =
      scene.inWorldFogOfWar() &&
      fowVis.size() == std::size_t(dims.x) * std::size_t(dims.y);
  const auto cellVisible = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
  };

  std::vector<bool> selectedSlots(actors.size(), false);
  for (const auto &sid : selection) {
    if (sid.family == game::Family::creature && sid.slot < actors.size())
      selectedSlots[sid.slot] = true;
  }

  const reconstruction::TerrainViewProjection proj(unsigned(dims.x), unsigned(dims.y),
                                                   scene.scene().camera());
  const auto validScreenPoint = [](const QPointF &pt) -> bool {
    return std::isfinite(pt.x()) && std::isfinite(pt.y()) &&
           pt.x() >= -65536.0 && pt.x() <= 65536.0 &&
           pt.y() >= -65536.0 && pt.y() <= 65536.0;
  };

  for (unsigned slot = 0; slot < actors.size(); ++slot) {
    if (slot >= committed.generations.size() || committed.generations[slot] == 0u)
      continue;
    const SceneIdentity sid{game::Family::creature, slot, committed.generations[slot]};
    if (!scene.selectable(sid))
      continue;
    const auto &actor = actors[slot];
    const auto &ai = actor.ai;
    if (!ai.active || ai.health == 0 || ai.owner != localOwner || ai.type >= 27u)
      continue;

    const unsigned effBehavior = (ai.pending != 0u) ? ai.pending : ai.behavior;
    if (effBehavior != 11u)
      continue;

    NativeCreatureStatusKind kind;
    if (actor.substate == 2u)
      kind = NativeCreatureStatusKind::retreat;
    else if (actor.substate == 6u)
      kind = NativeCreatureStatusKind::escape;
    else if (actor.substate == 7u)
      kind = NativeCreatureStatusKind::returning;
    else
      continue;

    const auto fineCenter = scene.interpolatedActorFineCenter(sid);
    if (!fineCenter)
      continue;
    const auto p = proj.project(fineCenter->x, fineCenter->y, fineCenter->z);
    const QPointF anchor{double(p[0]), double(p[1])};
    if (!validScreenPoint(anchor))
      continue;

    std::uint32_t targetType = 0u;
    if (kind == NativeCreatureStatusKind::retreat) {
      const int targetSlot = ai.target;
      if (targetSlot >= 0 && std::size_t(targetSlot) < actors.size() &&
          unsigned(targetSlot) != slot &&
          std::size_t(targetSlot) < committed.generations.size() &&
          committed.generations[unsigned(targetSlot)] != 0u) {
        const SceneIdentity targetId{game::Family::creature, unsigned(targetSlot),
                                     committed.generations[unsigned(targetSlot)]};
        const auto &targetActor = actors[unsigned(targetSlot)];
        if (scene.selectable(targetId) && targetActor.ai.active && targetActor.ai.health > 0 &&
            targetActor.ai.type < 27u) {
          bool visible = ownerIsAlliedToLocal(targetActor.ai.owner, status);
          if (!visible) {
            visible = true;
            if (targetActor.specialVision > 0 && !targetActor.ai.visible[unsigned(localOwner)])
              visible = false;
            if (visible && committed.native.ownerVisibility) {
              bool vis = targetActor.ai.visible[unsigned(localOwner)];
              if (!vis && targetActor.specialVision == 0)
                vis = cellVisible(targetActor.ai.position.x, targetActor.ai.position.y);
              if (!vis)
                visible = false;
            }
            if (visible && !cellVisible(targetActor.ai.position.x, targetActor.ai.position.y))
              visible = false;
          }
          if (visible)
            targetType = targetActor.ai.type + 1u;
        }
      }
    }

    out.push_back({slot + 1u, kind, ai.type, targetType, anchor, selectedSlots[slot]});
  }
  return out;
}

void paintEncounterOverlays(QPainter &painter, const EncounterScene &scene,
                            const std::vector<SceneIdentity> &selection,
                            encounter::BattleMode mode,
                            const QRectF &targetRect,
                            bool showCreatureTitles,
                            NativeStatusOverlayState *statusState) {
  const auto status = scene.battle();
  if (!status)
    return;
  const auto &committed = scene.committed();
  const auto &actors = committed.world.creatures;
  const auto &vp = scene.viewport();
  const double sceneW = double(vp.right - vp.left);
  const double sceneH = double(vp.bottom - vp.top);

  painter.save();
  if (!targetRect.isEmpty() && sceneW > 0.0 && sceneH > 0.0) {
    painter.setClipRect(targetRect);
    painter.translate(targetRect.topLeft());
    painter.scale(targetRect.width() / sceneW, targetRect.height() / sceneH);
  }

  const auto &fowVis = scene.minimapVisibility();
  const auto dimsVis = committed.world.dimensions;
  const bool hasFowVis =
      scene.inWorldFogOfWar() && dimsVis.x > 0 && dimsVis.y > 0 &&
      fowVis.size() == std::size_t(dimsVis.x) * std::size_t(dimsVis.y);
  auto cellExplored = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dimsVis.x || cy < 0 || cy >= dimsVis.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dimsVis.x) + std::size_t(cx)] > 0u;
  };
  auto cellVisible = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dimsVis.x || cy < 0 || cy >= dimsVis.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dimsVis.x) + std::size_t(cx)] >= 2u;
  };

  const auto dims = committed.world.dimensions;
  const bool canProject = dims.x > 0 && dims.x <= 128 && dims.y > 0 && dims.y <= 128 &&
                          dims.z > 0 && dims.z <= 32;
  (void)cellExplored;
  (void)cellVisible;

  // Project S5 + S6 battlefield visuals (extended wizard effects, creature
  // projectiles, map items, world objects) using the exact scene camera.
  if (canProject) {
    const reconstruction::TerrainViewProjection proj(unsigned(dims.x), unsigned(dims.y),
                                                     scene.scene().camera());
    const auto projectFine = [&](int fx, int fy, int fz) -> QPointF {
      const auto p = proj.project(fx, fy, fz);
      return QPointF(double(p[0]), double(p[1]));
    };
    const auto projectCell = [&](command_session::model::Cell cell) -> QPointF {
      return projectFine(cell.x * 32 + 16, cell.y * 32 + 16, cell.z * 16);
    };
    const auto onScreen = [&](QPointF pt) {
      return pt.x() >= -96.0 && pt.x() <= sceneW + 96.0 &&
             pt.y() >= -96.0 && pt.y() <= sceneH + 96.0;
    };

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const auto &art = scene.artAtlas();
    auto drawCenteredSprite = [&](const QImage &sprite, QPointF pt, int maxDim) -> bool {
      if (sprite.isNull())
        return false;
      int w = sprite.width();
      int h = sprite.height();
      if (w > maxDim || h > maxDim) {
        const double scale = double(maxDim) / double(std::max(w, h));
        w = std::max(8, int(std::round(double(w) * scale)));
        h = std::max(8, int(std::round(double(h) * scale)));
      }
      painter.drawImage(QRectF(pt.x() - double(w) * 0.5, pt.y() - double(h) * 0.5, w, h), sprite);
      return true;
    };

    // 0. Owner-0 observation-point fog beacons (trueSight in gold, standard in teal).
    //    Skip duplicate ground ring when GPU in-world spell VFX already renders it.
    const bool gpuVfx = scene.inWorldSpellVfx();
    for (const auto &op : committed.native.observationPoints) {
      if (op.owner != 0 || (!op.permanent && op.remaining == 0))
        continue;
      const QPointF center = projectCell(op.position);
      if (!onScreen(center))
        continue;
      const QColor tint = op.trueSight ? QColor("#ffe086") : QColor("#68e0d8");
      if (!gpuVfx) {
        const double rx = std::clamp(double(op.range) * 14.0, 20.0, 140.0);
        painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 22));
        painter.setPen(QPen(tint, 1.5, Qt::DotLine));
        painter.drawEllipse(center, rx, rx * 0.5);
      }
      painter.setBrush(tint);
      painter.setPen(Qt::NoPen);
      painter.drawEllipse(center, 3.5, 3.5);
    }

    // 0b. Active scripted dialogue speaker marker.
    // When authentic Creatures/Hermes.spr + Hermes.ani is active in-world, skip the
    // synthetic QPainter silhouette and yellow ring (Hermes renders with real sprites,
    // projected ground shadow, and PE32 Illuminate lighting).
    if (const auto &df = scene.dialogueFocus();
        df.active && !(df.isHermes && scene.hasAuthenticHermesSprite())) {
      const QPointF sp = projectCell({df.speakerCell.x, df.speakerCell.y, df.speakerCell.z});
      if (onScreen(sp)) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        // Soft golden spotlight ring on ground under speaker
        painter.setPen(QPen(QColor(255, 226, 132, 180), 1.8));
        painter.setBrush(QColor(255, 214, 110, 42));
        painter.drawEllipse(sp, 18.0, 9.0);
        if (df.isHermes) {
          // Fallback silhouette when Creatures/Hermes.spr is unavailable in minimal fixtures.
          QPainterPath raven;
          const double x = sp.x();
          const double y = sp.y() - 10.0;
          raven.moveTo(x, y - 4.0);
          raven.quadTo(x - 10.0, y - 15.0, x - 16.0, y - 11.0); // left wing
          raven.quadTo(x - 9.0, y - 3.0, x - 4.0, y + 4.0);
          raven.lineTo(x - 6.0, y + 11.0);                      // tail
          raven.lineTo(x + 6.0, y + 11.0);
          raven.lineTo(x + 4.0, y + 4.0);
          raven.quadTo(x + 9.0, y - 3.0, x + 16.0, y - 11.0);   // right wing
          raven.quadTo(x + 10.0, y - 15.0, x, y - 4.0);
          painter.setPen(QPen(QColor("#1e2330"), 1.2));
          painter.setBrush(QColor("#10131c"));
          painter.drawPath(raven);
          // Beak highlight
          painter.setBrush(QColor("#d9b468"));
          painter.setPen(Qt::NoPen);
          painter.drawEllipse(QPointF(x, y - 6.0), 2.2, 2.2);
        }
        painter.restore();
      }
    }

    // 1. Stage S6 map items (mana shards, ingredients, talismans, food) using
    //    real installed Sprites/manayellow.spr & Sprites/magico64.spr with fallback.
    if (committed.native.wizards && !committed.native.wizards->strategic.items.empty()) {
      for (const auto &item : committed.native.wizards->strategic.items) {
        if (!item.active || !cellExplored(item.position.x, item.position.y))
          continue;
        const QPointF pt = projectCell(item.position);
        if (!onScreen(pt))
          continue;
        const QPointF iconPt(pt.x(), pt.y() - 8.0);
        const QImage sprite =
            art.mapItemSprite(unsigned(item.kind), item.itemId, committed.native.tick);
        if (drawCenteredSprite(sprite, iconPt, 26))
          continue;
        QColor fill("#4fcaff");
        QColor border("#d8f6ff");
        switch (item.kind) {
        case command_session::NativeMapItemKind::manaShard:
          fill = QColor("#45d4ff");
          border = QColor("#dffaff");
          break;
        case command_session::NativeMapItemKind::ingredient:
          fill = QColor("#4ce08a");
          border = QColor("#e0ffec");
          break;
        case command_session::NativeMapItemKind::talisman:
          fill = item.itemId == 0u   ? QColor("#7cc6ff")
                 : item.itemId == 2u ? QColor("#f26d7d")
                                     : QColor("#f5d162");
          border = QColor("#fff7d6");
          break;
        case command_session::NativeMapItemKind::food:
          fill = QColor("#f5a642");
          border = QColor("#fff0d4");
          break;
        }
        const int x = int(std::round(pt.x())), y = int(std::round(pt.y())) - 6;
        const QPolygon diamond{{x, y - 9}, {x + 8, y}, {x, y + 9}, {x - 8, y}};
        painter.setPen(QPen(QColor("#101724"), 3));
        painter.setBrush(fill);
        painter.drawPolygon(diamond);
        painter.setPen(QPen(border, 1.5));
        painter.drawPolygon(diamond);
      }
    }

    // 2. Stage S5 interactive/destructible world objects.
    // Authentic effectani.cfg sprites are rendered depth-sorted in OpenGL by native_source.cpp
    // whenever effects6/effects1 are registered; fall back to EncounterArtAtlas QImages otherwise.
    for (const auto &obj : committed.native.worldObjects) {
      if (!obj.active || !cellExplored(obj.position.x, obj.position.y))
        continue;
      const QPointF pt = projectCell(obj.position);
      if (!onScreen(pt))
        continue;
      const int x = int(std::round(pt.x())), y = int(std::round(pt.y())) - 6;
      const bool genericDestructible =
          obj.category == command_session::NativeWorldObjectKind::destructible &&
          obj.objectType == 0u;
      const bool depthSortedNative =
          !genericDestructible && scene.hasDepthSortedObjectSprite(obj.objectType);
      if (!depthSortedNative) {
        const QImage sprite =
            genericDestructible
                ? QImage{}
                : art.worldObjectSprite(obj.objectType, committed.native.tick);
        if (!drawCenteredSprite(sprite, QPointF(pt.x(), pt.y() - 8.0), 28)) {
          QColor fill("#f0b84c");
          switch (obj.category) {
          case command_session::NativeWorldObjectKind::food: fill = QColor("#f5a642"); break;
          case command_session::NativeWorldObjectKind::manaArtifact: fill = QColor("#45d4ff"); break;
          case command_session::NativeWorldObjectKind::talisman: fill = QColor("#ffe086"); break;
          case command_session::NativeWorldObjectKind::chest: fill = QColor("#d99a36"); break;
          case command_session::NativeWorldObjectKind::destructible: fill = QColor("#a67c52"); break;
          }
          painter.setPen(QPen(QColor("#101724"), 2));
          painter.setBrush(fill);
          painter.drawRoundedRect(QRect(x - 7, y - 7, 14, 14), 3, 3);
        }
      }
      if (obj.category == command_session::NativeWorldObjectKind::destructible &&
          obj.maximumHealth > 0 && obj.health < obj.maximumHealth) {
        const QRect obar(x - 12, y - 14, 24, 4);
        painter.fillRect(obar.adjusted(-1, -1, 1, 1), Qt::black);
        painter.fillRect(obar.left(), obar.top(),
                         int(24 * obj.health / obj.maximumHealth), 4, QColor("#e8a848"));
      }
    }

    // 2b. Interactive campaign doors & gates (DoorGateSystem / MNMDR01).
    if (const auto *ms = scene.missionSession(); ms && !ms->doors().doors().empty()) {
      for (const auto &door : ms->doors().doors()) {
        if (door.state == game::DoorState::destroyed)
          continue;
        const command_session::model::Cell center{
            (door.minCorner.x + door.maxCorner.x) / 2,
            (door.minCorner.y + door.maxCorner.y) / 2,
            door.minCorner.z};
        if (!cellExplored(center.x, center.y))
          continue;
        const QPointF pt = projectCell(center);
        if (!onScreen(pt))
          continue;
        const int x = int(std::round(pt.x()));
        const int y = int(std::round(pt.y())) - 10;
        const bool isOpen = (door.state == game::DoorState::open ||
                             door.state == game::DoorState::opening);
        const bool isLocked = (!isOpen && door.lockMode != game::DoorLockMode::unlocked);
        const QColor stroke = isOpen     ? QColor("#6cf2a8")
                              : isLocked ? QColor("#f26d7d")
                                         : QColor("#f0c259");
        const QColor fill = isOpen     ? QColor(72, 210, 130, 65)
                            : isLocked ? QColor(200, 58, 72, 145)
                                       : QColor(176, 128, 54, 155);
        painter.setPen(QPen(QColor("#101724"), 3));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRect(x - 9, y - 11, 18, 22), 5, 5);
        painter.setPen(QPen(stroke, 1.8));
        painter.drawRoundedRect(QRect(x - 9, y - 11, 18, 22), 5, 5);
        if (isLocked) {
          painter.setBrush(QColor("#ffe6a0"));
          painter.setPen(Qt::NoPen);
          painter.drawEllipse(QPointF(x, y), 3.0, 3.0);
        }
      }
    }

    // 3. Stage S6 extended wizard effects (projectiles, lightning/Chain Lightning
    //    trails, persistent AoE hazards, bombardment, totems, Bury/Disenchant).
    if (committed.native.wizards) {
      for (const auto &e : committed.native.wizards->effects) {
        if (!e.active || !e.extended)
          continue;
        const auto &ex = *e.extended;
        const bool alliedEffect = ownerIsAlliedToLocal(int(ex.owner), status);
        auto allowEffectCell = [&](int cx, int cy) {
          return alliedEffect ? cellExplored(cx, cy) : cellVisible(cx, cy);
        };
        const unsigned pulse = committed.native.tick & 7u;
        switch (ex.kind) {
        case command_session::NativeExtendedEffectKind::persistentZone: {
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const QPointF center = projectCell(ex.aim);
          if (!onScreen(center))
            break;
          QColor stroke("#ff7a33");
          QColor fill(255, 110, 40, 58);
          switch (e.spell) {
          case 33: stroke = QColor("#7be64c"); fill = QColor(110, 220, 70, 58); break; // Gooey Blob
          case 35: stroke = QColor("#4cc96a"); fill = QColor(65, 185, 95, 58); break; // Tangle Vine
          case 58: stroke = QColor("#ff6e2e"); fill = QColor(255, 95, 35, 64); break; // Fire
          case 65: stroke = QColor("#9be043"); fill = QColor(135, 200, 50, 58); break; // Pestilence
          case 68: stroke = QColor("#8f94d6"); fill = QColor(125, 130, 210, 55); break; // Sloth
          case 75: stroke = QColor("#bfe6ff"); fill = QColor(175, 225, 255, 58); break; // Tornado
          case 76: stroke = QColor("#d46bff"); fill = QColor(195, 90, 255, 55); break; // Terror
          case 77: stroke = QColor("#7fe0f5"); fill = QColor(110, 210, 235, 55); break; // Magic Mist
          case 81: stroke = QColor("#ffe27a"); fill = QColor(255, 220, 110, 62); break; // Judgement
          default: break;
          }
          if (!gpuVfx) {
            const double rx = std::clamp(double(ex.radius) * 18.0 + double(pulse), 24.0, 160.0);
            const double ry = rx * 0.5;
            painter.setBrush(fill);
            painter.setPen(QPen(stroke, 2.0, Qt::DashLine));
            painter.drawEllipse(center, rx, ry);
          }
          if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
            const QImage hzSprite = art.effectSprite(unsigned(ex.kind), e.spell, committed.native.tick);
            if (!drawCenteredSprite(hzSprite, QPointF(center.x(), center.y() - 10.0), 38) && !gpuVfx) {
              painter.setBrush(stroke);
              painter.drawEllipse(center, 4.0, 4.0);
            }
          }
          break;
        }
        case command_session::NativeExtendedEffectKind::totem: {
          if (!allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const QPointF base = projectCell(ex.aim);
          if (!onScreen(base))
            break;
          const QColor tint = e.spell == 69   ? QColor("#6cf2a8")
                              : e.spell == 70 ? QColor("#7cc6ff")
                              : e.spell == 91 ? QColor("#f26d7d")
                                              : QColor("#e396ff");
          if (!gpuVfx) {
            const double rx = std::clamp(double(ex.radius) * 16.0, 22.0, 140.0);
            painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 42));
            painter.setPen(QPen(tint, 1.8, Qt::DotLine));
            painter.drawEllipse(base, rx, rx * 0.5);
          }
          if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
            const QImage totSprite = art.effectSprite(unsigned(ex.kind), e.spell, committed.native.tick);
            if (!drawCenteredSprite(totSprite, QPointF(base.x(), base.y() - 18.0), 42)) {
              const int x = int(std::round(base.x())), y = int(std::round(base.y()));
              painter.setPen(QPen(QColor("#101724"), 2));
              painter.setBrush(tint);
              painter.drawRoundedRect(QRect(x - 5, y - 28, 10, 28), 3, 3);
              painter.setBrush(QColor("#fff8d6"));
              painter.drawEllipse(QPointF(x, y - 30), 6.0, 6.0);
            }
          }
          break;
        }
        case command_session::NativeExtendedEffectKind::lightning: {
          if (gpuVfx)
            break;
          if (!allowEffectCell(ex.aim.x, ex.aim.y) && !allowEffectCell(ex.origin.x, ex.origin.y))
            break;
          std::vector<QPointF> pts;
          pts.push_back(projectCell(ex.origin));
          for (const auto &tc : ex.trailCells)
            pts.push_back(projectCell(tc));
          if (pts.size() == 1)
            pts.push_back(projectCell(ex.aim));
          for (std::size_t k = 1; k < pts.size(); ++k) {
            const QPointF a = pts[k - 1], b = pts[k];
            const QPointF mid((a.x() + b.x()) * 0.5 + ((k + pulse) & 1u ? 7.0 : -7.0),
                              (a.y() + b.y()) * 0.5 - 6.0);
            painter.setPen(QPen(QColor(90, 200, 255, 190), 5.0, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(a, mid);
            painter.drawLine(mid, b);
            painter.setPen(QPen(QColor("#ffffff"), 2.0, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(a, mid);
            painter.drawLine(mid, b);
          }
          break;
        }
        case command_session::NativeExtendedEffectKind::areaProjectile: {
          const int cellX = e.placement.active ? (int(e.placement.units[0]) >> 5) : ex.aim.x;
          const int cellY = e.placement.active ? (int(e.placement.units[1]) >> 5) : ex.aim.y;
          if (!allowEffectCell(cellX, cellY))
            break;
          const QPointF pt = e.placement.active
                                 ? projectFine(int(e.placement.units[0]),
                                               int(e.placement.units[1]),
                                               int(e.placement.units[2]))
                                 : projectCell(ex.aim);
          if (!onScreen(pt))
            break;
          if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
            const QImage projSprite = art.effectSprite(unsigned(ex.kind), e.spell, committed.native.tick);
            if (!drawCenteredSprite(projSprite, pt, 32) && !gpuVfx) {
              const QColor core = e.spell == 73 ? QColor("#89dcff") : QColor("#ff9b3d");
              const QColor halo = e.spell == 73 ? QColor(80, 190, 255, 110)
                                                : QColor(255, 95, 30, 120);
              painter.setPen(Qt::NoPen);
              painter.setBrush(halo);
              painter.drawEllipse(pt, 12.0, 12.0);
              painter.setPen(QPen(QColor("#fff7d6"), 1.5));
              painter.setBrush(core);
              painter.drawEllipse(pt, 6.0, 6.0);
            }
          }
          break;
        }
        case command_session::NativeExtendedEffectKind::bombardment: {
          if (gpuVfx || !allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const QPointF center = projectCell(ex.aim);
          if (!onScreen(center))
            break;
          const bool storm = e.spell == 88;
          const QColor tint = storm ? QColor("#7ce2ff") : QColor("#ff6b2e");
          const double rx = std::clamp(double(ex.radius) * 18.0, 28.0, 150.0);
          painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 46));
          painter.setPen(QPen(tint, 2.0));
          painter.drawEllipse(center, rx, rx * 0.5);
          // Falling meteor / lightning streak.
          const QPointF sky(center.x() - 24.0 + double(pulse) * 3.0, center.y() - 72.0);
          painter.setPen(QPen(QColor("#fff3c4"), 3.0, Qt::SolidLine, Qt::RoundCap));
          painter.drawLine(sky, center);
          break;
        }
        case command_session::NativeExtendedEffectKind::terrainEdit: {
          if (gpuVfx || !allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const QPointF center = projectCell(ex.aim);
          if (!onScreen(center))
            break;
          const bool bury = e.spell == 38;
          const QColor tint = bury ? QColor("#d9a05b") : QColor("#ffe086");
          const double rx = std::clamp(double(ex.radius) * 16.0, 24.0, 120.0);
          painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 52));
          painter.setPen(QPen(tint, 2.2));
          painter.drawEllipse(center, rx, rx * 0.5);
          break;
        }
        case command_session::NativeExtendedEffectKind::targetedBuff:
        case command_session::NativeExtendedEffectKind::targetedDebuff: {
          if (gpuVfx || !allowEffectCell(ex.aim.x, ex.aim.y))
            break;
          const QPointF center = projectCell(ex.aim);
          if (!onScreen(center))
            break;
          const QColor tint =
              ex.kind == command_session::NativeExtendedEffectKind::targetedBuff
                  ? QColor("#7cc6ff")
                  : QColor("#e070ff");
          painter.setBrush(Qt::NoBrush);
          painter.setPen(QPen(tint, 2.2));
          painter.drawEllipse(center, 18.0 + double(pulse), 10.0 + double(pulse) * 0.5);
          break;
        }
        case command_session::NativeExtendedEffectKind::summonThrow:
        case command_session::NativeExtendedEffectKind::castDelivery: {
          if (!e.placement.active)
            break;
          const int cx = int(e.placement.position[0]);
          const int cy = int(e.placement.position[1]);
          if (!allowEffectCell(cx, cy))
            break;
          const QPointF pt = projectFine(int(e.placement.units[0]),
                                         int(e.placement.units[1]),
                                         int(e.placement.units[2]));
          if (!onScreen(pt))
            break;
          if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
            const bool isChaos = (e.spell >= 8u && e.spell <= 14u) || e.spell == 23u;
            const bool isLaw = (e.spell >= 1u && e.spell <= 7u) || e.spell == 20u;
            const QColor core = isLaw ? QColor("#8ce4ff")
                                      : (isChaos ? QColor("#ff7b4a") : QColor("#88ff9c"));
            const QColor halo = isLaw ? QColor(80, 195, 255, 115)
                                      : (isChaos ? QColor(255, 85, 35, 115)
                                                 : QColor(80, 235, 120, 115));
            painter.setPen(Qt::NoPen);
            painter.setBrush(halo);
            painter.drawEllipse(pt, 11.0, 11.0);
            painter.setPen(QPen(QColor("#fff8df"), 1.4));
            painter.setBrush(core);
            painter.drawEllipse(pt, 5.5, 5.5);
          }
          break;
        }
        case command_session::NativeExtendedEffectKind::none:
        default:
          break;
        }
      }
    }

    // 4. Stage S5 creature ranged projectiles (SPELL_93..100).
    if (!gpuVfx) {
      for (const auto &pr : committed.native.projectiles) {
        if (!pr.active || !pr.placement.active)
          continue;
        const bool alliedProj =
            pr.attacker < actors.size() &&
            ownerIsAlliedToLocal(actors[pr.attacker].ai.owner, status);
        const int pCellX = int(pr.placement.units[0]) >> 5;
        const int pCellY = int(pr.placement.units[1]) >> 5;
        if (!(alliedProj ? cellExplored(pCellX, pCellY) : cellVisible(pCellX, pCellY)))
          continue;
        const QPointF pt = projectFine(int(pr.placement.units[0]),
                                       int(pr.placement.units[1]),
                                       int(pr.placement.units[2]));
        if (!onScreen(pt))
          continue;
        QColor tint("#ffd875");
        switch (pr.spell) {
        case 93: tint = QColor("#f5d76e"); break; // Arrow
        case 94: tint = QColor("#c8c2b8"); break; // Stone
        case 95: tint = QColor("#e0e6ef"); break; // Spear
        case 96: tint = QColor("#8be356"); break; // Quill
        case 97: tint = QColor("#d48cff"); break; // Hypnotic Gaze
        case 98: tint = QColor("#78dcff"); break; // Magic Arrow
        case 99: tint = QColor("#ff7b33"); break; // Fire Attack
        case 100: tint = QColor("#a8f0ff"); break; // Bolt Lightning
        default: break;
        }
        painter.setPen(QPen(QColor("#101724"), 2.0));
        painter.setBrush(tint);
        painter.drawEllipse(pt, 5.0, 5.0);
      }
    }

    // 4b. Stage S7b open scripted campaign mission portals.
    if (const auto mission = scene.missionStatus()) {
      const unsigned pulse = committed.native.tick & 7u;
      for (const auto &portal : mission->portals) {
        if (!portal.open || !cellExplored(portal.arenaPosition.x, portal.arenaPosition.y))
          continue;
        const QPointF pt = projectCell(portal.arenaPosition);
        if (!onScreen(pt))
          continue;
        if (!gpuVfx) {
          painter.setPen(QPen(QColor("#ffe086"), 3.0));
          painter.setBrush(QColor(80, 210, 255, 72));
          painter.drawEllipse(pt, 24.0 + double(pulse) * 1.2, 12.0 + double(pulse) * 0.6);
          painter.setPen(QPen(QColor("#82ecff"), 2.0));
          painter.setBrush(QColor(255, 224, 134, 90));
          painter.drawEllipse(QPointF(pt.x(), pt.y() - 6.0), 14.0, 22.0);
        }
        painter.setPen(QColor("#fff4cf"));
        painter.drawText(QRectF(pt.x() - 48.0, pt.y() - 42.0, 96.0, 16.0),
                         Qt::AlignCenter, QStringLiteral("PORTAL"));
      }
    }

    // 5. Selected living owned unit order lines (Move/Attack/Follow), anchored
    //    at actor 3D center of mass with adjacent-formation Move clustering and
    //    shared-target Attack/Follow grouping.
    if (const auto orderLines = collectNativeOrderLines(scene, selection); !orderLines.empty()) {
      const auto grouped = groupNativeOrderLines(orderLines);

      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      if (sceneW > 0.0 && sceneH > 0.0) {
        painter.setClipRect(QRectF(double(vp.left), double(vp.top), sceneW, sceneH),
                            Qt::IntersectClip);
      }
      for (const auto &group : grouped) {
        const auto kind = group.kind;
        const QPointF a = group.from;
        const QPointF b = group.to;
        QPainterPath path;
        path.moveTo(a);
        path.lineTo(b);
        const QColor colour = kind == NativeOrderLineKind::move
                                  ? QColor(90, 215, 255, 230)
                              : kind == NativeOrderLineKind::attack
                                  ? QColor(255, 110, 100, 230)
                                  : QColor(145, 235, 140, 230);
        const Qt::PenStyle style =
            kind == NativeOrderLineKind::follow ? Qt::DashLine : Qt::SolidLine;
        painter.setPen(QPen(QColor(0, 0, 0, 160), 4.0, style, Qt::RoundCap));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
        painter.setPen(QPen(colour, 1.8, style, Qt::RoundCap));
        painter.drawPath(path);
        painter.setPen(QPen(colour, 1.8));
        painter.setBrush(Qt::NoBrush);
        if (kind == NativeOrderLineKind::move) {
          painter.drawEllipse(b, 5.0, 5.0);
        } else if (kind == NativeOrderLineKind::attack) {
          painter.drawLine(b + QPointF(-5.0, -5.0), b + QPointF(5.0, 5.0));
          painter.drawLine(b + QPointF(-5.0, 5.0), b + QPointF(5.0, -5.0));
        } else {
          QPolygonF diamond;
          diamond << (b + QPointF(0.0, -6.0)) << (b + QPointF(6.0, 0.0))
                  << (b + QPointF(0.0, 6.0)) << (b + QPointF(-6.0, 0.0));
          painter.drawPolygon(diamond);
        }
        const double length = std::hypot(b.x() - a.x(), b.y() - a.y());
        if (length > 18.0) {
          const QPointF d = (b - a) / length;
          const QPointF n(-d.y(), d.x());
          const QPointF tip = b - d * 8.0;
          painter.drawLine(tip, tip - d * 7.0 + n * 4.0);
          painter.drawLine(tip, tip - d * 7.0 - n * 4.0);
        }
      }
      painter.restore();
    }

    painter.restore();
  }

  for (const auto &entry : scene.frame().queue) {
    const auto &id = entry.actor;
    if (!id || id->family != game::Family::creature || !entry.draw.visible ||
        !scene.selectable(*id))
      continue;
    const auto &actor = actors.at(id->slot);
    const auto &a = actor.ai;
    if (!ownerIsAlliedToLocal(a.owner, status) &&
        !cellVisible(a.position.x, a.position.y))
      continue;
    const auto &resource = scene.scene().resources().resident(entry.draw.resource);
    const auto &frame = std::get<assets::Sprite>(resource.image).frames.at(entry.draw.frame);
    const auto left = entry.draw.anchorX - frame.originX;
    const auto top = entry.draw.anchorY - frame.originY;
    const QRect bar(left + int(frame.width) / 2 - 19, top - 10, 38, 5);

    // Visual status auras for Invisibility, Gorgon Stare, Levitate, and Windup.
    const auto &maint = committed.maintenance.at(id->slot);
    const auto &exec = committed.execution.at(id->slot);
    if (actor.specialVision > 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#b5e8ff"), 2.0, Qt::DashLine));
      painter.setBrush(QColor(160, 230, 255, 36));
      painter.drawEllipse(QRect(left - 2, top, int(frame.width) + 4, int(frame.height)));
      painter.restore();
    }
    if (maint.status8cd != 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#b8b2a8"), 2.5));
      painter.setBrush(QColor(150, 145, 138, 65));
      painter.drawEllipse(QRect(left - 3, top - 2, int(frame.width) + 6, int(frame.height) + 4));
      painter.restore();
    }
    if (maint.status744 > 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#ff7b3b"), 2.0));
      painter.setBrush(QColor(255, 120, 40, 48));
      painter.drawEllipse(QRect(left - 2, top - 1, int(frame.width) + 4, int(frame.height) + 2));
      painter.restore();
    }
    if (maint.status819 > 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#c894ff"), 2.0));
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) + 2), 18.0, 6.0);
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) - 3), 13.0, 4.0);
      painter.restore();
    }
    if (id->slot == status->wizard.slot && status->pendingCast) {
      const unsigned total = std::max(1u, status->pendingCast->totalTicks);
      const unsigned done = total > status->pendingCast->remainingTicks
                                ? total - status->pendingCast->remainingTicks
                                : 0u;
      const int spanAngle = int(360.0 * 16.0 * double(done) / double(total));
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      const QRect arcRect(bar.center().x() - 22, top - 20, 44, 44);
      painter.setPen(QPen(QColor("#101724"), 4.0));
      painter.drawEllipse(arcRect);
      painter.setPen(QPen(QColor("#ffe086"), 2.5));
      painter.drawArc(arcRect, 90 * 16, -spanAngle);
      painter.restore();
    }

    const QColor barColor =
        ownerFactionColor(a.owner, ownerIsAlliedToLocal(a.owner, status));
    if (a.type == 0 && status->wizards.size() > 2u) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#101724"), 4.0));
      painter.setBrush(Qt::NoBrush);
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) - 2), 18.0, 8.0);
      painter.setPen(QPen(barColor, 2.0));
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) - 2), 18.0, 8.0);
      painter.restore();
    }
    painter.fillRect(bar.adjusted(-1, -1, 1, 1), Qt::black);
    painter.fillRect(bar.left(), bar.top(),
                     a.maximumHealth > 0 ? int(38 * a.health / a.maximumHealth) : 0,
                     bar.height(), barColor);
    if (!scene.hasAuthenticLordKingSprite() &&
        (encounter::isVeterancyBattle(mode) || !status->realmLabel.empty())) {
      const auto progress = encounter::veterancy(committed, {id->slot, id->generation});
      if (progress) {
        painter.save();
        painter.setPen(QPen(Qt::black, 1));
        painter.setBrush(QColor("#ffda82"));
        for (unsigned i = 0; i < progress->rank; ++i) {
          const int x = bar.left() - 8 - int(i) * 8, y = bar.center().y();
          painter.drawPolygon(QPolygon{{x, y - 4}, {x + 4, y}, {x, y + 4}, {x - 4, y}});
        }
        painter.restore();
      }
    }
    int pipX = bar.right() + 8;
    auto drawStatusPip = [&](const QColor &color) {
      painter.save();
      painter.setPen(QPen(Qt::black, 1));
      painter.setBrush(color);
      const int y = bar.center().y();
      painter.drawPolygon(QPolygon{{pipX, y - 4}, {pipX + 4, y}, {pipX, y + 4}, {pipX - 4, y}});
      painter.restore();
      pipX += 8;
    };
    if (a.bloodLust)
      drawStatusPip(QColor("#ff3b30"));
    if (exec.mitigation90 > 0)
      drawStatusPip(QColor("#8eb8d9"));
    if (maint.status780 > 0)
      drawStatusPip(QColor("#ffd166"));
    if (exec.valueScale8ed > 0)
      drawStatusPip(QColor("#ffe086"));
    if (maint.status8c5 > 0)
      drawStatusPip(QColor("#5ee0a0"));
    if (maint.status8d5 > 0)
      drawStatusPip(QColor("#7ae556"));
    if (a.flying > 0)
      drawStatusPip(QColor("#90d4ff"));
    const bool isSelected =
        std::find(selection.begin(), selection.end(), *id) != selection.end();
    const bool allied = ownerIsAlliedToLocal(a.owner, status);
    const auto &markerArt = scene.artAtlas();
    // Authentic Sprites/markers.spr owner faction icon (frames 26..33) on non-local units.
    if (a.owner > 0 && a.owner < 8) {
      if (const QImage ownerBadge = markerArt.markerFrame(26u + unsigned(a.owner));
          !ownerBadge.isNull()) {
        painter.drawImage(bar.left() - ownerBadge.width() - 3,
                          bar.center().y() - ownerBadge.height() / 2, ownerBadge);
      }
    }
    if (isSelected) {
      // Authentic Sprites/markers.spr 4-corner selection brackets:
      // 0..3 = player 1x1, 8..11 = player 2x2, 34..37 = allied, 12..15 = enemy/neutral.
      const unsigned baseCorner =
          (a.owner == 0) ? (actor.width >= 2u ? 8u : 0u) : (allied ? 34u : 12u);
      const QImage tl = markerArt.markerFrame(baseCorner + 0u);
      const QImage tr = markerArt.markerFrame(baseCorner + 1u);
      const QImage bl = markerArt.markerFrame(baseCorner + 2u);
      const QImage br = markerArt.markerFrame(baseCorner + 3u);
      if (!tl.isNull() && !tr.isNull() && !bl.isNull() && !br.isNull()) {
        const int bx0 = left - 3;
        const int by0 = top - 3;
        const int bx1 = left + int(frame.width) + 3 - tr.width();
        const int by1 = top + int(frame.height) + 3 - bl.height();
        painter.drawImage(bx0, by0, tl);
        painter.drawImage(bx1, by0, tr);
        painter.drawImage(bx0, by1, bl);
        painter.drawImage(bx1, by1, br);
      } else {
        painter.setPen(QPen(QColor("#ffe086"), 2));
        painter.drawRect(bar.adjusted(-2, -2, 2, 2));
      }
    }
    if (showCreatureTitles) {
      QString title;
      if (a.type == 0) {
        for (const auto &ws : status->wizards) {
          if (ws.slot == id->slot && !ws.name.empty()) {
            title = QString::fromStdString(ws.name);
            break;
          }
        }
        if (title.isEmpty())
          title = QStringLiteral("Wizard");
      } else {
        title = QString::fromStdString(encounter::creatureName(a.type));
      }
      if (!title.isEmpty()) {
        painter.save();
        QFont labelFont = painter.font();
        labelFont.setPixelSize(10);
        labelFont.setBold(isSelected || a.type == 0);
        painter.setFont(labelFont);
        const QRect textRect(bar.center().x() - 60, bar.top() - 14, 120, 13);
        painter.setPen(QColor("#101724"));
        painter.drawText(textRect.translated(1, 1), Qt::AlignCenter, title);
        const QColor textColor = isSelected ? QColor("#ffe89e")
                                            : (allied ? QColor("#f0e8d4") : QColor("#ffb8a8"));
        painter.setPen(textColor);
        painter.drawText(textRect, Qt::AlignCenter, title);
        painter.restore();
      }
    }
  }

  // 6. Autonomous creature status badges (Retreat / Escape / Return) for all
  //    on-screen living owned units in behavior 11 substates 2/6/7.
  const auto creatureStatuses = collectNativeCreatureStatuses(scene, selection);
  if (statusState) {
    static constexpr qint64 kPulseDurationMs = 650;
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint8_t>, qint64> nextStarts;
    bool pulsing = false;
    for (const auto &st : creatureStatuses) {
      const auto key = std::make_tuple(st.slot, st.type, static_cast<std::uint8_t>(st.kind));
      const auto it = statusState->startedMs.find(key);
      const qint64 started = (it == statusState->startedMs.end()) ? statusState->nowMs : it->second;
      nextStarts[key] = started;
      if (statusState->nowMs - started < kPulseDurationMs)
        pulsing = true;
    }
    statusState->startedMs = std::move(nextStarts);
    statusState->anyPulsing = pulsing;
  }

  if (!creatureStatuses.empty() && sceneW >= 18.0 && sceneH >= 18.0) {
    const QRectF worldRect(double(vp.left), double(vp.top), sceneW, sceneH);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipRect(worldRect, Qt::IntersectClip);

    for (const auto &st : creatureStatuses) {
      if (!worldRect.contains(st.anchor))
        continue;
      QPointF center(st.anchor.x(), st.anchor.y() - 24.0);
      center.setX(std::clamp(center.x(), worldRect.left() + 9.0, worldRect.right() - 9.0));
      center.setY(std::clamp(center.y(), worldRect.top() + 9.0, worldRect.bottom() - 9.0));

      const bool returning = st.kind == NativeCreatureStatusKind::returning;
      const QColor colour = returning ? QColor(185, 205, 230) : QColor(255, 191, 70);

      double scale = 1.0;
      if (statusState) {
        const auto key = std::make_tuple(st.slot, st.type, static_cast<std::uint8_t>(st.kind));
        const auto it = statusState->startedMs.find(key);
        const qint64 age =
            (it == statusState->startedMs.end()) ? 650 : std::max<qint64>(0, statusState->nowMs - it->second);
        if (age < 650)
          scale = 1.0 + 0.15 * std::sin(3.141592653589793 * double(age) / 650.0);
      }

      painter.save();
      painter.translate(center);
      painter.scale(scale, scale);
      painter.setPen(QPen(QColor(8, 8, 8, 240), 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.setBrush(QColor(24, 20, 16, 230));
      painter.drawEllipse(QPointF(0.0, 0.0), 8.0, 8.0);
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(colour, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      QPainterPath icon;
      if (returning) {
        icon.moveTo(4.0, 4.0);
        icon.cubicTo(-5.0, 7.0, -7.0, -3.0, 0.0, -3.0);
        icon.lineTo(4.0, -3.0);
        icon.moveTo(1.0, -6.0);
        icon.lineTo(4.0, -3.0);
        icon.lineTo(1.0, 0.0);
      } else {
        // Two separated shield halves encode retreat/escape even without color.
        icon.moveTo(-1.0, -5.0);
        icon.lineTo(-5.0, -3.0);
        icon.lineTo(-4.0, 2.0);
        icon.lineTo(-1.0, 5.0);
        icon.moveTo(1.0, 5.0);
        icon.lineTo(4.0, 2.0);
        icon.lineTo(5.0, -3.0);
        icon.lineTo(1.0, -5.0);
        icon.moveTo(1.0, -5.0);
        icon.lineTo(-1.0, -1.0);
        icon.lineTo(2.0, 1.0);
        icon.lineTo(0.0, 5.0);
      }
      painter.drawPath(icon);
      painter.restore();

      const QRectF hit(center - QPointF(11.0, 11.0), QSizeF(22.0, 22.0));
      const bool hovered =
          statusState && statusState->cursorScenePos && hit.contains(*statusState->cursorScenePos);
      if (st.selected || hovered) {
        const QString label = nativeCreatureStatusLabel(st);
        if (!label.isEmpty()) {
          QFont font = painter.font();
          font.setPixelSize(12);
          font.setBold(false);
          painter.setFont(font);
          const QFontMetricsF metrics(font);
          const QSizeF size(metrics.horizontalAdvance(label) + 10.0, metrics.height() + 6.0);
          double x = center.x() + 12.0;
          if (x + size.width() > worldRect.right())
            x = center.x() - 12.0 - size.width();
          x = std::max(worldRect.left(), x);
          const double y = std::max(worldRect.top(),
                                    std::min(center.y() - size.height() * 0.5,
                                             worldRect.bottom() - size.height()));
          const QRectF box(QPointF(x, y), size);
          painter.setPen(QPen(colour, 1.0));
          painter.setBrush(QColor(18, 14, 10, 235));
          painter.drawRoundedRect(box, 3.0, 3.0);
          painter.setPen(QColor(255, 245, 220));
          painter.drawText(box.adjusted(5.0, 3.0, -5.0, -3.0),
                           Qt::AlignVCenter | Qt::AlignLeft, label);
        }
      }
    }
    painter.restore();
  }
  painter.restore();
}

} // namespace mnm::scene
