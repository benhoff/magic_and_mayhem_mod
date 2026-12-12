#pragma once

#include "../../game/persistence/campaign.hpp"
#include "../../game/simulation/movement.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_interaction.hpp"

namespace mnm::sandbox {

// Bound content for one installed, one-shot coordinate interaction.
struct CampaignLocationBinding {
    game::CampaignState campaign;
    reconstruction::combat::CampaignInteractionRecord script;
    reconstruction::combat::CampaignInteractionCandidate order;
    game::Point cropOrigin;
    std::uint32_t creatureType = 0;
    int installedAt = 0;
};

// Present in a location save made after a native dependent actor activated it.
struct CampaignLocationActivation {
    int tick = 0;
    game::Point dependentPosition;
};

struct RestoredCampaignLocation {
    game::MovementSession movement;
    game::Handle actor;
    reconstruction::combat::CampaignInteractionTask task;
    reconstruction::combat::CampaignInteractionRecord record;
    std::optional<CampaignLocationActivation> activation;
};

game::CommitResult saveCampaignLocation(
    const std::filesystem::path&, const CampaignLocationBinding&, const game::MovementSession&,
    game::Handle, const reconstruction::combat::CampaignInteractionTask&,
    const reconstruction::combat::CampaignInteractionRecord&, bool overwrite = false,
    const std::optional<CampaignLocationActivation>& activation = {});

RestoredCampaignLocation loadCampaignLocation(
    const std::filesystem::path&, const CampaignLocationBinding&,
    std::shared_ptr<const game::Navigation>);

} // namespace mnm::sandbox
