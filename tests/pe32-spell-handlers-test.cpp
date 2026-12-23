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

    // 3.3 Subversion: wizard species guard + hyperbolic MR check
    const auto subWiz = pe32EvaluateSubversionCast(0u, 8, 25, 0, true);
    check(!subWiz.succeeded && subWiz.rejectedWizardSpecies,
          "Subversion must reject wizard species 25");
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

    // 4.4 Judgement: Damage=75 quirk + wizard exclusion
    const auto jWiz = pe32EvaluateJudgementTarget(0u, 75, 26, 0, true);
    check(!jWiz.banished && jWiz.rejectedWizardSpecies, "Judgement excludes wizard species 26");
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
    // 6.1 Fire spread (0x0048a540): 4-way cardinal + z+1..z-1 search + TTD+0xa0 flammability
    {
        auto probe = [](std::int32_t x, std::int32_t y, std::int32_t z) -> Pe32FireSpreadCellInfo {
            // Origin (0,0,2) already burning (flag 0x10); cardinal dir 3 = (-1,0) wraps to (7,0)
            if (x == 0 && y == 0 && z == 2)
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
        // Direct non-blocked flammable origin targets z+1 without neighbor search
        auto probeDirect = [](std::int32_t, std::int32_t, std::int32_t) -> Pe32FireSpreadCellInfo {
            return {9u, 0u, 60u};
        };
        const auto direct = pe32EvaluateFireSpread({2, 3, 1}, {8, 8, 6}, 0u, 10u, probeDirect);
        check(direct.spread && !direct.searchedNeighbor &&
                  direct.targetCell == Pe32TileCoord3{2, 3, 2},
              "Non-blocked origin spreads directly to z+1");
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

} // namespace

int main() try {
    testSharedHelpersAndCheckResist();
    testDebuffsAndControlHandlers();
    testNecromancyHazardsAndJudgement();
    testTotemsEquipmentLuciferAndSpell102();
    testGroupAEffectSubHandlers();
    std::cout << "pe32-spell-handlers-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pe32-spell-handlers-test failed: " << e.what() << '\n';
    return 1;
}
