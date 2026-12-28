#pragma push_macro("slots")
#undef slots
#include "../../assets/asset_file.hpp"
#include "../native-encounter/campaign_mission.hpp"
#pragma pop_macro("slots")
#include "pure_native_campaign.hpp"
#include <QFileDialog>
#include <QStatusBar>
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

CharacterScreenWidget::Character PureNativeCampaignWindow::buildCharacterModel() const {
  CharacterScreenWidget::Character ch;
  ch.id = QStringLiteral("cornelius");
  ch.name = state_.wizardName;
  ch.portraitText = state_.wizardName;
  ch.portraitIndex = std::clamp(state_.activeRealm, 0, 2);
  ch.rating = state_.wizardRating();
  ch.experiencePoints = state_.experiencePoints;
  for (std::size_t i = 0; i < 6; ++i) {
    ch.stats[i].value = state_.stats[i];
    ch.stats[i].upgradeCosts = state_.characterUpgradeCosts(i);
    ch.stats[i].upgradeAvailable = !ch.stats[i].upgradeCosts.isEmpty();
  }
  return ch;
}

bool PureNativeCampaignWindow::openCharacterScreen(QString *error) {
  if (!characterScreen_) {
    characterScreen_ = new CharacterScreenWidget(stack_);
    stack_->addWidget(characterScreen_);
    connect(characterScreen_, &CharacterScreenWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      returnFromAuxiliary();
    });
    connect(characterScreen_, &CharacterScreenWidget::draftChanged, this,
            [this](CharacterScreenWidget::Attribute, bool) {
              playUiSfx(UiSfx::Click);
              const auto draft = characterScreen_->draftRequest();
              statusBar()->showMessage(
                  QStringLiteral("Draft upgrade — %1 XP remaining (Mana %2, Health %3, Control %4). Press OK to commit.")
                      .arg(draft.remainingExperience)
                      .arg(draft.values[0])
                      .arg(draft.values[1])
                      .arg(draft.values[2]));
            });
    connect(characterScreen_, &CharacterScreenWidget::characterAccepted, this,
            [this](const CharacterScreenWidget::Request &req) {
              playUiSfx(UiSfx::RegionSelect);
              state_.applyCharacterStats(req.remainingExperience, req.values);
              returnFromAuxiliary();
              statusBar()->showMessage(
                  QStringLiteral("Upgraded %1 — %2 XP remaining (Mana %3, Health %4, Control %5).")
                      .arg(state_.wizardName)
                      .arg(state_.experiencePoints)
                      .arg(state_.stats[0])
                      .arg(state_.stats[1])
                      .arg(state_.stats[2]));
            });
  }
  if (!characterScreen_->loadAssets(assetsRootQt_, error))
    return false;
  if (!characterScreen_->setCharacter(buildCharacterModel(), error))
    return false;
  setActiveScreen(Screen::Character, characterScreen_,
                  QStringLiteral("Magic & Mayhem • Character Screen"));
  characterScreen_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Spend earned XP (%1 available) to upgrade wizard stats.").arg(state_.experiencePoints));
  return true;
}

SpellboxWidget::Inventory PureNativeCampaignWindow::buildSpellboxModel() const {
  SpellboxWidget::Inventory inv;
  inv.ownerId = QStringLiteral("cornelius");

  // Collect all owned retail ingredients (0..20) from CampaignProgression, imported saves,
  // and any currently assigned talisman slots so existing loadouts stay valid.
  std::set<unsigned> ownedMitemIds;
  for (std::uint32_t ing : state_.progression.spellbook().ownedIngredients) {
    if (ing < 21u)
      ownedMitemIds.insert(unsigned(ing));
  }
  for (unsigned ing : state_.importedOwnedIngredients) {
    if (ing < 21u)
      ownedMitemIds.insert(ing);
  }
  for (const auto &saved : state_.talismanLoadout) {
    if (const auto *spec = mnm::shell::findCampaignSpellboxIngredient(saved.itemId)) {
      if (spec->mitemId < 21u)
        ownedMitemIds.insert(spec->mitemId);
    }
  }

  const bool hasAdapter = grimoireAdapter_.loaded();
  const auto &recipes = grimoireAdapter_.recipeCatalog();

  for (unsigned mitemId : ownedMitemIds) {
    const auto *spec = mnm::shell::findCampaignSpellboxIngredientByMitemId(mitemId);
    if (!spec)
      continue;
    SpellboxWidget::Item item;
    item.id = QLatin1String(spec->id);
    item.name = hasAdapter ? grimoireAdapter_.ingredientName(mitemId) : QLatin1String(spec->name);
    item.artworkIndex = int(mitemId); // Exact mitems.spr frame (0..20)
    item.quantity = 1;                // Authentic SpellBox.CPP: 1 unique copy per owned ingredient
    for (int a = 0; a < 3; ++a) {
      unsigned spellId = spec->spellIds[std::size_t(a)];
      if (hasAdapter && mitemId < mnm::assets::kIngredientCount) {
        const unsigned cfgSpell = recipes.ingredients[mitemId].spells[std::size_t(a)];
        if (cfgSpell >= 1u && cfgSpell <= 92u)
          spellId = cfgSpell;
      }
      QString sname = QLatin1String(spec->spellNames[std::size_t(a)]);
      int spellManaCost = -1;
      QString spellSummary;
      if (hasAdapter && spellId > 0u) {
        if (const auto *entry = recipes.findSpell(spellId)) {
          if (!entry->name.empty())
            sname = QString::fromStdString(entry->name);
          if (entry->manaCost >= 0)
            spellManaCost = entry->manaCost;
          if (!entry->summary.empty())
            spellSummary = QString::fromStdString(entry->summary);
        }
      }
      const int spellArt = (spellId >= 1u && spellId <= 92u) ? int(spellId + 2u)
                                                             : spec->spellArt[std::size_t(a)];
      item.spells[std::size_t(a)] = {
          QStringLiteral("%1-a%2").arg(item.id).arg(a),
          sname,
          std::clamp(spellArt, -1, 94),
          spellManaCost,
          spellSummary,
      };
    }
    inv.items.push_back(std::move(item));
  }

  std::set<QString> assignedItemIds;
  for (int a = 0; a < 3; ++a) {
    const int count = std::clamp(state_.stats[std::size_t(3 + a)], 1, 7);
    for (int t = 0; t < count; ++t) {
      const QString tid = QStringLiteral("talisman-%1-%2").arg(a).arg(t);
      QString assignedItem;
      for (const auto &saved : state_.talismanLoadout) {
        if (saved.talismanId != tid || saved.itemId.isEmpty())
          continue;
        if (const auto *spec = mnm::shell::findCampaignSpellboxIngredient(saved.itemId)) {
          const QString canonicalId = QLatin1String(spec->id);
          if (ownedMitemIds.count(spec->mitemId) > 0u && assignedItemIds.insert(canonicalId).second) {
            assignedItem = canonicalId;
          }
        }
        break;
      }
      inv.talismans.push_back({tid, SpellboxWidget::Alignment(a), assignedItem});
    }
  }
  return inv;
}

