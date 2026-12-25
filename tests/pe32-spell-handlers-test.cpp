#include "../game/simulation/pe32_spell_handlers.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace mnm::game;

void check(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

void testSharedHelpersAndCheckResist() {
    // Wizard species exclusion: {0, 24, 25, 26}
    check(pe32IsWizardSpecies(0), "species 0 is wizard");
    check(pe32IsWizardSpecies(24), "species 24 is wizard");
    check(pe32IsWizardSpecies(25), "species 25 is wizard");
    check(pe32IsWizardSpecies(26), "species 26 is wizard");
    check(!pe32IsWizardSpecies(1) && !pe32IsWizardSpecies(11) && !pe32IsWizardSpecies(23),
          "non-wizard species must not be excluded");

    // 24.8 fixed-point mana refund (ManaCost << 8)
    check(pe32ManaRefundFp8(25) == 6400u, "Raise Dead / Lure refund 25 << 8 == 6400");
    check(pe32ManaRefundFp8(12) == 3072u, "Levitate / Illusion refund 12 << 8 == 3072");
    check(pe32ManaRefundFp8(0) == 0u && pe32ManaRefundFp8(-5) == 0u, "non-positive cost refunds 0");

    // Hyperbolic resist floor(100 * S / (S + R))
    check(pe32CheckResistChancePct(8, 32) == 20u, "Subversion S=8, MR=32 -> 20%");
    check(pe32CheckResistChancePct(25, 25) == 50u, "Terror S=25, BR=25 -> 50%");
    check(pe32CheckResistChancePct(75, 25) == 75u, "Judgement S=75, MR=25 -> 75%");
    check(pe32CheckResistChancePct(75, 50) == 60u, "Judgement S=75, MR=50 -> 60%");
    check(pe32CheckResistChancePct(0, 25) == 0u, "S=0 -> 0%");
    check(pe32CheckResistChancePct(25, 0) == 100u, "R=0 -> 100%");

    // Spell::CheckResist (0x0048ec30) bypass when all three flags false
    check(pe32CheckSpellResist(99u, 0, 999, false, false, false),
          "all resist flags false must succeed unconditionally");
    // Boundary roll check with sign bit masked (& 0x7fffffff)
    check(pe32CheckSpellResist(0x80000000u | 19u, 8, 32, true, false, false),
          "roll 19 < 20 must succeed");
    check(!pe32CheckSpellResist(0x80000000u | 20u, 8, 32, true, false, false),
          "roll 20 == 20 must resist");
}

void testDebuffsAndControlHandlers() {
    // 3.1 Earthbind: 12000 / MR
    check(pe32EarthbindDurationFrames(12000, 30) == 400u, "Earthbind 12000 / 30 == 400 frames");
    check(pe32EarthbindDurationFrames(12000, 50) == 240u, "Earthbind 12000 / 50 == 240 frames");
    check(pe32EarthbindDurationFrames(12000, 0) == 12000u, "Earthbind MR=0 guarded cleanly");

    // 3.2 Levitate: target guards + ManaCost << 8 refund + visual attachment flag
    const auto levOk = pe32EvaluateLevitateCast({true, false, false, false}, 12, true);
    check(levOk.applied && levOk.spawnVisual && levOk.soundId == kPe32SoundLevitate &&
              levOk.manaRefundFp8 == 0u,
          "Levitate succeeds on valid ground target");
    const auto levNoDupVis = pe32EvaluateLevitateCast({true, false, false, true}, 12, true);
    check(levNoDupVis.applied && !levNoDupVis.spawnVisual,
          "Levitate skips duplicate visual when 0x798 != 0");
    const auto levAir = pe32EvaluateLevitateCast({true, true, false, false}, 12, true);
    check(!levAir.applied && levAir.soundId == kPe32SoundSpellFail && levAir.manaRefundFp8 == 3072u,
          "Levitate rejects already airborne target with 3072 fp8 refund");
    const auto levLocked = pe32EvaluateLevitateCast({true, false, true, false}, 12, true);
    check(!levLocked.applied && levLocked.manaRefundFp8 == 3072u,
          "Levitate rejects immobile target with refund");
    const auto levDeadNonWiz = pe32EvaluateLevitateCast({false, false, false, false}, 12, false);
    check(!levDeadNonWiz.applied && levDeadNonWiz.manaRefundFp8 == 0u,
          "non-wizard caster gets no mana refund");

    // 3.3 Subversion: hyperbolic MR check BEFORE wizard species guard (0x0048bfed -> 0x0048c003)
    const auto subWiz = pe32EvaluateSubversionCast(0u, 8, 25, 0, true);
    check(!subWiz.succeeded && subWiz.rejectedWizardSpecies && subWiz.chancePct == 100u,
          "Subversion passing MR roll must reject wizard species 25 with chancePct=100");
    const auto subWizResist = pe32EvaluateSubversionCast(99u, 8, 25, 32, true);
    check(!subWizResist.succeeded && !subWizResist.rejectedWizardSpecies &&
              subWizResist.chancePct == 20u,
          "Subversion resisted roll on wizard exits at 0x0048bfed before wizard-species guard");
    const auto subPass = pe32EvaluateSubversionCast(19u, 8, 11, 32, true);
    check(subPass.succeeded && subPass.chancePct == 20u && subPass.hostilityBoost == 100,
          "Subversion passes roll 19 < 20");
    const auto subFail = pe32EvaluateSubversionCast(20u, 8, 11, 32, true);
    check(!subFail.succeeded && subFail.hostilityBoost == 0,
          "Subversion resists on roll 20");

    // 3.5 Lure: duration 200 + missing target refund 6400
    const auto lureOk = pe32EvaluateLureCast(true, 200, 25, true);
    check(lureOk.applied && lureOk.lureTimerFrames == 200u && lureOk.hostilityBoost == 100 &&
              lureOk.soundId == kPe32SoundLure && lureOk.manaRefundFp8 == 0u,
          "Lure applies 200-frame timer and sound 0x2da");
    const auto lureMiss = pe32EvaluateLureCast(false, 200, 25, true);
    check(!lureMiss.applied && lureMiss.soundId == kPe32SoundSpellFail &&
              lureMiss.manaRefundFp8 == 6400u,
          "Lure refunds 6400 fp8 mana on missing/dead target");

    // 3.7 Terror: Bravery resist (S=25)
    const auto terPass = pe32EvaluateTerrorResist(49u, 25, 25, true);
    check(terPass.feared && terPass.chancePct == 50u, "Terror passes roll 49 < 50");
    const auto terFail = pe32EvaluateTerrorResist(50u, 25, 25, true);
    check(!terFail.feared && terFail.chancePct == 50u, "Terror resists roll 50");
}

void testNecromancyHazardsAndJudgement() {
    // 4.1 Raise Dead: uniform 1-in-3 {Skeleton 11, Zombie 14, Wraith 13} + failure refund
    check(pe32RollRaiseDeadSpecies(0u) == kPe32SpeciesSkeleton, "roll 0 -> Skeleton (11)");
    check(pe32RollRaiseDeadSpecies(1u) == kPe32SpeciesZombie, "roll 1 -> Zombie (14)");
    check(pe32RollRaiseDeadSpecies(2u) == kPe32SpeciesWraith, "roll 2 -> Wraith (13)");
    check(pe32RollRaiseDeadSpecies(0x80000003u) == kPe32SpeciesSkeleton, "sign-bit masked mod 3");
    const auto rdFail = pe32EvaluateRaiseDeadCast(2u, false, 25, true);
    check(!rdFail.spawned && !rdFail.isIllusion && rdFail.speciesId == kPe32SpeciesWraith &&
              rdFail.soundId == kPe32SoundSpellFail && rdFail.manaRefundFp8 == 6400u,
          "Raise Dead failure refunds 25 << 8 == 6400");

    // 4.2 Illusion: isIllusion=true + failure refund 3072
    const auto illOk = pe32EvaluateIllusionCast(true, 17u, true, 12, true);
    check(illOk.spawned && illOk.isIllusion && illOk.speciesId == 17u && illOk.manaRefundFp8 == 0u,
          "Illusion spawns clone with isIllusion=true");
    const auto illFail = pe32EvaluateIllusionCast(true, 17u, false, 12, true);
    check(!illFail.spawned && illFail.isIllusion && illFail.soundId == kPe32SoundSpellFail &&
              illFail.manaRefundFp8 == 3072u,
          "Illusion placement failure refunds 12 << 8 == 3072");

    // 4.3 Bury: wizard exclusion + MR check + sound 0x2db
    const auto buryWiz = pe32EvaluateBuryTarget(0u, 50, 0, 10, true);
    check(!buryWiz.buried && buryWiz.rejectedWizardSpecies, "Bury excludes wizard species 0");
    const auto buryHit = pe32EvaluateBuryTarget(49u, 50, 11, 50, true);
    check(buryHit.buried && buryHit.chancePct == 50u && buryHit.soundId == kPe32SoundBury,
          "Bury succeeds roll 49 < 50 with sound 0x2db");

    // 4.4 Judgement: Damage=75 MR check BEFORE wizard exclusion (0x0048d56c -> 0x0048d580)
    const auto jWiz = pe32EvaluateJudgementTarget(0u, 75, 26, 0, true);
    check(!jWiz.banished && jWiz.rejectedWizardSpecies && jWiz.chancePct == 100u,
          "Judgement passing MR roll excludes wizard species 26 with chancePct=100");
    const auto jWizResist = pe32EvaluateJudgementTarget(99u, 75, 26, 50, true);
    check(!jWizResist.banished && !jWizResist.rejectedWizardSpecies &&
              jWizResist.chancePct == 60u,
          "Judgement resisted roll on wizard exits at 0x0048d56c before wizard-species guard");
    const auto jPass = pe32EvaluateJudgementTarget(59u, 75, 11, 50, true);
    check(jPass.banished && jPass.chancePct == 60u && jPass.banishArg == 20,
          "Judgement uses Damage=75 vs MR=50 -> 60% banish");
    const auto jFail = pe32EvaluateJudgementTarget(60u, 75, 11, 50, true);
    check(!jFail.banished && jFail.chancePct == 60u, "Judgement resists on roll 60");

    // 4.7 Fire: CreatureDef.FireDamage quirk + immunity
    check(pe32ResolveFireTileDamage(18, false, 10) == 18,
          "Fire uses species-specific FireDamage (18) over SPELL[58].Damage (10)");
    check(pe32ResolveFireTileDamage(18, true, 10) == 0,
          "Fire deals 0 to fire-immune creature");
    check(pe32ResolveFireTileDamage(0, false, 10) == 10,
          "Fire falls back to SPELL[58].Damage when species FireDamage is unconfigured");

    // 4.8 Meteor Shower: 15% per-tick spawn roll
    check(pe32ShouldSpawnMeteor(14u, 15), "Meteor Shower spawns on roll 14 < 15");
    check(!pe32ShouldSpawnMeteor(15u, 15), "Meteor Shower skips on roll 15");

    // 4.10 Tornado: 36-tick phase threshold + direction roll
    check(pe32TornadoPhaseForElapsed(35u) == Pe32TornadoPhase::initialSpinup, "Tornado < 36 spinup");
    check(pe32TornadoPhaseForElapsed(36u) == Pe32TornadoPhase::fullVortex, "Tornado >= 36 fullVortex");
    check(pe32RollTornadoDirection(0u) == 0u && pe32RollTornadoDirection(1u) == 1u,
          "Tornado direction roll in {0, 1}");
}

void testTotemsEquipmentLuciferAndSpell102() {
    // 5.1 Shared Totem & Aura Dispatcher + tile center snap
    check(pe32ClassifyTotemHandler(70u) == Pe32TotemHandlerKind::guardian, "70 -> Guardian");
    check(pe32ClassifyTotemHandler(69u) == Pe32TotemHandlerKind::totemOfLife, "69 -> Totem of Life");
    check(pe32ClassifyTotemHandler(65u) == Pe32TotemHandlerKind::sharedAura &&
              pe32ClassifyTotemHandler(91u) == Pe32TotemHandlerKind::sharedAura &&
              pe32ClassifyTotemHandler(92u) == Pe32TotemHandlerKind::sharedAura,
          "65/91/92 -> sharedAura");
    check(pe32ClassifyTotemHandler(58u) == Pe32TotemHandlerKind::none, "58 is not a totem");
    const auto center = pe32SnapTotemTileCenter(4, 7, 2);
    check(center.x == 144 && center.y == 240 && center.z == 32,
          "Totem center snap (x*32+16, y*32+16, z*16)");

    // 5.2 Wizard Equipment (0x0051ff00)
    check(pe32WizardEquipModeForSpell(83u) == Pe32WizardEquipMode::excalibur &&
              pe32WizardEquipModeForSpell(78u) == Pe32WizardEquipMode::scythianBow &&
              pe32WizardEquipModeForSpell(84u) == Pe32WizardEquipMode::ornithopter,
          "equipment mode mapping");
    const auto excOk = pe32EvaluateWizardEquip(Pe32WizardEquipMode::excalibur, true, false,
                                               Pe32WizardEquipMode::none, 35, true);
    check(excOk.equipped && excOk.soundId == kPe32SoundExcalibur && excOk.manaRefundFp8 == 0u,
          "Excalibur equips cleanly");
    const auto excDup = pe32EvaluateWizardEquip(Pe32WizardEquipMode::excalibur, true, false,
                                                Pe32WizardEquipMode::excalibur, 35, true);
    check(!excDup.equipped && excDup.manaRefundFp8 == 8960u,
          "Duplicate Excalibur equip rejected with 35 << 8 refund");
    const auto bowOk = pe32EvaluateWizardEquip(Pe32WizardEquipMode::scythianBow, true, false,
                                               Pe32WizardEquipMode::excalibur, 35, true);
    check(bowOk.equipped && bowOk.soundId == kPe32SoundScythianBow &&
              bowOk.transitionState == kPe32StateScythianBow,
          "Scythian Bow replaces Excalibur and transitions to state 0x34");
    const auto ornFly = pe32EvaluateWizardEquip(Pe32WizardEquipMode::ornithopter, true, true,
                                                Pe32WizardEquipMode::none, 30, true);
    check(!ornFly.equipped && ornFly.manaRefundFp8 == 7680u,
          "Ornithopter rejected on flying species with 30 << 8 refund");

    // 5.3 Lucifer's Farewell (0x00520690)
    const auto lfOk = pe32EvaluateLucifersFarewellArm(true, false, 140, 500u, 1, 10, true, false);
    check(lfOk.armed && lfOk.armedPayloadHp == 140 && lfOk.detonateTick == 501u &&
              lfOk.soundId == kPe32SoundLucifersFarewell && lfOk.manaRefundFp8 == 0u,
          "Lucifer's Farewell arms with target HP and tick+1");
    const auto lfDup = pe32EvaluateLucifersFarewellArm(true, true, 140, 500u, 1, 10, true, false);
    check(!lfDup.armed && lfDup.soundId == kPe32SoundSpellFail && lfDup.manaRefundFp8 == 2560u,
          "Already-armed target rejected with 10 << 8 refund");

    // 5.4 SPELL_102
    const auto s102Area = pe32ResolveSpell102(false, 20);
    check(s102Area.branch == Pe32Spell102Branch::areaDamageTail && s102Area.areaDamage == 20,
          "SPELL_102 no-target falls into Magic Arrow area tail with Damage=20");
    const auto s102Tgt = pe32ResolveSpell102(true, 20);
    check(s102Tgt.branch == Pe32Spell102Branch::targetedCreature,
          "SPELL_102 with target takes creature branch");
}

void testGroupAEffectSubHandlers() {
    // 6.1 Fire spread (0x0048a540): probes (origin.x, origin.y, origin.z+1) first,
    //     falls back to 4-way cardinal + z+1..z-1 search + TTD+0xa0 flammability.
    {
        auto probe = [](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32FireSpreadCellInfo {
            // Origin (0,0,2) is burning; cell above (0,0,3) has flag 0x10 (blocked), so spread
            // falls back to cardinal dir 3 = (-1,0) wrapping to (7,0).
            if (x == 0 && y == 0 && z == 3)
                return {5u, kPe32FireBlockedCellFlag, 80u};
            if (x == 7 && y == 0 && z == 2)
                return {12u, 0u, 50u};
            return {0u, 0u, 0u};
        };
        const auto pass = pe32EvaluateFireSpread({0, 0, 2}, {8, 8, 6}, 3u, 0x80000000u | 48u, probe);
        check(pass.spread && pass.searchedNeighbor && pass.targetCell == Pe32TileCoord3{7, 0, 2} &&
                  pass.roll1To99 == 49u && pass.tileFlammability == 50u,
              "Fire spread wraps toroidally (-1,0)->(7,0) and succeeds on roll 49 < 50");
        const auto fail = pe32EvaluateFireSpread({0, 0, 2}, {8, 8, 6}, 3u, 49u, probe);
        check(!fail.spread && fail.searchedNeighbor && fail.roll1To99 == 50u,
              "Fire spread rejects boundary roll 50 == flammability 50");
        // GAP-512B-01 (0x0048a59f): non-blocked flammable cell at origin.z+1 spreads directly
        // upward even when origin.z itself is marked blocked (0x10), consuming only 1 PRNG draw!
        auto probeUpward = [](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32FireSpreadCellInfo {
            if (x == 2 && y == 3 && z == 1)
                return {5u, kPe32FireBlockedCellFlag, 10u}; // origin.z blocked (must NOT be probed!)
            if (x == 2 && y == 3 && z == 2)
                return {9u, 0u, 60u}; // origin.z+1 unblocked & flammable
            return {0u, 0u, 0u};
        };
        int prngDraws = 0;
        const auto direct = pe32EvaluateFireSpreadLazy(
            {2, 3, 1}, {8, 8, 6},
            [&]() -> std::uint32_t {
                ++prngDraws;
                return 10u; // roll = 11 < 60
            },
            probeUpward);
        check(direct.spread && !direct.searchedNeighbor &&
                  direct.targetCell == Pe32TileCoord3{2, 3, 2} && prngDraws == 1,
              "GAP-512B-01: upward spread probes origin.z+1 directly with 1 lazy PRNG draw");
        // When upward is air and cardinal neighbor has no non-air cell, lazy draws dirPrng only (1 draw).
        int emptyDraws = 0;
        const auto emptySpread = pe32EvaluateFireSpreadLazy(
            {2, 3, 1}, {8, 8, 6},
            [&]() -> std::uint32_t {
                ++emptyDraws;
                return 0u;
            },
            [](std::int32_t, std::int32_t, std::int32_t) -> Pe32FireSpreadCellInfo {
                return {0u, 0u, 0u};
            });
        check(!emptySpread.spread && emptySpread.searchedNeighbor && emptyDraws == 1,
              "GAP-512B-01: empty neighbor search draws dirPrng only without rollPrng");
    }

    // 6.2 Gooey Blob 2x2 wrap (0x0048ad20)
    {
        const auto wrap = pe32EvaluateGooeyBlob2x2Wrap({7, 7, 2}, 2u, 0u, 180, 60, {8, 8, 6}, true);
        check(wrap.expanded && wrap.childStrength == 120 &&
                  wrap.coveredCells[0] == Pe32TileCoord3{7, 7, 2} &&
                  wrap.coveredCells[1] == Pe32TileCoord3{0, 7, 2} &&
                  wrap.coveredCells[2] == Pe32TileCoord3{7, 0, 2} &&
                  wrap.coveredCells[3] == Pe32TileCoord3{0, 0, 2},
              "Gooey Blob wraps all 4 toroidal footprint cells of 2x2 creature");
        const auto skip1x1 = pe32EvaluateGooeyBlob2x2Wrap({2, 2, 1}, 1u, 0u, 180, 60, {8, 8, 6}, true);
        check(!skip1x1.expanded, "1x1 creature must not trigger 2x2 Gooey Blob wrap");
        const auto skipAlready = pe32EvaluateGooeyBlob2x2Wrap({2, 2, 1}, 2u, 3u, 180, 60, {8, 8, 6}, true);
        check(!skipAlready.expanded, "Already-expanded Gooey Blob (childCount==3) must not re-expand");
    }

    // 6.2b Gooey Blob neighbor-tile spread (0x0048aa50)
    {
        auto probe = [](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32GooeyBlobSpreadCellInfo {
            // Origin (0,0,2) on 8x8x6 toroidal map:
            // Neighbor 0 = (0,-1)->(0,7): z=3 air over z=2 solid walkable full block (0x10, flags&8) -> match at z=3
            if (x == 0 && y == 7 && z == 2)
                return {10u, kPe32GooeyBlobWalkableFlag, kPe32GooeyBlobFullBlockHeight};
            // Neighbor 2 = (1,0): z=2 non-full walkable slope (height 8 != 0x10, flags&8) -> match at z=2
            if (x == 1 && y == 0 && z == 2)
                return {12u, kPe32GooeyBlobWalkableFlag, 8};
            // Neighbor 4 = (0,1): non-walkable water/wall (flagsB0 = 0) -> must be rejected
            if (x == 0 && y == 1 && z == 1)
                return {14u, 0u, kPe32GooeyBlobFullBlockHeight};
            // Neighbor 6 = (-1,0)->(7,0): z=1 air over z=0 solid walkable full block -> match at z=1
            if (x == 7 && y == 0 && z == 0)
                return {11u, kPe32GooeyBlobWalkableFlag, kPe32GooeyBlobFullBlockHeight};
            return {};
        };

        // Gate: remainingTicks < SpellStrength (59 < 60) must refuse without spreading
        const auto gated = pe32EvaluateGooeyBlobSpread({0, 0, 2}, {8, 8, 6}, 59u, 440, 60u, 0u, probe, true);
        check(!gated.spread && gated.candidateCount == 0u,
              "Gooey Blob spread refuses when remainingTicks < SpellStrength");

        // Boundary remainingTicks == SpellStrength (60) succeeds; 3 candidates: (0,7,3), (1,0,2), (7,0,1)
        const auto pick0 = pe32EvaluateGooeyBlobSpread({0, 0, 2}, {8, 8, 6}, 60u, 440, 60u, 0x80000000u | 3u, probe, true);
        check(pick0.spread && pick0.candidateCount == 3u && pick0.chosenIndex == 0u &&
                  pick0.targetCell == Pe32TileCoord3{0, 7, 3} && pick0.childDuration == 380,
              "Gooey Blob spread picks candidate 0 (toroidal north z+1) with childDuration=380");

        const auto pick1 = pe32EvaluateGooeyBlobSpread({0, 0, 2}, {8, 8, 6}, 400u, 440, 60u, 1u, probe, true);
        check(pick1.spread && pick1.candidateCount == 3u && pick1.chosenIndex == 1u &&
                  pick1.targetCell == Pe32TileCoord3{1, 0, 2},
              "Gooey Blob spread picks candidate 1 (walkable non-full slope at z)");

        const auto pick2 = pe32EvaluateGooeyBlobSpread({0, 0, 2}, {8, 8, 6}, 400u, 440, 60u, 2u, probe, true);
        check(pick2.spread && pick2.candidateCount == 3u && pick2.chosenIndex == 2u &&
                  pick2.targetCell == Pe32TileCoord3{7, 0, 1},
              "Gooey Blob spread picks candidate 2 (toroidal west at z-1)");

        // Sealed (non-toroidal) skips wrapped neighbors (0,7) and (7,0), leaving only (1,0,2)
        const auto sealed = pe32EvaluateGooeyBlobSpread({0, 0, 2}, {8, 8, 6}, 400u, 440, 60u, 0u, probe, false);
        check(sealed.spread && sealed.candidateCount == 1u &&
                  sealed.targetCell == Pe32TileCoord3{1, 0, 2},
              "Sealed Gooey Blob spread skips out-of-bounds neighbors");

        // All non-walkable -> no spread
        auto emptyProbe = [](std::int32_t, std::int32_t, std::int32_t) -> Pe32GooeyBlobSpreadCellInfo {
            return {};
        };
        const auto none = pe32EvaluateGooeyBlobSpread({2, 2, 2}, {8, 8, 6}, 400u, 440, 60u, 0u, emptyProbe, true);
        check(!none.spread && none.candidateCount == 0u,
              "Gooey Blob spread returns false when no neighbor is walkable");
    }

    // 6.3 Raise Dead graveyard column collapse & depletion (0x00492090)
    {
        auto hasGrave = [](std::int32_t z) -> bool { return z == 2 || z == 3; };
        const auto sink = pe32ComputeGraveyardColumnSink(3, 6, 42u, hasGrave);
        check(sink.collapsed && sink.graveDepth == 2 && sink.baseZ == 2 &&
                  sink.finalBaseTileId == 42u && sink.editCount == 3u &&
                  sink.finalEdits[0].z == 4 && sink.finalEdits[0].newTileId == 0u &&
                  sink.finalEdits[1].z == 3 && sink.finalEdits[1].newTileId == 0u &&
                  sink.finalEdits[2].z == 2 && sink.finalEdits[2].newTileId == 42u,
              "Graveyard column sink collapses 2 layers and replaces baseZ with TileDef[466]+0xa4");
        auto noGrave = [](std::int32_t) -> bool { return false; };
        check(!pe32ComputeGraveyardColumnSink(3, 6, 42u, noGrave).collapsed,
              "Non-graveyard tile must not collapse");

        // Staggered 3-step EffectType 0x18 stepper (0x00492090 G01..G06):
        std::array<std::uint16_t, 6> col{1u, 10u, 20u, 30u, 40u, 0u};
        auto readCol = [&](std::int32_t z) -> std::uint16_t { return col[std::size_t(z)]; };
        auto hasColGrave = [](std::int32_t z) -> bool { return z == 1 || z == 2 || z == 3; };
        Pe32GraveyardCollapseStepState st{};
        const auto s1 = pe32StepGraveyardColumnCollapse(st, 3, 6, 42u, hasColGrave, readCol);
        check(s1.ranFirstStep && s1.shouldLinkBaseCell && s1.shouldBlastBaseCell0xFF &&
                  !s1.finished && st.baseZ == 1 && st.stepCounter == 2u &&
                  s1.editCount == 2u && s1.edits[0].z == 2 && s1.edits[0].newTileId == 30u &&
                  s1.edits[1].z == 3 && s1.edits[1].newTileId == 0u,
              "Step 1 discovers baseZ=1, signals link+0xff blast, shifts z+2 (30) -> z+1, clears z+2");
        for (std::uint32_t i = 0; i < s1.editCount; ++i)
            col[std::size_t(s1.edits[i].z)] = s1.edits[i].newTileId;

        const auto s2 = pe32StepGraveyardColumnCollapse(st, 1, 6, 42u, hasColGrave, readCol);
        check(!s2.ranFirstStep && !s2.finished && st.stepCounter == 1u &&
                  s2.editCount == 2u && s2.edits[0].z == 1 && s2.edits[0].newTileId == 30u &&
                  s2.edits[1].z == 2 && s2.edits[1].newTileId == 0u,
              "Step 2 skips discovery and shifts z+1 (30) -> baseZ, clears z+1");
        for (std::uint32_t i = 0; i < s2.editCount; ++i)
            col[std::size_t(s2.edits[i].z)] = s2.edits[i].newTileId;

        const auto s3 = pe32StepGraveyardColumnCollapse(st, 1, 6, 42u, hasColGrave, readCol);
        check(!s3.ranFirstStep && s3.finished && st.stepCounter == 0u &&
                  s3.editCount == 1u && s3.edits[0].z == 1 && s3.edits[0].newTileId == 42u,
              "Step 3 morphs baseZ to TileDef[466]+0xa4 (42) and finishes");
        const auto s4 = pe32StepGraveyardColumnCollapse(st, 1, 6, 42u, hasColGrave, readCol);
        check(s4.finished && s4.editCount == 0u, "Counter == 0 returns without modifying cells");
    }

    // 6.4 25-cell clockwise 5x5 spiral ground-cell snapping (0x00493530)
    {
        auto probe = [](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32GroundSnapCellInfo {
            // Origin (3,3,2) is occupied; spiral index 1 is (3,2) with air over solid block (0x10)
            if (x == 3 && y == 3 && z == 2)
                return {0u, 1u, 0xffffu, kPe32GroundSnapPlaceableFlag, 0};
            if (x == 3 && y == 2 && z == 2)
                return {0u, 0xffffu, 0xffffu, kPe32GroundSnapPlaceableFlag, 0};
            if (x == 3 && y == 2 && z == 1)
                return {10u, 0xffffu, 0xffffu, 0u, 0x10};
            return {};
        };
        const auto snap = pe32SnapToNearestValidGroundCell25({3, 3, 2}, {8, 8, 6}, probe, true);
        check(snap.found && snap.spiralIndex == 1u &&
                  snap.snappedCell == Pe32TileCoord3{3, 2, 2},
              "5x5 spiral snaps from occupied origin to spiral index 1 (0,-1)");
        // Surface tile with classification94 == 1 directly matches
        auto probeSurf = [](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32GroundSnapCellInfo {
            if (x == 1 && y == 1 && z == 3)
                return {7u, 0xffffu, 0xffffu, kPe32GroundSnapPlaceableFlag, 1};
            return {};
        };
        const auto snapSurf = pe32SnapToNearestValidGroundCell25({1, 1, 2}, {8, 8, 6}, probeSurf, true);
        check(snapSurf.found && snapSurf.spiralIndex == 0u &&
                  snapSurf.snappedCell == Pe32TileCoord3{1, 1, 3},
              "5x5 spiral checks z+1 first and accepts tileId!=0 && classification94==1");
    }

    // 6.5 Judgement persistent area-zap helpers (0x00493a20)
    {
        check(pe32ResolveJudgementOwnerArmy(-1, 4u, 5) == 5,
              "Judgement owner=-1 & flag54=4 resolves to Wandering army 5");
        check(pe32ResolveJudgementOwnerArmy(-1, 2u, 5) == -1,
              "Judgement owner=-1 & flag54!=4 keeps -1");
        check(pe32ResolveJudgementOwnerArmy(1, 4u, 5) == 1,
              "Judgement valid owner keeps army 1");
        const auto orig = pe32JudgementBoltOriginSubcell(4, 7, 2, 8);
        check(orig.x == 144 && orig.y == 240 && orig.z == 96,
              "Judgement bolt sky origin (x*32+16, y*32+16, (z+4)*16)");
        const auto clamped = pe32JudgementBoltOriginSubcell(4, 7, 6, 8);
        check(clamped.z == 128, "Judgement bolt sky Z clamps to mapZ*16");
        check(pe32IsJudgementAreaTargetEligible(true, false, 11, true),
              "Living hostile non-wizard in 3D range is eligible");
        check(!pe32IsJudgementAreaTargetEligible(true, false, 24, true),
              "Wizard species 24 excluded from Judgement area zap");
        check(!pe32IsJudgementAreaTargetEligible(true, true, 11, true),
              "Allied creature excluded from Judgement area zap");
        check(!pe32IsJudgementAreaTargetEligible(true, false, 11, false),
              "Out-of-range creature excluded from Judgement area zap");
    }

    // 7. EffectRadius midpoint-circle span table (0x00484150) & Nth-cell sampler (0x004840c0)
    {
        const auto t0 = pe32BuildEffectCircleSpanTable(0);
        check(t0.radius == 0 && t0.minY == -1 && t0.totalSpanSum == 0 && t0.totalCells == 1,
              "Radius 0 circle table must have 1 cell at (0,0)");
        const auto c0 = pe32EffectCircleGetNthCell(t0, 0);
        check(c0.first == 0 && c0.second == 0, "Radius 0 NthCell(0) == (0,0)");

        const auto t3 = pe32BuildEffectCircleSpanTable(3);
        check(t3.radius == 3 && t3.minY == -4 && t3.rows.size() == 8u && t3.rows[0].empty(),
              "Radius 3 circle table must have minY=-4, 8 rows, empty sentinel row 0");
        // Verify symmetry and bounding box <= radius for every sampled cell
        for (std::int32_t n = 0; n <= t3.totalSpanSum; ++n) {
            const auto [dx, dy] = pe32EffectCircleGetNthCell(t3, n);
            check(dx >= -3 && dx <= 3 && dy >= -3 && dy <= 3,
                  "Sampled circle cell must lie within [-r, r]");
            // Corners (+/-3, +/-3) must be excluded by midpoint circle!
            check(!(std::abs(dx) == 3 && std::abs(dy) == 3),
                  "Midpoint circle radius 3 must exclude square corners (+/-3, +/-3)");
        }
        const auto sample = pe32SampleEffectCircleOffset(3, 0x80000005u);
        check(std::abs(sample.first) <= 3 && std::abs(sample.second) <= 3,
              "pe32SampleEffectCircleOffset must stay within radius bounds");
    }
}

void testGroup2SpellAndHazardMechanics() {
    // 8.1 Sloth 60-degree 3D forward cone (0x0052a150 + 0x004930c0..0x00493233)
    {
        check(pe32Direction8FromDelta(0, -1) == 0u, "North delta maps to dir 0");
        check(pe32Direction8FromDelta(1, -1) == 1u, "NE delta maps to dir 1");
        check(pe32Direction8FromDelta(1, 0) == 2u, "East delta maps to dir 2");
        check(pe32Direction8FromDelta(0, 1) == 4u, "South delta maps to dir 4");
        check(pe32Direction8FromDelta(-1, 0) == 6u, "West delta maps to dir 6");

        // Cone setup shifts origin 1 tile behind effectTile toward caster along 0x005dff1c
        const auto setup = pe32ComputeSlothConeSetup({4, 5, 1}, {8, 5, 1}, {32, 32, 8}, true);
        check(setup.direction == 2u && setup.origin == Pe32TileCoord3{7, 5, 1} &&
                  setup.forwardDir == Pe32TileCoord3{1, 0, 0},
              "East Sloth cast shifts cone origin 1 tile west to (7,5,1)");

        // Target on effectTile (8,5,1) is directly ahead of shifted origin (7,5,1)
        const auto hitFront = pe32EvaluateSlothConeTarget(
            setup.origin, setup.forwardDir, {8, 5, 1}, {32, 32, 8}, 300, 500, true);
        check(hitFront.affected && hitFront.newStatus77c == 500u && hitFront.clearStatus778 &&
                  hitFront.dirtyValue,
              "Sloth cone hits target in front and sets status77c=500, clears status778");

        // Creature at exact cone origin is skipped (0x52a162..0x52a171)
        const auto skipOrigin = pe32EvaluateSlothConeTarget(
            setup.origin, setup.forwardDir, setup.origin, {32, 32, 8}, 300, 500, true);
        check(!skipOrigin.affected, "Sloth cone skips creature on exact origin cell");

        // Creature behind cone (dot < 0) is missed
        const auto missBehind = pe32EvaluateSlothConeTarget(
            setup.origin, setup.forwardDir, {5, 5, 1}, {32, 32, 8}, 300, 500, true);
        check(!missBehind.affected, "Sloth cone misses creature behind origin");

        // Creature at >60 deg off-axis: dx=1 tile, dy=2 tiles -> tan(theta)=2 > sqrt(3) -> missed
        const auto missWide = pe32EvaluateSlothConeTarget(
            {5, 5, 1}, {1, 0, 0}, {6, 7, 1}, {32, 32, 8}, 300, 500, true);
        check(!missWide.affected, "Sloth cone rejects target outside 60-degree half-angle");

        // Creature at <=60 deg off-axis: dx=2, dy=2 -> 45 deg <= 60 deg -> hit
        const auto hit45 = pe32EvaluateSlothConeTarget(
            {5, 5, 1}, {1, 0, 0}, {7, 7, 1}, {32, 32, 8}, 300, 500, true);
        check(hit45.affected, "Sloth cone accepts target at 45 degrees inside range");

        // Toroidal wrap across X=0 seam: origin at x=31 facing East (+1,0), target at x=2 -> dx=+3 tiles
        const auto hitWrap = pe32EvaluateSlothConeTarget(
            {31, 5, 1}, {1, 0, 0}, {2, 5, 1}, {32, 32, 8}, 300, 500, true);
        check(hitWrap.affected, "Sloth cone wraps toroidally across X seam");

        // Out of fine range (10 tiles = 320 >= 300)
        const auto missRange = pe32EvaluateSlothConeTarget(
            {5, 5, 1}, {1, 0, 0}, {15, 5, 1}, {32, 32, 8}, 300, 500, true);
        check(!missRange.affected, "Sloth cone rejects target at >= 300 fine units");
    }

    // 8.2 Fire placement air-drop & validation (0x0048a770)
    {
        auto probeAirDrop = [](std::int32_t, std::int32_t,
                               std::int32_t z) -> Pe32FirePlacementCellInfo {
            if (z == 1)
                return {117u, 0x00u, 150u, 0x20u}; // flammable grass at z=1
            return {0u, 0x00u, 0u, 0x00u};
        };
        const auto okDrop = pe32ValidateAndDropFirePlacement({4, 4, 4}, {16, 16, 8}, 1, probeAirDrop);
        check(okDrop.valid && okDrop.landedCell == Pe32TileCoord3{4, 4, 1} &&
                  okDrop.landedBurnTime == 150u,
              "Fire drops through air from z=4 onto flammable tile at z=1");

        // Reject z + 1 >= mapZ
        const auto badTop = pe32ValidateAndDropFirePlacement({4, 4, 7}, {16, 16, 8}, 0, probeAirDrop);
        check(!badTop.valid, "Fire rejects z+1 >= mapZ");

        // Reject underwater (landed z=1 < waterLevel=2)
        const auto badWater = pe32ValidateAndDropFirePlacement({4, 4, 4}, {16, 16, 8}, 2, probeAirDrop);
        check(!badWater.valid, "Fire rejects underwater cell (z < waterLevel)");

        // Reject burnTime == 0
        auto probeStone = [](std::int32_t, std::int32_t,
                             std::int32_t z) -> Pe32FirePlacementCellInfo {
            if (z == 1)
                return {5u, 0x00u, 0u, 0x00u};
            return {};
        };
        check(!pe32ValidateAndDropFirePlacement({4, 4, 2}, {16, 16, 8}, 0, probeStone).valid,
              "Fire rejects tile with burnTime == 0");

        // Reject cell flags & 0x30 != 0
        auto probeFlagged = [](std::int32_t, std::int32_t,
                               std::int32_t z) -> Pe32FirePlacementCellInfo {
            if (z == 1)
                return {117u, 0x10u, 150u, 0x00u};
            return {};
        };
        check(!pe32ValidateAndDropFirePlacement({4, 4, 1}, {16, 16, 8}, 0, probeFlagged).valid,
              "Fire rejects cell with flags & 0x30 != 0");

        // Reject top-face occlusion (flags_b0 & 0x20 on both z and z+1)
        auto probeOccluded = [](std::int32_t, std::int32_t,
                                std::int32_t z) -> Pe32FirePlacementCellInfo {
            if (z == 1 || z == 2)
                return {117u, 0x00u, 150u, 0x20u};
            return {};
        };
        check(!pe32ValidateAndDropFirePlacement({4, 4, 1}, {16, 16, 8}, 0, probeOccluded).valid,
              "Fire rejects top-face occluded tile (flags_b0 & 0x20 on z and z+1)");
    }

    // 8.3 Tangle Vine perpendicular wall split & directional spread (0x00492360 & 0x00492890)
    {
        const auto [lDir, rDir] = pe32TangleVinePerpendicularDirs(2u); // East -> North(0) & South(4)
        check(lDir == 0u && rDir == 4u, "East facing splits to perpendicular dirs 0 (N) and 4 (S)");

        auto probeSlope = [](std::int32_t x, std::int32_t y,
                             std::int32_t z) -> Pe32GooeyBlobSpreadCellInfo {
            // Walkable slope at (4, 3, 3) (z+1 above origin z=2)
            if (x == 4 && y == 3 && z == 3)
                return {12u, kPe32GooeyBlobWalkableFlag, 8};
            // Toroidal seam neighbor (0, 0, 1) with solid walkable floor below at z=0
            if (x == 0 && y == 0 && z == 0)
                return {5u, kPe32GooeyBlobWalkableFlag, kPe32GooeyBlobFullBlockHeight};
            return {};
        };
        const auto spreadUp = pe32SpreadTangleVineDir({4, 4, 2}, 0u, {8, 8, 6}, probeSlope, true);
        check(spreadUp.spawned && spreadUp.targetCell == Pe32TileCoord3{4, 3, 3},
              "Tangle Vine climbs z+1 walkable slope along dir 0");
        const auto spreadWrap = pe32SpreadTangleVineDir({7, 0, 2}, 2u, {8, 8, 6}, probeSlope, true);
        check(spreadWrap.spawned && spreadWrap.targetCell == Pe32TileCoord3{0, 0, 1},
              "Tangle Vine wraps toroidally across X seam and steps down to z-1");
    }

    // 8.4 Scythian Bow target scanner & arrow launch parameters (0x00491b30 & 0x004919d0)
    {
        check(pe32ScythianBowRangeFine(9) == 288, "Scythian Bow fine range is 9 << 5 = 288");
        check(pe32ScythianBowUsesBallisticArc(143, 288), "fineDist < 144 enables ballistic arc");
        check(!pe32ScythianBowUsesBallisticArc(144, 288), "fineDist >= 144 clears ballistic arc");
        check(pe32ScoreScythianBowCandidate(5, 100, 1, 0u) == 500, "Regular creature score exact");
        check(pe32ScoreScythianBowCandidate(5, 100, 24, 17u) == 617,
              "Wizard +100 bonus and R250 % 50 jitter exact");

        std::vector<Pe32ScythianBowCandidate> cands = {
            {2u, 4, 128, 120, 1, true, true, true},   // close creature
            {3u, 5, 160, 120, 24, true, true, true},  // wizard (+100 bonus wins!)
            {4u, 10, 320, 10, 24, true, true, true},  // out of 288 fine range
        };
        const auto pick = pe32SelectScythianBowTarget(
            cands, std::nullopt, false, 288, []() { return 0u; },
            [](std::uint32_t, bool) { return true; });
        check(pick.found && pick.targetSlot == 3u && !pick.ballisticArc,
              "Scythian Bow picks higher-scored wizard in range with ballisticArc=false at 160");

        const auto forced = pe32SelectScythianBowTarget(
            cands, 2u, true, 288, []() { return 0u; },
            [](std::uint32_t, bool) { return true; });
        check(forced.found && forced.targetSlot == 2u && forced.ballisticArc,
              "Scythian Bow prefers wizard-forced target first with ballisticArc=true at 128");
    }

    // 8.5 Entangled behavior-6 transition (0x0050cf30)
    {
        Pe32EntangleCreatureState wiz{};
        wiz.speciesId = 0; // Wizard IS allowed in 0x0050cf30!
        wiz.behavior = 2u;
        wiz.health = 100u;
        wiz.hasMeleeSlot = true;
        wiz.action = 10u;
        wiz.meleeTargetSlot = 7;
        const auto resWiz = pe32EvaluateEnterEntangledBehavior6(wiz);
        check(resWiz.applied && resWiz.clearCombatRouteFlags && resWiz.clearMeleeSlot &&
                  resWiz.decrementIncomingTargetSlot.has_value() &&
                  *resWiz.decrementIncomingTargetSlot == 7u && resWiz.transitionToBehavior6,
              "0x0050cf30 entangles wizard, clears flags, decrements melee target incoming, enters beh=6");

        Pe32EntangleCreatureState hermes{};
        hermes.speciesId = 27;
        hermes.health = 100u;
        check(pe32EvaluateEnterEntangledBehavior6(hermes).resetHermes &&
                  !pe32EvaluateEnterEntangledBehavior6(hermes).applied,
              "0x0050cf30 resets species 27 (Hermes) via 0x0050ab30");

        Pe32EntangleCreatureState immune22{};
        immune22.speciesId = 22;
        immune22.health = 100u;
        check(!pe32EvaluateEnterEntangledBehavior6(immune22).applied,
              "0x0050cf30 rejects species 22");

        Pe32EntangleCreatureState petrified{};
        petrified.speciesId = 5;
        petrified.mode = 1u;
        petrified.health = 100u;
        check(!pe32EvaluateEnterEntangledBehavior6(petrified).applied,
              "0x0050cf30 rejects mode != 0");

        Pe32EntangleCreatureState prev8{};
        prev8.speciesId = 5;
        prev8.prevBehavior = 8u;
        prev8.health = 100u;
        check(!pe32EvaluateEnterEntangledBehavior6(prev8).applied,
              "0x0050cf30 rejects prevBehavior == 8");

        Pe32EntangleCreatureState levGround{};
        levGround.speciesId = 5;
        levGround.health = 100u;
        levGround.hasLevitateVisual = true;
        levGround.speciesCanFly = false;
        levGround.wizardEquipMode = 0u;
        check(!pe32EvaluateEnterEntangledBehavior6(levGround).applied,
              "0x0050cf30 rejects unwinged levitating non-Ornithopter target");

        levGround.wizardEquipMode = 3u; // Ornithopter
        check(pe32EvaluateEnterEntangledBehavior6(levGround).applied,
              "0x0050cf30 allows levitating Ornithopter wizard");
    }

    // 8.6 Effect vertical ground-surface drop (0x0048a0c0)
    {
        auto probeFull = [](std::int32_t, std::int32_t, std::int32_t z) -> Pe32GroundDropCellInfo {
            if (z == 1)
                return {5u, 0x10}; // full-height solid block at z=1
            return {0u, 0};
        };
        const auto dropFull = pe32DropEffectToGroundSurface({3, 3, 4}, {8, 8, 6}, probeFull);
        check(!dropFull.released && dropFull.landedCell == Pe32TileCoord3{3, 3, 2} &&
                  dropFull.fineZ == 32,
              "0x0048a0c0 drops through air to full block z=1, lifts to z=2, fineZ=32");

        auto probePartial = [](std::int32_t, std::int32_t,
                               std::int32_t z) -> Pe32GroundDropCellInfo {
            if (z == 2)
                return {9u, 8}; // half-height slab at z=2
            return {0u, 0};
        };
        const auto dropPart = pe32DropEffectToGroundSurface({3, 3, 5}, {8, 8, 6}, probePartial);
        check(!dropPart.released && dropPart.landedCell == Pe32TileCoord3{3, 3, 2} &&
                  dropPart.fineZ == 40,
              "0x0048a0c0 snaps onto partial block z=2 with fineZ = 2*16 + 8 = 40");

        auto probeTopSolid = [](std::int32_t, std::int32_t,
                                std::int32_t z) -> Pe32GroundDropCellInfo {
            if (z == 5)
                return {5u, 0x10}; // full block at mapZ - 1 -> lift hits z=6 == mapZ -> release!
            return {0u, 0};
        };
        const auto dropRel = pe32DropEffectToGroundSurface({3, 3, 5}, {8, 8, 6}, probeTopSolid);
        check(dropRel.released, "0x0048a0c0 releases effect when lifted z >= mapZ");
    }
}

void testGroup1SpellsAndWorldEffects() {
    // 9.1 Creature::EnterTornadoAirborneState (0x00521580) & 0x00492de0 octagonal distance
    {
        check(pe32TornadoVortexOctagonalDistance({5, 5, 1}, {5, 5, 1}, {32, 32, 8}, true) == 0,
              "Same cell has octagonal distance 0 (< 2)");
        check(pe32TornadoVortexOctagonalDistance({5, 5, 1}, {6, 6, 1}, {32, 32, 8}, true) == 1,
              "Diagonal adjacent cell has octagonal distance 1 (< 2)");
        check(pe32TornadoVortexOctagonalDistance({5, 5, 1}, {7, 5, 1}, {32, 32, 8}, true) == 3,
              "2-tile cardinal offset has octagonal distance 2 + 2/2 = 3 (>= 2)");
        check(pe32TornadoVortexOctagonalDistance({0, 5, 1}, {31, 5, 1}, {32, 32, 8}, true) == 1,
              "Toroidal wrap across X=0 seam gives octagonal distance 1 (< 2)");

        Pe32TornadoAirborneCreatureState hermes{};
        hermes.speciesId = 27;
        const auto resHermes = pe32EvaluateEnterTornadoAirborneState(hermes);
        check(resHermes.resetHermes && !resHermes.applied && !resHermes.transitionToBehavior15,
              "0x00521580 resets species 27 (Hermes) via 0x0050ab30");

        Pe32TornadoAirborneCreatureState dying{};
        dying.speciesId = 5;
        dying.prevBehavior = 8u;
        const auto resDying = pe32EvaluateEnterTornadoAirborneState(dying);
        check(!resDying.applied && !resDying.transitionToBehavior15,
              "0x00521580 skips dead/dying creature (+0x5f0 == 8)");

        Pe32TornadoAirborneCreatureState melee{};
        melee.speciesId = 5;
        melee.prevBehavior = 1u;
        melee.hasMeleeSlot = true;
        melee.action = 10u;
        melee.meleeTargetSlot = 4;
        const auto resMelee = pe32EvaluateEnterTornadoAirborneState(melee);
        check(resMelee.applied && resMelee.clearMovementCombatFlags && resMelee.clearMeleeSlot &&
                  resMelee.decrementIncomingTargetSlot.has_value() &&
                  *resMelee.decrementIncomingTargetSlot == 4u && resMelee.transitionToBehavior15,
              "0x00521580 clears flags, decrements melee target +0x668, enters behavior 15");

        Pe32TornadoAirborneCreatureState ranged{};
        ranged.speciesId = 3;
        ranged.prevBehavior = 2u;
        ranged.hasMeleeSlot = true;
        ranged.action = 20u;
        ranged.alternateTargetSlot = 9;
        const auto resRanged = pe32EvaluateEnterTornadoAirborneState(ranged);
        check(resRanged.applied && resRanged.clearMeleeSlot &&
                  resRanged.decrementIncomingTargetSlot.has_value() &&
                  *resRanged.decrementIncomingTargetSlot == 9u && resRanged.transitionToBehavior15,
              "0x00521580 decrements ranged/alt target +0x668 (action 0x14)");
    }

    // 9.2 Spell-vs-EffectType 0x1a (26) counter-interaction (0x00493e20)
    {
        auto headProbe = [](Pe32TileCoord3 c) -> std::uint16_t {
            if (c == Pe32TileCoord3{4, 5, 2})
                return 3u;
            return kPe32MapCellEffectListEmpty;
        };
        auto nodeLookup = [](std::uint16_t id) -> std::optional<Pe32CellEffectNode> {
            if (id == 3u)
                return Pe32CellEffectNode{0x0eu, 100, 7u}; // non-0x1a effect -> follow link
            if (id == 7u)
                return Pe32CellEffectNode{kPe32EffectTypeGooeyBlobActive, 240, kPe32MapCellEffectListEmpty};
            return std::nullopt;
        };
        // Origin at z=1 full block (tileId=5, class94=0x10) steps up to z=2 and hits node 7
        const auto hitAbove = pe32EvaluateSpellCounterEffect1A(
            {4, 5, 1}, {16, 16, 8}, 5u, 0x10, headProbe, nodeLookup);
        check(hitAbove.hit && hitAbove.checkedCell == Pe32TileCoord3{4, 5, 2} &&
                  hitAbove.matchedEffectId == 7u && hitAbove.newRemainingLifetime == 150 &&
                  hitAbove.resetAnimation,
              "0x00493e20 checks z+1 above full block, skips non-0x1a, subtracts 90 from 0x1a");

        // Top layer full block (z+1 == mapZ) returns miss
        const auto oob = pe32EvaluateSpellCounterEffect1A(
            {4, 5, 7}, {16, 16, 8}, 5u, 0x10, headProbe, nodeLookup);
        check(!oob.hit, "0x00493e20 returns false when z+1 >= mapZ");

        // Head == 0 is rejected (exact test cx, cx; je 0x493ee1)
        const auto zeroHead = pe32EvaluateSpellCounterEffect1A(
            {4, 5, 2}, {16, 16, 8}, 0u, 0,
            [](Pe32TileCoord3) -> std::uint16_t { return 0u; }, nodeLookup);
        check(!zeroHead.hit, "0x00493e20 skips head == 0");
    }

    // 9.3 WorldObject::ConvertToFallingEffect3D (0x00543f30)
    {
        Pe32WorldObjectFallSource src{};
        src.cell = {4, 7, 3};
        src.objectTypeId = 17;
        src.payload6a = 101;
        src.payload6e = 202;
        src.payload72 = 303;
        src.payload76 = 404;

        const auto ok = pe32ConvertWorldObjectToFallingEffect3D(src, true);
        check(ok.spawned && ok.destroySourceObject &&
                  ok.effectType == kPe32EffectTypeFallingWorldObject &&
                  ok.startSubcell.x == 144 && ok.startSubcell.y == 240 && ok.startSubcell.z == 48 &&
                  ok.endSubcell.x == 144 && ok.endSubcell.y == 240 && ok.endSubcell.z == 48 &&
                  ok.objectTypeId == 17 && ok.param28 == 1 && ok.param30 == 4 &&
                  ok.payload6a == 101 && ok.payload6e == 202 &&
                  ok.payload72 == 303 && ok.payload76 == 404,
              "0x00543f30 builds EffectType 0x3d at (x*32+16,y*32+16,z*16) copying +2a/+6a/+6e/+72/+76");

        const auto noSlot = pe32ConvertWorldObjectToFallingEffect3D(src, false);
        check(!noSlot.spawned && !noSlot.destroySourceObject,
              "0x00543f30 does not destroy source WorldObject when effect pool allocation fails");
    }

    // 9.4 Vertical multi-tile effect sway (0x00493010)
    {
        std::vector<Pe32VerticalSwayChild> children = {
            {2, 100, 200}, // dz = 0 -> amp -1
            {3, 100, 200}, // dz = 1 -> amp 3
            {11, 100, 200}, // dz = 9 -> amp 12
        };
        std::int32_t phase = 7; // wraps 7+1 -> 0 on first call (sign -1)
        for (int step = 0; step < 8; ++step)
            phase = pe32StepVerticalMultiTileSway(phase, 0, 2, children);
        check(phase == 7 && children[0].subX == 100 && children[1].subX == 100 &&
                  children[2].subX == 100 && children[0].subY == 200,
              "0x00493010 completes 8-phase X sway cycle with zero net drift");

        // Single step with axis != 0 modifies subY only
        phase = pe32StepVerticalMultiTileSway(1, 1, 2, children); // phase -> 2 (sign +1)
        check(phase == 2 && children[0].subY == 199 && children[1].subY == 203 &&
                  children[2].subY == 212 && children[0].subX == 100,
              "0x00493010 axis!=0 applies exact amp*sign delta to subY");
    }

    // 9.5 & 9.6 Effect::LinkToMapCell (0x004882b0) & Effect::StepUpOneZCell (0x004937c0)
    {
        std::vector<Pe32EffectLinkNode> pool(10u);
        Pe32EffectMapCellLinkState cell0{};
        cell0.links8 = 0x00ffu;
        check(pe32LinkEffectToMapCell(cell0, 2u, pool) && cell0.effectHead == 2u &&
                  cell0.links8 == 0x007fu,
              "0x004882b0 links head effect and clears cell+0x8 bit 0x80");
        cell0.links8 = 0x00ffu;
        check(pe32LinkEffectToMapCell(cell0, 5u, pool) && pool[2].nextEffectId == 5u &&
                  pool[5].nextEffectId == kPe32MapCellEffectListEmpty && cell0.links8 == 0x007fu,
              "0x004882b0 appends second effect to tail and clears cell+0x8 bit 0x80");

        Pe32EffectMapCellLinkState blocked{};
        blocked.flagsA = kPe32MapCellBlockEffectLinkFlag;
        blocked.links8 = 0x00ffu;
        check(!pe32LinkEffectToMapCell(blocked, 7u, pool) &&
                  blocked.effectHead == kPe32MapCellEffectListEmpty && blocked.links8 == 0x00ffu,
              "0x004882b0 refuses linking when cell+0xa bit 0x4000 is set");

        Pe32EffectMapCellLinkState cellAbove{};
        cellAbove.links8 = 0x0080u;
        const auto stepOk = pe32StepEffectUpOneZCell({3, 4, 2}, 8, 5u, cell0, cellAbove, 11u, pool);
        check(stepOk.stepped && stepOk.linkedNewCell &&
                  stepOk.newCell == Pe32TileCoord3{3, 4, 3} && stepOk.newSubZ == 48 &&
                  stepOk.newTileId == 11u && pool[2].nextEffectId == kPe32MapCellEffectListEmpty &&
                  cellAbove.effectHead == 5u && cellAbove.links8 == 0x0000u,
              "0x004937c0 unlinks old cell, increments z, updates subZ=z*16, relinks new cell");

        const auto stepTop = pe32StepEffectUpOneZCell({3, 4, 7}, 8, 5u, cellAbove, cell0, 0u, pool);
        check(!stepTop.stepped && cellAbove.effectHead == 5u,
              "0x004937c0 is a no-op when z + 1 >= mapZ");
    }
}

void testPriority1ForcedMoveAndBlastLt100B() {
    // 1. 0x00522970 Creature::ApplyTimedForcedMove (Terror / Totem of Fear)
    {
        Pe32ForcedMoveState fm{};
        check(!pe32ApplyTimedForcedMove(fm, kPe32SpeciesSpyingEye, 25) &&
                  fm.blockDE3 == 0u && fm.block963 == 0 && fm.readiness6ac == 0u,
              "0x00522970 must reject Spying Eye (species 22 / 0x16) without mutation");

        check(pe32ApplyTimedForcedMove(fm, 5u, 40) &&
                  fm.blockDE3 == 1u && fm.block963 == 40 && fm.readiness6ac == 1u &&
                  fm.block962 == 0u,
              "0x00522970 must store durationTicks in +0x963 and set +0xde3/+0x6ac");

        check(!pe32ApplyTimedForcedMove(fm, 5u, 99) && fm.block963 == 40,
              "0x00522970 must reject when +0xde3 is already non-zero");
    }

    // 2. 0x005229d0 Creature::ApplyFlaggedForcedMove (Lorelei / spell forced move)
    {
        Pe32ForcedMoveState fm{};
        check(pe32ApplyFlaggedForcedMove(fm) &&
                  fm.block962 == 1u && fm.blockDE3 == 1u && fm.readiness6ac == 1u,
              "0x005229d0 must set byte +0x962 = 1, +0xde3 = 1, +0x6ac = 1");
        check(!pe32ApplyFlaggedForcedMove(fm),
              "0x005229d0 must reject when +0xde3 is already non-zero");
    }

    // 3. 0x00522a20 Creature::SetForcedMoveFlag (Tornado / forced-move reset)
    {
        Pe32ForcedMoveState fm{1u, 1u, 33, 0u};
        pe32SetForcedMoveFlag(fm, 2u);
        check(fm.blockDE3 == 2u && fm.readiness6ac == 1u &&
                  fm.block962 == 1u && fm.block963 == 33,
              "0x00522a20 non-zero writes +0xde3 and sets +0x6ac = 1 without clearing +0x962/+0x963");
        pe32SetForcedMoveFlag(fm, 0u);
        check(fm.blockDE3 == 0u && fm.block962 == 0u && fm.block963 == 0,
              "0x00522a20 zero clears +0xde3, +0x962, and +0x963");
    }

    // 4. 0x0049f650 Blast::TickCountdownAndDetonate
    {
        Pe32BlastTriggerState blast{true, {11, 14, 2}, 2};
        const auto t1 = pe32TickBlastCountdown(blast);
        check(!t1.detonated && t1.remainingCountdown == 1 && t1.soundId == 0u && blast.active,
              "0x0049f650 decrements countdown 2->1 without detonating");

        const auto t2 = pe32TickBlastCountdown(blast);
        check(t2.detonated && t2.invokeRadialBlast && t2.invokeTerrainDamage &&
                  t2.soundId == kPe32SoundBlastExplode && t2.soundId == 1013u &&
                  t2.soundPos == Pe32TileCoord3{11, 14, 2} && t2.remainingCountdown == 0 &&
                  !blast.active,
              "0x0049f650 detonates on 1->0, emits sound 1013 (0x3f5) at XYZ, clears active");

        const auto t3 = pe32TickBlastCountdown(blast);
        check(!t3.detonated && t3.remainingCountdown == 0 && blast.countdown == 0,
              "0x0049f650 countdown <= 0 is a strict no-op");
    }
}

void testBatch3EffectManagerCastAndBlastHelpersLt100B() {
    // 1. 0x0049cec0 / 0x0049cf90 / 0x0049cfb0 / 0x0049d010 / 0x0049d020 EffectManager pool iterators
    {
        std::vector<Pe32EffectPoolSlotMeta> pool(130u);
        for (auto& s : pool) {
            s.active = true;
            s.effectType = 0x10u;
        }
        pool[2].active = false;
        pool[2].reservedFlag20e = true; // blocked by +0x20e
        pool[4].active = false;
        pool[4].reservedFlag20e = false; // first low free slot
        pool[11].effectType = 0x1au;
        pool[15].active = false;
        pool[15].effectType = 0x1au;
        pool[19].effectType = 0x1au;
        pool[126].active = false;
        pool[126].reservedFlag20e = true;
        pool[128].active = false;
        pool[128].reservedFlag20e = false;

        const auto lowFree = pe32EffectPoolAllocFreeLow125(pool);
        check(lowFree.has_value() && *lowFree == 4u,
              "0x0049cec0 allocates first slot < 125 with active==0 && flag20e==0");

        std::size_t cursor = 0u;
        const auto m1 = pe32EffectPoolNextActiveOfType(pool, 25u, 0x1au, cursor);
        const auto m2 = pe32EffectPoolNextActiveOfType(pool, 25u, 0x1au, cursor);
        const auto m3 = pe32EffectPoolNextActiveOfType(pool, 25u, 0x1au, cursor);
        check(m1.has_value() && *m1 == 11u && m2.has_value() && *m2 == 19u && !m3.has_value(),
              "0x0049cfb0 iterates active slots matching effectType below activeBound444");

        std::size_t highCursor = kPe32EffectLowReservedSlots;
        const auto hiFree = pe32EffectPoolNextFreeFromCursor(pool, highCursor);
        const auto hiNone = pe32EffectPoolNextFreeFromCursor(pool, highCursor);
        check(hiFree.has_value() && *hiFree == 128u && !hiNone.has_value(),
              "0x0049d020 scans slots >= 125 for active==0 && flag20e==0");
    }

    // 2. 0x0049a8b0 Effect::SetGravityArmed222
    {
        Pe32EffectPoolSlotMeta slot{};
        slot.gravityArmed222 = 0;
        slot.fallSpeed226 = 9;
        pe32SetEffectGravityArmed222(slot, 0);
        check(slot.fallSpeed226 == 9, "0x0049a8b0 no-op when value unchanged");
        pe32SetEffectGravityArmed222(slot, 1);
        check(slot.gravityArmed222 == 1 && slot.fallSpeed226 == 0,
              "0x0049a8b0 updates +0x222 and clears fallSpeed +0x226 on change");
    }

    // 3. 0x00491280 Spell::BuildCastPacket22B
    {
        const auto pkt = pe32BuildCastPacket22B(0x11223344u, 0x22334455u, 0x33445566u,
                                                0x44556677u, 0x55667788u);
        check(pkt.size() == 22u && pkt[0] == 0x66u && pkt[3] == 0x33u &&
                  pkt[4] == 0x55u && pkt[8] == 0x77u && pkt[12] == 0x88u &&
                  pkt[16] == 0u && pkt[17] == 0x44u && pkt[20] == 0x11u && pkt[21] == 0u,
              "0x00491280 packs exact 22-byte cast descriptor layout");
    }

    // 4. 0x0049f610 BlastTrigger::Init + 0x004f3010 Map::MarkTrapNodeTriggered + 0x0057b640 SpellDef reset
    {
        auto b = pe32InitBlastTrigger(7, 8, 2, true, 45, 1, 3);
        check(b.core.active && b.core.position == Pe32TileCoord3{7, 8, 2} &&
                  b.core.countdown == 1 && b.damage == 45 && b.radius == 3,
              "0x0049f610 populates all 7 BlastTrigger fields");
        const auto det = pe32TickBlastCountdown(b.core);
        check(det.detonated && det.soundId == kPe32SoundBlastExplode && !b.core.active,
              "0x0049f610 -> 0x0049f650 roundtrip detonates cleanly");

        std::vector<Pe32MapTrapListNode> traps = {{10, 0}, {42, 0}};
        check(pe32MapMarkTrapNodeTriggered(traps, 42) && traps[1].triggered2c == 1 &&
                  !pe32MapMarkTrapNodeTriggered(traps, 99),
              "0x004f3010 marks matching trap node +0x2c = 1");

        std::array<std::array<std::uint32_t, kPe32SpellDefOwnerKnownMatrixDwords>,
                   kPe32SpellDefTableCount> table{};
        table[0][0] = 1u;
        table[103][63] = 1u;
        pe32ClearSpellDefOwnerKnownAll(table);
        check(table[0][0] == 0u && table[103][63] == 0u,
              "0x0057b640 clears all 104x64 SpellDef ownerKnown entries");
    }
}

void testSlice1AEffectTypeParityRules() {
    // 10.1 ET 42 (0x2a) Totem of Life poison-cure roll (0x00498b73..0x00498be7)
    {
        // Not poisoned -> skipped without evaluating
        const auto noPoison = pe32EvaluateTotemOfLifePoisonCure(false, 99u, 25);
        check(!noPoison.checked && !noPoison.cured,
              "ET 42 skips poison-cure check when target->poisoned (+0x114) == 0");

        // SPELL[65].Strength = 15, MR = 35 -> threshold = floor(1500 / 50) = 30.
        // Exact jbe (<=) means roll == 30 does NOT cure, roll == 31 DOES cure.
        const auto atBound = pe32EvaluateTotemOfLifePoisonCure(true, 30u, 35, 15);
        check(atBound.checked && atBound.resistThresholdPct == 30u && atBound.rollPct == 30u &&
                  !atBound.cured,
              "ET 42 strict > check: roll == threshold (30) does NOT cure poison");

        const auto aboveBound = pe32EvaluateTotemOfLifePoisonCure(true, 31u, 35, 15);
        check(aboveBound.checked && aboveBound.resistThresholdPct == 30u &&
                  aboveBound.rollPct == 31u && aboveBound.cured,
              "ET 42 strict > check: roll == threshold + 1 (31) cures poison");

        // Bit 31 masked before % 100 (0x80000032 -> 50 > 30 -> cured)
        const auto masked = pe32EvaluateTotemOfLifePoisonCure(true, 0x80000032u, 35, 15);
        check(masked.rollPct == 50u && masked.cured,
              "ET 42 masks bit 31 of SIM PRNG word before modulo 100");
    }

    // 10.2 ET 45 (0x2d) 3-mode explosion / 27-cell ignite / blast / Gooey Blob drain (0x0049871a)
    {
        const auto cells = pe32Blast3DNeighborhoodCells({0, 0, 1}, {16, 16, 8}, true);
        check(cells.size() == 27u && cells[0] == Pe32TileCoord3{0, 0, 1} &&
                  cells[1] == Pe32TileCoord3{0, 15, 1} && cells[9] == Pe32TileCoord3{0, 0, 2} &&
                  cells[18] == Pe32TileCoord3{0, 0, 0},
              "ET 45 traverses origin + 26 3D neighbor offsets with toroidal X/Y wrap");

        // Mode 2 -> SpellDispatch
        const auto m2 = pe32EvaluateExplosion45Tick(
            Pe32Explosion45Mode::spellDispatch, {4, 4, 2}, {16, 16, 8}, 0u, 0u, 0u, 0, 20, -1,
            nullptr);
        check(m2.dispatchSpell && !m2.destroyEffect && !m2.transitionToFire14,
              "ET 45 mode 2 routes directly to SpellDispatch (0x0048b0f0)");

        // Mode 1 -> ignite creatures at exact origin + transition to ET 14 Fire
        const auto m1 = pe32EvaluateExplosion45Tick(
            Pe32Explosion45Mode::igniteAndFire, {4, 4, 2}, {16, 16, 8}, 0u, 0u, 0u, 0, 20, 3,
            [](Pe32TileCoord3 c) -> Pe32Explosion45CellOccupant {
                if (c == Pe32TileCoord3{4, 4, 2})
                    return {true, 11u, {4, 4, 2}, 4u};
                if (c == Pe32TileCoord3{5, 4, 2})
                    return {true, 12u, {5, 4, 2}, 4u}; // neighbor pos != origin -> not ignited
                return {};
            });
        check(m1.transitionToFire14 && m1.ignitedCreatureSlots.size() == 1u &&
                  m1.ignitedCreatureSlots[0] == 11u && !m1.destroyEffect,
              "ET 45 mode 1 ignites center-matching creatures and transitions to ET 14");

        // Mode 0 -> terrain burn + midpoint height match + retaliation + Gooey Blob drain (>10 and <=10)
        const auto m0High = pe32EvaluateExplosion45Tick(
            Pe32Explosion45Mode::blastDamageAndBurn, {4, 4, 3}, {16, 16, 8}, 7u, 0x20u,
            kPe32EffectTypeGooeyBlobActive, 50, 25, 4,
            [](Pe32TileCoord3 c) -> Pe32Explosion45CellOccupant {
                if (c == Pe32TileCoord3{4, 4, 2})
                    return {true, 22u, {4, 4, 2}, 2u}; // 2 + (2 >> 1) == 3 == effectZ!
                return {};
            });
        check(m0High.burnCenterTerrain && m0High.damagedCreatureSlot.has_value() &&
                  *m0High.damagedCreatureSlot == 22u && m0High.retaliationTimer == 100 &&
                  m0High.retaliationAttackerId == 5 && m0High.blobDrain.hitBlob &&
                  m0High.blobDrain.newRemainingLifetime == 25 && m0High.blobDrain.resetAnimation &&
                  m0High.destroyEffect,
              "ET 45 mode 0 burns terrain, hits midpoint creature, sets retaliation, drains blob >10");

        // Gooey Blob drain <= 10 subtracts extra 10 and skips animation reset; bit 0x10 blocks drain
        const auto blobLow = pe32EvaluateExplosion45GooeyBlobDrain(
            0x20u, kPe32EffectTypeGooeyBlobActive, 30, 20);
        check(blobLow.hitBlob && blobLow.newRemainingLifetime == 0 && !blobLow.resetAnimation,
              "ET 45 blob drain <= 10 applies extra -10 penalty and skips anim reset");
        const auto blobFireFlag = pe32EvaluateExplosion45GooeyBlobDrain(
            0x30u, kPe32EffectTypeGooeyBlobActive, 30, 20);
        check(!blobFireFlag.hitBlob,
              "ET 45 blob drain skips cells with fire flag 0x10 set");
    }

    // 10.3 ET 57 (0x39) Thrown/Bouncing Artifact Projectile (0x00499082..0x00499320)
    {
        const auto hitC = pe32EvaluateThrownArtifactTick(0, true, true);
        check(hitC.impact == Pe32ThrownArtifactImpactKind::hitCreature &&
                  hitC.applyCreatureImpact && hitC.spawnDroppedArtifact &&
                  hitC.droppedObjectType == kPe32ThrownArtifactObjectType && hitC.destroyEffect,
              "ET 57 res==0 applies creature impact, spawns dropped artifact type 10, destroys");

        const auto hitT = pe32EvaluateThrownArtifactTick(2, false, true);
        check(hitT.impact == Pe32ThrownArtifactImpactKind::hitTerrainOrBound &&
                  !hitT.applyCreatureImpact && hitT.spawnDroppedArtifact && hitT.destroyEffect,
              "ET 57 res in {1,2,3} drops artifact type 10 on terrain/bound hit and destroys");

        const auto flying = pe32EvaluateThrownArtifactTick(-1, false, false);
        check(flying.impact == Pe32ThrownArtifactImpactKind::inFlight && !flying.destroyEffect &&
                  flying.updateOrPlayLoopSound && flying.loopSoundId == kPe32SoundThrownArtifactLoop,
              "ET 57 in-flight maintains looping sound 0x2c6");
    }

    // 10.4 Shared Falling / Waterline Landing Tick (0x00499d75..0x00499e23)
    {
        // Fire crossing below waterLevel=4 (prevZ=4, currentZ=3) extinguishes without splash
        const auto fireExt = pe32EvaluateFallingEffectWaterlineAndLanding(
            true, true, kPe32EffectTypeFireActive, 3, 4u << 4u, 4, 0u);
        check(fireExt.ranGravity && fireExt.extinguishedFire && !fireExt.playSplashSound &&
                  fireExt.landingDispatch == Pe32FallingLandingDispatch::none,
              "0x00499d75 extinguishes ET 14 Fire when crossing below waterLevel");

        // Falling object crossing waterLevel-1 (prevZ=3, currentZ=2, water=4) splashes 0x417 + lands
        const auto splash = pe32EvaluateFallingEffectWaterlineAndLanding(
            true, true, 0x3du, 2, 3u << 4u, 4, 1u);
        check(splash.ranGravity && !splash.extinguishedFire && splash.playSplashSound &&
                  splash.splashSoundId == kPe32SoundWaterSplash &&
                  splash.landingDispatch == Pe32FallingLandingDispatch::impactLanding49a0b0,
              "0x00499d75 plays splash 0x417 crossing waterLevel-1 and dispatches landing case 1");

        const auto surf = pe32EvaluateFallingEffectWaterlineAndLanding(
            true, true, 0x3du, 5, 6u << 4u, 4, 0u);
        check(!surf.playSplashSound &&
                  surf.landingDispatch == Pe32FallingLandingDispatch::surfaceLanding49a240,
              "0x00499d75 case 0 routes to surface landing 0x0049a240");
    }

    // 10.5 ET 64 (0x40) failure mana refund (0x00495aac..0x00495b58)
    {
        const auto refund = pe32EvaluateEffect64CastFailure(true, false, true, 0u, 0, 35);
        check(!refund.succeeded && refund.playFailSound && refund.soundId == kPe32SoundSpellFail &&
                  refund.manaRefundFp8 == 35u * 256u && refund.destroyEffect,
              "ET 64 refunds wizard ManaCost<<8 and plays 0x3f3 on failure");
        const auto noRefundFlag4 = pe32EvaluateEffect64CastFailure(true, false, true, 4u, 0, 35);
        check(noRefundFlag4.manaRefundFp8 == 0u && noRefundFlag4.destroyEffect,
              "ET 64 skips mana refund when flag5c == 4");
    }

    // 10.6 ET 10 & ET 71 SIM PRNG 0x006e1ac8 setup rolls
    {
        check(pe32RollEffect10AnimAdvanceSteps(0x8000000du) == 5u,
              "ET 10 masks bit 31 and takes mod 8");
        const auto v0 = pe32RollEffect71VisualVariant(0u);
        const auto v1 = pe32RollEffect71VisualVariant(1u);
        const auto v2 = pe32RollEffect71VisualVariant(2u);
        check(v0.variantIndex == 0u && v0.spriteTableOffset == (0x14u << 4u) &&
                  v1.variantIndex == 1u && v1.spriteTableOffset == (0x15u << 4u) &&
                  v2.variantIndex == 2u && v2.spriteTableOffset == (0x0du << 4u),
              "ET 71 maps SIM PRNG mod 3 to exact {0x14, 0x15, 0x0d} << 4 sprite offsets");
    }
}

void testPe32SpellHandlersEdgeBranches() {
    const auto emptyProbe = [](std::int32_t, std::int32_t, std::int32_t) {
        return Pe32GooeyBlobSpreadCellInfo{};
    };
    const auto emptySnapProbe = [](std::int32_t, std::int32_t, std::int32_t) {
        return Pe32GroundSnapCellInfo{};
    };
    const auto emptyFireProbe = [](std::int32_t, std::int32_t, std::int32_t) {
        return Pe32FireSpreadCellInfo{};
    };
    // Tangle Vine edge branches: null probe, bad dims, non-toroidal OOB, blocked cell
    check(!pe32SpreadTangleVineDir({0, 0, 1}, 0u, {8, 8, 4}, nullptr, true).spawned,
          "Tangle Vine null probe rejected");
    check(!pe32SpreadTangleVineDir({0, 0, 1}, 0u, {8, 8, 1}, emptyProbe, true).spawned,
          "Tangle Vine mapDims.z <= 1 rejected");
    check(!pe32SpreadTangleVineDir({0, 0, 1}, 0u, {8, 8, 4}, emptyProbe, false).spawned,
          "Tangle Vine non-toroidal OOB returns !spawned");
    check(!pe32SpreadTangleVineDir({4, 4, 1}, 2u, {8, 8, 4}, emptyProbe, false).spawned,
          "Tangle Vine empty air without walkable floor returns !spawned");

    // SnapToNearestValidGroundCell25 edge branches: null probe, bad dims, all-blocked failure
    check(!pe32SnapToNearestValidGroundCell25({2, 2, 1}, {8, 8, 4}, nullptr, true).found,
          "Snap25 null probe rejected");
    check(!pe32SnapToNearestValidGroundCell25({2, 2, 1}, {8, 8, 1}, emptySnapProbe, true).found,
          "Snap25 mapDims.z <= 1 rejected");
    check(!pe32SnapToNearestValidGroundCell25({2, 2, 1}, {8, 8, 4}, emptySnapProbe, false).found,
          "Snap25 returns !found when no valid ground cell exists");

    // Scythian Bow target selection edge branches: bad range, null clearShot, ineligible forced target
    check(pe32ScythianBowRangeFine(0) == 0, "Scythian Bow non-positive damage -> 0 fine range");
    check(!pe32ScythianBowUsesBallisticArc(10, 0), "Scythian Bow rangeFine <= 0 -> false");
    std::vector<Pe32ScythianBowCandidate> cands = {
        {1u, 3, 96, 0, 1, false, true, true},   // inactive/dead forced candidate
        {2u, 4, 128, 80, 1, true, false, true}, // non-hostile candidate
        {3u, 5, 160, 80, 1, true, true, false}, // invisible candidate
        {4u, 5, 160, 80, 1, true, true, true},  // valid candidate (blocked clearShot on first call)
        {5u, 6, 192, 40, 24, true, true, true}, // valid wizard fallback
    };
    check(!pe32SelectScythianBowTarget(cands, std::nullopt, false, 0, nullptr,
                                       [](std::uint32_t, bool) { return true; }).found,
          "Scythian Bow rangeFine <= 0 returns !found");
    check(!pe32SelectScythianBowTarget(cands, std::nullopt, false, 288, nullptr, nullptr).found,
          "Scythian Bow null hasClearShot returns !found");
    const auto fallbackPick = pe32SelectScythianBowTarget(
        cands, 1u, true, 288, nullptr,
        [](std::uint32_t slot, bool) { return slot != 4u; });
    check(fallbackPick.found && fallbackPick.targetSlot == 5u,
          "Scythian Bow skips dead forced target and blocked candidate to pick slot 5");

    // Fire placement & ground drop null/bad-dim guards
    check(!pe32EvaluateFireSpread({1, 1, 1}, {0, 8, 4}, 0u, 0u, emptyFireProbe).spread,
          "Fire spread bad mapDims rejected");
    check(!pe32ValidateAndDropFirePlacement({1, 1, 1}, {8, 8, 4}, 0, nullptr).valid,
          "Fire placement null probe rejected");
    check(pe32DropEffectToGroundSurface({1, 1, 1}, {8, 8, 4}, nullptr).released,
          "DropEffectToGroundSurface null probe releases effect");
}

void testSlice1ETotemPlacementAndWarmup() {
    // 0x0048fdd0 / 0x004906f0: exact 28-case totem pillar specs
    const auto fear = pe32TotemPillarSpec(91u);
    check(fear.valid && fear.baseTileId == 0x14du && fear.pillarHeight == 6 && fear.placementHeadroom == 6,
          "Totem of Fear (91) spec: base 0x14d, h=6, headroom=6");
    const auto life = pe32TotemPillarSpec(69u);
    check(life.valid && life.baseTileId == 0x153u && life.pillarHeight == 6 && life.placementHeadroom == 8,
          "Totem of Life (69) spec: base 0x153, h=6, headroom=8");
    const auto guard = pe32TotemPillarSpec(70u);
    check(guard.valid && guard.baseTileId == 0x159u && guard.pillarHeight == 7 && guard.placementHeadroom == 8,
          "Guardian (70) spec: base 0x159, h=7, headroom=8");
    const auto lorelei = pe32TotemPillarSpec(92u);
    check(lorelei.valid && lorelei.baseTileId == 0x160u && lorelei.pillarHeight == 7 && lorelei.placementHeadroom == 7,
          "Lorelei (92) spec: base 0x160, h=7, headroom=7");
    const auto pest = pe32TotemPillarSpec(65u);
    check(pest.valid && pest.baseTileId == 0x167u && pest.pillarHeight == 7 && pest.placementHeadroom == 7,
          "Pestilence (65) spec: base 0x167, h=7, headroom=7");
    check(!pe32TotemPillarSpec(66u).valid && !pe32TotemPillarSpec(58u).valid,
          "Non-totem spells rejected by 0x0048fdd0/0x004906f0");

    // 0x004906f0 placement validation
    auto allAir = [](std::int32_t) { return true; };
    const auto okLife = pe32ValidateTotemPlacement(69u, 2, 16, false, 1u, 1u, allAir);
    check(okLife.valid && !okLife.stackedOnExistingTotem && okLife.initialSlice == 0 && okLife.checkedHeadroom == 8,
          "Totem of Life valid on clear 8-cell headroom");
    const auto stacked = pe32ValidateTotemPlacement(69u, 2, 10, false, 1u, 0x155u, allAir);
    check(stacked.valid && stacked.stackedOnExistingTotem && stacked.initialSlice == 1 && stacked.checkedHeadroom == 7,
          "Existing totem below [0x14d..0x16e] sets initialSlice=1 and decrements headroom to 7");
    check(!pe32ValidateTotemPlacement(69u, 2, 10, false, 1u, 1u, allAir).valid,
          "Unstacked Totem of Life at z=2 with mapZ=10 fails headroom 8 (needs z=10)");
    check(!pe32ValidateTotemPlacement(69u, 2, 16, true, 1u, 1u, allAir).valid,
          "Creature-occupied base cell rejected");
    check(!pe32ValidateTotemPlacement(69u, 0, 16, false, 0u, 0u, allAir).valid,
          "Air-over-air at z=0 rejected");
    check(!pe32ValidateTotemPlacement(91u, 2, 16, false, 1u, 1u, [](std::int32_t z) { return z != 5; }).valid,
          "Obstructed ceiling at z=5 rejects Totem of Fear headroom 6");

    // 0x0048fdd0 warmup slice stepping
    const auto s0 = pe32StepTotemWarmupSlice(69u, 0, false, false, true);
    check(!s0.aborted && !s0.completed && !s0.playRiseSound && s0.cancelFireAndBlob &&
          s0.writtenTileId == 0x153u && s0.nextSlice == 1,
          "Totem of Life slice 0 writes 0x153, cancels Fire/Blob, no rise sound yet");
    const auto s1 = pe32StepTotemWarmupSlice(69u, 1, false, false, false);
    check(!s1.aborted && !s1.completed && s1.playRiseSound && s1.soundId == kPe32SoundTotemRise &&
          s1.writtenTileId == 0x154u && s1.nextSlice == 2,
          "Totem of Life slice 1 plays sound 0x2d7 (727) and writes 0x154");
    const auto s5 = pe32StepTotemWarmupSlice(69u, 5, false, false, false);
    check(!s5.aborted && s5.completed && s5.writtenTileId == 0x158u && s5.nextSlice == 6,
          "Totem of Life completes on slice 5 (height 6)");
    check(pe32StepTotemWarmupSlice(65u, 2, true, false, false).aborted,
          "Item on cell aborts totem warmup");
    check(pe32StepTotemWarmupSlice(65u, 2, false, true, false).aborted,
          "Creature on cell aborts totem warmup");

    // GAP-512B-02 (0x004915d0 Effect::CanPlaceTotem): 1x1 placement, base vs upper totem slice,
    // and 8-neighbor dz in [-8..+7] adjacent totem exclusion.
    auto emptyTile = [](std::int32_t, std::int32_t, std::int32_t) -> std::uint16_t { return 0u; };
    check(!pe32CanPlaceTotem({4, 4, 2}, {16, 16, 16}, false, emptyTile, true),
          "0x004915d0 rejects when 1x1 Map::CanPlace fails");
    check(pe32CanPlaceTotem({4, 4, 2}, {16, 16, 16}, true, emptyTile, true),
          "0x004915d0 accepts open clear cell with no adjacent totems");
    for (std::uint16_t baseTile : {std::uint16_t(0x14du), std::uint16_t(0x153u),
                                   std::uint16_t(0x159u), std::uint16_t(0x160u),
                                   std::uint16_t(0x167u)}) {
        auto onBase = [baseTile](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint16_t {
            return (x == 4 && y == 4 && z == 1) ? baseTile : 0u;
        };
        check(pe32CanPlaceTotem({4, 4, 2}, {16, 16, 16}, true, onBase, true),
              "0x004915d0 permits air base cell supported by any of the 5 totem base tiles");
    }
    auto onUpperSlice = [](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint16_t {
        return (x == 4 && y == 4 && z == 1) ? 0x154u : 0u; // upper slice of Totem of Life
    };
    check(!pe32CanPlaceTotem({4, 4, 2}, {16, 16, 16}, true, onUpperSlice, true),
          "0x004915d0 rejects upper totem slice support tile (0x154)");
    auto adjTotemInWindow = [](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint16_t {
        return (x == 15 && y == 0 && z == 9) ? 0x159u : 0u; // wraps (-1, 0) from (0, 0, 2) at dz=+7
    };
    check(!pe32CanPlaceTotem({0, 0, 2}, {16, 16, 16}, true, adjTotemInWindow, true),
          "0x004915d0 rejects toroidal adjacent totem tile at dz = +7");
    auto adjTotemOutOfWindow = [](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint16_t {
        return (x == 15 && y == 0 && z == 10) ? 0x159u : 0u; // dz = +8 (outside [-8..+7])
    };
    check(pe32CanPlaceTotem({0, 0, 2}, {16, 16, 16}, true, adjTotemOutOfWindow, true),
          "0x004915d0 allows adjacent totem tile strictly outside dz = [-8..+7]");
}

void testWave5AndUpperBandSpellHandlers() {
    // 1. 0x0048fdd0 + 0x00490174 (1-2KB #60 G08) totem warmup slice with Z relink
    {
        std::vector<Pe32EffectLinkNode> pool(10u);
        Pe32EffectMapCellLinkState cellCur{};
        Pe32EffectMapCellLinkState cellNext{};
        check(pe32LinkEffectToMapCell(cellCur, 4u, pool), "seed totem link at z=2");

        const auto r0 = pe32StepTotemWarmupSliceWithRelink(
            69u, 0, {3, 4, 2}, 10, false, false, true, 4u, cellCur, cellNext, 0u, pool);
        check(!r0.slice.aborted && !r0.slice.completed && r0.slice.writtenTileId == 0x153u &&
                  r0.relink.stepped && r0.relink.linkedNewCell &&
                  r0.relink.newCell == Pe32TileCoord3{3, 4, 3} && r0.relink.newSubZ == 48 &&
                  cellCur.effectHead == kPe32MapCellEffectListEmpty && cellNext.effectHead == 4u,
              "0x00490174 relinks continuing totem slice upward z->z+1");

        // Final slice completes without relinking further upward
        Pe32EffectMapCellLinkState cellAbove{};
        const auto rFinal = pe32StepTotemWarmupSliceWithRelink(
            69u, 5, {3, 4, 3}, 10, false, false, false, 4u, cellNext, cellAbove, 0u, pool);
        check(!rFinal.slice.aborted && rFinal.slice.completed && !rFinal.relink.stepped &&
                  cellNext.effectHead == 4u && cellAbove.effectHead == kPe32MapCellEffectListEmpty,
              "0x00490174 does not relink past final totem slice");

        // Aborted slice skips relink
        const auto rAbort = pe32StepTotemWarmupSliceWithRelink(
            69u, 1, {3, 4, 3}, 10, false, true, false, 4u, cellNext, cellAbove, 0u, pool);
        check(rAbort.slice.aborted && !rAbort.relink.stepped,
              "0x00490174 skips relink when warmup slice aborts");
    }

    // 2. 0x00492b40 (#094) Effect::SpinupTornado
    {
        // Ceiling cap on level 0 -> 1
        Pe32TornadoSpinupState ceilSt{};
        ceilSt.originTile = {4, 4, 5};
        ceilSt.level = 0;
        ceilSt.maxQuads = 36;
        const auto ceilRes = pe32SpinupTornadoTick(
            ceilSt, {16, 16, 6}, []() -> std::optional<std::int32_t> { return 1; });
        check(ceilRes.cappedByCeilingOrPool && ceilRes.spawns.empty() && ceilSt.maxQuads == 0,
              "0x00492b40 caps maxQuads when originZ + 1 >= mapZ");

        // Normal 4-quad spiral with toroidal wrap, dx==1/dy==-1 offset adjustment, rotation=1
        Pe32TornadoSpinupState st{};
        st.originTile = {0, 0, 2};
        st.level = 0;
        st.spawnedCount = 0;
        st.maxQuads = 36;
        st.quadIndex = 0;
        st.groundClass94 = 7;
        st.cameraRotation = 1u;
        std::int32_t nextSlot = 10;
        const auto tick = pe32SpinupTornadoTick(
            st, {16, 16, 10}, [&]() -> std::optional<std::int32_t> { return nextSlot++; });
        check(!tick.cappedByCeilingOrPool && tick.spawns.size() == 4u &&
                  st.spawnedCount == 4 && st.quadIndex == 0 && st.level == 2,
              "0x00492b40 bumps level 0->1, spawns 4 quads, and advances level 1->2 on quad wrap");
        // Quad 0: (-1,-1) -> wrapped (15,15), dy==-1 -> subY=(15*32+16)+1=497, level=1 -> subZ=(2+1)*16=48, rot=1 -> sprite 3
        check(tick.spawns[0].subPos.x == 15 * 32 + 16 && tick.spawns[0].subPos.y == 15 * 32 + 17 &&
                  tick.spawns[0].subPos.z == 48 && tick.spawns[0].spriteIndex == 3,
              "0x00492b40 quad 0 applies toroidal wrap, dy==-1 +1, level=1 subZ=48, rot=1 sprite 3");
        // Quad 2: (+1,+1) -> wrapped (1,1), dx==1 -> subX=(1*32+16)-1=47, subY=48, sprite = 2+((2+1)&3) = 5
        check(tick.spawns[2].subPos.x == 47 && tick.spawns[2].subPos.y == 48 &&
                  tick.spawns[2].spriteIndex == 5,
              "0x00492b40 quad 2 applies dx==1 -1 adjustment and sprite 5");

        // Pool exhaustion caps maxQuads = spawnedCount
        std::int32_t avail = 2;
        const auto poolCap = pe32SpinupTornadoTick(
            st, {16, 16, 10}, [&]() -> std::optional<std::int32_t> {
                return avail-- > 0 ? std::optional<std::int32_t>{99} : std::nullopt;
            });
        check(poolCap.cappedByCeilingOrPool && poolCap.spawns.size() == 2u &&
                  st.maxQuads == st.spawnedCount && st.spawnedCount == 6,
              "0x00492b40 caps maxQuads on child pool exhaustion");
    }

    // 5. 0x004908a0 G08 (1-2KB #21) Spell journal discovery + 20-entry cap
    {
        Pe32SpellJournalState journal{};
        check(!pe32RecordAuraSpellJournalDiscovery(journal, 71u, false) &&
                  journal.popupQueue.empty(),
              "0x00490e1f ignores non-player aura target");
        check(pe32RecordAuraSpellJournalDiscovery(journal, 71u, true) &&
                  journal.discoveredSpells[71u] == 1u && journal.popupQueue.size() == 1u,
              "0x00490e1f records new player spell discovery");
        check(!pe32RecordAuraSpellJournalDiscovery(journal, 71u, true) &&
                  journal.popupQueue.size() == 1u,
              "0x00490e1f deduplicates already-discovered spell");
        for (std::uint32_t s = 1u; s <= 25u; ++s)
            (void)pe32RecordAuraSpellJournalDiscovery(journal, s, true);
        check(journal.popupQueue.size() == kPe32SpellJournalPopupCap &&
                  journal.discoveredSpells[25u] == 1u,
              "0x00490e1f caps popup queue at 20 while still recording discovery bits");
        // 512B-1KB #20 G03 (0x00490f8a): Guardian Totem incremental scan batch cap at 125.
        const auto b0 = pe32ComputeGuardianScanBatch(0u, 20); // step = floor(20*125/100) = 25
        check(b0.startSlot == 0u && b0.endSlot == 25u && b0.nextCursor == 25u && !b0.wrapped,
              "0x00490f8a keeps end < 125 and advances cursor incrementally");
        const auto b1 = pe32ComputeGuardianScanBatch(110u, 20); // 110 + 25 = 135 >= 125
        check(b1.startSlot == 110u && b1.endSlot == 125u && b1.nextCursor == 0u && b1.wrapped,
              "0x00490f8a clamps end at 125 and wraps cursor to 0");

        // 512B-1KB #23 G08 (0x00467a2f): Syrinx Pipes local-player visibility particle burst.
        check(pe32SyrinxCharmParticleCount(false, 2u, 3u) == 0u,
              "0x00467a2f skips charm particle burst when creature hidden from local player");
        check(pe32SyrinxCharmParticleCount(true, 1u, 2u) == (1u * (2u + 1u) + 1u) * 6u &&
                  pe32SyrinxCharmParticleCount(true, 2u, 3u) == (2u * (3u + 1u) + 1u) * 6u,
              "0x00467a2f computes (width*(height+1)+1)*6 charm particles when visible");

        // 512B-1KB #88 G02/G03 (0x0048adbf/0x0048addb): Gooey Blob 2x2 mid-move route relocation.
        const auto statWrap = pe32EvaluateGooeyBlob2x2Wrap(
            {4, 5, 2}, 2u, 0u, 440, 60, {16, 16, 8}, true, false, {9, 9, 2});
        check(statWrap.expanded && !statWrap.relocatedParent &&
                  statWrap.coveredCells[0] == Pe32TileCoord3{4, 5, 2} &&
                  statWrap.childStrength == 380,
              "0x0048adbf stationary 2x2 keeps creature root");
        const auto moveWrap = pe32EvaluateGooeyBlob2x2Wrap(
            {4, 5, 2}, 2u, 0u, 440, 60, {16, 16, 8}, true, true, {5, 6, 2});
        check(moveWrap.expanded && moveWrap.relocatedParent &&
                  moveWrap.coveredCells[0] == Pe32TileCoord3{5, 6, 2} &&
                  moveWrap.coveredCells[1] == Pe32TileCoord3{6, 6, 2} &&
                  moveWrap.coveredCells[2] == Pe32TileCoord3{5, 7, 2} &&
                  moveWrap.coveredCells[3] == Pe32TileCoord3{6, 7, 2},
              "0x0048adbf/0x0048addb mid-move 2x2 relocates parent to active route step");
    }

    // 6. 0x00520100 G07 (1-2KB #64) +0x678 parent-chain 2-slot task credit pair
    {
        auto lookup = [](std::int32_t id) -> Pe32TaskCreditNode {
            if (id == 10)
                return {3, 20};
            if (id == 20)
                return {7, -1};
            if (id == 30)
                return {9, 30}; // self-cycle guard
            return {-1, -1};
        };
        const auto pair = pe32ResolveExplosionTaskCreditPair(10, lookup);
        check(pair[0] == 3 && pair[1] == 7,
              "0x00520411 walks +0x678 parent chain to populate 2-slot credit pair");
        const auto single = pe32ResolveExplosionTaskCreditPair(20, lookup);
        check(single[0] == 7 && single[1] == -1,
              "0x00520411 leaves second slot -1 when no parent exists");
        const auto cyc = pe32ResolveExplosionTaskCreditPair(30, lookup);
        check(cyc[0] == 9 && cyc[1] == -1,
              "0x00520411 prevents infinite self-cycle on +0x678");
    }

    // #76 0x0048aa50 G01/G06: pe32EvaluateGooeyBlobSpreadLazy draws PRNG ONLY when
    // remainingTicks >= spellStrength AND walkable candidateCount > 0.
    {
        unsigned prngDraws = 0u;
        auto nextPrng = [&]() -> std::uint32_t {
            ++prngDraws;
            return 3u;
        };
        auto walkableProbe = [](std::int32_t, std::int32_t, std::int32_t z) -> Pe32GooeyBlobSpreadCellInfo {
            if (z == 0)
                return {1u, kPe32GooeyBlobWalkableFlag, kPe32GooeyBlobFullBlockHeight};
            return {0u, 0u, 0u};
        };
        auto blockedProbe = [](std::int32_t, std::int32_t, std::int32_t) -> Pe32GooeyBlobSpreadCellInfo {
            return {0u, 0u, 0u};
        };

        // (a) remainingTicks < spellStrength -> 0 PRNG draws.
        const auto lowLife = pe32EvaluateGooeyBlobSpreadLazy(
            {4, 4, 1}, {16, 16, 4}, 10u, 100, 18u, nextPrng, walkableProbe, true);
        check(!lowLife.spread && prngDraws == 0u,
              "0x0048aa91 G01: remainingTicks < spellStrength must not draw PRNG");

        // (b) 0 walkable candidates -> 0 PRNG draws.
        const auto noCands = pe32EvaluateGooeyBlobSpreadLazy(
            {4, 4, 1}, {16, 16, 4}, 50u, 100, 18u, nextPrng, blockedProbe, true);
        check(!noCands.spread && noCands.candidateCount == 0u && prngDraws == 0u,
              "0x0048abf8 G06: zero candidates must not draw PRNG");

        // (c) valid candidates -> exactly 1 PRNG draw and spreads cleanly.
        const auto okSpread = pe32EvaluateGooeyBlobSpreadLazy(
            {4, 4, 1}, {16, 16, 4}, 50u, 100, 18u, nextPrng, walkableProbe, true);
        check(okSpread.spread && okSpread.candidateCount == 8u && prngDraws == 1u &&
                  okSpread.childDuration == 82,
              "0x0048aa50: valid spread must draw exactly 1 PRNG word and set decayed duration");
    }

    // 0x00483f80 / 0x0048eb40: pe32SampleEffectCircleOffset exact PE32 totalSpanSum - nonEmptyRows
    // sentinel math (radius 3 Storm Lightning / Meteor Shower circle table).
    {
        // Radius 3: pe32Hi = totalSpanSum - nonEmptyRows, samples 1 + (raw % (pe32Hi - 1)).
        const auto table = pe32BuildEffectCircleSpanTable(3);
        std::int32_t nonEmptyRows = 0;
        for (const auto& span : table.rows)
            if (!span.empty())
                ++nonEmptyRows;
        const std::uint32_t period = static_cast<std::uint32_t>(table.totalSpanSum - nonEmptyRows - 1);
        const auto p0 = pe32SampleEffectCircleOffset(3, 0u);
        const auto pExpected0 = pe32EffectCircleGetNthCell(table, 1);
        check(p0.first == pExpected0.first && p0.second == pExpected0.second,
              "0x00483f80: pe32SampleEffectCircleOffset(3, 0) must select 1-based cell index 1");
        const auto pLast = pe32SampleEffectCircleOffset(3, period - 1u);
        check(pLast.first * pLast.first + pLast.second * pLast.second <= 9,
              "0x00483f80: pe32SampleEffectCircleOffset(3, period-1) must lie inside radius-3 disk");
        const auto pWrap = pe32SampleEffectCircleOffset(3, period);
        check(pWrap.first == p0.first && pWrap.second == p0.second,
              "0x00483f80: pe32SampleEffectCircleOffset must wrap modulo (totalSpanSum - nonEmptyRows - 1)");
    }
}

} // namespace

int main() try {
    testSharedHelpersAndCheckResist();
    testDebuffsAndControlHandlers();
    testNecromancyHazardsAndJudgement();
    testTotemsEquipmentLuciferAndSpell102();
    testGroupAEffectSubHandlers();
    testGroup2SpellAndHazardMechanics();
    testGroup1SpellsAndWorldEffects();
    testPriority1ForcedMoveAndBlastLt100B();
    testBatch3EffectManagerCastAndBlastHelpersLt100B();
    testSlice1AEffectTypeParityRules();
    testPe32SpellHandlersEdgeBranches();
    testSlice1ETotemPlacementAndWarmup();
    testWave5AndUpperBandSpellHandlers();
    std::cout << "pe32-spell-handlers-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pe32-spell-handlers-test failed: " << e.what() << '\n';
    return 1;
}
