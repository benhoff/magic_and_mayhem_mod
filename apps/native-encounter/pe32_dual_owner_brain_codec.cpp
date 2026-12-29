#include "pe32_dual_owner_brain.hpp"
#include "../../game/persistence/mission_checkpoint_format.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace mnm::encounter {
namespace {

namespace m = cs::model;

constexpr std::size_t kMaxDualBrainBytes = 16u * 1024u * 1024u;
constexpr std::uint32_t kMaxVecCount = 65536u;

void need(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

struct DobWriter {
  std::vector<std::uint8_t> out;

  void u8(std::uint8_t v) {
    need(out.size() < kMaxDualBrainBytes, "dual owner brain snapshot byte limit");
    out.push_back(v);
  }
  void flag(bool v) { u8(v ? 1u : 0u); }
  void i8(std::int8_t v) { u8(static_cast<std::uint8_t>(v)); }
  void u32(std::uint32_t v) {
    for (unsigned i = 0u; i < 4u; ++i)
      u8(static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu));
  }
  void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
  void u64(std::uint64_t v) {
    for (unsigned i = 0u; i < 8u; ++i)
      u8(static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu));
  }
  void f32(float v) {
    std::uint32_t bits = 0u;
    static_assert(sizeof(float) == sizeof(std::uint32_t));
    std::memcpy(&bits, &v, sizeof(bits));
    u32(bits);
  }
  void cell(const m::Cell &c) {
    i32(c.x);
    i32(c.y);
    i32(c.z);
  }
  void gridCell(const game::Pe32AiGridCell &c) {
    i32(c.x);
    i32(c.y);
    i32(c.z);
  }
  void optU32(const std::optional<unsigned> &v) {
    flag(v.has_value());
    if (v)
      u32(*v);
  }
  void optI32(const std::optional<int> &v) {
    flag(v.has_value());
    if (v)
      i32(*v);
  }
  void vecU32(const std::vector<unsigned> &v) {
    need(v.size() <= kMaxVecCount, "dual owner brain vector limit");
    u32(static_cast<std::uint32_t>(v.size()));
    for (unsigned x : v)
      u32(x);
  }
  void vecI32(const std::vector<std::int32_t> &v) {
    need(v.size() <= kMaxVecCount, "dual owner brain vector limit");
    u32(static_cast<std::uint32_t>(v.size()));
    for (std::int32_t x : v)
      i32(x);
  }
  void dequeU32(const std::deque<unsigned> &d) {
    need(d.size() <= kMaxVecCount, "dual owner brain deque limit");
    u32(static_cast<std::uint32_t>(d.size()));
    for (unsigned x : d)
      u32(x);
  }
};

struct DobReader {
  const std::vector<std::uint8_t> &in;
  std::size_t pos = 0u;

  void require(std::size_t n) const {
    need(n <= in.size() - pos, "truncated dual owner brain snapshot");
  }
  std::uint8_t u8() {
    require(1u);
    return in[pos++];
  }
  bool flag() {
    const std::uint8_t v = u8();
    need(v <= 1u, "invalid boolean in dual owner brain snapshot");
    return v != 0u;
  }
  std::int8_t i8() { return static_cast<std::int8_t>(u8()); }
  std::uint32_t u32() {
    require(4u);
    std::uint32_t v = 0u;
    for (unsigned i = 0u; i < 4u; ++i)
      v |= std::uint32_t(in[pos++]) << (8u * i);
    return v;
  }
  std::int32_t i32() {
    const std::uint32_t raw = u32();
    return static_cast<std::int32_t>(raw);
  }
  std::uint64_t u64() {
    require(8u);
    std::uint64_t v = 0u;
    for (unsigned i = 0u; i < 8u; ++i)
      v |= std::uint64_t(in[pos++]) << (8u * i);
    return v;
  }
  float f32() {
    const std::uint32_t bits = u32();
    float v = 0.0f;
    static_assert(sizeof(float) == sizeof(std::uint32_t));
    std::memcpy(&v, &bits, sizeof(v));
    return v;
  }
  m::Cell cell() {
    m::Cell c{};
    c.x = i32();
    c.y = i32();
    c.z = i32();
    return c;
  }
  game::Pe32AiGridCell gridCell() {
    game::Pe32AiGridCell c{};
    c.x = i32();
    c.y = i32();
    c.z = i32();
    return c;
  }
  std::optional<unsigned> optU32() {
    if (!flag())
      return std::nullopt;
    return u32();
  }
  std::optional<int> optI32() {
    if (!flag())
      return std::nullopt;
    return i32();
  }
  std::vector<unsigned> vecU32() {
    const std::uint32_t n = u32();
    need(n <= kMaxVecCount, "dual owner brain vector count exceeds limit");
    std::vector<unsigned> v;
    v.reserve(n);
    for (std::uint32_t i = 0u; i < n; ++i)
      v.push_back(u32());
    return v;
  }
  std::vector<std::int32_t> vecI32() {
    const std::uint32_t n = u32();
    need(n <= kMaxVecCount, "dual owner brain vector count exceeds limit");
    std::vector<std::int32_t> v;
    v.reserve(n);
    for (std::uint32_t i = 0u; i < n; ++i)
      v.push_back(i32());
    return v;
  }
  std::deque<unsigned> dequeU32() {
    const std::uint32_t n = u32();
    need(n <= kMaxVecCount, "dual owner brain deque count exceeds limit");
    std::deque<unsigned> d;
    for (std::uint32_t i = 0u; i < n; ++i)
      d.push_back(u32());
    return d;
  }
};

void writeRandom(DobWriter &w, const m::RandomState &r) {
  w.u32(r.left);
  w.u32(r.right);
  for (std::uint32_t word : r.words)
    w.u32(word);
}
void readRandom(DobReader &r, m::RandomState &out) {
  out.left = r.u32();
  out.right = r.u32();
  for (std::uint32_t &word : out.words)
    word = r.u32();
}

void writeMovementPayload(DobWriter &w, const reconstruction::MovementPayload &mp) {
  w.i32(mp.category);
  for (std::byte b : mp.unknown_04)
    w.u8(static_cast<std::uint8_t>(b));
}
void readMovementPayload(DobReader &r, reconstruction::MovementPayload &mp) {
  mp.category = r.i32();
  for (std::byte &b : mp.unknown_04)
    b = static_cast<std::byte>(r.u8());
}

void writeRegionalSearchState(DobWriter &w, const m::RegionalSearchState &s) {
  w.flag(s.dirty);
  w.flag(s.initialized);
  w.i32(s.start);
  w.i32(s.destination);
  w.i32(s.best);
  w.i32(s.bestHeuristic);
  need(s.open.size() <= kMaxVecCount, "regional search open limit");
  w.u32(static_cast<std::uint32_t>(s.open.size()));
  for (const auto &on : s.open) {
    w.i32(on.priority);
    w.i32(on.node);
  }
  need(s.records.size() <= kMaxVecCount, "regional search records limit");
  w.u32(static_cast<std::uint32_t>(s.records.size()));
  for (const auto &rec : s.records) {
    w.i32(rec.node);
    w.i32(rec.priority);
    w.i32(rec.predecessor);
    writeMovementPayload(w, rec.movement);
  }
}
void readRegionalSearchState(DobReader &r, m::RegionalSearchState &s) {
  s.dirty = r.flag();
  s.initialized = r.flag();
  s.start = r.i32();
  s.destination = r.i32();
  s.best = r.i32();
  s.bestHeuristic = r.i32();
  const std::uint32_t openN = r.u32();
  need(openN <= kMaxVecCount, "regional search open count exceeds limit");
  s.open.clear();
  s.open.reserve(openN);
  for (std::uint32_t i = 0u; i < openN; ++i) {
    m::RegionalOpenNode on;
    on.priority = r.i32();
    on.node = r.i32();
    s.open.push_back(on);
  }
  const std::uint32_t recN = r.u32();
  need(recN <= kMaxVecCount, "regional search records count exceeds limit");
  s.records.clear();
  s.records.reserve(recN);
  for (std::uint32_t i = 0u; i < recN; ++i) {
    m::RegionalSearchRecord rec;
    rec.node = r.i32();
    rec.priority = r.i32();
    rec.predecessor = r.i32();
    readMovementPayload(r, rec.movement);
    s.records.push_back(rec);
  }
}

