#include "campaign_progression.hpp"
#include <algorithm>
#include <cstdio>
#include <set>
#include <stdexcept>

namespace mnm::game {
namespace {

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string formatId(const char* prefix, std::uint32_t value, unsigned width) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s%0*u", prefix, static_cast<int>(width), value);
    return buf;
}

std::optional<std::uint32_t> parseTrailingRegionOrdinal(const std::string& id) {
    // Matches "region-01" .. "region-20" or numeric strings.
    std::size_t end = id.size();
    while (end > 0 && id[end - 1] >= '0' && id[end - 1] <= '9')
        --end;
    if (end == id.size())
        return std::nullopt;
    std::uint32_t val = 0;
    for (std::size_t i = end; i < id.size(); ++i) {
        val = val * 10u + static_cast<std::uint32_t>(id[i] - '0');
        if (val > 1000u)
            return std::nullopt;
    }
    return val;
}

std::uint32_t playableCountForRealm(std::uint32_t realmIndex) {
    switch (realmIndex) {
    case 0: return kCelticPlayableRegions;
    case 1: return kGreekPlayableRegions;
    case 2: return kMedievalPlayableRegions;
    default: return 0;
    }
}

std::optional<std::uint32_t> realmIndexFromName(std::string_view name) {
    const std::string low = asciiLower(name);
    if (low == "celtic") return 0u;
    if (low == "greek") return 1u;
    if (low == "medieval") return 2u;
    return std::nullopt;
}

void ensureUniqueSorted(std::vector<std::uint32_t>& vec) {
    std::sort(vec.begin(), vec.end());
    vec.erase(std::unique(vec.begin(), vec.end()), vec.end());
}

void makeUndirected(std::vector<RealmRegionTopology>& regions) {
    std::map<std::uint32_t, std::set<std::uint32_t>> edges;
    for (const auto& r : regions)
        edges[r.localId];
    for (const auto& r : regions) {
        for (std::uint32_t nb : r.adjacentLocalIds) {
            if (nb == r.localId || edges.find(nb) == edges.end())
                continue;
            edges[r.localId].insert(nb);
            edges[nb].insert(r.localId);
        }
    }
    for (auto& r : regions)
        r.adjacentLocalIds.assign(edges[r.localId].begin(), edges[r.localId].end());
}

} // namespace

