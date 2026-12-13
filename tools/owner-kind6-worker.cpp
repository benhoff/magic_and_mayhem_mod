#include "owner_kind6_evaluation.hpp"
#include "summon_worker_transport.hpp"

namespace kind6 {
void resumeSearch(const MnmKind6Request &input, unsigned expansions, unsigned dangerPenalty,
                  const MnmKind6SearchState &checkpoint, MnmKind6SearchReply &reply) {
  require(input.region_count && input.region_count <= MNM_KIND6_REGIONS &&
          input.source_region < input.region_count && input.target_region < input.region_count &&
          input.movement[4] <= 255 && input.movement[6] <= 1 && dangerPenalty <= 1 && expansions && expansions < 100);
  for (const auto size : input.dimensions)
    require(size && size <= 1024);
  require(checkpoint.reset == 0 && checkpoint.best < input.region_count &&
          checkpoint.record_count <= input.region_count && checkpoint.open_count &&
          checkpoint.open_count <= MNM_KIND6_FRONTIER);

  const auto begin = Clock::now();
  std::vector<m::NavigationRegion> graph(input.region_count);
  std::vector<int> danger(input.region_count);
  collectRegions(input, graph, danger);
  m::RegionalSearchState state;
  state.dirty = false;
  state.initialized = true;
  state.start = int(input.source_region);
  state.destination = int(input.target_region);
  state.best = int(checkpoint.best);
  state.bestHeuristic = signedWord(checkpoint.heuristic);
  state.records.reserve(checkpoint.record_count);
  std::vector<bool> recorded(input.region_count);
  unsigned previous = 0;
  for (unsigned i = 0; i < checkpoint.record_count; ++i) {
    const auto &row = checkpoint.records[i];
    require(row.region < input.region_count && (!i || previous < row.region) &&
            (row.predecessor == MNM_KIND6_NO_REGION || row.predecessor < input.region_count));
    previous = row.region;
    recorded[row.region] = true;
    mnm::reconstruction::NeighborMovement move;
    move.accumulated_cost = signedWord(row.cost);
    move.unknown_18 = signedWord(row.danger);
    state.records.push_back({int(row.region), signedWord(row.priority),
        row.predecessor == MNM_KIND6_NO_REGION ? -1 : int(row.predecessor),
        mnm::reconstruction::movement_payload(move)});
  }
  require(recorded[input.source_region] && recorded[checkpoint.best]);
  for (const auto &row : state.records)
    require(row.predecessor < 0 || recorded[unsigned(row.predecessor)]);
  state.open.reserve(checkpoint.open_count);
  for (unsigned i = 0; i < checkpoint.open_count; ++i) {
    const auto &row = checkpoint.open[i];
    const int priority = signedWord(row.priority);
    require(row.region < input.region_count && recorded[row.region] &&
            (!i || state.open.back().priority <= priority));
    state.open.push_back({priority, int(row.region)});
  }
  const auto &move = input.movement;
  m::RegionalQuery query;
  query.dangerPenalty = dangerPenalty != 0;
  query.movement = {signedWord(move[0]), signedWord(move[1]), signedWord(move[2]),
      signedWord(move[3]), std::uint8_t(move[4]), signedWord(move[5]), std::uint8_t(move[6])};
  m::RegionalServices services;
  services.danger = [&](int region) { return danger.at(region); };
  const m::Extent dimensions{int(input.dimensions[0]), int(input.dimensions[1]), int(input.dimensions[2])};
  std::array<int, 50> path{};
  int remaining = int(expansions);
  const auto decoded = Clock::now();
  m::searchNavigationRegions(graph, state.start, state.destination, query, dimensions,
                             path, remaining, false, state, services);
  const auto evaluated = Clock::now();
  require(state.open.size() <= MNM_KIND6_FRONTIER);
  auto &result = reply.state;
  result.reset = state.dirty;
  result.best = unsigned(state.best);
  result.heuristic = unsigned(state.bestHeuristic);
  result.record_count = state.records.size();
  result.open_count = state.open.size();
  std::sort(state.records.begin(), state.records.end(), [](const auto &a, const auto &b) {
    return a.node < b.node;
  });
  std::stable_sort(state.open.begin(), state.open.end(), [](const auto &a, const auto &b) {
    return a.priority < b.priority;
  });
  for (unsigned i = 0; i < result.record_count; ++i) {
    const auto &row = state.records[i];
    const auto movement = mnm::reconstruction::neighbor_movement(row.movement);
    result.records[i] = {unsigned(row.node), unsigned(row.priority), unsigned(row.predecessor),
                         unsigned(movement.accumulated_cost), unsigned(movement.unknown_18)};
  }
  for (unsigned i = 0; i < result.open_count; ++i)
    result.open[i] = {unsigned(state.open[i].priority), unsigned(state.open[i].node)};
  reply.expansions = unsigned(remaining);
  reply.decode_ns = elapsed(begin, decoded);
  reply.evaluate_ns = elapsed(decoded, evaluated);
  reply.accepted = 1;
}

} // namespace

int main(int argc, char **argv) {
  return runSummonWorker<MnmKind6ChannelV2>(argc, argv, MNM_KIND6_MAGIC, MNM_KIND6_V2_VERSION,
      MNM_KIND6_REQUEST_LIMIT, [](MnmKind6ChannelV2 &wire, std::uint32_t ordinal) {
        wire.output = {};
        wire.output.ordinal = ordinal;
        wire.resumed.accepted = 0;
        try {
          if (wire.operation == MNM_KIND6_RESUME_SEARCH)
            kind6::resumeSearch(wire.input, wire.expansions, wire.danger_penalty, wire.search, wire.resumed);
          else if (wire.operation == MNM_KIND6_PROPOSE)
            wire.output = kind6::evaluate(wire.input, ordinal);
        } catch (const std::exception &) {
          // The PE32 caller still owns the previously committed state.
        }
      });
}