void writeProbe(DobWriter &w, const m::CampaignCandidateProbe &p) {
  writeRegionalSearchState(w, p.search);
  w.i32(p.remaining);
  w.flag(p.started);
}
void readProbe(DobReader &r, m::CampaignCandidateProbe &p) {
  readRegionalSearchState(r, p.search);
  p.remaining = r.i32();
  p.started = r.flag();
}

void writeSearchState(DobWriter &w, const reconstruction::SearchState &s) {
  w.u32(s.best_node);
  w.i32(s.best_heuristic);
  w.flag(s.initialized);
  need(s.open.size() <= kMaxVecCount, "route search open limit");
  w.u32(static_cast<std::uint32_t>(s.open.size()));
  for (const auto &[prio, node] : s.open) {
    w.i32(prio);
    w.u32(node);
  }
  need(s.records.size() <= kMaxVecCount, "route search records limit");
  w.u32(static_cast<std::uint32_t>(s.records.size()));
  for (const auto &[node, rec] : s.records) {
    w.u32(node);
    w.i32(rec.priority);
    w.u32(rec.predecessor);
    writeMovementPayload(w, rec.movement);
  }
}
void readSearchState(DobReader &r, reconstruction::SearchState &s) {
  s.open.clear();
  s.records.clear();
  s.best_node = r.u32();
  s.best_heuristic = r.i32();
  s.initialized = r.flag();
  const std::uint32_t openN = r.u32();
  need(openN <= kMaxVecCount, "route search open count exceeds limit");
  s.open.reserve(openN);
  for (std::uint32_t i = 0u; i < openN; ++i) {
    const std::int32_t prio = r.i32();
    const std::uint32_t node = r.u32();
    s.open.emplace(prio, node);
  }
  const std::uint32_t recN = r.u32();
  need(recN <= kMaxVecCount, "route search records count exceeds limit");
  s.records.reserve(recN);
  for (std::uint32_t i = 0u; i < recN; ++i) {
    const std::uint32_t node = r.u32();
    reconstruction::NodeRecord rec;
    rec.priority = r.i32();
    rec.predecessor = r.u32();
    readMovementPayload(r, rec.movement);
    s.records.emplace(node, rec);
  }
}

void writeStandSearchState(DobWriter &w, const game::Pe32AiStandSearchState &s) {
  w.flag(s.initialized);
  w.gridCell(s.start);
  w.u64(s.startKey);
  w.i32(s.mapWidth);
  w.i32(s.mapHeight);
  w.i32(s.mapDepth);
  w.i32(s.maxRadiusTiles);
  w.i32(s.motionSpeed);
  w.flag(s.wrapXY);
  // Drain copy of priority_queue in exact deterministic (cost, seq) order.
  auto openCopy = s.open;
  std::vector<game::Pe32AiStandOpenNode> openNodes;
  openNodes.reserve(openCopy.size());
  while (!openCopy.empty()) {
    openNodes.push_back(openCopy.top());
    openCopy.pop();
  }
  need(openNodes.size() <= kMaxVecCount, "stand search open limit");
  w.u32(static_cast<std::uint32_t>(openNodes.size()));
  for (const auto &on : openNodes) {
    w.i32(on.cost);
    w.u64(on.seq);
    w.u64(on.key);
    w.gridCell(on.cell);
  }
  // Sort records map by key for deterministic byte-idempotent encoding.
  std::vector<std::uint64_t> recKeys;
  recKeys.reserve(s.records.size());
  for (const auto &[k, rec] : s.records) {
    (void)rec;
    recKeys.push_back(k);
  }
  std::sort(recKeys.begin(), recKeys.end());
  need(recKeys.size() <= kMaxVecCount, "stand search records limit");
  w.u32(static_cast<std::uint32_t>(recKeys.size()));
  for (std::uint64_t k : recKeys) {
    const auto &rec = s.records.at(k);
    w.u64(k);
    w.i32(rec.cost);
    w.gridCell(rec.cell);
    w.u64(rec.predecessor);
    w.flag(rec.hasPredecessor);
  }
  w.u64(s.nextSeq);
  w.flag(s.hasBest);
  w.i32(s.bestCost);
  w.u64(s.bestKey);
  w.gridCell(s.bestCell);
  w.i32(s.totalExpanded);
}
void readStandSearchState(DobReader &r, game::Pe32AiStandSearchState &s) {
  s.reset();
  s.initialized = r.flag();
  s.start = r.gridCell();
  s.startKey = r.u64();
  s.mapWidth = r.i32();
  s.mapHeight = r.i32();
  s.mapDepth = r.i32();
  s.maxRadiusTiles = r.i32();
  s.motionSpeed = r.i32();
  s.wrapXY = r.flag();
  const std::uint32_t openN = r.u32();
  need(openN <= kMaxVecCount, "stand search open count exceeds limit");
  for (std::uint32_t i = 0u; i < openN; ++i) {
    game::Pe32AiStandOpenNode on;
    on.cost = r.i32();
    on.seq = r.u64();
    on.key = r.u64();
    on.cell = r.gridCell();
    s.open.push(on);
  }
  const std::uint32_t recN = r.u32();
  need(recN <= kMaxVecCount, "stand search records count exceeds limit");
  s.records.reserve(recN);
  for (std::uint32_t i = 0u; i < recN; ++i) {
    const std::uint64_t k = r.u64();
    game::Pe32AiStandNodeRecord rec;
    rec.cost = r.i32();
    rec.cell = r.gridCell();
    rec.predecessor = r.u64();
    rec.hasPredecessor = r.flag();
    s.records.emplace(k, rec);
  }
  s.nextSeq = r.u64();
  s.hasBest = r.flag();
  s.bestCost = r.i32();
  s.bestKey = r.u64();
  s.bestCell = r.gridCell();
  s.totalExpanded = r.i32();
}

void writeTaskPrep(DobWriter &w, const m::CampaignTaskPreparation &p) {
  w.flag(p.eligible);
  w.flag(p.fresh);
  w.flag(p.hasWizard);
  w.i32(p.deadline);
  w.u32(p.cursor);
  w.u32(p.context);
}
void readTaskPrep(DobReader &r, m::CampaignTaskPreparation &p) {
  p.eligible = r.flag();
  p.fresh = r.flag();
  p.hasWizard = r.flag();
  p.deadline = r.i32();
  p.cursor = r.u32();
  p.context = r.u32();
}

void writeCellCandidate(DobWriter &w, const m::CampaignCellCandidate &c) {
  w.u32(c.cell);
  w.cell(c.position);
  w.i32(c.risk);
  w.i32(c.duration);
  w.vecI32(c.features);
}
void readCellCandidate(DobReader &r, m::CampaignCellCandidate &c) {
  c.cell = r.u32();
  c.position = r.cell();
  c.risk = r.i32();
  c.duration = r.i32();
  c.features = r.vecI32();
}

void writeEffectCandidate(DobWriter &w, const m::CampaignEffectCandidate &c) {
  w.u32(c.source);
  w.u32(c.effect);
  w.i32(c.risk);
  w.i32(c.duration);
  w.vecI32(c.features);
}
void readEffectCandidate(DobReader &r, m::CampaignEffectCandidate &c) {
  c.source = r.u32();
  c.effect = r.u32();
  c.risk = r.i32();
  c.duration = r.i32();
  c.features = r.vecI32();
}