std::optional<std::uint32_t> globalCampaignRegionId(std::uint32_t realmIndex,
                                                    std::uint32_t localRegionId) {
    if (localRegionId == 0)
        return std::nullopt;
    switch (realmIndex) {
    case 0:
        return localRegionId <= kCelticPlayableRegions ? std::optional<std::uint32_t>(localRegionId)
                                                       : std::nullopt;
    case 1:
        return localRegionId <= kGreekPlayableRegions
                   ? std::optional<std::uint32_t>(kCelticPlayableRegions + localRegionId)
                   : std::nullopt;
    case 2:
        return localRegionId <= kMedievalPlayableRegions
                   ? std::optional<std::uint32_t>(kCelticPlayableRegions + kGreekPlayableRegions +
                                                  localRegionId)
                   : std::nullopt;
    default:
        return std::nullopt;
    }
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> localCampaignRegionId(
    std::uint32_t globalRegionId) {
    if (globalRegionId == 0 || globalRegionId > kTotalCampaignRegions)
        return std::nullopt;
    if (globalRegionId <= kCelticPlayableRegions)
        return std::make_pair(0u, globalRegionId);
    if (globalRegionId <= kCelticPlayableRegions + kGreekPlayableRegions)
        return std::make_pair(1u, globalRegionId - kCelticPlayableRegions);
    return std::make_pair(2u, globalRegionId - kCelticPlayableRegions - kGreekPlayableRegions);
}

const RealmRegionTopology* RealmTopology::findRegion(std::uint32_t localId) const {
    for (const auto& r : regions) {
        if (r.localId == localId)
            return &r;
    }
    return nullptr;
}

RealmTopology buildRealmTopology(
    std::uint32_t realmIndex,
    const assets::RealmConfig& config,
    const std::vector<std::string>& regionNames,
    const std::map<std::uint32_t, std::vector<std::uint32_t>>& adjacency) {
    if (realmIndex >= 3u)
        throw std::invalid_argument("realmIndex out of bounds");
    RealmTopology t;
    t.realmIndex = realmIndex;
    t.name = config.name.empty()
                 ? (realmIndex == 0 ? "Celtic" : (realmIndex == 1 ? "Greek" : "Medieval"))
                 : config.name;
    t.nextRealm = config.nextRealm;
    t.playerWizard = config.playerWizard;
    t.wizardCount = static_cast<std::uint32_t>(config.wizards.size());
    t.playableRegionCount = playableCountForRealm(realmIndex);
    t.finalBattleRegion = t.playableRegionCount;
    t.lastRegion = config.lastRegion > 0 ? static_cast<std::uint32_t>(config.lastRegion)
                                         : t.playableRegionCount;

    if (t.playerWizard >= 0 && static_cast<std::size_t>(t.playerWizard) < config.wizards.size()) {
        const auto loc = config.wizards[static_cast<std::size_t>(t.playerWizard)].location;
        t.startLocation = loc > 0 ? static_cast<std::uint32_t>(loc) : 1u;
    } else {
        t.startLocation = 1u;
    }

    std::uint32_t lastPopulatedOwner = 0;
    for (std::size_t i = 0; i < config.regionOwners.size(); ++i) {
        if (config.regionOwners[i].has_value())
            lastPopulatedOwner = static_cast<std::uint32_t>(i + 1);
    }
    const std::uint32_t maxNode =
        std::max({t.playableRegionCount, t.startLocation, t.lastRegion, lastPopulatedOwner});
    t.regions.reserve(maxNode);
    for (std::uint32_t localId = 1; localId <= maxNode; ++localId) {
        RealmRegionTopology r;
        r.localId = localId;
        r.globalId = globalCampaignRegionId(realmIndex, localId);
        if (localId - 1 < regionNames.size() && !regionNames[localId - 1].empty())
            r.name = regionNames[localId - 1];
        else
            r.name = formatId("region-", localId, 2);
        if (localId - 1 < config.regionOwners.size() && config.regionOwners[localId - 1])
            r.initialOwnerWizard = *config.regionOwners[localId - 1];
        else
            r.initialOwnerWizard = -1;
        r.isEntryNode = (!r.globalId.has_value() && localId == t.startLocation);
        r.isExitNode = (!r.globalId.has_value() && localId == t.lastRegion);
        if (const auto it = adjacency.find(localId); it != adjacency.end())
            r.adjacentLocalIds = it->second;
        t.regions.push_back(std::move(r));
    }
    makeUndirected(t.regions);
    return t;
}

std::array<RealmTopology, 3> canonicalInstalledCampaignTopology() {
    auto makeRealm = [](std::uint32_t realmIndex,
                        std::string name,
                        std::string nextRealm,
                        std::uint32_t wizardCount,
                        std::uint32_t startLoc,
                        std::uint32_t lastRegion,
                        const std::vector<std::string>& names,
                        const std::vector<std::int32_t>& owners,
                        const std::map<std::uint32_t, std::vector<std::uint32_t>>& adj) {
        assets::RealmConfig cfg;
        cfg.name = std::move(name);
        cfg.nextRealm = std::move(nextRealm);
        cfg.playerWizard = 0;
        cfg.lastRegion = static_cast<std::int32_t>(lastRegion);
        cfg.regionCount = static_cast<std::uint32_t>(owners.size());
        cfg.wizards.resize(wizardCount);
        if (!cfg.wizards.empty())
            cfg.wizards[0].location = static_cast<std::int32_t>(startLoc);
        for (std::int32_t o : owners)
            cfg.regionOwners.push_back(o);
        return buildRealmTopology(realmIndex, cfg, names, adj);
    };

    // Celtic (RealmView.cfg + Celtic_Silhouette_01..09 + Celtic_FlagPath_00..09)
    auto celtic = makeRealm(
        0, "Celtic", "realms\\greek\\greek.cfg", 9, 1, 9,
        {
            "The Forest of Pain",
            "The Plains of Greenhenge",
            "The Village of Joseph of Arimathea",
            "Fiddlers Green",
            "Apple Tree Orchard",
            "The Misty Marshes",
            "The Forest of Woodman's Hall",
            "Joyous Garde",
            "On to Aegea",
        },
        {1, 2, 3, 4, 5, 6, 7, 8, 8},
        {
            {1, {2, 3}},
            {2, {1, 3, 4, 5}},
            {3, {1, 2, 5}},
            {4, {2}},
            {5, {2, 3, 6, 7}},
            {6, {5, 7}},
            {7, {5, 6, 8}},
            {8, {7, 9}},
            {9, {8}},
        });

    // Greek (RealmView.cfg + Greek_Silhouette_01..14 + Greek_FlagPath_01..14)
    auto greek = makeRealm(
        1, "Greek", "realms\\medieval\\medieval.cfg", 13, 13, 14,
        {
            "The Base of Olympus",
            "Thessaly",
            "The Elysian Fields",
            "Delphi",
            "Parnassus",
            "Styx",
            "Thebes",
            "Colchis",
            "Mount Erymanthos",
            "Attica",
            "Sparta",
            "Knossos",
            "Arrival in Aegea",
            "On to Britannia",
        },
        {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 12},
        {
            {13, {1}},
            {1, {13, 2}},
            {2, {1, 3, 4}},
            {3, {2, 4, 5}},
            {4, {2, 3, 5, 6, 7}},
            {5, {3, 4}},
            {6, {4, 7}},
            {7, {4, 6, 10}},
            {8, {10}},
            {9, {10, 11}},
            {10, {7, 8, 9, 11}},
            {11, {9, 10, 12}},
            {12, {11, 14}},
            {14, {12}},
        });

    // Medieval (RealmView.cfg + Medieval_Silhouette_01..17 + Medieval_FlagPath_01..17)
    auto medieval = makeRealm(
        2, "Medieval", "", 17, 17, 16,
        {
            "Carbonek",
            "The Forest of Arden",
            "The Valley of Owain",
            "Altaripa",
            "St Michael's Mount",
            "Broceliande",
            "The Enchanted Garden",
            "Salisbury Plain",
            "Camelot",
            "Sepulchre of Pendragon",
            "Bedegraine",
            "The Gaste Forest",
            "The Tangled Wood",
            "Carleon",
            "Anglesey",
            "Dinas Emrys",
            "Arrival in Britannia",
        },
        {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0},
        {
            {17, {1}},
            {1, {17, 2}},
            {2, {1, 3, 7}},
            {3, {2, 4, 5, 7}},
            {4, {3, 5, 6}},
            {5, {3, 4, 6}},
            {6, {4, 5, 7}},
            {7, {2, 3, 6, 8}},
            {8, {7, 9, 10, 11}},
            {9, {8, 11}},
            {10, {8, 11, 12}},
            {11, {8, 9, 10, 12, 13, 14}},
            {12, {10, 11, 13}},
            {13, {11, 12, 14, 16}},
            {14, {11, 13, 15, 16}},
            {15, {14, 16}},
            {16, {13, 14, 15}},
        });

    return {std::move(celtic), std::move(greek), std::move(medieval)};
}

CampaignWizardProfile wizardProfileFromDefinition(const assets::WizardDefinition& def) {
    CampaignWizardProfile p;
    if (!def.stats.name.empty()) {
        p.name = def.stats.name;
        if (p.name.size() >= 2 && p.name.front() == '"' && p.name.back() == '"')
            p.name = p.name.substr(1, p.name.size() - 2);
    }
    if (def.stats.maxMana)
        p.maxMana = std::clamp(*def.stats.maxMana, 0, 1000);
    if (def.stats.maxHealth)
        p.maxHealth = std::clamp(*def.stats.maxHealth, 0, 800);
    if (def.stats.controlLimit)
        p.controlLimit = std::clamp(*def.stats.controlLimit, 0, 40);
    if (def.stats.magicResistance)
        p.magicResistance = std::clamp(*def.stats.magicResistance, 0, 1000);
    if (def.stats.intelligence)
        p.intelligence = std::clamp(*def.stats.intelligence, 0, 1000);
    if (def.stats.startTalismansLaw)
        p.talismanCounts[0] = static_cast<std::uint32_t>(std::clamp(*def.stats.startTalismansLaw, 0, 7));
    if (def.stats.startTalismansNeutral)
        p.talismanCounts[1] =
            static_cast<std::uint32_t>(std::clamp(*def.stats.startTalismansNeutral, 0, 7));
    if (def.stats.startTalismansChaos)
        p.talismanCounts[2] = static_cast<std::uint32_t>(std::clamp(*def.stats.startTalismansChaos, 0, 7));

    for (const auto& [id, enabled] : def.startMagicItems) {
        if (enabled && id < 21u)
            p.ownedIngredients.push_back(id);
    }
    for (const auto& [id, enabled] : def.startSpells) {
        if (enabled && id <= 103u)
            p.unlockedSpells.push_back(id);
    }
    ensureUniqueSorted(p.ownedIngredients);
    ensureUniqueSorted(p.unlockedSpells);
    return p;
}

CampaignWizardProfile defaultStartingCorneliusProfile() {
    CampaignWizardProfile p;
    p.name = "Cornelius";
    p.maxMana = 50;
    p.maxHealth = 200;
    p.controlLimit = 15;
    p.magicResistance = 45;
    p.intelligence = 45;
    p.talismanCounts = {1, 1, 1};
    // Matches Wizards/_start.wzd: Brimstone (1), Mandrake (3), Holly (4) & Brownie (1), Zombie (14), Fireball (71)
    p.ownedIngredients = {1, 3, 4};
    p.unlockedSpells = {1, 14, 71};
    return p;
}

AttributeUpgradeRule attributeUpgradeRule(WizardAttribute attr) {
    switch (attr) {
    case WizardAttribute::maxMana:         return {15, 5, 200};
    case WizardAttribute::maxHealth:       return {15, 20, 800};
    case WizardAttribute::controlLimit:    return {20, 1, 40};
    case WizardAttribute::magicResistance: return {15, 5, 100};
    case WizardAttribute::intelligence:    return {15, 5, 100};
    case WizardAttribute::talismanLaw:
    case WizardAttribute::talismanNeutral:
    case WizardAttribute::talismanChaos:   return {30, 1, 7};
    }
    throw std::invalid_argument("unknown wizard attribute");
}

std::optional<Pe32CharacterStat> toPe32CharacterStat(WizardAttribute attr) {
    switch (attr) {
    case WizardAttribute::maxMana:         return Pe32CharacterStat::mana;
    case WizardAttribute::maxHealth:       return Pe32CharacterStat::health;
    case WizardAttribute::controlLimit:    return Pe32CharacterStat::controlLimit;
    case WizardAttribute::talismanLaw:     return Pe32CharacterStat::talismanLaw;
    case WizardAttribute::talismanNeutral: return Pe32CharacterStat::talismanNeutral;
    case WizardAttribute::talismanChaos:   return Pe32CharacterStat::talismanChaos;
    case WizardAttribute::magicResistance:
    case WizardAttribute::intelligence:
        return std::nullopt;
    }
    return std::nullopt;
}

void CampaignProgression::validateRealmIndex(std::uint32_t realmIndex) const {
    if (realmIndex >= 3u)
        throw std::invalid_argument("realm index out of range");
}

const RealmTopology& CampaignProgression::realm(std::uint32_t realmIndex) const {
    validateRealmIndex(realmIndex);
    return topology_[realmIndex];
}

void CampaignProgression::setDifficulty(std::uint32_t difficulty) {
    if (difficulty > 3u)
        throw std::invalid_argument("campaign difficulty out of range");
    difficulty_ = difficulty;
}

void CampaignProgression::syncSpellbookRealmMeta() {
    spellbook_.magicResistance = magicResistance_;
    spellbook_.intelligence = intelligence_;
    spellbook_.nextRealm = topology_[activeRealm_].nextRealm;
    spellbook_.lastRegion = static_cast<std::int32_t>(topology_[activeRealm_].lastRegion);
    spellbook_.playerLocation = std::min<std::uint32_t>(playerLocation_, 20u);
    spellbook_.playerRequestedLocation = std::min<std::uint32_t>(selectedLocalRegion_, 20u);
    spellbook_.realmRank = activeRealm_;
    spellbook_.realmStep = static_cast<std::uint32_t>(completedRegionCount());
}

void CampaignProgression::addOwnedIngredient(std::uint32_t ingredientId) {
    if (ingredientId >= 21u)
        return;
    // Chapter 6 (Magic Items) section = ingredientId + 1 (1..21).
    (void)unlockGrimoireFlat(static_cast<std::uint16_t>(6u * 124u + (ingredientId + 1u)), 1u);
    if (std::find(spellbook_.ownedIngredients.begin(), spellbook_.ownedIngredients.end(),
                  ingredientId) != spellbook_.ownedIngredients.end()) {
        return;
    }
    spellbook_.ownedIngredients.push_back(ingredientId);
    ensureUniqueSorted(spellbook_.ownedIngredients);

    bool equipped = false;
    for (const auto& slot : spellbook_.equippedTalismans) {
        if (slot.ingredient == ingredientId) {
            equipped = true;
            break;
        }
    }
    if (!equipped) {
        spellbook_.shelfIngredients.push_back(ingredientId);
        ensureUniqueSorted(spellbook_.shelfIngredients);
    }
}

bool CampaignProgression::unlockGrimoireFlat(std::uint16_t flatIndex, std::uint8_t minLevel) {
    if (flatIndex >= 1240u || minLevel == 0u)
        return false;
    const std::uint8_t clamped = std::min<std::uint8_t>(minLevel, 4u);
    auto it = std::lower_bound(
        spellbook_.grimoire.begin(), spellbook_.grimoire.end(), flatIndex,
        [](const CampaignGrimoireEntry& e, std::uint16_t idx) { return e.index < idx; });
    if (it != spellbook_.grimoire.end() && it->index == flatIndex) {
        if (it->level >= clamped)
            return false;
        it->level = clamped;
        return true;
    }
    spellbook_.grimoire.insert(it, CampaignGrimoireEntry{flatIndex, clamped});
    return true;
}

std::uint8_t CampaignProgression::grimoireLevel(std::uint16_t flatIndex) const {
    if (flatIndex >= 1240u)
        return 0u;
    const auto it = std::lower_bound(
        spellbook_.grimoire.begin(), spellbook_.grimoire.end(), flatIndex,
        [](const CampaignGrimoireEntry& e, std::uint16_t idx) { return e.index < idx; });
    if (it != spellbook_.grimoire.end() && it->index == flatIndex)
        return it->level;
    return 0u;
}

std::size_t CampaignProgression::recordBattleObservations(
    const std::vector<std::uint32_t>& observedSpecies,
    const std::vector<std::uint32_t>& observedSpells,
    const std::vector<std::uint32_t>& observedArtifacts) {
    std::size_t newlyUnlocked = 0;
    for (std::uint32_t sp : observedSpecies) {
        if (sp == 22u) {
            if (unlockGrimoireFlat(static_cast<std::uint16_t>(5u * 124u + 22u), 1u))
                ++newlyUnlocked;
        } else if (sp >= 1u && sp <= 23u) {
            if (unlockGrimoireFlat(static_cast<std::uint16_t>(4u * 124u + sp), 1u))
                ++newlyUnlocked;
        }
    }
    for (std::uint32_t spellId : observedSpells) {
        if (spellId >= 1u && spellId <= 23u) {
            if (spellId == 22u) {
                if (unlockGrimoireFlat(static_cast<std::uint16_t>(5u * 124u + 22u), 1u))
                    ++newlyUnlocked;
            } else {
                if (unlockGrimoireFlat(static_cast<std::uint16_t>(4u * 124u + spellId), 1u))
                    ++newlyUnlocked;
                if (unlockGrimoireFlat(static_cast<std::uint16_t>(5u * 124u + 1u), 1u))
                    ++newlyUnlocked;
            }
        } else if (spellId > 23u && spellId <= 103u) {
            if (unlockGrimoireFlat(static_cast<std::uint16_t>(5u * 124u + spellId), 1u))
                ++newlyUnlocked;
        }
    }
    for (std::uint32_t artId : observedArtifacts) {
        if (artId >= 1u && artId <= 122u) {
            if (unlockGrimoireFlat(static_cast<std::uint16_t>(7u * 124u + artId), 1u))
                ++newlyUnlocked;
        }
    }
    return newlyUnlocked;
}

bool CampaignProgression::unlockSpell(std::uint32_t spellId, std::uint64_t xpCost) {
    if (spellId == 0u || spellId > 103u)
        return false;
    if (std::find(spellbook_.unlockedSpells.begin(), spellbook_.unlockedSpells.end(), spellId) !=
        spellbook_.unlockedSpells.end()) {
        return false;
    }
    if (xpCost > experience_)
        return false;
    experience_ -= xpCost;
    spellbook_.unlockedSpells.push_back(spellId);
    ensureUniqueSorted(spellbook_.unlockedSpells);
    (void)recordBattleObservations({}, {spellId}, {});
    syncSpellbookRealmMeta();
    return true;
}

CampaignProgression CampaignProgression::startNew(std::array<RealmTopology, 3> topology,
                                                  CampaignWizardProfile starter,
                                                  std::uint32_t difficulty,
                                                  CampaignIdentity identity) {
    if (difficulty > 3u)
        throw std::invalid_argument("campaign difficulty out of range");
    if (starter.name.empty())
        throw std::invalid_argument("player wizard name must be nonempty");

    CampaignProgression prog;
    prog.identity_ = std::move(identity);
    prog.topology_ = std::move(topology);
    prog.activeRealm_ = 0;
    prog.unlockedRealmMax_ = 0;
    prog.difficulty_ = difficulty;
    prog.playerLocation_ = prog.topology_[0].startLocation;
    prog.selectedLocalRegion_ = 1u;

    prog.playerName_ = starter.name;
    prog.maxMana_ = std::clamp(starter.maxMana, 0, 1000);
    prog.maxHealth_ = std::clamp(starter.maxHealth, 0, 800);
    prog.controlLimit_ = std::clamp(starter.controlLimit, 0, 40);
    prog.magicResistance_ = std::clamp(starter.magicResistance, 0, 1000);
    prog.intelligence_ = std::clamp(starter.intelligence, 0, 1000);

    for (std::size_t a = 0; a < 3; ++a)
        prog.spellbook_.talismanCounts[a] = std::min<std::uint32_t>(starter.talismanCounts[a], 7u);
    for (auto ing : starter.ownedIngredients)
        prog.addOwnedIngredient(ing);
    for (auto sp : starter.unlockedSpells) {
        if (sp <= 103u)
            prog.spellbook_.unlockedSpells.push_back(sp);
    }
    ensureUniqueSorted(prog.spellbook_.unlockedSpells);
    (void)prog.recordBattleObservations({}, prog.spellbook_.unlockedSpells, {});
    // Seed Chapter 1 (Celtic) Region 1 Grimoire knowledge at campaign start.
    (void)prog.unlockGrimoireFlat(static_cast<std::uint16_t>(1u * 124u + 1u), 1u);

    for (std::uint32_t rIdx = 0; rIdx < 3; ++rIdx) {
        for (const auto& reg : prog.topology_[rIdx].regions) {
            RegionProgressRecord rec;
            rec.ownerWizard = reg.initialOwnerWizard;
            prog.progress_[rIdx][reg.localId] = rec;
        }
    }
    prog.syncSpellbookRealmMeta();
    return prog;
}

bool CampaignProgression::isRegionOwnedByPlayer(std::uint32_t realmIndex,
                                                std::uint32_t localRegionId) const {
    validateRealmIndex(realmIndex);
    const auto it = progress_[realmIndex].find(localRegionId);
    if (it == progress_[realmIndex].end())
        return false;
    return it->second.ownerWizard == topology_[realmIndex].playerWizard;
}

bool CampaignProgression::isRegionCompleted(std::uint32_t realmIndex,
                                            std::uint32_t localRegionId) const {
    validateRealmIndex(realmIndex);
    const auto it = progress_[realmIndex].find(localRegionId);
    if (it == progress_[realmIndex].end())
        return false;
    return it->second.completed;
}

bool CampaignProgression::canEnterRegion(std::uint32_t realmIndex,
                                         std::uint32_t localRegionId) const {
    validateRealmIndex(realmIndex);
    if (realmIndex > unlockedRealmMax_)
        return false;
    const auto* node = topology_[realmIndex].findRegion(localRegionId);
    if (!node || !node->globalId.has_value())
        return false;
    if (isRegionOwnedByPlayer(realmIndex, localRegionId))
        return true;
    // Fresh-realm starting battle (e.g. Celtic Region 1 where player starts standing on enemy region 1).
    if (localRegionId == topology_[realmIndex].startLocation)
        return true;
    // Adjacent to any region currently owned by the player (including owned entry ships 13 / 17).
    for (std::uint32_t nb : node->adjacentLocalIds) {
        if (isRegionOwnedByPlayer(realmIndex, nb))
            return true;
    }
    return false;
}

std::vector<std::uint32_t> CampaignProgression::availableRegions(std::uint32_t realmIndex) const {
    validateRealmIndex(realmIndex);
    std::vector<std::uint32_t> result;
    for (const auto& r : topology_[realmIndex].regions) {
        if (r.globalId.has_value() && canEnterRegion(realmIndex, r.localId))
            result.push_back(r.localId);
    }
    return result;
}

bool CampaignProgression::selectRegion(std::uint32_t localRegionId) {
    if (!canEnterRegion(activeRealm_, localRegionId))
        return false;
    selectedLocalRegion_ = localRegionId;
    syncSpellbookRealmMeta();
    return true;
}

bool CampaignProgression::isRealmConquered(std::uint32_t realmIndex) const {
    validateRealmIndex(realmIndex);
    return isRegionCompleted(realmIndex, topology_[realmIndex].finalBattleRegion);
}

bool CampaignProgression::canAdvanceToNextRealm() const {
    return activeRealm_ < 2u && isRealmConquered(activeRealm_);
}

bool CampaignProgression::advanceToNextRealm() {
    if (!canAdvanceToNextRealm())
        return false;
    // Mark exit ship owned on leaving current realm (e.g. Celtic 9, Greek 14).
    const std::uint32_t exitNode = topology_[activeRealm_].lastRegion;
    if (auto it = progress_[activeRealm_].find(exitNode); it != progress_[activeRealm_].end())
        it->second.ownerWizard = topology_[activeRealm_].playerWizard;

    ++activeRealm_;
    unlockedRealmMax_ = std::max(unlockedRealmMax_, activeRealm_);
    playerLocation_ = topology_[activeRealm_].startLocation;
    selectedLocalRegion_ = 1u;
    // Unlock the new realm's Region 1 Grimoire entry (Chapter 2 = Greek, Chapter 3 = Medieval).
    (void)unlockGrimoireFlat(static_cast<std::uint16_t>((activeRealm_ + 1u) * 124u + 1u), 1u);
    ++transition_;
    syncSpellbookRealmMeta();
    return true;
}

bool CampaignProgression::switchRealm(std::uint32_t realmIndex) {
    validateRealmIndex(realmIndex);
    if (realmIndex > unlockedRealmMax_)
        return false;
    activeRealm_ = realmIndex;
    playerLocation_ = topology_[activeRealm_].startLocation;
    const auto avail = availableRegions(activeRealm_);
    selectedLocalRegion_ = avail.empty() ? 1u : avail.front();
    syncSpellbookRealmMeta();
    return true;
}

bool isPersistentCampaignArtifactId(std::uint32_t objectId) {
    if (objectId < 21u || objectId > 122u)
        return false;
    if (objectId >= 97u && objectId <= 117u)
        return false; // Spell ingredients (mapped to mitem 0..20)
    if (objectId >= 50u && objectId <= 57u)
        return false; // Chest, Door Key, Chest Key, Scrolls, Unused
    if (objectId == 59u || objectId == 61u)
        return false; // Unused slots
    return true;
}

CampaignSettlementReceipt CampaignProgression::settleMission(
    const CampaignMissionSettlement& outcome) {
    validateRealmIndex(outcome.realmIndex);
    if (outcome.difficulty > 3u)
        throw std::invalid_argument("settlement difficulty out of bounds");
    const auto* node = topology_[outcome.realmIndex].findRegion(outcome.localRegionId);
    if (!node || !node->globalId.has_value())
        throw std::invalid_argument("settlement targets non-playable region");
    if (!canEnterRegion(outcome.realmIndex, outcome.localRegionId))
        throw std::invalid_argument("settlement targets unavailable region");

    CampaignSettlementReceipt receipt;
    if (outcome.attemptToken != 0 &&
        settledAttempts_.find(outcome.attemptToken) != settledAttempts_.end()) {
        return receipt; // Already settled; do not duplicate rewards.
    }

    auto& rec = progress_[outcome.realmIndex].at(outcome.localRegionId);
    ++rec.attempts;
    ++transition_;
    const std::uint64_t recordedAttempt =
        outcome.attemptToken != 0 ? outcome.attemptToken : transition_;
    if (outcome.attemptToken != 0)
        settledAttempts_.insert(outcome.attemptToken);
    if (recordedAttempt > transition_)
        transition_ = recordedAttempt;

    lastResult_ = CampaignResult{
        recordedAttempt,
        topology_[outcome.realmIndex].name,
        formatId("region-", outcome.localRegionId, 2),
        outcome.victory ? CampaignOutcome::victory : CampaignOutcome::defeat,
    };

    receipt.applied = true;

    if (!outcome.victory) {
        syncSpellbookRealmMeta();
        return receipt;
    }

    receipt.firstClear = !rec.completed;
    receipt.previousBestExperience = rec.bestExperience;
    const std::uint64_t deltaXp =
        rec.completed
            ? (outcome.experienceEarned > rec.bestExperience
                   ? outcome.experienceEarned - rec.bestExperience
                   : 0ull)
            : outcome.experienceEarned;

    const std::uint64_t rawMax =
        outcome.maxRegionExperience > 0 ? outcome.maxRegionExperience : outcome.experienceEarned;
    const std::uint32_t prevHighestDifficulty = rec.highestDifficulty;

    rec.completed = true;
    rec.ownerWizard = topology_[outcome.realmIndex].playerWizard;
    ++rec.victories;
    rec.highestDifficulty = std::max(rec.highestDifficulty, outcome.difficulty);
    rec.bestExperience = std::max(rec.bestExperience, outcome.experienceEarned);
    rec.bestMaxExperience = std::max(rec.bestMaxExperience, rawMax);

    auto satAddU64 = [](std::uint64_t a, std::uint64_t b) noexcept -> std::uint64_t {
        return (b > std::numeric_limits<std::uint64_t>::max() - a)
                   ? std::numeric_limits<std::uint64_t>::max()
                   : (a + b);
    };
    experience_ = satAddU64(experience_, deltaXp);
    totalExperienceEarned_ = satAddU64(totalExperienceEarned_, deltaXp);
    receipt.experienceAdded = deltaXp;
    if (receipt.firstClear) {
        alignmentBalance_ = static_cast<std::int32_t>(std::clamp<std::int64_t>(
            static_cast<std::int64_t>(alignmentBalance_) +
                static_cast<std::int64_t>(outcome.alignmentDelta),
            std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    }
    {
        const std::int32_t clampedMax = static_cast<std::int32_t>(
            std::min<std::uint64_t>(rawMax, static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())));
        const std::int32_t clampedEarned = static_cast<std::int32_t>(
            std::min<std::uint64_t>(outcome.experienceEarned,
                                    static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())));
        const std::uint32_t clampedDiff = outcome.difficulty >= 3u ? 3u : outcome.difficulty;
        const std::int32_t candRatingMax = static_cast<std::int32_t>(std::clamp<std::int64_t>(
            4ll * static_cast<std::int64_t>(std::max<std::int32_t>(0, clampedMax)),
            0, std::numeric_limits<std::int32_t>::max()));
        const std::int32_t candRatingEarned = static_cast<std::int32_t>(std::clamp<std::int64_t>(
            (static_cast<std::int64_t>(clampedDiff) + 1ll) *
                static_cast<std::int64_t>(std::max<std::int32_t>(0, clampedEarned)),
            0, std::numeric_limits<std::int32_t>::max()));

        if (receipt.firstClear) {
            campaignRating_.recordVictory(clampedMax, clampedEarned, clampedDiff);
            rec.bestRatingMax = candRatingMax;
            rec.bestRatingEarned = candRatingEarned;
        } else {
            // Replay: update this region's rating contribution monotonically without double-counting.
            std::int32_t prevRMax = rec.bestRatingMax;
            std::int32_t prevREarned = rec.bestRatingEarned;
            if (prevRMax == 0 && prevREarned == 0 && campaignRating_.ratingMax > 0) {
                prevRMax = std::min(candRatingMax, campaignRating_.ratingMax);
                const std::int64_t estEarned =
                    (static_cast<std::int64_t>(std::min<std::uint32_t>(prevHighestDifficulty, 3u)) + 1ll) *
                    static_cast<std::int64_t>(std::min<std::uint64_t>(
                        receipt.previousBestExperience,
                        static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())));
                prevREarned = static_cast<std::int32_t>(std::clamp<std::int64_t>(
                    estEarned, 0, static_cast<std::int64_t>(campaignRating_.ratingEarned)));
            }
            const std::int32_t nextRMax = std::max(prevRMax, candRatingMax);
            const std::int32_t nextREarned = std::max(prevREarned, candRatingEarned);
            campaignRating_.ratingMax = static_cast<std::int32_t>(std::clamp<std::int64_t>(
                static_cast<std::int64_t>(campaignRating_.ratingMax) +
                    static_cast<std::int64_t>(nextRMax - prevRMax),
                0, std::numeric_limits<std::int32_t>::max()));
            campaignRating_.ratingEarned = static_cast<std::int32_t>(std::clamp<std::int64_t>(
                static_cast<std::int64_t>(campaignRating_.ratingEarned) +
                    static_cast<std::int64_t>(nextREarned - prevREarned),
                0, std::numeric_limits<std::int32_t>::max()));
            rec.bestRatingMax = nextRMax;
            rec.bestRatingEarned = nextREarned;
        }
    }

    for (std::int32_t item : outcome.gainedItems) {
        if ((item >= 0 && item < 21) || (item >= 97 && item <= 117)) {
            const auto uid =
                static_cast<std::uint32_t>(item >= 97 ? (item - 97) : item);
            if (std::find(spellbook_.ownedIngredients.begin(), spellbook_.ownedIngredients.end(),
                          uid) == spellbook_.ownedIngredients.end()) {
                addOwnedIngredient(uid);
                receipt.newIngredients.push_back(uid);
            }
        } else if (item >= 21 && isPersistentCampaignArtifactId(static_cast<std::uint32_t>(item))) {
            const auto uid = static_cast<std::uint32_t>(item);
            const bool alreadyOwned =
                std::find(spellbook_.otherInventory.begin(), spellbook_.otherInventory.end(),
                          uid) != spellbook_.otherInventory.end();
            if (!alreadyOwned && spellbook_.otherInventory.size() < 25u) {
                spellbook_.otherInventory.push_back(uid);
                receipt.newArtifacts.push_back(uid);
            }
            if (uid <= 122u)
                (void)unlockGrimoireFlat(static_cast<std::uint16_t>(7u * 124u + uid), 1u);
        }
    }

    for (std::uint32_t sp : outcome.unlockedSpells) {
        if (sp <= 103u &&
            std::find(spellbook_.unlockedSpells.begin(), spellbook_.unlockedSpells.end(), sp) ==
                spellbook_.unlockedSpells.end()) {
            spellbook_.unlockedSpells.push_back(sp);
            receipt.newSpells.push_back(sp);
        }
    }
    ensureUniqueSorted(spellbook_.unlockedSpells);
    (void)recordBattleObservations({}, receipt.newSpells, {});

    // Mark conquered region and adjacent playable regions in the realm's Grimoire chapter
    // (mirrors 0x00550e10 adjacency-knowledge progression in persistence-progression.md).
    const std::uint32_t realmChapter = outcome.realmIndex + 1u;
    (void)unlockGrimoireFlat(static_cast<std::uint16_t>(realmChapter * 124u + outcome.localRegionId), 1u);
    for (std::uint32_t nb : node->adjacentLocalIds) {
        if (const auto* nbNode = topology_[outcome.realmIndex].findRegion(nb);
            nbNode && nbNode->globalId.has_value()) {
            (void)unlockGrimoireFlat(static_cast<std::uint16_t>(realmChapter * 124u + nb), 1u);
        }
    }

    if (outcome.realmIndex == activeRealm_) {
        playerLocation_ = outcome.localRegionId;
        selectedLocalRegion_ = outcome.localRegionId;
    }

    if (outcome.localRegionId == topology_[outcome.realmIndex].finalBattleRegion) {
        receipt.realmConquered = true;
        if (outcome.realmIndex < 2u) {
            unlockedRealmMax_ = std::max(unlockedRealmMax_, outcome.realmIndex + 1u);
        } else {
            campaignCompleted_ = true;
            receipt.campaignCompleted = true;
        }
    }

    syncSpellbookRealmMeta();
    return receipt;
}

