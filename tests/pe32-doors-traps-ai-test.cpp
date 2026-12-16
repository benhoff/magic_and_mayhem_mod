#include "../game/simulation/pe32_doors_traps_ai.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

bool nearEq(double a, double b, double eps = 1e-9) {
    return std::abs(a - b) <= eps;
}

void testPe32DoorRules() {
    // 0x00487667..0x00487966 loader clamps.
    require(pe32DoorClampCount(-5) == 0 && pe32DoorClampCount(4) == 4 &&
                pe32DoorClampCount(999) == 500,
            "pe32DoorClampCount [0, 500] mismatch");
    require(pe32DoorClampHeight(-1) == 0 && pe32DoorClampHeight(4) == 4 &&
                pe32DoorClampHeight(15) == 10,
            "pe32DoorClampHeight [0, 10] mismatch");
    require(pe32DoorClampU16Cap(-2) == 0 && pe32DoorClampU16Cap(1012) == 1012 &&
                pe32DoorClampU16Cap(20000) == 9999,
            "pe32DoorClampU16Cap [0, 9999] mismatch");

    // 0x004F36EA vertical span multiplier & slice count.
    require(pe32DoorSpanMultiplier(10, 10, 20) == 1, "a == b must yield span multiplier 1");
    require(pe32DoorSpanMultiplier(10, 12, 10) == 2, "a == c must yield span multiplier 2");
    require(pe32DoorSpanMultiplier(10, 12, 14) == 4, "otherwise must yield span multiplier 4");
    require(pe32DoorClearSliceCount(4, 10, 12, 14) == 16, "4 * 4 = 16 cleared slices");
    require(pe32DoorClearSliceCount(99, 10, 10, 20) == 10, "clamped height 10 * 1 = 10");

    // 0x0048797D post-load flag pass and 0x004F3766 flag clear.
    require(pe32DoorPostLoadTileFlags(0x0001u, true, -1) == 0x0081u,
            "ObjectNum==-1 must OR 0x0080");
    require(pe32DoorPostLoadTileFlags(0x0001u, true, 51) == 0x0001u,
            "non-NONE ObjectNum must not OR 0x0080");
    require(pe32DoorClearTileFlags(0x0185u) == 0x0005u,
            "OpenDoor must clear 0x0080 and 0x0100 while preserving other bits");

    // 0x0050F850 proximity door-open & wizard-only key check.
    require(kPe32DoorHardcodedSoundId == 813, "hardcoded OpenDoor sound must be 813 (0x032D)");
    const std::vector<Pe32DoorInventorySlot> keyInv{{7, true}, {51, false}, {16, true}};
    // Non-door tile rejected.
    require(!pe32DoorCanOpenTile(0x0000u, 0, keyInv).canOpen, "non-door tile must be refused");
    // Unlocked door (0x0080) opens for any creature without consuming a key.
    {
        const auto res = pe32DoorCanOpenTile(kPe32DoorTileFlagUnlocked, 1, {});
        require(res.canOpen && !res.matchedInventorySlot.has_value(),
                "unlocked door must open for non-wizard without key");
    }
    // Locked door (0x0100): non-wizard refused even when carrying active key 16/51.
    require(!pe32DoorCanOpenTile(kPe32DoorTileFlagLocked, 1, keyInv).canOpen,
            "non-wizard must not unlock locked door even with key");
    // Locked door (0x0100): wizard skips inactive slot 1 (id 51) and matches active slot 2 (id 16).
    for (std::int32_t wizSpecies : kPe32DoorWizardSpeciesIds) {
        const auto res = pe32DoorCanOpenTile(kPe32DoorTileFlagLocked, wizSpecies, keyInv);
        require(res.canOpen && res.matchedInventorySlot == 2u,
                "wizard must unlock locked door using first active key (51 or 16)");
    }
    // Cheat override opens locked door for non-wizard.
    {
        const auto res = pe32DoorCanOpenTile(kPe32DoorTileFlagLocked, 1, {}, true);
        require(res.canOpen && !res.matchedInventorySlot.has_value(),
                "cheat override must unlock locked door");
    }
}