void writeCellTask(DobWriter &w, const m::CampaignCellTask &t) {
  w.u32(t.owner);
  w.u32(t.source);
  writeTaskPrep(w, t.prepared);
  w.vecU32(t.cellOrder);
  w.i32(t.cellIndex);
  w.u32(t.observations);
  writeCellCandidate(w, t.candidate);
  writeCellCandidate(w, t.winner);
  w.u32(t.featureRegistration);
}
void readCellTask(DobReader &r, m::CampaignCellTask &t) {
  t.owner = r.u32();
  t.source = r.u32();
  readTaskPrep(r, t.prepared);
  t.cellOrder = r.vecU32();
  t.cellIndex = r.i32();
  t.observations = r.u32();
  readCellCandidate(r, t.candidate);
  readCellCandidate(r, t.winner);
  t.featureRegistration = r.u32();
}

void writeCellScan(DobWriter &w, const m::CampaignCellScan &s) {
  w.vecU32(s.members);
  w.u64(static_cast<std::uint64_t>(s.index));
  w.i32(s.region);
  w.cell(s.position);
  w.i32(s.travel);
  w.i32(s.danger);
  w.i32(s.startingRisk);
  w.i32(s.maximumRisk);
  w.f32(s.influence);
  w.flag(s.active);
  writeProbe(w, s.probe);
}
void readCellScan(DobReader &r, m::CampaignCellScan &s) {
  s.members = r.vecU32();
  s.index = static_cast<std::size_t>(r.u64());
  s.region = r.i32();
  s.position = r.cell();
  s.travel = r.i32();
  s.danger = r.i32();
  s.startingRisk = r.i32();
  s.maximumRisk = r.i32();
  s.influence = r.f32();
  s.active = r.flag();
  readProbe(r, s.probe);
}

void writeEffectTask(DobWriter &w, const m::CampaignEffectTask &t) {
  w.u32(t.owner);
  w.u32(t.source);
  writeTaskPrep(w, t.prepared);
  writeEffectCandidate(w, t.candidate);
  writeEffectCandidate(w, t.winner);
  w.u32(t.featureRegistration);
}
void readEffectTask(DobReader &r, m::CampaignEffectTask &t) {
  t.owner = r.u32();
  t.source = r.u32();
  readTaskPrep(r, t.prepared);
  readEffectCandidate(r, t.candidate);
  readEffectCandidate(r, t.winner);
  t.featureRegistration = r.u32();
}

void writeEffectScan(DobWriter &w, const m::CampaignEffectScan &s) {
  need(s.leaves.size() <= kMaxVecCount, "effect scan leaves limit");
  w.u32(static_cast<std::uint32_t>(s.leaves.size()));
  for (const auto &lf : s.leaves) {
    w.u32(lf.source);
    w.u32(lf.actor);
  }
  w.u64(static_cast<std::uint64_t>(s.index));
  w.flag(s.target.has_value());
  if (s.target) {
    w.u32(s.target->id);
    w.u32(s.target->kind);
    w.flag(s.target->active);
    w.cell(s.target->position);
    w.i32(s.target->region);
  }
  writeProbe(w, s.probe);
  w.flag(s.emitted);
}
void readEffectScan(DobReader &r, m::CampaignEffectScan &s) {
  const std::uint32_t leafN = r.u32();
  need(leafN <= kMaxVecCount, "effect scan leaves count exceeds limit");
  s.leaves.clear();
  s.leaves.reserve(leafN);
  for (std::uint32_t i = 0u; i < leafN; ++i) {
    m::CampaignCandidateLeaf lf;
    lf.source = r.u32();
    lf.actor = r.u32();
    s.leaves.push_back(lf);
  }
  s.index = static_cast<std::size_t>(r.u64());
  s.target.reset();
  if (r.flag()) {
    m::CampaignCandidateEffect eff;
    eff.id = r.u32();
    eff.kind = r.u32();
    eff.active = r.flag();
    eff.position = r.cell();
    eff.region = r.i32();
    s.target = eff;
  }
  readProbe(r, s.probe);
  s.emitted = r.flag();
}

void writeKind11Task(DobWriter &w, const m::CampaignKind11Task &t) {
  w.u32(t.owner);
  w.u32(t.source);
  writeTaskPrep(w, t.prepared);
  writeCellCandidate(w, t.candidate);
  writeCellCandidate(w, t.winner);
  w.u32(t.featureRegistration);
  w.i32(t.attempts);
  w.vecU32(t.members);
  w.u64(static_cast<std::uint64_t>(t.member));
  writeSearchState(w, t.route);
  w.i32(t.region);
  w.i32(t.grant);
  w.i32(t.travel);
  w.i32(t.danger);
  w.i32(t.destinationRisk);
  w.f32(t.influence);
  w.flag(t.resetRoute);
  w.flag(t.suspended);
}
void readKind11Task(DobReader &r, m::CampaignKind11Task &t) {
  t.owner = r.u32();
  t.source = r.u32();
  readTaskPrep(r, t.prepared);
  readCellCandidate(r, t.candidate);
  readCellCandidate(r, t.winner);
  t.featureRegistration = r.u32();
  t.attempts = r.i32();
  t.members = r.vecU32();
  t.member = static_cast<std::size_t>(r.u64());
  readSearchState(r, t.route);
  t.region = r.i32();
  t.grant = r.i32();
  t.travel = r.i32();
  t.danger = r.i32();
  t.destinationRisk = r.i32();
  t.influence = r.f32();
  t.resetRoute = r.flag();
  t.suspended = r.flag();
}

void writeDefenceCandidate(DobWriter &w, const m::CampaignDefenceCandidate &c) {
  w.i32(c.risk);
  w.i32(c.duration);
  w.vecI32(c.features);
}
void readDefenceCandidate(DobReader &r, m::CampaignDefenceCandidate &c) {
  c.risk = r.i32();
  c.duration = r.i32();
  c.features = r.vecI32();
}

void writeRetreatCandidate(DobWriter &w, const m::CampaignRetreatCandidate &c) {
  writeDefenceCandidate(w, c);
  w.cell(c.destination);
}
void readRetreatCandidate(DobReader &r, m::CampaignRetreatCandidate &c) {
  readDefenceCandidate(r, c);
  c.destination = r.cell();
}

void writeRetreatTask(DobWriter &w, const m::CampaignRetreatTask &t) {
  w.u32(t.owner);
  w.u32(t.source);
  writeTaskPrep(w, t.prepared);
  writeRetreatCandidate(w, t.candidate);
  writeRetreatCandidate(w, t.winner);
  w.u32(t.featureRegistration);
}
void readRetreatTask(DobReader &r, m::CampaignRetreatTask &t) {
  t.owner = r.u32();
  t.source = r.u32();
  readTaskPrep(r, t.prepared);
  readRetreatCandidate(r, t.candidate);
  readRetreatCandidate(r, t.winner);
  t.featureRegistration = r.u32();
}

void writeDefenceScan(DobWriter &w, const m::CampaignDefenceScan &s) {
  w.vecU32(s.members);
  w.u64(static_cast<std::uint64_t>(s.member));
  writeProbe(w, s.probe);
  w.i32(s.travel);
  w.i32(s.danger);
  w.i32(s.startRisk);
  w.i32(s.maxRisk);
  w.f32(s.influence);
  w.flag(s.emitted);
}
void readDefenceScan(DobReader &r, m::CampaignDefenceScan &s) {
  s.members = r.vecU32();
  s.member = static_cast<std::size_t>(r.u64());
  readProbe(r, s.probe);
  s.travel = r.i32();
  s.danger = r.i32();
  s.startRisk = r.i32();
  s.maxRisk = r.i32();
  s.influence = r.f32();
  s.emitted = r.flag();
}

