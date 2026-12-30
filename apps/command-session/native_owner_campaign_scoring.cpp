#include "native_owner_group_planner_internal.hpp"
#include "../../reconstruction/creature-ai/owner_group_features.hpp"
#include "../../reconstruction/creature-ai/ownership_helpers.hpp"
#include "native_owner_sources.hpp"
#include "native_regional.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <queue>
#include <unordered_map>

namespace mnm::command_session {
namespace {

std::uint64_t brainModelFingerprint(const model::BrainInferenceModel &m) noexcept {
  std::uint64_t h = 14695981039346656037ull;
  auto mix = [&](std::uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ull;
  };
  auto mixF = [&](float f) noexcept {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    mix(bits);
  };
  mix(m.key);
  mix(m.dimension);
  mix(m.layers.size());
  for (const auto &l : m.layers) {
    mixF(l.observations);
    mixF(l.outside);
    mix(reinterpret_cast<std::uintptr_t>(l.nodes.data()));
    mix(l.nodes.size());
    mix(reinterpret_cast<std::uintptr_t>(l.matrix.data()));
    mix(l.matrix.size());
    if (!l.nodes.empty()) {
      mixF(l.nodes.front()[0]);
      mixF(l.nodes.front()[1]);
      mixF(l.nodes.back()[0]);
      mixF(l.nodes.back()[11]);
    }
    if (!l.matrix.empty()) {
      mixF(l.matrix.front());
      mixF(l.matrix[l.matrix.size() / 2]);
      mixF(l.matrix.back());
    }
  }
  return h;
}

struct CompiledBrainCacheSlot {
  static constexpr std::size_t kMaxMemoDim = 80u;
  static constexpr std::size_t kMemoLayers = 3u;
  static constexpr std::size_t kMaxBinBytes = kMaxMemoDim * kMemoLayers;
  static constexpr std::size_t kMemoWays = 4u;
  static constexpr std::size_t kMemoSets = 512u; // 2048 total entries (power of 2)
  static constexpr std::size_t kMemoSize = kMemoSets * kMemoWays;
  struct MemoEntry {
    std::uint64_t hash = 0;
    std::uint16_t binBytes = 0;
    bool valid = false;
    std::array<float, 3> probs{};
    std::array<std::uint8_t, kMaxBinBytes> eqBins{};
  };
  const model::BrainInferenceModel *ptr = nullptr;
  std::uint64_t fingerprint = 0;
  std::uint64_t age = 0;
  model::CompiledBrainInference compiled;
  std::unique_ptr<std::array<MemoEntry, kMemoSize>> memo;
};

CompiledBrainCacheSlot &cachedCompiledBrainSlot(
    const model::BrainInferenceModel &model) {
  constexpr std::size_t kSlots = 32u;
  thread_local std::array<CompiledBrainCacheSlot, kSlots> cache{};
  thread_local std::uint64_t clock = 0u;
  const std::uint64_t fp = brainModelFingerprint(model);
  std::size_t victim = 0u;
  std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
  for (std::size_t i = 0; i < kSlots; ++i) {
    if (cache[i].ptr == &model && cache[i].fingerprint == fp) {
      cache[i].age = ++clock;
      return cache[i];
    }
    if (cache[i].age < oldest) {
      oldest = cache[i].age;
      victim = i;
    }
  }
  auto compiled = model::compileBrainInference(model);
  auto &slot = cache[victim];
  slot.ptr = &model;
  slot.fingerprint = fp;
  slot.age = ++clock;
  slot.compiled = std::move(compiled);
  slot.memo.reset();
  return slot;
}

bool inferMemoizedCompiledBrain3(
    CompiledBrainCacheSlot &slot, const std::int32_t *features,
    std::size_t count, std::array<float, 3> &out) {
  if (!features || slot.compiled.layers.size() != CompiledBrainCacheSlot::kMemoLayers ||
      count == 0u || count > CompiledBrainCacheSlot::kMaxMemoDim ||
      count != slot.compiled.dimension) {
    return false;
  }
  if (slot.compiled.activeLayers < 2u) {
    const float uniform = float(1.L / slot.compiled.layers.size());
    out = {uniform, uniform, uniform};
    return true;
  }
  const std::size_t binBytes = count * CompiledBrainCacheSlot::kMemoLayers;
  std::array<std::uint8_t, CompiledBrainCacheSlot::kMaxBinBytes> eqBins{};
  std::array<float, CompiledBrainCacheSlot::kMaxBinBytes> layerValues{};
  // Quantize to canonical equivalence-class bins first: two feature vectors
  // that map to identical per-layer quantized float values produce bit-exact
  // identical probabilities, collapsing dozens of nearby-travel misses into
  // memo hits.
  model::quantizeCompiledBrainFeatures(
      slot.compiled, features, count, eqBins.data(), layerValues.data());
  std::uint64_t h = 14695981039346656037ull ^ binBytes;
  const std::size_t words = binBytes / 8u;
  for (std::size_t i = 0; i < words; ++i) {
    std::uint64_t word = 0;
    std::memcpy(&word, eqBins.data() + i * 8u, sizeof(word));
    h ^= word;
    h *= 1099511628211ull;
  }
  for (std::size_t i = words * 8u; i < binBytes; ++i) {
    h ^= eqBins[i];
    h *= 1099511628211ull;
  }
  // SplitMix64 avalanche so differences in upper tail bins spread across all set bits.
  h ^= h >> 30;
  h *= 0xbf58476d1ce4e5b9ull;
  h ^= h >> 27;
  h *= 0x94d049bb133111ebull;
  h ^= h >> 31;
  if (!slot.memo)
    slot.memo = std::make_unique<
        std::array<CompiledBrainCacheSlot::MemoEntry,
                   CompiledBrainCacheSlot::kMemoSize>>();
  auto &table = *slot.memo;
  const std::size_t setIdx =
      std::size_t(h) & (CompiledBrainCacheSlot::kMemoSets - 1u);
  const std::size_t base = setIdx * CompiledBrainCacheSlot::kMemoWays;
  for (std::size_t w = 0; w < CompiledBrainCacheSlot::kMemoWays; ++w) {
    const auto &e = table[base + w];
    if (e.valid && e.hash == h && e.binBytes == binBytes &&
        std::memcmp(e.eqBins.data(), eqBins.data(), binBytes) == 0) {
      out = e.probs;
      return true;
    }
  }
  const auto probs = model::inferOwnerTaskCompiledFromValues(
      slot.compiled, layerValues.data());
  if (probs.size() != 3u)
    return false;
  for (std::size_t w = CompiledBrainCacheSlot::kMemoWays - 1u; w > 0u; --w)
    table[base + w] = table[base + w - 1u];
  auto &dst = table[base];
  dst.hash = h;
  dst.binBytes = std::uint16_t(binBytes);
  dst.probs = {probs[0], probs[1], probs[2]};
  std::memcpy(dst.eqBins.data(), eqBins.data(), binBytes);
  dst.valid = true;
  out = dst.probs;
  return true;
}

std::vector<float> inferMemoizedCompiledBrain(
    const model::BrainInferenceModel &model, const std::int32_t *features,
    std::size_t count) {
  auto &slot = cachedCompiledBrainSlot(model);
  std::array<float, 3> out{};
  if (inferMemoizedCompiledBrain3(slot, features, count, out))
    return {out[0], out[1], out[2]};
  return model::inferOwnerTaskCompiled(slot.compiled, features, count);
}

unsigned chebyshevDistance(model::Cell a, model::Cell b) {
  return unsigned(std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)));
}

bool regionHasAdmittedConnection(
    const model::NavigationRegion &region,
    const reconstruction::CreatureMovementParameters &movement) {
  for (const auto &edge : region.connections) {
    if (edge.destination >= 0 && model::regionConnectionAdmitted(edge, movement))
      return true;
  }
  return false;
}

