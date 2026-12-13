#include "../protocols/include/mnm/owner_selector_v2.h"
#include "../reconstruction/creature-ai/owner_selector.hpp"
#include "summon_worker_transport.hpp"
#include <cfenv>

static void respond(MnmOwnerSelectorV2 &wire, uint32_t request) {
  using mnm::reconstruction::combat::selector::advance;
  const auto in = wire.input;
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

int main(int argc, char **argv) {
  if (std::fesetenv(FE_DFL_ENV))
    return 2;
  return runSummonWorker<MnmOwnerSelectorV2>(
      argc, argv, MNM_SELECTOR_MAGIC, 2, MNM_SELECTOR_LIMIT, respond);
}