std::set<std::int32_t> CampaignProgression::completedGlobalRegions() const {
    std::set<std::int32_t> out;
    for (std::uint32_t rIdx = 0; rIdx < 3; ++rIdx) {
        for (const auto& [localId, rec] : progress_[rIdx]) {
            if (!rec.completed)
                continue;
            if (const auto gid = globalCampaignRegionId(rIdx, localId))
                out.insert(static_cast<std::int32_t>(*gid));
        }
    }
    return out;
}

std::size_t CampaignProgression::completedRegionCount() const {
    return completedGlobalRegions().size();
}

std::string CampaignProgression::playerAlignmentLabel() const {
    if (alignmentBalance_ > 0)
        return "LAW";
    if (alignmentBalance_ < 0)
        return "CHAOS";
    // When explicit battle alignmentDelta is neutral (including after cold MNMCAMP v6 reload),
    // derive Law/Chaos alignment from persisted Law vs Chaos talisman balance.
    if (spellbook_.talismanCounts[0] > spellbook_.talismanCounts[2])
        return "LAW";
    if (spellbook_.talismanCounts[2] > spellbook_.talismanCounts[0])
        return "CHAOS";
    return "NEUTRAL";
}

const RegionProgressRecord& CampaignProgression::regionRecord(std::uint32_t realmIndex,
                                                              std::uint32_t localRegionId) const {
    validateRealmIndex(realmIndex);
    return progress_[realmIndex].at(localRegionId);
}

