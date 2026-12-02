#include "../protocols/include/mnm/summon_cast_v1.h"
#include "../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../reconstruction/creature-ai/owner_campaign_numeric.hpp"

#include "summon_worker_transport.hpp"

#include <array>
#include <cstring>

namespace {
using namespace mnm::reconstruction::combat;

struct InstalledWinner {
  MnmSummonCastWinnerV1 winner{};
  bool pending = false;
};

bool respond(MnmSummonCastV1 &wire, std::uint32_t sequence,
             std::array<InstalledWinner, MNM_SUMMON_CAST_LIMIT> &installed) {
  const auto &winner = wire.winner;
  if (!winner.world || winner.owner >= 8 || winner.caster >= 256 ||
      (winner.species - 1 >= 21 && winner.species != 23))
    return false;
  if (wire.operation == MNM_SUMMON_CAST_INSTALL && !wire.ticket &&
      !wire.x && !wire.y && !wire.z) {
    installed[sequence - 1] = {winner, true};
    return true;
  }
  if (wire.operation != MNM_SUMMON_CAST_SUBMIT || !wire.ticket || wire.ticket >= sequence)
    return false;

  auto &saved = installed[wire.ticket - 1];
  if (!saved.pending || std::memcmp(&saved.winner, &winner, sizeof(winner)))
    return false;
  using campaign_detail::signedWord;
  const auto cast = campaignSummonCast(saved.winner.caster,
      {saved.winner.species, signedWord(saved.winner.wait)},
      {signedWord(wire.x), signedWord(wire.y), signedWord(wire.z)});
  wire.intent = {cast.caster, cast.spell, cast.count, std::uint32_t(cast.finePosition.x),
                 std::uint32_t(cast.finePosition.y), std::uint32_t(cast.finePosition.z)};
  saved.pending = false;
  return true;
}

} // namespace

int main(int argc, char **argv) {
  std::array<InstalledWinner, MNM_SUMMON_CAST_LIMIT> installed{};
  return runSummonWorker<MnmSummonCastV1>(argc, argv, MNM_SUMMON_CAST_MAGIC, MNM_SUMMON_CAST_VERSION,
      MNM_SUMMON_CAST_LIMIT, [&](MnmSummonCastV1 &wire, std::uint32_t next) {
        wire.intent = {};
        wire.accepted = respond(wire, next, installed);
      });
}