void writeRetreatScan(DobWriter &w, const m::CampaignRetreatScan &s) {
  writeDefenceScan(w, s.group);
  for (unsigned slot : s.slots)
    w.u32(slot);
  need(s.regions.size() <= kMaxVecCount, "retreat scan regions limit");
  w.u32(static_cast<std::uint32_t>(s.regions.size()));
  for (int reg : s.regions)
    w.i32(reg);
  w.optI32(s.destination);
  w.cell(s.point);
}
void readRetreatScan(DobReader &r, m::CampaignRetreatScan &s) {
  readDefenceScan(r, s.group);
  for (unsigned &slot : s.slots)
    slot = r.u32();
  const std::uint32_t regN = r.u32();
  need(regN <= kMaxVecCount, "retreat scan regions count exceeds limit");
  s.regions.clear();
  for (std::uint32_t i = 0u; i < regN; ++i)
    s.regions.insert(r.i32());
  s.destination = r.optI32();
  s.point = r.cell();
}

void writeGuardTask(DobWriter &w, const m::CampaignGuardTask &t) {
  w.u32(t.owner);
  w.u32(t.source);
  writeTaskPrep(w, t.prepared);
  w.u32(t.commander);
  w.u32(t.observations);
  w.flag(t.allowWizardGroup);
  w.flag(t.installed);
  writeDefenceCandidate(w, t.candidate);
  writeDefenceCandidate(w, t.winner);
  w.u32(t.featureRegistration);
}
void readGuardTask(DobReader &r, m::CampaignGuardTask &t) {
  t.owner = r.u32();
  t.source = r.u32();
  readTaskPrep(r, t.prepared);
  t.commander = r.u32();
  t.observations = r.u32();
  t.allowWizardGroup = r.flag();
  t.installed = r.flag();
  readDefenceCandidate(r, t.candidate);
  readDefenceCandidate(r, t.winner);
  t.featureRegistration = r.u32();
}

void writeSummonChoice(DobWriter &w, const m::CampaignSummonChoice &c) {
  w.u32(c.spell);
  w.i32(c.wait);
}
m::CampaignSummonChoice readSummonChoice(DobReader &r) {
  m::CampaignSummonChoice c{};
  c.spell = r.u32();
  c.wait = r.i32();
  return c;
}

void writeSummonTask(DobWriter &w, const m::CampaignSummonTask &t) {
  w.optU32(t.caster);
  need(t.choices.size() <= kMaxVecCount, "summon task choices limit");
  w.u32(static_cast<std::uint32_t>(t.choices.size()));
  for (const auto &ch : t.choices)
    writeSummonChoice(w, ch);
  w.u64(static_cast<std::uint64_t>(t.cursor));
  w.u32(t.friendly);
  w.u32(t.hostile);
  w.u32(t.context);
  w.f32(t.populationScore);
  w.i32(t.deadline);
  w.flag(t.candidate.has_value());
  if (t.candidate)
    writeSummonChoice(w, *t.candidate);
  w.flag(t.winner.has_value());
  if (t.winner)
    writeSummonChoice(w, *t.winner);
  for (std::uint32_t v : t.savedOrder)
    w.u32(v);
  w.flag(t.issued);
}
void readSummonTask(DobReader &r, m::CampaignSummonTask &t) {
  t.caster = r.optU32();
  const std::uint32_t chN = r.u32();
  need(chN <= kMaxVecCount, "summon task choices count exceeds limit");
  t.choices.clear();
  t.choices.reserve(chN);
  for (std::uint32_t i = 0u; i < chN; ++i)
    t.choices.push_back(readSummonChoice(r));
  t.cursor = static_cast<std::size_t>(r.u64());
  t.friendly = r.u32();
  t.hostile = r.u32();
  t.context = r.u32();
  t.populationScore = r.f32();
  t.deadline = r.i32();
  t.candidate.reset();
  if (r.flag())
    t.candidate = readSummonChoice(r);
  t.winner.reset();
  if (r.flag())
    t.winner = readSummonChoice(r);
  for (std::uint32_t &v : t.savedOrder)
    v = r.u32();
  t.issued = r.flag();
}

void writeSummonCaster(DobWriter &w, const m::CampaignSummonCaster &c) {
  w.u32(c.owner);
  w.i32(c.occupied);
  w.i32(c.capacity);
  w.i32(c.successes);
  w.i32(c.attempts);
  w.u32(c.source);
  w.vecU32(c.spells);
}
void readSummonCaster(DobReader &r, m::CampaignSummonCaster &c) {
  c.owner = r.u32();
  c.occupied = r.i32();
  c.capacity = r.i32();
  c.successes = r.i32();
  c.attempts = r.i32();
  c.source = r.u32();
  c.spells = r.vecU32();
}

void writeCommandCandidate(DobWriter &w, const Pe32DualBrainCommandCandidate &c) {
  w.u64(static_cast<std::uint64_t>(c.eventIndex));
  w.u32(c.eventId);
  w.u32(c.actorSlot);
  w.cell(c.destination);
  w.i32(c.duration);
  w.f32(c.score);
  w.i32(c.prePause);
  w.i32(c.postPause);
  w.flag(c.deferredCompletion);
}
Pe32DualBrainCommandCandidate readCommandCandidate(DobReader &r) {
  Pe32DualBrainCommandCandidate c;
  c.eventIndex = static_cast<std::size_t>(r.u64());
  c.eventId = r.u32();
  c.actorSlot = r.u32();
  c.destination = r.cell();
  c.duration = r.i32();
  c.score = r.f32();
  c.prePause = r.i32();
  c.postPause = r.i32();
  c.deferredCompletion = r.flag();
  return c;
}

void writeScriptCastCandidate(DobWriter &w, const Pe32DualBrainScriptCastCandidate &c) {
  w.u64(static_cast<std::uint64_t>(c.eventIndex));
  w.u32(c.eventId);
  w.u32(c.casterSlot);
  w.u32(c.spellId);
  w.optU32(c.targetSlot);
  w.cell(c.aim);
  w.cell(c.stand);
  w.i32(c.travelTicks);
  w.f32(c.priority);
  w.flag(c.fundCast);
  w.flag(c.groundTarget);
}
Pe32DualBrainScriptCastCandidate readScriptCastCandidate(DobReader &r) {
  Pe32DualBrainScriptCastCandidate c;
  c.eventIndex = static_cast<std::size_t>(r.u64());
  c.eventId = r.u32();
  c.casterSlot = r.u32();
  c.spellId = r.u32();
  c.targetSlot = r.optU32();
  c.aim = r.cell();
  c.stand = r.cell();
  c.travelTicks = r.i32();
  c.priority = r.f32();
  c.fundCast = r.flag();
  c.groundTarget = r.flag();
  return c;
}

void writeBrain1SpellCandidate(DobWriter &w, const Pe32DualOwnerBrain::Brain1SpellCandidate &c) {
  w.u32(c.kind);
  w.u32(c.spellId);
  w.u32(c.caster);
  w.u32(c.target);
  w.cell(c.aim);
  w.cell(c.stand);
  w.i32(c.wait);
  w.i32(c.travelTicks);
  w.flag(c.groundAim);
  w.flag(c.usesStandSearch);
  w.flag(c.isCorpseTarget);
  w.optU32(c.effectIndex);
  w.dequeU32(c.groupTargets);
  w.flag(c.scriptCast.has_value());
  if (c.scriptCast)
    writeScriptCastCandidate(w, *c.scriptCast);
}
Pe32DualOwnerBrain::Brain1SpellCandidate readBrain1SpellCandidate(DobReader &r) {
  Pe32DualOwnerBrain::Brain1SpellCandidate c;
  c.kind = r.u32();
  c.spellId = r.u32();
  c.caster = r.u32();
  c.target = r.u32();
  c.aim = r.cell();
  c.stand = r.cell();
  c.wait = r.i32();
  c.travelTicks = r.i32();
  c.groundAim = r.flag();
  c.usesStandSearch = r.flag();
  c.isCorpseTarget = r.flag();
  c.effectIndex = r.optU32();
  c.groupTargets = r.dequeU32();
  if (r.flag())
    c.scriptCast = readScriptCastCandidate(r);
  return c;
}

