#include "encounter_hud_adapter_internal.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../native-encounter/spell_catalog.hpp"
#include <QStringList>
#include <algorithm>
#include <cctype>

namespace mnm::scene {
namespace {

struct FriendlyControlCounts {
  unsigned living = 0;
  unsigned capacity = 0;
};

struct ArtifactPresentation {
  bool usable = false;
  QString description;
};

QString describeOrder(const EncounterOrderTarget &order) {
  if (std::holds_alternative<SceneIdentity>(order))
    return QStringLiteral("Attack");
  const auto p = std::get<game::Point>(order);
  return QStringLiteral("Move (%1, %2)").arg(p.x).arg(p.y);
}

QString cleanRegionTitle(const std::string &raw) {
  QString out = QString::fromStdString(raw).trimmed();
  while (out.endsWith(QLatin1Char('.')))
    out.chop(1);
  return out.trimmed();
}

QString formatMissionTitle(const std::optional<BattleStatus> &status,
                           const std::optional<EncounterMissionStatus> &mission,
                           encounter::BattleMode mode) {
  if (mission) {
    return QStringLiteral("%1 • Campaign Mission")
        .arg(cleanRegionTitle(mission->regionName));
  }
  if (status && !status->realmLabel.empty()) {
    return QStringLiteral("%1 • Realm battle").arg(QString::fromStdString(status->realmLabel));
  }
  switch (mode) {
  case encounter::BattleMode::roster:
    return QStringLiteral("Celtic Plains • Multi-species roster");
  case encounter::BattleMode::veterancy:
    return QStringLiteral("Celtic Plains • Creature veterancy");
  case encounter::BattleMode::power:
    return QStringLiteral("Celtic Plains • Place of Power");
  case encounter::BattleMode::standard:
  default:
    return QStringLiteral("Celtic Plains • Wizard battle");
  }
}

void populateMissionBannerAndAlerts(const EncounterScene &scene,
                                    const EncounterHudViewState &view,
                                    const command_session::Continuation &state,
                                    const std::optional<BattleStatus> &status,
                                    const std::optional<EncounterMissionStatus> &mission,
                                    hud::HudSnapshot &snap) {
  snap.missionTitle = formatMissionTitle(status, mission, view.mode);

  if (mission) {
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
    if (!snap.wizard.tutorialHighlightSpellId && mission->highlightedTutorialSpell &&
        *mission->highlightedTutorialSpell >= 0) {
      snap.wizard.tutorialHighlightSpellId =
          static_cast<unsigned>(*mission->highlightedTutorialSpell);
    }
    if (mission->pausedForDialogue) {
      snap.paused = true;
      snap.activeAlert = hud::HudAlert{
          mission->pendingDialogue ? mission->pendingDialogue->eventId : 1u,
          QStringLiteral(
              "Mission dialogue active • Enter/Space to continue • Skip/F12 to skip sequence"),
          hud::AlertSeverity::info};
    } else if (mission->latestReward) {
      const auto &rew = *mission->latestReward;
      const auto sev = rew.kind == encounter::MissionRewardKind::portalExited
                           ? hud::AlertSeverity::victory
                           : hud::AlertSeverity::info;
      snap.activeAlert = hud::HudAlert{
          std::uint64_t(mission->rewardHistory.size()), QString::fromStdString(rew.label), sev};
    }
  }

  // Exact Chaos.exe 0x0052b81f..0x0052b869 -> 0x4d9890:
  // Surface newly sighted enemies into HudSnapshot::activeAlert when no
  // higher-priority mission dialogue or reward banner is active.
  if (!snap.activeAlert && state.native.ownerVisibility) {
    const auto &sighted = state.native.ownerVisibility->sightedEnemySlots;
    for (auto it = sighted.rbegin(); it != sighted.rend(); ++it) {
      const int slot = *it;
      if (slot < 0 || std::size_t(slot) >= state.world.creatures.size())
        continue;
      const auto &cr = state.world.creatures[std::size_t(slot)].ai;
      if (!cr.active || cr.health == 0u || detail::ownerIsAlliedToLocal(cr.owner, status))
        continue;
      snap.activeAlert = hud::HudAlert{
          std::uint64_t(state.native.tick) * 256u + std::uint64_t(slot),
          QStringLiteral("Enemy sighted: %1").arg(detail::speciesName(cr.type)),
          hud::AlertSeverity::warning};
      break;
    }
  }
}

void appendUnitStatuses(const command_session::Continuation &state, unsigned slot,
                        hud::HudUnitSnapshot &unit) {
  if (slot >= state.maintenance.size())
    return;
  const auto &actor = state.world.creatures[slot];
  const auto &ai = actor.ai;
  const auto &maint = state.maintenance[slot];
  const auto &exec = state.execution.at(slot);

  if (ai.bloodLust && maint.timer94) {
    unit.statuses.push_back({QStringLiteral("blood_lust"), QStringLiteral("Blood Lust"),
                             maint.timer94, true, QColor(QStringLiteral("#ff5b52"))});
  }
  if (exec.mitigation90 > 0) {
    unit.statuses.push_back({QStringLiteral("iron_skin"), QStringLiteral("Iron Skin"),
                             exec.mitigation90, true, QColor(QStringLiteral("#8eb8d9"))});
  }
  if (maint.status780 > 0) {
    unit.statuses.push_back({QStringLiteral("haste"), QStringLiteral("Haste"), maint.status780,
                             true, QColor(QStringLiteral("#ffd166"))});
  }
  if (maint.status821 > 0 &&
      (actor.animationKind == 1u || (ai.type != 0 && exec.valueScale8ed > 0))) {
    unit.statuses.push_back({QStringLiteral("excalibur"), QStringLiteral("Excalibur"),
                             maint.status821, true, QColor(QStringLiteral("#ffe086"))});
  }
  if (maint.status8c5 > 0) {
    unit.statuses.push_back({QStringLiteral("scythian_bow"), QStringLiteral("Scythian Bow"),
                             maint.status8c5, true, QColor(QStringLiteral("#5ee0a0"))});
  }
  if (maint.flight809 > 0 || actor.flag104) {
    unit.statuses.push_back({QStringLiteral("ornithopter"), QStringLiteral("Ornithopter"),
                             maint.flight809, true, QColor(QStringLiteral("#78dafa"))});
  }
  if (actor.specialVision > 0) {
    unit.statuses.push_back({QStringLiteral("invisibility"), QStringLiteral("Invisibility"),
                             actor.specialVision, true, QColor(QStringLiteral("#b5e8ff"))});
  }
  if (maint.status8cd != 0 && ai.type != 27u) {
    unit.statuses.push_back({QStringLiteral("gorgon_stare"), QStringLiteral("Petrified"),
                             maint.status8cd > 0 ? std::uint32_t(maint.status8cd) : 0u, false,
                             QColor(QStringLiteral("#b0a89f"))});
  }
  if (maint.status744 > 0) {
    unit.statuses.push_back({QStringLiteral("burning"), QStringLiteral("Burning"), maint.status744,
                             false, QColor(QStringLiteral("#ff7b3b"))});
  }
  if (maint.status819 > 0) {
    unit.statuses.push_back({QStringLiteral("levitate"), QStringLiteral("Levitate"),
                             maint.status819, false, QColor(QStringLiteral("#c894ff"))});
  }
  if (maint.status8d5 > 0) {
    unit.statuses.push_back({QStringLiteral("poison"), QStringLiteral("Poison"), maint.status8d5,
                             false, QColor(QStringLiteral("#7ae556"))});
  }
  if (maint.status114 > 0) {
    unit.statuses.push_back({QStringLiteral("bound"), QStringLiteral("Bound"), maint.status114,
                             false, QColor(QStringLiteral("#e09b52"))});
  }
  if (ai.flying > 0) {
    unit.statuses.push_back({QStringLiteral("flying"), QStringLiteral("Flying"), 0, true,
                             QColor(QStringLiteral("#90d4ff"))});
  }
  if (maint.lifespan > 0) {
    unit.statuses.push_back({QStringLiteral("illusion"), QStringLiteral("Illusion"),
                             std::uint32_t(maint.lifespan), true,
                             QColor(QStringLiteral("#d6b8ff"))});
  }
}

QString formatOwnerPrefix(int owner, bool allied, const std::optional<BattleStatus> &status) {
  const int localOwner = status ? status->localOwner : 0;
  QString ownerPrefix = owner == localOwner ? QStringLiteral("Your")
                        : allied            ? QStringLiteral("Allied")
                                            : QStringLiteral("Enemy");
  if (status && status->wizards.size() > 2u && owner != localOwner && owner >= 0 &&
      std::size_t(owner) < status->wizards.size()) {
    const auto &ws = status->wizards[std::size_t(owner)];
    if (!ws.name.empty()) {
      ownerPrefix = allied ? QStringLiteral("Ally %1").arg(QString::fromStdString(ws.name))
                           : QString::fromStdString(ws.name);
    } else {
      ownerPrefix = allied ? QStringLiteral("Ally") : QStringLiteral("Rival");
    }
  }
  return ownerPrefix;
}

FriendlyControlCounts populateUnitsAndSelection(const EncounterScene &scene,
                                                const EncounterHudViewState &view,
                                                const command_session::Continuation &state,
                                                const std::optional<BattleStatus> &status,
                                                hud::HudSnapshot &snap) {
  for (const auto &sel : view.selection) {
    if (scene.selectable(sel))
      snap.selection.push_back(toHudUnitId(sel));
  }

  const int localOwner = status ? status->localOwner : 0;
  const auto &art = scene.artAtlas();
  FriendlyControlCounts counts;
  for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
    const auto &ai = state.world.creatures[slot].ai;
    const SceneIdentity sid{game::Family::creature, slot, state.generations.at(slot)};
    if (ai.owner == localOwner && encounter::isCombatCreature(ai.type))
      ++counts.capacity;
    if (!scene.selectable(sid))
      continue;
    if (ai.owner == localOwner && encounter::isCombatCreature(ai.type))
      ++counts.living;
    // Respect fog-of-war, LOS, and stealth for non-local units on the HUD & minimap.
    const bool allied = detail::ownerIsAlliedToLocal(ai.owner, status);
    if (!scene.actorVisibleToLocal(state, slot))
      continue;

    hud::HudUnitSnapshot u;
    u.id = toHudUnitId(sid);
    u.type = ai.type;
    u.name = detail::speciesName(ai.type);
    if (ai.type == 0 && ai.owner >= 0 &&
        std::size_t(ai.owner) < view.wizardPortraitIndices.size() &&
        view.wizardPortraitIndices[std::size_t(ai.owner)] >= 0) {
      u.portrait = art.quickBattleWizardPortrait(view.wizardPortraitIndices[std::size_t(ai.owner)]);
    } else {
      u.portrait = art.unitPortrait(ai.type);
    }
    u.faction = allied ? hud::Faction::friendly : hud::Faction::enemy;
    if (ai.type == 0) {
      QString wizName;
      if (status) {
        for (const auto &ws : status->wizards) {
          if (ws.slot == slot && !ws.name.empty()) {
            wizName = QString::fromStdString(ws.name);
            break;
          }
        }
      }
      if (!wizName.isEmpty() && wizName.compare(u.name, Qt::CaseInsensitive) != 0) {
        u.title = ai.owner == localOwner
                      ? QStringLiteral("Your Wizard • %1").arg(wizName)
                      : allied ? QStringLiteral("Allied Wizard • %1").arg(wizName)
                               : QStringLiteral("Enemy Wizard • %1").arg(wizName);
      } else {
        u.title = QStringLiteral("%1 %2").arg(formatOwnerPrefix(ai.owner, allied, status), u.name);
      }
    } else {
      u.title = QStringLiteral("%1 %2").arg(formatOwnerPrefix(ai.owner, allied, status), u.name);
    }
    u.isWizard = ai.type == 0;
    u.selectable = true;
    u.alive = true;
    u.selected =
        std::find(view.selection.begin(), view.selection.end(), sid) != view.selection.end();
    u.health = unsigned(ai.health);
    u.maxHealth = std::max(1u, unsigned(ai.maximumHealth));
    u.cell = {ai.position.x, ai.position.y, ai.position.z};
    u.stance = view.stance;

    appendUnitStatuses(state, slot, u);

    if (const auto progress = encounter::veterancy(state, {slot, sid.generation})) {
      static constexpr const char *kRanks[] = {"Recruit", "Blooded", "Veteran", "Elite"};
      const unsigned r = std::min(progress->rank, 3u);
      u.veterancy =
          hud::HudVeterancy{r, progress->xp, progress->next, QString::fromLatin1(kRanks[r])};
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
  return counts;
}

void populateWizardVitalsAndRivals(const EncounterScene &scene,
                                   const EncounterHudViewState &view,
                                   const command_session::Continuation &state,
                                   const BattleStatus &status,
                                   const std::optional<EncounterMissionStatus> &mission,
                                   const FriendlyControlCounts &counts,
                                   hud::HudSnapshot &snap) {
  const std::size_t localIdx =
      (status.localOwner >= 0 && std::size_t(status.localOwner) < status.wizards.size())
          ? std::size_t(status.localOwner)
          : 0u;
  snap.wizard.id = toHudUnitId(status.wizard);
  snap.wizard.name =
      (!status.wizards.empty() && !status.wizards[localIdx].name.empty())
          ? QString::fromStdString(status.wizards[localIdx].name)
          : QStringLiteral("Wizard");
  if (localIdx < view.wizardPortraitIndices.size() && view.wizardPortraitIndices[localIdx] >= 0)
    snap.wizard.portrait =
        scene.artAtlas().quickBattleWizardPortrait(view.wizardPortraitIndices[localIdx]);
  else
    snap.wizard.portrait = scene.artAtlas().unitPortrait(0);
  snap.wizard.health = status.health;
  snap.wizard.maxHealth =
      std::max(1u, unsigned(state.world.creatures.at(status.wizard.slot).ai.maximumHealth));
  if (!mission && status.quickBattleLives > 1u && !status.wizards.empty()) {
    snap.wizard.remainingLives = status.wizards[localIdx].remainingLives;
    snap.wizard.maxLives = status.quickBattleLives;
  }
  snap.wizard.mana = status.mana;
  snap.wizard.maxMana = std::max(1u, status.maximumMana);
  const auto &enemyAi = state.world.creatures.at(status.enemyWizardSlot).ai;
  const bool hasLiveOrSpawnedEnemy =
      !(mission && !enemyAi.active && enemyAi.health == 0 && status.enemyHealth == 0u);
  snap.wizard.enemyWizardHealth = hasLiveOrSpawnedEnemy ? status.enemyHealth : 0u;
  snap.wizard.enemyWizardMaxHealth =
      hasLiveOrSpawnedEnemy ? std::max(1u, unsigned(enemyAi.maximumHealth)) : 0u;

  if (status.wizards.size() > 1u) {
    const unsigned localTeam = status.wizards[localIdx].team;
    snap.wizard.rivals.reserve(status.wizards.size() - 1u);
    for (std::size_t i = 0; i < status.wizards.size(); ++i) {
      if (i == localIdx)
        continue;
      const auto &w = status.wizards[i];
      if (w.slot >= state.world.creatures.size())
        continue;
      const auto &ai = state.world.creatures[w.slot].ai;
      // Skip dormant unspawned campaign wizards before their DEPLOYMENT event fires.
      if (mission && !ai.active && ai.health == 0)
        continue;
      hud::HudRivalWizard rival;
      rival.owner = std::uint32_t(ai.owner);
      rival.name =
          w.name.empty() ? QStringLiteral("Wizard %1").arg(i) : QString::fromStdString(w.name);
      rival.faction = (w.team == localTeam) ? hud::Faction::friendly : hud::Faction::enemy;
      rival.alive = w.alive && ai.active && w.health > 0u;
      rival.health = rival.alive ? w.health : 0u;
      rival.maxHealth = std::max(1u, w.maxHealth);
      if (!mission && status.quickBattleLives > 1u)
        rival.remainingLives = w.remainingLives;
      snap.wizard.rivals.push_back(std::move(rival));
    }
  }

  snap.wizard.controlledCreatures = counts.living;
  snap.wizard.controlLimit =
      status.controlLimit > 0 ? status.controlLimit : std::max(counts.living, counts.capacity);
  snap.wizard.spellbookEnabled = status.spellbookEnabled;
  snap.wizard.alignmentBalance = status.alignmentBalance;
  snap.wizard.castInterruptions = status.interruptions;
  if (status.pendingCast) {
    snap.wizard.pendingCast = hud::HudPendingCast{status.pendingCast->spellId,
                                                  QString::fromStdString(status.pendingCast->name),
                                                  status.pendingCast->remainingTicks,
                                                  status.pendingCast->totalTicks};
  }
}

void populateWizardTalismans(const BattleStatus &status, hud::HudSnapshot &snap) {
  if (status.spellbookEnabled) {
    static constexpr const char *kIds[3] = {"law", "neutral", "chaos"};
    static constexpr const char *kTitles[3] = {
        "Talisman of Law", "Talisman of Neutrality", "Talisman of Chaos"};
    static constexpr hud::SpellAlignment kAligns[3] = {
        hud::SpellAlignment::law, hud::SpellAlignment::neutral, hud::SpellAlignment::chaos};
    for (unsigned a = 0; a < 3; ++a) {
      QStringList slottedNames;
      for (unsigned s = 0; s < 21; ++s) {
        const int ing = status.talismanAssignments[a * 21u + s];
        if (ing >= 0 && ing < 21)
          slottedNames.push_back(QString::fromLatin1(ingredientName(unsigned(ing))));
      }
      std::vector<unsigned> alignSpells;
      for (const auto &sp : status.learnedSpells) {
        if (sp.alignment == a)
          alignSpells.push_back(sp.spellId);
      }
      QString label;
      if (slottedNames.isEmpty()) {
        label = QStringLiteral("×%1").arg(status.talismanCounts[a]);
      } else if (slottedNames.size() == 1) {
        label = QStringLiteral("%1 (×%2)").arg(slottedNames.front()).arg(status.talismanCounts[a]);
      } else {
        label = QStringLiteral("%1 +%2 (×%3)")
                    .arg(slottedNames.front())
                    .arg(slottedNames.size() - 1)
                    .arg(status.talismanCounts[a]);
      }
      snap.wizard.talismans.push_back({QString::fromLatin1(kIds[a]), QString::fromLatin1(kTitles[a]),
                                       label, kAligns[a], std::move(alignSpells)});
    }
    return;
  }

  std::vector<unsigned> summonIds;
  if (!status.summonSpells.empty()) {
    for (const auto &sp : status.summonSpells)
      summonIds.push_back(sp.spellId);
  } else if (status.roster) {
    summonIds = {17, 19};
  } else {
    summonIds = {17};
  }
  snap.wizard.talismans.push_back({QStringLiteral("neutral_summon"),
                                   QStringLiteral("Talisman of Neutrality"),
                                   !status.summonSpells.empty()
                                       ? QStringLiteral("Realm Bestiary")
                                       : status.roster ? QStringLiteral("Summon & Beasts")
                                                       : QStringLiteral("Reptile Tooth"),
                                   hud::SpellAlignment::neutral, std::move(summonIds)});
  snap.wizard.talismans.push_back({QStringLiteral("law_cure"), QStringLiteral("Talisman of Law"),
                                   QStringLiteral("Ginseng Root"), hud::SpellAlignment::law,
                                   {41}});
  snap.wizard.talismans.push_back(
      {QStringLiteral("chaos_arcane"), QStringLiteral("Talisman of Chaos"),
       status.roster ? QStringLiteral("Brimstone & Fury") : QStringLiteral("Brimstone"),
       hud::SpellAlignment::chaos,
       status.roster ? std::vector<unsigned>{42, 73} : std::vector<unsigned>{73}});
}

void populateWizardSpells(const EncounterArtAtlas &art, const BattleStatus &status,
                          hud::HudSnapshot &snap) {
  auto addSpell = [&](unsigned id, const QString &name, const QString &hotkey,
                      hud::SpellAlignment align, const char *talisman, unsigned cost, bool visible,
                      bool requiresTarget, bool targetsGround, const QString &prompt,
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
    slot.ready = !status.pendingCast.has_value();
    slot.hasEnoughMana = status.mana >= cost;
    slot.requiresTarget = requiresTarget;
    slot.targetsGround = targetsGround;
    slot.targetPrompt = prompt;
    slot.description = desc;
    slot.icon = art.spellIcon(id);
    snap.wizard.spells.push_back(std::move(slot));
  };

  if (status.spellbookEnabled && !status.learnedSpells.empty()) {
    unsigned keyIndex = 1;
    for (const auto &sp : status.learnedSpells) {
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
      addSpell(sp.spellId, sname, hk, align, talName, sp.cost, true, needsTarget, sp.targetsGround,
               prompt, desc);
    }
    return;
  }

  if (!status.summonSpells.empty()) {
    unsigned keyIndex = 1;
    for (const auto &sp : status.summonSpells) {
      const auto cname = QString::fromStdString(sp.name);
      const auto hk = keyIndex <= 9 ? QString::number(keyIndex++) : QString();
      addSpell(sp.spellId, QStringLiteral("Summon %1").arg(cname), hk, hud::SpellAlignment::neutral,
               "Talisman of Neutrality", sp.cost, true, false, false, QString(),
               QStringLiteral("Summon an allied %1 beside your wizard.").arg(cname));
    }
    addSpell(42, QStringLiteral("Blood Lust"), QStringLiteral("B"), hud::SpellAlignment::chaos,
             "Talisman of Chaos", status.bloodLustCost, true, true, false,
             QStringLiteral("Blood Lust • Click a friendly creature"),
             QStringLiteral("Enrage a friendly creature to deal extra melee damage."));
    addSpell(41, QStringLiteral("Cure"), QStringLiteral("C"), hud::SpellAlignment::law,
             "Talisman of Law", status.cureCost, true, true, false,
             QStringLiteral("Cure • Click an injured ally"),
             QStringLiteral("Restore health to an allied unit."));
    addSpell(73, QStringLiteral("Magic Sphere"), QStringLiteral("M"), hud::SpellAlignment::chaos,
             "Talisman of Chaos", status.sphereCost, true, true, false,
             QStringLiteral("Magic Sphere • Click an enemy"),
             QStringLiteral("Launch an arcane missile at an enemy target."));
    return;
  }

  addSpell(17, QStringLiteral("Summon Crocodile"), QStringLiteral("1"),
           hud::SpellAlignment::neutral, "Talisman of Neutrality", status.summonCost, true, false,
           false, QString(), QStringLiteral("Summon an allied Crocodile beside your wizard."));
  addSpell(19, QStringLiteral("Summon Faun"), QStringLiteral("2"), hud::SpellAlignment::neutral,
           "Talisman of Neutrality", status.faunCost, status.roster, false, false, QString(),
           QStringLiteral("Summon an allied Faun beside your wizard."));
  addSpell(42, QStringLiteral("Blood Lust"), QStringLiteral("3"), hud::SpellAlignment::chaos,
           "Talisman of Chaos", status.bloodLustCost, status.roster, true, false,
           QStringLiteral("Blood Lust • Click a friendly creature"),
           QStringLiteral("Enrage a friendly creature to deal extra melee damage."));
  addSpell(41, QStringLiteral("Cure"), QStringLiteral("4"), hud::SpellAlignment::law,
           "Talisman of Law", status.cureCost, true, true, false,
           QStringLiteral("Cure • Click an injured ally"),
           QStringLiteral("Restore health to an allied unit."));
  addSpell(73, QStringLiteral("Magic Sphere"), QStringLiteral("5"), hud::SpellAlignment::chaos,
           "Talisman of Chaos", status.sphereCost, true, true, false,
           QStringLiteral("Magic Sphere • Click an enemy"),
           QStringLiteral("Launch an arcane missile at an enemy target."));
}

ArtifactPresentation describeArtifactDispatch(game::Pe32ObjectDispatchKind dk, unsigned foodHp) {
  using DK = game::Pe32ObjectDispatchKind;
  if (dk == DK::food) {
    return {true, QStringLiteral("Click to eat (+%1 HP over 4 bites).").arg(foodHp)};
  }
  struct StaticEntry {
    DK kind;
    bool usable;
    const char *desc;
  };
  static constexpr StaticEntry kTable[] = {
      {DK::gauntletOfMight, true, "Click to activate (4x melee damage, 1/4 damage taken)."},
      {DK::cloakOfInvisibility, true, "Click to turn your wizard invisible."},
      {DK::shiftingSands, true, "Click to teleport to a random nearby tile."},
      {DK::thorsHammer, true, "Click to strike the nearest enemy in range."},
      {DK::campaniformBell, true, "Click to stun nearby creatures."},
      {DK::dragonsTeeth, true, "Click to summon an allied Skeleton."},
      {DK::drumOfConvocation, true, "Click to recall all friendly creatures to your wizard."},
      {DK::glassesOfVision, true, "Click to expand sight range."},
      {DK::hexPendant, true, "Click to grant temporary spell immunity."},
      {DK::holyWater, true, "Click to damage nearby enemy undead."},
      {DK::manaSprite, true, "Click to restore wizard mana."},
      {DK::amuletOfProtection, true, "Click to grant temporary damage invulnerability."},
      {DK::talismanOfSpite, true, "Click to fire Fireballs at nearby enemies."},
      {DK::salamanderSkin, true, "Click to grant temporary fire immunity."},
      {DK::sevenLeagueBoots, true, "Click to grant temporary haste."},
      {DK::syrinxPipes, true, "Click to charm nearby hostile creatures."},
      {DK::summoningStatue, true, "Click to summon the statue's creature."},
      {DK::tangleSeed, true, "Click to drop a Tangle Vine trap behind your wizard."},
      {DK::creatureEffigy, true, "Click to damage all matching creatures on the map."},
      {DK::scroll, true, "Click to read this scroll."},
      {DK::errorBuzzer, true, "Carried relic/curio."},
      {DK::keyUnlock, false, "Carried key — unlocks locked chests automatically."},
      {DK::campaignRelic, false, "Campaign relic — carried by your wizard."},
  };
  for (const auto &entry : kTable) {
    if (entry.kind == dk)
      return {entry.usable, QString::fromUtf8(entry.desc)};
  }
  return {false, QStringLiteral("Carried item.")};
}

void populateCarriedArtifacts(const EncounterArtAtlas &art,
                              const command_session::Continuation &state,
                              const BattleStatus &status, hud::HudSnapshot &snap) {
  if (status.wizard.slot >= state.world.creatures.size())
    return;
  static const game::ArtifactCatalog kArtifactCatalog = game::canonicalInstalledArtifactCatalog();
  const auto &wizActor = state.world.creatures[status.wizard.slot];
  for (unsigned invIdx = 0u; invIdx < wizActor.inventory.size(); ++invIdx) {
    const auto &inv = wizActor.inventory[invIdx];
    if (!inv.available || inv.count == 0u)
      continue;
    const game::ArtifactRuleSpec *spec = inv.kind <= 122u ? kArtifactCatalog.find(inv.kind)
                                                          : nullptr;
    hud::HudSpellSlot itemSlot;
    itemSlot.spellId = hud::kHudInventorySlotBase + invIdx;
    itemSlot.isItem = true;
    itemSlot.inventoryIndex = invIdx;
    itemSlot.objectId = inv.kind;
    itemSlot.chargeCount = inv.count;
    itemSlot.manaCost = 0u;
    itemSlot.alignment = hud::SpellAlignment::neutral;
    itemSlot.talismanName = QStringLiteral("Artifact");
    itemSlot.name = (spec && !spec->name.empty()) ? QString::fromStdString(spec->name)
                                                  : QStringLiteral("Artifact #%1").arg(inv.kind);
    itemSlot.icon = art.artifactIcon(inv.kind);
    itemSlot.visible = true;
    itemSlot.unlocked = true;
    itemSlot.hasEnoughMana = true;
    itemSlot.requiresTarget = false;
    itemSlot.targetsGround = false;

    const auto dk = spec ? spec->dispatchKind : game::Pe32ObjectDispatchKind::noOp;
    const unsigned foodHp =
        inv.magnitude > 0u
            ? inv.magnitude
            : (spec && spec->healthRestore > 0 ? unsigned(spec->healthRestore) : 60u);
    const auto pres = describeArtifactDispatch(dk, foodHp);
    itemSlot.ready = pres.usable;
    itemSlot.description = pres.description;
    itemSlot.targetPrompt =
        pres.usable ? QStringLiteral("Use %1").arg(itemSlot.name) : itemSlot.name;
    snap.wizard.spells.push_back(std::move(itemSlot));
  }
}

unsigned resolveArmedManaCost(const std::optional<unsigned> &aimingSpellId,
                              const hud::HudSnapshot &snap,
                              const command_session::Continuation &state) {
  if (!aimingSpellId)
    return 0u;
  for (const auto &sp : snap.wizard.spells) {
    if (sp.spellId == *aimingSpellId)
      return sp.isItem ? 0u : sp.manaCost;
  }
  if (state.native.wizards && *aimingSpellId < state.native.wizards->admission.spells.size()) {
    return state.native.wizards->admission.spells[*aimingSpellId].cost;
  }
  return 0u;
}

void populatePlacesOfPower(const EncounterScene &scene,
                           const command_session::Continuation &state,
                           const std::optional<BattleStatus> &status, hud::HudSnapshot &snap) {
  const auto &fowVis = scene.minimapVisibility();
  const auto mapDims = state.world.dimensions;
  const bool hasFowVis = scene.inWorldFogOfWar() && mapDims.x > 0 && mapDims.y > 0 &&
                         fowVis.size() == std::size_t(mapDims.x) * std::size_t(mapDims.y);
  auto isPowerCellVisible = [&](const game::Point &pt) -> bool {
    if (!hasFowVis)
      return true;
    if (pt.x < 0 || pt.x >= mapDims.x || pt.y < 0 || pt.y >= mapDims.y)
      return false;
    return fowVis[std::size_t(pt.y) * std::size_t(mapDims.x) + std::size_t(pt.x)] >= 2u;
  };

  auto appendPowerSite = [&](const BattlePower &site) {
    const bool cellVisible = isPowerCellVisible(site.stand);
    const bool blue = site.player >= 0;
    const bool redVisible =
        site.enemy >= 0 && cellVisible && scene.actorVisibleToLocal(state, unsigned(site.enemy));
    const bool contestedRaw = site.contested || (blue && site.enemy >= 0);
    const bool contested = contestedRaw && (blue || redVisible);
    const int localOwner = status ? status->localOwner : 0;
    const bool ownerKnown = site.controllingOwner >= 0;
    const bool localOwned =
        !contestedRaw && (site.controllingOwner == localOwner || (!ownerKnown && blue));
    const bool friendlyOwned =
        !contested &&
        (localOwned ||
         (cellVisible &&
          (ownerKnown ? detail::ownerIsAlliedToLocal(site.controllingOwner, status) : blue)));
    const bool enemyOwned =
        !contested && cellVisible &&
        (ownerKnown ? !detail::ownerIsAlliedToLocal(site.controllingOwner, status) : redVisible) &&
        (site.enemy < 0 || scene.actorVisibleToLocal(state, unsigned(site.enemy)));
    hud::HudPlaceOfPower pop;
    pop.cell = {site.stand.x, site.stand.y, site.stand.z};
    pop.contested = contested;
    pop.owner = contested       ? hud::Faction::neutral
                : friendlyOwned ? hud::Faction::friendly
                : enemyOwned    ? hud::Faction::enemy
                                : hud::Faction::neutral;
    if (blue && !contested) {
      pop.holder = hud::UnitId{static_cast<std::uint32_t>(game::Family::creature),
                               unsigned(site.player), state.generations.at(unsigned(site.player))};
    } else if (redVisible && !contested) {
      pop.holder = hud::UnitId{static_cast<std::uint32_t>(game::Family::creature),
                               unsigned(site.enemy), state.generations.at(unsigned(site.enemy))};
    }
    pop.rate = site.rate;
    pop.period = site.period;
    pop.nextPulse = site.nextPulse;
    pop.label = QStringLiteral("Place of Power");
    snap.placesOfPower.push_back(std::move(pop));
    if (localOwned) {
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
}

void populateMissionObjectivesAndOutcome(const EncounterMissionStatus &mission,
                                         hud::HudSnapshot &snap) {
  const QString heroName = mission.playerName.empty() ? QStringLiteral("Cornelius")
                                                      : QString::fromStdString(mission.playerName);
  hud::HudObjective survive;
  survive.id = QStringLiteral("mission_survive");
  survive.text = QStringLiteral("Protect %1").arg(heroName);
  survive.primary = true;
  survive.completed = mission.outcome == encounter::MissionOutcome::victory;
  survive.failed = mission.outcome == encounter::MissionOutcome::defeat;
  snap.objectives.push_back(std::move(survive));

  const encounter::MissionPortal *openPortal = nullptr;
  for (const auto &p : mission.portals) {
    if (p.open) {
      openPortal = &p;
      break;
    }
  }

  hud::HudObjective goal;
  goal.id = QStringLiteral("mission_goal");
  goal.primary = true;
  goal.completed = mission.outcome == encounter::MissionOutcome::victory;
  goal.failed = mission.outcome == encounter::MissionOutcome::defeat;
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
  } else if (mission.rivalActivated && !mission.rivalName.empty()) {
    goal.text = QStringLiteral("Defeat %1 or open the exit portal")
                    .arg(QString::fromStdString(mission.rivalName));
  } else {
    goal.text = QStringLiteral("Explore %1 and complete mission events")
                    .arg(cleanRegionTitle(mission.regionName));
  }
  snap.objectives.push_back(std::move(goal));

  hud::HudObjective xpObj;
  xpObj.id = QStringLiteral("mission_xp");
  xpObj.text = QStringLiteral("Scripted Mission XP: %1").arg(qint64(mission.totalExperience));
  xpObj.primary = false;
  xpObj.completed = mission.totalExperience > 0;
  snap.objectives.push_back(std::move(xpObj));

  if (!mission.awardedIngredients.empty()) {
    QStringList ingNames;
    for (std::uint32_t ingId : mission.awardedIngredients)
      ingNames.push_back(QString::fromLatin1(ingredientName(ingId)));
    hud::HudObjective ingObj;
    ingObj.id = QStringLiteral("mission_ingredients");
    ingObj.text =
        QStringLiteral("Acquired Ingredients: %1").arg(ingNames.join(QStringLiteral(", ")));
    ingObj.primary = false;
    ingObj.completed = true;
    snap.objectives.push_back(std::move(ingObj));
  }

  if (mission.outcome == encounter::MissionOutcome::victory) {
    snap.outcome = hud::BattleOutcome::victory;
    snap.outcomeTitle =
        QStringLiteral("Mission Complete — %1").arg(cleanRegionTitle(mission.regionName));
    if (mission.exitedViaPortal) {
      snap.outcomeDetail =
          mission.awardedIngredients.empty()
              ? QStringLiteral("%1 exited through the portal (+%2 scripted XP).")
                    .arg(heroName)
                    .arg(qint64(mission.totalExperience))
              : QStringLiteral("%1 exited through the portal (+%2 scripted XP, %3 ingredient(s)).")
                    .arg(heroName)
                    .arg(qint64(mission.totalExperience))
                    .arg(mission.awardedIngredients.size());
    } else {
      snap.outcomeDetail = QStringLiteral("%1 completed the mission (+%2 scripted XP).")
                               .arg(heroName)
                               .arg(qint64(mission.totalExperience));
    }
  } else if (mission.outcome == encounter::MissionOutcome::defeat) {
    snap.outcome = hud::BattleOutcome::defeat;
    snap.outcomeTitle =
        QStringLiteral("Mission Failed — %1").arg(cleanRegionTitle(mission.regionName));
    snap.outcomeDetail = QStringLiteral("%1 fell during the mission.").arg(heroName);
  }
}

void populateSkirmishObjectives(const BattleStatus &status, hud::HudSnapshot &snap) {
  hud::HudObjective defeatEnemy;
  defeatEnemy.id = QStringLiteral("defeat_enemy_wizard");
  if (status.wizards.size() > 2u) {
    unsigned livingHostiles = 0u;
    unsigned livingAllies = 0u;
    const unsigned localTeam = status.wizards[0].team;
    for (std::size_t i = 1; i < status.wizards.size(); ++i) {
      if (!status.wizards[i].alive)
        continue;
      if (status.wizards[i].team == localTeam)
        ++livingAllies;
      else
        ++livingHostiles;
    }
    if (livingAllies > 0u) {
      defeatEnemy.text = QStringLiteral("Defeat rival wizards (%1 rivals, %2 allies alive)")
                             .arg(livingHostiles)
                             .arg(livingAllies + (status.wizards[0].alive ? 1u : 0u));
    } else {
      defeatEnemy.text = QStringLiteral("Defeat rival wizards (%1 rivals alive of %2)")
                             .arg(livingHostiles)
                             .arg(status.wizards.size() - 1u);
    }
  } else {
    defeatEnemy.text = QStringLiteral("Defeat the enemy wizard");
  }
  defeatEnemy.primary = true;
  defeatEnemy.completed = status.result == BattleResult::victory;
  defeatEnemy.failed = status.result == BattleResult::defeat;
  snap.objectives.push_back(std::move(defeatEnemy));

  if (status.power) {
    hud::HudObjective holdPower;
    holdPower.id = QStringLiteral("hold_place_of_power");
    holdPower.text = QStringLiteral("Control the Place of Power at (%1, %2)")
                         .arg(status.power->stand.x)
                         .arg(status.power->stand.y);
    holdPower.primary = false;
    holdPower.completed = status.power->player >= 0 && status.power->enemy < 0;
    snap.objectives.push_back(std::move(holdPower));
  }
}

void populateObjectivesAndOutcome(const EncounterScene &scene, const BattleStatus &status,
                                  const std::optional<EncounterMissionStatus> &mission,
                                  hud::HudSnapshot &snap) {
  snap.outcome = status.result == BattleResult::victory  ? hud::BattleOutcome::victory
                 : status.result == BattleResult::defeat ? hud::BattleOutcome::defeat
                                                         : hud::BattleOutcome::playing;
  if (snap.outcome == hud::BattleOutcome::victory) {
    snap.outcomeTitle = QStringLiteral("VICTORY");
    if (status.wizards.size() > 2u) {
      snap.outcomeDetail =
          QStringLiteral("All rival wizards have fallen on tick %1.").arg(scene.tick());
    } else if (status.wizards.size() == 2u && !status.wizards[1].name.empty() &&
               status.wizards[1].name != "Wizard 2") {
      snap.outcomeDetail = QStringLiteral("%1 has fallen on tick %2.")
                               .arg(QString::fromStdString(status.wizards[1].name))
                               .arg(scene.tick());
    } else {
      snap.outcomeDetail =
          QStringLiteral("The enemy wizard has fallen on tick %1.").arg(scene.tick());
    }
  } else if (snap.outcome == hud::BattleOutcome::defeat) {
    snap.outcomeTitle = QStringLiteral("DEFEAT");
    if (!status.wizards.empty() && !status.wizards[0].name.empty() &&
        status.wizards[0].name != "Player Wizard" && status.wizards[0].name != "Wizard") {
      snap.outcomeDetail = QStringLiteral("%1 has fallen on tick %2.")
                               .arg(QString::fromStdString(status.wizards[0].name))
                               .arg(scene.tick());
    } else {
      snap.outcomeDetail = QStringLiteral("Your wizard has fallen on tick %1.").arg(scene.tick());
    }
  }

  if (mission)
    populateMissionObjectivesAndOutcome(*mission, snap);
  else
    populateSkirmishObjectives(status, snap);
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
  snap.minimap = detail::buildEncounterMinimap(scene);

  const auto &state = scene.committed();
  const auto status = scene.battle();
  const auto mission = scene.missionStatus();

  populateMissionBannerAndAlerts(scene, view, state, status, mission, snap);
  const auto controlCounts = populateUnitsAndSelection(scene, view, state, status, snap);

  if (status) {
    const auto &art = scene.artAtlas();
    populateWizardVitalsAndRivals(scene, view, state, *status, mission, controlCounts, snap);
    populateWizardTalismans(*status, snap);
    populateWizardSpells(art, *status, snap);
    populateCarriedArtifacts(art, state, *status, snap);
    // Populate authentic 128-slice radial mana orb (ManaYellow / ManaDullYellow / manablack)
    // reflecting the armed spell's mana cost preview when selecting a spell to cast.
    const unsigned armedManaCost = resolveArmedManaCost(view.aimingSpellId, snap, state);
    snap.wizard.manaOrb = art.manaOrbIcon(snap.wizard.mana, snap.wizard.maxMana, armedManaCost);
    populatePlacesOfPower(scene, state, status, snap);
    populateObjectivesAndOutcome(scene, *status, mission, snap);
  }

  return snap;
}

} // namespace mnm::scene
