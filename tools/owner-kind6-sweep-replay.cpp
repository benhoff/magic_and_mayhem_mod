#include "../reconstruction/creature-ai/brain_inference.hpp"
#include "../reconstruction/creature-ai/owner_memory_groups.hpp"
#include "../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include "../reconstruction/creature-ai/owner_task_probe.hpp"
#include "../reconstruction/creature-ai/regional_navigation.hpp"
#include "../reconstruction/creature-ai/ownership_helpers.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>

namespace m = mnm::reconstruction::combat;
namespace {

constexpr unsigned featureCount = 72, memoryLimit = 125, nodeLimit = 251;
constexpr unsigned prepWords = 32, modelWords = 11, winnerWords = 27;
constexpr unsigned featureWords = 10 + 8 + 15 * 2 + 104 * 19 + 17 * 171 + featureCount;
constexpr unsigned missing = std::numeric_limits<std::uint32_t>::max();

void require(bool condition, const char *description) {
  if (!condition)
    throw std::runtime_error(description);
}

class Reader {
public:
  explicit Reader(const char *name) : file(name, std::ios::binary) {
    require(bool(file), "cannot open trace");
  }

  std::uint32_t word() {
    unsigned char data[4];
    require(bool(file.read(reinterpret_cast<char *>(data), sizeof(data))),
            "truncated trace");
    return std::uint32_t(data[0]) | std::uint32_t(data[1]) << 8 |
           std::uint32_t(data[2]) << 16 | std::uint32_t(data[3]) << 24;
  }

  template <std::size_t N> auto words() {
    std::array<std::uint32_t, N> result{};
    for (auto &value : result)
      value = word();
    return result;
  }

  void finish() { require(file.peek() == std::char_traits<char>::eof(), "trailing trace data"); }

private:
  std::ifstream file;
};

int signedWord(std::uint32_t word) {
  return word <= 0x7fffffffu ? int(word) : -1 - int(~word);
}

float binary32(std::uint32_t value) {
  static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == sizeof(value));
  float result;
  std::memcpy(&result, &value, sizeof(result));
  return result;
}

std::uint32_t bits(float value) {
  std::uint32_t result;
  std::memcpy(&result, &value, sizeof(result));
  return result;
}

struct Proposal {
  unsigned method, world, owner, region, lifetime, risk, score;
  m::RandomState random;
  std::array<std::uint32_t, featureCount> features;
};

std::vector<Proposal> readProposals(Reader &trace) {
  const auto header = trace.words<4>();
  require(header[0] == 0x3143364b && header[1] == 1 && header[2] <= 64,
          "invalid proposal header");
  std::vector<Proposal> rows;
  for (unsigned i = 0; i < header[2]; ++i) {
    const auto fields = trace.words<12>();
    (void)trace.words<252>();
    const auto rng = trace.words<252>();
    Proposal row{fields[0], fields[1], fields[2], fields[4], fields[6], fields[7],
                 fields[11], {}, trace.words<featureCount>()};
    row.random.left = rng[0];
    row.random.right = rng[1];
    std::copy(rng.begin() + 2, rng.end(), row.random.words.begin());
    require(fields[8] == featureCount && row.owner < 8, "invalid proposal row");
    rows.push_back(row);
  }
  trace.finish();
  return rows;
}

struct PrefixCase {
  unsigned world, planner, lifetime;
  int sourceSpeed;
  std::array<std::uint32_t, featureCount> features;
};

std::vector<PrefixCase> readPrefixes(Reader &trace) {
  const auto header = trace.words<4>();
  require(header[0] == 0x3146364b && header[1] == 1 && header[2] <= 32,
          "invalid prefix header");
  std::vector<PrefixCase> result;
  for (unsigned i = 0; i < header[2]; ++i) {
    const auto row = trace.words<featureWords>();
    constexpr unsigned sourceSpeed = 10 + 8 + 15 * 2 + 104 * 19 + 5;
    PrefixCase prefix{row[0], row[1], row[2], signedWord(row[sourceSpeed]), {}};
    std::copy(row.end() - featureCount, row.end(), prefix.features.begin());
    result.push_back(prefix);
  }
  trace.finish();
  return result;
}

