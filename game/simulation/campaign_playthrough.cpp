#include "campaign_playthrough.hpp"
#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

namespace mnm::game {

namespace {

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb))
            return false;
    }
    return true;
}

ScenarioActorState* findMutableActor(ScenarioWorldView& world, std::string_view name) {
    for (auto& actor : world.actors) {
        if (equalsIgnoreCase(actor.name, name))
            return &actor;
    }
    return nullptr;
}

void pushUniqueSorted(std::vector<std::uint32_t>& out, std::uint32_t value) {
    if (std::find(out.begin(), out.end(), value) == out.end())
        out.push_back(value);
}

void pushUniqueInt(std::vector<std::int32_t>& out, std::int32_t value) {
    if (std::find(out.begin(), out.end(), value) == out.end())
        out.push_back(value);
}

} // namespace

bool MissionPlaythroughReport::hasCompletedEvent(std::uint32_t eventId) const {
    return std::binary_search(completedEventIds.begin(), completedEventIds.end(), eventId);
}

bool MissionPlaythroughReport::hasFiredEvent(std::uint32_t eventId) const {
    return std::binary_search(firedEventIds.begin(), firedEventIds.end(), eventId);
}

CampaignPlaythroughSession::CampaignPlaythroughSession(CampaignProgression progression,
                                                       assets::SpellRecipeCatalog recipes,
                                                       ArtifactCatalog artifacts)
    : progression_(std::move(progression)),
      recipes_(std::move(recipes)),
      artifacts_(std::move(artifacts)),
      nextAttemptToken_(progression_.transition() + 1u) {}

CampaignPlaythroughSession CampaignPlaythroughSession::startNew(
    std::array<RealmTopology, 3> topology,
    CampaignWizardProfile starter,
    CampaignDifficulty difficulty,
    assets::SpellRecipeCatalog recipes,
    ArtifactCatalog artifacts,
    CampaignIdentity identity) {
    auto prog = CampaignProgression::startNew(
        std::move(topology), std::move(starter), static_cast<std::uint32_t>(difficulty),
        std::move(identity));
    return CampaignPlaythroughSession(std::move(prog), std::move(recipes), std::move(artifacts));
}

CampaignPlaythroughSession CampaignPlaythroughSession::fromProgression(
    CampaignProgression progression,
    assets::SpellRecipeCatalog recipes,
    ArtifactCatalog artifacts) {
    return CampaignPlaythroughSession(
        std::move(progression), std::move(recipes), std::move(artifacts));
}