SpellboxWidget::Inventory PureNativeCampaignWindow::buildQuickBattleSpellboxModel() const {
  SpellboxWidget::Inventory inv;
  const QString p0Name = quickBattleConfig_.widgetSetup.players[0].name.trimmed();
  inv.ownerId = p0Name.isEmpty() ? QStringLiteral("quick-battle-player") : p0Name;

  const auto sampled = mnm::shell::sampleQuickBattleIngredients(
      quickBattleConfig_, options_.assetsRoot, nativeOptions_.sp1Balance);
  std::set<unsigned> offeredMitemIds(sampled.begin(), sampled.end());

  const bool hasAdapter = grimoireAdapter_.loaded();
  const auto &recipes = grimoireAdapter_.recipeCatalog();

  for (unsigned mitemId : offeredMitemIds) {
    const auto *spec = mnm::shell::findCampaignSpellboxIngredientByMitemId(mitemId);
    if (!spec)
      continue;
    SpellboxWidget::Item item;
    item.id = QLatin1String(spec->id);
    item.name = hasAdapter ? grimoireAdapter_.ingredientName(mitemId) : QLatin1String(spec->name);
    item.artworkIndex = int(mitemId);
    item.quantity = 1;
    for (int a = 0; a < 3; ++a) {
      unsigned spellId = spec->spellIds[std::size_t(a)];
      if (hasAdapter && mitemId < mnm::assets::kIngredientCount) {
        const unsigned cfgSpell = recipes.ingredients[mitemId].spells[std::size_t(a)];
        if (cfgSpell >= 1u && cfgSpell <= 92u)
          spellId = cfgSpell;
      }
      QString sname = QLatin1String(spec->spellNames[std::size_t(a)]);
      int spellManaCost = -1;
      QString spellSummary;
      if (hasAdapter && spellId > 0u) {
        if (const auto *entry = recipes.findSpell(spellId)) {
          if (!entry->name.empty())
            sname = QString::fromStdString(entry->name);
          if (entry->manaCost >= 0)
            spellManaCost = entry->manaCost;
          if (!entry->summary.empty())
            spellSummary = QString::fromStdString(entry->summary);
        }
      }
      const int spellArt = (spellId >= 1u && spellId <= 92u) ? int(spellId + 2u)
                                                             : spec->spellArt[std::size_t(a)];
      item.spells[std::size_t(a)] = {
          QStringLiteral("%1-a%2").arg(item.id).arg(a),
          sname,
          std::clamp(spellArt, -1, 94),
          spellManaCost,
          spellSummary,
      };
    }
    inv.items.push_back(std::move(item));
  }

  std::set<QString> assignedItemIds;
  for (int a = 0; a < 3; ++a) {
    const int count = int(std::clamp(quickBattleConfig_.talismans[std::size_t(a)], 0u, 7u));
    for (int t = 0; t < count; ++t) {
      const QString tid = QStringLiteral("talisman-%1-%2").arg(a).arg(t);
      QString assignedItem;
      if (quickBattleConfig_.talismanAssignments.has_value()) {
        const int savedMitem = (*quickBattleConfig_.talismanAssignments)[std::size_t(a * 21 + t)];
        if (savedMitem >= 0 && savedMitem < 21 && offeredMitemIds.count(unsigned(savedMitem)) > 0u) {
          if (const auto *spec =
                  mnm::shell::findCampaignSpellboxIngredientByMitemId(unsigned(savedMitem))) {
            const QString canonicalId = QLatin1String(spec->id);
            if (assignedItemIds.insert(canonicalId).second)
              assignedItem = canonicalId;
          }
        }
      }
      inv.talismans.push_back({tid, SpellboxWidget::Alignment(a), assignedItem});
    }
  }
  return inv;
}

void PureNativeCampaignWindow::handleSpellboxPreviewOrAssign(
    const SpellboxWidget::Preview &preview) {
  const auto *spec = mnm::shell::findCampaignSpellboxIngredient(preview.itemId);
  if (!spec)
    return;
  const std::size_t align = std::size_t(std::clamp(int(preview.alignment), 0, 2));
  unsigned spellId = spec->spellIds[align];
  QString spellLabel = QLatin1String(spec->spellNames[align]);
  QString detail;
  std::int32_t spellBoxSound = -1;
  if (grimoireAdapter_.loaded()) {
    const auto &recipes = grimoireAdapter_.recipeCatalog();
    if (spec->mitemId < mnm::assets::kIngredientCount) {
      const unsigned cfgSpell = recipes.ingredients[spec->mitemId].spells[align];
      if (cfgSpell > 0u)
        spellId = cfgSpell;
    }
    if (const auto *entry = recipes.findSpell(spellId)) {
      if (!entry->name.empty())
        spellLabel = QString::fromStdString(entry->name);
      if (entry->manaCost > 0)
        detail = QStringLiteral(" (%1 mana)").arg(entry->manaCost);
      if (!entry->summary.empty())
        detail += QStringLiteral(" — %1").arg(QString::fromStdString(entry->summary));
      spellBoxSound = entry->spellBoxSound;
    }
  }
  if (uiAudio_)
    (void)uiAudio_->playSpellBoxCue(spellId, spellBoxSound);
  statusBar()->showMessage(
      QStringLiteral("%1 + %2 = %3%4")
          .arg(grimoireAdapter_.loaded() ? grimoireAdapter_.ingredientName(spec->mitemId)
                                         : QLatin1String(spec->name),
               align == 0u ? QStringLiteral("Law")
                           : (align == 1u ? QStringLiteral("Neutral") : QStringLiteral("Chaos")),
               spellLabel, detail));
}

