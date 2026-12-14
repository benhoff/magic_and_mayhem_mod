#include "../protocols/include/mnm/owner_selector_v8.h"
#include "owner_selector_worker.hpp"
#include "owner_kind6_evaluation.hpp"
#include <cmath>

enum class PreviousOutcome { Pass, Filtered, Decline };

// Match 0x4284e0 / task_passes_previous on finite binary32 values without
// re-implementing the CRT pow wrapper on the worker. When improvement does
// not already pass and value < 1, require the guest-evaluated progress flag.
static PreviousOutcome evaluatePrevious(uint32_t scoreBits, const MnmPreviousFilter &filter) {
  if (filter.active > 1 || filter.weighted > 1 ||
      filter.progress_known > 1 || filter.allow_positive > 1)
    return PreviousOutcome::Decline;
  if (!filter.active)
    return PreviousOutcome::Pass;
  const float score = kind6::number(scoreBits);
  const float previous = kind6::number(filter.value);
  const float improvement = kind6::number(filter.improvement);
  if (!std::isfinite(score) || !std::isfinite(previous) || !std::isfinite(improvement))
    return PreviousOutcome::Decline;
  if (filter.weighted && score != 1.0f)
    return PreviousOutcome::Filtered;
  const long double denominator =
      1.0L - static_cast<long double>(score) * static_cast<long double>(previous);
  if (denominator > 0.0L &&
      (static_cast<long double>(score) - static_cast<long double>(previous)) / denominator >
          static_cast<long double>(improvement))
    return PreviousOutcome::Pass;
  if (!(previous < 1.0f))
    return PreviousOutcome::Filtered;
  if (!filter.progress_known)
    return PreviousOutcome::Decline;
  return filter.allow_positive && score > 0.0f ? PreviousOutcome::Pass
                                               : PreviousOutcome::Filtered;
}

// Work on a private copy until evaluation, previous-task filtering, ranking
// and any strategic draw have all succeeded. A refusal leaves both states
// untouched so PE32 can run stock Next and a normal offer at this same slot.
static bool propose(selector::OwnerPlanner &planner, MnmOwnerSelectorV8 &channel,
                    uint32_t sequence) {
  auto &v7 = channel.v7;
  auto &wire = v7.selector;
  auto offer = wire.input;
  const auto &snapshot = v7.snapshot;
  if (wire.mode != SELECTOR_SWEEP_KIND6 || offer.event != SELECTOR_OFFER ||
      offer.score || offer.root || offer.budget != snapshot.budget ||
      snapshot.owner != wire.mirror.owner || snapshot.actors[0].owner != snapshot.owner ||
      channel.search_request == sequence)
    return false;
  auto candidate = kind6::evaluate(snapshot, sequence);
  if (candidate.accepted != MNM_KIND6_CANDIDATE)
    return false;
  const auto filterOutcome = evaluatePrevious(candidate.score, channel.previous);
  if (filterOutcome == PreviousOutcome::Decline)
    return false;
  if (filterOutcome == PreviousOutcome::Filtered) {
    v7.candidate = candidate;
    wire.result = {};
    wire.result.action = SELECTOR_FILTERED;
    wire.result.slot = offer.slot;
    wire.result.score = candidate.score;
    wire.result.best = wire.mirror.best;
    wire.result.ties = wire.mirror.ties;
    wire.result.weight = wire.mirror.weight;
    wire.checkpoint = wire.mirror;
    wire.disposition = SWEEP_CONTINUED;
    wire.weighted = 0;
    return true;
  }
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
  v7.candidate = candidate;
  wire.result = reply.result;
  wire.checkpoint = reply.checkpoint;
  wire.disposition = reply.disposition;
  wire.weighted = reply.weighted;
  planner = staged;
  return true;
}

static bool continueSearch(MnmOwnerSelectorV8 &channel, uint32_t sequence) {
  auto &v7 = channel.v7;
  auto &wire = v7.selector;
  if (wire.mode != SELECTOR_SWEEP_KIND6 || wire.input.event != SELECTOR_KIND6_SEARCH ||
      v7.proposal_request == sequence ||
      (channel.search_flags & ~(MNM_KIND6_SEARCH_DANGER | MNM_KIND6_SEARCH_YIELD_ONLY)))
    return false;
  const unsigned dangerPenalty = (channel.search_flags & MNM_KIND6_SEARCH_DANGER) != 0;
  const bool yieldOnly = (channel.search_flags & MNM_KIND6_SEARCH_YIELD_ONLY) != 0;
  channel.resumed = {};
  kind6::resumeSearch(v7.snapshot, channel.search_expansions, dangerPenalty,
                      channel.search, channel.resumed);
  if (channel.resumed.accepted != 1 ||
      (yieldOnly && (channel.resumed.expansions || channel.resumed.state.reset)))
    return false;
  wire.result = {};
  wire.result.action = SELECTOR_SEARCH;
  wire.result.slot = wire.input.slot;
  wire.checkpoint = wire.mirror;
  wire.disposition = SWEEP_CONTINUED;
  wire.weighted = 0;
  return true;
}

struct Kind6Worker {
  Worker worker{};
  void operator()(MnmOwnerSelectorV8 &channel, uint32_t sequence) {
    auto &v7 = channel.v7;
    auto &wire = v7.selector;
    const bool isProposal = v7.proposal_request == sequence;
    const bool isSearch = channel.search_request == sequence;
    if (!isProposal && !isSearch)
      return worker(wire, sequence);
    auto &entry = wire.history[(sequence - 1) % MNM_SELECTOR_HISTORY];
    stamp(entry.received);
    bool accepted = false;
    try {
      if (isProposal && !isSearch)
        accepted = propose(worker.planner, channel, sequence);
      else if (isSearch && !isProposal)
        accepted = continueSearch(channel, sequence);
    } catch (const std::exception &) {
      // Incomplete or unsupported World input remains local.
    }
    if (!accepted) {
      if (isProposal) {
        v7.candidate = {};
        v7.candidate.ordinal = sequence;
      }
      if (isSearch)
        channel.resumed.accepted = 0;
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
  return runSummonWorker<MnmOwnerSelectorV8>(
      argc, argv, MNM_SELECTOR_MAGIC, 8, MNM_SELECTOR_LIMIT, Kind6Worker{},
      [](MnmOwnerSelectorV8 &wire, uint32_t request) { published(wire.v7.selector, request); },
      [](MnmOwnerSelectorV8 &wire) -> auto & { return wire.v7.selector; });
}
