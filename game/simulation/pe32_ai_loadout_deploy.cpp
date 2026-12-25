#include "pe32_ai_loadout_deploy.hpp"

#include <algorithm>
#include <limits>
#include <string>

namespace mnm::game {

// ===========================================================================
// 7. PE32 AI Wizard Talisman/Spellbook Loadout Scorer & Trial Optimizer
//    (0x00579D30, 0x00579F70 / 0x00579F86, CreatureDef +0x595 @ 0x005047F1)
// ===========================================================================
std::uint32_t pe32ParseAiCreatureCategory(std::string_view value) noexcept {
    std::uint32_t mask = 0u;
    std::size_t pos = 0u;
    while (pos < value.size()) {
        const std::size_t comma = value.find(',', pos);
        std::string_view tok = (comma == std::string_view::npos)
            ? value.substr(pos)
            : value.substr(pos, comma - pos);
        pos = (comma == std::string_view::npos) ? value.size() : (comma + 1u);

        // Exact 0x00504838..0x00504861: strip '=...' suffix and leading/trailing whitespace.
        if (const std::size_t eq = tok.find('='); eq != std::string_view::npos)
            tok = tok.substr(0u, eq);
        while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t' ||
                                tok.front() == '\r' || tok.front() == '\n'))
            tok.remove_prefix(1u);
        while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t' ||
                                tok.back() == '\r' || tok.back() == '\n'))
            tok.remove_suffix(1u);

        const auto eqNoCase = [](std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size())
                return false;
            for (std::size_t i = 0u; i < a.size(); ++i) {
                char ca = a[i];
                char cb = b[i];
                if (ca >= 'a' && ca <= 'z')
                    ca = static_cast<char>(ca - 'a' + 'A');
                if (cb >= 'a' && cb <= 'z')
                    cb = static_cast<char>(cb - 'a' + 'A');
                if (ca != cb)
                    return false;
            }
            return true;
        };
        if (eqNoCase(tok, "SCOUT"))
            mask |= kPe32AiCreatureRoleScout;
        else if (eqNoCase(tok, "ATTACKER"))
            mask |= kPe32AiCreatureRoleAttacker;
        else if (eqNoCase(tok, "DEFENDER"))
            mask |= kPe32AiCreatureRoleDefender;
    }
    return mask;
}