int nearestRegionForCell(
    const Continuation &c, model::Cell dest,
    const reconstruction::CreatureMovementParameters *movement = nullptr) {
  if (c.native.regions.empty())
    return -1;
  // Real Chaos.exe .nod graphs place regions on a 5x5 grid and include
  // air-only canopy/treetop nodes hovering directly above ground cells
  // (clearance[0..2] == 0). Matching lookupNavigationRegion (regional_navigation.cpp:58,
  // [-4..+5] neighborhood), prefer the nearest region within Chebyshev XY <= 5
  // that admits at least one connection for this creature's movement profile;
  // fall back to the globally nearest region so isolated air-only islands/water
  // targets still map to their air-only node and report unreachable for ground units.
  if (movement) {
    int bestAdmitted = -1;
    int bestAdmittedDist = std::numeric_limits<int>::max();
    const auto &regions = c.native.regions;
    const std::size_t startIdx =
        std::size_t(model::regionLowerBound(regions, dest.x - 5));
    for (std::size_t i = startIdx; i < regions.size(); ++i) {
      const auto &r = regions[i];
      if (r.position.x > dest.x + 5)
        break;
      if (std::abs(dest.y - r.position.y) > 5)
        continue;
      if (!regionHasAdmittedConnection(r, *movement))
        continue;
      const int d = model::regionHeuristic(dest, r.position, c.world.dimensions);
      if (d < bestAdmittedDist) {
        bestAdmittedDist = d;
        bestAdmitted = int(i);
      }
    }
    if (bestAdmitted >= 0)
      return bestAdmitted;
  }
  int best = -1;
  int bestDist = std::numeric_limits<int>::max();
  for (std::size_t i = 0; i < c.native.regions.size(); ++i) {
    const int d = model::regionHeuristic(dest, c.native.regions[i].position,
                                         c.world.dimensions);
    if (d < bestDist) {
      bestDist = d;
      best = int(i);
    }
  }
  return best;
}

reconstruction::CreatureMovementParameters memberRegionalMovement(
    const Continuation &c, const NativeCreatureProfile &p, unsigned slot) {
  const auto &a = c.world.creatures.at(slot);
  const auto &t = p.types.at(a.ai.type);
  const reconstruction::CreatureAcceptanceState state{
      int(slot + 1u),       int(a.ai.type),
      int(a.flag104),       int(a.ai.behavior),
      std::uint8_t(a.block723), std::clamp(t.width, 0, 2),
      t.height,             t.movementKind};
  return reconstruction::creature_movement_parameters(state);
}

int campaignMemberSpeed(const Continuation &c, const NativeCreatureProfile &p,
                        unsigned slot) {
  auto out = nativeOwnerPlannerActor(c, p, slot);
  if (out.speed < 100) {
    const int scaled =
        std::max(1, out.speed) * int(std::max(1u, p.defaultScalar)) / 16;
    out.speed = std::clamp(scaled, 300, 1200);
  }
  return std::max(1, out.speed);
}

struct SingleMemberRegionalProbe {
  bool usedGraph = false;
  bool reached = false;
  bool exhausted = false;
  int travel = 0;
  int pathDanger = 0;
  int startRisk = 0;
  int maxPathRisk = 0;
};

SingleMemberRegionalProbe probeMemberRegionalPathResolved(
    const Continuation &c, unsigned slot,
    const reconstruction::CreatureMovementParameters &movement, int from,
    int to, int speed, model::Cell destination, bool dangerPenalty,
    int expansionCap) {
  SingleMemberRegionalProbe out;
  const auto &regions = c.native.regions;
  const std::size_t count = regions.size();
  if (count == 0u || count > 4096u || from < 0 || to < 0)
    return out;
  const auto &member = c.world.creatures.at(slot);

  out.usedGraph = true;
  const auto riskAt = [&](int node) -> int {
    if (!c.native.regionalDanger || node < 0 || unsigned(node) >= count)
      return 0;
    return std::max(0, model::regionDanger(member, regions[unsigned(node)],
                                           c.native.regionalRiskPowers));
  };
  out.startRisk = riskAt(from);
  if (from == to) {
    out.reached = true;
    const int residualCost =
        model::regionHeuristic(member.ai.position, destination, c.world.dimensions);
    out.travel = model::ownerTaskTravelTime(std::max(0, residualCost), speed);
    out.pathDanger = riskAt(to);
    out.maxPathRisk = out.startRisk;
    return out;
  }

  const auto dims = c.world.dimensions;
  const auto destPos = regions[unsigned(to)].position;
  auto heuristic = [&](int node) -> int {
    return model::regionHeuristic(regions[unsigned(node)].position, destPos, dims);
  };

  struct OpenEntry {
    int f = 0;
    int node = -1;
    bool operator>(const OpenEntry &o) const {
      return f != o.f ? f > o.f : node > o.node;
    }
  };
  struct ProbeScratch {
    std::vector<std::uint32_t> stamp;
    std::vector<int> bestF, bestG, accCost, accDanger, parent;
    std::vector<OpenEntry> heap;
    std::uint32_t gen = 0u;
  };
  thread_local ProbeScratch scratch;
  if (scratch.stamp.size() < count) {
    scratch.stamp.assign(count, 0u);
    scratch.bestF.resize(count);
    scratch.bestG.resize(count);
    scratch.accCost.resize(count);
    scratch.accDanger.resize(count);
    scratch.parent.resize(count);
  }
  if (++scratch.gen == 0u) {
    std::fill(scratch.stamp.begin(), scratch.stamp.end(), 0u);
    scratch.gen = 1u;
  }
  const std::uint32_t curGen = scratch.gen;
  auto getBestF = [&](unsigned n) -> int {
    return scratch.stamp[n] == curGen ? scratch.bestF[n]
                                      : std::numeric_limits<int>::max();
  };
  auto &heap = scratch.heap;
  heap.clear();
  auto cmp = std::greater<OpenEntry>{};
  auto pushOpen = [&](OpenEntry e) {
    heap.push_back(e);
    std::push_heap(heap.begin(), heap.end(), cmp);
  };
  auto popOpen = [&]() {
    std::pop_heap(heap.begin(), heap.end(), cmp);
    heap.pop_back();
  };

  const int hStart = heuristic(from);
  scratch.stamp[unsigned(from)] = curGen;
  scratch.bestG[unsigned(from)] = 0;
  scratch.bestF[unsigned(from)] = hStart;
  scratch.accCost[unsigned(from)] = 0;
  scratch.accDanger[unsigned(from)] = 0;
  scratch.parent[unsigned(from)] = -1;
  pushOpen({hStart, from});

  int bestNode = from;
  int bestH = hStart;
  int remaining = std::max(1, expansionCap);
  while (!heap.empty()) {
    const auto top = heap.front();
    if (top.f >= getBestF(unsigned(to)))
      break;
    popOpen();
    if (top.f > getBestF(unsigned(top.node)))
      continue;
    if (remaining-- <= 0)
      break;
    const int curG = scratch.bestG[unsigned(top.node)];
    const int curCost = scratch.accCost[unsigned(top.node)];
    const int curDanger = scratch.accDanger[unsigned(top.node)];
    for (const auto &edge : regions[unsigned(top.node)].connections) {
      if (!model::regionConnectionAdmitted(edge, movement))
        continue;
      if (edge.destination < 0 || unsigned(edge.destination) >= count)
        continue;
      const int next = edge.destination;
      const int nodeDanger = riskAt(next);
      const std::int64_t stepCost64 =
          dangerPenalty
              ? std::int64_t(edge.cost) * (std::int64_t(nodeDanger) * 10 + 1)
              : std::int64_t(edge.cost);
      const std::int64_t nextG64 = std::int64_t(curG) + stepCost64;
      if (nextG64 >= std::numeric_limits<int>::max())
        continue;
      const int nextG = int(nextG64);
      const int nh = heuristic(next);
      const std::int64_t nextF64 = nextG64 + std::int64_t(nh);
      if (nextF64 >= std::numeric_limits<int>::max())
        continue;
      const int nextF = int(nextF64);
      if (nextF < getBestF(unsigned(next))) {
        scratch.stamp[unsigned(next)] = curGen;
        scratch.bestG[unsigned(next)] = nextG;
        scratch.bestF[unsigned(next)] = nextF;
        scratch.accCost[unsigned(next)] =
            int(std::min<std::int64_t>(std::int64_t(curCost) + edge.cost,
                                       std::numeric_limits<int>::max() - 1));
        scratch.accDanger[unsigned(next)] =
            int(std::min<std::int64_t>(std::int64_t(curDanger) + nodeDanger,
                                       1000000));
        scratch.parent[unsigned(next)] = top.node;
        pushOpen({nextF, next});
        if (nh < bestH) {
          bestH = nh;
          bestNode = next;
        }
      }
    }
  }

  if (getBestF(unsigned(to)) < std::numeric_limits<int>::max()) {
    out.reached = true;
    out.travel = model::ownerTaskTravelTime(scratch.accCost[unsigned(to)], speed);
    out.pathDanger = scratch.accDanger[unsigned(to)];
    int maxRisk = out.startRisk;
    int cur = to;
    for (std::size_t hops = 0; cur >= 0 && hops <= count; ++hops) {
      maxRisk = std::max(maxRisk, riskAt(cur));
      if (cur == from)
        break;
      cur = scratch.parent[unsigned(cur)];
    }
    out.maxPathRisk = maxRisk;
  } else if (heap.empty()) {
    out.exhausted = true;
  } else {
    // Expansion cap hit before proving unreachable: report lower-bound detour travel.
    const int estCost =
        int(std::min<std::int64_t>(std::int64_t(scratch.accCost[unsigned(bestNode)]) + bestH,
                                   std::numeric_limits<int>::max() - 1));
    out.travel = model::ownerTaskTravelTime(estCost, speed);
    out.pathDanger = scratch.accDanger[unsigned(bestNode)];
    out.maxPathRisk = std::max(out.startRisk, riskAt(bestNode));
  }
  return out;
}