void CampaignProgression::restoreRegionHistory(std::uint32_t realmIndex,
                                               std::uint32_t localRegionId,
                                               std::uint32_t victories,
                                               std::uint32_t attempts,
                                               std::uint32_t highestDifficulty,
                                               std::uint64_t bestExperience,
                                               std::uint64_t bestMaxExperience,
                                               std::int32_t bestRatingMax,
                                               std::int32_t bestRatingEarned) {
    validateRealmIndex(realmIndex);
    const auto it = progress_[realmIndex].find(localRegionId);
    if (it == progress_[realmIndex].end())
        return;
    auto& rec = it->second;
    rec.victories = std::max(rec.victories, victories);
    rec.attempts = std::max(rec.attempts, std::max(attempts, rec.victories));
    rec.highestDifficulty = std::max(rec.highestDifficulty, std::min<std::uint32_t>(highestDifficulty, 3u));
    rec.bestExperience = std::max(rec.bestExperience, bestExperience);
    rec.bestMaxExperience = std::max(rec.bestMaxExperience, bestMaxExperience);
    rec.bestRatingMax = std::max(rec.bestRatingMax, std::max<std::int32_t>(0, bestRatingMax));
    rec.bestRatingEarned = std::max(rec.bestRatingEarned, std::max<std::int32_t>(0, bestRatingEarned));
    if (rec.victories > 0u) {
        rec.completed = true;
        rec.ownerWizard = topology_[realmIndex].playerWizard;
        if (localRegionId == topology_[realmIndex].finalBattleRegion && realmIndex < 2u)
            unlockedRealmMax_ = std::max(unlockedRealmMax_, realmIndex + 1u);
    }
    syncSpellbookRealmMeta();
}