void testPe32ScenarioTrapRules() {
    require(pe32TrapParseTarget("CHARACTER") == Pe32TrapTarget::Character &&
                pe32TrapParseTarget("LOCATION") == Pe32TrapTarget::Location &&
                pe32TrapParseTarget("TRIGGERING") == Pe32TrapTarget::Triggering &&
                pe32TrapParseTarget("ACTIVE") == Pe32TrapTarget::Active,
            "pe32TrapParseTarget mismatch");
    require(pe32TrapParseTerrainEvent("DESTRUCTION") == Pe32TrapTerrainEvent::Destruction &&
                pe32TrapParseTerrainEvent("COLLAPSE") == Pe32TrapTerrainEvent::Collapse &&
                pe32TrapParseTerrainEvent("CREATION") == Pe32TrapTerrainEvent::Creation &&
                pe32TrapParseTerrainEvent("NONE") == Pe32TrapTerrainEvent::None,
            "pe32TrapParseTerrainEvent mismatch");
    require(pe32TrapParsePromotion("LORD") == Pe32TrapPromotion::Lord &&
                pe32TrapParsePromotion("KING") == Pe32TrapPromotion::King &&
                pe32TrapParsePromotion("COMMON") == Pe32TrapPromotion::Common,
            "pe32TrapParsePromotion mismatch");

    // 0x00569EE0 spell dispatch & pixel center conversion.
    require(pe32TrapClassifySpell(-1) == Pe32TrapSpellDispatch::None &&
                pe32TrapClassifySpell(55) == Pe32TrapSpellDispatch::TeleportSwap &&
                pe32TrapClassifySpell(60) == Pe32TrapSpellDispatch::DirectUnsummon &&
                pe32TrapClassifySpell(71) == Pe32TrapSpellDispatch::GenericSpellCast,
            "pe32TrapClassifySpell mismatch");
    const auto px = pe32TrapTileToPixelCenter(10, 7, 3);
    require(px.x == 336 && px.y == 240 && px.z == 48, "tile-to-pixel center formula mismatch");

    // 0x0056A8B4 orientation-specific CREATION tile variant lookup.
    require(pe32TrapCreationTileVariant(0, 100, 200, 300, 400) == 100 &&
                pe32TrapCreationTileVariant(1, 100, 200, 300, 400) == 200 &&
                pe32TrapCreationTileVariant(2, 100, 200, 300, 400) == 300 &&
                pe32TrapCreationTileVariant(3, 100, 200, 300, 400) == 400,
            "pe32TrapCreationTileVariant mismatch");

    // 0x0056A7AF..0x0056A85F Promotion XP grant sequence.
    // Wizards skipped.
    require(pe32TrapPromotionXpGrants(0, 0, Pe32TrapPromotion::King, 100, 250).empty() &&
                pe32TrapPromotionXpGrants(24, 0, Pe32TrapPromotion::Lord, 100, 250).empty(),
            "wizard archetypes must never be promoted by TRAP");
    // Common creature -> Lord: single grant (lordXp + 1).
    {
        const auto g = pe32TrapPromotionXpGrants(1, 0, Pe32TrapPromotion::Lord, 100, 250);
        require(g.size() == 1u && g[0] == 101, "Common->Lord must grant {lord+1}");
    }
    // Lord creature -> Lord: no-op.
    require(pe32TrapPromotionXpGrants(1, 1, Pe32TrapPromotion::Lord, 100, 250).empty(),
            "Lord->Lord must be empty");
    // Common creature -> King: two grants {lord+1, king+1}.
    {
        const auto g = pe32TrapPromotionXpGrants(1, 0, Pe32TrapPromotion::King, 100, 250);
        require(g.size() == 2u && g[0] == 101 && g[1] == 251,
                "Common->King must grant {lord+1, king+1}");
    }
    // Lord creature -> King: single grant {king+1}.
    {
        const auto g = pe32TrapPromotionXpGrants(1, 1, Pe32TrapPromotion::King, 100, 250);
        require(g.size() == 1u && g[0] == 251, "Lord->King must grant {king+1}");
    }
}

