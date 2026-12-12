#pragma once
#include "campaign_location_save.hpp"
#include "greenhenge_planner.hpp"

namespace mnm::sandbox {

// The native Greenhenge slice opens on the triggering tick before selection.
class GreenhengeSession {
    CampaignLocationBinding binding_;
    std::shared_ptr<const GreenhengePlannerInput> planner_;
    std::shared_ptr<const game::Navigation> navigation_;
    game::MovementSession movement_;
    game::Handle actor_;
    reconstruction::combat::CampaignInteractionTask task_;
    reconstruction::combat::CampaignInteractionBook book_;

    unsigned movesIssued_ = 0;
    int plannerCost_ = -1;
    void install();
    void visit();
    reconstruction::combat::CampaignInteractionActor observe() const;
    reconstruction::combat::CampaignInteractionExecutionServices execution();

public:
    GreenhengeSession(const std::vector<std::byte>& frozen, GreenhengePlannerInput planner);
    void step();
    game::CommitResult save(const std::filesystem::path&, bool overwrite) const;
    void load(const std::filesystem::path&);

    const game::MovementSession& movement() const { return movement_; }
    game::Handle actor() const { return actor_; }
    game::Point origin() const { return binding_.cropOrigin; }
    unsigned tick() const { return unsigned(binding_.installedAt) + movement_.world().state().tick; }
    bool hasOrder() const { return task_.winner.has_value(); }
    unsigned movesIssued() const { return movesIssued_; }
    int plannerCost() const { return plannerCost_; }
    bool finished() const;
    bool canSave() const;
};

} // namespace mnm::sandbox
