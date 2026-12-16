#pragma once
#include "snapshot.hpp"
#include <array>

namespace mnm::game {
// Native campaign data, independent of original .sav layouts and reward rules.
// IDs are caller-owned content identifiers, never pointers or world handles.
struct CampaignIdentity { std::string id, contentRevision; };
struct CampaignWizard {
    std::string id;
    std::uint64_t experience=0;
    std::array<std::int32_t,6> attributes{};
    std::vector<std::string> spells, inventory;
};
struct CampaignRegion {
    std::string id;
    std::optional<std::string> owner;
    bool completed=false;
};
struct CampaignRealm { std::string id; std::vector<CampaignRegion> regions; };
struct MissionProgress {
    std::uint32_t stage=0;
    bool reinforcement=false;
    std::vector<Handle> initial, wave;
    std::uint32_t version=1;
    struct Objective { bool complete=false; std::uint32_t elapsed=0; };
    std::vector<std::vector<Handle>> groups;
    std::vector<Objective> objectives;
};
struct CampaignBattle {
    std::string realm, region, map;
    std::vector<std::string> participants;
    std::uint64_t attempt=0; // Zero denotes legacy version-1 data without a session token.
};
enum class CampaignOutcome : std::uint32_t { victory=1, defeat=2, draw=3 };
struct CampaignResult {
    std::uint64_t attempt=0;
    std::string realm, region;
    CampaignOutcome outcome=CampaignOutcome::victory;
};
struct CampaignGraphProgress {
    std::vector<std::uint32_t> completed, choices;
};
struct CampaignTalismanSlot {
    std::uint32_t alignment=0; // 0=Law, 1=Neutral, 2=Chaos.
    std::uint32_t slot=0; // 0..6, strictly < talismanCounts[alignment].
    std::uint32_t ingredient=0; // 0..20.
};
struct CampaignGrimoireEntry {
    std::uint16_t index=0; // 0..1239 (chapter * 124 + section).
    std::uint8_t level=0; // 1..4 (zero entries omitted).
};
// Native S7 spellbook, talisman, ingredient, and realm-navigation continuation
// state. Stored in MNMCAMP version 6; versions 1..5 remain unchanged when absent.
struct CampaignSpellbookState {
    std::array<std::uint32_t,3> talismanCounts{}; // Law, Neutral, Chaos (0..7).
    std::vector<CampaignTalismanSlot> equippedTalismans;
    std::vector<std::uint32_t> shelfIngredients; // 0..20, disjoint from equipped.
    std::vector<std::uint32_t> ownedIngredients; // 0..20, superset of equipped + shelf.
    std::vector<std::uint32_t> otherInventory; // >=21, up to 25 slots.
    std::vector<std::uint32_t> unlockedSpells; // 0..103, unique.
    std::int32_t magicResistance=0; // 0..1000.
    std::int32_t intelligence=0; // 0..1000.
    std::uint32_t realmRank=0;
    std::uint32_t realmStep=0;
    std::string nextRealm;
    std::int32_t lastRegion=-1; // -1 or 1..20.
    std::uint32_t playerLocation=0; // 0..20.
    std::uint32_t playerRequestedLocation=0; // 0..20.
    std::vector<CampaignGrimoireEntry> grimoire; // Strictly ascending index < 1240, level 1..4.
};
// Native persisted PE32 campaign rating accumulators (Chaos.exe globals
// 0x006e2034 ratingMax and 0x006e2038 ratingEarned). Stored in MNMCAMP version 7;
// versions 1..6 remain unchanged when absent.
struct CampaignPe32Rating {
    std::int32_t ratingMax = 0;    // Non-negative.
    std::int32_t ratingEarned = 0; // Non-negative.
};
struct CampaignState {
    CampaignIdentity identity;
    std::uint32_t difficulty=0; // Native persisted selection, range 0..3.
    std::uint64_t transition=0; // Caller-owned progression revision; no automatic rewards.
    std::string player, realm, region;
    bool completed=false;
    std::vector<CampaignWizard> wizards;
    std::vector<CampaignRealm> realms;
    std::optional<CampaignBattle> battle;
    std::optional<CampaignResult> lastResult;
    std::optional<MissionProgress> mission; // Active authored objective continuation only.
    std::optional<CampaignGraphProgress> graph = {};
    std::optional<CampaignSpellbookState> spellbook = {};
    std::optional<CampaignPe32Rating> pe32Rating = {};
};
struct CampaignLimits {
    std::uint32_t bytes=4*1024*1024, wizards=80, realms=32, regions=4096;
    std::uint32_t entries=256, stringBytes=255;
};
Bytes encodeCampaign(const CampaignState&,const CampaignLimits& = {});
CampaignState decodeCampaign(const Bytes&,const CampaignLimits& = {});
// The world retains its existing opaque campaign/profile and systems bytes.
struct CampaignCheckpoint { State world; CampaignState campaign; };
// Validates the complete staged world and campaign before replacing progress.
void setCampaign(CampaignCheckpoint&,const CampaignState&,const Limits& = {},const CampaignLimits& = {});
Bytes encodeCampaignSnapshot(const CampaignCheckpoint&,const CampaignIdentity&,const Limits& = {},const CampaignLimits& = {});
// These return staged data. Resource-owning sessions must still run their own
// restore/rebinding validation before publishing a movement/combat world.
CampaignCheckpoint decodeCampaignSnapshot(const Bytes&,const CampaignIdentity&,const Limits& = {},const CampaignLimits& = {});
CampaignCheckpoint readCampaignSnapshot(const std::filesystem::path&,const CampaignIdentity&,const Limits& = {},const CampaignLimits& = {});
CommitResult writeCampaignSnapshot(const std::filesystem::path&,const CampaignCheckpoint&,const CampaignIdentity&,
                                  bool overwrite=false,const Limits& = {},const CampaignLimits& = {});
}
