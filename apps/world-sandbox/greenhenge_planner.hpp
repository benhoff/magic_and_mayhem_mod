#pragma once

#include "../../reconstruction/creature-ai/owner_campaign_interaction.hpp"

#include <filesystem>

namespace mnm::sandbox {

// Installed one-event fixture with the retained graph and endpoint lookup.
struct GreenhengePlannerInput {
    reconstruction::combat::Cell goal, triggerLow, triggerHigh;
    unsigned speed = 0;
    float score = 0;
    int start = 0, target = 0;
    reconstruction::combat::RegionalQuery query;
    std::vector<reconstruction::combat::NavigationRegion> regions;
};

std::filesystem::path greenhengePlannerPath(const std::filesystem::path& terrain);
GreenhengePlannerInput readGreenhengePlanner(const std::filesystem::path&);

int installGreenhengeOrder(const GreenhengePlannerInput&,
                           reconstruction::combat::CampaignInteractionTask&,
                           reconstruction::combat::CampaignInteractionBook&,
                           const reconstruction::combat::CampaignTaskSource&,
                           const reconstruction::combat::CampaignInteractionActor&,
                           const reconstruction::combat::CampaignInteractionExecutionServices&,
                           int tick);

} // namespace mnm::sandbox
