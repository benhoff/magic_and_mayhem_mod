#include "../protocols/include/mnm/owner_selector_v6.h"
#include "../reconstruction/creature-ai/owner_sweep.hpp"
#include "summon_worker_transport.hpp"
#include <cfenv>
#include <time.h>

namespace selector = mnm::reconstruction::combat::selector;

// Timing is observational. A clock failure leaves an unavailable timestamp.
static void stamp(uint32_t words[2]) {
  timespec now{};
  const uint64_t ns = clock_gettime(CLOCK_MONOTONIC, &now) == 0
                          ? uint64_t(now.tv_sec) * 1000000000 + now.tv_nsec
                          : 0;
  words[0] = uint32_t(ns);
  words[1] = uint32_t(ns >> 32);
}

static void published(MnmOwnerSelectorV6 &wire, uint32_t request) {
  auto &entry = wire.history[(request - 1) % MNM_SELECTOR_HISTORY];
  // Bound the release store before sampling the far side of publication.
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  stamp(entry.published);
  __atomic_store_n(&entry.worker_sequence, request, __ATOMIC_RELEASE);
}

struct Worker {
  selector::OwnerPlanner planner{};
  selector::RankPlan pending{};
  MnmSelectorInput offer{};
  uint32_t expected = 0;

  void operator()(MnmOwnerSelectorV6 &wire, uint32_t request) {
    auto &entry = wire.history[(request - 1) % MNM_SELECTOR_HISTORY];
    stamp(entry.received);
    evaluate(wire, request);
    stamp(entry.publishing);
  }

  void evaluate(MnmOwnerSelectorV6 &wire, uint32_t request) {
    using selector::advance;
    const auto in = wire.input;
    wire.weighted = 0;
    if (wire.mode == SELECTOR_SWEEP) {
      const auto reply = planner.step(in, wire.mirror);
      wire.disposition = reply.disposition;
      wire.result = reply.result;
      wire.checkpoint = reply.checkpoint;
      wire.weighted = reply.weighted;
      if (in.event == SELECTOR_BEGIN && reply.result.action == SELECTOR_VISIT)
        batch(wire, request);
      return;
    }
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

    batch(wire, request);
  }

  void batch(MnmOwnerSelectorV6 &wire, uint32_t request) {
    const auto &in = wire.input;
    // An evaluator can spend an unknown amount of the grant. For EXHAUSTED
    // only the sign of the remaining budget matters. Compute both paths with
    // the same portable selector used for individual requests.
    MnmSelectorInput step{};
    step.event = SELECTOR_EXHAUSTED;
    step.count = in.count;
    for (step.slot = wire.result.slot; step.slot < step.count; ++step.slot) {
      for (step.budget = 0; step.budget <= 1; ++step.budget) {
        const auto next = selector::advance(step);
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
  return runSummonWorker<MnmOwnerSelectorV6>(
      argc, argv, MNM_SELECTOR_MAGIC, 6, MNM_SELECTOR_LIMIT, Worker{}, published);
}
