#pragma once
#include "campaign_location_save.hpp"

namespace mnm::sandbox {

// The native Greenhenge slice starts at installation of the selected LOCATION order.
class GreenhengeSession {
    CampaignLocationBinding binding_;
    std::shared_ptr<const game::Navigation> navigation_;
    game::MovementSession movement_;
    game::Handle actor_;
    reconstruction::combat::CampaignInteractionTask task_;
    reconstruction::combat::CampaignInteractionBook book_;

    void visit(bool installing = false);

public:
    explicit GreenhengeSession(const std::vector<std::byte>& frozen);
    void step();
    game::CommitResult save(const std::filesystem::path&, bool overwrite) const;
    void load(const std::filesystem::path&);

    const game::MovementSession& movement() const { return movement_; }
    game::Handle actor() const { return actor_; }
    game::Point origin() const { return binding_.cropOrigin; }
    unsigned tick() const { return unsigned(binding_.installedAt) + movement_.world().state().tick; }
    bool finished() const;
    bool canSave() const;
};

} // namespace mnm::sandbox
