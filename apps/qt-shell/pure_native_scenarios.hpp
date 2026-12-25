#pragma once

#include "../native-encounter/encounter_types.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::shell {

struct PureNativeScenario {
  std::string id;          // e.g. "Celtic/Forest/CFsec01", "multiplayer:REGION1", or "legacy:roster"
  std::string displayName; // Human-readable picker label
  bool isRealmBattle = true;
  bool isMultiplayerMap = false;
  std::optional<unsigned> multiplayerRegionId;
  std::string realm;       // e.g. "Celtic/Forest" or "Multiplayer"
  std::string section;     // e.g. "CFsec01" (empty for stitched Multiplayer regions)
  std::vector<unsigned> summonRoster;
  mnm::encounter::BattleMode legacyMode = mnm::encounter::BattleMode::roster;
  bool fullSpellbook = false;
  bool featured = false;
};

// Discover featured realm scenarios, additional valid installed realm sections
// (.map + .mps + Terrain.{spr,ttd} + terrain.ani), and legacy 32x32 modes.
std::vector<PureNativeScenario> discoverPureNativeScenarios(
    const std::filesystem::path &assetsRoot);

// Match by full "Realm/Theme/Section", section name ("CFsec01"), or legacy
// mode name ("roster", "power", "veterancy", "standard"), case-insensitively.
std::optional<PureNativeScenario> findPureNativeScenario(
    const std::vector<PureNativeScenario> &scenarios,
    std::string_view selector);

// Parse "all" (returns empty vector -> default roster), "all23" (all 23
// species), or a CSV of supported species IDs (1..23). Returns nullopt on invalid input.
std::optional<std::vector<unsigned>> parseBattleSpeciesCsv(std::string_view spec);

// Build a RealmBattleRequest from a realm scenario and optional species override.
mnm::encounter::RealmBattleRequest buildRealmBattleRequest(
    const PureNativeScenario &scenario,
    const std::vector<unsigned> &speciesOverride = {});

} // namespace mnm::shell
