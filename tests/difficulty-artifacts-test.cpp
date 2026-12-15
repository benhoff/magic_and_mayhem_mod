#include "../game/simulation/difficulty_artifacts.hpp"
#include "../game/simulation/grimoire_research.hpp"
#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testDifficultyModifiers() {
    using D = mnm::game::CampaignDifficulty;
    const auto d0 = mnm::game::difficultyModifiers(D::initiate);
    const auto d1 = mnm::game::difficultyModifiers(D::apprentice);
    const auto d2 = mnm::game::difficultyModifiers(D::adept);
    const auto d3 = mnm::game::difficultyModifiers(D::wizard);

    require(d0.enemyDamagePct < d1.enemyDamagePct && d1.enemyDamagePct < d2.enemyDamagePct &&
                d2.enemyDamagePct < d3.enemyDamagePct,
            "enemy damage scales strictly monotonically with difficulty");
    require(d0.enemyManaRegenPct < d1.enemyManaRegenPct &&
                d1.enemyManaRegenPct < d2.enemyManaRegenPct &&
                d2.enemyManaRegenPct < d3.enemyManaRegenPct,
            "enemy mana regen scales strictly monotonically with difficulty");
    require(d0.enemyAiCadencePct < d1.enemyAiCadencePct &&
                d1.enemyAiCadencePct < d2.enemyAiCadencePct &&
                d2.enemyAiCadencePct < d3.enemyAiCadencePct,
            "enemy AI cadence scales strictly monotonically with difficulty");
    require(d0.playerXpMultiplierPct < d1.playerXpMultiplierPct &&
                d1.playerXpMultiplierPct < d2.playerXpMultiplierPct &&
                d2.playerXpMultiplierPct < d3.playerXpMultiplierPct,
            "player XP multiplier scales monotonically with difficulty");

    // Out-of-range raw difficulty clamps cleanly to Wizard.
    require(mnm::game::clampCampaignDifficulty(99u) == D::wizard &&
                mnm::game::difficultyModifiers(99u).level == D::wizard,
            "out-of-range difficulty clamps to Wizard");
    require(mnm::game::scaleByPercent(200, 130) == 260 &&
                mnm::game::scaleByPercent(100, 85) == 85 &&
                mnm::game::scaleByPercent(-10, 120) == 0,
            "scaleByPercent deterministic rounding & non-negative clamping");
    require(mnm::game::scaleExperienceReward(40, D::initiate) == 40 &&
                mnm::game::scaleExperienceReward(40, D::apprentice) == 50 &&
                mnm::game::scaleExperienceReward(40, D::adept) == 60 &&
                mnm::game::scaleExperienceReward(40, D::wizard) == 80,
            "scaleExperienceReward matches tier multipliers");
}

