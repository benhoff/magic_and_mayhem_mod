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

void testPe32ObjectLoaderClampsAndHelpers() {
    // Exact Chaos.exe 0x005448b5..0x00544cbc atoi truncation & clamps.
    require(mnm::game::clampPe32ObjectData1(1200.0) == 1000, "Data1 1200 clamps to 1000");
    require(mnm::game::clampPe32ObjectData1(-1.0) == 0, "Data1 -1 clamps to 0");
    require(mnm::game::clampPe32ObjectData1(15.6666666666667) == 15,
            "Data1 float truncates toward zero like atoi (not llround)");
    require(mnm::game::clampPe32ObjectData2(1500.0) == 1000, "Data2 clamps to 1000");
    require(mnm::game::clampPe32ObjectData3(150.0) == 100, "Data3 clamps to 100");
    require(mnm::game::clampPe32ObjectData4(0.0) == 1u &&
                mnm::game::clampPe32ObjectData4(9.0) == 6u,
            "Data4 clamps to [1, 6]");
    require(mnm::game::clampPe32ObjectOccurrence(0) == 1 &&
                mnm::game::clampPe32ObjectAnimNum(0) == 1 &&
                mnm::game::clampPe32ObjectWeighting(0) == 0,
            "Occurrence/AnimNum/Weighting clamps match loader");

    // Food pickup heal: Data1 * 4 for {0..4, 6}; object 5 excluded.
    require(mnm::game::pe32FoodPickupHealHp(0u, 25) == 100 &&
                mnm::game::pe32FoodPickupHealHp(6u, 50) == 200 &&
                mnm::game::pe32FoodPickupHealHp(5u, 5) == 0,
            "Food pickup heals Data1 * 4 HP and excludes object 5");

    // Summoning Statues 28..49 + 58 -> species 1..23.
    require(mnm::game::pe32SummonStatueSpeciesId(28u) == std::optional<std::uint32_t>{1u} &&
                mnm::game::pe32SummonStatueSpeciesId(49u) == std::optional<std::uint32_t>{22u} &&
                mnm::game::pe32SummonStatueSpeciesId(58u) == std::optional<std::uint32_t>{23u} &&
                !mnm::game::pe32SummonStatueSpeciesId(50u).has_value(),
            "Summoning Statue species mapping covers 28..49 and 58");

    // Creature Effigies 62..84 -> species 1..23.
    require(mnm::game::pe32EffigyTargetSpeciesId(62u) == std::optional<std::uint32_t>{1u} &&
                mnm::game::pe32EffigyTargetSpeciesId(84u) == std::optional<std::uint32_t>{23u} &&
                !mnm::game::pe32EffigyTargetSpeciesId(61u).has_value() &&
                !mnm::game::pe32EffigyTargetSpeciesId(85u).has_value(),
            "Creature Effigy species mapping covers 62..84");

    // Combat/magic artifact formulas.
    require(mnm::game::pe32ApplyArtifactOutgoingMelee(25, true) == 100 &&
                mnm::game::pe32ApplyArtifactOutgoingMelee(25, false) == 25,
            "Gauntlet of Might 4x outgoing melee");
    require(mnm::game::pe32ApplyArtifactIncomingDamage(100, false, true) == 25 &&
                mnm::game::pe32ApplyArtifactIncomingDamage(100, true, false) == 0 &&
                mnm::game::pe32ApplyArtifactIncomingDamage(100, true, true) == 0,
            "Amulet 100% damage invulnerability & Gauntlet /4 incoming damage");
    require(mnm::game::pe32SyrinxPipesCharmChancePct(80, 0) == 100 &&
                mnm::game::pe32SyrinxPipesCharmChancePct(80, 80) == 50 &&
                mnm::game::pe32SyrinxPipesCharmChancePct(80, 20) == 80,
            "Syrinx Pipes hyperbolic charm threshold");
    require(mnm::game::pe32UnlocksLockedChest(16u) &&
                mnm::game::pe32UnlocksLockedChest(52u) &&
                !mnm::game::pe32UnlocksLockedChest(51u),
            "Locked chests unlock with Hand of Glory (16) or Chest Key (52)");
    require(mnm::game::pe32DirectTriggerSupported(8u) &&
                mnm::game::pe32DirectTriggerSupported(9u) &&
                mnm::game::pe32DirectTriggerSupported(11u) &&
                mnm::game::pe32DirectTriggerSupported(12u) &&
                mnm::game::pe32DirectTriggerSupported(26u) &&
                mnm::game::pe32DirectTriggerSupported(27u) &&
                mnm::game::pe32DirectTriggerSupported(60u) &&
                !mnm::game::pe32DirectTriggerSupported(10u),
            "Switch 4 direct trigger set matches {8,9,11,12,26,27,60}");
}

