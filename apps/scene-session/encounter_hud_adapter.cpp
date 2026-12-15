#include "encounter_hud_adapter.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <QPainter>
#include <QPen>
#include <QPolygon>
#include <algorithm>
#include <cmath>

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

  const auto &cam = scene.scene().camera();
  const int camCellX = std::clamp(int(cam.column), 0, d.x - 1);
  const int camCellY = std::clamp(int(cam.row), 0, d.y - 1);
  const int camCellZ = std::clamp(int(cam.cutLevel), 0, d.z - 1);
  minimap.cameraCenter = {camCellX, camCellY, camCellZ};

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

  if (status && !status->realmLabel.empty()) {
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

    hud::HudUnitSnapshot u;
    u.id = toHudUnitId(sid);
    u.type = ai.type;
    u.name = speciesName(ai.type);
    u.faction = ai.owner == 0 ? hud::Faction::friendly : hud::Faction::enemy;
    u.title = QStringLiteral("%1 %2 #%3")
                  .arg(ai.owner ? QStringLiteral("Enemy") : QStringLiteral("Your"), u.name)
                  .arg(slot);
    u.isWizard = ai.type == 0;
    u.selectable = true;
    u.alive = true;
    u.selected = std::find(view.selection.begin(), view.selection.end(), sid) != view.selection.end();
    u.health = unsigned(ai.health);
    u.maxHealth = std::max(1u, unsigned(ai.maximumHealth));
    u.cell = {ai.position.x, ai.position.y, ai.position.z};
    u.stance = view.stance;

    if (slot < state.maintenance.size()) {
      const auto timer = state.maintenance[slot].timer94;
      if (ai.bloodLust && timer) {
        u.statuses.push_back({QStringLiteral("blood_lust"), QStringLiteral("Blood Lust"), timer,
                              true, QColor(QStringLiteral("#ff5b52"))});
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
    snap.wizard.health = status->health;
    snap.wizard.maxHealth = std::max(1u, unsigned(state.world.creatures.at(0).ai.maximumHealth));
    snap.wizard.mana = status->mana;
    snap.wizard.maxMana = std::max(1u, status->maximumMana);
    snap.wizard.enemyWizardHealth = status->enemyHealth;
    snap.wizard.enemyWizardMaxHealth =
        std::max(1u, unsigned(state.world.creatures.at(status->enemyWizardSlot).ai.maximumHealth));
    snap.wizard.controlledCreatures = friendlyLivingCreatures;
    snap.wizard.controlLimit = std::max(friendlyLivingCreatures, friendlyCreatureCapacity);

    // Equipped talismans reflecting the active battle spells.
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

    auto addSpell = [&](unsigned id, const QString &name, const QString &hotkey,
                        hud::SpellAlignment align, const char *talisman, unsigned cost,
                        bool visible, bool requiresTarget, const char *prompt,
                        const QString &desc) {
      hud::HudSpellSlot slot;
      slot.spellId = id;
      slot.name = name;
      slot.hotkey = hotkey;
      slot.alignment = align;
      slot.talismanName = QString::fromLatin1(talisman);
      slot.manaCost = cost;
      slot.visible = visible;
      slot.unlocked = visible;
      slot.ready = true;
      slot.hasEnoughMana = status->mana >= cost;
      slot.requiresTarget = requiresTarget;
      slot.targetPrompt = QString::fromLatin1(prompt);
      slot.description = desc;
      snap.wizard.spells.push_back(std::move(slot));
    };

    if (!status->summonSpells.empty()) {
      unsigned keyIndex = 1;
      for (const auto &sp : status->summonSpells) {
        const auto cname = QString::fromStdString(sp.name);
        const auto hk = keyIndex <= 9 ? QString::number(keyIndex++) : QString();
        addSpell(sp.spellId, QStringLiteral("Summon %1").arg(cname), hk,
                 hud::SpellAlignment::neutral, "Talisman of Neutrality", sp.cost,
                 true, false, "",
                 QStringLiteral("Summon an allied %1 beside your wizard.").arg(cname));
      }
      addSpell(42, QStringLiteral("Blood Lust"), QStringLiteral("B"),
               hud::SpellAlignment::chaos, "Talisman of Chaos", status->bloodLustCost,
               true, true, "Blood Lust • Click a friendly creature",
               QStringLiteral("Enrage a friendly creature to deal extra melee damage."));
      addSpell(41, QStringLiteral("Cure"), QStringLiteral("C"),
               hud::SpellAlignment::law, "Talisman of Law", status->cureCost, true,
               true, "Cure • Click an injured ally",
               QStringLiteral("Restore health to an allied unit."));
      addSpell(73, QStringLiteral("Magic Sphere"), QStringLiteral("M"),
               hud::SpellAlignment::chaos, "Talisman of Chaos", status->sphereCost,
               true, true, "Magic Sphere • Click an enemy",
               QStringLiteral("Launch an arcane missile at an enemy target."));
    } else {
      addSpell(17, QStringLiteral("Summon Crocodile"), QStringLiteral("1"),
               hud::SpellAlignment::neutral, "Talisman of Neutrality",
               status->summonCost, true, false, "",
               QStringLiteral("Summon an allied Crocodile beside your wizard."));
      addSpell(19, QStringLiteral("Summon Faun"), QStringLiteral("2"),
               hud::SpellAlignment::neutral, "Talisman of Neutrality",
               status->faunCost, status->roster, false, "",
               QStringLiteral("Summon an allied Faun beside your wizard."));
      addSpell(42, QStringLiteral("Blood Lust"), QStringLiteral("3"),
               hud::SpellAlignment::chaos, "Talisman of Chaos",
               status->bloodLustCost, status->roster, true,
               "Blood Lust • Click a friendly creature",
               QStringLiteral("Enrage a friendly creature to deal extra melee damage."));
      addSpell(41, QStringLiteral("Cure"), QStringLiteral("4"),
               hud::SpellAlignment::law, "Talisman of Law", status->cureCost, true,
               true, "Cure • Click an injured ally",
               QStringLiteral("Restore health to an allied unit."));
      addSpell(73, QStringLiteral("Magic Sphere"), QStringLiteral("5"),
               hud::SpellAlignment::chaos, "Talisman of Chaos",
               status->sphereCost, true, true, "Magic Sphere • Click an enemy",
               QStringLiteral("Launch an arcane missile at an enemy target."));
    }

    auto appendPowerSite = [&](const BattlePower &site) {
      const bool blue = site.player >= 0;
      const bool red = site.enemy >= 0;
      hud::HudPlaceOfPower pop;
      pop.cell = {site.stand.x, site.stand.y, site.stand.z};
      pop.contested = blue && red;
      pop.owner = pop.contested ? hud::Faction::neutral
                  : blue        ? hud::Faction::friendly
                  : red         ? hud::Faction::enemy
                                : hud::Faction::neutral;
      if (blue && !red)
        pop.holder = hud::UnitId{static_cast<std::uint32_t>(game::Family::creature),
                                 unsigned(site.player), state.generations.at(unsigned(site.player))};
      else if (red && !blue)
        pop.holder = hud::UnitId{static_cast<std::uint32_t>(game::Family::creature),
                                 unsigned(site.enemy), state.generations.at(unsigned(site.enemy))};
      pop.rate = site.rate;
      pop.period = site.period;
      pop.nextPulse = site.nextPulse;
      pop.label = QStringLiteral("Place of Power");
      snap.placesOfPower.push_back(std::move(pop));
      if (blue && !red) {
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
    hud::HudObjective defeatEnemy;
    defeatEnemy.id = QStringLiteral("defeat_enemy_wizard");
    defeatEnemy.text = QStringLiteral("Defeat the enemy wizard");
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

  return snap;
}

void paintEncounterOverlays(QPainter &painter, const EncounterScene &scene,
                            const std::vector<SceneIdentity> &selection,
                            encounter::BattleMode mode,
                            const QRectF &targetRect) {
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

  auto paintSite = [&](const BattlePower &site) {
    const bool blue = site.player >= 0, red = site.enemy >= 0;
    const QColor tint(blue == red ? "#ffda82" : blue ? "#78dafa" : "#ff8e75");
    // Use the same submitted terrain anchor as ground picking. Fine creature
    // coordinates include a half-cell offset which belongs to the sprite only.
    const auto d = committed.world.dimensions;
    if (site.stand.x < 0 || site.stand.x >= d.x || site.stand.y < 0 || site.stand.y >= d.y ||
        site.stand.z < 0 || site.stand.z >= d.z)
      return;
    const auto cell = std::size_t((site.stand.z * d.y + site.stand.y) * d.x + site.stand.x);
    for (const auto &row : scene.frame().queue) {
      if (!row.ordinaryTerrainBody || row.cell != cell || !row.draw.visible)
        continue;
      const int x = row.draw.anchorX, y = row.draw.anchorY;
      const QPolygon diamond{{x, y - 15}, {x + 30, y}, {x, y + 15}, {x - 30, y}};
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#101724"), 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPolygon(diamond);
      painter.setPen(QPen(tint, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPolygon(diamond);
      if (!blue && !red) {
        painter.setBrush(tint);
        painter.drawPolygon(QPolygon{{x, y - 6}, {x + 7, y}, {x, y + 6}, {x - 7, y}});
      }
      painter.restore();
    }
  };
  if (!status->realmPowerSites.empty()) {
    for (const auto &site : status->realmPowerSites)
      paintSite(site);
  } else if (status->power) {
    paintSite(*status->power);
  }

  for (const auto &entry : scene.frame().queue) {
    const auto &id = entry.actor;
    if (!id || id->family != game::Family::creature || !entry.draw.visible ||
        !scene.selectable(*id))
      continue;
    const auto &a = actors.at(id->slot).ai;
    const auto &resource = scene.scene().resources().resident(entry.draw.resource);
    const auto &frame = std::get<assets::Sprite>(resource.image).frames.at(entry.draw.frame);
    const auto left = entry.draw.anchorX - frame.originX;
    const auto top = entry.draw.anchorY - frame.originY;
    const QRect bar(left + int(frame.width) / 2 - 19, top - 10, 38, 5);
    painter.fillRect(bar.adjusted(-1, -1, 1, 1), Qt::black);
    painter.fillRect(bar.left(), bar.top(),
                     a.maximumHealth > 0 ? int(38 * a.health / a.maximumHealth) : 0,
                     bar.height(), a.owner ? QColor("#ff675a") : QColor("#4fcaff"));
    if (encounter::isVeterancyBattle(mode) || !status->realmLabel.empty()) {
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
    if (a.bloodLust) {
      painter.save();
      painter.setPen(QPen(Qt::black, 1));
      painter.setBrush(QColor("#ff3b30"));
      const int x = bar.right() + 8, y = bar.center().y();
      painter.drawPolygon(QPolygon{{x, y - 4}, {x + 4, y}, {x, y + 4}, {x - 4, y}});
      painter.restore();
    }
    if (std::find(selection.begin(), selection.end(), *id) != selection.end()) {
      painter.setPen(QPen(QColor("#ffe086"), 2));
      painter.drawRect(bar.adjusted(-2, -2, 2, 2));
    }
  }
  painter.restore();
}

} // namespace mnm::scene