void testArtifactActivationTickAndModifiers() {
    const auto catalog = mnm::game::canonicalInstalledArtifactCatalog();
    require(catalog.artifacts.size() == 123u, "canonical catalog has 123 objects");
    require(catalog.byCategory(mnm::game::ArtifactCategory::foodAndDrink).size() == 7u,
            "7 food & drink entries (0..6)");
    require(catalog.byCategory(mnm::game::ArtifactCategory::questRelic).size() == 3u,
            "3 quest relics (Grail, Golden Fleece, Emerald Tablet)");

    auto prog = mnm::game::CampaignProgression::startNew();
    std::vector<mnm::game::ActiveArtifactEffect> active;

    // 1. Mana Sprite (19): wizard-only pickup (+30 mana).
    const auto* manaSprite = catalog.find(19u);
    require(manaSprite != nullptr, "Mana Sprite found");
    const auto creatureMana = mnm::game::activateArtifact(*manaSprite, /*isWizard=*/false, active, &prog);
    require(!creatureMana.applied, "creature cannot use wizard-only Mana Sprite");
    const auto wizMana = mnm::game::activateArtifact(*manaSprite, /*isWizard=*/true, active, &prog);
    require(wizMana.applied && wizMana.manaDelta == 30 && wizMana.unlockedGrimoire,
            "wizard gains +30 mana and unlocks Ch7 Grimoire entry for Mana Sprite");

    // 2. Food (0 = Apple, +25 HP) usable by creature.
    const auto foodRes = mnm::game::activateArtifact(*catalog.find(0u), false, active, &prog);
    require(foodRes.applied && foodRes.healthDelta == 25, "Apple heals +25 HP");

    // 3. Timed buffs: Gauntlet of Might (7), Cloak of Invisibility (8), Seven League Boots (26),
    //    Amulet of Protection (21), Salamander's Skin (24), Talisman of Spite (22).
    const auto gRes = mnm::game::activateArtifact(*catalog.find(7u), false, active, &prog);
    require(gRes.applied && gRes.timedEffect && gRes.timedEffect->remainingTicks == 1200u,
            "Gauntlet activates 1200-tick buff");
    require(mnm::game::activateArtifact(*catalog.find(8u), false, active, &prog).applied,
            "Cloak activates invisibility");
    require(mnm::game::activateArtifact(*catalog.find(26u), false, active, &prog).applied,
            "Seven League Boots activates speed buff");
    require(mnm::game::activateArtifact(*catalog.find(21u), false, active, &prog).applied,
            "Amulet of Protection activates MR buff");
    require(mnm::game::activateArtifact(*catalog.find(24u), false, active, &prog).applied,
            "Salamander's Skin activates fire immunity + MR buff");
    require(mnm::game::activateArtifact(*catalog.find(22u), false, active, &prog).applied,
            "Talisman of Spite activates damage reflection");

    // Evaluate combined modifiers for player vs enemy on Wizard difficulty.
    const auto playerMods = mnm::game::evaluateUnitModifiers(
        active, catalog, mnm::game::CampaignDifficulty::wizard, /*isEnemy=*/false);
    require(playerMods.meleeDamagePct == 150 && playerMods.speedPct == 150 &&
                playerMods.bonusMagicResist == 55 && playerMods.reflectedDamage == 8 &&
                playerMods.invisible && playerMods.fireImmune,
            "player artifact modifiers stacked accurately");

    const auto enemyMods = mnm::game::evaluateUnitModifiers(
        active, catalog, mnm::game::CampaignDifficulty::wizard, /*isEnemy=*/true);
    require(enemyMods.meleeDamagePct == 180,
            "enemy Wizard difficulty (130%) + Gauntlet (+50%) == 180% melee");

    // Tick 600 ticks -> Talisman of Spite (600) expires; 1200-tick buffs have 600 remaining.
    const std::size_t expired1 = mnm::game::tickActiveArtifactEffects(active, 600u);
    require(expired1 == 1u && active.size() == 5u, "Talisman of Spite expired at tick 600");
    // Re-activating Gauntlet refreshes its timer back to 1200 without duplicating entries.
    require(mnm::game::activateArtifact(*catalog.find(7u), false, active, &prog).applied,
            "re-activating Gauntlet refreshes duration");
    require(active.size() == 5u, "re-activating Gauntlet does not duplicate active entry");
    const std::size_t expired2 = mnm::game::tickActiveArtifactEffects(active, 600u);
    require(expired2 == 4u && active.size() == 1u && active[0].objectId == 7u &&
                active[0].remainingTicks == 600u,
            "only refreshed Gauntlet remains after 1200 ticks");

    // 4. Area effects: Thor's Hammer (10) & Holy Water (18).
    const auto hammer = mnm::game::activateArtifact(*catalog.find(10u), false, active, &prog);
    require(hammer.applied && hammer.areaDamage == 29 && hammer.areaRadius == 20 &&
                !hammer.damagesUndeadOnly,
            "Thor's Hammer area damage matched");
    const auto holy = mnm::game::activateArtifact(*catalog.find(18u), false, active, &prog);
    require(holy.applied && holy.areaDamage == 100 && holy.damagesUndeadOnly,
            "Holy Water undead-only damage matched");

    // 5. Campaign relic settlement + MNMCAMP v6 cold round-trip summary.
    mnm::game::CampaignMissionSettlement settle;
    settle.realmIndex = 0;
    settle.localRegionId = 1;
    settle.difficulty = 2;
    settle.victory = true;
    settle.attemptToken = 77;
    settle.experienceEarned = 100;
    settle.gainedItems = {120, 121, 122}; // Grail, Golden Fleece, Emerald Tablet
    require(prog.settleMission(settle).applied, "settled mission with 3 quest relics");

    const auto bytes = prog.exportBytes();
    const auto restored = mnm::game::CampaignProgression::importBytes(bytes);
    const auto summary = mnm::game::summarizeCampaignArtifacts(restored, catalog);
    require(summary.hasGrail && summary.hasGoldenFleece && summary.hasEmeraldTablet,
            "all 3 quest relics survived MNMCAMP v6 round-trip");
    require(summary.grimoireChapter7Discovered >= 10u,
            "Chapter 7 Grimoire discoveries persisted across MNMCAMP v6 round-trip");
}

} // namespace

int main() try {
    testDifficultyModifiers();
    testArtifactActivationTickAndModifiers();
    std::cout << "difficulty-artifacts-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "difficulty-artifacts-test failed: " << e.what() << '\n';
    return 1;
}