MissionPlaythroughReport CampaignPlaythroughSession::runMission(
    const PlaythroughMissionInput& input) {
    if (!progression_.canEnterRegion(input.realmIndex, input.localRegionId)) {
        throw std::invalid_argument("CampaignPlaythroughSession::runMission: region not enterable");
    }

    const auto* node = progression_.realm(input.realmIndex).findRegion(input.localRegionId);
    if (!node || !node->globalId.has_value()) {
        throw std::invalid_argument("CampaignPlaythroughSession::runMission: non-playable region");
    }

    const CampaignDifficulty diff = clampCampaignDifficulty(progression_.difficulty());
    MissionPlaythroughReport report;
    report.realmIndex = input.realmIndex;
    report.localRegionId = input.localRegionId;
    report.globalRegionId = *node->globalId;
    report.regionName = node->name;
    report.difficulty = diff;
    report.scriptEventCount = input.script.events.size();

    ScenarioRunnerConfig cfg;
    cfg.difficulty = static_cast<std::int32_t>(diff);
    cfg.autoCompleteDialogue = input.autoCompleteDialogue;

    ScenarioRunner runner(input.script, input.areas, input.diplomacy, cfg);
    std::optional<ScenarioRunner> shadowRunner;

    ScenarioWorldView world;
    world.completedRegions = progression_.completedGlobalRegions();
    world.playerAlignment = progression_.playerAlignmentLabel();

    ScenarioActorState player;
    player.name = progression_.playerName();
    player.army = progression_.playerName();
    player.speciesId = 0;
    player.isWizard = true;
    player.position = Point{10, 10, 1};
    player.health = progression_.maxHealth();
    player.maxHealth = progression_.maxHealth();
    player.mana = progression_.maxMana();
    player.maxMana = progression_.maxMana();
    player.discovered = true;
    world.actors.push_back(std::move(player));

    std::vector<ActiveArtifactEffect> activeEffects;
    std::vector<std::uint32_t> observedSpecies;
    std::vector<std::uint32_t> observedSpells;
    std::vector<std::uint32_t> observedArtifacts;

    const std::uint32_t totalTicks = std::max<std::uint32_t>(1u, input.totalTicks);
    const std::uint32_t snapTick =
        (input.snapshotRoundTripTick > 0u && input.snapshotRoundTripTick < totalTicks)
            ? input.snapshotRoundTripTick
            : 0u;

    auto applyStepDirective = [&](const PlaythroughMissionStep& step) {
        const std::string targetName =
            step.actorName.empty() ? progression_.playerName() : step.actorName;
        ScenarioActorState* actor = findMutableActor(world, targetName);
        if (!actor && step.ensureActorPresent) {
            ScenarioActorState spawned;
            spawned.name = targetName;
            spawned.army = step.spawnArmy.empty() ? targetName : step.spawnArmy;
            spawned.isWizard = step.spawnWizard;
            spawned.speciesId = step.spawnSpeciesId;
            spawned.position = Point{20, 20, 1};
            spawned.discovered = true;
            world.actors.push_back(std::move(spawned));
            actor = &world.actors.back();
        }
        if (actor) {
            if (!step.moveToArea.empty()) {
                if (const auto center = input.areas.centerOf(step.moveToArea))
                    actor->position = *center;
            }
            if (step.moveToPoint)
                actor->position = *step.moveToPoint;
            if (!step.moveNearActor.empty()) {
                if (const auto* other = world.findActor(step.moveNearActor)) {
                    actor->position = Point{other->position.x + 1, other->position.y, other->position.z};
                }
            }
            if (step.setStatus)
                actor->status = *step.setStatus;
            if (step.setDiscovered)
                actor->discovered = *step.setDiscovered;
            if (step.giveArtefact) {
                if (std::find(actor->artefacts.begin(), actor->artefacts.end(), *step.giveArtefact) ==
                    actor->artefacts.end()) {
                    actor->artefacts.push_back(*step.giveArtefact);
                }
                if (*step.giveArtefact >= 1 && *step.giveArtefact <= 122)
                    pushUniqueSorted(observedArtifacts, static_cast<std::uint32_t>(*step.giveArtefact));
            }
        }
        if (step.dropArtefactAtArea) {
            const auto& [artId, areaName] = *step.dropArtefactAtArea;
            if (const auto center = input.areas.centerOf(areaName))
                world.groundArtefacts.push_back({artId, *center});
        }
        if (step.markChangedLocation)
            world.changedLocations.insert(*step.markChangedLocation);
        if (step.interfaceCommand)
            world.observedInterfaceCommands.insert(*step.interfaceCommand);
        if (step.selectedCreatureType)
            world.selectedCreatureType = *step.selectedCreatureType;
        if (step.activateArtifactId) {
            if (const auto* spec = artifacts_.find(*step.activateArtifactId)) {
                const auto res = activateArtifact(
                    *spec, step.activateAsWizard, activeEffects, &progression_);
                if (res.applied) {
                    ++report.artifactsActivated;
                    if (*step.activateArtifactId >= 1u && *step.activateArtifactId <= 122u)
                        pushUniqueSorted(observedArtifacts, *step.activateArtifactId);
                }
            }
        }
    };

    for (std::uint32_t tick = 1; tick <= totalTicks; ++tick) {
        for (const auto& step : input.steps) {
            if (step.atTick == tick)
                applyStepDirective(step);
        }

        const auto actions = runner.step(world);
        report.totalActionsFired += actions.size();

        if (shadowRunner) {
            const auto shadowActions = shadowRunner->step(world);
            if (shadowActions.size() != actions.size()) {
                throw std::runtime_error(
                    "CampaignPlaythroughSession: MNMSCR01 v2 cold-resumed runner diverged in action count");
            }
            for (std::size_t i = 0; i < actions.size(); ++i) {
                if (actions[i].eventId != shadowActions[i].eventId ||
                    actions[i].type != shadowActions[i].type) {
                    throw std::runtime_error(
                        "CampaignPlaythroughSession: MNMSCR01 v2 cold-resumed runner diverged in action identity");
                }
            }
        }

        for (const auto& act : actions) {
            if (const auto* dep = std::get_if<ScenarioDeploymentAction>(&act.payload)) {
                if (dep->creatureType && *dep->creatureType >= 1 && *dep->creatureType <= 23)
                    pushUniqueSorted(observedSpecies, static_cast<std::uint32_t>(*dep->creatureType));
                if (dep->deployedArtefact && *dep->deployedArtefact >= 1 && *dep->deployedArtefact <= 122)
                    pushUniqueSorted(observedArtifacts, static_cast<std::uint32_t>(*dep->deployedArtefact));
                for (std::int32_t art : dep->artefacts) {
                    if (art >= 1 && art <= 122)
                        pushUniqueSorted(observedArtifacts, static_cast<std::uint32_t>(art));
                }
                if (!dep->characterName.empty() && !world.findActor(dep->characterName)) {
                    ScenarioActorState spawned;
                    spawned.name = dep->characterName;
                    spawned.army = dep->army.empty() ? dep->characterName : dep->army;
                    spawned.speciesId = dep->creatureType.value_or(0);
                    spawned.isWizard = dep->wizard;
                    spawned.position = dep->resolvedLocation.value_or(Point{15, 15, 1});
                    spawned.health = dep->initialHealth.value_or(100);
                    spawned.maxHealth = std::max(100, spawned.health);
                    spawned.mana = dep->initialMana.value_or(50);
                    spawned.maxMana = std::max(50, spawned.mana);
                    spawned.artefacts = dep->artefacts;
                    spawned.discovered = true;
                    world.actors.push_back(std::move(spawned));
                }
            } else if (const auto* trap = std::get_if<ScenarioTrapAction>(&act.payload)) {
                if (trap->trapSpell && *trap->trapSpell >= 1 && *trap->trapSpell <= 103)
                    pushUniqueSorted(observedSpells, static_cast<std::uint32_t>(*trap->trapSpell));
            } else if (const auto* cmd = std::get_if<ScenarioCommandAction>(&act.payload)) {
                if (cmd->spellToCast && *cmd->spellToCast >= 1 && *cmd->spellToCast <= 103)
                    pushUniqueSorted(observedSpells, static_cast<std::uint32_t>(*cmd->spellToCast));
            }
        }

        report.artifactEffectsExpired += tickActiveArtifactEffects(activeEffects, 1u);

        if (snapTick > 0u && tick == snapTick) {
            const Bytes snapBytes = runner.exportSnapshot();
            report.scenarioSnapshotBytes = snapBytes.size();
            shadowRunner.emplace(input.script, input.areas, input.diplomacy, cfg);
            shadowRunner->importSnapshot(snapBytes);
            if (shadowRunner->exportSnapshot() != snapBytes) {
                throw std::runtime_error(
                    "CampaignPlaythroughSession: MNMSCR01 v2 snapshot did not re-encode byte-identically");
            }
        }
    }

    if (shadowRunner) {
        const Bytes liveFinal = runner.exportSnapshot();
        const Bytes coldFinal = shadowRunner->exportSnapshot();
        if (liveFinal != coldFinal) {
            throw std::runtime_error(
                "CampaignPlaythroughSession: post-resume MNMSCR01 v2 snapshots diverged");
        }
        report.scenarioSnapshotVerified = true;
    }

    report.ticksExecuted = totalTicks;
    report.completedEventCount = runner.completedEventCount();
    report.portalsOpened = runner.openedPortals().size();
    report.rawScriptExperience = runner.totalExperiencePoints();
    report.scriptGainedItems = runner.gainedItems();
    for (const auto& ev : input.script.events) {
        if (runner.isCompleted(ev.id))
            report.completedEventIds.push_back(ev.id);
        if (runner.actionsExecuted(ev.id) > 0u)
            report.firedEventIds.push_back(ev.id);
    }
    std::sort(report.completedEventIds.begin(), report.completedEventIds.end());
    std::sort(report.firedEventIds.begin(), report.firedEventIds.end());

    // Evaluate enemy difficulty + active artifact combat modifiers for reporting.
    report.enemyDifficultyModifiers =
        evaluateUnitModifiers(activeEffects, artifacts_, diff, /*isEnemy=*/true);

    const std::uint64_t rawPositiveXp =
        (report.rawScriptExperience > 0 ? static_cast<std::uint64_t>(report.rawScriptExperience) : 0u) +
        input.bonusBaseExperience;
    if (input.usePe32ProgressionRules) {
        progression_.setUpgradePricingMode(UpgradePricingMode::pe32CharacterScreen);
        report.scaledExperienceAwarded =
            input.victory ? pe32SpendableExperienceReward(rawPositiveXp) : 0u;
    } else {
        report.scaledExperienceAwarded =
            input.victory ? scaleExperienceReward(rawPositiveXp, diff) : 0u;
    }

    std::vector<std::int32_t> mergedItems = report.scriptGainedItems;
    for (std::int32_t item : input.extraGainedItems)
        pushUniqueInt(mergedItems, item);

    const std::uint64_t token =
        input.attemptToken != 0 ? input.attemptToken : nextAttemptToken_++;
    if (token >= nextAttemptToken_)
        nextAttemptToken_ = token + 1u;

    CampaignMissionSettlement settlement;
    settlement.realmIndex = input.realmIndex;
    settlement.localRegionId = input.localRegionId;
    settlement.difficulty = static_cast<std::uint32_t>(diff);
    settlement.victory = input.victory;
    settlement.attemptToken = token;
    settlement.experienceEarned = report.scaledExperienceAwarded;
    settlement.maxRegionExperience =
        input.maxRegionBaseExperience > 0 ? input.maxRegionBaseExperience : rawPositiveXp;
    settlement.gainedItems = std::move(mergedItems);
    settlement.unlockedSpells = input.extraUnlockedSpells;
    settlement.alignmentDelta = input.alignmentDelta;

    report.settlement = progression_.settleMission(settlement);
    report.campaignRating = progression_.campaignRatingSummary();
    report.wizardLevel = progression_.wizardLevel();

    std::sort(observedSpecies.begin(), observedSpecies.end());
    std::sort(observedSpells.begin(), observedSpells.end());
    std::sort(observedArtifacts.begin(), observedArtifacts.end());
    (void)progression_.recordBattleObservations(observedSpecies, observedSpells, observedArtifacts);
    report.observedSpecies = std::move(observedSpecies);
    report.observedSpells = std::move(observedSpells);
    report.observedArtifacts = std::move(observedArtifacts);

    if (input.autoEquipAndResearch && report.settlement.applied && input.victory) {
        while (equipNextAvailableIngredient()) {
        }
        (void)syncEquippedTalismanRecipes(progression_, recipes_);
        const SpellDiscoveryMode discoveryMode = input.usePe32ProgressionRules
                                                     ? SpellDiscoveryMode::pe32FreePortmanteau
                                                     : SpellDiscoveryMode::nativeXpResearch;
        report.researchedSpells =
            researchAffordableSpells(input.maxSpellsToResearch, discoveryMode);
    }

    if (input.autoAdvanceRealmOnConquest && report.settlement.realmConquered &&
        progression_.canAdvanceToNextRealm()) {
        report.advancedToNextRealm = progression_.advanceToNextRealm();
    }

    if (input.verifyCampaignRoundTrip) {
        report.campaignSnapshotVerified =
            verifyColdCampaignRoundTrip(&report.campaignSnapshotBytes);
    }

    history_.push_back(report);
    return report;
}