SingleMemberRegionalProbe probeMemberRegionalPath(
    const Continuation &c, const NativeCreatureProfile &p, unsigned slot,
    model::Cell destination, bool dangerPenalty, int expansionCap) {
  const auto &regions = c.native.regions;
  const std::size_t count = regions.size();
  if (count == 0u || count > 4096u)
    return {};
  const auto &member = c.world.creatures.at(slot);
  const auto movement = memberRegionalMovement(c, p, slot);
  const int from =
      (member.region >= 0 && unsigned(member.region) < count)
          ? member.region
          : nearestRegionForCell(c, member.ai.position, &movement);
  const int to = nearestRegionForCell(c, destination, &movement);
  if (from < 0 || to < 0)
    return {};
  const int speed = campaignMemberSpeed(c, p, slot);
  return probeMemberRegionalPathResolved(c, slot, movement, from, to, speed,
                                         destination, dangerPenalty,
                                         expansionCap);
}

bool hasProtectedStrategicOrderForMembers(
    const Continuation &c, const std::vector<unsigned> &members) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return false;
  const auto &ws = *c.native.wizards;
  for (const auto &ord : ws.strategic.orders) {
    if (ord.complete || ws.tick >= ord.expires)
      continue;
    if (ord.kind != 7u && ord.kind != 8u && ord.kind != 10u &&
        ord.kind != 12u && ord.kind != 13u && ord.kind != 14u)
      continue;
    for (unsigned m : members) {
      if (std::find(ord.members.begin(), ord.members.end(), m) !=
          ord.members.end())
        return true;
    }
  }
  return false;
}

model::OwnerPlannerActor campaignPlannerActor(const Continuation &c,
                                              const NativeCreatureProfile &p,
                                              unsigned slot) {
  auto out = nativeOwnerPlannerActor(c, p, slot);
  const auto &a = c.world.creatures.at(slot);
  const auto &type = p.types.at(a.ai.type);
  // Populate authentic Chaos.exe Creature/CreatureDef valuation fields:
  //   +0x88  = Intelligence (0x0040b7ec, fid=13, Brain.dat idx 5),
  //   +0x5c5 = Bravery (0x0040bb1e / 0x00504bf5, fid=27, Brain.dat idx 6),
  //   +0x5a9/+0x5ad = BurnTime/BurnDamage (0x0040bc05, fid=34),
  //   +0x84 = MagicResist/power (0x0040b55b, fid=8),
  //   +0x589 = speed in Chaos.exe fine-scalar units (~300..1000, fid=3, Brain.dat idx 7).
  if (a.intelligence >= 0)
    out.bravery = a.intelligence;
  else if (type.intelligence > 0u)
    out.bravery = int(type.intelligence);
  if (out.defense5c5 == 0 && a.ai.bravery > 0)
    out.defense5c5 = a.ai.bravery;
  if (out.factor5a9 == 0 && (type.burnTime > 0u || type.burnDamage > 0u)) {
    out.factor5a9 = int(type.burnTime);
    out.factor5ad = int(type.burnDamage);
  }
  if (out.power == 0)
    out.power = int(std::max<unsigned>(type.magicResist, 10u));
  if (out.speed < 100) {
    const int scaled =
        std::max(1, out.speed) * int(std::max(1u, p.defaultScalar)) / 16;
    out.speed = std::clamp(scaled, 300, 1200);
  }
  const bool zeroVal =
      std::all_of(out.combatValue.begin(), out.combatValue.end(),
                  [](int v) { return v == 0; });
  if (zeroVal || out.combatValue[2] == 0) {
    auto tempActor = a;
    auto tempExec = c.execution.at(slot);
    tempExec.dirtyValue = 1;
    auto valuation = p.valuation;
    if (std::none_of(valuation.configured.begin(), valuation.configured.end(),
                     [](bool v) { return v; })) {
      // Exact Chaos.exe 0x00512ea6: configured[i] is CreatureDef[i].isUndead
      // (used for anti-undead HTH/LRC valuation, NOT all 28 species).
      for (std::size_t ti = 0; ti < valuation.configured.size() && ti < p.types.size(); ++ti)
        valuation.configured[ti] = p.types[ti].isUndead;
    }
    if (c.native.wizards) {
      if (valuation.hthBonus == 0 && c.native.wizards->spellMeta.size() > 83u)
        valuation.hthBonus = std::max(0, c.native.wizards->spellMeta[83].damage);
      if (valuation.responseBonus == 0 && c.native.wizards->spellMeta.size() > 98u)
        valuation.responseBonus = std::max(0, c.native.wizards->spellMeta[98].damage);
    }
    if (valuation.factor5c5 == 0)
      valuation.factor5c5 = out.defense5c5;
    if (valuation.factor5a9 == 0)
      valuation.factor5a9 = out.factor5a9;
    if (c.native.regionalDanger) {
      valuation.factor589 = type.routeCostFactor;
      if (const auto ovIt = c.native.actorMotionOverrides.find(slot);
          ovIt != c.native.actorMotionOverrides.end() && ovIt->second.routeCostFactor > 0) {
        valuation.factor589 = ovIt->second.routeCostFactor;
      }
      valuation.factor5ad = out.factor5ad;
    }
    model::updateCreatureValue(tempActor, tempExec, valuation);
    out.combatValue = tempExec.combatValue;
  }
  return out;
}

int campaignTaskLifetime(unsigned kind,
                         const std::vector<std::int32_t> &tailFeatures) {
  int travel = 0;
  if (kind == 7u) {
    if (tailFeatures.size() > 1u)
      travel = std::max(0, tailFeatures[1]);
  } else if (kind == 8u || kind == 13u || kind == 14u) {
    if (tailFeatures.size() > 2u)
      travel = std::max(0, tailFeatures[2]);
  } else if (!tailFeatures.empty()) {
    travel = std::max(0, tailFeatures[0]);
  }
  int lifetime = travel + 200;
  switch (kind) {
  case 7u:
    // Exact 0x0043390E: travelMax + 100.0f.
    lifetime = travel + 100;
    break;
  case 8u:
    lifetime = std::max(travel, 400);
    break;
  case 10u:
    // Exact 0x00438828: travel + 100.0f.
    lifetime = travel + 100;
    break;
  case 9u:
  case 11u:
  case 13u:
    lifetime = travel + 50;
    break;
  case 12u:
    lifetime = travel + 20;
    break;
  case 14u:
    lifetime = travel + 600;
    break;
  default:
    break;
  }
  return std::clamp(lifetime, 0, std::numeric_limits<int>::max() - 1);
}

} // namespace

namespace group_planner_detail {

std::vector<float> inferCachedNativeBrainModel(
    const model::BrainInferenceModel &model, const std::int32_t *features,
    std::size_t count) {
  return inferMemoizedCompiledBrain(model, features, count);
}

NativeStrategicOrder *findActiveStrategicOrderForMembers(
    Continuation &c, const std::vector<unsigned> &members) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return nullptr;
  auto &ws = *c.native.wizards;
  for (auto &ord : ws.strategic.orders) {
    if (ord.complete || ws.tick >= ord.expires)
      continue;
    for (unsigned m : members) {
      if (std::find(ord.members.begin(), ord.members.end(), m) !=
          ord.members.end())
        return &ord;
    }
  }
  return nullptr;
}

bool hasActiveStrategicOrderForMembers(const Continuation &c,
                                       const std::vector<unsigned> &members) {
  return hasProtectedStrategicOrderForMembers(c, members);
}

