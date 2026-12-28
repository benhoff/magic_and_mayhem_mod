#pragma once

#include "bot_navigation.hpp"
#include "bot_policies.hpp"
#include "bot_types.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace mnm::completion_bot {

struct BotMissionContext {
  fs::path installRoot;
  RegionSpec spec;
  BotOracleOptions oracleOpts;
  bool fromSav = false;
  bool isTutorial = false;
  enc::InstalledMissionLoadOptions opts;
  enc::LoadedCampaignMission loaded;
  std::optional<assets::SavedCampaignProgress> loadedSavCampaign;
  std::optional<assets::SavedWorld> loadedSavWorld;
  unsigned baseTick = 0u;
  std::string playerLower;
  cs::model::Extent dims{};
  BotEra era = BotEra::Fresh;
  BotPolicy basePolicy;
  bool isOverlordArena = false;
  bool isDinasEmrys = false;
  bool hasFlat5PoPKnightEscort = false;
  bool hasPortalCollapseTrap = false;

  static BotMissionContext load(const fs::path &installRoot,
                                const RegionSpec &spec,
                                std::optional<std::int32_t> difficultyOverride,
                                const BotOracleOptions &oracleOpts);

  enc::CampaignMissionSession createInitialSession() const;
};

class BotRunner {
public:
  static BotRunner create(const BotMissionContext &ctx,
                          const BotPolicy &policy,
                          bool recordTape,
                          bool verbose);

  static BotRunner fromCheckpoint(const BotMissionContext &ctx,
                                  const BotCheckpoint &cp,
                                  const BotPolicy &policy,
                                  bool verbose);

  BotCheckpoint captureCheckpoint() const;

  void setPolicy(const BotPolicy &policy) { policy_ = policy; }
  const BotPolicy &policy() const { return policy_; }

  // Advances exactly 1 simulation tick and runs bot decisions.
  // Returns true if mission is still inProgress, false if victory/defeat/error.
  bool stepOneTick(std::uint32_t maxTicks);

  // Advances until state_.tick >= targetTick or mission terminates.
  bool stepUntil(std::uint32_t targetTick, std::uint32_t maxTicks);

  bool isVictory() const { return session_.outcome() == enc::MissionOutcome::victory; }
  bool isDefeat() const { return session_.outcome() == enc::MissionOutcome::defeat; }
  bool hasError() const { return !state_.failureReason.empty() && !isDefeat() && !isVictory(); }

  std::size_t completedCriticalCount() const;
  unsigned lowestBossHpPct() const;
  std::size_t uniqueVisitedCells() const { return state_.telemetry.visitedCellKeys.size(); }
  std::int64_t evaluateScore() const;

  RegionRunResult buildResult(std::uint32_t maxTicks,
                              double wallMs,
                              std::size_t branchesExplored) const;

  const enc::CampaignMissionSession &session() const { return session_; }
  const mnm::test_oracle::OracleTapeRecorder &tape() const { return tape_; }
  const BotRuntimeState &state() const { return state_; }

private:
  BotRunner(const BotMissionContext &ctx,
            enc::CampaignMissionSession session,
            mnm::test_oracle::OracleTapeRecorder tape,
            BotRuntimeState state,
            BotPolicy policy,
            bool verbose);

  const BotMissionContext &ctx_;
  enc::CampaignMissionSession session_;
  mnm::test_oracle::OracleTapeRecorder tape_;
  BotRuntimeState state_;
  BotPolicy policy_;
  bool verbose_ = false;
};

} // namespace mnm::completion_bot