void PureNativeCampaignWindow::ensureSpellboxWidget() {
  if (spellbox_)
    return;
  spellbox_ = new SpellboxWidget(stack_);
  stack_->addWidget(spellbox_);
  connect(spellbox_, &SpellboxWidget::cancelled, this, [this] {
    playUiSfx(UiSfx::Click);
    if (spellboxMultiplayerMode_) {
      spellboxMultiplayerMode_ = false;
      if (mpSpellboxCountdownTimer_)
        mpSpellboxCountdownTimer_->stop();
      if (mpIsHost_ && mpHostLobby_) {
        setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                        QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
        mpHostLobby_->focusFirstControl();
      } else if (mpJoinLobby_) {
        setActiveScreen(Screen::MultiplayerLobby, mpJoinLobby_,
                        QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Guest)"));
        mpJoinLobby_->focusFirstControl();
      } else {
        showMainMenu();
      }
      return;
    }
    if (spellboxQuickBattleMode_) {
      spellboxQuickBattleMode_ = false;
      if (quickBattleSetupContainer_) {
        setActiveScreen(Screen::QuickBattleSetup, quickBattleSetupContainer_,
                        QStringLiteral("Magic & Mayhem • Quick Battle Setup"));
        if (quickBattleSetup_)
          quickBattleSetup_->focusFirstControl();
        updateQuickBattleStatusMessage();
      } else {
        showMainMenu();
      }
      return;
    }
    returnFromAuxiliary();
  });
  connect(spellbox_, &SpellboxWidget::spellPreviewRequested, this,
          &PureNativeCampaignWindow::handleSpellboxPreviewOrAssign);
  connect(spellbox_, &SpellboxWidget::itemAssigned, this,
          &PureNativeCampaignWindow::handleSpellboxPreviewOrAssign);
  connect(spellbox_, &SpellboxWidget::loadoutAccepted, this,
          [this](const SpellboxWidget::Request &req) {
            playUiSfx(UiSfx::RegionSelect);
            if (spellboxMultiplayerMode_) {
              spellboxMultiplayerMode_ = false;
              if (mpSpellboxCountdownTimer_)
                mpSpellboxCountdownTimer_->stop();
              const auto lobby =
                  (mpIsHost_ && mpHostLobby_) ? mpHostLobby_->lobby()
                                              : (mpJoinLobby_ ? mpJoinLobby_->lobby() : mpStartLobby_);
              std::array<int, 63> talismanSlots{};
              talismanSlots.fill(-1);
              int assignedCount = 0;
              std::array<unsigned, 3> nextSlot{0u, 0u, 0u};
              for (const auto &a : req.assignments) {
                if (a.itemId.isEmpty())
                  continue;
                const auto *spec = mnm::shell::findCampaignSpellboxIngredient(a.itemId);
                if (!spec || spec->mitemId >= 21u)
                  continue;
                const unsigned align = unsigned(std::clamp(int(a.alignment), 0, 2));
                const unsigned maxSlots =
                    std::min(unsigned(std::clamp(lobby.values[4 + int(align)], 0, 21)), 21u);
                unsigned slotIdx = nextSlot[align];
                const auto parts = a.talismanId.split(QLatin1Char('-'));
                if (parts.size() == 3) {
                  bool ok = false;
                  const unsigned parsed = parts[2].toUInt(&ok);
                  if (ok && parsed < maxSlots)
                    slotIdx = parsed;
                }
                if (slotIdx < maxSlots) {
                  talismanSlots[align * 21u + slotIdx] = int(spec->mitemId);
                  nextSlot[align] = std::max(nextSlot[align], slotIdx + 1u);
                  ++assignedCount;
                }
              }
              const int localSlot = std::clamp(mpLocalSlot_, 0, 3);
              if (assignedCount > 0)
                mpWizardLoadouts_[std::size_t(localSlot)] = talismanSlots;
              else
                mpWizardLoadouts_[std::size_t(localSlot)].reset();
              broadcastMultiplayerLoadout(localSlot);
              if (mpIsHost_ && mpHostLobby_) {
                setActiveScreen(Screen::MultiplayerLobby, mpHostLobby_,
                                QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Host)"));
                mpHostLobby_->focusFirstControl();
              } else if (mpJoinLobby_) {
                setActiveScreen(Screen::MultiplayerLobby, mpJoinLobby_,
                                QStringLiteral("Magic & Mayhem • Multiplayer Lobby (Guest)"));
                mpJoinLobby_->focusFirstControl();
              }
              statusBar()->showMessage(
                  QStringLiteral("Saved %1 multiplayer talisman assignment(s) for slot %2.")
                      .arg(assignedCount)
                      .arg(localSlot + 1));
              return;
            }
            if (spellboxQuickBattleMode_) {
              spellboxQuickBattleMode_ = false;
              std::array<int, 63> talismanSlots{};
              talismanSlots.fill(-1);
              int assignedCount = 0;
              std::array<unsigned, 3> nextSlot{0u, 0u, 0u};
              for (const auto &a : req.assignments) {
                if (a.itemId.isEmpty())
                  continue;
                const auto *spec = mnm::shell::findCampaignSpellboxIngredient(a.itemId);
                if (!spec || spec->mitemId >= 21u)
                  continue;
                const unsigned align = unsigned(std::clamp(int(a.alignment), 0, 2));
                const unsigned maxSlots =
                    std::min(quickBattleConfig_.talismans[align], 21u);
                unsigned slotIdx = nextSlot[align];
                const auto parts = a.talismanId.split(QLatin1Char('-'));
                if (parts.size() == 3) {
                  bool ok = false;
                  const unsigned parsed = parts[2].toUInt(&ok);
                  if (ok && parsed < maxSlots)
                    slotIdx = parsed;
                }
                if (slotIdx < maxSlots) {
                  talismanSlots[align * 21u + slotIdx] = int(spec->mitemId);
                  nextSlot[align] = std::max(nextSlot[align], slotIdx + 1u);
                  ++assignedCount;
                }
              }
              if (assignedCount > 0)
                quickBattleConfig_.talismanAssignments = talismanSlots;
              else
                quickBattleConfig_.talismanAssignments.reset();

              QString err;
              if (!launchQuickBattle(quickBattleConfig_, &err)) {
                statusBar()->showMessage(
                    QStringLiteral("Quick Battle launch failed: %1").arg(err));
                if (quickBattleSetupContainer_) {
                  setActiveScreen(Screen::QuickBattleSetup, quickBattleSetupContainer_,
                                  QStringLiteral("Magic & Mayhem • Quick Battle Setup"));
                }
              }
              return;
            }

            state_.talismanLoadout.clear();
            for (const auto &a : req.assignments) {
              if (a.itemId.isEmpty())
                continue;
              state_.talismanLoadout.push_back(
                  {a.talismanId, a.itemId, a.spellId, int(a.alignment)});
            }
            state_.syncProgressionFromUiState();
            std::vector<std::uint32_t> newlyDiscovered;
            if (state_.spellDiscoveryMode == mnm::game::SpellDiscoveryMode::pe32FreePortmanteau) {
              const auto &recipes = grimoireAdapter_.loaded()
                                        ? grimoireAdapter_.recipeCatalog()
                                        : mnm::game::canonicalInstalledSpellRecipes();
              newlyDiscovered =
                  mnm::game::syncEquippedTalismanRecipes(state_.progression, recipes);
            }
            returnFromAuxiliary();
            if (!newlyDiscovered.empty()) {
              statusBar()->showMessage(
                  QStringLiteral("Saved %1 talisman assignment(s) • discovered %2 spell(s) in Grimoire.")
                      .arg(state_.talismanLoadout.size())
                      .arg(qulonglong(newlyDiscovered.size())));
            } else {
              statusBar()->showMessage(
                  QStringLiteral("Saved %1 talisman assignment(s) to campaign state.")
                      .arg(state_.talismanLoadout.size()));
            }
          });
}

