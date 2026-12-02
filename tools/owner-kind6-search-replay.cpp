#include "../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include "../reconstruction/creature-ai/regional_navigation.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace m = mnm::reconstruction::combat;
namespace {

class Capture {
public:
  explicit Capture(const char *name) : file(name, std::ios::binary) {
    if (!file)
      throw std::runtime_error("cannot open capture");
  }

  std::uint32_t word() {
    std::array<unsigned char, 4> data{};
    if (!file.read(reinterpret_cast<char *>(data.data()), data.size()))
      throw std::runtime_error("truncated capture");
    return std::uint32_t(data[0]) | std::uint32_t(data[1]) << 8 |
           std::uint32_t(data[2]) << 16 | std::uint32_t(data[3]) << 24;
  }

  int number() {
    const auto bits = word();
    return bits <= 0x7fffffff ? int(bits) : -1 - int(~bits);
  }

  bool done() { return file.peek() == std::char_traits<char>::eof(); }

  void finish() {
    if (!done())
      throw std::runtime_error("capture has trailing data");
  }

private:
  std::ifstream file;
};

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

std::vector<m::NavigationRegion> readGraph(Capture &capture, unsigned size, m::Extent extent) {
  std::vector<m::NavigationRegion> graph(size);
  for (auto &region : graph) {
    const int x = capture.number(), y = capture.number(), z = capture.number();
    require(x >= 0 && x < extent.x && y >= 0 && y < extent.y && z >= 0 && z < extent.z,
            "invalid region coordinates");
    region.position = {x, y, z};
    region.parameter = capture.word();
    for (auto &edge : region.connections) {
      edge.cost = capture.number();
      edge.destination = capture.number();
      require(!edge.cost || (edge.cost > 0 && edge.destination >= 0 &&
                            unsigned(edge.destination) < size), "invalid edge");
      for (unsigned i = 0; i < edge.clearance.size(); i += 4) {
        auto bits = capture.word();
        for (unsigned j = 0; j < 4; ++j) {
          auto byte = int(bits & 0xff);
          edge.clearance[i + j] = std::int8_t(byte < 128 ? byte : byte - 256);
          bits >>= 8;
        }
      }
    }
  }
  return graph;
}

struct Call {
  unsigned method, tick, reset, graph;
  int source, target, grant, left;
  m::RegionalQuery query;
  int best, cost, routeDanger;
  std::vector<int> path, danger;
};

Call readCall(Capture &capture, unsigned regions, unsigned graphs) {
  Call call{};
  call.method = capture.word();
  call.tick = capture.word();
  call.reset = capture.word();
  call.source = capture.number();
  call.target = capture.number();
  call.grant = capture.number();
  call.left = capture.number();
  auto &p = call.query.movement;
  p.type_0c = capture.number();
  p.type_08 = capture.number();
  p.object_104 = capture.number();
  p.type_44 = capture.number();
  const auto unknown = capture.word();
  p.type_index = capture.number();
  const auto special = capture.word();
  const auto penalty = capture.word();
  require(unknown <= 255 && special <= 1 && penalty <= 1, "invalid movement options");
  p.unknown_10 = std::uint8_t(unknown);
  p.special_state = std::uint8_t(special);
  call.query.dangerPenalty = penalty != 0;
  call.best = capture.number();
  const auto count = capture.word();
  call.cost = capture.number();
  call.routeDanger = capture.number();
  call.graph = capture.word();
  require(call.graph < graphs, "invalid graph version");
  auto regionId = [&](int region) { return region >= 0 && unsigned(region) < regions; };
  require(call.reset <= 1 && regionId(call.source) && regionId(call.target) &&
          regionId(call.best) && call.grant >= 0 && call.grant <= 100 &&
          call.left >= 0 && call.left <= call.grant && count && count <= 256,
          "invalid search call");
  for (unsigned i = 0; i < 256; ++i) {
    const int region = capture.number();
    if (i < count) {
      require(regionId(region), "invalid path region");
      call.path.push_back(region);
    }
  }
  require(call.path.front() == call.best && call.path.back() == call.source,
          "inconsistent search path endpoints");
  for (unsigned i = 0; i < regions; ++i)
    call.danger.push_back(capture.number());
  return call;
}

std::vector<int> getPath(const m::RegionalSearchState &state) {
  std::vector<int> path;
  int region = state.best;
  for (;;) {
    require(path.size() < state.records.size(), "native predecessor cycle");
    path.push_back(region);
    if (region == state.start)
      return path;
    auto node = std::find_if(state.records.begin(), state.records.end(),
                             [&](const auto &row) { return row.node == region; });
    require(node != state.records.end(), "native predecessor missing");
    region = node->predecessor;
  }
}

struct MethodBudget {
  unsigned tick, stage;
  int remaining, expected;
  bool compared = false;
};

std::vector<MethodBudget> readMethods(const char *file) {
  std::vector<MethodBudget> result;
  Capture capture(file);
  while (!capture.done()) {
    std::array<std::uint32_t, 48> fields{};
    for (auto &field : fields)
      field = capture.word();
    require(result.size() < 2048 && fields[0] == 0x3150364b &&
            (fields[1] == 1 || fields[1] == 2) && fields[22] <= 0x7fffffffu &&
            fields[38] <= 0x7fffffffu, "invalid method trace");
    result.push_back({fields[3], fields[1], int(fields[22]), int(fields[38])});
  }
  require(!result.empty(), "empty method trace");
  return result;
}

void accountExpansions(MethodBudget &method, unsigned tick, int granted, int left) {
  // The original's binary32 divisor survives in the original instruction.
  constexpr long double conversion = 0x1.99999ap-3L;
  int count = 0;
  while (count < 20 && int(static_cast<long double>(count) / conversion) < granted)
    ++count;
  require(int(static_cast<long double>(count) / conversion) == granted &&
              tick == method.tick && method.stage == 2,
          "search trace does not match a count-budget method");
  const int refund = left > 0 ? int(std::max(1.L, static_cast<long double>(left) * conversion))
                              : left;
  method.remaining -= count - refund;
  method.compared = true;
}

struct CandidateComparison {
  unsigned count = 0, ordinary = 0, dropped = 0, rngDiffs = 0, durationDiffs = 0,
           pathWitnesses = 0, pathDiffs = 0;
};

m::RandomState readRandom(Capture &capture) {
  m::RandomState random{};
  random.left = capture.word();
  random.right = capture.word();
  require(random.left < random.words.size() && random.right < random.words.size(),
          "invalid RNG cursors");
  for (auto &word : random.words)
    word = capture.word();
  return random;
}

struct TargetPath {
  int region, accumulatedDanger, targetRisk, maxRisk;
};

CandidateComparison compareCandidates(Capture &capture,
                                      const std::map<unsigned, TargetPath> &paths,
                                      const std::vector<MethodBudget> &methods) {
  require(capture.word() == 0x3143364b && capture.word() == 1,
          "unsupported candidate trace");
  CandidateComparison result;
  result.count = capture.word();
  result.dropped = capture.word();
  require(result.count && result.count <= 64, "candidate trace size");
  for (unsigned i = 0; i < result.count; ++i) {
    const auto method = capture.word();
    const auto tick = capture.word();
    const auto owner = capture.word();
    const auto sourceType = capture.word();
    const auto region = capture.number();
    const auto travel = capture.number();
    const auto duration = capture.number();
    const auto maxRisk = capture.number();
    const auto featureCount = capture.word();
    const auto blocked = capture.word();
    const auto wizard = capture.word();
    const auto scoreBits = capture.word();
    require(owner < 8 && sourceType <= 27 && method < 2048 && tick &&
            region >= 0 && travel >= 0 && wizard <= 1 &&
            (featureCount == 0 || featureCount == 72), "candidate fields");
    (void)blocked;
    (void)scoreBits;
    if (!methods.empty()) {
      const auto &next = methods.at(method);
      require(next.stage == 2 && tick == next.tick, "candidate does not match its next method");
    }
    result.ordinary += !wizard;
    auto native = readRandom(capture);
    const auto expected = readRandom(capture);
    std::array<int, 72> features{};
    for (auto &value : features)
      value = capture.number();
    const auto calculated = m::ownerTask6Duration(native, travel);
    result.durationDiffs += calculated != duration;
    result.rngDiffs += native.left != expected.left || native.right != expected.right ||
                       native.words != expected.words;
    const auto path = paths.find(method);
    if (path != paths.end() && featureCount == features.size()) {
      ++result.pathWitnesses;
      const auto &matched = path->second;
      result.pathDiffs += matched.region != region || matched.maxRisk != maxRisk ||
                         features[68] != travel || features[69] != matched.accumulatedDanger ||
                         features[70] != matched.targetRisk;
    }
  }
  capture.finish();
  return result;
}

bool compare(Capture &capture, const char *candidateFile, const char *methodFile) {
  const auto magic = capture.word(), version = capture.word();
  require((magic == 0x3153364b && version == 1) ||
              (magic == 0x3253364b && version == 2), "unsupported search trace");
  const auto regions = capture.word(), calls = capture.word(), refused = capture.word();
  const auto graphRefusals = capture.word(), incomplete = capture.word();
  const int width = capture.number(), height = capture.number(), depth = capture.number();
  const auto graphCount = version == 2 ? capture.word() : 1;
  require(regions && regions <= 4096 && calls && calls <= 96 &&
          graphCount && graphCount <= 8 &&
          width > 0 && width <= 1024 && height > 0 && height <= 1024 &&
          depth > 0 && depth <= 1024, "capture section bounds");
  const m::Extent extent{width, height, depth};
  std::vector<std::vector<m::NavigationRegion>> graphs;
  for (unsigned i = 0; i < graphCount; ++i)
    graphs.push_back(readGraph(capture, regions, extent));
  unsigned resets = 0, resumed = 0, compared = 0, unmatched = 0;
  unsigned budgetDiffs = 0, bestDiffs = 0, pathDiffs = 0, movementDiffs = 0;
  unsigned reached = 0;
  m::RegionalSearchState state;
  bool haveState = false;
  std::map<unsigned, TargetPath> candidatePaths;
  auto methods = methodFile ? readMethods(methodFile) : std::vector<MethodBudget>{};
  for (unsigned i = 0; i < calls; ++i) {
    const auto call = readCall(capture, regions, graphCount);
    if (call.reset) {
      state = {};
      haveState = true;
      ++resets;
    } else if (!haveState || state.start != call.source || state.destination != call.target) {
      haveState = false;
      ++unmatched;
      continue;
    } else {
      ++resumed;
    }
    ++compared;
    int budget = call.grant;
    std::array<int, 50> ignored{};
    m::RegionalServices services;
    services.danger = [&](int region) { return call.danger.at(region); };
    const bool found = m::searchNavigationRegions(graphs[call.graph], call.source, call.target, call.query,
                                                  extent, ignored, budget, false, state, services);
    reached += found;
    const auto endpoint = std::find_if(state.records.begin(), state.records.end(),
                                       [&](const auto &r) { return r.node == state.best; });
    require(endpoint != state.records.end(), "native endpoint missing");
    auto movement = mnm::reconstruction::neighbor_movement(endpoint->movement);
    const bool budgetMatches = budget == call.left;
    const bool bestMatches = state.best == call.best && found == (call.best == call.target);
    const auto path = getPath(state);
    const bool pathMatches = path == call.path;
    const bool movementMatches = movement.accumulated_cost == call.cost &&
                                 movement.unknown_18 == call.routeDanger;
    if (!budgetMatches || !bestMatches || !pathMatches || !movementMatches)
      std::cerr << "method " << call.method << " tick " << call.tick
                << ", regions " << call.source << " to " << call.target
                << ", budget " << budget << '/' << call.left
                << ", best " << state.best << '/' << call.best
                << ", path " << pathMatches << ", route cost "
                << movement.accumulated_cost << '/' << call.cost << ", danger "
                << movement.unknown_18 << '/' << call.routeDanger << '\n';
    budgetDiffs += !budgetMatches;
    bestDiffs += !bestMatches;
    pathDiffs += !pathMatches;
    movementDiffs += !movementMatches;
    if (!methods.empty())
      accountExpansions(methods.at(call.method), call.tick, call.grant, budget);
    if (found && budget > 0 && budgetMatches && bestMatches && pathMatches && movementMatches) {
      int risk = 0;
      for (const auto region : path)
        risk = std::max(risk, call.danger[region]);
      candidatePaths[call.method] = {state.best, movement.unknown_18, call.danger[state.best], risk};
    }
  }
  capture.finish();
  unsigned methodChecks = 0, methodDiffs = 0;
  for (const auto &method : methods) {
    if (method.compared) {
      ++methodChecks;
      methodDiffs += method.remaining != method.expected;
    }
  }
  CandidateComparison candidates;
  if (candidateFile) {
    Capture candidateCapture(candidateFile);
    candidates = compareCandidates(candidateCapture, candidatePaths, methods);
  }
  const bool matched = compared && candidates.pathWitnesses == candidates.count &&
                       !(unmatched || refused || graphRefusals || incomplete ||
                                    budgetDiffs || bestDiffs || pathDiffs || movementDiffs ||
                                    candidates.dropped || candidates.rngDiffs ||
                                    candidates.durationDiffs || candidates.pathDiffs || methodDiffs);
  std::cout << "{\"success\":" << (matched ? "true" : "false")
            << ",\"regions\":" << regions << ",\"calls\":" << calls
            << ",\"compared\":" << compared << ",\"resets\":" << resets
            << ",\"resumed\":" << resumed << ",\"reached\":" << reached
            << ",\"unmatched\":" << unmatched << ",\"refused\":" << refused
            << ",\"graph_versions\":" << graphCount
            << ",\"graph_refusals\":" << graphRefusals << ",\"incomplete\":" << incomplete
            << ",\"budget_diffs\":" << budgetDiffs << ",\"endpoint_diffs\":" << bestDiffs
            << ",\"path_diffs\":" << pathDiffs << ",\"movement_diffs\":" << movementDiffs
            << ",\"candidates\":" << candidates.count << ",\"ordinary_candidates\":" << candidates.ordinary
            << ",\"candidate_records_dropped\":" << candidates.dropped
            << ",\"rng_diffs\":" << candidates.rngDiffs << ",\"duration_diffs\":" << candidates.durationDiffs
            << ",\"candidate_path_witnesses\":" << candidates.pathWitnesses
            << ",\"candidate_path_diffs\":" << candidates.pathDiffs
            << ",\"method_budget_checks\":" << methodChecks
            << ",\"method_budget_diffs\":" << methodDiffs << "}\n";
  return matched;
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 2 || argc > 4) {
    std::cerr << "usage: mnm-kind6-search-replay CAPTURE [CANDIDATES [METHODS]]\n";
    return 2;
  }
  try {
    Capture capture(argv[1]);
    return compare(capture, argc >= 3 ? argv[2] : nullptr, argc == 4 ? argv[3] : nullptr) ? 0 : 1;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 2;
  }
}