// Competing WZD-weighted Kind 8 (OccupyPoP) / Kind 14 (ProtectWizard) / Kind 12
// (Retreat) score floor matching Chaos.exe unified brain0 competition (0x40edb0),
// using real Brain.dat models via scoreNativeCampaignTask when loaded.
float competingStrategicFloor(const Continuation &c,
                              const NativeCreatureProfile &p, unsigned owner,
                              const std::vector<unsigned> &members,
                              model::Cell targetPos) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled || members.empty())
    return -2.0f;
  const auto &ws = *c.native.wizards;
  const NativeWizardController *wizCtrl = nullptr;
  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &w = c.world.creatures[ctrl.actor].ai;
    if (w.active && w.health && w.owner == int(owner)) {
      wizCtrl = &ctrl;
      break;
    }
  }
  if (!wizCtrl || !wizCtrl->spellbook.enabled)
    return -2.0f;
  const auto &lead = c.world.creatures.at(members.front());
  const auto &sb = wizCtrl->spellbook;
  float bestFloor = -2.0f;

  // Kind 8: Occupy nearby unclaimed Power Point (Chaos.exe 0x434500 / 0x40edf2).
  // Matches Chaos.exe owner_campaign_candidates.cpp:198 (!actor.freeWizard):
  // a wizard standing on a PoP does not block a non-wizard creature from claiming it.
  if (sb.occupyPowerPoint > 0) {
    const int pct = std::clamp(sb.occupyPowerPoint, 0, 10000);
    for (const auto &pt : ws.strategic.powerPoints) {
      const unsigned dPop = chebyshevDistance(lead.ai.position, pt);
      if (dPop > 12u)
        continue;
      bool heldByFriendlyCreature = false;
      for (const auto &a : c.world.creatures) {
        if (!a.ai.active || !a.ai.health || a.ai.owner != int(owner) ||
            model::isWizardKind(a.ai.kind))
          continue;
        if (std::find(members.begin(), members.end(), a.ai.slot) != members.end())
          continue;
        if (a.ai.position.x == pt.x && a.ai.position.y == pt.y &&
            std::abs(a.ai.position.z - pt.z) <= 1) {
          heldByFriendlyCreature = true;
          break;
        }
      }
      if (heldByFriendlyCreature)
        continue;
      const auto metrics = probeNativeCampaignTailMetrics(
          c, p, owner, members, pt, false, 200);
      if (!metrics.reachable)
        continue;
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 8u, owner, members, pt,
          {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
           metrics.destDanger, metrics.startRisk, 0},
          pct);
      if (brainScore) {
        bestFloor = std::max(bestFloor, *brainScore);
      } else {
        const float raw = std::clamp(0.85f - 0.03f * float(dPop), 0.35f, 0.85f);
        bestFloor = std::max(
            bestFloor, model::ownerTaskValue({0.0f, 0.0f, raw}, {1.0f, 0.0f, 1.0f}, pct));
      }
    }
  }

  // Kind 14: Protect Wizard (Chaos.exe 0x43c610 / 0x40ee32).
  // Prevents a lone newly-summoned bodyguard from abandoning its wizard for a
  // distant cross-map attack when few other bodyguards are present.
  if (sb.protectWizard > 0) {
    const auto &wiz = c.world.creatures.at(wizCtrl->actor);
    const unsigned dWiz = chebyshevDistance(lead.ai.position, wiz.ai.position);
    const unsigned dTargetFromWiz = chebyshevDistance(targetPos, wiz.ai.position);
    if (dWiz <= 10u && dTargetFromWiz > 12u) {
      unsigned otherGuards = 0u;
      for (const auto &a : c.world.creatures) {
        if (!a.ai.active || !a.ai.health || a.ai.owner != int(owner) ||
            model::isWizardKind(a.ai.kind))
          continue;
        if (std::find(members.begin(), members.end(), a.ai.slot) != members.end())
          continue;
        if (chebyshevDistance(a.ai.position, wiz.ai.position) <= 10u)
          ++otherGuards;
      }
      if (otherGuards < 2u) {
        const int pct = std::clamp(sb.protectWizard, 0, 10000);
        const auto metrics = probeNativeCampaignTailMetrics(
            c, p, owner, members, wiz.ai.position, false, 120);
        const auto brainScore = scoreNativeCampaignTask(
            c, p, 14u, owner, members, wiz.ai.position,
            {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
             metrics.destDanger, metrics.startRisk, 0},
            pct);
        if (brainScore) {
          bestFloor = std::max(bestFloor, *brainScore);
        } else {
          const float raw = std::clamp(0.75f - 0.03f * float(dWiz), 0.40f, 0.75f);
          bestFloor = std::max(
              bestFloor, model::ownerTaskValue({0.0f, 0.0f, raw}, {1.0f, 0.0f, 1.0f}, pct));
        }
      }
    }
  }

  // Kind 7: Cautious Attack (Chaos.exe 0x4330c0 / 0x433cd0 / 0x40ee0a).
  // When a wizard configures CautiousAttack > 0 (e.g. Medieval152.wzd), allow
  // Kind 7 to compete fairly against aggressive Kind 6 using Brain.dat model 7.
  if (sb.cautiousAttack > 0) {
    const int pct = std::clamp(sb.cautiousAttack, 0, 10000);
    const auto metrics = probeNativeCampaignTailMetrics(
        c, p, owner, members, targetPos, false, 120);
    if (metrics.reachable) {
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 7u, owner, members, targetPos,
          {metrics.obsRadius, metrics.travel, metrics.destDanger,
           metrics.startRisk, 0},
          pct);
      if (brainScore) {
        bestFloor = std::max(bestFloor, *brainScore);
      }
    }
  }

  // Kind 10: Evade Detection (Chaos.exe 0x437ce0 / 0x438828 / 0x40ee06).
  if (sb.evadeDetection > 0) {
    bool detected = false;
    for (unsigned eOwner = 0u; eOwner < 8u; ++eOwner) {
      if (eOwner != owner && c.world.relation[owner][eOwner] == 0 &&
          lead.ai.visible[eOwner] > 0) {
        detected = true;
        break;
      }
    }
    if (detected) {
      const int pct = std::clamp(sb.evadeDetection, 0, 10000);
      const auto metrics = probeNativeCampaignTailMetrics(
          c, p, owner, members, lead.ai.position, true, 120);
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 10u, owner, members, lead.ai.position,
          {metrics.travel, metrics.destDanger, metrics.startRisk, 0}, pct);
      if (brainScore)
        bestFloor = std::max(bestFloor, *brainScore);
    }
  }

  // Kind 12: Retreat when injured (Chaos.exe 0x439e80 / 0x40ee1a).
  if (sb.retreat > 0 && lead.ai.maximumHealth > 0u) {
    const unsigned retreatPct =
        static_cast<unsigned>(std::clamp(18 + sb.retreat / 6, 20, 60));
    if (lead.ai.health * 100u < lead.ai.maximumHealth * retreatPct) {
      const int pct = std::clamp(sb.retreat, 0, 10000);
      const auto metrics = probeNativeCampaignTailMetrics(
          c, p, owner, members, lead.ai.position, true, 120);
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 12u, owner, members, lead.ai.position,
          {metrics.travel, metrics.destDanger, metrics.startRisk, 0}, pct);
      if (brainScore) {
        bestFloor = std::max(bestFloor, *brainScore);
      } else {
        bestFloor = std::max(
            bestFloor, model::ownerTaskValue({0.0f, 0.0f, 0.85f}, {1.0f, 0.0f, 1.0f}, pct));
      }
    }
  }
  return bestFloor;
}

model::OwnerTask6FeatureWorld buildNativeTaskFeatureWorld(
    const Continuation &c, const NativeCreatureProfile &p,
    unsigned observerOwner) {
  model::OwnerTask6FeatureWorld world;
  world.manaRate = 1;
  world.manaPeriod = 30;
  for (std::size_t i = 0; i < model::ownerTask6SpellCount; ++i)
    world.spells[i].weights = p.spellAiWeights[i];
  if (!c.native.wizards)
    return world;
  const auto &ws = *c.native.wizards;
  world.manaRate = ws.economy.originalRules ? int(ws.economy.manaRecovery)
                                            : int(ws.regenerationRate);
  world.manaPeriod = std::max(
      1, ws.economy.originalRules ? int(ws.economy.manaRecoveryDelay + 1u)
                                  : int(ws.regenerationPeriod));
  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &w = c.world.creatures[ctrl.actor].ai;
    if (w.owner < 0 || w.owner >= 8)
      continue;
    const bool alive = w.active && w.health != 0u;
    world.producers.push_back(
        {unsigned(w.owner), w.active, alive, alive && ctrl.producing});
  }
  for (const auto &pt : ws.strategic.powerPoints) {
    if (world.points.size() >= 15u)
      break;
    int holderOwner = -1;
    bool contested = false;
    bool seenByObserver = false;
    for (const auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health || a.ai.owner < 0 || a.ai.owner >= 8)
        continue;
      if (a.ai.position.x == pt.x && a.ai.position.y == pt.y &&
          std::abs(a.ai.position.z - pt.z) <= 1) {
        if (holderOwner < 0)
          holderOwner = a.ai.owner;
        else if (holderOwner != a.ai.owner)
          contested = true;
        if (observerOwner < 8u &&
            (a.ai.owner == int(observerOwner) || a.ai.visible[observerOwner]))
          seenByObserver = true;
      }
    }
    const int pointOwner = contested ? -1 : holderOwner;
    if (pointOwner >= 0 && pointOwner < 8) {
      world.producers.push_back({unsigned(pointOwner), true, true, true});
    }
    world.points.push_back({pointOwner, seenByObserver});
  }
  const std::size_t spellCount =
      std::min<std::size_t>(model::ownerTask6SpellCount, ws.admission.spells.size());
  for (std::size_t i = 0; i < spellCount; ++i)
    world.spells[i].cost = ws.admission.spells[i].cost;
  return world;
}