bool PureNativeCampaignWindow::openSpellbox(QString *error) {
  ensureSpellboxWidget();
  if (!spellbox_->loadAssets(assetsRootQt_, error))
    return false;
  spellboxQuickBattleMode_ = false;
  spellbox_->setActionLabels(QStringLiteral("OK"), QStringLiteral("Cancel"));
  const auto model = buildSpellboxModel();
  if (!spellbox_->setInventory(model, error))
    return false;
  setActiveScreen(Screen::Spellbox, spellbox_, QStringLiteral("Magic & Mayhem • Spell Box"));
  spellbox_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Portmanteau — %1 owned ingredient(s), %2 talisman slot(s). Assign ingredients and press OK.")
          .arg(model.items.size())
          .arg(model.talismans.size()));
  return true;
}

bool PureNativeCampaignWindow::openQuickBattleSpellbox(QString *error) {
  if (quickBattleSetup_)
    mnm::shell::syncConfigFromWidgetSetup(quickBattleConfig_, quickBattleSetup_->setup());
  ensureSpellboxWidget();
  if (!spellbox_->loadAssets(assetsRootQt_, error))
    return false;
  spellboxQuickBattleMode_ = true;
  spellbox_->setActionLabels(QStringLiteral("Start battle"), QStringLiteral("Back"));
  const auto model = buildQuickBattleSpellboxModel();
  if (!spellbox_->setInventory(model, error)) {
    spellboxQuickBattleMode_ = false;
    return false;
  }
  setActiveScreen(Screen::QuickBattleSpellbox, spellbox_,
                  QStringLiteral("Magic & Mayhem • Quick Battle Spell Box — %1")
                      .arg(quickBattleConfig_.mapName));
  spellbox_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Quick Battle Portmanteau — %1 sampled ingredient(s), %2 talisman slot(s). Slot spells and click Start battle.")
          .arg(model.items.size())
          .arg(model.talismans.size()));
  return true;
}

bool PureNativeCampaignWindow::openGrimoire(QString *error) {
  if (!grimoire_) {
    grimoire_ = new GrimoireWidget(stack_);
    stack_->addWidget(grimoire_);
    connect(grimoire_, &GrimoireWidget::pageChanged, this,
            [this](const GrimoireWidget::Location &) { playUiSfx(UiSfx::PageTurn); });
    connect(grimoire_, &GrimoireWidget::closed, this, [this] {
      playUiSfx(UiSfx::Click);
      returnFromAuxiliary();
    });
  }
  if (!grimoire_->loadAssets(assetsRootQt_, error))
    return false;
  if (grimoireAdapter_.loaded()) {
    grimoire_->setDynamicStatValues(grimoireAdapter_.dynamicStatValues());
  }
  const auto unlocked =
      grimoireAdapter_.buildUnlockedEntries(state_.progression, grimoire_->book());
  grimoire_->setUnlockedEntries(unlocked, true);
  setActiveScreen(Screen::Grimoire, grimoire_, QStringLiteral("Magic & Mayhem • Grimoire"));
  grimoire_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Grimoire — %1 discovered entries with live stats. Close or Escape to return.")
          .arg(qulonglong(state_.progression.spellbook().grimoire.size())));
  return true;
}

