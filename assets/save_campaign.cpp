#include "save_world.hpp"
#include "persistence_internal.hpp"
#include <algorithm>
#include <set>

namespace mnm::assets {
namespace {
using namespace persistence_detail;

constexpr std::size_t kWizardPrefixBytes = 0x14a;
constexpr std::size_t kWizardRecordsBytes = 1000;
constexpr std::size_t kWizardExtensionBytes = 0x57c;
constexpr std::size_t kGrimoireBytes = 1240; // 10 chapters * 124 entries.
constexpr std::size_t kControllerBytes = 0x16c; // 3 + 63 + 25 DWORDs.
constexpr std::size_t kGlobalsBytes = 0x18;
constexpr std::size_t kScriptStateBytes = 0x3268; // 200*0x40 + 60 flags + 44 region flags.
constexpr std::size_t kScriptCharacterCount = 200;
constexpr std::size_t kScriptCharacterStride = 0x40;
constexpr std::size_t kScriptFlagsOffset = kScriptCharacterCount * kScriptCharacterStride; // 0x3200
constexpr std::size_t kScriptFlagsCount = 60;
constexpr std::size_t kScriptRegionsOffset = kScriptFlagsOffset + kScriptFlagsCount; // 0x323c
constexpr std::size_t kScriptRegionsCount = 44;
constexpr std::size_t kPathsBytes = 0x200;
constexpr std::size_t kRealmBytes = 0x13dc;
constexpr std::uint32_t kIngredientCount = 21;
constexpr std::uint32_t kInventorySlots = 25;
constexpr std::uint32_t kMaxTalismansPerAlignment = 7;
constexpr std::uint32_t kMaxSpellId = 103;
constexpr std::uint32_t kMaxExperience = 1000000000u;

bool isPrintableAscii(const std::string& text) {
    for (unsigned char ch : text) {
        if (ch < 32u || ch == 127u)
            return false;
    }
    return true;
}

std::optional<std::uint32_t> canonicalRealmRegionCount(const std::string& realm) {
    if (realm == "Celtic") return 9u;
    if (realm == "Greek") return 14u;
    if (realm == "Medieval") return 17u;
    return std::nullopt;
}

SavedWizardProfile decodeWizardRecord(const SavedWizard& raw, std::uint32_t slot, bool isPrimaryPlayer) {
    if (raw.prefix.size() != kWizardPrefixBytes)
        fail(PersistenceErrorCode::malformedData, slot, "wizard prefix must be 0x14a bytes");
    if (raw.records.size() != kWizardRecordsBytes)
        fail(PersistenceErrorCode::malformedData, slot, "wizard action records must be 1000 bytes");
    if (raw.entries.size() > 42)
        fail(PersistenceErrorCode::limitExceeded, slot, "wizard start-object entry count exceeds 42");
    if (raw.extension && raw.extension->size() != kWizardExtensionBytes)
        fail(PersistenceErrorCode::malformedData, slot, "wizard extension must be 0x57c bytes");

    SavedWizardProfile w;
    w.slot = slot;
    w.active = word(raw.prefix, 0x00) != 0;
    w.kind = word(raw.prefix, 0x04);
    w.secondary = word(raw.prefix, 0x08) != 0;
    w.name = fixedString(raw.prefix, 0x0c, 16);
    w.animationFile = fixedString(raw.prefix, 0x104, 0x46);
    w.maxMana = signedWord(raw.prefix, 0x3c);
    w.maxHealth = signedWord(raw.prefix, 0x40);
    w.controlLimit = signedWord(raw.prefix, 0x44);
    w.magicResistance = signedWord(raw.prefix, 0x48);
    w.intelligence = signedWord(raw.prefix, 0x4c);
    w.combatModifier = signedWord(raw.prefix, 0x50);
    w.difficultyModifier = signedWord(raw.prefix, 0x54);
    w.experience = word(raw.prefix, 0x58);
    for (std::size_t i = 0; i < 9; ++i)
        w.aiWeights[i] = signedWord(raw.prefix, 0x60 + i * 4);
    for (std::size_t i = 0; i < 3; ++i)
        w.talismanCounts[i] = word(raw.prefix, 0xf0 + i * 4);
    w.realmRank = word(raw.prefix, 0xfc);
    w.realmStep = word(raw.prefix, 0x100);
    w.startObjects = raw.entries;

    if (!w.active && !isPrimaryPlayer)
        return w;

    if (isPrimaryPlayer) {
        if (!w.active)
            fail(PersistenceErrorCode::malformedData, slot, "player wizard record is inactive");
        if (w.secondary)
            fail(PersistenceErrorCode::malformedData, slot, "player wizard record is marked secondary");
        if (w.name.empty() || !isPrintableAscii(w.name))
            fail(PersistenceErrorCode::malformedData, slot, "player wizard name is empty or non-printable");
        if (w.maxMana < 0 || w.maxMana > 1000)
            fail(PersistenceErrorCode::malformedData, 0x3c, "player wizard maxMana out of campaign bounds (0..1000)");
        if (w.maxHealth < 0 || w.maxHealth > 800)
            fail(PersistenceErrorCode::malformedData, 0x40, "player wizard maxHealth out of campaign bounds (0..800)");
        if (w.controlLimit < 0 || w.controlLimit > 40)
            fail(PersistenceErrorCode::malformedData, 0x44, "player wizard controlLimit out of campaign bounds (0..40)");
    } else {
        if (!isPrintableAscii(w.name))
            fail(PersistenceErrorCode::malformedData, 0x0c, "active wizard name contains non-printable bytes");
        if (w.maxMana < 0 || w.maxMana > 10000)
            fail(PersistenceErrorCode::malformedData, 0x3c, "active wizard maxMana out of bounds");
        if (w.maxHealth < 0 || w.maxHealth > 10000)
            fail(PersistenceErrorCode::malformedData, 0x40, "active wizard maxHealth out of bounds");
        if (w.controlLimit < 0 || w.controlLimit > 200)
            fail(PersistenceErrorCode::malformedData, 0x44, "active wizard controlLimit out of bounds");
    }

    if (!isPrintableAscii(w.animationFile))
        fail(PersistenceErrorCode::malformedData, 0x104, "wizard animationFile contains non-printable bytes");
    if (w.magicResistance < 0 || w.magicResistance > 1000)
        fail(PersistenceErrorCode::malformedData, 0x48, "wizard magicResistance out of bounds");
    if (w.intelligence < 0 || w.intelligence > 1000)
        fail(PersistenceErrorCode::malformedData, 0x4c, "wizard intelligence out of bounds");
    if (w.experience > kMaxExperience)
        fail(PersistenceErrorCode::malformedData, 0x58, "wizard experience exceeds 1000000000");

    for (std::size_t a = 0; a < 3; ++a) {
        if (w.talismanCounts[a] > kMaxTalismansPerAlignment)
            fail(PersistenceErrorCode::malformedData, 0xf0 + a * 4, "wizard talisman count exceeds 7");
    }

    // Inventory slots at +0x8c (25 DWORDs): 0..20 spell ingredients, 0xffffffff empty, >=21 special.
    std::uint32_t ingredientMask = 0;
    for (std::uint32_t s = 0; s < kInventorySlots; ++s) {
        const auto id = word(raw.prefix, 0x8c + s * 4);
        if (id == 0xffffffffu)
            continue;
        if (id < kIngredientCount) {
            if (ingredientMask & (1u << id))
                fail(PersistenceErrorCode::malformedData, 0x8c + s * 4, "duplicate spell ingredient in wizard inventory");
            ingredientMask |= (1u << id);
            w.ingredients.push_back(id);
        } else {
            w.otherInventory.push_back(id);
        }
    }

    // Unlocked spells list: listHeader[1] is the active spell count within list[0..capacity-1].
    const auto activeSpells = raw.listHeader[1];
    if (activeSpells > raw.list.size())
        fail(PersistenceErrorCode::malformedData, slot, "wizard unlocked spell count exceeds list capacity");
    std::set<std::uint32_t> seenSpells;
    w.unlockedSpells.reserve(activeSpells);
    for (std::uint32_t i = 0; i < activeSpells; ++i) {
        const auto spellId = raw.list[i];
        if (spellId > kMaxSpellId)
            fail(PersistenceErrorCode::malformedData, slot, "wizard unlocked spell ID exceeds catalog bound (103)");
        if (!seenSpells.insert(spellId).second)
            fail(PersistenceErrorCode::malformedData, slot, "duplicate unlocked spell ID in wizard list");
        w.unlockedSpells.push_back(spellId);
    }

    if (raw.extension) {
        w.hasGrimoire = true;
        w.grimoireKnowledge.assign(raw.extension->begin(), raw.extension->begin() + kGrimoireBytes);
        for (std::size_t i = 0; i < kGrimoireBytes; ++i) {
            if (w.grimoireKnowledge[i] > 4u)
                fail(PersistenceErrorCode::malformedData, i, "grimoire knowledge level exceeds 4");
        }
    }

    return w;
}

SavedSpellboxController decodeController(const Bytes& controller) {
    if (controller.size() != kControllerBytes)
        fail(PersistenceErrorCode::malformedData, 0, "spellbox controller block must be 0x16c bytes");

    SavedSpellboxController out;
    for (std::size_t a = 0; a < 3; ++a) {
        out.talismanCounts[a] = word(controller, a * 4);
        if (out.talismanCounts[a] > kMaxTalismansPerAlignment)
            fail(PersistenceErrorCode::malformedData, a * 4, "controller talisman count exceeds 7");
        if (out.talismanCounts[a] > 0)
            out.populated = true;
    }

    std::uint32_t seenMask = 0;
    for (std::uint32_t a = 0; a < 3; ++a) {
        for (std::uint32_t s = 0; s < 21; ++s) {
            const std::size_t off = 12 + (a * 21 + s) * 4;
            const auto v = signedWord(controller, off);
            if (v == -1)
                continue;
            if (v < 0 || static_cast<std::uint32_t>(v) >= kIngredientCount)
                fail(PersistenceErrorCode::malformedData, off, "controller talisman slot holds invalid ingredient ID");
            if (s >= out.talismanCounts[a])
                fail(PersistenceErrorCode::malformedData, off, "controller talisman assignment exceeds owned talisman count");
            const auto id = static_cast<std::uint32_t>(v);
            if (seenMask & (1u << id))
                fail(PersistenceErrorCode::malformedData, off, "duplicate ingredient in controller talisman slots");
            seenMask |= (1u << id);
            out.populated = true;
            out.assignments.push_back({a, s, id});
        }
    }

    for (std::uint32_t s = 0; s < kInventorySlots; ++s) {
        const std::size_t off = 12 + 63 * 4 + s * 4;
        const auto v = signedWord(controller, off);
        if (v == -1)
            continue;
        if (v < 0 || static_cast<std::uint32_t>(v) >= kIngredientCount)
            fail(PersistenceErrorCode::malformedData, off, "controller shelf slot holds invalid ingredient ID");
        const auto id = static_cast<std::uint32_t>(v);
        if (seenMask & (1u << id))
            fail(PersistenceErrorCode::malformedData, off, "duplicate ingredient across controller talisman and shelf slots");
        seenMask |= (1u << id);
        out.populated = true;
        out.shelfIngredients.push_back(id);
    }

    return out;
}

SavedScriptState decodeScriptState(const Bytes& raw) {
    SavedScriptState out;
    if (raw.empty())
        return out;
    if (raw.size() != kScriptStateBytes)
        fail(PersistenceErrorCode::malformedData, 0, "campaign ScriptState block must be 0x3268 bytes");
    out.populated = true;
    for (std::uint32_t slot = 0; slot < kScriptCharacterCount; ++slot) {
        const std::size_t off = std::size_t(slot) * kScriptCharacterStride;
        const std::uint32_t valid = word(raw, off);
        if (valid == 0u)
            continue;
        const std::string name = fixedString(raw, off + 0x04, 32);
        if (!isPrintableAscii(name))
            fail(PersistenceErrorCode::malformedData, off + 0x04, "ScriptState character name contains non-printable bytes");
        const std::int32_t status = signedWord(raw, off + 0x24);
        if (status < 0 || status > 5)
            fail(PersistenceErrorCode::malformedData, off + 0x24, "ScriptState character campaignStatus out of bounds (0..5)");
        const std::int32_t creatureId = signedWord(raw, off + 0x28);
        out.characters.push_back({slot, name, status, creatureId});
    }
    for (std::uint32_t i = 0; i < kScriptFlagsCount; ++i) {
        if (raw[kScriptFlagsOffset + i] != 0u)
            out.activeFlags.push_back(i);
    }
    for (std::uint32_t i = 0; i < kScriptRegionsCount; ++i) {
        if (raw[kScriptRegionsOffset + i] != 0u)
            out.completedRegionFlags.push_back(i);
    }
    return out;
}

} // namespace

std::uint32_t pe32RealmRegionFlagOffset(std::string_view realmName) {
    std::string low(realmName);
    for (char& ch : low) {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (low == "greek")
        return 8u;
    if (low == "medieval")
        return 20u;
    return 0u;
}

PersistenceResult<SavedCampaignProgress> decodeSavedCampaign(const SavedGame& save,
                                                             const SavedCampaignOptions& options) {
    return guarded<SavedCampaignProgress>([&] {
        if (save.version != 20)
            fail(PersistenceErrorCode::unsupportedVersion, 4, "only version-20 saves supported for semantic import");
        if (save.paths.size() != kPathsBytes)
            fail(PersistenceErrorCode::malformedData, 0x0c, "paths block must be 0x200 bytes");
        if (save.realm.raw.size() != kRealmBytes)
            fail(PersistenceErrorCode::malformedData, 0, "realm state block must be 0x13dc bytes");
        if (save.globals.size() != kGlobalsBytes)
            fail(PersistenceErrorCode::malformedData, 0, "globals block must be 0x18 bytes");
        if (save.worldMarker != 0 && save.worldMarker != 0x17)
            fail(PersistenceErrorCode::malformedData, 0, "unsupported save world marker");

        SavedCampaignProgress out;
        out.accountingValue = save.accountingValue;
        out.counters = save.counters;
        out.ratingMax = save.counters[0];    // 0x006e2034: g_campaignMaxPossibleXP_x4.
        out.ratingEarned = save.counters[1]; // 0x006e2038: g_campaignWeightedEarnedXP.
        out.realmConfigPath = fixedString(save.paths, 0, 256);
        out.realmShortName = fixedString(save.paths, 256, 256);
        if (!isPrintableAscii(out.realmConfigPath) || !isPrintableAscii(out.realmShortName))
            fail(PersistenceErrorCode::malformedData, 0x0c, "save path strings contain non-printable bytes");

        for (std::size_t i = 0; i < 6u; ++i)
            out.globals[i] = word(save.globals, i * 4u);
        out.gameMode = out.globals[4];   // 0x00689920: 5=single-player campaign.
        out.difficulty = out.globals[5]; // 0x00689924: 0..3.
        if (out.difficulty > 3)
            fail(PersistenceErrorCode::malformedData, 0x14, "saved campaign difficulty out of bounds (0..3)");

        out.scriptState = decodeScriptState(save.scriptState);

        const auto& realm = save.realm;
        if (realm.name.empty() || !isPrintableAscii(realm.name))
            fail(PersistenceErrorCode::malformedData, 0, "realm name is empty or non-printable");
        if (!isPrintableAscii(realm.nextRealm))
            fail(PersistenceErrorCode::malformedData, 0x10c, "nextRealm path contains non-printable bytes");

        std::optional<std::uint32_t> regionCount = options.regionCountOverride;
        if (regionCount) {
            if (*regionCount < 1 || *regionCount > 20)
                fail(PersistenceErrorCode::limitExceeded, 0, "regionCountOverride must be in 1..20");
        } else {
            regionCount = canonicalRealmRegionCount(realm.name);
        }
        if (options.requireKnownRealm && !canonicalRealmRegionCount(realm.name))
            fail(PersistenceErrorCode::malformedData, 0, "unknown original campaign realm name");
        if (!regionCount)
            fail(PersistenceErrorCode::malformedData, 0, "unknown realm requires explicit regionCountOverride");

        if (realm.wizardCount < 1 || realm.wizardCount > 80)
            fail(PersistenceErrorCode::malformedData, 0x104, "realm wizardCount out of bounds (1..80)");
        if (realm.playerWizard < 0 || realm.playerWizard >= realm.wizardCount)
            fail(PersistenceErrorCode::malformedData, 0x100, "realm playerWizard index out of bounds");
        if (realm.lastRegion != -1 &&
            (realm.lastRegion < 1 || static_cast<std::uint32_t>(realm.lastRegion) > *regionCount))
            fail(PersistenceErrorCode::malformedData, 0x108, "realm lastRegion out of bounds");

        out.realmName = realm.name;
        out.nextRealmPath = realm.nextRealm;
        out.playerWizardIndex = static_cast<std::uint32_t>(realm.playerWizard);
        out.wizardCount = static_cast<std::uint32_t>(realm.wizardCount);
        out.lastRegion = realm.lastRegion;
        out.regionCount = *regionCount;

        out.realmWizards.reserve(out.wizardCount);
        for (std::uint32_t i = 0; i < out.wizardCount; ++i) {
            if (!isPrintableAscii(realm.wizardNames[i]))
                fail(PersistenceErrorCode::malformedData, 0x84c + i * 16, "realm wizard name contains non-printable bytes");
            out.realmWizards.push_back({
                i,
                realm.wizardNames[i],
                realm.icons[i],
                realm.eligibility[i],
                realm.locations[i],
                realm.requestedLocations[i],
                realm.flags[i],
            });
        }

        out.regionOwners.reserve(out.regionCount);
        for (std::uint32_t i = 0; i < out.regionCount; ++i) {
            const auto owner = realm.regionOwners[i];
            if (owner < -1 || owner >= realm.wizardCount)
                fail(PersistenceErrorCode::malformedData, 0x138c + i * 4, "realm region owner out of wizard range");
            out.regionOwners.push_back(owner);
        }

        // Validate all 80 wizard records structurally and extract active profiles.
        for (std::uint32_t i = 0; i < 80; ++i) {
            const bool isPlayer = (i == out.playerWizardIndex);
            auto profile = decodeWizardRecord(save.wizards[i], i, isPlayer);
            if (isPlayer)
                out.playerWizard = profile;
            if (profile.active) {
                if (i >= out.wizardCount)
                    fail(PersistenceErrorCode::malformedData, i, "active wizard record beyond realm wizardCount");
                out.activeWizards.push_back(std::move(profile));
            }
        }

        out.spellbox = decodeController(save.controller);
        if (options.requireSpellboxConsistency && out.spellbox.populated) {
            for (std::size_t a = 0; a < 3; ++a) {
                if (out.spellbox.talismanCounts[a] > out.playerWizard.talismanCounts[a])
                    fail(PersistenceErrorCode::malformedData, a * 4,
                         "controller talisman count exceeds player wizard talisman count");
            }
            std::uint32_t ownedMask = 0;
            for (auto id : out.playerWizard.ingredients)
                ownedMask |= (1u << id);
            for (const auto& assign : out.spellbox.assignments) {
                if (!(ownedMask & (1u << assign.ingredientId)))
                    fail(PersistenceErrorCode::malformedData, assign.ingredientId,
                         "controller talisman assigns ingredient not owned by player wizard");
            }
            for (auto id : out.spellbox.shelfIngredients) {
                if (!(ownedMask & (1u << id)))
                    fail(PersistenceErrorCode::malformedData, id,
                         "controller shelf holds ingredient not owned by player wizard");
            }
        }

        if (options.ingredientRecipes && out.spellbox.populated) {
            std::set<std::uint32_t> unlocked(out.playerWizard.unlockedSpells.begin(),
                                             out.playerWizard.unlockedSpells.end());
            for (const auto& assign : out.spellbox.assignments) {
                const auto expectedSpell = (*options.ingredientRecipes)[assign.ingredientId][assign.alignment];
                if (!unlocked.count(expectedSpell))
                    fail(PersistenceErrorCode::malformedData, expectedSpell,
                         "equipped talisman recipe spell missing from player unlockedSpells");
            }
        }

        if (save.worldMarker == 0x17) {
            if (!save.worldGlobals || save.worldGlobals->size() != kGlobalsBytes)
                fail(PersistenceErrorCode::malformedData, 0, "active battle save missing 24-byte worldGlobals");
            if (save.worldTail.size() < 256)
                fail(PersistenceErrorCode::malformedData, 0, "active battle save truncated before 256-byte mapPath");
            auto mapPath = fixedString(save.worldTail, 0, 256);
            if (mapPath.empty() || !isPrintableAscii(mapPath))
                fail(PersistenceErrorCode::malformedData, 0, "active battle mapPath is empty or non-printable");
            out.hasActiveBattle = true;
            out.activeBattleMapPath = std::move(mapPath);
            out.activeBattleRegionId = word(*save.worldGlobals, 0);   // 0x00656620.
            out.activeBattlePrngSeed = word(*save.worldGlobals, 4);   // 0x00656624.
        } else {
            if (!save.worldTail.empty())
                fail(PersistenceErrorCode::malformedData, 0, "campaign-only save must not have worldTail bytes");
            out.hasActiveBattle = false;
        }

        return out;
    });
}

PersistenceResult<SavedCampaignProgress> loadSavedCampaign(AssetFile& file, bool packed,
                                                           const PersistenceLimits& limits,
                                                           const SavedCampaignOptions& options) {
    auto saved = loadSavedGame(file, packed, limits);
    if (auto* err = std::get_if<PersistenceError>(&saved))
        return *err;
    return decodeSavedCampaign(std::get<SavedGame>(saved), options);
}

} // namespace mnm::assets