bool CampaignPlaythroughSession::equipNextAvailableIngredient() {
    const auto& sb = progression_.spellbook();
    if (sb.shelfIngredients.empty())
        return false;
    const std::uint32_t nextIng = sb.shelfIngredients.front();
    for (std::uint32_t align = 0; align < 3u; ++align) {
        const std::uint32_t limit = sb.talismanCounts[align];
        for (std::uint32_t slot = 0; slot < limit; ++slot) {
            const bool occupied = std::any_of(
                sb.equippedTalismans.begin(), sb.equippedTalismans.end(),
                [&](const CampaignTalismanSlot& s) {
                    return s.alignment == align && s.slot == slot;
                });
            if (!occupied)
                return progression_.equipIngredient(align, slot, nextIng);
        }
    }
    return false;
}

std::vector<std::uint32_t> CampaignPlaythroughSession::researchAffordableSpells(
    std::size_t maxSpells,
    SpellDiscoveryMode discoveryMode) {
    std::vector<std::uint32_t> researched;
    for (std::size_t i = 0; i < maxSpells; ++i) {
        const auto candidates = listSpellResearchCandidates(progression_, recipes_, discoveryMode);
        const auto it = std::find_if(
            candidates.begin(), candidates.end(),
            [](const SpellResearchCandidate& c) { return c.canResearch; });
        if (it == candidates.end())
            break;
        const auto receipt = researchSpell(progression_, it->spellId, recipes_, discoveryMode);
        if (!receipt.researched)
            break;
        researched.push_back(receipt.spellId);
    }
    return researched;
}