void testArtifactActivationTickAndModifiers() {
    const auto catalog = mnm::game::canonicalInstalledArtifactCatalog();
    require(catalog.artifacts.size() == 123u, "canonical catalog has 123 objects");
    require(catalog.byCategory(mnm::game::ArtifactCategory::foodAndDrink).size() == 6u,
            "6 food & drink entries ({0,1,2,3,4,6}; 5 is unused)");
    require(catalog.byCategory(mnm::game::ArtifactCategory::summoningStatue).size() == 23u,
            "23 summoning statues (28..49 + 58)");
    require(catalog.byCategory(mnm::game::ArtifactCategory::scroll).size() == 4u,
            "4 scrolls (53..56)");
    require(catalog.byCategory(mnm::game::ArtifactCategory::effigy).size() == 23u,
            "23 creature effigies (62..84)");
    require(catalog.byCategory(mnm::game::ArtifactCategory::questRelic).size() == 3u,
            "3 quest relics (Grail, Golden Fleece, Emerald Tablet)");

    std::size_t wizardRelicPickups = 0;
    for (const auto& art : catalog.artifacts) {
        if (art.isWizardRelicPickup)
            ++wizardRelicPickups;
    }
    require(wizardRelicPickups == 26u, "26 Switch 1 campaign relic pickups (97..122)");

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

    // 2. Food (0 = Meat, Data1=25 -> +100 HP; 6 = Pie -> +200 HP; 5 = Unused refused).
    const auto foodRes = mnm::game::activateArtifact(*catalog.find(0u), false, active, &prog);
    require(foodRes.applied && foodRes.healthDelta == 100, "Meat heals +100 HP (Data1 * 4)");
    const auto pieRes = mnm::game::activateArtifact(*catalog.find(6u), false, active, &prog);
    require(pieRes.applied && pieRes.healthDelta == 200, "Pie heals +200 HP (Data1 * 4)");
    const auto unused5 = mnm::game::activateArtifact(*catalog.find(5u), false, active, &prog);
    require(!unused5.applied && unused5.healthDelta == 0, "Object 5 (Unused) is a no-op");

    // 3. Timed buffs (all 1200-tick buffs clamped to 1000 ticks by objects.cfg loader!):
    //    Gauntlet (7), Cloak (8), Glasses (15 -> 20 ticks), Hex Pendant (17),
    //    Amulet of Protection (21), Salamander Skin (24), Seven League Boots (26).
    const auto gRes = mnm::game::activateArtifact(*catalog.find(7u), false, active, &prog);
    require(gRes.applied && gRes.timedEffect && gRes.timedEffect->remainingTicks == 1000u,
            "Gauntlet activates clamped 1000-tick buff");
    require(mnm::game::activateArtifact(*catalog.find(8u), false, active, &prog).applied,
            "Cloak activates invisibility");
    const auto glassesRes = mnm::game::activateArtifact(*catalog.find(15u), false, active, &prog);
    require(glassesRes.applied && glassesRes.timedEffect &&
                glassesRes.timedEffect->remainingTicks == 20u,
            "Glasses of Vision sets +0x819 = Data1 = 20 ticks");
    require(mnm::game::activateArtifact(*catalog.find(17u), false, active, &prog).applied,
            "Hex Pendant activates spell immunity");
    require(mnm::game::activateArtifact(*catalog.find(21u), false, active, &prog).applied,
            "Amulet of Protection activates 100% damage invulnerability");
    require(mnm::game::activateArtifact(*catalog.find(24u), false, active, &prog).applied,
            "Salamander Skin activates fire immunity");
    require(mnm::game::activateArtifact(*catalog.find(26u), false, active, &prog).applied,
            "Seven League Boots activates haste");

    // Evaluate combined modifiers for player vs enemy on Wizard difficulty.
    const auto playerMods = mnm::game::evaluateUnitModifiers(
        active, catalog, mnm::game::CampaignDifficulty::wizard, /*isEnemy=*/false);
    require(playerMods.meleeDamagePct == 400 && playerMods.incomingDamageDivisor == 4 &&
                playerMods.speedPct == 150 && playerMods.bonusViewRange == 20 &&
                playerMods.invisible && playerMods.fireImmune &&
                playerMods.magicImmune && playerMods.damageImmune,
            "player PE32 artifact modifiers stacked accurately");

    const auto enemyMods = mnm::game::evaluateUnitModifiers(
        active, catalog, mnm::game::CampaignDifficulty::wizard, /*isEnemy=*/true);
    require(enemyMods.meleeDamagePct == 520 && enemyMods.incomingDamageDivisor == 4,
            "enemy Wizard difficulty (130%) * Gauntlet (4x) == 520% melee");

    // Tick 500 ticks -> Glasses (20) expires; six 1000-tick buffs have 500 remaining.
    const std::size_t expired1 = mnm::game::tickActiveArtifactEffects(active, 500u);
    require(expired1 == 1u && active.size() == 6u, "Glasses of Vision expired at tick 500");
    // Re-activating Gauntlet refreshes its timer back to 1000 without duplicating entries.
    require(mnm::game::activateArtifact(*catalog.find(7u), false, active, &prog).applied,
            "re-activating Gauntlet refreshes duration");
    require(active.size() == 6u, "re-activating Gauntlet does not duplicate active entry");
    const std::size_t expired2 = mnm::game::tickActiveArtifactEffects(active, 500u);
    require(expired2 == 5u && active.size() == 1u && active[0].objectId == 7u &&
                active[0].remainingTicks == 500u,
            "only refreshed Gauntlet remains after 1000 ticks");

    // 4. Instant / area / summon / effigy / buzzer artifacts.
    const auto hammer = mnm::game::activateArtifact(*catalog.find(10u), false, active, &prog);
    require(hammer.applied && hammer.areaDamage == 29 && hammer.areaRadius == 20 &&
                catalog.find(10u)->effectParam == 10 && !hammer.damagesUndeadOnly,
            "Thor's Hammer range=Data2=20, param=Data3=10 matched");
    const auto bell = mnm::game::activateArtifact(*catalog.find(11u), false, active, &prog);
    require(bell.applied && bell.areaRadius == 20 && bell.stunDurationTicks == 200u &&
                !bell.timedEffect.has_value(),
            "Campaniform Bell stuns within 20 tiles for 200 ticks");
    const auto teeth = mnm::game::activateArtifact(*catalog.find(12u), false, active, &prog);
    require(teeth.applied && teeth.summonSpeciesId == std::optional<std::uint32_t>{11u},
            "Dragon's Teeth summons Skeleton (species 11)");
    const auto drum = mnm::game::activateArtifact(*catalog.find(13u), false, active, &prog);
    require(drum.applied && drum.recalledFriendlies, "Drum of Convocation recalls friendlies");
    const auto skull = mnm::game::activateArtifact(*catalog.find(14u), false, active, &prog);
    require(!skull.applied && skull.playedErrorBuzzer, "Skull of Baaal plays error buzzer");
    const auto wishbone = mnm::game::activateArtifact(*catalog.find(20u), false, active, &prog);
    require(!wishbone.applied && wishbone.playedErrorBuzzer, "Golden Wishbone plays error buzzer");
    const auto holy = mnm::game::activateArtifact(*catalog.find(18u), false, active, &prog);
    require(holy.applied && holy.areaDamage == 100 && holy.damagesUndeadOnly,
            "Holy Water matched");
    const auto spite = mnm::game::activateArtifact(*catalog.find(22u), false, active, &prog);
    require(spite.applied && spite.castSpellId == std::optional<std::uint32_t>{71u} &&
                spite.maxProjectileTargets == 8u && spite.areaRadius == 8 &&
                !spite.timedEffect.has_value(),
            "Talisman of Spite casts SPELL_71 Fireball at up to 8 targets within 8 tiles");
    const auto pipes = mnm::game::activateArtifact(*catalog.find(27u), false, active, &prog);
    require(pipes.applied && pipes.areaRadius == 5 && pipes.charmStrength == 80 &&
                !pipes.timedEffect.has_value(),
            "Syrinx Pipes charms within 5 tiles with strength 80");
    const auto statue58 = mnm::game::activateArtifact(*catalog.find(58u), false, active, &prog);
    require(statue58.applied && statue58.summonSpeciesId == std::optional<std::uint32_t>{23u},
            "Object 58 summons Champion of Chaos (species 23)");
    const auto tangle = mnm::game::activateArtifact(*catalog.find(60u), false, active, &prog);
    require(tangle.applied && tangle.trapDurationTicks == 100u,
            "Tangle Seed places 100-tick Tangle Vine trap");
    const auto effigy62 = mnm::game::activateArtifact(*catalog.find(62u), false, active, &prog);
    require(effigy62.applied && effigy62.effigySpeciesId == std::optional<std::uint32_t>{1u} &&
                effigy62.areaDamage == 15,
            "Brownie Effigy (62) deals truncated atoi(15.666...) = 15 damage to species 1");
    const auto effigy84 = mnm::game::activateArtifact(*catalog.find(84u), false, active, &prog);
    require(effigy84.applied && effigy84.effigySpeciesId == std::optional<std::uint32_t>{23u} &&
                effigy84.areaDamage == 120,
            "Champion of Chaos Effigy (84) deals 120 damage to species 23");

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

void testPe32QuickBattleDeployArtefacts0x4eff00() {
    const auto catalog = mnm::game::canonicalInstalledArtifactCatalog();

    // Verify exact 0x004eff4c..0x004eff72 totalWeight across IDs 0..96 (< 0x61),
    // excluding IDs >= 97 and zero-weight entries (e.g. ID 5, 50, 58, 60).
    std::uint32_t rngState = 0x12345678u;
    auto nextRng = [&]() -> std::uint32_t {
        rngState = rngState * 1664525u + 1013904223u;
        return rngState;
    };

    const auto res = mnm::game::pe32DeployQuickBattleArtefacts(
        catalog, /*candidateCount=*/12u, /*targetArtefacts=*/5u, /*maxManaSprites=*/4u, nextRng);
    require(res.totalWeight > 0, "0x004eff4c totalWeight must be positive");
    require(res.manaSpritesPlaced >= 4u,
            "0x004f02b0 Mana Sprite backfill must reach maxManaSprites=4");

    std::size_t nonBackfill = 0u;
    std::array<bool, 12> seenCandidate{};
    for (const auto& p : res.placements) {
        require(p.candidateIndex < 12u && !seenCandidate[p.candidateIndex],
                "0x004eff00 placements must occupy distinct candidate markers");
        seenCandidate[p.candidateIndex] = true;
        require(p.objectId < mnm::game::kPe32QuickBattleWeightedObjectLimit,
                "0x004eff00 weighted object ID must be < 97");
        if (!p.manaSpriteBackfill) {
            const auto* spec = catalog.find(p.objectId);
            require(spec && spec->weighting > 0,
                    "0x004eff00 weighted pick must never select weighting==0 object");
            ++nonBackfill;
        } else {
            require(p.objectId == 19u, "0x004f02b0 backfill must spawn Mana Sprite (0x13)");
        }
    }
    require(nonBackfill == 5u, "0x004eff00 must place targetArtefacts=5 weighted objects");

    // Verify deterministic repeatability with identical PRNG sequence.
    rngState = 0x12345678u;
    const auto res2 = mnm::game::pe32DeployQuickBattleArtefacts(
        catalog, 12u, 5u, 4u, nextRng);
    require(res2.placements.size() == res.placements.size() &&
                res2.manaSpritesPlaced == res.manaSpritesPlaced,
            "0x004eff00 deployment must be deterministic");
    for (std::size_t i = 0; i < res.placements.size(); ++i) {
        require(res2.placements[i].candidateIndex == res.placements[i].candidateIndex &&
                    res2.placements[i].objectId == res.placements[i].objectId &&
                    res2.placements[i].manaSpriteBackfill == res.placements[i].manaSpriteBackfill,
                "0x004eff00 deterministic placement mismatch");
    }

    // Verify targetArtefacts clamped to candidateCount (0x004f01ad).
    rngState = 0x99u;
    const auto clamped = mnm::game::pe32DeployQuickBattleArtefacts(
        catalog, /*candidateCount=*/3u, /*targetArtefacts=*/50u, /*maxManaSprites=*/10u, nextRng);
    require(clamped.placements.size() == 3u,
            "0x004f01ad must clamp total placements to candidateCount");

    // Verify 0x004f0011..0x004f0103 cardinal wall-pair probe & 0xc9..0xcc (+8) offset.
    require(!mnm::game::pe32SelectQuickBattleDoorWallAnimSequence(
                 {false, false, false, false}, {0, 0, 0, 0})
                 .has_value(),
            "no wall pair yields nullopt");
    require(mnm::game::pe32SelectQuickBattleDoorWallAnimSequence(
                {false, true, true, false}, {0, 0x40, 0xca, 0}) == 1u,
            "first matching cardinal wall direction (1) without 0xc9..0xcc offset");
    require(mnm::game::pe32SelectQuickBattleDoorWallAnimSequence(
                {false, false, true, true}, {0, 0, 0xca, 0}) == 10u,
            "upper tile in 0xc9..0xcc adds +8 sequence offset (2 + 8 == 10)");
}

} // namespace

int main() try {
    testDifficultyModifiers();
    testPe32ObjectLoaderClampsAndHelpers();
    testArtifactActivationTickAndModifiers();
    testPe32QuickBattleDeployArtefacts0x4eff00();
    std::cout << "difficulty-artifacts-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "difficulty-artifacts-test failed: " << e.what() << '\n';
    return 1;
}
