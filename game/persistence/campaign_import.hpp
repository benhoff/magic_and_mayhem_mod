#pragma once
#include "campaign.hpp"
#include "../../assets/save_world.hpp"
#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mnm::game {

// Policy for original saves taken mid-battle (worldMarker == 0x17).
// Original PE32 world state is never restored into a live native simulation.
enum class ActiveBattleImportPolicy {
    refuse,            // Default fail-closed: reject active-battle saves.
    stripActiveBattle, // Import campaign progress only; report active battle metadata separately.
    recordMetadata,    // Record CampaignBattle metadata (map + participants) without restoring PE32 entities.
};

struct CampaignImportOptions {
    CampaignIdentity identity{"original-campaign-import", "nocd-v20"};
    ActiveBattleImportPolicy activeBattlePolicy = ActiveBattleImportPolicy::refuse;
    // Optional canonical IDs for 1-based regions 1..regionCount. Defaults to "region-01"..
    std::optional<std::vector<std::string>> regionNames;
    // Optional canonical IDs for the 21 spell ingredients. Defaults to "ingredient-00"..
    std::optional<std::array<std::string, 21>> ingredientNames;
    // Optional canonical IDs for spell IDs 0..103. Defaults to "spell-000"..
    std::optional<std::map<std::uint32_t, std::string>> spellNames;
    // Optional mitems.cfg recipe table [ingredient 0..20][alignment 0..2] -> spell ID.
    // When provided and the save's spellbox is populated, every equipped talisman's
    // derived spell must be present in unlockedSpells.
    std::optional<std::array<std::array<std::uint32_t, 3>, 21>> ingredientRecipes;
    CampaignLimits limits{};
};

struct CampaignImportResult {
    CampaignState state;
    bool hadActiveBattle = false;
    std::optional<std::string> activeBattleMapPath;
    std::optional<std::uint32_t> activeBattleRegionId;
    std::optional<std::uint32_t> activeBattlePrngSeed;
    std::uint32_t controlledRegions = 0;
    std::uint32_t totalRegions = 0;
    std::uint32_t activeWizardRecords = 0;
    std::uint32_t grimoireEntries = 0;
    // Recovered PE32 campaign globals, rating accumulators, and ScriptState (0x006f37f8).
    std::uint32_t gameMode = 0;
    std::int32_t ratingMax = 0;
    std::int32_t ratingEarned = 0;
    std::vector<std::uint32_t> scriptFlags;
    std::vector<std::uint32_t> completedGlobalRegionFlags;
    std::vector<assets::SavedScriptCharacter> scriptCharacters;
};

// Maps a decoded original No-CD campaign save into a strictly validated native S7
// CampaignState (MNMCAMP version 6/7). Throws std::invalid_argument on any invalid,
// inconsistent, or refused input without returning partial state.
CampaignImportResult importOriginalCampaign(const assets::SavedCampaignProgress& saved,
                                            const CampaignImportOptions& options = {});

// Builds a persistable native CampaignCheckpoint (World + S7 CampaignState) from a
// decoded original campaign save, validated against both campaign and world limits.
CampaignCheckpoint importOriginalCampaignCheckpoint(const assets::SavedCampaignProgress& saved,
                                                    const CampaignImportOptions& options = {},
                                                    const Limits& worldLimits = {});

} // namespace mnm::game