std::uint32_t CampaignProgression::wizardLevel() const {
    return pe32WizardLevelForRegions(completedRegionCount());
}

std::optional<std::uint64_t> CampaignProgression::attributeUpgradeCost(WizardAttribute attr) const {
    auto currentVal = [&]() -> std::int32_t {
        switch (attr) {
        case WizardAttribute::maxMana:         return maxMana_;
        case WizardAttribute::maxHealth:       return maxHealth_;
        case WizardAttribute::controlLimit:    return controlLimit_;
        case WizardAttribute::magicResistance: return magicResistance_;
        case WizardAttribute::intelligence:    return intelligence_;
        case WizardAttribute::talismanLaw:     return static_cast<std::int32_t>(spellbook_.talismanCounts[0]);
        case WizardAttribute::talismanNeutral: return static_cast<std::int32_t>(spellbook_.talismanCounts[1]);
        case WizardAttribute::talismanChaos:   return static_cast<std::int32_t>(spellbook_.talismanCounts[2]);
        }
        return 0;
    };
    const std::int32_t cur = currentVal();
    if (upgradePricingMode_ == UpgradePricingMode::pe32CharacterScreen) {
        const auto pe32Stat = toPe32CharacterStat(attr);
        if (!pe32Stat)
            return std::nullopt;
        const auto spec = canonicalPe32CharacterUpgradeSpec(*pe32Stat);
        if (cur >= spec.maximum)
            return std::nullopt;
        const std::int32_t price = pe32CharacterUpgradePrice(cur, spec, /*isIncrease=*/true);
        return static_cast<std::uint64_t>(std::max<std::int32_t>(0, price));
    }
    const auto rule = attributeUpgradeRule(attr);
    if (cur >= rule.maximum)
        return std::nullopt;
    return rule.xpCost;
}