using Graph = std::vector<m::NavigationRegion>;

struct SearchInputs {
  std::vector<Graph> graphs;
  std::map<unsigned, int> reachedCost;
};

SearchInputs readSearch(Reader &trace) {
  const auto header = trace.words<11>();
  require(header[0] == 0x3253364b && header[1] == 2 && header[2] > 0 &&
          header[2] <= 4096 && header[3] <= 96 && header[10] <= 8, "invalid graph header");
  std::vector<Graph> graphs(header[10], Graph(header[2]));
  for (auto &graph : graphs) {
    for (auto &region : graph) {
      const auto cell = trace.words<3>();
      require(cell[0] < header[7] && cell[1] < header[8] && cell[2] < header[9], "graph position");
      region.position = {int(cell[0]), int(cell[1]), int(cell[2])};
      region.parameter = trace.word();
      for (auto &edge : region.connections) {
        edge.cost = signedWord(trace.word());
        edge.destination = signedWord(trace.word());
        require(!edge.cost || (edge.cost > 0 && edge.destination >= 0 &&
                 unsigned(edge.destination) < graph.size()), "invalid graph edge");
        for (unsigned i = 0; i < edge.clearance.size(); i += 4) {
          auto packed = trace.word();
          for (unsigned j = 0; j < 4; ++j) {
            const unsigned byte = packed & 255;
            edge.clearance[i + j] = std::int8_t(byte < 128 ? int(byte) : int(byte) - 256);
            packed >>= 8;
          }
        }
      }
    }
  }
  SearchInputs result{std::move(graphs), {}};
  for (unsigned i = 0; i < header[3]; ++i) {
    const auto path = trace.words<20 + 256>();
    if (path[4] == path[15] && path[6] > 0)
      result.reachedCost[path[0]] = signedWord(path[17]);
    for (unsigned region = 0; region < header[2]; ++region)
      (void)trace.word();
  }
  trace.finish();
  return result;
}

struct Prepared {
  std::array<std::uint32_t, prepWords> fields;
  std::array<std::array<std::uint32_t, 9>, memoryLimit> memory;
  std::array<std::array<std::uint32_t, 9>, nodeLimit> nodes;
};

struct Result {
  unsigned admission = 0, grouping = 0, needsGeometry = 0, cached = 0, wizard = 0;
  unsigned models = 0, ordinary = 0, trained = 0, absentModels = 0;
  unsigned saves = 0, installs = 0, missingLinks = 0, differences = 0;
  unsigned rankings = 0, rankWins = 0, mixedOwners = 0;
  unsigned terminal = 0, terminalKind6 = 0, displaced = 0, terminalDropped = 0;
  void check(bool ok, const char *what, unsigned row) {
    if (!ok) {
      ++differences;
      std::cerr << what << " differs at trace row " << row << '\n';
    }
  }
};

struct NeedsGeometry {};