void writeHostileGroupCandidate(DobWriter &w, const Pe32DualOwnerBrain::HostileGroupCandidate &c) {
  w.vecU32(c.enemies);
  w.cell(c.position);
  w.i32(c.region);
  w.i32(c.travel);
  w.i32(c.danger);
  w.i32(c.startRisk);
  w.i32(c.maxRisk);
  w.i32(c.duration);
}
Pe32DualOwnerBrain::HostileGroupCandidate readHostileGroupCandidate(DobReader &r) {
  Pe32DualOwnerBrain::HostileGroupCandidate c;
  c.enemies = r.vecU32();
  c.position = r.cell();
  c.region = r.i32();
  c.travel = r.i32();
  c.danger = r.i32();
  c.startRisk = r.i32();
  c.maxRisk = r.i32();
  c.duration = r.i32();
  return c;
}

void writeKind6ScanState(DobWriter &w, const Pe32DualOwnerBrain::Kind6ScanState &s) {
  w.flag(s.eligible);
  w.flag(s.fresh);
  w.flag(s.hasWizard);
  w.i32(s.deadline);
  w.u32(s.owner);
  w.vecU32(s.members);
  need(s.enemyGroups.size() <= kMaxVecCount, "kind6 enemyGroups limit");
  w.u32(static_cast<std::uint32_t>(s.enemyGroups.size()));
  for (const auto &g : s.enemyGroups)
    w.vecU32(g);
  w.vecI32(s.groupRegions);
  need(s.groupCenters.size() <= kMaxVecCount, "kind6 groupCenters limit");
  w.u32(static_cast<std::uint32_t>(s.groupCenters.size()));
  for (const auto &c : s.groupCenters)
    w.cell(c);
  w.vecI32(s.groupUncertainty);
  w.u64(static_cast<std::uint64_t>(s.groupIndex));
  w.u64(static_cast<std::uint64_t>(s.memberIndex));
  writeProbe(w, s.probe);
  w.i32(s.travel);
  w.i32(s.danger);
  w.i32(s.startRisk);
  w.i32(s.maxRisk);
  w.flag(s.candidate.has_value());
  if (s.candidate)
    writeHostileGroupCandidate(w, *s.candidate);
  w.flag(s.winner.has_value());
  if (s.winner)
    writeHostileGroupCandidate(w, *s.winner);
}
void readKind6ScanState(DobReader &r, Pe32DualOwnerBrain::Kind6ScanState &s) {
  s.eligible = r.flag();
  s.fresh = r.flag();
  s.hasWizard = r.flag();
  s.deadline = r.i32();
  s.owner = r.u32();
  s.members = r.vecU32();
  const std::uint32_t gN = r.u32();
  need(gN <= kMaxVecCount, "kind6 enemyGroups count exceeds limit");
  s.enemyGroups.clear();
  s.enemyGroups.reserve(gN);
  for (std::uint32_t i = 0u; i < gN; ++i)
    s.enemyGroups.push_back(r.vecU32());
  s.groupRegions = r.vecI32();
  const std::uint32_t cN = r.u32();
  need(cN <= kMaxVecCount, "kind6 groupCenters count exceeds limit");
  s.groupCenters.clear();
  s.groupCenters.reserve(cN);
  for (std::uint32_t i = 0u; i < cN; ++i)
    s.groupCenters.push_back(r.cell());
  s.groupUncertainty = r.vecI32();
  s.groupIndex = static_cast<std::size_t>(r.u64());
  s.memberIndex = static_cast<std::size_t>(r.u64());
  readProbe(r, s.probe);
  s.travel = r.i32();
  s.danger = r.i32();
  s.startRisk = r.i32();
  s.maxRisk = r.i32();
  s.candidate.reset();
  if (r.flag())
    s.candidate = readHostileGroupCandidate(r);
  s.winner.reset();
  if (r.flag())
    s.winner = readHostileGroupCandidate(r);
}

void writeKind5ScanState(DobWriter &w, const Pe32DualOwnerBrain::Kind5ScanState &s) {
  w.flag(s.eligible);
  w.flag(s.fresh);
  w.vecU32(s.members);
  w.u64(static_cast<std::uint64_t>(s.memberIndex));
  w.u64(static_cast<std::uint64_t>(s.eventCursor));
  w.i32(s.cap);
  writeProbe(w, s.probe);
  w.flag(s.candidate.has_value());
  if (s.candidate)
    writeCommandCandidate(w, *s.candidate);
  w.flag(s.winner.has_value());
  if (s.winner)
    writeCommandCandidate(w, *s.winner);
}
void readKind5ScanState(DobReader &r, Pe32DualOwnerBrain::Kind5ScanState &s) {
  s.eligible = r.flag();
  s.fresh = r.flag();
  s.members = r.vecU32();
  s.memberIndex = static_cast<std::size_t>(r.u64());
  s.eventCursor = static_cast<std::size_t>(r.u64());
  s.cap = r.i32();
  readProbe(r, s.probe);
  s.candidate.reset();
  if (r.flag())
    s.candidate = readCommandCandidate(r);
  s.winner.reset();
  if (r.flag())
    s.winner = readCommandCandidate(r);
}

void writeBrain1SpellScanState(DobWriter &w, const Pe32DualOwnerBrain::Brain1SpellScanState &s) {
  w.flag(s.eligible);
  w.u32(s.kind);
  w.u32(s.spellId);
  w.u32(s.caster);
  w.u32(s.owner);
  w.i32(s.wait);
  w.i32(s.deadline);
  w.u64(static_cast<std::uint64_t>(s.phase));
  w.u64(static_cast<std::uint64_t>(s.cursor));
  w.vecU32(s.targets);
  need(s.cells.size() <= kMaxVecCount, "brain1 scan cells limit");
  w.u32(static_cast<std::uint32_t>(s.cells.size()));
  for (const auto &c : s.cells)
    w.cell(c);
  w.vecU32(s.effectIndices);
  need(s.groups.size() <= kMaxVecCount, "brain1 scan groups limit");
  w.u32(static_cast<std::uint32_t>(s.groups.size()));
  for (const auto &g : s.groups)
    w.vecU32(g);
  need(s.clusters.size() <= kMaxVecCount, "brain1 scan clusters limit");
  w.u32(static_cast<std::uint32_t>(s.clusters.size()));
  for (const auto &cl : s.clusters) {
    w.gridCell(cl.centroid);
    w.i32(cl.spread);
    w.flag(cl.canFly);
    w.i32(cl.totalWeight);
    w.i32(cl.region);
    w.vecU32(cl.members);
  }
  need(s.scriptRequests.size() <= kMaxVecCount, "brain1 scan scriptRequests limit");
  w.u32(static_cast<std::uint32_t>(s.scriptRequests.size()));
  for (const auto &sr : s.scriptRequests)
    writeScriptCastCandidate(w, sr);
  writeStandSearchState(w, s.standState);
  w.flag(s.standActive);
  w.i32(s.standGrantRemaining);
  w.i32(s.eyeProbes);
  w.flag(s.candidate.has_value());
  if (s.candidate)
    writeBrain1SpellCandidate(w, *s.candidate);
}
void readBrain1SpellScanState(DobReader &r, Pe32DualOwnerBrain::Brain1SpellScanState &s) {
  s.eligible = r.flag();
  s.kind = r.u32();
  s.spellId = r.u32();
  s.caster = r.u32();
  s.owner = r.u32();
  s.wait = r.i32();
  s.deadline = r.i32();
  s.phase = static_cast<std::size_t>(r.u64());
  s.cursor = static_cast<std::size_t>(r.u64());
  s.targets = r.vecU32();
  const std::uint32_t cN = r.u32();
  need(cN <= kMaxVecCount, "brain1 scan cells count exceeds limit");
  s.cells.clear();
  s.cells.reserve(cN);
  for (std::uint32_t i = 0u; i < cN; ++i)
    s.cells.push_back(r.cell());
  s.effectIndices = r.vecU32();
  const std::uint32_t gN = r.u32();
  need(gN <= kMaxVecCount, "brain1 scan groups count exceeds limit");
  s.groups.clear();
  s.groups.reserve(gN);
  for (std::uint32_t i = 0u; i < gN; ++i)
    s.groups.push_back(r.vecU32());
  const std::uint32_t clN = r.u32();
  need(clN <= kMaxVecCount, "brain1 scan clusters count exceeds limit");
  s.clusters.clear();
  s.clusters.reserve(clN);
  for (std::uint32_t i = 0u; i < clN; ++i) {
    game::Pe32AiUnitCluster cl;
    cl.centroid = r.gridCell();
    cl.spread = r.i32();
    cl.canFly = r.flag();
    cl.totalWeight = r.i32();
    cl.region = r.i32();
    cl.members = r.vecU32();
    s.clusters.push_back(std::move(cl));
  }
  const std::uint32_t srN = r.u32();
  need(srN <= kMaxVecCount, "brain1 scan scriptRequests count exceeds limit");
  s.scriptRequests.clear();
  s.scriptRequests.reserve(srN);
  for (std::uint32_t i = 0u; i < srN; ++i)
    s.scriptRequests.push_back(readScriptCastCandidate(r));
  readStandSearchState(r, s.standState);
  s.standActive = r.flag();
  s.standGrantRemaining = r.i32();
  s.eyeProbes = r.i32();
  s.candidate.reset();
  if (r.flag())
    s.candidate = readBrain1SpellCandidate(r);
}