bool PureNativeCampaignWindow::openSpellResearch(QString *error) {
  if (!spellResearch_) {
    spellResearch_ = new SpellResearchWidget(stack_);
    stack_->addWidget(spellResearch_);
    connect(spellResearch_, &SpellResearchWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      returnFromAuxiliary();
    });
    connect(spellResearch_, &SpellResearchWidget::researchRequested, this,
            [this](const SpellResearchWidget::Request &req) {
              const auto receipt = grimoireAdapter_.performResearch(
                  state_.progression, req.spellId, state_.spellDiscoveryMode);
              if (!receipt.researched) {
                playUiSfx(UiSfx::Blocked);
                statusBar()->showMessage(
                    QStringLiteral("Cannot research spell — check ingredient, talisman, and XP."));
                return;
              }
              if (uiAudio_) {
                std::int32_t boxSound = -1;
                if (grimoireAdapter_.loaded()) {
                  if (const auto *entry =
                          grimoireAdapter_.recipeCatalog().findSpell(receipt.spellId)) {
                    boxSound = entry->spellBoxSound;
                  }
                }
                (void)uiAudio_->playSpellBoxCue(receipt.spellId, boxSound);
              }
              state_.syncUiStateFromProgression();
              QString refreshErr;
              const auto refreshed = grimoireAdapter_.buildSpellResearchCatalog(
                  state_.progression, state_.wizardName, req.spellId, state_.spellDiscoveryMode);
              spellResearch_->setCatalog(refreshed, &refreshErr);
              refreshRealmViewerModel();
              statusBar()->showMessage(
                  QStringLiteral("Researched %1 (-%2 XP, %3 XP remaining).")
                      .arg(grimoireAdapter_.spellName(receipt.spellId))
                      .arg(qulonglong(receipt.xpSpent))
                      .arg(state_.experiencePoints));
            });
  }
  if (!spellResearch_->loadAssets(assetsRootQt_, error))
    return false;
  const auto catalog = grimoireAdapter_.buildSpellResearchCatalog(
      state_.progression, state_.wizardName, {}, state_.spellDiscoveryMode);
  if (!spellResearch_->setCatalog(catalog, error))
    return false;
  setActiveScreen(Screen::SpellResearch, spellResearch_,
                  QStringLiteral("Magic & Mayhem • Spell Research"));
  spellResearch_->focusFirstControl();
  statusBar()->showMessage(
      QStringLiteral("Spell Research — %1 XP available, %2 spells learned. Select a spell to research.")
          .arg(state_.experiencePoints)
          .arg(qulonglong(state_.progression.spellbook().unlockedSpells.size())));
  return true;
}

void PureNativeCampaignWindow::setSpellDiscoveryMode(mnm::game::SpellDiscoveryMode mode) {
  state_.spellDiscoveryMode = mode;
  if (screen_ == Screen::SpellResearch && spellResearch_) {
    QString err;
    const auto catalog = grimoireAdapter_.buildSpellResearchCatalog(
        state_.progression, state_.wizardName, {}, state_.spellDiscoveryMode);
    spellResearch_->setCatalog(catalog, &err);
  }
}

void PureNativeCampaignWindow::stopActiveCutscene() {
  const bool wasActive = (fmvWidget_ && fmvWidget_->isPlaying()) || screen_ == Screen::Cutscene;
  pendingCutsceneFinished_ = {};
  if (fmvWidget_ && fmvWidget_->isPlaying())
    fmvWidget_->stop();
  if (music_ && wasActive)
    music_->setMuted(musicWasMutedBeforeCutscene_);
}

bool PureNativeCampaignWindow::playCutsceneSequence(const QStringList &relativePaths,
                                                    const QString &title,
                                                    std::function<void()> onFinished) {
  stopActiveCutscene();
  if (!fmvWidget_) {
    fmvWidget_ = new mnm::shell::PureNativeFmvWidget(stack_);
    stack_->addWidget(fmvWidget_);
    connect(fmvWidget_, &mnm::shell::PureNativeFmvWidget::sequenceFinished, this, [this](bool) {
      if (music_)
        music_->setMuted(musicWasMutedBeforeCutscene_);
      auto cb = std::move(pendingCutsceneFinished_);
      pendingCutsceneFinished_ = {};
      if (cb)
        cb();
    });
  }

  const bool prevMuted = music_ ? music_->muted() : false;
  musicWasMutedBeforeCutscene_ = prevMuted;
  if (music_)
    music_->setMuted(true);
  pendingCutsceneFinished_ = std::move(onFinished);

  const bool audible = options_.enableAudio && !options_.silentAudio && !options_.smokeTest && !prevMuted;
  const float volume =
      (prevMuted || preferences_.musicLevel <= -4950)
          ? 0.0f
          : (preferences_.musicLevel >= 0
                 ? 1.0f
                 : static_cast<float>(
                       std::clamp(std::pow(10.0, double(preferences_.musicLevel) / 2000.0), 0.0, 1.0)));
  if (!fmvWidget_->startSequence(options_.assetsRoot, relativePaths, audible, volume)) {
    if (pendingCutsceneFinished_) {
      pendingCutsceneFinished_ = {};
      if (music_)
        music_->setMuted(prevMuted);
      return false;
    }
    return true;
  }

  setActiveScreen(Screen::Cutscene, fmvWidget_, title);
  fmvWidget_->setFocus(Qt::OtherFocusReason);
  return true;
}

bool PureNativeCampaignWindow::playIntroCutscene(std::function<void()> onFinished) {
  return playCutsceneSequence(
      {QStringLiteral("FMV/Intro0.avi"), QStringLiteral("FMV/Intro1.avi")},
      QStringLiteral("Magic & Mayhem • Introduction"), std::move(onFinished));
}