void comparePreparation(const Prepared &row, const std::vector<Graph> &graphs, Result &report) {
  const auto &p = row.fields;
  const auto method = p[0], owner = p[3], count = p[28], nodes = p[29];
  require(owner < 8 && p[30] < 8 && count <= memoryLimit && nodes <= nodeLimit &&
          (p[31] == missing || p[31] < graphs.size()),
          "invalid preparation row");
  const m::OwnerTask6Admission inputs{p[14] != 0, 0, false, p[8] != 0,
      p[9] == 0, p[10] != 0, p[11] != 0, p[12] != 0};
  report.check((p[13] != 0) == inputs.enabled, "kind-6 enabled", method);
  const bool isWizard = m::isWizardKind(p[4]);
  report.wizard += isWizard;
  report.mixedOwners += owner != p[30];
  const bool admitted = m::admitOwnerTask6(inputs);
  if (p[16]) {
    report.check(admitted && p[17] == p[2] + 20 + 2 * p[19], "preparation admission/deadline", method);
    ++report.admission;
  } else if (!admitted) {
    ++report.admission;
  }
  if (p[15]) {
    ++report.cached;
    return;
  }
  if (!admitted)
    return;
  const m::Extent extent{signedWord(p[5]), signedWord(p[6]), signedWord(p[7])};
  std::array<std::array<std::uint8_t, 8>, 8> allied{};
  for (unsigned i = 0; i < 8; ++i)
    allied[owner][i] = p[20 + i] != 0;
  m::OwnerKnowledge knowledge;
  for (unsigned i = 0; i < count; ++i) {
    const auto &data = row.memory[i];
    m::OwnerMemory record;
    record.memory.key = int(i);
    record.memory.observedTick = signedWord(data[1]);
    record.memory.actor.owner = signedWord(data[0]);
    record.memory.actor.position = {signedWord(data[2]), signedWord(data[3]), signedWord(data[4])};
    record.memory.actor.health = signedWord(data[5]);
    record.memory.actor.region = signedWord(data[6]);
    record.memory.actor.flag104 = data[8] != 0;
    record.planning.emplace();
    record.planning->motionB63 = signedWord(data[7]);
    knowledge.records[owner].push_back(record);
  }
  m::OwnerMemoryGroups groups;
  auto regional = [&](int from, int to, int &middle) {
    if (p[31] == missing)
      throw NeedsGeometry{};
    const auto &graph = graphs[p[31]];
    return m::regionalDangerCenter(graph, from, to, {4, 1, 1, 3, 0, 0, 0}, extent, middle);
  };
  try {
    m::buildOwnerMemoryGroups(groups, knowledge, owner, signedWord(p[2]), true, extent, allied,
                              {regional, [](m::Cell, m::Cell) -> bool { throw NeedsGeometry{}; }});
  } catch (const NeedsGeometry &) {
    ++report.needsGeometry;
    return;
  }
  const auto &root = groups.nodes.front();
  report.check(bool(p[16]) == !root.children.empty(), "prepared targets present", method);
  if (p[16]) {
    unsigned index = 0;
    auto compareNode = [&](auto &self, unsigned id, unsigned parent) -> void {
      require(index < groups.nodes.size() && index < nodeLimit, "preparation node count");
      const auto rowIndex = index++;
      const auto &native = groups.nodes[id];
      const auto &original = row.nodes[rowIndex];
      report.check(original[0] == parent && signedWord(original[1]) == native.memoryKey &&
                   (!id || (native.position.x == signedWord(original[2]) &&
                   native.position.y == signedWord(original[3]) && native.position.z == signedWord(original[4]) &&
                   native.region == signedWord(original[5]) && native.uncertaintySquared == signedWord(original[6]) &&
                   native.flag104 == int(original[7] != 0))), "prepared tree", method);
      for (auto child : native.children)
        self(self, child, rowIndex);
    };
    compareNode(compareNode, 0, missing);
    report.check(nodes == index, "prepared node count", method);
  }
  ++report.grouping;
}

m::BrainInferenceModel readModel(Reader &trace) {
  m::BrainInferenceModel model{6, featureCount, {}};
  for (unsigned i = 0; i < 3; ++i) {
    m::BrainInferenceLayer layer;
    layer.observations = binary32(trace.word());
    layer.outside = binary32(trace.word());
    layer.nodes.resize(featureCount);
    for (auto &node : layer.nodes)
      for (auto &value : node)
        value = binary32(trace.word());
    layer.matrix.resize(featureCount * featureCount);
    for (auto &weight : layer.matrix)
      weight = binary32(trace.word());
    model.layers.push_back(std::move(layer));
  }
  return model;
}

using Rank = std::array<std::uint32_t, 9 + 252>;

void compareRank(const Rank &row, const Proposal &proposal, float score, bool saved,
                 Result &report, unsigned index) {
  if (!row[0] || !row[5])
    return;
  m::OwnerTaskSelection selection;
  selection.reset = false;
  selection.weighted = row[1] != 0;
  selection.ties = row[2];
  selection.value = binary32(row[3]);
  selection.weight = binary32(row[4]);
  auto random = proposal.random;
  bool offered = false, won = false;
  const m::OwnerTaskSelectionServices services{1, true, [](unsigned) {},
      [&](unsigned, int &) -> std::optional<float> {
        if (offered)
          return {};
        offered = true;
        return score;
      }, [&](unsigned) { won = true; }, [] {}};
  int budget = 1;
  m::advanceOwnerTaskSelection(selection, budget, random, services);
  report.check(won == saved && selection.ties == row[6] && bits(selection.value) == row[7] &&
               bits(selection.weight) == row[8] && random.left == row[9] && random.right == row[10] &&
               std::equal(random.words.begin(), random.words.end(), row.begin() + 11),
               "mixed-bank offer ranking and RNG", index);
  ++report.rankings;
  report.rankWins += won;
}

