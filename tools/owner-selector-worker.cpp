#include "../protocols/include/mnm/owner_selector_v4.h"
#include "../reconstruction/creature-ai/owner_selector.hpp"
#include "summon_worker_transport.hpp"
#include <cfenv>

namespace selector = mnm::reconstruction::combat::selector;

struct Worker {
  selector::RankPlan pending{};
  MnmSelectorInput offer{};
  uint32_t expected = 0;

  void operator()(MnmOwnerSelectorV4 &wire, uint32_t request) {
    using selector::advance;
    const auto in = wire.input;
    wire.weighted = 0;
    if (wire.mode == SELECTOR_RANKING && in.event == SELECTOR_RESOLVE) {
      auto match = in;
      match.event = SELECTOR_OFFER;
      match.draw = 0;
      const bool valid = expected == request && in.draw <= 0x7fffffffu &&
                         !std::memcmp(&match, &offer, sizeof offer);
      expected = 0;
      wire.result = valid ? pending.resolve(in.draw) : MnmSelectorResult{};
      wire.weighted = valid && pending.weighted;
      return;
    }
    expected = 0;
    if (wire.mode == SELECTOR_RANKING && in.event == SELECTOR_OFFER) {
      pending = in.draw ? selector::RankPlan{} : selector::planRank(in);
      wire.result = pending.result;
      if (pending.result.consume) {
        offer = in;
        expected = request + 1;
        wire.result = {};
        wire.result.action = SELECTOR_NEED_DRAW;
        wire.result.slot = in.slot;
      } else {
        wire.weighted = pending.weighted;
      }
      return;
    }
    wire.result = advance(in);
    if (in.event != SELECTOR_BEGIN || wire.result.action != SELECTOR_VISIT)
      return;

    // An evaluator can spend an unknown amount of the grant. For EXHAUSTED
    // only the sign of the remaining budget matters. Compute both paths with
    // the same portable selector used for individual requests.
    MnmSelectorInput step{};
    step.event = SELECTOR_EXHAUSTED;
    step.count = in.count;
    for (step.slot = wire.result.slot; step.slot < step.count; ++step.slot) {
      for (step.budget = 0; step.budget <= 1; ++step.budget) {
        const auto next = advance(step);
        wire.exhausted[step.slot][step.budget] = {
            uint16_t(next.slot), uint8_t(next.action), uint8_t(next.prepare)};
      }
    }
    wire.batch_request = request;
  }
};

int main(int argc, char **argv) {
  if (std::fesetenv(FE_DFL_ENV))
    return 2;
  return runSummonWorker<MnmOwnerSelectorV4>(
      argc, argv, MNM_SELECTOR_MAGIC, 4, MNM_SELECTOR_LIMIT, Worker{});
}