bool PureNativeCampaignWindow::playRealmCutscene(int realmIndex,
                                                 std::function<void()> onFinished) {
  static const std::array<const char *, 3> kRealmFmv{
      "FMV/Celtic.avi",
      "FMV/Greek.avi",
      "FMV/Medieval.avi",
  };
  static const std::array<const char *, 3> kRealmTitles{
      "Magic & Mayhem • The Celtic Realm",
      "Magic & Mayhem • The Greek Realm",
      "Magic & Mayhem • The Medieval Realm",
  };
  const int idx = std::clamp(realmIndex, 0, 2);
  return playCutsceneSequence({QLatin1String(kRealmFmv[std::size_t(idx)])},
                              QLatin1String(kRealmTitles[std::size_t(idx)]),
                              std::move(onFinished));
}

void PureNativeCampaignWindow::skipActiveCutscene() {
  if (fmvWidget_ && fmvWidget_->isPlaying())
    fmvWidget_->skipAll();
}

bool PureNativeCampaignWindow::openSaveGame(QString *error) {
  if (!saveGame_) {
    saveGame_ = new SaveGameWidget(stack_);
    saveGame_->setExternalConfirmations(true);
    stack_->addWidget(saveGame_);
    connect(saveGame_, &SaveGameWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      returnFromAuxiliary();
    });
    connect(saveGame_, &SaveGameWidget::saveSelected, this, [this](const QString &id) {
      playUiSfx(UiSfx::Click);
      const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
      for (const auto &entry : saves) {
        if (entry.id == id) {
          saveGame_->setSaveDetails(entry.summary);
          return;
        }
      }
      saveGame_->setSaveDetails({});
    });
    connect(saveGame_, &SaveGameWidget::saveRequested, this,
            [this](const QString &fileName, const QString &existingId) {
              const QString targetName = fileName.trimmed().isEmpty() ? existingId : fileName;
              const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
              bool exists = false;
              const QString trimmed = targetName.trimmed();
              for (const auto &entry : saves) {
                if (entry.id.compare(trimmed, Qt::CaseInsensitive) == 0 ||
                    entry.fileName.compare(trimmed, Qt::CaseInsensitive) == 0) {
                  exists = true;
                  break;
                }
              }
              if (exists) {
                requestConfirm(QStringLiteral("Overwrite saved campaign '%1'?").arg(trimmed),
                               QStringLiteral("Yes"), QStringLiteral("No"),
                               [this, targetName] { performSaveCampaign(targetName); });
                return;
              }
              performSaveCampaign(targetName);
            });
    connect(saveGame_, &SaveGameWidget::deleteRequested, this, [this](const QString &id) {
      requestConfirm(QStringLiteral("Delete saved campaign '%1'?").arg(id),
                     QStringLiteral("Yes"), QStringLiteral("No"), [this, id] {
                       QString err;
                       if (!mnm::shell::deletePureNativeCampaignSave(options_.saveDir, id, &err)) {
                         statusBar()->showMessage(QStringLiteral("Delete failed: %1").arg(err));
                         return;
                       }
                       QString refreshErr;
                       openSaveGame(&refreshErr);
                       statusBar()->showMessage(QStringLiteral("Deleted campaign save '%1'.").arg(id));
                     });
    });
  }

  if (!saveGame_->loadAssets(assetsRootQt_, error))
    return false;
  std::size_t corruptSkipped = 0u;
  const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir, &corruptSkipped);
  QVector<SaveGameWidget::Save> uiSaves;
  for (const auto &entry : saves)
    uiSaves.push_back({entry.id, entry.fileName});
  if (!saveGame_->setSaves(uiSaves, uiSaves.isEmpty() ? QString{} : uiSaves.front().id, error))
    return false;
  if (!saves.empty()) {
    saveGame_->setSaveDetails(saves.front().summary);
  } else if (corruptSkipped > 0u) {
    saveGame_->setSaveDetails(
        QStringLiteral("No readable campaign saves found (%1 unreadable/corrupt file(s) skipped — inspect in Save Library).\nEnter a name and click Save.")
            .arg(qulonglong(corruptSkipped)));
  } else {
    saveGame_->setSaveDetails(QStringLiteral("No campaign saves yet. Enter a name and click Save."));
  }

  if (screen_ != Screen::SaveGame) {
    if (screen_ == Screen::MiniMenu)
      auxiliaryReturnScreen_ = Screen::MiniMenu;
    else
      auxiliaryReturnScreen_ =
          (screen_ == Screen::RegionEntry) ? Screen::RegionEntry : Screen::RealmViewer;
  }
  setActiveScreen(Screen::SaveGame, saveGame_, QStringLiteral("Magic & Mayhem • Save Campaign"));
  QString statusMsg = QStringLiteral(
      "Save Campaign — enter a save name or select an existing slot to overwrite/delete.");
  if (corruptSkipped > 0u) {
    statusMsg += QStringLiteral(" • %1 unreadable save file(s) skipped (inspect in Save Library)")
                     .arg(qulonglong(corruptSkipped));
  }
  statusBar()->showMessage(statusMsg);
  saveGame_->focusSelection();
  return true;
}

