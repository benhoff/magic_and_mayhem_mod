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
    reconstruction::combat::RegionalQuery query;
    reconstruction::combat::RegionalServices lookup;
    std::vector<reconstruction::combat::NavigationRegion> regions;
};

struct GreenhengeRegionalPlan {
    int cost = -1;
    std::vector<int> path;
};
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