model::OwnerTask6ResourceActor buildNativeTaskResourceActor(
    const Continuation &c, unsigned slot, unsigned observerOwner) {
  model::OwnerTask6ResourceActor out;
  const auto &a = c.world.creatures.at(slot);
  out.mana.kind = a.ai.kind;
  out.mana.owner =
      (a.ai.owner >= 0 && a.ai.owner < 8) ? unsigned(a.ai.owner) : 0u;
  out.mana.inventory = a.inventory;
  out.health = int(a.ai.health);
  out.maximumHealth = int(a.ai.maximumHealth);
  out.castingBlocked = (a.block7c != 0u);
  if (!c.native.wizards)
    return out;
  const auto &ws = *c.native.wizards;
  if (slot < ws.admission.resource.size()) {
    out.mana.value = ws.admission.resource[slot];
    out.observedMana = ws.admission.resource[slot];
  }
  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor != slot)
      continue;
    out.mana.maximum = ctrl.maximumMana;
    if (out.mana.owner == observerOwner) {
      out.knownSpells = ctrl.learned;
    } else if (observerOwner < 8u) {
      const std::size_t n = std::min<std::size_t>(
          model::ownerTask6SpellCount, ws.admission.spells.size());
      for (std::size_t i = 0; i < n; ++i) {
        out.knownSpells[i] =
            ws.admission.spells[i].observed[observerOwner][out.mana.owner] != 0u;
      }
    }
    break;
  }
  return out;
}

} // namespace group_planner_detail

NativeCampaignTailMetrics probeNativeCampaignTailMetrics(
    const Continuation &c, const NativeCreatureProfile &p, unsigned owner,
    const std::vector<unsigned> &members, model::Cell destination,
    bool dangerPenalty, int expansionCap, NativeCampaignScoreCache *cache);

} // namespace mnm::command_session

namespace mnm::command_session {
namespace {
SingleMemberRegionalProbe probeMemberRegionalPathWithCache(
    const Continuation &c, const NativeCreatureProfile &p, unsigned slot,
    model::Cell destination, bool dangerPenalty, int expansionCap,
    NativeCampaignScoreCache *cache);
const std::vector<std::pair<unsigned, model::Cell>> *
cachedVisibleEnemiesForOwner(const Continuation &c, unsigned owner,
                             NativeCampaignScoreCache *cache);
} // namespace

NativeCampaignTailMetrics probeNativeCampaignTailMetrics(
    const Continuation &c, const NativeCreatureProfile &p, unsigned owner,
    const std::vector<unsigned> &members, model::Cell destination,
    bool dangerPenalty, int expansionCap, NativeCampaignScoreCache *cache) {
  NativeCampaignTailMetrics out;
  if (members.empty())
    return out;
  std::vector<unsigned> activeMembers;
  activeMembers.reserve(members.size());
  for (unsigned slot : members) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      activeMembers.push_back(slot);
    }
  }
  if (activeMembers.empty())
    return out;

  const auto &lead = c.world.creatures.at(activeMembers.front());
  const int leadSpeed = campaignMemberSpeed(c, p, lead.ai.slot);
  const int chebCost =
      model::regionHeuristic(lead.ai.position, destination, c.world.dimensions);
  const int fallbackTravel =
      model::ownerTaskTravelTime(std::max(0, chebCost), leadSpeed);

  int probedCount = 0;
  int reachedCount = 0;
  int maxTravel = 0;
  std::int64_t dangerSum = 0;
  std::int64_t startRiskSum = 0;
  int maxPathRisk = 0;
  bool anyExhaustedUnreachable = false;

  for (unsigned slot : activeMembers) {
    const auto probe = probeMemberRegionalPathWithCache(
        c, p, slot, destination, dangerPenalty, expansionCap, cache);
    if (!probe.usedGraph)
      continue;
    ++probedCount;
    if (probe.exhausted) {
      anyExhaustedUnreachable = true;
      break;
    }
    if (probe.reached)
      ++reachedCount;
    maxTravel = std::max(maxTravel, probe.travel);
    dangerSum += probe.pathDanger;
    startRiskSum += probe.startRisk;
    maxPathRisk = std::max(maxPathRisk, probe.maxPathRisk);
  }

  if (anyExhaustedUnreachable) {
    out.reachable = false;
    out.usedRegionalProbe = false;
    out.travel = fallbackTravel;
  } else if (probedCount > 0) {
    out.reachable = true;
    out.usedRegionalProbe = (reachedCount == probedCount);
    out.travel = maxTravel;
    out.destDanger = int(dangerSum / probedCount);
    out.startRisk = int(startRiskSum / probedCount);
    out.maxPathRisk = maxPathRisk;
  } else {
    out.reachable = true;
    out.usedRegionalProbe = false;
    out.travel = fallbackTravel;
    if (c.native.regionalDanger && !c.native.regions.empty()) {
      const int destReg = nearestRegionForCell(c, destination);
      if (destReg >= 0 && unsigned(destReg) < c.native.regions.size()) {
        out.destDanger = model::regionDanger(
            lead, c.native.regions[unsigned(destReg)],
            c.native.regionalRiskPowers);
      }
      if (lead.region >= 0 && unsigned(lead.region) < c.native.regions.size()) {
        out.startRisk = model::regionDanger(
            lead, c.native.regions[unsigned(lead.region)],
            c.native.regionalRiskPowers);
      }
      out.maxPathRisk = std::max(out.destDanger, out.startRisk);
    }
  }

  int nearestSq = 100;
  std::vector<model::Cell> nearEnemies;
  if (owner < 8u) {
    if (const auto *vis = cachedVisibleEnemiesForOwner(c, owner, cache)) {
      for (const auto &[slot, pos] : *vis) {
        (void)slot;
        const int dx = pos.x - destination.x;
        const int dy = pos.y - destination.y;
        const int dSq = dx * dx + dy * dy;
        if (dSq < nearestSq)
          nearestSq = dSq;
        if (dSq <= 196)
          nearEnemies.push_back(pos);
      }
    } else {
      for (const auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.owner < 0 ||
            other.ai.owner >= 8 ||
            c.world.relation[owner][unsigned(other.ai.owner)] != 0 ||
            !other.ai.visible[owner])
          continue;
        const int dx = other.ai.position.x - destination.x;
        const int dy = other.ai.position.y - destination.y;
        const int dSq = dx * dx + dy * dy;
        if (dSq < nearestSq)
          nearestSq = dSq;
        if (dSq <= 196)
          nearEnemies.push_back(other.ai.position);
      }
    }
  }
  out.nearestObsRadius = int(std::sqrt(double(nearestSq)));
  int maxSpreadSq = 0;
  for (std::size_t i = 0; i < nearEnemies.size(); ++i) {
    for (std::size_t j = i + 1; j < nearEnemies.size(); ++j) {
      const int dx = nearEnemies[i].x - nearEnemies[j].x;
      const int dy = nearEnemies[i].y - nearEnemies[j].y;
      maxSpreadSq = std::max(maxSpreadSq, dx * dx + dy * dy);
    }
  }
  out.obsRadius = int(std::sqrt(double(maxSpreadSq)));
  return out;
}