void writeObservationGroups(DobWriter &w,
                            const std::vector<Pe32DualOwnerBrain::ObservationGroupEntry> &obs) {
  need(obs.size() <= kMaxVecCount, "observation group limit");
  w.u32(static_cast<std::uint32_t>(obs.size()));
  for (const auto &e : obs) {
    w.vecU32(e.actors);
    w.cell(e.position);
    w.i32(e.uncertaintySquared);
  }
}
void readObservationGroups(DobReader &r,
                           std::vector<Pe32DualOwnerBrain::ObservationGroupEntry> &obs) {
  const std::uint32_t n = r.u32();
  need(n <= kMaxVecCount, "observation group count exceeds limit");
  obs.clear();
  obs.reserve(n);
  for (std::uint32_t i = 0u; i < n; ++i) {
    Pe32DualOwnerBrain::ObservationGroupEntry e;
    e.actors = r.vecU32();
    e.position = r.cell();
    e.uncertaintySquared = r.i32();
    obs.push_back(std::move(e));
  }
}

void writeEvaluatorBank(DobWriter &w, const Pe32DualOwnerBrain::EvaluatorBank &ev) {
  w.flag(ev.kind0.eligible);
  w.flag(ev.kind0.emitted);
  writeKind5ScanState(w, ev.kind5);
  writeKind6ScanState(w, ev.kind6);
  writeCellTask(w, ev.kind8);
  writeCellScan(w, ev.kind8Scan);
  writeObservationGroups(w, ev.kind8Obs);
  writeEffectTask(w, ev.kind9);
  writeEffectScan(w, ev.kind9Scan);
  writeKind11Task(w, ev.kind11);
  writeRetreatTask(w, ev.kind12);
  writeRetreatScan(w, ev.kind12Scan);
  writeEffectTask(w, ev.kind13);
  writeEffectScan(w, ev.kind13Scan);
  writeGuardTask(w, ev.kind14);
  writeDefenceScan(w, ev.kind14Scan);
  writeObservationGroups(w, ev.kind14Obs);
  writeSummonTask(w, ev.kind15);
  writeSummonCaster(w, ev.kind15Caster);
  w.flag(ev.brain1Winner.has_value());
  if (ev.brain1Winner)
    writeBrain1SpellCandidate(w, *ev.brain1Winner);
  w.optU32(ev.kind59.caster);
  w.u32(ev.winningKind);
  w.vecU32(ev.winningMembers);
}
void readEvaluatorBank(DobReader &r, Pe32DualOwnerBrain::EvaluatorBank &ev) {
  ev.kind0.eligible = r.flag();
  ev.kind0.emitted = r.flag();
  readKind5ScanState(r, ev.kind5);
  readKind6ScanState(r, ev.kind6);
  readCellTask(r, ev.kind8);
  readCellScan(r, ev.kind8Scan);
  readObservationGroups(r, ev.kind8Obs);
  readEffectTask(r, ev.kind9);
  readEffectScan(r, ev.kind9Scan);
  readKind11Task(r, ev.kind11);
  readRetreatTask(r, ev.kind12);
  readRetreatScan(r, ev.kind12Scan);
  readEffectTask(r, ev.kind13);
  readEffectScan(r, ev.kind13Scan);
  readGuardTask(r, ev.kind14);
  readDefenceScan(r, ev.kind14Scan);
  readObservationGroups(r, ev.kind14Obs);
  readSummonTask(r, ev.kind15);
  readSummonCaster(r, ev.kind15Caster);
  ev.brain1Winner.reset();
  if (r.flag())
    ev.brain1Winner = readBrain1SpellCandidate(r);
  ev.kind59.caster = r.optU32();
  ev.winningKind = r.u32();
  ev.winningMembers = r.vecU32();
}

void writeInstalledTask(DobWriter &w, const Pe32DualOwnerBrain::InstalledTask &t) {
  w.u32(t.serial);
  w.u32(t.root);
  w.u32(t.owner);
  w.u32(t.kind);
  w.i32(t.started);
  w.i32(t.expires);
  w.f32(t.score);
  w.f32(t.baseline);
  w.flag(t.weighted);
  w.flag(t.complete);
  w.flag(t.cellTask.has_value());
  if (t.cellTask)
    writeCellTask(w, *t.cellTask);
  w.flag(t.effectTask.has_value());
  if (t.effectTask)
    writeEffectTask(w, *t.effectTask);
  w.flag(t.kind11Task.has_value());
  if (t.kind11Task)
    writeKind11Task(w, *t.kind11Task);
  w.flag(t.retreatTask.has_value());
  if (t.retreatTask)
    writeRetreatTask(w, *t.retreatTask);
  w.flag(t.guardTask.has_value());
  if (t.guardTask)
    writeGuardTask(w, *t.guardTask);
  w.flag(t.summonTask.has_value());
  if (t.summonTask)
    writeSummonTask(w, *t.summonTask);
  w.u32(t.summonExec.ownerCursor);
  w.flag(t.brain1Spell.has_value());
  if (t.brain1Spell) {
    writeBrain1SpellCandidate(w, t.brain1Spell->plan);
    w.flag(t.brain1Spell->issued);
    w.u32(t.brain1Spell->cooldown);
    w.flag(t.brain1Spell->hasSavedOrder);
    w.u32(t.brain1Spell->savedBehavior);
    w.cell(t.brain1Spell->savedDestination);
    w.i32(t.brain1Spell->savedTarget);
  }
  w.flag(t.commandCand.has_value());
  if (t.commandCand)
    writeCommandCandidate(w, *t.commandCand);
  w.i32(t.commandDelay);
  w.i32(t.commandLastTick);
  w.flag(t.targetCell.has_value());
  if (t.targetCell)
    w.cell(*t.targetCell);
  w.optU32(t.targetActor);
  w.vecU32(t.kind6Enemies);
  w.i32(t.savedRisk);
}
Pe32DualOwnerBrain::InstalledTask readInstalledTask(DobReader &r) {
  Pe32DualOwnerBrain::InstalledTask t;
  t.serial = r.u32();
  t.root = r.u32();
  t.owner = r.u32();
  t.kind = r.u32();
  t.started = r.i32();
  t.expires = r.i32();
  t.score = r.f32();
  t.baseline = r.f32();
  t.weighted = r.flag();
  t.complete = r.flag();
  if (r.flag()) {
    m::CampaignCellTask ct;
    readCellTask(r, ct);
    t.cellTask = std::move(ct);
  }
  if (r.flag()) {
    m::CampaignEffectTask et;
    readEffectTask(r, et);
    t.effectTask = std::move(et);
  }
  if (r.flag()) {
    m::CampaignKind11Task k11;
    readKind11Task(r, k11);
    t.kind11Task = std::move(k11);
  }
  if (r.flag()) {
    m::CampaignRetreatTask rt;
    readRetreatTask(r, rt);
    t.retreatTask = std::move(rt);
  }
  if (r.flag()) {
    m::CampaignGuardTask gt;
    readGuardTask(r, gt);
    t.guardTask = std::move(gt);
  }
  if (r.flag()) {
    m::CampaignSummonTask st;
    readSummonTask(r, st);
    t.summonTask = std::move(st);
  }
  t.summonExec.ownerCursor = r.u32();
  if (r.flag()) {
    Pe32DualOwnerBrain::InstalledTask::Brain1SpellTask bt;
    bt.plan = readBrain1SpellCandidate(r);
    bt.issued = r.flag();
    bt.cooldown = r.u32();
    bt.hasSavedOrder = r.flag();
    bt.savedBehavior = r.u32();
    bt.savedDestination = r.cell();
    bt.savedTarget = r.i32();
    t.brain1Spell = std::move(bt);
  }
  if (r.flag())
    t.commandCand = readCommandCandidate(r);
  t.commandDelay = r.i32();
  t.commandLastTick = r.i32();
  if (r.flag())
    t.targetCell = r.cell();
  t.targetActor = r.optU32();
  t.kind6Enemies = r.vecU32();
  t.savedRisk = r.i32();
  return t;
}

