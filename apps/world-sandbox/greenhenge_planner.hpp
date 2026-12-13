#pragma once

#include "../../reconstruction/creature-ai/owner_campaign_interaction.hpp"
#include "greenhenge_startup.hpp"

#include <filesystem>

namespace mnm::sandbox {

// Installed one-event fixture with the regional graph and endpoint lookup.
struct GreenhengePlannerInput {
    reconstruction::combat::Cell goal, triggerLow, triggerHigh;
    unsigned speed = 0;
    float score = 0;
    bool assembledAtStartup = false;
    bool installedStartupTerrain = false;
    bool installedEndpointLookup = false;
    reconstruction::combat::RegionalQuery query;
    reconstruction::combat::RegionalServices lookup;
    std::vector<reconstruction::combat::NavigationRegion> regions;
    std::vector<std::byte> movementCrop;
};

enum class GreenhengeLookupKind { legality, line, boundedRoute };
struct GreenhengeLookupProbe {
    GreenhengeLookupKind kind;
    reconstruction::combat::Cell from, to;
    bool accepted;
};
struct GreenhengeRegionEndpoint {
    reconstruction::combat::Cell point;
    int region;
};

struct GreenhengeRegionalPlan {
    int cost = -1;
    std::vector<int> path;
    std::vector<GreenhengeLookupProbe> probes;
    std::vector<GreenhengeRegionEndpoint> endpoints;
};
GreenhengePlannerInput readInstalledGreenhengePlanner(
    const std::filesystem::path& installation, const GreenhengeTerrainObserver& observeTerrain = {});
GreenhengePlannerInput readGreenhengePlanner(const std::filesystem::path& installation,
                                            const std::filesystem::path& terrain,
                                            const GreenhengeTerrainObserver& observeTerrain = {});

GreenhengeRegionalPlan installGreenhengeOrder(const GreenhengePlannerInput&,
                           reconstruction::combat::CampaignInteractionTask&,
                           reconstruction::combat::CampaignInteractionBook&,
                           const reconstruction::combat::CampaignTaskSource&,
                           const reconstruction::combat::CampaignInteractionActor&,
                           const reconstruction::combat::CampaignInteractionExecutionServices&,
                           int tick);

} // namespace mnm::sandbox