std::optional<std::uint64_t> CampaignProgression::attributeDowngradeRefund(WizardAttribute attr) const {
    auto currentVal = [&]() -> std::int32_t {
        switch (attr) {
        case WizardAttribute::maxMana:         return maxMana_;
        case WizardAttribute::maxHealth:       return maxHealth_;
        case WizardAttribute::controlLimit:    return controlLimit_;
        case WizardAttribute::magicResistance: return magicResistance_;
        case WizardAttribute::intelligence:    return intelligence_;
        case WizardAttribute::talismanLaw:     return static_cast<std::int32_t>(spellbook_.talismanCounts[0]);
        case WizardAttribute::talismanNeutral: return static_cast<std::int32_t>(spellbook_.talismanCounts[1]);
        case WizardAttribute::talismanChaos:   return static_cast<std::int32_t>(spellbook_.talismanCounts[2]);
        }
        return 0;
    };
    const std::int32_t cur = currentVal();
    if (upgradePricingMode_ == UpgradePricingMode::pe32CharacterScreen) {
        const auto pe32Stat = toPe32CharacterStat(attr);
        if (!pe32Stat)
            return std::nullopt;
        const auto spec = canonicalPe32CharacterUpgradeSpec(*pe32Stat);
        if (cur - spec.increment < spec.minimum)
            return std::nullopt;
        const std::int32_t refund = pe32CharacterUpgradePrice(cur, spec, /*isIncrease=*/false);
        return static_cast<std::uint64_t>(std::max<std::int32_t>(0, refund));
    }
    const auto rule = attributeUpgradeRule(attr);
    if (cur - rule.increment < 0)
        return std::nullopt;
    return rule.xpCost;
}

bool CampaignProgression::canUpgradeAttribute(WizardAttribute attr) const {
    const auto cost = attributeUpgradeCost(attr);
    return cost.has_value() && experience_ >= *cost;
}