std::array<int, 67> buildNativeCampaignFeaturePrefix(
    const Continuation &c, const NativeCreatureProfile &p, unsigned owner,
    const std::vector<unsigned> &members, int lifetime,
    const std::vector<unsigned> &contextEnemySlots) {
  std::vector<model::OwnerPlannerActor> source;
  std::vector<model::OwnerTask6ResourceActor> sourceRes;
  source.reserve(members.size());
  sourceRes.reserve(members.size());
  for (unsigned slot : members) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      source.push_back(campaignPlannerActor(c, p, slot));
      if (c.native.wizards && p.hasSpellAiWeights)
        sourceRes.push_back(
            group_planner_detail::buildNativeTaskResourceActor(c, slot, owner));
      if (source.size() >= 125u)
        break;
    }
  }
  std::array<int, 67> prefix{};
  if (source.empty())
    return prefix;
  std::vector<model::OwnerPlannerActor> enemy;
  std::vector<model::OwnerTask6ResourceActor> enemyRes;
  for (unsigned slot : contextEnemySlots) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      enemy.push_back(campaignPlannerActor(c, p, slot));
      if (c.native.wizards && p.hasSpellAiWeights)
        enemyRes.push_back(
            group_planner_detail::buildNativeTaskResourceActor(c, slot, owner));
      if (enemy.size() >= 125u)
        break;
    }
  }
  if (c.native.wizards && p.hasSpellAiWeights) {
    const auto world =
        group_planner_detail::buildNativeTaskFeatureWorld(c, p, owner);
    std::vector<model::OwnerTask6FeatureActor> sourceFeat;
    sourceFeat.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i)
      sourceFeat.push_back({source[i], sourceRes[i]});
    std::vector<model::OwnerTask6FeatureActor> enemyFeat;
    enemyFeat.reserve(enemy.size());
    for (std::size_t i = 0; i < enemy.size(); ++i)
      enemyFeat.push_back({enemy[i], enemyRes[i]});
    const int clampedLife =
        std::clamp(lifetime, 0, std::numeric_limits<int>::max() - 1);
    return model::hostileTaskGroupFeaturePrefix(
        sourceFeat, enemyFeat, c.world.dimensions, clampedLife, world);
  }
  if (!enemy.empty()) {
    prefix = model::hostileTaskGroupFeatures(source, enemy, c.world.dimensions);
  } else {
    prefix = model::hostileTaskGroupFeatures(
        source, std::vector<model::OwnerPlannerActor>{source.front()},
        c.world.dimensions);
    for (unsigned i = 0; i < 67u; ++i) {
      if (model::hostileTaskFeatureIds[i] >= 59u)
        prefix[i] = 0;
    }
  }
  return prefix;
}

struct NativeCampaignScoreCache::Impl {
  bool hasWorld = false;
  model::OwnerTask6FeatureWorld world;

  bool hasVisibleEnemies = false;
  unsigned visibleEnemiesOwner = 0u;
  std::vector<std::pair<unsigned, model::Cell>> visibleEnemies;

  struct CachedMemberRegionalInfo {
    unsigned slot = 0u;
    int fromRegion = -1;
    int speed = 1;
    std::array<std::uint8_t, sizeof(reconstruction::CreatureMovementParameters)> movBytes{};
    reconstruction::CreatureMovementParameters movement{};
  };
  struct NearestRegionKey {
    int x = 0, y = 0, z = 0;
    std::array<std::uint8_t, sizeof(reconstruction::CreatureMovementParameters)> movBytes{};
    bool operator==(const NearestRegionKey &o) const noexcept {
      return x == o.x && y == o.y && z == o.z && movBytes == o.movBytes;
    }
  };
  struct NearestRegionKeyHash {
    std::size_t operator()(const NearestRegionKey &k) const noexcept {
      std::uint64_t h = 14695981039346656037ull;
      auto mix = [&](std::uint64_t v) noexcept { h ^= v; h *= 1099511628211ull; };
      mix(std::uint64_t(std::uint32_t(k.x)));
      mix(std::uint64_t(std::uint32_t(k.y)));
      mix(std::uint64_t(std::uint32_t(k.z)));
      for (std::uint8_t b : k.movBytes)
        mix(b);
      return std::size_t(h);
    }
  };
  std::vector<CachedMemberRegionalInfo> memberRegionalInfo;
  std::unordered_map<NearestRegionKey, int, NearestRegionKeyHash> nearestRegionCache;
  std::unordered_map<std::uint64_t, SingleMemberRegionalProbe> regionalProbeCache;
  std::unordered_map<unsigned, model::OwnerPlannerActor> plannerActorCache;
  std::unordered_map<std::uint64_t, model::OwnerTask6ResourceActor> resourceActorCache;

  const model::OwnerPlannerActor &getPlannerActor(
      const Continuation &c, const NativeCreatureProfile &p, unsigned slot) {
    if (const auto it = plannerActorCache.find(slot); it != plannerActorCache.end())
      return it->second;
    return plannerActorCache.emplace(slot, campaignPlannerActor(c, p, slot)).first->second;
  }

  const model::OwnerTask6ResourceActor &getResourceActor(
      const Continuation &c, unsigned slot, unsigned observerOwner) {
    const std::uint64_t key = (std::uint64_t(observerOwner) << 32) | slot;
    if (const auto it = resourceActorCache.find(key); it != resourceActorCache.end())
      return it->second;
    return resourceActorCache
        .emplace(key, group_planner_detail::buildNativeTaskResourceActor(c, slot, observerOwner))
        .first->second;
  }

  int getNearestRegion(const Continuation &c, model::Cell dest,
                       const CachedMemberRegionalInfo &info) {
    const NearestRegionKey key{dest.x, dest.y, dest.z, info.movBytes};
    if (const auto it = nearestRegionCache.find(key);
        it != nearestRegionCache.end())
      return it->second;
    const int reg = nearestRegionForCell(c, dest, &info.movement);
    nearestRegionCache.emplace(key, reg);
    return reg;
  }

  struct ScoreResultEntry {
    unsigned kind = 0u;
    unsigned owner = 0u;
    int wzdPercent = 0;
    std::vector<unsigned> members;
    std::vector<unsigned> enemies;
    std::vector<std::int32_t> tailFeatures;
    std::optional<float> value;
  };
  std::unordered_map<std::uint64_t, std::vector<ScoreResultEntry>> scoreResultCache;

  static std::uint64_t hashScoreKey(unsigned kind, unsigned owner,
                                    int wzdPercent,
                                    const std::vector<unsigned> &members,
                                    const std::vector<unsigned> &enemies,
                                    const std::vector<std::int32_t> &tail) noexcept {
    std::uint64_t h = 14695981039346656037ull;
    auto mix = [&](std::uint64_t v) noexcept {
      h ^= v;
      h *= 1099511628211ull;
    };
    mix(kind);
    mix(owner);
    mix(std::uint64_t(std::uint32_t(wzdPercent)));
    mix(members.size());
    for (unsigned m : members)
      mix(m);
    mix(enemies.size());
    for (unsigned e : enemies)
      mix(e);
    mix(tail.size());
    for (std::int32_t t : tail)
      mix(std::uint64_t(std::uint32_t(t)));
    return h;
  }

  const std::vector<std::pair<unsigned, model::Cell>> &
  getVisibleEnemies(const Continuation &c, unsigned owner) {
    if (!hasVisibleEnemies || visibleEnemiesOwner != owner) {
      visibleEnemies.clear();
      visibleEnemiesOwner = owner;
      hasVisibleEnemies = true;
      if (owner < 8u) {
        for (const auto &other : c.world.creatures) {
          if (!other.ai.active || !other.ai.health || other.ai.owner < 0 ||
              other.ai.owner >= 8 ||
              c.world.relation[owner][unsigned(other.ai.owner)] != 0 ||
              !other.ai.visible[owner])
            continue;
          visibleEnemies.emplace_back(other.ai.slot, other.ai.position);
        }
      }
    }
    return visibleEnemies;
  }

  const CachedMemberRegionalInfo &getMemberRegionalInfo(
      const Continuation &c, const NativeCreatureProfile &p, unsigned slot) {
    for (const auto &info : memberRegionalInfo) {
      if (info.slot == slot)
        return info;
    }
    const auto &regions = c.native.regions;
    const std::size_t count = regions.size();
    const auto &member = c.world.creatures.at(slot);
    CachedMemberRegionalInfo info;
    info.slot = slot;
    info.movement = memberRegionalMovement(c, p, slot);
    std::memcpy(info.movBytes.data(), &info.movement, sizeof(info.movement));
    info.fromRegion =
        (member.region >= 0 && unsigned(member.region) < count)
            ? member.region
            : nearestRegionForCell(c, member.ai.position, &info.movement);
    info.speed = campaignMemberSpeed(c, p, slot);
    memberRegionalInfo.push_back(info);
    return memberRegionalInfo.back();
  }

