#include "../reconstruction/creature-ai/owner_task6_feature_inputs.hpp"
#include "../reconstruction/creature-ai/ownership_helpers.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace m = mnm::reconstruction::combat;
namespace {

constexpr unsigned capturedActors = 17;
constexpr unsigned capturedPoints = 15;

void require(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
}

class Trace {
public:
  explicit Trace(const char *path) : stream(path, std::ios::binary) {
    require(bool(stream), "cannot open feature trace");
  }

  std::uint32_t word() {
    unsigned char bytes[4]{};
    require(bool(stream.read(reinterpret_cast<char *>(bytes), sizeof(bytes))),
            "truncated feature trace");
    return std::uint32_t(bytes[0]) | std::uint32_t(bytes[1]) << 8 |
           std::uint32_t(bytes[2]) << 16 | std::uint32_t(bytes[3]) << 24;
  }

  int number() {
    const auto bits = word();
    return bits <= 0x7fffffffu ? int(bits) : -1 - int(~bits);
  }

  bool flag() {
    const auto value = word();
    require(value <= 1, "invalid feature flag");
    return value != 0;
  }

  void finish() {
    require(stream.peek() == std::char_traits<char>::eof(), "trailing feature trace data");
  }

private:
  std::ifstream stream;
};

struct Actor {
  m::OwnerPlannerActor planning;
  m::OwnerTask6ResourceActor resources;
};

Actor readActor(Trace &trace) {
  Actor result{};
  auto &data = result.resources;
  auto &stats = result.planning;
  data.mana.kind = trace.word();
  data.mana.owner = trace.word();
  const int x = trace.number(), y = trace.number(), z = trace.number();
  stats.position = {x, y, z};
  stats.speed = trace.number();
  stats.power = trace.number();
  stats.bravery = trace.number();
  stats.defense5c5 = trace.number();
  stats.factor5a9 = trace.number();
  stats.factor5ad = trace.number();
  stats.danger = trace.number();
  for (unsigned i = 0; i < 5; ++i)
    stats.combatValue[i] = trace.number();
  stats.flag104 = trace.flag();
  stats.physical = trace.flag();
  data.castingBlocked = trace.flag();
  data.health = trace.number();
  data.maximumHealth = trace.number();
  data.mana.value = trace.word();
  data.mana.maximum = trace.word();
  data.observedMana = trace.word();
  for (auto &item : data.mana.inventory) {
    const auto magnitude = trace.word();
    if (magnitude)
      item = {0x13, magnitude, 0, 1};
  }
  for (auto &flag : data.knownSpells)
    flag = trace.flag();
  return result;
}

struct Case {
  unsigned tick, plannerTick;
  int lifetime;
  m::Extent extent;
  unsigned actorCount;
  m::OwnerTask6FeatureWorld world;
  std::array<Actor, capturedActors> actors;
  std::array<int, 72> expected;
};

Case readCase(Trace &trace) {
  Case result{};
  result.tick = trace.word();
  result.plannerTick = trace.word();
  result.lifetime = trace.number();
  const int x = trace.number(), y = trace.number(), z = trace.number();
  result.extent = {x, y, z};
  result.actorCount = trace.word();
  result.world.manaRate = trace.number();
  result.world.manaPeriod = trace.number();
  const auto points = trace.word();
  require(result.tick && result.plannerTick && result.actorCount >= 2 &&
              result.actorCount <= capturedActors && points <= capturedPoints &&
              x > 0 && x <= 1024 && y > 0 && y <= 1024 && z > 0 && z <= 1024,
          "kind-6 feature case extent");
  for (unsigned owner = 0; owner < 8; ++owner) {
    const auto count = trace.word();
    require(count <= 125 - result.world.producers.size(), "invalid producer count");
    for (unsigned i = 0; i < count; ++i)
      result.world.producers.push_back({owner, true, true, true});
  }
  for (unsigned i = 0; i < capturedPoints; ++i) {
    const int owner = trace.number();
    const bool seen = trace.flag();
    if (i < points)
      result.world.points.push_back({owner, seen});
  }
  for (auto &spell : result.world.spells) {
    spell.cost = trace.word();
    for (auto &weight : spell.weights)
      weight = trace.number();
  }
  for (unsigned i = 0; i < capturedActors; ++i) {
    auto actor = readActor(trace);
    if (i < result.actorCount) {
      const auto p = actor.planning.position;
      require(p.x >= 0 && p.x < x && p.y >= 0 && p.y < y && p.z >= 0 && p.z < z,
              "invalid actor coordinates");
    }
    result.actors[i] = std::move(actor);
  }
  for (auto &value : result.expected)
    value = trace.number();
  require(result.lifetime >= 0, "invalid candidate lifetime");
  return result;
}

bool compare(Trace &trace) {
  require(trace.word() == 0x3146364b && trace.word() == 1, "unsupported feature trace");
  const auto cases = trace.word(), refused = trace.word();
  require(cases > 0 && cases <= 32, "invalid feature trace size");
  unsigned ordinary = 0, casts = 0, nonzeroResource = 0, waits = 0, mismatches = 0;
  for (unsigned i = 0; i < cases; ++i) {
    const auto row = readCase(trace);
    const auto &actor = row.actors[0];
    ordinary += !m::isWizardKind(actor.resources.mana.kind);
    std::vector<m::OwnerTask6FeatureActor> targets;
    for (unsigned j = 1; j < row.actorCount; ++j)
      targets.push_back({row.actors[j].planning, row.actors[j].resources});
    const auto actual = m::hostileTask6FeaturePrefix({actor.planning, actor.resources},
                                                     targets, row.extent, row.lifetime, row.world);
    bool hasResource = false, hasTargetCaster = false, hasSpellWeight = false;
    for (unsigned j = 0; j < actual.size(); ++j) {
      const auto id = m::hostileTaskFeatureIds[j];
      if (actual[j] != row.expected[j]) {
        std::cerr << "candidate " << i << " at World tick " << row.tick
                  << ", feature " << id << ", actual " << actual[j]
                  << ", original " << row.expected[j] << '\n';
        ++mismatches;
      }
      hasResource |= (id == 35 || id == 93) && row.expected[j] != 0;
      hasTargetCaster |= id == 94 && row.expected[j] != 0;
      hasSpellWeight |= ((id >= 37 && id <= 54) || (id >= 95 && id <= 112)) &&
                        row.expected[j] != 0;
    }
    nonzeroResource += hasResource;
    casts += hasTargetCaster;
    waits += hasSpellWeight;
  }
  trace.finish();
  std::cout << "{\"success\":" << (mismatches ? "false" : "true") << ",\"cases\":" << cases
            << ",\"values\":" << cases * m::hostileTaskFeatureIds.size()
            << ",\"refused\":" << refused << ",\"ordinary_sources\":" << ordinary
            << ",\"casting_targets\":" << casts << ",\"nonzero_resources\":" << nonzeroResource
            << ",\"nonzero_spell_weights\":" << waits << ",\"mismatches\":" << mismatches << "}\n";
  return mismatches == 0;
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 2) {
    std::cerr << "usage: mnm-kind6-feature-replay CAPTURE\n";
    return 2;
  }
  try {
    Trace trace(argv[1]);
    return compare(trace) ? 0 : 1;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 2;
  }
}
