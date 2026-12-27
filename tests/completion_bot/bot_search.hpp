#pragma once

#include "bot_driver.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace mnm::completion_bot {

struct TapeReplayVerification {
  bool ok = false;
  bool victory = false;
  std::uint32_t ticks = 0u;
  std::size_t commandsApplied = 0u;
  std::string detail;
};

// Replays a rendered OracleTapeRecorder script from t=0 on a clean fresh session
// (zero checkpoints, zero bot logic — pure linear NetClient commands) and verifies
// deterministic replay to VICTORY.
TapeReplayVerification verifyOracleTapeReplay(const BotMissionContext &ctx,
                                              const std::string &tapeScript,
                                              std::uint32_t maxTicks);

// Runs the completion bot with optional deterministic Checkpoint-and-Branch Search.
// Always tries Arm 0 (proven baseline) first so passing maps incur zero overhead;
// on defeat or timeout, backtracks to saved checkpoints and explores orthogonal
// era-tuned tactical arms, outputting a single authentic linear OracleTapeRecorder tape.
RegionRunResult runCompletionBotWithSearch(const fs::path &installRoot,
                                           const RegionSpec &spec,
                                           std::uint32_t maxTicks,
                                           bool verbose,
                                           std::optional<std::int32_t> difficultyOverride = std::nullopt,
                                           const BotOracleOptions &oracleOpts = {});

} // namespace mnm::completion_bot