bool CampaignProgression::upgradeAttribute(WizardAttribute attr) {
    const auto cost = attributeUpgradeCost(attr);
    if (!cost.has_value() || experience_ < *cost)
        return false;
    const auto rule = attributeUpgradeRule(attr);
    experience_ -= *cost;
    switch (attr) {
    case WizardAttribute::maxMana:
        maxMana_ = std::min(rule.maximum, maxMana_ + rule.increment);
        break;
    case WizardAttribute::maxHealth:
        maxHealth_ = std::min(rule.maximum, maxHealth_ + rule.increment);
        break;
    case WizardAttribute::controlLimit:
        controlLimit_ = std::min(rule.maximum, controlLimit_ + rule.increment);
        break;
    case WizardAttribute::magicResistance:
        magicResistance_ = std::min(rule.maximum, magicResistance_ + rule.increment);
        break;
    case WizardAttribute::intelligence:
        intelligence_ = std::min(rule.maximum, intelligence_ + rule.increment);
        break;
    case WizardAttribute::talismanLaw:
        spellbook_.talismanCounts[0] =
            static_cast<std::uint32_t>(std::min(rule.maximum, static_cast<std::int32_t>(spellbook_.talismanCounts[0]) + rule.increment));
        break;
    case WizardAttribute::talismanNeutral:
        spellbook_.talismanCounts[1] =
            static_cast<std::uint32_t>(std::min(rule.maximum, static_cast<std::int32_t>(spellbook_.talismanCounts[1]) + rule.increment));
        break;
    case WizardAttribute::talismanChaos:
        spellbook_.talismanCounts[2] =
            static_cast<std::uint32_t>(std::min(rule.maximum, static_cast<std::int32_t>(spellbook_.talismanCounts[2]) + rule.increment));
        break;
    }
    syncSpellbookRealmMeta();
    return true;
}

bool CampaignProgression::canDowngradeAttribute(WizardAttribute attr) const {
    if (!attributeDowngradeRefund(attr).has_value())
        return false;
    // Do not shrink a talisman count below an actively equipped slot index.
    auto checkTalisman = [&](std::uint32_t align) {
        const std::uint32_t count = spellbook_.talismanCounts[align];
        if (count == 0u)
            return false;
        const std::uint32_t removedSlot = count - 1u;
        return std::none_of(
            spellbook_.equippedTalismans.begin(), spellbook_.equippedTalismans.end(),
            [&](const CampaignTalismanSlot& s) {
                return s.alignment == align && s.slot == removedSlot;
            });
    };
    if (attr == WizardAttribute::talismanLaw)
        return checkTalisman(0u);
    if (attr == WizardAttribute::talismanNeutral)
        return checkTalisman(1u);
    if (attr == WizardAttribute::talismanChaos)
        return checkTalisman(2u);
    return true;
}

bool CampaignProgression::downgradeAttribute(WizardAttribute attr) {
    if (!canDowngradeAttribute(attr))
        return false;
    const auto refund = attributeDowngradeRefund(attr);
    if (!refund.has_value())
        return false;
    const auto rule = attributeUpgradeRule(attr);
    experience_ += *refund;
    switch (attr) {
    case WizardAttribute::maxMana:
        maxMana_ = std::max(0, maxMana_ - rule.increment);
        break;
    case WizardAttribute::maxHealth:
        maxHealth_ = std::max(0, maxHealth_ - rule.increment);
        break;
    case WizardAttribute::controlLimit:
        controlLimit_ = std::max(0, controlLimit_ - rule.increment);
        break;
    case WizardAttribute::magicResistance:
        magicResistance_ = std::max(0, magicResistance_ - rule.increment);
        break;
    case WizardAttribute::intelligence:
        intelligence_ = std::max(0, intelligence_ - rule.increment);
        break;
    case WizardAttribute::talismanLaw:
        if (spellbook_.talismanCounts[0] > 0u)
            --spellbook_.talismanCounts[0];
        break;
    case WizardAttribute::talismanNeutral:
        if (spellbook_.talismanCounts[1] > 0u)
            --spellbook_.talismanCounts[1];
        break;
    case WizardAttribute::talismanChaos:
        if (spellbook_.talismanCounts[2] > 0u)
            --spellbook_.talismanCounts[2];
        break;
    }
    syncSpellbookRealmMeta();
    return true;
}

bool CampaignProgression::equipIngredient(std::uint32_t alignment,
                                          std::uint32_t slot,
                                          std::uint32_t ingredientId) {
    if (alignment >= 3u || slot >= spellbook_.talismanCounts[alignment] || ingredientId >= 21u)
        return false;
    if (std::find(spellbook_.ownedIngredients.begin(), spellbook_.ownedIngredients.end(),
                  ingredientId) == spellbook_.ownedIngredients.end()) {
        return false;
    }
    // Remove ingredient from any prior equipped slot or shelf.
    for (auto it = spellbook_.equippedTalismans.begin(); it != spellbook_.equippedTalismans.end();) {
        if (it->ingredient == ingredientId) {
            it = spellbook_.equippedTalismans.erase(it);
        } else {
            ++it;
        }
    }
    spellbook_.shelfIngredients.erase(
        std::remove(spellbook_.shelfIngredients.begin(), spellbook_.shelfIngredients.end(),
                    ingredientId),
        spellbook_.shelfIngredients.end());

    // If another ingredient occupied (alignment, slot), return it to the shelf.
    for (auto it = spellbook_.equippedTalismans.begin(); it != spellbook_.equippedTalismans.end(); ++it) {
        if (it->alignment == alignment && it->slot == slot) {
            spellbook_.shelfIngredients.push_back(it->ingredient);
            ensureUniqueSorted(spellbook_.shelfIngredients);
            it->ingredient = ingredientId;
            return true;
        }
    }
    spellbook_.equippedTalismans.push_back(CampaignTalismanSlot{alignment, slot, ingredientId});
    return true;
}

bool CampaignProgression::unequipIngredient(std::uint32_t alignment, std::uint32_t slot) {
    for (auto it = spellbook_.equippedTalismans.begin(); it != spellbook_.equippedTalismans.end(); ++it) {
        if (it->alignment == alignment && it->slot == slot) {
            spellbook_.shelfIngredients.push_back(it->ingredient);
            ensureUniqueSorted(spellbook_.shelfIngredients);
            spellbook_.equippedTalismans.erase(it);
            return true;
        }
    }
    return false;
}