bool CampaignPlaythroughSession::verifyColdCampaignRoundTrip(std::size_t* outByteSize) {
    const Bytes exported = progression_.exportBytes();
    if (outByteSize)
        *outByteSize = exported.size();
    const CampaignState decoded = decodeCampaign(exported);
    (void)decoded;

    const UpgradePricingMode savedPricingMode = progression_.upgradePricingMode();
    const Pe32CampaignRating savedRating = progression_.campaignRating();
    std::array<RealmTopology, 3> topo = {
        progression_.realm(0),
        progression_.realm(1),
        progression_.realm(2),
    };
    CampaignProgression reloaded = CampaignProgression::importBytes(exported, std::move(topo));
    if (reloaded.exportBytes() != exported) {
        throw std::runtime_error(
            "CampaignPlaythroughSession: MNMCAMP v6 did not re-encode byte-identically");
    }
    reloaded.setUpgradePricingMode(savedPricingMode);
    reloaded.setCampaignRating(savedRating);
    progression_ = std::move(reloaded);
    if (progression_.transition() >= nextAttemptToken_)
        nextAttemptToken_ = progression_.transition() + 1u;
    return true;
}

GrimoireKnowledgeBook CampaignPlaythroughSession::grimoireBook() const {
    return GrimoireKnowledgeBook::fromEntries(progression_.spellbook().grimoire);
}

CampaignArtifactSummary CampaignPlaythroughSession::artifactSummary() const {
    return summarizeCampaignArtifacts(progression_, artifacts_);
}

DifficultyModifiers CampaignPlaythroughSession::activeDifficultyModifiers() const {
    return difficultyModifiers(progression_.difficulty());
}

} // namespace mnm::game
