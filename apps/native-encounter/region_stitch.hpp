#pragma once

#include "../../assets/animation.hpp"
#include "../../assets/evt.hpp"
#include "../../assets/map.hpp"
#include "../../assets/mps.hpp"
#include "../../assets/nod.hpp"
#include "../../assets/region_recipe.hpp"
#include "../../assets/scenario_script.hpp"
#include "../../assets/terrain_catalog.hpp"
#include "../../game/simulation/scenario_world_types.hpp"
#include "../../reconstruction/rendering/terrain_generated.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mnm::encounter {

struct StitchedSectionAssets {
  unsigned sectionId = 0;
  assets::MapAsset map;
  std::optional<assets::MpsAsset> mps;
  std::optional<assets::EvtAsset> evt;
  std::optional<assets::NodAsset> nod;
};

struct StitchedRegionResult {
  assets::MapAsset map;
  assets::MpsAsset mps;
  reconstruction::FixedRegionPlan plan;
  std::uint32_t usedSeed = 0;
  unsigned waterLevel = 0;
  unsigned projectedObjects = 0;
  unsigned projectedReferences = 0;
  std::vector<std::pair<std::size_t, std::uint16_t>> linkedTerrainAnimations;
};

// Rotates a local coordinate inside a (width x height) section matching the
// recovered 004ef6b0 copyTerrainSection transform for rotations 0..3.
std::array<std::int32_t, 2> rotateSectionXY(std::int32_t x,
                                            std::int32_t y,
                                            unsigned width,
                                            unsigned height,
                                            unsigned rotation);

// Assembles a full multi-section campaign region from a decoded RegionRecipe
// using the recovered Specific + Random edge-matching constraint solver
// (reconstruction::generateTerrainRegion), stitching both the terrain MapAsset
// and all section MPS placements (wizards, creatures, artifacts, Places of Power)
// into unified 1:1 region coordinates.
StitchedRegionResult stitchCampaignRegion(
    const assets::RegionRecipe &recipe,
    const std::unordered_map<unsigned, StitchedSectionAssets> &sections,
    const assets::TerrainCatalog &catalog,
    std::uint32_t seed = 17,
    unsigned waterLevel = 0,
    unsigned maxSeedRetries = 16,
    const assets::Animation *terrainAni = nullptr);

// Builds a ScenarioAreaIndex from the solved FixedRegionPlan blocks and each
// section's EVT trigger boxes in exact 1:1 stitched region coordinates
// (including wildcard Specific placements and rotations 0..3).
game::ScenarioAreaIndex buildStitchedEvtAreas(
    const reconstruction::FixedRegionPlan &plan,
    const assets::RegionRecipe &recipe,
    const std::unordered_map<unsigned, StitchedSectionAssets> &sections);

// Raw on-disk bundle for a single campaign region, suitable for packing into
// MNMBAT01 or decoding directly.
struct LoadedRegionBundle {
  assets::RegionRecipe recipe;
  std::optional<assets::RealmScenarioRegion> scenarioRegion;
  unsigned waterLevel = 0;
  std::string sectionDirRel;
  std::string spriteDirRel;
  game::Bytes realmCfgBytes;
  game::Bytes ttdBytes;
  game::Bytes terrainAniBytes;
  // Ordered by sectionId for deterministic serialization.
  std::map<unsigned, game::Bytes> sectionMapBytes;
  std::map<unsigned, game::Bytes> sectionMpsBytes;
  std::map<unsigned, game::Bytes> sectionEvtBytes;
  std::map<unsigned, game::Bytes> sectionNodBytes;
};

LoadedRegionBundle loadInstalledRegionBundle(const std::filesystem::path &installRoot,
                                             const std::string &realm,
                                             unsigned regionId,
                                             bool loadEvt = true);

// Convenience helper decoding raw section bytes into StitchedSectionAssets.
std::unordered_map<unsigned, StitchedSectionAssets> decodeRegionSectionAssets(
    const std::map<unsigned, game::Bytes> &mapBlobs,
    const std::map<unsigned, game::Bytes> &mpsBlobs,
    const std::map<unsigned, game::Bytes> &evtBlobs = {},
    const std::map<unsigned, game::Bytes> &nodBlobs = {});

struct Profile;

// Imports authored section .nod regional navigation graphs in solved FixedRegionPlan
// order and finalizes them with exact Chaos.exe 0x0053f710 startup boundary reconnection
// and Place of Power binding. Returns false if any placed section lacks .nod data.
bool applyStitchedNodNavigationGraph(
    Profile &profile,
    const reconstruction::FixedRegionPlan &plan,
    const assets::RegionRecipe &recipe,
    const std::unordered_map<unsigned, StitchedSectionAssets> &sections);

} // namespace mnm::encounter
