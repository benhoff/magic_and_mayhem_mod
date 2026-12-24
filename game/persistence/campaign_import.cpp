#include "campaign_import.hpp"
#include <algorithm>
#include <cstdio>
#include <set>
#include <stdexcept>

namespace mnm::game {
namespace {

[[noreturn]] void fail(const char* why) { throw std::invalid_argument(why); }

bool isPrintableAscii(const std::string& s) {
    for (unsigned char ch : s) {
        if (ch < 32u || ch == 127u)
            return false;
    }
    return true;
}

std::string formatId(const char* prefix, unsigned value, unsigned width) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s%0*u", prefix, static_cast<int>(width), value);
    return buf;
}

std::string ingredientId(std::uint32_t id, const CampaignImportOptions& options) {
    if (options.ingredientNames)
        return (*options.ingredientNames)[id];
    return formatId("ingredient-", id, 2);
}

std::string spellId(std::uint32_t id, const CampaignImportOptions& options) {
    if (options.spellNames) {
        const auto it = options.spellNames->find(id);
        if (it != options.spellNames->end())
            return it->second;
    }
    return formatId("spell-", id, 3);
}

std::string normalizeMapPath(const std::string& raw) {
    std::string out = raw;
    for (char& ch : out) {
        if (ch == '\\')
            ch = '/';
    }
    return out;
}

void validateWizardProfile(const assets::SavedWizardProfile& w, bool isPlayer) {
    if (isPlayer) {
        if (!w.active) fail("imported player wizard is inactive");
        if (w.secondary) fail("imported player wizard is marked secondary");
        if (w.name.empty() || !isPrintableAscii(w.name)) fail("imported player wizard name is invalid");
        if (w.maxMana < 0 || w.maxMana > 1000) fail("imported player wizard maxMana out of bounds");
        if (w.maxHealth < 0 || w.maxHealth > 800) fail("imported player wizard maxHealth out of bounds");
        if (w.controlLimit < 0 || w.controlLimit > 40) fail("imported player wizard controlLimit out of bounds");
    } else if (w.active) {
        if (!isPrintableAscii(w.name)) fail("imported active wizard name is invalid");
        if (w.maxMana < 0 || w.maxMana > 10000) fail("imported active wizard maxMana out of bounds");
        if (w.maxHealth < 0 || w.maxHealth > 10000) fail("imported active wizard maxHealth out of bounds");
        if (w.controlLimit < 0 || w.controlLimit > 200) fail("imported active wizard controlLimit out of bounds");
    }
    if (w.magicResistance < 0 || w.magicResistance > 1000)
        fail("imported wizard magicResistance out of bounds");
    if (w.intelligence < 0 || w.intelligence > 1000)
        fail("imported wizard intelligence out of bounds");
    if (w.experience > 1000000000u)
        fail("imported wizard experience out of bounds");
    for (auto count : w.talismanCounts) {
        if (count > 7u) fail("imported wizard talisman count exceeds 7");
    }
    std::uint32_t ingMask = 0;
    for (auto id : w.ingredients) {
        if (id >= 21u || (ingMask & (1u << id)))
            fail("imported wizard ingredient ID invalid or duplicated");
        ingMask |= (1u << id);
    }
    if (w.otherInventory.size() > 25u)
        fail("imported wizard otherInventory exceeds 25 slots");
    for (auto id : w.otherInventory) {
        if (id < 21u) fail("imported wizard otherInventory holds spell ingredient ID");
    }
    std::set<std::uint32_t> spells;
    for (auto id : w.unlockedSpells) {
        if (id > 103u || !spells.insert(id).second)
            fail("imported wizard unlocked spell ID invalid or duplicated");
    }
    if (w.hasGrimoire) {
        if (w.grimoireKnowledge.size() != 1240u)
            fail("imported wizard grimoire knowledge must be 1240 bytes");
        for (auto level : w.grimoireKnowledge) {
            if (level > 4u) fail("imported wizard grimoire level exceeds 4");
        }
    }
}

} // namespace

