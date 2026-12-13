#include "../protocols/include/mnm/owner_selector_v7.h"
#include "owner_selector_worker.hpp"
#include "owner_kind6_evaluation.hpp"

// Work on a private copy until evaluation, ranking and any strategic draw
// have all succeeded. A refusal must permit the original Next and a normal
// offer at this same slot, even after a previous locally ranked offer.
static bool propose(selector::OwnerPlanner &planner, MnmOwnerSelectorV7 &channel,
                    uint32_t sequence) {
  auto &wire = channel.selector;
  auto offer = wire.input;
  const auto &snapshot = channel.snapshot;
  if (wire.mode != SELECTOR_SWEEP_KIND6 || offer.event != SELECTOR_OFFER ||
      offer.score || offer.root || offer.budget != snapshot.budget ||
      snapshot.owner != wire.mirror.owner || snapshot.actors[0].owner != snapshot.owner)
    return false;
  auto candidate = kind6::evaluate(snapshot, sequence);
  if (candidate.accepted != MNM_KIND6_CANDIDATE)
    return false;
  auto staged = planner;
  offer.score = candidate.score;
  auto reply = staged.step(offer, wire.mirror);
  if (reply.result.action == SELECTOR_NEED_DRAW) {
    auto state = kind6::readRandom(candidate.random);
    offer.event = SELECTOR_RESOLVE;
    offer.draw = m::nextRandom(state) & 0x7fffffffu;
    reply = staged.step(offer, wire.mirror);
    kind6::writeRandom(candidate.random, state);
  }
  if (reply.result.action != SELECTOR_RANK || reply.disposition != SWEEP_CONTINUED)
    return false;
  channel.candidate = candidate;
  wire.result = reply.result;
  wire.checkpoint = reply.checkpoint;
  wire.disposition = reply.disposition;
  wire.weighted = reply.weighted;
  planner = staged;
  return true;
}

struct Kind6Worker {
  Worker worker{};
  void operator()(MnmOwnerSelectorV7 &channel, uint32_t sequence) {
    auto &wire = channel.selector;
    if (channel.proposal_request != sequence)
      return worker(wire, sequence);
    auto &entry = wire.history[(sequence - 1) % MNM_SELECTOR_HISTORY];
    stamp(entry.received);
    bool accepted = false;
    try {
      accepted = propose(worker.planner, channel, sequence);
    } catch (const std::exception &) {
      // Incomplete or unsupported World input remains local.
    }
    if (!accepted) {
      channel.candidate = {};
      channel.candidate.ordinal = sequence;
      wire.result = {};
      wire.checkpoint = wire.mirror;
      wire.disposition = SWEEP_LOCAL;
      wire.weighted = 0;
    }
    stamp(entry.publishing);
  }
};

int main(int argc, char **argv) {
  if (std::fesetenv(FE_DFL_ENV))
    return 2;
  return runSummonWorker<MnmOwnerSelectorV7>(
      argc, argv, MNM_SELECTOR_MAGIC, 7, MNM_SELECTOR_LIMIT, Kind6Worker{},
      [](MnmOwnerSelectorV7 &wire, uint32_t request) { published(wire.selector, request); },
      [](MnmOwnerSelectorV7 &wire) -> auto & { return wire.selector; });
}