  struct SidePrecomputed {
    std::uint32_t baseResources = 0;
    std::uint32_t cast = 0;
    std::uint32_t blocked = 0;
    int pointIncome = 0;
    std::vector<unsigned> actorSeenPoints;
    struct SpellEntry {
      int wait = 0;
      std::array<int, model::ownerTask6SpellWeightCount> weights{};
    };
    std::vector<SpellEntry> spells;
  };

  struct PrefixEntry {
    std::vector<unsigned> members;
    std::vector<unsigned> enemies;
    bool hasSpellWeights = false;
    bool hasTargets = false;
    std::size_t sourceCount = 0;
    std::size_t targetCount = 0;
    int friendlyWizHealth = 100;
    std::array<int, 67> basePrefix{};
    SidePrecomputed friendly;
    SidePrecomputed enemy;
  };
  std::vector<PrefixEntry> entries;

  static int signedWord(std::uint32_t word) noexcept {
    constexpr int never = std::numeric_limits<int>::max();
    return word <= std::uint32_t(never) ? int(word) : -1 - int(~word);
  }

  static void precomputeActor(SidePrecomputed &out,
                              const model::OwnerTask6ResourceActor &actor,
                              unsigned peer,
                              const model::OwnerTask6FeatureWorld &w,
                              bool isEnemy) {
    const bool sameOwner = actor.mana.owner == peer;
    const int owner = int(actor.mana.owner);
    unsigned points = 0, seenPoints = 0;
    for (const auto &pt : w.points) {
      if (pt.owner == owner) {
        ++points;
        seenPoints += pt.seen;
      }
    }
    std::uint32_t availU = actor.observedMana;
    if (sameOwner) {
      availU = actor.mana.value;
      for (const auto &item : actor.mana.inventory)
        if (item.available && item.kind == 0x13u)
          availU += item.magnitude * 256u;
    }
    const int available = signedWord(availU);
    out.pointIncome = w.points.empty()
                          ? 0
                          : signedWord(unsigned(w.manaRate) * 1000u) /
                                w.manaPeriod;
    out.baseResources += unsigned(std::max(0, available) / 256);
    if (seenPoints > 0u)
      out.actorSeenPoints.push_back(seenPoints);
    out.blocked += 100u * actor.castingBlocked;
    if (!model::isWizardKind(actor.mana.kind))
      return;
    out.cast |= isEnemy || !actor.castingBlocked;
    constexpr int never = std::numeric_limits<int>::max();
    for (std::size_t i = 0; i < w.spells.size(); ++i) {
      const auto &spell = w.spells[i];
      if (!actor.knownSpells[i] ||
          std::none_of(spell.weights.begin(), spell.weights.end(),
                       [](int wt) { return wt > 0; }))
        continue;
      int waitVal = never;
      if (sameOwner) {
        waitVal = model::wizardSpellWait(actor.mana, spell.cost, 1, w.producers,
                                         w.manaRate, w.manaPeriod);
      } else {
        const int deficit = signedWord(spell.cost * 256u - actor.observedMana);
        if (deficit <= 0) {
          waitVal = 0;
        } else {
          const int income = signedWord(points * unsigned(w.manaRate) * 256u);
          if (income > 0 && spell.cost <= actor.mana.maximum) {
            const int rounded =
                signedWord(unsigned(deficit) + unsigned(income) - 1u);
            waitVal = signedWord(unsigned(rounded / income) *
                                 unsigned(w.manaPeriod));
          }
        }
      }
      if (waitVal != never)
        out.spells.push_back({waitVal, spell.weights});
    }
  }

  std::array<int, 67> buildPrefix(const Continuation &c,
                                  const NativeCreatureProfile &p,
                                  unsigned owner,
                                  const std::vector<unsigned> &members,
                                  int lifetime,
                                  const std::vector<unsigned> &enemySlots) {
    const bool useSpellWeights = c.native.wizards && p.hasSpellAiWeights;
    const PrefixEntry *found = nullptr;
    for (const auto &e : entries) {
      if (e.hasSpellWeights == useSpellWeights && e.members == members &&
          e.enemies == enemySlots) {
        found = &e;
        break;
      }
    }
    if (!found) {
      PrefixEntry entry;
      entry.members = members;
      entry.enemies = enemySlots;
      entry.hasSpellWeights = useSpellWeights;
      std::vector<model::OwnerPlannerActor> sourceStats;
      std::vector<model::OwnerTask6ResourceActor> sourceRes;
      sourceStats.reserve(members.size());
      sourceRes.reserve(members.size());
      for (unsigned slot : members) {
        if (slot < c.world.creatures.size() &&
            c.world.creatures[slot].ai.active &&
            c.world.creatures[slot].ai.health != 0u) {
          sourceStats.push_back(getPlannerActor(c, p, slot));
          if (useSpellWeights)
            sourceRes.push_back(getResourceActor(c, slot, owner));
          if (sourceStats.size() >= 125u)
            break;
        }
      }
      entry.sourceCount = sourceStats.size();
      if (sourceStats.empty())
        return entry.basePrefix;

      std::vector<model::OwnerPlannerActor> targetStats;
      std::vector<model::OwnerTask6ResourceActor> targetRes;
      for (unsigned slot : enemySlots) {
        if (slot < c.world.creatures.size() &&
            c.world.creatures[slot].ai.active &&
            c.world.creatures[slot].ai.health != 0u) {
          targetStats.push_back(getPlannerActor(c, p, slot));
          if (useSpellWeights)
            targetRes.push_back(getResourceActor(c, slot, owner));
          if (targetStats.size() >= 125u)
            break;
        }
      }
      entry.targetCount = targetStats.size();
      entry.hasTargets = !targetStats.empty();

      if (useSpellWeights) {
        if (!hasWorld) {
          world = group_planner_detail::buildNativeTaskFeatureWorld(c, p, owner);
          hasWorld = true;
        }
        const unsigned peer = sourceRes.front().mana.owner;
        for (std::size_t i = 0; i < sourceStats.size(); ++i) {
          if (sourceRes[i].castingBlocked) {
            for (unsigned k = 0; k < 4u; ++k)
              sourceStats[i].combatValue[k] /= 2;
          }
          precomputeActor(entry.friendly, sourceRes[i], peer, world, false);
          if (model::isWizardKind(sourceRes[i].mana.kind)) {
            if (sourceRes[i].castingBlocked) {
              entry.friendlyWizHealth = 100;
            } else {
              const int pct = signedWord(100u * unsigned(sourceRes[i].health));
              entry.friendlyWizHealth = sourceRes[i].maximumHealth > 0
                                            ? pct / sourceRes[i].maximumHealth
                                            : pct;
            }
          }
        }
        for (std::size_t i = 0; i < targetStats.size(); ++i)
          precomputeActor(entry.enemy, targetRes[i], peer, world, true);
      }

      if (!targetStats.empty()) {
        entry.basePrefix = model::hostileTaskGroupFeatures(
            sourceStats, targetStats, c.world.dimensions);
      } else {
        entry.basePrefix = model::hostileTaskGroupFeatures(
            sourceStats, std::vector<model::OwnerPlannerActor>{sourceStats.front()},
            c.world.dimensions);
        for (unsigned i = 0; i < 67u; ++i)
          if (model::hostileTaskFeatureIds[i] >= 59u)
            entry.basePrefix[i] = 0;
      }
      entries.push_back(std::move(entry));
      found = &entries.back();
    }

    std::array<int, 67> prefix = found->basePrefix;
    if (!found->hasSpellWeights || found->sourceCount == 0u)
      return prefix;

    const int clampedLife =
        std::clamp(lifetime, 0, std::numeric_limits<int>::max() - 1);
    auto evalSide = [&](const SidePrecomputed &side, std::uint32_t &resOut,
                        std::array<std::uint32_t,
                                   model::ownerTask6SpellWeightCount> &swOut) {
      resOut = side.baseResources;
      for (unsigned sp : side.actorSeenPoints) {
        const int forecast =
            signedWord(sp * unsigned(side.pointIncome) *
                       unsigned(clampedLife)) /
            1000;
        resOut += unsigned(forecast);
      }
      swOut.fill(0u);
      for (const auto &se : side.spells) {
        if (se.wait <= clampedLife) {
          for (std::size_t j = 0; j < se.weights.size(); ++j)
            if (se.weights[j] > 0)
              swOut[j] += unsigned(se.weights[j]);
        }
      }
    };

    std::uint32_t fRes = 0, eRes = 0;
    std::array<std::uint32_t, model::ownerTask6SpellWeightCount> fSw{}, eSw{};
    evalSide(found->friendly, fRes, fSw);
    if (found->hasTargets)
      evalSide(found->enemy, eRes, eSw);

    for (std::size_t i = 0; i < 67u; ++i) {
      const unsigned originalId = model::hostileTaskFeatureIds[i];
      const bool target = originalId >= 59u;
      if (target && !found->hasTargets)
        continue;
      const unsigned id = target ? originalId - 58u : originalId;
      if (id == 35u)
        prefix[i] = signedWord(target ? eRes : fRes);
      else if (id == 36u)
        prefix[i] = int(target ? found->enemy.cast : found->friendly.cast);
      else if (id >= 37u && id <= 54u)
        prefix[i] = signedWord(target ? eSw[id - 37u] : fSw[id - 37u]);
      else if (id == 57u)
        prefix[i] = signedWord(target ? found->enemy.blocked
                                      : found->friendly.blocked) /
                    int(target ? found->targetCount : found->sourceCount);
      else if (id == 58u)
        prefix[i] = found->friendlyWizHealth;
    }
    return prefix;
  }
};