void testPe32AiUtilityFusion() {
    const auto table = pe32CanonicalAiSlotTable();
    std::size_t populatedCount = 0;
    for (std::size_t s = 1; s <= kPe32AiSlotCount; ++s) {
        if (table.hasSlot(s))
            ++populatedCount;
    }
    require(populatedCount == 58u, "canonical PE32 AI slot table must have 58 populated slots");

    // Slot key mapping including shipped typo/colon mismatches.
    require(pe32AiSlotForKey("OG_NCREATURES") == 1u &&
                pe32AiSlotForKey("OG_INVISIBILTY") == 24u &&
                pe32AiSlotForKey("OG_POTENTIAL_MANA:") == 35u &&
                pe32AiSlotForKey("EG_WIZARD_IN_GROUP:") == 94u &&
                pe32AiSlotForKey("SC_MANA_REMAINING") == 125u &&
                pe32AiSlotForKey("SC_CHANCE") == 130u,
            "pe32AiSlotForKey mismatch");

    // 0x0040EA00 rational hyperbolic normalization.
    require(nearEq(pe32AiNormalizeFactor(50, 50.0f, 20.0f, false), 0.0), "at center must be 0");
    require(nearEq(pe32AiNormalizeFactor(70, 50.0f, 20.0f, false), 0.5), "(70-50)/(20+20) = 0.5");
    require(nearEq(pe32AiNormalizeFactor(70, 50.0f, 20.0f, true), -0.5), "inverted must negate");
    require(nearEq(pe32AiNormalizeFactor(10, 50.0f, 20.0f, false), -40.0 / 60.0),
            "(10-50)/(20+40) = -2/3");

    // 0x0040EB24 relativistic velocity addition == tanh(p1*atanh(A) + p2*atanh(x)).
    {
        double w = 0.0;
        double acc = 0.0;
        pe32AiCombineFactor(125, 90, 2.0, w, acc, table); // norm = (90-50)/(20+40) = 2/3
        const double x1 = 40.0 / 60.0;
        require(nearEq(w, 2.0) && nearEq(acc, x1, 1e-12),
                "first combine into W=0 must equal single normalized factor");

        pe32AiCombineFactor(-126, 20, 3.0, w, acc, table); // norm = -(20-10)/(10+10) = -0.5
        const double x2 = -0.5;
        const double expected = std::tanh((2.0 / 5.0) * std::atanh(x1) + (3.0 / 5.0) * std::atanh(x2));
        require(nearEq(w, 5.0) && nearEq(acc, expected, 1e-12),
                "weighted hyperbolic fusion must match tanh(p1*atanh(A)+p2*atanh(x))");
    }

    // 0x0040ED0E Möbius / Bayes prior transform.
    require(nearEq(pe32AiBayesPriorTransform(0.4, 1.0), 0.4), "prior p=1.0 must be identity");
    require(nearEq(pe32AiBayesPriorTransform(0.0, 3.0), 0.5), "s=0, p=3 => (3-1)/(3+1)=0.5");
    require(nearEq(pe32AiBayesPriorTransform(0.25, 2.0), (3.0 * 0.25 + 1.0) / (1.0 * 0.25 + 3.0)),
            "Möbius prior formula mismatch");

    // 0x0040EC70 AiScoreSpellCast range guard & full evaluation.
    {
        Pe32AiSpellCastInput farCast;
        farCast.castRange = 201;
        require(nearEq(pe32AiScoreSpellCast(farCast, table), -1.0),
                "castRange > 200 must return -1.0 immediately");

        Pe32AiSpellCastInput in;
        in.manaFp8 = 100 << 8;
        in.castRange = 8;
        in.spellManaCost = 15;
        in.castCount = 1;
        in.spellPriorP = 1.5;
        in.rngRaw = 50u; // 0.000 jitter
        in.initialTotalWeight = 2.0;
        in.initialScore = 0.25;
        const double scored = pe32AiScoreSpellCast(in, table);

        // Cross-check manually step by step.
        double w = 2.0;
        double acc = 0.25;
        pe32AiCombineFactor(125, 100, 0.2, w, acc, table);
        pe32AiCombineFactor(-126, 8, w, w, acc, table);
        pe32AiCombineFactor(-127, 15, w * (1.0 / 6.0), w, acc, table);
        const double manual = std::clamp(pe32AiBayesPriorTransform(acc, 1.5), -1.0, 1.0);
        require(nearEq(scored, manual, 1e-12), "pe32AiScoreSpellCast mismatch vs step-by-step");

        // Verify jitter range for rngRaw=0 (-0.050) and rngRaw=99 (+0.049).
        auto inLow = in;
        inLow.rngRaw = 0u;
        auto inHigh = in;
        inHigh.rngRaw = 99u;
        require(nearEq(pe32AiScoreSpellCast(inLow, table), std::clamp(manual - 0.050, -1.0, 1.0), 1e-12) &&
                    nearEq(pe32AiScoreSpellCast(inHigh, table), std::clamp(manual + 0.049, -1.0, 1.0), 1e-12),
                "AiScoreSpellCast RNG jitter bounds [-0.050, +0.049] mismatch");
    }

    // 0x0040EE3C..0x0040EE89 wizard personality bias scaling & [-1.0, 0.999] clamp.
    require(nearEq(pe32AiApplyPersonalityBias(0.5, 100), 0.5), "pref=100 must be exact identity");
    require(nearEq(pe32AiApplyPersonalityBias(0.0, 50), -0.5), "s=0, pref=50 => -0.5");
    require(nearEq(pe32AiApplyPersonalityBias(0.5, 120), 0.8), "s=0.5, pref=120 => 1.5*1.2-1=0.8");
    require(nearEq(pe32AiApplyPersonalityBias(0.8, 150), 0.999), "upper clamp >= 1.0 => 0.999");
    require(nearEq(pe32AiApplyPersonalityBias(0.2, -50), -1.0), "lower clamp < -1.0 => -1.0");
}

} // namespace

int main() try {
    testPe32DoorRules();
    testPe32ScenarioTrapRules();
    testPe32AiUtilityFusion();
    std::cout << "pe32-doors-traps-ai-test: all checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "pe32-doors-traps-ai-test FAIL: " << e.what() << '\n';
    return 1;
}