void writeOwnerSourceStorage(DobWriter &w, const m::OwnerSourceStorage &st) {
  const auto &src = st.sources;
  need(src.graph.size() <= kMaxVecCount, "source graph limit");
  w.u32(static_cast<std::uint32_t>(src.graph.size()));
  for (const auto &n : src.graph) {
    w.optU32(n.actor);
    w.optU32(n.parent);
    w.vecU32(n.children);
    w.u32(n.activity);
    w.u32(n.roundRobin);
    for (std::uint8_t f : n.free)
      w.u8(f);
    for (unsigned p : n.position)
      w.u32(p);
    for (unsigned ne : n.nested)
      w.u32(ne);
  }
  need(src.information.size() <= kMaxVecCount, "source info limit");
  w.u32(static_cast<std::uint32_t>(src.information.size()));
  for (const auto &info : src.information) {
    w.u32(info.kind);
    w.u32(info.tag9);
    w.u8(info.hint25);
    w.optU32(info.recipient);
  }
  need(src.roots.size() <= kMaxVecCount, "source roots limit");
  w.u32(static_cast<std::uint32_t>(src.roots.size()));
  for (const auto &pair : src.roots) {
    w.optU32(pair[0]);
    w.optU32(pair[1]);
  }
  w.vecU32(src.actorFlag8e5);
  w.vecU32(src.recipientRoot);
  for (unsigned v : src.ownerFlag4)
    w.u32(v);
  for (int v : src.controllers)
    w.i32(v);
  w.i32(src.mode);
  writeRandom(w, src.random);

  w.u32(st.manager.kind);
  w.vecU32(st.manager.nodes);
  w.optU32(st.manager.excluded[0]);
  w.optU32(st.manager.excluded[1]);

  w.dequeU32(st.pending.general);
  w.dequeU32(st.pending.wizard);
  w.dequeU32(st.pending.other);
  w.vecU32(st.pendingRoots);
}
void readOwnerSourceStorage(DobReader &r, m::OwnerSourceStorage &st) {
  auto &src = st.sources;
  const std::uint32_t gN = r.u32();
  need(gN <= kMaxVecCount, "source graph count exceeds limit");
  src.graph.clear();
  src.graph.reserve(gN);
  for (std::uint32_t i = 0u; i < gN; ++i) {
    m::SourceGraphNode n;
    n.actor = r.optU32();
    n.parent = r.optU32();
    n.children = r.vecU32();
    n.activity = r.u32();
    n.roundRobin = r.u32();
    for (std::uint8_t &f : n.free)
      f = r.u8();
    for (unsigned &p : n.position)
      p = r.u32();
    for (unsigned &ne : n.nested)
      ne = r.u32();
    src.graph.push_back(std::move(n));
  }
  const std::uint32_t iN = r.u32();
  need(iN <= kMaxVecCount, "source info count exceeds limit");
  src.information.clear();
  src.information.reserve(iN);
  for (std::uint32_t i = 0u; i < iN; ++i) {
    m::SourceNodeInformation info;
    info.kind = r.u32();
    info.tag9 = r.u32();
    info.hint25 = r.u8();
    info.recipient = r.optU32();
    src.information.push_back(info);
  }
  const std::uint32_t rN = r.u32();
  need(rN <= kMaxVecCount, "source roots count exceeds limit");
  src.roots.clear();
  src.roots.reserve(rN);
  for (std::uint32_t i = 0u; i < rN; ++i) {
    std::array<std::optional<unsigned>, 2> pair;
    pair[0] = r.optU32();
    pair[1] = r.optU32();
    src.roots.push_back(pair);
  }
  src.actorFlag8e5 = r.vecU32();
  src.recipientRoot = r.vecU32();
  for (unsigned &v : src.ownerFlag4)
    v = r.u32();
  for (int &v : src.controllers)
    v = r.i32();
  src.mode = r.i32();
  readRandom(r, src.random);

  st.manager.kind = r.u32();
  st.manager.nodes = r.vecU32();
  st.manager.excluded[0] = r.optU32();
  st.manager.excluded[1] = r.optU32();

  st.pending.general = r.dequeU32();
  st.pending.wizard = r.dequeU32();
  st.pending.other = r.dequeU32();
  st.pendingRoots = r.vecU32();
}