bool PureNativeCampaignWindow::openLoadGame(QString *error) {
  if (!loadGame_) {
    loadGame_ = new LoadGameWidget(stack_);
    loadGame_->setImportOriginalVisible(true);
    stack_->addWidget(loadGame_);
    connect(loadGame_, &LoadGameWidget::cancelled, this, [this] {
      playUiSfx(UiSfx::Click);
      if (auxiliaryReturnScreen_ == Screen::MiniMenu && miniMenu_) {
        returnFromAuxiliary();
      } else {
        showMainMenu();
      }
    });
    connect(loadGame_, &LoadGameWidget::importOriginalRequested, this, [this] {
      playUiSfx(UiSfx::Click);
      browseAndImportOriginalSave();
    });
    connect(loadGame_, &LoadGameWidget::saveSelected, this, [this](const QString &id) {
      playUiSfx(UiSfx::Click);
      const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir);
      for (const auto &entry : saves) {
        if (entry.id == id) {
          loadGame_->setSaveDetails(entry.summary);
          return;
        }
      }
      loadGame_->setSaveDetails({});
    });
    connect(loadGame_, &LoadGameWidget::loadRequested, this, [this](const QString &id) {
      QString err;
      const auto loaded = mnm::shell::loadPureNativeCampaign(options_.saveDir, id, &err);
      if (!loaded) {
        playUiSfx(UiSfx::Blocked);
        statusBar()->showMessage(QStringLiteral("Load failed: %1").arg(err));
        return;
      }
      playUiSfx(UiSfx::RegionSelect);
      teardownActiveBattle();
      state_ = *loaded;
      state_.pe32ManaRules = pe32ManaRules_;
      nativeOptions_.difficulty = std::clamp(state_.defaultDifficulty, 0, 3);
      if (!openRealmViewer(&err)) {
        statusBar()->showMessage(QStringLiteral("Failed to open loaded campaign: %1").arg(err));
        return;
      }
      statusBar()->showMessage(QStringLiteral("Loaded campaign '%1' (%2 XP, %3 regions cleared).")
                                   .arg(id)
                                   .arg(state_.experiencePoints)
                                   .arg(qulonglong(state_.completedRegionCount())));
    });
  }

  if (!loadGame_->loadAssets(assetsRootQt_, error))
    return false;
  std::size_t corruptSkipped = 0u;
  const auto saves = mnm::shell::listPureNativeCampaignSaves(options_.saveDir, &corruptSkipped);
  QVector<LoadGameWidget::Save> uiSaves;
  for (const auto &entry : saves)
    uiSaves.push_back({entry.id, entry.fileName});
  if (!loadGame_->setSaves(uiSaves, uiSaves.isEmpty() ? QString{} : uiSaves.front().id, error))
    return false;
  if (!saves.empty()) {
    loadGame_->setSaveDetails(saves.front().summary);
  } else if (corruptSkipped > 0u) {
    loadGame_->setSaveDetails(
        QStringLiteral("No readable campaign saves found (%1 unreadable/corrupt file(s) skipped — inspect or delete them in Save Library).")
            .arg(qulonglong(corruptSkipped)));
  } else {
    loadGame_->setSaveDetails(
        QStringLiteral("No pure-native campaign saves yet. Click 'Import Original .sav' to import an original save."));
  }

  if (screen_ != Screen::LoadGame) {
    if (screen_ == Screen::MiniMenu)
      auxiliaryReturnScreen_ = Screen::MiniMenu;
    else
      auxiliaryReturnScreen_ = Screen::MainMenu;
  }
  setActiveScreen(Screen::LoadGame, loadGame_, QStringLiteral("Magic & Mayhem • Load Campaign"));
  QString statusMsg = QStringLiteral(
      "Load Campaign — select a saved campaign or import an original .sav file.");
  if (corruptSkipped > 0u) {
    statusMsg += QStringLiteral(" • %1 unreadable save file(s) skipped (inspect in Save Library)")
                     .arg(qulonglong(corruptSkipped));
  }
  statusBar()->showMessage(statusMsg);
  loadGame_->focusSelection();
  return true;
}