NativeCampaignScoreCache::NativeCampaignScoreCache() = default;
NativeCampaignScoreCache::~NativeCampaignScoreCache() = default;
NativeCampaignScoreCache::NativeCampaignScoreCache(
    NativeCampaignScoreCache &&) noexcept = default;
NativeCampaignScoreCache &NativeCampaignScoreCache::operator=(
    NativeCampaignScoreCache &&) noexcept = default;

namespace {
SingleMemberRegionalProbe probeMemberRegionalPathWithCache(
    const Continuation &c, const NativeCreatureProfile &p, unsigned slot,
    model::Cell destination, bool dangerPenalty, int expansionCap,
    NativeCampaignScoreCache *cache) {
  if (!cache)
    return probeMemberRegionalPath(c, p, slot, destination, dangerPenalty,
                                   expansionCap);
  const auto &regions = c.native.regions;
  const std::size_t count = regions.size();
  if (count == 0u || count > 4096u)
    return {};
  if (!cache->impl)
    cache->impl = std::make_unique<NativeCampaignScoreCache::Impl>();
  auto &impl = *cache->impl;
  const auto &info = impl.getMemberRegionalInfo(c, p, slot);
  const int from = info.fromRegion;
  const int to = impl.getNearestRegion(c, destination, info);
  if (from < 0 || to < 0)
    return {};
  if (from == to) {
    return probeMemberRegionalPathResolved(c, slot, info.movement, from, to,
                                           info.speed, destination,
                                           dangerPenalty, expansionCap);
  }
  const std::uint64_t key =
      (std::uint64_t(slot & 0xFFFFu) << 48) |
      (std::uint64_t(std::uint16_t(to)) << 32) |
      (std::uint64_t(dangerPenalty ? 1u : 0u) << 31) |
      std::uint64_t(std::uint32_t(expansionCap) & 0x7FFFFFFFu);
  if (const auto it = impl.regionalProbeCache.find(key);
      it != impl.regionalProbeCache.end()) {
    return it->second;
  }
  const auto probe = probeMemberRegionalPathResolved(
      c, slot, info.movement, from, to, info.speed, destination, dangerPenalty,
      expansionCap);
  impl.regionalProbeCache.emplace(key, probe);
  return probe;
}

const std::vector<std::pair<unsigned, model::Cell>> *
cachedVisibleEnemiesForOwner(const Continuation &c, unsigned owner,
                             NativeCampaignScoreCache *cache) {
  if (!cache)
    return nullptr;
  if (!cache->impl)
    cache->impl = std::make_unique<NativeCampaignScoreCache::Impl>();
  return &cache->impl->getVisibleEnemies(c, owner);
}
} // namespace

std::optional<float> scoreNativeCampaignTask(
    const Continuation &c, const NativeCreatureProfile &p, unsigned kind,
    unsigned owner, const std::vector<unsigned> &members,
    model::Cell destination, const std::vector<std::int32_t> &tailFeatures,
    int wzdPercent, const std::vector<unsigned> &contextEnemySlots,
    NativeCampaignScoreCache *cache) {
  auto it = p.brainModels.find(kind);
  // Shipped Brain.dat stores keys {6, 8, 9, 11, 12, 13, 14}; Kind 7 (CautiousAttack)
  // shares the exact 72-feature schema (67 prefix + 5 tail) of Kind 6, and Kind 10
  // (EvadeDetection) shares the 71-feature movement/danger tail schema of Kind 12.
  if (it == p.brainModels.end() && kind == 7u)
    it = p.brainModels.find(6u);
  if (it == p.brainModels.end() && kind == 10u)
    it = p.brainModels.find(12u);
  if (it == p.brainModels.end())
    return std::nullopt;
  const auto &model = it->second;
  if (model.layers.size() < 3u || 67u + tailFeatures.size() != model.dimension)
    return std::nullopt;
  bool anyActiveMember = false;
  for (unsigned slot : members) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      anyActiveMember = true;
      break;
    }
  }
  if (!anyActiveMember)
    return std::nullopt;
  std::vector<unsigned> enemySlots = contextEnemySlots;
  if (enemySlots.empty() && owner < 8u) {
    if (const auto *vis = cachedVisibleEnemiesForOwner(c, owner, cache)) {
      for (const auto &[slot, pos] : *vis) {
        if (chebyshevDistance(pos, destination) <= 14u) {
          enemySlots.push_back(slot);
          if (enemySlots.size() >= 16u)
            break;
        }
      }
    } else {
      for (const auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.owner < 0 ||
            other.ai.owner >= 8 ||
            c.world.relation[owner][unsigned(other.ai.owner)] != 0 ||
            !other.ai.visible[owner])
          continue;
        if (chebyshevDistance(other.ai.position, destination) <= 14u) {
          enemySlots.push_back(other.ai.slot);
          if (enemySlots.size() >= 16u)
            break;
        }
      }
    }
  }
  std::uint64_t scoreKey = 0u;
  if (cache) {
    if (!cache->impl)
      cache->impl = std::make_unique<NativeCampaignScoreCache::Impl>();
    scoreKey = NativeCampaignScoreCache::Impl::hashScoreKey(
        kind, owner, wzdPercent, members, enemySlots, tailFeatures);
    if (const auto sit = cache->impl->scoreResultCache.find(scoreKey);
        sit != cache->impl->scoreResultCache.end()) {
      for (const auto &entry : sit->second) {
        if (entry.kind == kind && entry.owner == owner &&
            entry.wzdPercent == wzdPercent && entry.members == members &&
            entry.enemies == enemySlots && entry.tailFeatures == tailFeatures) {
          return entry.value;
        }
      }
    }
  }
  const int lifetime = campaignTaskLifetime(kind, tailFeatures);
  std::array<int, 67> prefix{};
  if (cache) {
    prefix = cache->impl->buildPrefix(c, p, owner, members, lifetime, enemySlots);
  } else {
    prefix = buildNativeCampaignFeaturePrefix(
        c, p, owner, members, lifetime, enemySlots);
  }
  std::array<std::int32_t, 128> features{};
  std::copy(prefix.begin(), prefix.end(), features.begin());
  std::copy(tailFeatures.begin(), tailFeatures.end(),
            features.begin() + std::ptrdiff_t(prefix.size()));
  auto &slot = cachedCompiledBrainSlot(model);
  std::array<float, 3> effective{};
  if (!inferMemoizedCompiledBrain3(slot, features.data(),
                                   prefix.size() + tailFeatures.size(),
                                   effective)) {
    const auto probs = model::inferOwnerTaskCompiled(
        slot.compiled, features.data(), prefix.size() + tailFeatures.size());
    effective = {probs[0], probs[1], probs[2]};
  }
  // Fallback prior smoothing only when spells.cfg AI_* weights were not loaded.
  if (!p.hasSpellAiWeights && (kind == 9u || kind == 13u) &&
      effective[0] > 0.90f && effective[2] < 0.05f) {
    const float obsSum = model.layers[0].observations +
                         model.layers[1].observations +
                         model.layers[2].observations;
    if (obsSum > 0.0f) {
      for (std::size_t i = 0; i < 3u; ++i) {
        const float prior = model.layers[i].observations / obsSum;
        effective[i] = 0.5f * effective[i] + 0.5f * prior;
      }
    }
  }
  const std::optional<float> result = model::ownerTaskValue(
      effective, {1.0f, 0.0f, 1.0f}, std::clamp(wzdPercent, 0, 10000));
  if (cache) {
    cache->impl->scoreResultCache[scoreKey].push_back(
        {kind, owner, wzdPercent, members, std::move(enemySlots), tailFeatures,
         result});
  }
  return result;
}

} // namespace mnm::command_session
