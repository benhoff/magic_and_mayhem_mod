#pragma once
#include "campaign_location_save.hpp"

namespace mnm::sandbox {

inline CampaignLocationBinding greenhengeRegusBinding(
    reconstruction::combat::CampaignInteractionRecord script,
    reconstruction::combat::CampaignInteractionCandidate order,
    game::Point crop, std::uint32_t type, int installedAt) {
    game::CampaignState campaign;
    campaign.identity = {"celtic-greenhenge", "regus-location8-crop-v1"};
    campaign.difficulty = 1;
    campaign.transition = 1;
    campaign.player = "cornelius";
    campaign.realm = "celtic";
    campaign.region = "greenhenge";
    campaign.wizards.push_back({"cornelius", 0, {}, {}, {}});
    campaign.realms.push_back({"celtic", {{"greenhenge", {}, false}}});
    campaign.battle = game::CampaignBattle{"celtic", "greenhenge", "greenhenge-regus-crop-v1",
                                           {"cornelius"}, 1};
    return {std::move(campaign), std::move(script), order, crop, type, installedAt};
}

} // namespace mnm::sandbox