void PureNativeCampaignWindow::browseAndImportOriginalSave() {
  QFileDialog dialog(this, QStringLiteral("Import Original Magic & Mayhem Campaign Save"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(QFileDialog::AcceptOpen);
  dialog.setFileMode(QFileDialog::ExistingFile);
  dialog.setNameFilter(
      QStringLiteral("Original Magic & Mayhem saves (*.sav *.vas);;All files (*)"));
  std::error_code ec;
  const auto savesSubdir = options_.assetsRoot / "Saves";
  if (std::filesystem::is_directory(savesSubdir, ec))
    dialog.setDirectory(QString::fromStdString(savesSubdir.string()));
  else if (std::filesystem::is_directory(options_.assetsRoot, ec))
    dialog.setDirectory(assetsRootQt_);
  if (!dialog.exec())
    return;
  const auto files = dialog.selectedFiles();
  if (files.isEmpty())
    return;
  QString err;
  importOriginalSave(std::filesystem::path(files.first().toStdString()), false, &err);
}

bool PureNativeCampaignWindow::importOriginalSave(const std::filesystem::path &savPath,
                                                  bool allowStripActiveBattle,
                                                  QString *error) {
  if (error)
    error->clear();
  const auto imported =
      mnm::shell::importOriginalCampaignSaveFile(savPath, regions_, allowStripActiveBattle);
  if (imported.status == mnm::shell::OriginalSaveImportStatus::ActiveBattleRefused) {
    pendingImportSavPath_ = savPath;
    if (error)
      *error = imported.error;
    const QString mapLabel = imported.activeBattleMapPath.isEmpty()
                                 ? QStringLiteral("unknown map")
                                 : imported.activeBattleMapPath;
    if (imported.hasResumableBattle && imported.decodedWorld.has_value()) {
      std::size_t living = 0u;
      for (const auto &c : imported.decodedWorld->creatures) {
        if (c.health > 0)
          ++living;
      }
      requestConfirm(
          QStringLiteral("Original save was captured mid-battle (%1, %2 living unit(s)).\n"
                         "Import campaign and resume directly inside this active battle?")
              .arg(mapLabel)
              .arg(qulonglong(living)),
          QStringLiteral("Resume Battle"), QStringLiteral("Cancel"),
          [this] {
            const auto path = std::move(pendingImportSavPath_);
            pendingImportSavPath_.clear();
            QString importErr;
            if (!importOriginalSaveAndResumeBattle(path, &importErr))
              statusBar()->showMessage(
                  QStringLiteral("Mid-battle import failed: %1").arg(importErr));
          },
          [this] {
            pendingImportSavPath_.clear();
            statusBar()->showMessage(
                QStringLiteral("Cancelled import of active-battle original save."));
          });
      statusBar()->showMessage(
          QStringLiteral("Active-battle .sav detected — confirm modal to resume inside battle."));
    } else {
      requestConfirm(
          QStringLiteral("Original save was captured mid-battle (%1).\n"
                         "Strip active battle and import campaign progress only?")
              .arg(mapLabel),
          QStringLiteral("Import"), QStringLiteral("Cancel"),
          [this] {
            const auto path = std::move(pendingImportSavPath_);
            pendingImportSavPath_.clear();
            QString importErr;
            if (!importOriginalSave(path, true, &importErr))
              statusBar()->showMessage(QStringLiteral("Import failed: %1").arg(importErr));
          },
          [this] {
            pendingImportSavPath_.clear();
            statusBar()->showMessage(
                QStringLiteral("Cancelled import of active-battle original save."));
          });
      statusBar()->showMessage(
          QStringLiteral("Active-battle .sav refused by default — confirm modal to import campaign progress only."));
    }
    return false;
  }
  if (imported.status != mnm::shell::OriginalSaveImportStatus::Ok) {
    if (error)
      *error = imported.error;
    statusBar()->showMessage(QStringLiteral("Original .sav import failed: %1").arg(imported.error));
    return false;
  }

  QString savedId, saveErr;
  if (!mnm::shell::savePureNativeCampaignWithMnmcamp(options_.saveDir, imported.suggestedSaveId,
                                                     imported.state, imported.encodedMnmcamp,
                                                     &savedId, &saveErr)) {
    if (error)
      *error = saveErr;
    statusBar()->showMessage(QStringLiteral("Failed to save imported campaign: %1").arg(saveErr));
    return false;
  }

  teardownActiveBattle();
  state_ = imported.state;
  nativeOptions_.difficulty = std::clamp(state_.defaultDifficulty, 0, 3);
  QString openErr;
  if (!openRealmViewer(&openErr)) {
    if (error)
      *error = openErr;
    statusBar()->showMessage(
        QStringLiteral("Imported '%1', but failed to open Realm Viewer: %2").arg(savedId, openErr));
    return false;
  }
  statusBar()->showMessage(QStringLiteral("Imported '%1' • %2").arg(savedId, imported.summary));
  return true;
}

bool PureNativeCampaignWindow::importOriginalSaveAndResumeBattle(
    const std::filesystem::path &savPath, QString *error) {
  if (error)
    error->clear();
  const auto imported = mnm::shell::importOriginalCampaignSaveFile(savPath, regions_, true);
  if (imported.status != mnm::shell::OriginalSaveImportStatus::Ok) {
    if (error)
      *error = imported.error;
    statusBar()->showMessage(QStringLiteral("Original .sav import failed: %1").arg(imported.error));
    return false;
  }
  if (!imported.hasResumableBattle || !imported.decodedCampaign.has_value() ||
      !imported.decodedWorld.has_value()) {
    if (error)
      *error = QStringLiteral("Original save does not contain a complete resumable 0x17 battle world.");
    statusBar()->showMessage(*error);
    return false;
  }

  QString savedId, saveErr;
  if (!mnm::shell::savePureNativeCampaignWithMnmcamp(options_.saveDir, imported.suggestedSaveId,
                                                     imported.state, imported.encodedMnmcamp,
                                                     &savedId, &saveErr)) {
    if (error)
      *error = saveErr;
    statusBar()->showMessage(QStringLiteral("Failed to save imported campaign: %1").arg(saveErr));
    return false;
  }

  mnm::encounter::CampaignMissionSession::OriginalBattleImportReport battleReport;
  mnm::game::Bytes cpBytes;
  try {
    mnm::encounter::InstalledMissionLoadOptions opts;
    opts.autoCompleteDialogue = false;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.sp1Balance = nativeOptions_.sp1Balance;
    cpBytes = mnm::encounter::importOriginalBattleCheckpoint(
        options_.assetsRoot, *imported.decodedCampaign, *imported.decodedWorld, opts,
        &battleReport);
  } catch (const std::exception &e) {
    if (error)
      *error = QStringLiteral("Failed to convert PE32 battle world into native checkpoint: %1")
                   .arg(QString::fromUtf8(e.what()));
    statusBar()->showMessage(*error);
    return false;
  }

  std::error_code dirEc;
  std::filesystem::create_directories(checkpointsDir(), dirEc);
  const std::filesystem::path cpPath =
      checkpointsDir() / (savedId.toStdString() + "-battle.mnm");
  try {
    (void)mnm::encounter::writeMissionCheckpointFile(cpPath, cpBytes);
  } catch (const std::exception &e) {
    if (error)
      *error = QStringLiteral("Failed to persist converted battle checkpoint: %1")
                   .arg(QString::fromUtf8(e.what()));
    statusBar()->showMessage(*error);
    return false;
  }

  teardownActiveBattle();
  state_ = imported.state;
  nativeOptions_.difficulty = std::clamp(state_.defaultDifficulty, 0, 3);
  lastSavedCheckpointPath_ = cpPath;

  QString resumeErr;
  if (!resumeCheckpoint(cpPath, &resumeErr)) {
    if (error)
      *error = resumeErr;
    statusBar()->showMessage(
        QStringLiteral("Imported '%1', but failed to launch resumed battle: %2")
            .arg(savedId, resumeErr));
    return false;
  }
  statusBar()->showMessage(
      QStringLiteral("Resumed original .sav battle '%1' (%2 Region %3 • %4 wizard(s), %5 creature(s), HP %6/%7, %8 obj(s), %9 portal(s), %10 inv, %11 evt(s))")
          .arg(savedId, QString::fromStdString(battleReport.realm))
          .arg(battleReport.regionId)
          .arg(battleReport.restoredWizards)
          .arg(battleReport.restoredCreatures)
          .arg(battleReport.playerHealth)
          .arg(battleReport.playerMaxHealth)
          .arg(battleReport.restoredWorldObjects)
          .arg(battleReport.restoredPortals)
          .arg(battleReport.restoredInventoryItems)
          .arg(battleReport.restoredCompletedEvents));
  return true;
}