void writeBrainInstance(DobWriter &w, const Pe32DualOwnerBrain::BrainInstance &br) {
  w.i32(br.brainId);
  w.i32(br.driver.clock);
  w.u32(br.driver.phase);
  w.optU32(br.driver.current);
  w.vecU32(br.driver.execution);
  w.flag(br.driver.skipPlanning);
  w.u32(br.driver.executionTimingMode);

  writeOwnerSourceStorage(w, br.storage);
  w.u32(br.nextSerial);

  need(br.tasks.size() <= kMaxVecCount, "brain tasks limit");
  w.u32(static_cast<std::uint32_t>(br.tasks.size()));
  for (const auto &[serial, task] : br.tasks) {
    w.u32(serial);
    writeInstalledTask(w, task);
  }

  // Deterministic sorted key order for unordered_map<unsigned, unsigned>.
  std::vector<std::pair<unsigned, unsigned>> stPairs(br.sourceTasks.begin(),
                                                     br.sourceTasks.end());
  std::sort(stPairs.begin(), stPairs.end());
  need(stPairs.size() <= kMaxVecCount, "brain sourceTasks limit");
  w.u32(static_cast<std::uint32_t>(stPairs.size()));
  for (const auto &[root, serial] : stPairs) {
    w.u32(root);
    w.u32(serial);
  }

  w.flag(br.hasDecision);
  w.u32(br.decisionRoot);
  w.flag(br.decision.reset);
  w.u32(br.decision.stage);
  w.i32(br.decision.winner);
  w.f32(br.decision.bias);
  w.f32(br.decision.winningBias);

  w.flag(br.selection.reset);
  w.flag(br.selection.weighted);
  w.u32(br.selection.evaluator);
  w.u32(br.selection.ties);
  w.i32(br.selection.selected);
  w.f32(br.selection.value);
  w.f32(br.selection.weight);

  w.vecU32(br.decisionInputs.members);
  w.vecI32(br.decisionInputs.speeds);
  w.vecU32(br.decisionInputs.otherMembers);
  w.flag(br.decisionInputs.otherTask.has_value());
  if (br.decisionInputs.otherTask) {
    const auto &ot = *br.decisionInputs.otherTask;
    w.i32(ot.started);
    w.i32(ot.expires);
    w.flag(ot.completed);
    w.flag(ot.weighted);
    w.f32(ot.value);
    w.f32(ot.baseline);
    w.i32(ot.successes);
    w.i32(ot.attempts);
  }
  w.flag(br.decisionInputs.splitFirst);
  w.flag(br.decisionInputs.weighted);

  w.vecU32(br.decisionNodesSnapshot);
  w.flag(br.hasOther);
  w.u32(br.otherRoot);
  writeBrain1SpellScanState(w, br.brain1Scan);
  writeEvaluatorBank(w, br.evaluators);
  writeEvaluatorBank(w, br.bestEvaluators);

  w.flag(br.generalRestart);
  w.u32(br.generalPhase);
  writeKind5ScanState(w, br.generalKind5);
  writeRetreatTask(w, br.generalKind12);
  writeRetreatScan(w, br.generalKind12Scan);
  writeGuardTask(w, br.generalKind14);
  writeDefenceScan(w, br.generalKind14Scan);
}
void readBrainInstance(DobReader &r, Pe32DualOwnerBrain::BrainInstance &br, int expectedId) {
  br.clear(expectedId);
  br.brainId = r.i32();
  need(br.brainId == expectedId, "dual owner brain index mismatch");
  br.driver.clock = r.i32();
  br.driver.phase = r.u32();
  br.driver.current = r.optU32();
  br.driver.execution = r.vecU32();
  br.driver.skipPlanning = r.flag();
  br.driver.executionTimingMode = r.u32();

  readOwnerSourceStorage(r, br.storage);
  br.nextSerial = r.u32();

  const std::uint32_t taskN = r.u32();
  need(taskN <= kMaxVecCount, "brain tasks count exceeds limit");
  for (std::uint32_t i = 0u; i < taskN; ++i) {
    const unsigned serial = r.u32();
    auto task = readInstalledTask(r);
    br.tasks.emplace(serial, std::move(task));
  }

  const std::uint32_t stN = r.u32();
  need(stN <= kMaxVecCount, "brain sourceTasks count exceeds limit");
  br.sourceTasks.reserve(stN);
  for (std::uint32_t i = 0u; i < stN; ++i) {
    const unsigned root = r.u32();
    const unsigned serial = r.u32();
    br.sourceTasks.emplace(root, serial);
  }

  br.hasDecision = r.flag();
  br.decisionRoot = r.u32();
  br.decision.reset = r.flag();
  br.decision.stage = r.u32();
  br.decision.winner = r.i32();
  br.decision.bias = r.f32();
  br.decision.winningBias = r.f32();

  br.selection.reset = r.flag();
  br.selection.weighted = r.flag();
  br.selection.evaluator = r.u32();
  br.selection.ties = r.u32();
  br.selection.selected = r.i32();
  br.selection.value = r.f32();
  br.selection.weight = r.f32();

  br.decisionInputs.members = r.vecU32();
  br.decisionInputs.speeds = r.vecI32();
  br.decisionInputs.otherMembers = r.vecU32();
  br.decisionInputs.otherTask.reset();
  if (r.flag()) {
    m::OwnerPreviousTask ot;
    ot.started = r.i32();
    ot.expires = r.i32();
    ot.completed = r.flag();
    ot.weighted = r.flag();
    ot.value = r.f32();
    ot.baseline = r.f32();
    ot.successes = r.i32();
    ot.attempts = r.i32();
    br.decisionInputs.otherTask = ot;
  }
  br.decisionInputs.splitFirst = r.flag();
  br.decisionInputs.weighted = r.flag();

  br.decisionNodesSnapshot = r.vecU32();
  br.hasOther = r.flag();
  br.otherRoot = r.u32();
  readBrain1SpellScanState(r, br.brain1Scan);
  readEvaluatorBank(r, br.evaluators);
  readEvaluatorBank(r, br.bestEvaluators);

  br.generalRestart = r.flag();
  br.generalPhase = r.u32();
  readKind5ScanState(r, br.generalKind5);
  readRetreatTask(r, br.generalKind12);
  readRetreatScan(r, br.generalKind12Scan);
  readGuardTask(r, br.generalKind14);
  readDefenceScan(r, br.generalKind14Scan);
}

} // namespace

std::vector<std::uint8_t> encodePe32DualOwnerBrain(const Pe32DualOwnerBrain &brain) {
  DobWriter w;
  for (std::uint8_t b : game::kDualOwnerBrainSnapshotMagic)
    w.u8(b);
  w.u32(game::kDualOwnerBrainSnapshotCurrentVersion);
  w.flag(brain.initialized);
  w.flag(brain.continuousSavSegment);
  w.vecU32(brain.seenAliveGen);
  need(brain.seenOwner.size() <= kMaxVecCount, "seenOwner limit");
  w.u32(static_cast<std::uint32_t>(brain.seenOwner.size()));
  for (std::int8_t o : brain.seenOwner)
    w.i8(o);
  need(brain.seenFlag8e5.size() <= kMaxVecCount, "seenFlag8e5 limit");
  w.u32(static_cast<std::uint32_t>(brain.seenFlag8e5.size()));
  for (std::uint8_t f : brain.seenFlag8e5)
    w.u8(f);
  writeBrainInstance(w, brain.brains[0]);
  writeBrainInstance(w, brain.brains[1]);
  return w.out;
}

void decodePe32DualOwnerBrain(const std::vector<std::uint8_t> &bytes,
                              Pe32DualOwnerBrain &out) {
  need(bytes.size() <= kMaxDualBrainBytes, "dual owner brain snapshot exceeds limit");
  DobReader r{bytes};
  for (std::uint8_t b : game::kDualOwnerBrainSnapshotMagic)
    need(r.u8() == b, "invalid dual owner brain snapshot signature");
  const std::uint32_t version = r.u32();
  need(version >= 1u && version <= game::kDualOwnerBrainSnapshotCurrentVersion,
       "unsupported dual owner brain snapshot version");

  const bool prevTrace = out.traceEnabled;
  auto *const prevCmdBridge = out.commandBridge;
  auto *const prevScriptBridge = out.scriptCastBridge;

  out.reset();
  out.traceEnabled = prevTrace;
  out.commandBridge = prevCmdBridge;
  out.scriptCastBridge = prevScriptBridge;

  out.initialized = r.flag();
  out.continuousSavSegment = r.flag();
  out.seenAliveGen = r.vecU32();
  const std::uint32_t ownN = r.u32();
  need(ownN <= kMaxVecCount, "seenOwner count exceeds limit");
  out.seenOwner.clear();
  out.seenOwner.reserve(ownN);
  for (std::uint32_t i = 0u; i < ownN; ++i)
    out.seenOwner.push_back(r.i8());
  const std::uint32_t fN = r.u32();
  need(fN <= kMaxVecCount, "seenFlag8e5 count exceeds limit");
  out.seenFlag8e5.clear();
  out.seenFlag8e5.reserve(fN);
  for (std::uint32_t i = 0u; i < fN; ++i)
    out.seenFlag8e5.push_back(r.u8());

  readBrainInstance(r, out.brains[0], 0);
  readBrainInstance(r, out.brains[1], 1);
  need(r.pos == bytes.size(), "unexpected trailing bytes in dual owner brain snapshot");
}

} // namespace mnm::encounter
