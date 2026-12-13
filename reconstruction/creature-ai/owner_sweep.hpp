#pragma once

#include "owner_selector.hpp"
#include "../../protocols/include/mnm/owner_selector_v6.h"
#include <array>

namespace mnm::reconstruction::combat::selector {

// An evaluator service can traverse empty slots using a published table.
// It returns at the next eligible candidate or at a slice boundary.
class OwnerSweep {
  enum class Phase { idle, visiting, drawing, local, yielded };
  Phase phase = Phase::idle;
  uint32_t count = 0, cursor = 0;
  MnmSweepState state{};
  RankPlan rank{};
  MnmSelectorInput waiting{};

  bool sameChooser(const MnmSweepState &s) const {
    return state.owner == s.owner && state.best == s.best && state.ties == s.ties &&
           state.weight == s.weight && state.winner == s.winner;
  }

  void commit(const MnmSelectorResult &result) {
    state.best = result.best;
    state.ties = result.ties;
    state.weight = result.weight;
    if (result.save) {
      state.winner = cursor;
      state.saved = 1;
    }
    phase = Phase::visiting;
  }

  void transition(const MnmSelectorResult &result) {
    cursor = result.slot;
    phase = result.action == SELECTOR_VISIT ? Phase::visiting :
            result.action == SELECTOR_YIELD ? Phase::yielded : Phase::idle;
  }

public:
  struct Reply {
    MnmSelectorResult result{};
    MnmSweepState checkpoint{};
    uint32_t disposition = SWEEP_INVALID;
    bool weighted = false;
  };

  Reply step(MnmSelectorInput in, const MnmSweepState &mirror) {
    if (mirror.owner >= SELECTOR_OWNERS || mirror.saved > 1 ||
        (mirror.winner != MNM_SELECTOR_SLOTS && mirror.winner >= in.count))
      return {};
    if (in.event == SELECTOR_BEGIN) {
      if (mirror.saved || in.count > MNM_SELECTOR_SLOTS || in.slot > in.count ||
          in.reset > 1 || in.root > 1 || phase == Phase::drawing)
        return {};
      const bool resume = !in.reset && phase == Phase::yielded && count == in.count &&
                          cursor == in.slot && sameChooser(mirror);
      if (resume) {
        in.slot = cursor;
        state.saved = 0;
      } else {
        state = mirror; // new sweep, first contact or externally changed owner
        if (in.reset)
          state.weight = 0;
      }
      count = in.count;
      const auto result = advance(in);
      transition(result);
      return {result, state, in.reset ? SWEEP_STARTED : resume ? SWEEP_RESUMED : SWEEP_IMPORTED};
    }

    if (in.count != count || in.slot < cursor || in.slot >= count || in.reset ||
        mirror.owner != state.owner)
      return {};
    if (phase == Phase::local) {
      // A refused offer was evaluated by PE32, including any save and draw.
      state = mirror;
      phase = Phase::visiting;
    }
    if (!sameChooser(mirror) || mirror.saved != state.saved)
      return {};
    if (phase == Phase::drawing) {
      auto match = in;
      match.event = SELECTOR_OFFER;
      match.draw = 0;
      if (in.event != SELECTOR_RESOLVE || in.draw > 0x7fffffffu ||
          std::memcmp(&match, &waiting, sizeof match))
        return {};
      const auto result = rank.resolve(in.draw);
      commit(result);
      return {result, state, SWEEP_CONTINUED, rank.weighted};
    }
    if (phase != Phase::visiting)
      return {};

    // Slots between the last command and this callback all exhausted with
    // positive budget. A yield never crosses a slot.
    cursor = in.slot;
    if (in.event == SELECTOR_EXHAUSTED) {
      const auto result = advance(in);
      if (result.action != SELECTOR_YIELD && result.action != SELECTOR_FINISH)
        return {};
      transition(result);
      return {result, state, SWEEP_CONTINUED};
    }
    if (in.event != SELECTOR_OFFER || in.draw || in.best || in.ties || in.weight)
      return {};
    waiting = in;
    in.best = state.best;
    in.ties = state.ties;
    in.weight = state.weight;
    rank = planRank(in);
    if (!rank.result.action) {
      phase = Phase::local;
      return {{}, state, SWEEP_LOCAL};
    }
    if (rank.result.consume) {
      phase = Phase::drawing;
      MnmSelectorResult result{};
      result.action = SELECTOR_NEED_DRAW;
      result.slot = cursor;
      return {result, state, SWEEP_CONTINUED};
    }
    commit(rank.result);
    return {rank.result, state, SWEEP_CONTINUED, rank.weighted};
  }
};

// Only one call can own the World callback stream at a time. Yielded
// continuations are independent for each of the eight player indices.
class OwnerPlanner {
  std::array<OwnerSweep, SELECTOR_OWNERS> owners{};
  uint32_t active = SELECTOR_OWNERS;

public:
  OwnerSweep::Reply step(const MnmSelectorInput &in, const MnmSweepState &mirror) {
    if (mirror.owner >= owners.size() ||
        (in.event == SELECTOR_BEGIN ? active != SELECTOR_OWNERS : active != mirror.owner))
      return {};
    const auto reply = owners[mirror.owner].step(in, mirror);
    if (reply.disposition != SWEEP_INVALID)
      active = reply.result.action == SELECTOR_YIELD || reply.result.action == SELECTOR_FINISH
                   ? SELECTOR_OWNERS : mirror.owner;
    return reply;
  }
};
} // namespace mnm::reconstruction::combat::selector
