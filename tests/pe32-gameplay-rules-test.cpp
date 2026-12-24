#include "../game/simulation/pe32_gameplay_rules.hpp"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

using namespace mnm::game;

namespace {

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testCombatModifiersAndMelee() {
    // Exact (val * 5) / 2 scaling with [0, 500] clamp.
    require(pe32ScaleCombatModifierFp256(-10) == 0, "negative clamp");
    require(pe32ScaleCombatModifierFp256(10) == 25, "10% -> 25");
    require(pe32ScaleCombatModifierFp256(25) == 62, "25% -> 62");
    require(pe32ScaleCombatModifierFp256(50) == 125, "50% -> 125");
    require(pe32ScaleCombatModifierFp256(500) == 1250, "500% -> 1250");
    require(pe32ScaleCombatModifierFp256(999) == 1250, "upper clamp");

    const std::string cfg =
        "[COMBAT_MODIFIERS]\n"
        "RelativeFacing = 0, 0, 10, 25, 50, 25, 10, 0 ; comment\n"
        "RelativeHeight = 25\n"
        "Impetus = 50\n";
    const auto parsed = parsePe32CombatModifiersFromChaosCfg(cfg);
    require(parsed == canonicalPe32CombatModifiers(), "parsed COMBAT_MODIFIERS matches canonical");

    // 4-tier piecewise linear charge impetus.
    require(pe32ChargeImpetusFp256(200, 125) == 0, "impetus <=200");
    require(pe32ChargeImpetusFp256(350, 125) == 125 + (150 * 125) / 300, "impetus tier 1");
    require(pe32ChargeImpetusFp256(600, 125) == 250 + (100 * 125) / 250, "impetus tier 2");
    require(pe32ChargeImpetusFp256(875, 125) == 375 + (125 * 125) / 250, "impetus tier 3");
    require(pe32ChargeImpetusFp256(1001, 125) == 500, "impetus tier 4");

    // Base melee roll at 1.0x (roll = 128), living vs undead (+0xf8) /3, berserk x2, rear +125/256,
    // high ground +62/256, Lord +50%, King +100%, Giant x4.
    Pe32MeleeDamageInput in;
    in.baseHth = 30;
    require(pe32ComputeMeleeDamage(in, 128) == 30, "1.0x melee roll");
    require(pe32ComputeMeleeDamage(in, 0) == 0, "0.0x melee miss");
    require(pe32ComputeMeleeDamage(in, 256) == 60, "2.0x melee max");

    in.defenderUndead = true;
    require(pe32ComputeMeleeDamage(in, 128) == 10, "living vs undead /3");
    in.attackerUndead = true;
    require(pe32ComputeMeleeDamage(in, 128) == 30, "undead vs undead full");
    in.attackerUndead = false;
    in.defenderUndead = false;

    in.berserk = true;
    require(pe32ComputeMeleeDamage(in, 128) == 60, "berserk x2");
    in.berserk = false;

    // Rear attack (+125) + high ground (+62) = +187/256 on base 32: 32 + (32*187)/256 = 32 + 23 = 55.
    in.baseHth = 32;
    in.heightCmp = 1;
    in.facingSector = 4;
    require(pe32ComputeMeleeDamage(in, 128) == 55, "rear + high ground fixed-point");

    // Lord (+50%) -> 55 + 27 = 82; King (+100%) -> 110; Giant -> 440.
    in.attackerRank = 1;
    require(pe32ComputeMeleeDamage(in, 128) == 82, "Lord +50%");
    in.attackerRank = 2;
    require(pe32ComputeMeleeDamage(in, 128) == 110, "King +100%");
    in.attackerGiant = true;
    require(pe32ComputeMeleeDamage(in, 128) == 440, "Giant x4");

    // Melee stun check.
    const auto stunHit = pe32EvaluateMeleeStun(25, 25u, 17u);
    require(stunHit.triggered && stunHit.margin == 0 && stunHit.durationFrames == 37u, "stun hit");
    const auto stunMiss = pe32EvaluateMeleeStun(25, 26u, 17u);
    require(!stunMiss.triggered && stunMiss.margin == 1 && stunMiss.durationFrames == 0u, "stun miss");
}

void testRangedArmourResistAndRanks() {
    // Ranged LRC (0x00515cff..0x00515d36): living vs undead (+0xf8) /3, roll 128 -> 1.0x,
    // undead vs undead keeps full LRC, Lord +50%, King +100%.
    Pe32RangedDamageInput r;
    r.baseLrc = 27;
    require(pe32ComputeRangedDamage(r, 128u) == 27, "LRC 1.0x");
    r.defenderUndead = true;
    require(pe32ComputeRangedDamage(r, 128u) == 9, "LRC living vs undead /3");
    r.attackerUndead = true;
    require(pe32ComputeRangedDamage(r, 128u) == 27, "LRC undead vs undead full");
    r.attackerUndead = false;
    r.attackerRank = 1;
    require(pe32ComputeRangedDamage(r, 128u) == 13, "LRC Lord +50%");
    r.attackerRank = 2;
    require(pe32ComputeRangedDamage(r, 128u) == 18, "LRC King +100%");

    // Ranged illusion disbelief (0x00515ae9): (roll%100) + (fineDist/4) < (100*IT)/(IT+Str).
    // IT=50, Str=50 -> threshold 50; fineDist=40 -> penalty 10 -> roll 39 disbelieved, roll 40 survives.
    require(pe32EvaluateRangedIllusionDisbelief(39u, 40, 50, 50),
            "ranged illusion disbelief roll 39 + 10 < 50");
    require(!pe32EvaluateRangedIllusionDisbelief(40u, 40, 50, 50),
            "ranged illusion disbelief roll 40 + 10 >= 50 survives");

    // ApplyDamage mitigation: Iron Skin (SpellStrength=66 -> *34/100) + Giant (/4).
    const auto m1 = pe32ApplyDamageMitigation(100, /*ironSkin=*/true, 66, /*giant=*/false);
    require(m1.finalDamage == 34 && m1.ironSkinAbsorbed == 66, "Iron Skin 100 -> 34");
    const auto m2 = pe32ApplyDamageMitigation(2, /*ironSkin=*/true, 66, /*giant=*/false);
    require(m2.finalDamage == 0 && m2.ironSkinAbsorbed == 2, "Iron Skin 2 -> 0 (no HP loss)");
    const auto m3 = pe32ApplyDamageMitigation(100, /*ironSkin=*/true, 66, /*giant=*/true);
    require(m3.finalDamage == 8 && m3.ironSkinAbsorbed == 66, "Iron Skin + Giant -> 8");
    const auto m4 = pe32ApplyDamageMitigation(100, /*ironSkin=*/false, 66, /*giant=*/false, /*invuln=*/true);
    require(m4.finalDamage == 0 && m4.ironSkinAbsorbed == 0, "invulnerable -> 0");

    // Hyperbolic spell resistance: floor((S * 100) / (S + R)).
    require(pe32SpellResistChancePct(50, 50) == 50u, "S==R -> 50%");
    require(pe32SpellResistChancePct(60, 20) == 75u, "60/(60+20) -> 75%");
    require(pe32SpellResistChancePct(30, 50) == 37u, "30/(30+50) -> 37%");
    require(pe32SpellLands(36u, 30u, 50u, true, false, false), "roll 36 < 37 lands");
    require(!pe32SpellLands(37u, 30u, 50u, true, false, false), "roll 37 >= 37 resists");
    require(pe32SpellLands(99u, 1u, 999u, false, false, false), "all check flags off -> lands");

    // Creature XP & Lord/King promotion (strict >, unique King, atoi truncation).
    const std::string creatureCfg =
        "[CREATURE_1]\n"
        "LordExperienceLevel = 176.5\n"
        "KingExperienceLevel = 420.9\n";
    const auto thresholds = parsePe32SpeciesRankThresholdsFromCreatureCfg(creatureCfg);
    require(thresholds[1].lordXp == 176, "atoi truncate Lord XP");
    require(thresholds[1].kingXp == 420, "atoi truncate King XP");

    require(pe32PromoteCreatureRank(0, 176, 176, 420) == 0u, "Lord strict >");
    require(pe32PromoteCreatureRank(0, 177, 176, 420) == 1u, "Lord promotes at 177");
    require(pe32PromoteCreatureRank(1, 420, 176, 420, false) == 1u, "King strict >");
    require(pe32PromoteCreatureRank(1, 421, 176, 420, true) == 1u, "unique King guard");
    require(pe32PromoteCreatureRank(1, 421, 176, 420, false) == 2u, "King promotes at 421");
    require(pe32PromoteCreatureRank(0, 9999, 176, 420, false, 0u, true) == 0u, "wizard ineligible");
    require(pe32PromoteCreatureRank(0, 9999, 176, 420, false, 1u, false) == 0u, "dead ineligible");
}

void testManaEconomyAndAiMatrices() {
    require(pe32AddManaFp8(10 << 8, -(20 << 8), 50u) == 0u, "mana lower clamp");
    require(pe32AddManaFp8(45 << 8, 20 << 8, 50u) == (50u << 8u), "mana upper clamp");
    require(pe32AddManaFp8(10 << 8, 5 << 8, 50u) == (15u << 8u), "mana add");

    require(pe32SmoothManaRegenStepFp8() == 8, "smooth regen 8 fp8/frame");
    require(pe32PowerPointPulseFp8() == 256u, "PoP pulse 256 fp8");

    const std::vector<Pe32ManaInventorySlot> inv{
        {kPe32ManaSpriteObjectId, 15u, true},
        {kPe32ManaSpriteObjectId, 20u, false},
        {1u, 50u, true},
        {kPe32ManaSpriteObjectId, 5u, true},
    };
    require(pe32EffectiveManaWithSpritesFp8(10u << 8u, inv) == (30u << 8u), "Mana Sprite sum");

    require(pe32EstimateManaAffordFrames(5 << 8, 0u) == std::numeric_limits<std::int32_t>::max(), "0 PoPs -> INT32_MAX");
    require(pe32EstimateManaAffordFrames(0, 0u) == 0, "0 deficit -> 0 frames");
    require(pe32EstimateManaAffordFrames(1 << 8, 1u) == 30, "1 mana / 1 PoP -> 30 frames");
    require(pe32EstimateManaAffordFrames((2 << 8) + 1, 2u) == 60, "ceil(513/512)=2 -> 60 frames");
    require(pe32EstimateManaAffordFrames(4 << 8, 2u) == 60, "exact 2 periods -> 60 frames");

    // World balance directions.
    require(pe32UpdateWorldBalance(0, 0u, 20) == -20, "Law subtracts");
    require(pe32UpdateWorldBalance(0, 1u, 20) == 0, "Neutral unchanged");
    require(pe32UpdateWorldBalance(0, 2u, 20) == 20, "Chaos adds");
    require(pe32UpdateWorldBalance(0, 2u, 250) == 100, "balanceAmount clamped [0, 100]");

    // [PERSONALITY] parsing.
    const std::string persCfg =
        "[PERSONALITY]\n"
        "AggressiveAttack = 100\n"
        "CautiousAttack = 0\n"
        "OccupyPowerPoint = 120\n"
        "CollectMana = 120\n"
        "EvadeDetection = 0\n"
        "Scout = 90\n"
        "Retreat = 100\n"
        "CollectFood = 90\n"
        "ProtectWizard = 90\n";
    require(parsePe32PersonalityDefaultsFromChaosCfg(persCfg) == canonicalPe32PersonalityDefaults(),
            "parsed PERSONALITY matches canonical");

    // Taunt (0x00516800): 11% gate (<= 10), 27-species filter, and 4*tauntVal + (prng%50) > -1.
    require(pe32AiRollTauntGate(0u) && pe32AiRollTauntGate(10u) && !pe32AiRollTauntGate(11u),
            "taunt upfront gate <= 10 (11%)");
    require(!pe32AiCanSpeciesTaunt(0u) && !pe32AiCanSpeciesTaunt(15u) &&
            !pe32AiCanSpeciesTaunt(17u) && !pe32AiCanSpeciesTaunt(22u) &&
            !pe32AiCanSpeciesTaunt(24u) && !pe32AiCanSpeciesTaunt(25u) &&
            !pe32AiCanSpeciesTaunt(26u) && !pe32AiCanSpeciesTaunt(27u),
            "taunt excludes wizards, Bat, Crocodile, Spying Eye, and out-of-range");
    require(pe32AiCanSpeciesTaunt(1u) && pe32AiCanSpeciesTaunt(14u) && pe32AiCanSpeciesTaunt(23u),
            "taunt allows normal monster species");
    require(pe32AiTauntCandidateScore(10, 5, 19u) == 39, "taunt score = 4*5 + 19 = 39");
    require(pe32AiTauntCandidateScore(10, 5, 20u) == 40, "taunt score = 4*5 + 20 = 40");
    require(pe32AiTauntCandidateScore(0, 0, 0u) == 0, "tauntVal=0 at dist 0 scores 0 (> -1)");
    require(pe32AiTauntCandidateScore(11, 5, 0u) == -1, "taunt out of range returns -1");
    require(pe32AiShouldTaunt(10, 5, 19u) && pe32AiShouldTaunt(10, 5, 20u) &&
            pe32AiShouldTaunt(0, 0, 0u) && !pe32AiShouldTaunt(11, 5, 0u),
            "pe32AiShouldTaunt matches 0x00516a10..0x00516a69");

    require(pe32AiAssistDistanceThreshold(6, -4, 100, 100, false) == 10, "assist full HP");
    require(pe32AiAssistDistanceThreshold(6, -4, 50, 100, false) == 5, "assist half HP");
    require(pe32AiAssistDistanceThreshold(6, -12, 100, 100, true) == 17, "assist berserk override");

    require(pe32AiLrcResponseMode(-10, 100u, 100u, true) == Pe32LrcResponseMode::flee, "LRC neg -> flee");
    require(pe32AiLrcResponseMode(-5, 60u, 100u, true) == Pe32LrcResponseMode::ignore, "LRC decile > abs -> ignore");
    require(pe32AiLrcResponseMode(9, 90u, 100u, true) == Pe32LrcResponseMode::engage, "LRC pos reachable -> engage");
    require(pe32AiLrcResponseMode(9, 90u, 100u, false) == Pe32LrcResponseMode::flee, "LRC pos unreachable -> flee");

    require(pe32AiEvasionSucceeds(70, 70), "evasion roll <= val");
    require(!pe32AiEvasionSucceeds(71, 70), "evasion roll > val");
}

void testSpellFamilyFormulas() {
    // Unsummon proportional HP & Illusion cap.
    require(pe32UnsummonManaRefundFp8(40u, 100u, 100u, false) == (40u << 8u), "Unsummon 100% HP");
    require(pe32UnsummonManaRefundFp8(40u, 50u, 100u, false) == (20u << 8u), "Unsummon 50% HP");
    require(pe32UnsummonManaRefundFp8(80u, 100u, 100u, true) == (12u << 8u), "Unsummon Illusion full HP");
    require(pe32UnsummonManaRefundFp8(80u, 50u, 100u, true) == (6u << 8u), "Unsummon Illusion half HP");
    require(pe32UnsummonManaRefundFp8(40u, 0u, 100u, false) == 0u, "Unsummon dead -> 0");

    // Storm Lightning 7%/tick.
    require(pe32StormLightningStrikes(6u, 7u), "Storm Lightning roll 6 < 7 strikes");
    require(!pe32StormLightningStrikes(7u, 7u), "Storm Lightning roll 7 >= 7 skips");

    // Cure +100 clamped to maxHp (dead returns 0).
    require(pe32CureHealHp(40u, 100u) == 100u, "Cure clamps to maxHp");
    require(pe32CureHealHp(40u, 200u) == 140u, "Cure +100");
    require(pe32CureHealHp(0u, 200u) == 0u, "Cure dead stays 0");

    // Invisibility illusion guard.
    require(pe32CanApplyInvisibility(false), "Invisibility real creature allowed");
    require(!pe32CanApplyInvisibility(true), "Invisibility illusion refused");

    // Disenchant hyperbolic MR (S=11, R=11 -> 50%).
    require(pe32DisenchantStripsTarget(49u, 11u, 11u), "Disenchant roll 49 < 50 strips");
    require(!pe32DisenchantStripsTarget(50u, 11u, 11u), "Disenchant roll 50 >= 50 resists");
}

void testWizardUniqueActiveSpellCount() {
    // Exact 0x00509dd0 Wizard::CountUniqueActiveSpellsPlusBase:
    // deduplicates active spell IDs across 42 slots, adds base [+0x56c], caps at 26 (0x1a).
    const std::vector<Pe32WizardSpellbookSlot> slots = {
        {71u, true},
        {71u, true},   // duplicate active
        {41u, false},  // inactive
        {42u, true},
        {73u, true},
    };
    require(pe32WizardCountUniqueActiveSpellsPlusBase(slots, 3u) == 6u,
            "0x00509dd0 dedup + base count");

    // Cap at 26 (0x1a) when unique + base >= 26.
    std::vector<Pe32WizardSpellbookSlot> many;
    for (std::uint32_t i = 1u; i <= 35u; ++i)
        many.push_back({i, true});
    require(pe32WizardCountUniqueActiveSpellsPlusBase(many, 0u) == 26u,
            "0x00509dd0 caps unique active count at 26");
    require(pe32WizardCountUniqueActiveSpellsPlusBase(slots, 25u) == 26u,
            "0x00509dd0 caps unique + base at 26");

    // Slots beyond index 41 (0x2a) are ignored.
    std::vector<Pe32WizardSpellbookSlot> over42(42u, Pe32WizardSpellbookSlot{0u, false});
    over42.push_back({99u, true});
    require(pe32WizardCountUniqueActiveSpellsPlusBase(over42, 2u) == 2u,
            "0x00509dd0 ignores slots past 42");
}

void testWizardAddBaseSpell() {
    // Exact 0x00509b60 Wizard::AddBaseSpell:
    // ignores {0, 24, 25, 26}, caps at 30 (0x1e), marks SpellDef[id].ownerKnown[owner][owner] = 1.
    std::vector<std::uint32_t> baseSpells;
    for (std::uint32_t excluded : {0u, 24u, 25u, 26u}) {
        const auto res = pe32WizardAddBaseSpell(baseSpells, excluded, 2u);
        require(!res.added && baseSpells.empty(),
                "0x00509b60 ignores excluded IDs {0, 24, 25, 26}");
    }
    const auto first = pe32WizardAddBaseSpell(baseSpells, 71u, 3u);
    require(first.added && first.newBaseSpellCount == 1u &&
                first.markedOwnerKnownDiagonal &&
                first.spellDefKnownByteOffset == (71u * 0x2d1u + 3u * 36u),
            "0x00509b60 appends base spell and computes SpellDef diagonal offset");
    for (std::uint32_t s = 1u; s <= 40u; ++s) {
        (void)pe32WizardAddBaseSpell(baseSpells, s, 0u);
    }
    require(baseSpells.size() == kPe32WizardMaxBaseSpells && baseSpells.size() == 30u,
            "0x00509b60 caps base spell table at 30 (0x1e)");
    const auto overflow = pe32WizardAddBaseSpell(baseSpells, 72u, 0u);
    require(!overflow.added && overflow.newBaseSpellCount == 30u,
            "0x00509b60 rejects additions once count reaches 30");
}

void testWizardProfileInitDefault() {
    // Exact 0x00592170 WizardProfile::InitDefault.
    std::array<std::uint32_t, kPe32DefaultWizardSpellCount> costs{};
    costs.fill(0u);
    // Give excluded wizard species non-zero costs to verify they are still excluded.
    costs[0] = 50u;
    costs[24] = 50u;
    costs[25] = 50u;
    costs[26] = 50u;
    // Valid creature spells (< 28): 1, 2, 3, 27
    costs[1] = 10u;
    costs[2] = 20u;
    costs[3] = 85u;
    costs[27] = 35u;
    // Valid non-creature spells (>= 28): 28, 50, 73, 91
    costs[28] = 15u;
    costs[50] = 40u;
    costs[73] = 110u;
    costs[91] = 25u;

    // 1. Null-name guard returns false without mutating profile.
    Pe32DefaultWizardProfile prof{};
    prof.maxHealth = 99;
    require(!pe32InitDefaultWizardProfile(nullptr, 1, 50u, 4, 12345u, costs, prof) &&
                prof.maxHealth == 99,
            "0x005921e0 null wizard name must fail cleanly");

    // 2. numSpells <= 0 skips draft and still sets health=400, id84=-1, active=1, personality.
    Pe32PersonalityDefaults customPers = canonicalPe32PersonalityDefaults();
    customPers.aggressiveAttack = 142;
    require(pe32InitDefaultWizardProfile("Cornelius", 7, 60u, 0, 999u, costs, prof, customPers),
            "0x005922d5 zero-spell init succeeds");
    require(prof.active && prof.name == "Cornelius" && prof.flag08 == 7 &&
                prof.maxHealth == 400 && prof.maxMana == 60u && prof.id84 == -1 &&
                prof.draftedSpells.empty() && prof.personality.aggressiveAttack == 142,
            "0x00592170 base fields & personality defaults");

    // 3. Positive draft picks distinct spells from creature (<28) & non-creature (>=28),
    //    never picking excluded {0, 24, 25, 26} or zero-cost spells, and is deterministic by seed.
    Pe32DefaultWizardProfile p1{}, p2{};
    require(pe32InitDefaultWizardProfile("Lucan", 0, 30u, 8, 424242u, costs, p1) &&
                pe32InitDefaultWizardProfile("Lucan", 0, 30u, 8, 424242u, costs, p2),
            "0x00592170 deterministic seed init");
    require(p1.draftedSpells == p2.draftedSpells && p1.maxMana == p2.maxMana,
            "0x00592170 R250 parity draft is deterministic");
    require(!p1.draftedSpells.empty() && p1.draftedSpells.size() <= 8u,
            "0x00592170 drafts up to requested count from non-empty pools");
    for (std::size_t i = 0; i < p1.draftedSpells.size(); ++i) {
        const std::uint32_t sp = p1.draftedSpells[i];
        require(sp != 0u && sp != 24u && sp != 25u && sp != 26u && costs[sp] > 0u,
                "0x00592261/0x00592275 excludes wizard species and zero-cost spells");
        for (std::size_t j = i + 1; j < p1.draftedSpells.size(); ++j) {
            require(p1.draftedSpells[j] != sp,
                    "0x0059233d swap-pop drafts without replacement");
        }
    }

    // 4. Single-spell pool floor raise (0x00592399): only spell 73 (cost 110) in both/one pool.
    std::array<std::uint32_t, kPe32DefaultWizardSpellCount> oneCost{};
    oneCost[73] = 110u;
    Pe32DefaultWizardProfile pFloor{};
    require(pe32InitDefaultWizardProfile("Solo", 0, 30u, 20, 777u, oneCost, pFloor),
            "single-spell pool init succeeds");
    require(pFloor.draftedSpells.size() == 1u && pFloor.draftedSpells[0] == 73u &&
                pFloor.maxMana == 110u,
            "0x00592399 raises maxMana floor to drafted spell cost");

    // 5. Native fix vs strict PE32 swap-pop bug (0x00592385..0x0059239d):
    //    When drafting 1 spell from a 2-spell pool {50 (cost 120), 60 (cost 20)},
    //    native raises maxMana to the actually drafted spell's cost, whereas strict
    //    PE32 reads the swapped-in tail spell after swap-pop!
    std::array<std::uint32_t, kPe32DefaultWizardSpellCount> twoCosts{};
    twoCosts[50] = 120u;
    twoCosts[60] = 20u;
    bool observedDivergence = false;
    for (std::uint32_t seed = 1u; seed < 64u; ++seed) {
        Pe32DefaultWizardProfile pNative{}, pStrict{};
        require(pe32InitDefaultWizardProfile("Wiz", 0, 30u, 1, seed, twoCosts, pNative,
                                             canonicalPe32PersonalityDefaults(), false) &&
                    pe32InitDefaultWizardProfile("Wiz", 0, 30u, 1, seed, twoCosts, pStrict,
                                                 canonicalPe32PersonalityDefaults(), true),
                "two-spell swap-pop comparison init succeeds");
        if (pNative.draftedSpells.size() == 1u && pNative.draftedSpells[0] == 50u) {
            require(pNative.maxMana == 120u,
                    "native fix raises maxMana to drafted spell 50's cost (120)");
            require(pStrict.maxMana == 30u,
                    "strict PE32 bug reads swapped-in tail spell 60 (cost 20) instead of drafted 50");
            observedDivergence = true;
            break;
        }
    }
    require(observedDivergence, "verified swap-pop divergence between native fix and strict PE32");
    // Also verify native maxMana is always >= max cost of all drafted spells.
    for (std::uint32_t sp : p1.draftedSpells) {
        require(p1.maxMana >= costs[sp],
                "native fix guarantees maxMana covers every drafted spell");
    }
}

void testGrimoireDiscoveryForObjectId() {
    // Exact 0x00509911..0x00509a9c (Creature::AddInventoryItem Grimoire routing).
    const auto food0 = pe32GrimoireDiscoveryForObjectId(0u);
    require(food0.valid && food0.chapter == 7u && food0.section == 1u,
            "0x005099f8 food 0..4 maps to chapter 7 section 1");
    const auto statue35 = pe32GrimoireDiscoveryForObjectId(35u);
    require(statue35.valid && statue35.chapter == 7u && statue35.section == 28u,
            "0x005099f8 statues 28..49 map to chapter 7 section 28");
    const auto key52 = pe32GrimoireDiscoveryForObjectId(52u);
    require(key52.valid && key52.chapter == 7u && key52.section == 51u,
            "0x005099f8 keys 51..52 map to chapter 7 section 51");
    const auto scroll55 = pe32GrimoireDiscoveryForObjectId(55u);
    require(scroll55.valid && scroll55.chapter == 7u && scroll55.section == 53u,
            "0x005099f8 scrolls 53..56 map to chapter 7 section 53");
    const auto art70 = pe32GrimoireDiscoveryForObjectId(70u);
    require(art70.valid && art70.chapter == 7u && art70.section == 62u,
            "0x005099f8 grouped items 62..84 map to chapter 7 section 62");
    const auto hammer10 = pe32GrimoireDiscoveryForObjectId(10u);
    require(hammer10.valid && hammer10.chapter == 7u && hammer10.section == 10u,
            "0x005099f8 ungrouped <97 keeps chapter 7 section=id");
    const auto relic100 = pe32GrimoireDiscoveryForObjectId(100u);
    require(relic100.valid && relic100.chapter == 6u && relic100.section == 4u,
            "0x00509926 relics 97..119 map to chapter 6 section=id-96");
    const auto special121 = pe32GrimoireDiscoveryForObjectId(121u);
    require(special121.valid && special121.chapter == 7u && special121.section == 121u,
            "0x00509917 ids 120..122 map to chapter 7 section=id");
}

void testGap512b60OwnerTablePopSnapshotsAndFeedback() {
    // 1. 0x004661c0 OwnerTable::InitCampaignOrNetOwners
    Pe32OwnerTable tbl{};
    require(pe32InitCampaignOrNetOwners(tbl, /*singlePlayer=*/true),
            "0x004661c0 campaign init succeeds");
    require(tbl.activeCount == 2u && tbl.localOwner == -1 &&
                tbl.slots[0].active && tbl.slots[0].name == "Cornelius" && tbl.slots[0].tag150 == 1 &&
                tbl.slots[0].allied[0] == 1u && tbl.slots[0].allied[1] == 0u &&
                tbl.slots[1].active && tbl.slots[1].name == "secondAI" && tbl.slots[1].tag150 == 2 &&
                tbl.slots[1].allied[1] == 1u && tbl.slots[1].allied[0] == 0u,
            "0x0046621b/0x00466279 campaign default Cornelius/secondAI slots");

    require(!pe32InitCampaignOrNetOwners(tbl, false, 0, 0) &&
                !pe32InitCampaignOrNetOwners(tbl, false, 8, 0) &&
                !pe32InitCampaignOrNetOwners(tbl, false, 4, -1) &&
                !pe32InitCampaignOrNetOwners(tbl, false, 4, 4),
            "0x004662ee network player count [1,7] and local index [0,count) bounds");

    require(pe32InitCampaignOrNetOwners(tbl, false, 4, 2),
            "0x0046631d 4-player net init succeeds");
    require(tbl.activeCount == 4u && tbl.localOwner == 2 &&
                tbl.slots[0].name == "net0" && tbl.slots[2].name == "net2" &&
                tbl.slots[3].name == "net3" && !tbl.slots[4].active &&
                tbl.slots[2].allied[2] == 1u && tbl.slots[2].allied[0] == 0u &&
                tbl.slots[0].allied[2] == 0u,
            "0x0046639a/0x004663eb net%d slots, symmetric hostility, and localOwner bind");

    // 2. 0x00508040 Wizard::UpdatePerceivedManaSnapshots
    std::array<std::int32_t, 8> perceived{};
    perceived.fill(100 * 256);
    std::array<std::int32_t, 8> maxMana{};
    maxMana.fill(110 * 256);
    const std::vector<Pe32PopHolderEntry> pops{{1, 20 * 256}, {0, 5 * 256}};
    // Non-wizard species (e.g. 21) returns empty without mutating perceivedManaFp8.
    require(pe32UpdateWizardPerceivedManaSnapshots(21u, 0, pops, perceived, maxMana).empty() &&
                perceived[0] == 100 * 256,
            "0x0050805f non-wizard species exits immediately");
    // Empty PoP list returns empty.
    require(pe32UpdateWizardPerceivedManaSnapshots(0u, 0, {}, perceived, maxMana).empty(),
            "0x00508074 empty PoP list exits immediately");
    // Wizard owner 1 matches pops[0] (+20 mana -> clamped at 110, delta = +10).
    const auto credits = pe32UpdateWizardPerceivedManaSnapshots(26u, 1, pops, perceived, maxMana);
    require(credits.size() == 8u && perceived[0] == 110 * 256 &&
                credits[0].speciesId == 26u && credits[0].afterMana == 110 &&
                credits[0].deltaMana == 10,
            "0x0050809c/0x00508122 PoP holder match clamps at maxMana<<8 and reports delta/after");

    // 3. 0x00428cb0..0x00428cf7 Brain::Feedback 3-bucket thresholds {0.58f, 1.71f}.
    require(pe32QuantizeBrainFeedbackBucket(0.10f) == 0u &&
                pe32QuantizeBrainFeedbackBucket(0.58f) == 0u &&
                pe32QuantizeBrainFeedbackBucket(0.59f) == 1u &&
                pe32QuantizeBrainFeedbackBucket(1.71f) == 1u &&
                pe32QuantizeBrainFeedbackBucket(1.72f) == 2u,
            "0x00428cdf/0x00428ceb {0.58f, 1.71f} 3-bucket quantization");
}

void testWave5AndUpperBandGameplayRules() {
    // 1. 0x00428b40 G08 (#056) OwnerBrain::StepActiveTasks 0x477040 training ratio & bucket
    {
        const auto off = pe32ComputeOwnerTaskTrainingBucket(false, 2, true, 1, 1, 1, 1, 1.0f);
        require(!off.emitFeedback, "0x00428c54 skips when source training flag is false");
        const auto neg = pe32ComputeOwnerTaskTrainingBucket(true, -1, true, 1, 1, 1, 1, 1.0f);
        require(!neg.emitFeedback, "0x00428c54 skips when trainingModelId < 0");

        const auto low = pe32ComputeOwnerTaskTrainingBucket(true, 1, true, 10, 10, 0, 9, 1.0f);
        const auto mid = pe32ComputeOwnerTaskTrainingBucket(true, 1, true, 5, 10, 5, 10, 1.0f);
        const auto high = pe32ComputeOwnerTaskTrainingBucket(true, 1, true, 0, 10, 9, 9, 1.0f);
        require(low.emitFeedback && low.bucket == 0 &&
                    mid.emitFeedback && mid.bucket == 1 &&
                    high.emitFeedback && high.bucket == 2,
                "0x00428c54 buckets ratio against {0.58f, 1.71f} into {0, 1, 2}");
    }

    // 2. 0x004e4270 G01/G02/G07 (>=2KB #02) Install Type.cfg & [DEBUG] AI_timesystem
    {
        const auto full = parsePe32InstallTypeConfig("[INSTALL]\nInstall Type = Full\n");
        require(full.hasInstallTypeKey && full.fullInstall && full.rawInstallType == "Full",
                "0x004e454d parses Install Type=Full");
        const auto minInst = parsePe32InstallTypeConfig("Install Type = Minimum\n");
        require(minInst.hasInstallTypeKey && !minInst.fullInstall,
                "0x004e454d distinguishes non-Full Install Type");
        const auto none = parsePe32InstallTypeConfig("[INSTALL]\nOther=1\n");
        require(!none.hasInstallTypeKey && !none.fullInstall,
                "0x004e454d missing Install Type key");

        const auto dbgRt = parsePe32AiDebugConfigFromChaosCfg(
            "[DEBUG]\nAI_timesystem = REAL_TIME\nAI_timelimit = 500\nAI_div_plan = 2\nAI_div_exec = 4\n");
        require(dbgRt.timeSystem == Pe32AiTimeSystem::RealTime && dbgRt.aiTimeLimit == 500 &&
                    dbgRt.aiDivPlan == 2 && dbgRt.aiDivExec == 4,
                "0x004e5590 parses [DEBUG] REAL_TIME & limits");
        const auto dbgNot = parsePe32AiDebugConfigFromChaosCfg(
            "[DEBUG]\nAI_timesystem = NOTIONAL_TIME\n");
        require(dbgNot.timeSystem == Pe32AiTimeSystem::NotionalTime,
                "0x004e5590 parses [DEBUG] NOTIONAL_TIME");
    }

    // 3. 0x004db080 ScrollViewer::OpenScroll G01 (520x364 lazy backdrop) & G02 (anim null guard + 0x32d)
    {
        Pe32ScrollViewerState sv{};
        int allocCalls = 0;
        int allocW = 0, allocH = 0;
        auto allocBackdrop = [&](std::int32_t w, std::int32_t h) -> std::int32_t {
            ++allocCalls;
            allocW = w;
            allocH = h;
            return 42;
        };
        // First open allocates 520x364 backdrop; null anim allocation safely guards without deref.
        const auto failAnim = pe32OpenScrollViewer(sv, 3u, allocBackdrop, [](std::uint32_t) { return false; });
        require(failAnim.allocatedBackdrop && !failAnim.reusedBackdrop && !failAnim.animConstructed &&
                    failAnim.soundId == 0u && allocCalls == 1 && allocW == 520 && allocH == 364 &&
                    sv.backdropHandle == 42 && !sv.animAllocated,
                "0x004db169/0x004db1a0 lazy 520x364 backdrop alloc + null anim guard");
        // Second open reuses backdrop handle != -1 and constructs anim + emits sound 0x32d.
        const auto okOpen = pe32OpenScrollViewer(sv, 4u, allocBackdrop, [](std::uint32_t) { return true; });
        require(!okOpen.allocatedBackdrop && okOpen.reusedBackdrop && okOpen.animConstructed &&
                    okOpen.soundId == kPe32ScrollOpenSoundId && allocCalls == 1 &&
                    sv.animAllocated && sv.openCount == 1u && sv.lastScrollId == 4u,
                "0x004db169/0x004db1a0 reuses backdrop and constructs scroll anim + sound 0x32d");
    }

    // 4. 0x00470950 World::LoadBattleLevel G05 Quick-Battle / MP battle time-limit timer
    {
        const auto camp = pe32InitBattleTimeLimit(0, 10);
        require(!camp.enabled && camp.totalTicks == 0u,
                "0x00470b0c disables battle time-limit in campaign mode 0");
        const auto unlimited = pe32InitBattleTimeLimit(1, 0);
        require(!unlimited.enabled && unlimited.totalTicks == 0u,
                "0x00470b14 disables battle time-limit when gameTime <= 0");
        auto timed = pe32InitBattleTimeLimit(1, 5);
        require(timed.enabled && timed.totalTicks == 5u * 60u * 20u &&
                    timed.remainingTicks == timed.totalTicks && !timed.expired,
                "0x00470b14 enables 20Hz countdown for QuickBattle mode 1 gameTime > 0");
        timed.remainingTicks = 2u;
        require(!pe32StepBattleTimeLimit(timed) && timed.remainingTicks == 1u && !timed.expired,
                "battle timer decrements without expiring early");
        require(pe32StepBattleTimeLimit(timed) && timed.remainingTicks == 0u && timed.expired,
                "battle timer expires at remainingTicks == 0");
    }
}

} // namespace

int main() {
    testCombatModifiersAndMelee();
    testRangedArmourResistAndRanks();
    testManaEconomyAndAiMatrices();
    testSpellFamilyFormulas();
    testWizardUniqueActiveSpellCount();
    testWizardAddBaseSpell();
    testWizardProfileInitDefault();
    testGrimoireDiscoveryForObjectId();
    testGap512b60OwnerTablePopSnapshotsAndFeedback();
    testWave5AndUpperBandGameplayRules();
    std::cout << "pe32-gameplay-rules-test: ALL PASSED\n";
    return 0;
}