void compare(Reader &sweep, const std::vector<Proposal> &proposals,
             const std::vector<PrefixCase> &prefixes, const SearchInputs &search,
             Result &report) {
  const auto header = sweep.words<10>();
  require(header[0] == 0x3157364b && (header[1] == 2 || header[1] == 3) &&
              header[2] <= 256 && header[3] <= 32 && header[4] <= 96, "invalid sweep header");
  const unsigned terminalCount = header[1] == 3 ? sweep.word() : 0;
  report.terminalDropped = header[1] == 3 ? sweep.word() : 0;
  require(terminalCount <= 512, "invalid installation trace size");
  std::vector<Prepared> prep(header[2]);
  for (auto &row : prep) {
    row.fields = sweep.words<prepWords>();
    for (auto &memory : row.memory)
      memory = sweep.words<9>();
    for (auto &node : row.nodes)
      node = sweep.words<9>();
    comparePreparation(row, search.graphs, report);
  }
  std::vector<std::array<std::uint32_t, modelWords>> models;
  std::vector<Rank> ranking;
  std::vector<float> scores;
  for (unsigned i = 0; i < header[3]; ++i) {
    const auto row = sweep.words<modelWords>();
    const auto model = readModel(sweep);
    ranking.push_back(sweep.words<9 + 252>());
    require(row[1] < prep.size() && row[3] < proposals.size() &&
                row[2] < prefixes.size() && row[2] == i &&
                (row[10] == 1 || row[10] == 2), "invalid model references");
    const auto &source = prep[row[1]];
    const auto &proposal = proposals[row[3]];
    require(row[4] < source.fields[29], "invalid proposal group");
    const auto &target = source.nodes[row[4]];
    const auto &prefix = prefixes[row[2]];
    report.check(prefix.world == proposal.world && prefix.lifetime == proposal.lifetime &&
                 prefix.planner >= source.fields[2] && prefix.planner <= source.fields[17] &&
                 prefix.features == proposal.features, "paired feature vector", i);
    report.check(proposal.method == row[0] && source.fields[3] == proposal.owner &&
                 proposal.score == row[5] && proposal.region == target[5], "paired proposal", i);
    report.check(std::uint32_t(std::sqrt(static_cast<long double>(target[6]))) == proposal.features[67],
                 "prepared target radius", i);
    const auto cost = search.reachedCost.find(proposal.method);
    report.check(cost != search.reachedCost.end() &&
                 m::ownerTaskTravelTime(cost->second, prefix.sourceSpeed) == signedWord(proposal.features[68]) &&
                 !proposal.features[71], "candidate travel and assigned-region suffix", i);
    std::vector<std::int32_t> features;
    for (auto value : proposal.features)
      features.push_back(signedWord(value));
    const auto probabilities = row[10] == 2 ? std::vector<float>(3, 1.f / 3.f)
                                             : m::inferOwnerTask(model, features);
    const auto score = m::ownerTaskValue({probabilities[0], probabilities[1], probabilities[2]},
         {binary32(row[7]), binary32(row[8]), binary32(row[9])}, signedWord(row[6]));
    if (bits(score) != row[5])
      std::cerr << "score bits " << bits(score) << " original " << row[5] << '\n';
    report.check(bits(score) == row[5], "candidate score", i);
    ++report.models;
    report.ordinary += !m::isWizardKind(source.fields[4]);
    report.absentModels += row[10] == 2;
    report.trained += row[10] == 1 && std::count_if(model.layers.begin(), model.layers.end(),
         [](const auto &layer) { return layer.observations > 0; }) >= 2;
    models.push_back(row);
    scores.push_back(score);
  }
  std::vector<bool> saved(models.size()), installed(models.size());
  for (unsigned i = 0; i < header[4]; ++i) {
    const auto row = sweep.words<winnerWords>();
    const auto features = sweep.words<featureCount>();
    require(row[0] == 1 || row[0] == 2, "invalid winner phase");
    if (row[1] == missing) {
      ++report.missingLinks;
      continue;
    }
    require(row[1] < models.size() && row[2] < prep.size() && row[6] < row[5],
            "invalid winner linkage");
    const auto &picked = models[row[1]];
    const auto &proposal = proposals[picked[3]];
    report.check(row[2] == picked[1] && row[7] == picked[4] &&
                 row[8] == proposal.risk && row[9] == proposal.lifetime && features == proposal.features,
                 "saved target/risk/duration/vector", i);
    if (row[0] == 1) {
      ++report.saves;
      saved[row[1]] = true;
      continue;
    }
    report.check(saved[row[1]] && row[11] == row[4] && row[12] == row[11] + row[9] &&
                 row[13] == prep[row[2]].fields[30] && !row[15] && !row[16] && !row[18] && !row[19] &&
                 row[24] == row[23] + 1 && row[25] == 1 && row[26] == 1 &&
                 (row[14] || row[10] == proposal.score), "installed task fields", i);
    if (row[22]) {
      const auto baseline = float(static_cast<long double>(signedWord(row[20])) /
                                  (signedWord(row[21]) + 1.L));
      report.check(bits(baseline) == row[17], "installed owner baseline", i);
    }
    ++report.installs;
    installed[row[1]] = true;
  }
  for (unsigned i = 0; i < terminalCount; ++i) {
    const auto row = sweep.words<14>();
    require(row[4] > 0 && row[4] <= 64 && row[5] < row[4] &&
                (row[2] == missing || row[2] < prep.size()) &&
                (row[3] == missing || row[3] < models.size()), "invalid terminal linkage");
    report.check(row[6] == row[7] && row[10] == row[9] + 1 && row[11] == row[9] &&
                 row[12] == 1, "original installation continuation", i);
    ++report.terminal;
    if (row[6] == 6) {
      ++report.terminalKind6;
      if (row[3] == missing)
        ++report.missingLinks;
      else
        report.check(installed[row[3]] && row[13], "paired kind-6 installation", i);
    } else if (row[3] != missing) {
      report.check(saved[row[3]] && !installed[row[3]], "lost provisional save", i);
      ++report.displaced;
    }
  }
  sweep.finish();
  for (unsigned i = 0; i < models.size(); ++i)
    compareRank(ranking[i], proposals[models[i][3]], scores[i], saved[i], report, i);
  std::cout << "{\"preparations\":" << prep.size() << ",\"admissions\":" << report.admission
            << ",\"groupings\":" << report.grouping << ",\"unbound_geometry\":" << report.needsGeometry
            << ",\"cache_hits\":" << report.cached << ",\"wizard_preparations\":" << report.wizard
            << ",\"different_source_owners\":" << report.mixedOwners
            << ",\"ranking_offers\":" << report.rankings << ",\"ranking_winners\":" << report.rankWins
            << ",\"scores\":" << report.models << ",\"ordinary_scores\":" << report.ordinary
            << ",\"trained_scores\":" << report.trained << ",\"absent_models\":" << report.absentModels
            << ",\"saved\":" << report.saves << ",\"installed\":" << report.installs
            << ",\"terminal_installs\":" << report.terminal
            << ",\"terminal_kind6\":" << report.terminalKind6
            << ",\"terminal_other_after_kind6_save\":" << report.displaced
            << ",\"unrecorded_terminal\":" << report.terminalDropped
            << ",\"unlinked_winners\":" << report.missingLinks << ",\"differences\":" << report.differences
            << ",\"unrecorded_models\":" << header[6] << ",\"unrecorded_preparations\":" << header[5]
            << ",\"unrecorded_winners\":" << header[7] << "}\n";
}

} // namespace

int main(int argc, char **argv) try {
  require(argc == 5, "usage: owner-kind6-sweep-replay SWEEP PROPOSALS FEATURES SEARCH");
  Reader sweep(argv[1]), proposals(argv[2]), prefixes(argv[3]), search(argv[4]);
  Result result;
  compare(sweep, readProposals(proposals), readPrefixes(prefixes), readSearch(search), result);
  return result.differences ? 1 : 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 2;
}