CampaignState CampaignProgression::toCampaignState() const {
    CampaignState state;
    state.identity = identity_;
    state.difficulty = difficulty_;
    state.transition = transition_;
    state.player = playerName_;
    state.realm = topology_[activeRealm_].name;
    state.region = formatId("region-", selectedLocalRegion_, 2);
    state.completed = campaignCompleted_;
    state.lastResult = lastResult_;

    // Player wizard + enemy wizard roster across all 3 realms (1..maxWizardCount-1).
    std::uint32_t maxWizards = 1;
    for (const auto& t : topology_)
        maxWizards = std::max(maxWizards, t.wizardCount);

    state.wizards.reserve(maxWizards);
    {
        CampaignWizard player;
        player.id = playerName_;
        player.experience = experience_;
        player.attributes = {
            maxMana_,
            maxHealth_,
            controlLimit_,
            static_cast<std::int32_t>(spellbook_.talismanCounts[0]),
            static_cast<std::int32_t>(spellbook_.talismanCounts[1]),
            static_cast<std::int32_t>(spellbook_.talismanCounts[2]),
        };
        for (auto sp : spellbook_.unlockedSpells)
            player.spells.push_back(formatId("spell-", sp, 3));
        for (auto ing : spellbook_.ownedIngredients)
            player.inventory.push_back(formatId("ingredient-", ing, 2));
        for (auto item : spellbook_.otherInventory)
            player.inventory.push_back(formatId("item-", item, 1));
        state.wizards.push_back(std::move(player));
    }
    for (std::uint32_t w = 1; w < maxWizards; ++w) {
        CampaignWizard rival;
        rival.id = formatId("wizard-", w, 2);
        state.wizards.push_back(std::move(rival));
    }

    state.realms.reserve(3);
    for (std::uint32_t rIdx = 0; rIdx < 3; ++rIdx) {
        CampaignRealm cr;
        cr.id = topology_[rIdx].name;
        cr.regions.reserve(topology_[rIdx].regions.size());
        for (const auto& r : topology_[rIdx].regions) {
            const auto& rec = progress_[rIdx].at(r.localId);
            CampaignRegion reg;
            reg.id = formatId("region-", r.localId, 2);
            reg.completed = rec.completed;
            if (rec.ownerWizard == topology_[rIdx].playerWizard)
                reg.owner = playerName_;
            else if (rec.ownerWizard > 0 && static_cast<std::uint32_t>(rec.ownerWizard) < maxWizards)
                reg.owner = formatId("wizard-", static_cast<std::uint32_t>(rec.ownerWizard), 2);
            cr.regions.push_back(std::move(reg));
        }
        state.realms.push_back(std::move(cr));
    }

    state.spellbook = spellbook_;
    if (campaignRating_.ratingMax > 0 || campaignRating_.ratingEarned > 0) {
        state.pe32Rating = CampaignPe32Rating{campaignRating_.ratingMax, campaignRating_.ratingEarned};
    }
    return state;
}

CampaignProgression CampaignProgression::fromCampaignState(
    const CampaignState& state,
    std::array<RealmTopology, 3> topology) {
    // Validate input through canonical MNMCAMP encoder/decoder roundtrip rules.
    const auto activeRealmOpt = realmIndexFromName(state.realm);
    if (!activeRealmOpt)
        throw std::invalid_argument("unknown campaign realm in CampaignState");

    const auto playerIt = std::find_if(state.wizards.begin(), state.wizards.end(),
                                       [&](const CampaignWizard& w) { return w.id == state.player; });
    if (playerIt == state.wizards.end())
        throw std::invalid_argument("missing player wizard in CampaignState");

    CampaignWizardProfile starter = defaultStartingCorneliusProfile();
    starter.name = playerIt->id;
    starter.maxMana = playerIt->attributes[0];
    starter.maxHealth = playerIt->attributes[1];
    starter.controlLimit = playerIt->attributes[2];
    starter.ownedIngredients.clear();
    starter.unlockedSpells.clear();
    if (state.spellbook) {
        starter.magicResistance = state.spellbook->magicResistance;
        starter.intelligence = state.spellbook->intelligence;
        starter.talismanCounts = state.spellbook->talismanCounts;
        starter.ownedIngredients = state.spellbook->ownedIngredients;
        starter.unlockedSpells = state.spellbook->unlockedSpells;
    } else {
        for (std::size_t a = 0; a < 3; ++a)
            starter.talismanCounts[a] =
                static_cast<std::uint32_t>(std::clamp(playerIt->attributes[3 + a], 0, 7));
    }

    auto prog = startNew(std::move(topology), starter, state.difficulty, state.identity);
    prog.activeRealm_ = *activeRealmOpt;
    prog.unlockedRealmMax_ = *activeRealmOpt;
    prog.transition_ = state.transition;
    prog.campaignCompleted_ = state.completed;
    prog.experience_ = playerIt->experience;
    prog.totalExperienceEarned_ = playerIt->experience;
    prog.lastResult_ = state.lastResult;
    if (state.lastResult && state.lastResult->attempt != 0)
        prog.settledAttempts_.insert(state.lastResult->attempt);

    if (state.spellbook) {
        prog.spellbook_ = *state.spellbook;
        // Reconcile shelfIngredients so every owned ingredient not currently equipped
        // (e.g. from an imported retail .sav created before opening the Spellbox)
        // remains available on the Spellbox shelf instead of vanishing into limbo.
        std::set<std::uint32_t> equippedSet;
        for (const auto& eq : prog.spellbook_.equippedTalismans)
            equippedSet.insert(eq.ingredient);
        for (std::uint32_t ing : prog.spellbook_.ownedIngredients) {
            if (ing < 21u && equippedSet.count(ing) == 0u)
                prog.spellbook_.shelfIngredients.push_back(ing);
        }
        ensureUniqueSorted(prog.spellbook_.shelfIngredients);
        prog.playerLocation_ =
            state.spellbook->playerLocation > 0 ? state.spellbook->playerLocation
                                                : prog.topology_[prog.activeRealm_].startLocation;
    }
    if (state.pe32Rating) {
        prog.campaignRating_ = Pe32CampaignRating{
            std::max<std::int32_t>(0, state.pe32Rating->ratingMax),
            std::max<std::int32_t>(0, state.pe32Rating->ratingEarned)};
    }

    if (const auto sel = parseTrailingRegionOrdinal(state.region);
        sel && prog.topology_[prog.activeRealm_].findRegion(*sel) != nullptr) {
        prog.selectedLocalRegion_ = *sel;
    }

    // Apply saved realm/region ownership & completion. When restoring a single-realm imported
    // .sav (e.g. Greek navigation.sav), earlier realms are implicitly conquered so unlockedRealmMax
    // matches activeRealm_.
    for (const auto& cr : state.realms) {
        const auto rIdxOpt = realmIndexFromName(cr.id);
        if (!rIdxOpt)
            continue;
        const std::uint32_t rIdx = *rIdxOpt;
        for (std::size_t i = 0; i < cr.regions.size(); ++i) {
            const auto& reg = cr.regions[i];
            const std::uint32_t localId =
                parseTrailingRegionOrdinal(reg.id).value_or(static_cast<std::uint32_t>(i + 1));
            auto it = prog.progress_[rIdx].find(localId);
            if (it == prog.progress_[rIdx].end())
                continue;
            it->second.completed = reg.completed;
            if (reg.owner) {
                if (*reg.owner == state.player) {
                    it->second.ownerWizard = prog.topology_[rIdx].playerWizard;
                } else if (const auto wOrd = parseTrailingRegionOrdinal(*reg.owner)) {
                    it->second.ownerWizard = static_cast<std::int32_t>(*wOrd);
                }
            }
            if (reg.completed && localId == prog.topology_[rIdx].finalBattleRegion && rIdx < 2u)
                prog.unlockedRealmMax_ = std::max(prog.unlockedRealmMax_, rIdx + 1u);
        }
    }

    prog.syncSpellbookRealmMeta();
    return prog;
}

Bytes CampaignProgression::exportBytes(const CampaignLimits& limits) const {
    return encodeCampaign(toCampaignState(), limits);
}

CampaignProgression CampaignProgression::importBytes(const Bytes& bytes,
                                                     std::array<RealmTopology, 3> topology,
                                                     const CampaignLimits& limits) {
    return fromCampaignState(decodeCampaign(bytes, limits), std::move(topology));
}

} // namespace mnm::game