std::int32_t pe32ScoreAiWizardLoadout(
    const std::vector<std::uint8_t>& spells,
    const std::vector<std::int32_t>& ownedItems,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext) {
    // Exact 0x00579F78: if (spellCount < 1) return 0;
    const std::int32_t spellCount = static_cast<std::int32_t>(spells.size());
    if (spellCount < 1)
        return 0;

    constexpr std::uint32_t kInfCost = 0x7fffffffu;
    std::int32_t summonCount = 0;
    std::uint32_t summonMaxCost = 0u;
    std::uint32_t summonMinCost = kInfCost;
    std::int32_t flyingCount = 0;
    std::int32_t rangedCount = 0;
    std::int32_t scoutCount = 0;
    std::int32_t defenderCount = 0;
    std::int32_t attackerCount = 0;

    std::int32_t powerupCount = 0;
    std::uint32_t powerupMaxCost = 0u;
    std::uint32_t powerupMinCost = kInfCost;

    std::int32_t attackSpellCount = 0;
    std::uint32_t attackMaxCost = 0u;
    std::uint32_t attackMinCost = kInfCost;

    std::int32_t otherSpellCount = 0;
    std::uint32_t otherMaxCost = 0u;
    std::uint32_t otherMinCost = kInfCost;

    std::int32_t totemCount = 0;
    std::int32_t castableCount = 0;

    bool hasSpyingEye = false;        // spell 0x16 (22)
    bool hasInvisibility = false;     // spell 0x55 (85)
    bool hasGhost = false;            // spell 0x0D (13)
    bool hasCure = false;             // spell 0x29 (41)
    bool hasGorgonStare = false;      // spell 0x2E (46)
    bool hasHighDamageAttack = false; // attack spell with Damage >= SPELL[46].Data1
    bool hasBury = false;             // spell 0x26 (38)

    // Exact 0x0057A005..0x0057A224 per-spell classification loop.
    for (std::uint8_t sp : spells) {
        if (sp >= catalog.spells.size())
            continue;
        const auto& sinfo = catalog.spells[sp];
        const std::uint32_t cost = sinfo.manaCost;
        // Exact 0x0057A02E: cmp maxMana, cost; jbe skip (strictly cost < maxMana).
        if (maxMana <= cost)
            continue;
        ++castableCount;

        if (sp <= 0x17u && sp != 0x16u) {
            // Standard creature summon (0..23 except 22 Spying Eye).
            ++summonCount;
            if (cost > summonMaxCost)
                summonMaxCost = cost;
            if (cost < summonMinCost)
                summonMinCost = cost;
            const auto& cinfo = catalog.creatures[sp];
            if (cinfo.canFly)
                ++flyingCount;
            if (cinfo.hasRanged)
                ++rangedCount;
            if ((cinfo.roleFlags & kPe32AiCreatureRoleScout) != 0u)
                ++scoutCount;
            if ((cinfo.roleFlags & kPe32AiCreatureRoleDefender) != 0u)
                ++defenderCount;
            if ((cinfo.roleFlags & kPe32AiCreatureRoleAttacker) != 0u)
                ++attackerCount;
            if (sp == 0x0Du)
                hasGhost = true;
        } else if (sp == 0x56u || sp == 0x36u || sp == 0x34u) {
            // Special summons: 86 Illusion, 54 Subversion, 52 Raise Dead.
            ++summonCount;
            if (cost > summonMaxCost)
                summonMaxCost = cost;
            if (cost < summonMinCost)
                summonMinCost = cost;
            if (sp == 0x34u)
                ++rangedCount;
        } else if (sinfo.aiDefensivePowerUp || sinfo.aiOffensivePowerUp) {
            // Power-up spells (SpellDef +0x299 or +0x295).
            ++powerupCount;
            if (cost > powerupMaxCost)
                powerupMaxCost = cost;
            if (cost < powerupMinCost)
                powerupMinCost = cost;
        } else if (sp == 0x49u || sp == 0x47u || sp == 0x48u ||
                   sp == 0x57u || sp == 0x3Au || sp == 0x3Eu) {
            // Direct attack spells: 73 Magic Sphere, 71 Fireball, 72 Lightning,
            // 87 Chain Lightning, 58 Fire, 62 Super Fireball.
            ++attackSpellCount;
            if (cost > attackMaxCost)
                attackMaxCost = cost;
            if (cost < attackMinCost)
                attackMinCost = cost;
            if (sinfo.damage >= catalog.gorgonShatterDamageThreshold)
                hasHighDamageAttack = true;
        } else {
            // Utility / totem / other spells (including 22 Spying Eye).
            ++otherSpellCount;
            if (cost > otherMaxCost)
                otherMaxCost = cost;
            if (cost < otherMinCost)
                otherMinCost = cost;
            if (sp == 0x45u || sp == 0x46u || sp == 0x5Bu)
                ++totemCount;
            else if (sp == 0x16u)
                hasSpyingEye = true;
            else if (sp == 0x55u)
                hasInvisibility = true;
            else if (sp == 0x29u)
                hasCure = true;
            else if (sp == 0x2Eu)
                hasGorgonStare = true;
            else if (sp == 0x26u)
                hasBury = true;
        }
    }

    // Exact 0x0057A22A..0x0057A29B owned-ingredient flag table (0x0057A4F4 / 0x0057A510).
    bool itemFlagAntiAir = false;    // bl: items 2 (Tincal), 13 (Valerian)
    bool itemFlagIron = false;       // [esp+0x78]: item 18 (Iron)
    bool itemFlagHemlock = false;    // [esp+0x6c]: item 7 (Hemlock)
    bool itemFlagGalactides = false; // [esp+0x15] & [esp+0x14]: item 10 (Galactides)
    bool itemFlagBlueZircon = false; // [esp+0x13]: item 12 (Blue Zircon)
    bool itemFlagBuryTarget = false; // [esp+0x68]: items 1, 4, 9, 10, 19, 20

    for (std::int32_t item : ownedItems) {
        switch (item) {
        case 1:
        case 4:
        case 9:
        case 19:
        case 20:
            itemFlagBuryTarget = true;
            break;
        case 2:
        case 13:
            itemFlagAntiAir = true;
            break;
        case 7:
            itemFlagHemlock = true;
            break;
        case 10:
            itemFlagGalactides = true;
            itemFlagBuryTarget = true;
            break;
        case 12:
            itemFlagBlueZircon = true;
            break;
        case 18:
            itemFlagIron = true;
            break;
        default:
            break;
        }
    }

    // Exact 0x0057A29D..0x0057A2C6: R250 jitter [0..49] + castable ratio * 100.
    std::int64_t score = 0;
    if (rngNext) {
        const std::int32_t raw = static_cast<std::int32_t>(rngNext() & 0x7fffffffu);
        score = raw % 50;
    }
    score += (static_cast<std::int64_t>(castableCount) * 100) / spellCount;

    // Exact 0x0057A2C6..0x0057A31B: mana cost spread bonuses.
    if (summonMinCost != kInfCost)
        score += static_cast<std::int64_t>(summonMaxCost - summonMinCost) / 2;
    if (powerupMinCost != kInfCost)
        score += static_cast<std::int64_t>(powerupMaxCost - powerupMinCost);
    if (attackMinCost != kInfCost)
        score += static_cast<std::int64_t>(attackMaxCost - attackMinCost);
    if (otherMinCost != kInfCost)
        score += static_cast<std::int64_t>(otherMaxCost - otherMinCost);

    // Exact 0x0057A31D..0x0057A3A0: category balance vs summonCount.
    const std::int64_t halfSpells = spellCount / 2;
    const std::int64_t halfSpellsSq = halfSpells * halfSpells;
    if (powerupCount + summonCount > 1 && halfSpellsSq > 0)
        score += (static_cast<std::int64_t>(powerupCount) * summonCount * 100) / halfSpellsSq;
    if (attackSpellCount + summonCount > 1 && halfSpellsSq > 0)
        score += (static_cast<std::int64_t>(attackSpellCount) * summonCount * 100) / halfSpellsSq;
    if (otherSpellCount + summonCount > 1 && halfSpellsSq > 0)
        score += (static_cast<std::int64_t>(otherSpellCount) * summonCount * 100) / halfSpellsSq;

    // Exact 0x0057A3A2..0x0057A449: flying & ranged summon balance.
    if (summonCount > 1) {
        const std::int64_t halfSummons = summonCount / 2;
        const std::int64_t halfSummonsSq = halfSummons * halfSummons;
        if (itemFlagAntiAir) {
            score += (static_cast<std::int64_t>(summonCount - flyingCount) * flyingCount * 100) / halfSummonsSq;
        } else {
            score += (static_cast<std::int64_t>(flyingCount) * 100) / summonCount;
        }

        if (itemFlagIron && !itemFlagHemlock) {
            score += (static_cast<std::int64_t>(summonCount - rangedCount) * 100) / summonCount;
        } else if (!itemFlagIron && itemFlagHemlock) {
            score += (static_cast<std::int64_t>(rangedCount) * 100) / summonCount;
        } else {
            score += (static_cast<std::int64_t>(summonCount - rangedCount) * rangedCount * 100) / halfSummonsSq;
        }
    }

    // Exact 0x0057A44B..0x0057A479: role & totem presence bonuses (+10 each).
    if (scoutCount != 0)
        score += 10;
    if (defenderCount != 0)
        score += 10;
    if (attackerCount != 0)
        score += 10;
    if (totemCount != 0)
        score += 10;

    // Exact 0x0057A47A..0x0057A4E8: synergy & counter adjustments.
    if (hasSpyingEye && (itemFlagBlueZircon || itemFlagGalactides))
        score += 10;
    if (itemFlagGalactides && (hasInvisibility || hasGhost))
        score -= 10;
    if (itemFlagHemlock && !hasCure)
        score -= 10;
    if (hasGorgonStare && hasHighDamageAttack)
        score += 20;
    if (itemFlagBuryTarget && hasBury)
        score += 15;

    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        score, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

Pe32AiLoadoutTrialResult pe32RunAiWizardLoadoutTrial(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext) {
    Pe32AiLoadoutTrialResult out;
    // Exact 0x00579DC5..0x00579DD6: copy up to 25 owned items (stop on -1).
    std::vector<std::int32_t> shuffledItems;
    shuffledItems.reserve(std::min(ownedItems.size(), kPe32AiLoadoutMaxOwnedItems));
    for (std::int32_t item : ownedItems) {
        if (item == -1 || shuffledItems.size() >= kPe32AiLoadoutMaxOwnedItems)
            break;
        shuffledItems.push_back(item);
    }
    const std::int32_t numItems = static_cast<std::int32_t>(shuffledItems.size());

    // Exact 0x00579DE0..0x00579E0C: in-place R250 shuffle over [0..numItems-1].
    if (numItems > 0 && rngNext) {
        for (std::int32_t i = 0; i < numItems; ++i) {
            const std::int32_t j =
                static_cast<std::int32_t>(rngNext() & 0x7fffffffu) % numItems;
            std::swap(shuffledItems[static_cast<std::size_t>(i)],
                      shuffledItems[static_cast<std::size_t>(j)]);
        }
    }

    // Exact 0x00579E0E..0x00579E66: build [0]*law + [1]*neutral + [2]*chaos.
    std::vector<std::uint8_t> aligns;
    const std::size_t totalTalismans =
        static_cast<std::size_t>(talismanCounts[0]) +
        static_cast<std::size_t>(talismanCounts[1]) +
        static_cast<std::size_t>(talismanCounts[2]);
    aligns.reserve(totalTalismans);
    for (std::uint8_t a = 0u; a < 3u; ++a) {
        for (std::uint32_t c = 0u; c < talismanCounts[a]; ++c)
            aligns.push_back(a);
    }
    const std::int32_t numAligns = static_cast<std::int32_t>(aligns.size());

    // Exact 0x00579E68..0x00579E91: in-place R250 shuffle over [0..numAligns-1].
    if (numAligns > 0 && rngNext) {
        for (std::int32_t i = 0; i < numAligns; ++i) {
            const std::int32_t j =
                static_cast<std::int32_t>(rngNext() & 0x7fffffffu) % numAligns;
            std::swap(aligns[static_cast<std::size_t>(i)],
                      aligns[static_cast<std::size_t>(j)]);
        }
    }

    // Exact 0x00579E97..0x00579EC8: pair min(numItems, numAligns) via recipes[item][align].
    const std::size_t count = static_cast<std::size_t>(std::min(numItems, numAligns));
    out.spells.reserve(count);
    out.pairings.reserve(count);
    for (std::size_t k = 0u; k < count; ++k) {
        const std::int32_t item = shuffledItems[k];
        const std::uint8_t align = aligns[k];
        std::uint8_t spell = 0u;
        if (item >= 0 && static_cast<std::size_t>(item) < catalog.recipes.size() &&
            align < 3u) {
            spell = catalog.recipes[static_cast<std::size_t>(item)][align];
        }
        out.spells.push_back(spell);
        out.pairings.emplace_back(item, align);
    }

    // Exact 0x00579EEC: score against unshuffled ownedItems (0x65BC16) and maxMana.
    std::vector<std::int32_t> unshuffledPrefix;
    unshuffledPrefix.reserve(static_cast<std::size_t>(numItems));
    for (std::int32_t i = 0; i < numItems; ++i)
        unshuffledPrefix.push_back(ownedItems[static_cast<std::size_t>(i)]);
    out.score = pe32ScoreAiWizardLoadout(out.spells, unshuffledPrefix, maxMana,
                                         catalog, rngNext);
    return out;
}

Pe32AiLoadoutTrialResult pe32OptimizeAiWizardLoadout(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    std::uint32_t trials,
    const std::function<std::uint32_t()>& rngNext) {
    Pe32AiLoadoutTrialResult best;
    best.score = std::numeric_limits<std::int32_t>::min();
    bool hasBest = false;
    for (std::uint32_t t = 0u; t < trials; ++t) {
        auto candidate = pe32RunAiWizardLoadoutTrial(ownedItems, talismanCounts,
                                                     maxMana, catalog, rngNext);
        // Exact 0x00579EF5: cmp eax, [bestScore]; jle skip (strictly greater).
        if (!hasBest || candidate.score > best.score) {
            best = std::move(candidate);
            hasBest = true;
        }
    }
    if (!hasBest)
        best.score = 0;
    return best;
}

Pe32WizardStartSelection pe32SelectWizardStartPos(
    const std::vector<Pe32WizardStartAnchor>& anchors,
    std::int32_t requestedMode,
    std::int32_t argOwner,
    const std::vector<Pe32AiGridCell>& activeWizards,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    const std::function<std::uint32_t()>& rngNext) {
    Pe32WizardStartSelection out{};
    const std::int32_t halfW = mapWidthTiles / 2;
    const std::int32_t halfH = mapHeightTiles / 2;

    auto torusAbsDelta = [](std::int32_t a, std::int32_t b, std::int32_t span) -> std::int64_t {
        std::int64_t d = static_cast<std::int64_t>(a) - static_cast<std::int64_t>(b);
        if (d < 0)
            d = -d;
        if (span > 0) {
            d %= static_cast<std::int64_t>(span);
            if (d > span / 2)
                d = static_cast<std::int64_t>(span) - d;
        }
        return d;
    };

    for (int pass = 0; pass < 2; ++pass) {
        const bool relaxed = (pass == 1);
        struct Candidate {
            std::size_t index = 0u;
            std::int64_t cumWeight = 0;
        };
        std::vector<Candidate> candidates;
        std::int64_t totalWeight = 0;

        for (std::size_t i = 0; i < anchors.size(); ++i) {
            const auto& a = anchors[i];
            // G01 (0x004f0af2): skip occupied anchor cell.
            if (a.occupied)
                continue;
            // G02 (0x004f0b1c): match mode.
            if (a.mode != requestedMode)
                continue;
            // G03 (0x004f0b3b / 0x004f0b53): per-owner filter.
            if (requestedMode == 2) {
                if (argOwner != -1 && a.owner != argOwner)
                    continue;
            } else {
                if (argOwner != -1)
                    continue;
            }
            // G04 (0x004f0b6b): pass-1 non-enemy proximity exclusion against active wizards.
            if (requestedMode != 2 && !relaxed && !activeWizards.empty() &&
                halfW > 0 && halfH > 0) {
                bool tooClose = false;
                for (const auto& w : activeWizards) {
                    const std::int64_t dx = torusAbsDelta(a.x, w.x, mapWidthTiles);
                    const std::int64_t dy = torusAbsDelta(a.y, w.y, mapHeightTiles);
                    if (dx < halfW && dy < halfH) {
                        tooClose = true;
                        break;
                    }
                }
                if (tooClose)
                    continue;
            }
            // G06 guaranteed arm: chance == 100 returns immediately with 0 RNG draws.
            if (a.chance == 100) {
                out.found = true;
                out.usedRelaxedPass = relaxed;
                out.anchorIndex = i;
                out.x = a.x;
                out.y = a.y;
                out.z = a.z;
                out.rngDraws = 0u;
                return out;
            }
            if (a.chance > 0)
                totalWeight += a.chance;
            candidates.push_back({i, totalWeight});
        }

        // G05 (0x004f0cbf): retry with relaxedPass if pass-1 found 0 candidates.
        if (candidates.empty())
            continue;

        std::size_t chosenIdx = candidates.front().index;
        if (totalWeight > 0) {
            const std::uint32_t raw = rngNext ? rngNext() : 0u;
            out.rngDraws = 1u;
            const std::int64_t r = static_cast<std::int64_t>(
                static_cast<std::uint64_t>(raw & 0x7fffffffu) %
                static_cast<std::uint64_t>(totalWeight));
            for (const auto& c : candidates) {
                if (r < c.cumWeight) {
                    chosenIdx = c.index;
                    break;
                }
            }
        }
        out.found = true;
        out.usedRelaxedPass = relaxed;
        out.anchorIndex = chosenIdx;
        out.x = anchors[chosenIdx].x;
        out.y = anchors[chosenIdx].y;
        out.z = anchors[chosenIdx].z;
        return out;
    }

    return out;
}

Pe32BattleWizardDeployPlan pe32PlanBattleWizardDeployment(
    const Pe32BattleWizardDeployInput& in) {
    Pe32BattleWizardDeployPlan out{};
    out.effectiveWizardName = in.loadedWizardName;
    // G04 (0x00470613): Tutorial mode (4) overrides wizard name from 0x5da100 if strlen < 0x46.
    if (in.gameMode == 4 && in.overrideWizardName.size() < 0x46u)
        out.effectiveWizardName = in.overrideWizardName;

    // Count active armies and find first campaign unassigned army (G05: 0x004706ac).
    for (std::size_t i = 0u; i < 8u; ++i) {
        if (in.armyActive[i]) {
            ++out.activeArmyCount;
            if (out.firstUnassignedArmyIndex == -1 && in.armyControlCode[i] == -1)
                out.firstUnassignedArmyIndex = static_cast<std::int32_t>(i);
        }
    }

    // G06 (0x004706fe): Demo/AI-duel mode (0x6e1f0c == 1) initializes Cornelius + CelticWizard @ 200 mana.
    if (in.demoOrStressMode == 1) {
        out.isDemoAiDuel = true;
        out.demoWizardA = in.overrideWizardName;
        out.demoWizardB = "CelticWizard";
        out.effectiveQbMana = 200;
    } else {
        // G08 (0x004708dd): Stress-test mode (0x6e1f0c > 1) forces g_qbMana = 10000 (0x2710).
        out.effectiveQbMana = (in.demoOrStressMode > 1) ? 10000 : in.configuredQbMana;
    }

    // G07 (0x0047089d): QuickBattle PoP cap = min(mapPoPs, g_placesOfPower).
    out.effectivePopCap = std::min(in.mapPoPCount, in.qbPlacesOfPower);
    out.withinPopCap = (out.activeArmyCount <= out.effectivePopCap);
    return out;
}

// ===========================================================================
// 10. PE32 Effect::SpawnScriptedWizard (0x0048F930, EffectType 0x40, GAP-512B-36)
// ===========================================================================

Pe32ScriptedWizardResult pe32SpawnScriptedWizard(
    const Pe32ScriptedWizardInput& in,
    const Pe32ScriptedWizardCallbacks& cb) {
    Pe32ScriptedWizardResult out{};

    // G01 (0x0048F96A..0x0048F992): validate deployment event index [0, scriptEventCount) & non-null event.
    if (in.eventIndex < 0 || in.eventIndex >= in.scriptEventCount ||
        !cb.resolveEventCharacterName) {
        out.failure = Pe32ScriptedWizardFailure::InvalidEventIndex;
        return out;
    }
    const auto charNameOpt = cb.resolveEventCharacterName(in.eventIndex);
    if (!charNameOpt) {
        out.failure = Pe32ScriptedWizardFailure::InvalidEventIndex;
        return out;
    }
    const std::string& characterName = *charNameOpt;

    // G02 (0x0048F9E2..0x0048FA6C): probe slots 1..9 matching [GENERAL] Name against event characterName.
    std::int32_t slot = 1;
    for (; slot < 10; ++slot) {
        ++out.slotsProbed;
        const std::string probePath =
            "wizards/" + in.wizardPrefix + std::to_string(in.regionId) +
            std::to_string(slot) + ".wzd";
        const std::string generalName =
            cb.readWizardName ? cb.readWizardName(slot, probePath) : std::string{};
        if (generalName == characterName)
            break;
    }
    out.matchedWzdSlot = slot;

    // G03 (0x0048FA72..0x0048FA90): reject if exhausted slots 1..9 without matching .wzd.
    if (slot == 10) {
        out.failure = Pe32ScriptedWizardFailure::WizardSlotNotFound;
        return out;
    }

    // G04 (0x0048FA95..0x0048FAE5): format "<prefix><regionId><slot>.wzd" and call Wizard::Load (0x590c10).
    out.matchedWzdPath =
        in.wizardPrefix + std::to_string(in.regionId) + std::to_string(slot) + ".wzd";
    if (!cb.loadWizardProfile || !cb.loadWizardProfile(slot, out.matchedWzdPath)) {
        out.failure = Pe32ScriptedWizardFailure::WizardLoadFailed;
        return out;
    }

    // G05 (0x0048FAEA..0x0048FB14): look up OwnerTable entry by name via 0x466900.
    out.ownerIndex = cb.findOwnerByName ? cb.findOwnerByName(characterName) : -1;
    if (out.ownerIndex < 0) {
        out.failure = Pe32ScriptedWizardFailure::OwnerNotFound;
        return out;
    }

    // G06 (0x0048FB19..0x0048FB6C): validate spawn tile (x>>5, y>>5, z>>4) in map bounds.
    if (in.targetSubX < 0 || in.targetSubY < 0 || in.targetSubZ < 0) {
        out.failure = Pe32ScriptedWizardFailure::OutOfMapBounds;
        return out;
    }
    const std::int32_t tx = static_cast<std::int32_t>(static_cast<std::uint32_t>(in.targetSubX) >> 5);
    const std::int32_t ty = static_cast<std::int32_t>(static_cast<std::uint32_t>(in.targetSubY) >> 5);
    const std::int32_t tz = static_cast<std::int32_t>(static_cast<std::uint32_t>(in.targetSubZ) >> 4);
    out.spawnTileX = tx;
    out.spawnTileY = ty;
    out.spawnTileZ = tz;
    if (tx < 0 || tx >= in.mapWidthTiles ||
        ty < 0 || ty >= in.mapHeightTiles ||
        tz < 0 || tz >= in.mapDepthTiles) {
        out.failure = Pe32ScriptedWizardFailure::OutOfMapBounds;
        return out;
    }

    // G07 (0x0048FB6E..0x0048FBDE): call Wizard::Spawn (0x592780), clear [owner+0x10] = -1,
    // and invoke ScriptManager::ApplyDeploymentProperties (0x568be0) if spawned slot is valid.
    out.spawnedCreatureSlot =
        cb.spawnWizard ? cb.spawnWizard(out.ownerIndex, tx, ty, tz) : -1;
    out.clearedOwnerSecondarySlot = true;
    if (out.spawnedCreatureSlot != -1 && out.spawnedCreatureSlot >= 0 &&
        static_cast<std::uint32_t>(out.spawnedCreatureSlot) < in.creatureCount) {
        if (cb.applyDeploymentProperties)
            cb.applyDeploymentProperties(out.spawnedCreatureSlot, in.eventIndex);
        out.appliedDeploymentProperties = true;
    }
    out.spawned = true;
    out.failure = Pe32ScriptedWizardFailure::None;
    return out;
}

} // namespace mnm::game
