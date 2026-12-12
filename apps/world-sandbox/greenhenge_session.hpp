#pragma once
#include "campaign_location_save.hpp"
#include "greenhenge_planner.hpp"

namespace mnm::sandbox {

// Native Greenhenge preview of the Cornelius location trigger and Regus order.
class GreenhengeSession {
    CampaignLocationBinding binding_;
    std::shared_ptr<const GreenhengePlannerInput> planner_;
    std::shared_ptr<const game::Navigation> navigation_;
    game::MovementSession movement_;
    game::World corneliusWorld_;
    game::Handle actor_;
    reconstruction::combat::CampaignInteractionTask task_;
    reconstruction::combat::CampaignInteractionBook book_;

    unsigned movesIssued_ = 0;
    GreenhengeRegionalPlan regionalPlan_;
    int activationTick_ = -1;
    void stepCornelius(int direction);
    bool atTrigger() const;
    void install();
    void visit();
    reconstruction::combat::CampaignInteractionActor observe() const;
    reconstruction::combat::CampaignInteractionExecutionServices execution();

public:
    GreenhengeSession(const std::vector<std::byte>& frozen, GreenhengePlannerInput planner, bool installedCrop);
    void step(int corneliusDirection = 0);
    game::CommitResult save(const std::filesystem::path&, bool overwrite) const;
    void load(const std::filesystem::path&);

    const game::MovementSession& movement() const { return movement_; }
    game::Handle actor() const { return actor_; }
    game::Point origin() const { return binding_.cropOrigin; }
    unsigned tick() const { return corneliusWorld_.state().tick; }
    game::Point corneliusPosition() const;
    int activationTick() const { return activationTick_; }
    bool hasOrder() const { return task_.winner.has_value(); }
    const auto& regions() const { return planner_->regions; }
    bool assembledAtStartup() const { return planner_->assembledAtStartup; }
    bool installedStartupTerrain() const { return planner_->installedStartupTerrain; }
    bool installedEndpointLookup() const { return planner_->installedEndpointLookup; }
    const auto& regionalPlan() const { return regionalPlan_; }
    unsigned movesIssued() const { return movesIssued_; }
    int plannerCost() const { return regionalPlan_.cost; }
    const std::vector<int>& regionalPath() const { return regionalPlan_.path; }
    bool finished() const;
    bool canSave() const;
};

} // namespace mnm::sandbox