CampaignImportResult importOriginalCampaign(const assets::SavedCampaignProgress& saved,
                                            const CampaignImportOptions& options) {
    if (options.identity.id.empty() || options.identity.contentRevision.empty())
        fail("campaign import identity must be nonempty");
    if (saved.realmName.empty() || !isPrintableAscii(saved.realmName))
        fail("imported realm name is empty or invalid");
    if (!isPrintableAscii(saved.nextRealmPath))
        fail("imported nextRealmPath contains non-printable bytes");
    if (saved.difficulty > 3u)
        fail("imported campaign difficulty exceeds 3");
    if (saved.wizardCount < 1u || saved.wizardCount > 80u)
        fail("imported realm wizardCount out of bounds");
    if (saved.playerWizardIndex >= saved.wizardCount)
        fail("imported playerWizardIndex out of wizardCount range");
    if (saved.regionCount < 1u || saved.regionCount > 20u)
        fail("imported regionCount out of bounds");
    if (saved.realmWizards.size() != saved.wizardCount)
        fail("imported realmWizards size mismatch");
    if (saved.regionOwners.size() != saved.regionCount)
        fail("imported regionOwners size mismatch");
    if (saved.lastRegion != -1 &&
        (saved.lastRegion < 1 || static_cast<std::uint32_t>(saved.lastRegion) > saved.regionCount))
        fail("imported lastRegion out of bounds");
    if (saved.playerWizard.slot != saved.playerWizardIndex)
        fail("imported playerWizard slot mismatch");

    validateWizardProfile(saved.playerWizard, true);

    std::map<std::uint32_t, const assets::SavedWizardProfile*> activeBySlot;
    for (const auto& active : saved.activeWizards) {
        if (!active.active || active.slot >= saved.wizardCount)
            fail("imported activeWizards entry inactive or out of range");
        if (!activeBySlot.emplace(active.slot, &active).second)
            fail("duplicate slot in imported activeWizards");
        if (active.slot != saved.playerWizardIndex)
            validateWizardProfile(active, false);
    }

    if (options.regionNames && options.regionNames->size() != saved.regionCount)
        fail("regionNames override size must match saved regionCount");
    if (options.ingredientNames) {
        for (const auto& name : *options.ingredientNames) {
            if (name.empty() || !isPrintableAscii(name))
                fail("ingredientNames override contains empty or non-printable ID");
        }
    }

    // Active battle policy enforcement.
    if (saved.hasActiveBattle) {
        if (!saved.activeBattleMapPath || saved.activeBattleMapPath->empty() ||
            !isPrintableAscii(*saved.activeBattleMapPath))
            fail("active battle save missing valid map path");
        if (options.activeBattlePolicy == ActiveBattleImportPolicy::refuse)
            fail("refusing active PE32 battle save under ActiveBattleImportPolicy::refuse");
    }

    // Validate player realm location (must resolve to a valid 1-based region in 1..regionCount).
    const auto& playerRealm = saved.realmWizards[saved.playerWizardIndex];
    if (playerRealm.slot != saved.playerWizardIndex)
        fail("realmWizards slot numbering mismatch");
    if (playerRealm.location < 1 || static_cast<std::uint32_t>(playerRealm.location) > saved.regionCount)
        fail("imported player location outside 1..regionCount");
    if (playerRealm.requestedLocation < 0 ||
        static_cast<std::uint32_t>(playerRealm.requestedLocation) > saved.regionCount)
        fail("imported player requestedLocation outside 0..regionCount");

    // Build native CampaignState.
    CampaignImportResult result;
    result.hadActiveBattle = saved.hasActiveBattle;
    result.activeBattleMapPath = saved.activeBattleMapPath;
    result.activeBattleRegionId = saved.activeBattleRegionId;
    result.activeBattlePrngSeed = saved.activeBattlePrngSeed;
    result.totalRegions = saved.regionCount;
    result.activeWizardRecords = static_cast<std::uint32_t>(saved.activeWizards.size());
    result.gameMode = saved.gameMode;
    result.ratingMax = static_cast<std::int32_t>(
        std::min<std::uint32_t>(saved.ratingMax, 0x7fffffffu));
    result.ratingEarned = static_cast<std::int32_t>(
        std::min<std::uint32_t>(saved.ratingEarned, 0x7fffffffu));
    if (saved.scriptState.populated) {
        result.scriptFlags = saved.scriptState.activeFlags;
        result.completedGlobalRegionFlags = saved.scriptState.completedRegionFlags;
        result.scriptCharacters = saved.scriptState.characters;
    }

    CampaignState& state = result.state;
    state.identity = options.identity;
    state.difficulty = saved.difficulty;
    state.transition = 0;
    state.realm = saved.realmName;
    state.completed = false;

    // Build wizard roster (slots 0..wizardCount-1) with deterministic unique IDs.
    std::set<std::string> usedWizardIds;
    std::vector<std::string> wizardIds(saved.wizardCount);
    wizardIds[saved.playerWizardIndex] = saved.playerWizard.name;
    usedWizardIds.insert(saved.playerWizard.name);
    state.player = saved.playerWizard.name;

    for (std::uint32_t i = 0; i < saved.wizardCount; ++i) {
        if (saved.realmWizards[i].slot != i)
            fail("realmWizards slot index mismatch");
        if (i == saved.playerWizardIndex)
            continue;
        std::string candidate;
        const auto activeIt = activeBySlot.find(i);
        if (activeIt != activeBySlot.end() && !activeIt->second->name.empty() &&
            activeIt->second->name != "<_wizard_name_>" && !usedWizardIds.count(activeIt->second->name)) {
            candidate = activeIt->second->name;
        } else {
            candidate = formatId("wizard-", i, 2);
            if (usedWizardIds.count(candidate))
                candidate = formatId("realm-wizard-", i, 2);
        }
        if (!usedWizardIds.insert(candidate).second)
            fail("unable to assign unique native wizard ID");
        wizardIds[i] = std::move(candidate);
    }

    state.wizards.reserve(saved.wizardCount);
    for (std::uint32_t i = 0; i < saved.wizardCount; ++i) {
        CampaignWizard w;
        w.id = wizardIds[i];
        const assets::SavedWizardProfile* src = nullptr;
        if (i == saved.playerWizardIndex)
            src = &saved.playerWizard;
        else if (const auto it = activeBySlot.find(i); it != activeBySlot.end())
            src = it->second;

        if (src) {
            w.experience = src->experience;
            w.attributes = {
                src->maxMana,
                src->maxHealth,
                src->controlLimit,
                static_cast<std::int32_t>(src->talismanCounts[0]),
                static_cast<std::int32_t>(src->talismanCounts[1]),
                static_cast<std::int32_t>(src->talismanCounts[2]),
            };
            w.spells.reserve(src->unlockedSpells.size());
            for (auto sp : src->unlockedSpells)
                w.spells.push_back(spellId(sp, options));
            w.inventory.reserve(src->ingredients.size() + src->otherInventory.size());
            for (auto ing : src->ingredients)
                w.inventory.push_back(ingredientId(ing, options));
            for (auto item : src->otherInventory)
                w.inventory.push_back(formatId("item-", item, 1));
        }
        state.wizards.push_back(std::move(w));
    }

    // Build realm and region ownership/completion state.
    std::set<std::uint32_t> scriptCompletedRegions;
    std::uint32_t realmFlagOffset = 0u;
    if (saved.scriptState.populated) {
        scriptCompletedRegions.insert(saved.scriptState.completedRegionFlags.begin(),
                                      saved.scriptState.completedRegionFlags.end());
        const std::string_view realmKey =
            saved.realmShortName.empty() ? std::string_view(saved.realmName)
                                         : std::string_view(saved.realmShortName);
        if (realmKey == "greek" || realmKey == "Greek")
            realmFlagOffset = 8u;
        else if (realmKey == "medieval" || realmKey == "Medieval")
            realmFlagOffset = 20u;
    }
    CampaignRealm realm;
    realm.id = saved.realmName;
    realm.regions.reserve(saved.regionCount);
    for (std::uint32_t i = 0; i < saved.regionCount; ++i) {
        const auto ownerIdx = saved.regionOwners[i];
        if (ownerIdx < -1 || ownerIdx >= static_cast<std::int32_t>(saved.wizardCount))
            fail("imported region owner out of wizardCount range");
        CampaignRegion reg;
        reg.id = options.regionNames ? (*options.regionNames)[i] : formatId("region-", i + 1, 2);
        if (ownerIdx >= 0)
            reg.owner = wizardIds[static_cast<std::size_t>(ownerIdx)];
        const bool scriptFlagDone =
            saved.scriptState.populated &&
            scriptCompletedRegions.count(realmFlagOffset + i) != 0u;
        reg.completed = (ownerIdx == static_cast<std::int32_t>(saved.playerWizardIndex)) ||
                        scriptFlagDone;
        if (reg.completed)
            ++result.controlledRegions;
        realm.regions.push_back(std::move(reg));
    }
    state.region = realm.regions[static_cast<std::size_t>(playerRealm.location - 1)].id;
    state.realms.push_back(std::move(realm));

    // Build S7 spellbook, talisman, ingredient, and grimoire state.
    CampaignSpellbookState sb;
    sb.talismanCounts = saved.playerWizard.talismanCounts;
    sb.ownedIngredients = saved.playerWizard.ingredients;
    sb.otherInventory = saved.playerWizard.otherInventory;
    sb.unlockedSpells = saved.playerWizard.unlockedSpells;
    sb.magicResistance = saved.playerWizard.magicResistance;
    sb.intelligence = saved.playerWizard.intelligence;
    sb.realmRank = saved.playerWizard.realmRank;
    sb.realmStep = saved.playerWizard.realmStep;
    sb.nextRealm = saved.nextRealmPath;
    sb.lastRegion = saved.lastRegion;
    sb.playerLocation = static_cast<std::uint32_t>(playerRealm.location);
    sb.playerRequestedLocation = static_cast<std::uint32_t>(playerRealm.requestedLocation);

    if (saved.spellbox.populated) {
        for (std::size_t a = 0; a < 3; ++a) {
            if (saved.spellbox.talismanCounts[a] > sb.talismanCounts[a])
                fail("imported spellbox talisman count exceeds player wizard talisman count");
        }
        std::set<std::uint32_t> unlocked(sb.unlockedSpells.begin(), sb.unlockedSpells.end());
        sb.equippedTalismans.reserve(saved.spellbox.assignments.size());
        for (const auto& assign : saved.spellbox.assignments) {
            if (assign.alignment >= 3u || assign.slot >= saved.spellbox.talismanCounts[assign.alignment] ||
                assign.ingredientId >= 21u)
                fail("imported spellbox assignment out of bounds");
            if (options.ingredientRecipes) {
                const auto expectedSpell = (*options.ingredientRecipes)[assign.ingredientId][assign.alignment];
                if (!unlocked.count(expectedSpell))
                    fail("equipped talisman recipe spell missing from imported unlockedSpells");
            }
            sb.equippedTalismans.push_back({assign.alignment, assign.slot, assign.ingredientId});
        }
        sb.shelfIngredients = saved.spellbox.shelfIngredients;
    }

    if (saved.playerWizard.hasGrimoire) {
        for (std::uint16_t idx = 0; idx < 1240u; ++idx) {
            const auto level = saved.playerWizard.grimoireKnowledge[idx];
            if (level > 0u)
                sb.grimoire.push_back({idx, level});
        }
        result.grimoireEntries = static_cast<std::uint32_t>(sb.grimoire.size());
    }
    state.spellbook = std::move(sb);
    if (result.ratingMax > 0 || result.ratingEarned > 0) {
        state.pe32Rating = CampaignPe32Rating{result.ratingMax, result.ratingEarned};
    }

    // Optional battle metadata recording (without PE32 entity restoration).
    if (saved.hasActiveBattle &&
        options.activeBattlePolicy == ActiveBattleImportPolicy::recordMetadata) {
        state.transition = 1;
        CampaignBattle b;
        b.realm = state.realm;
        b.region = state.region;
        b.map = normalizeMapPath(*saved.activeBattleMapPath);
        b.attempt = 1;
        b.participants.push_back(state.player);
        const auto regionOwner = saved.regionOwners[static_cast<std::size_t>(playerRealm.location - 1)];
        if (regionOwner >= 0 && static_cast<std::uint32_t>(regionOwner) != saved.playerWizardIndex)
            b.participants.push_back(wizardIds[static_cast<std::size_t>(regionOwner)]);
        state.battle = std::move(b);
    }

    // Fail-closed self-validation through the native MNMCAMP encoder.
    (void)encodeCampaign(state, options.limits);
    return result;
}

CampaignCheckpoint importOriginalCampaignCheckpoint(const assets::SavedCampaignProgress& saved,
                                                    const CampaignImportOptions& options,
                                                    const Limits& worldLimits) {
    auto imported = importOriginalCampaign(saved, options);
    World world(0);
    auto worldState = world.state();
    if (imported.state.battle)
        worldState.map = imported.state.battle->map;
    CampaignCheckpoint checkpoint{std::move(worldState), std::move(imported.state)};
    // Full envelope validation before returning.
    (void)encodeCampaignSnapshot(checkpoint, options.identity, worldLimits, options.limits);
    return checkpoint;
}

} // namespace mnm::game
