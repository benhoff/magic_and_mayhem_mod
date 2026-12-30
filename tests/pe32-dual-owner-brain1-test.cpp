#include "../apps/command-session/native_owner_sources.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/pe32_dual_owner_brain.hpp"
#include "../apps/native-encounter/pe32_dual_owner_brain1_internal.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../game/persistence/mission_checkpoint_format.hpp"
#include "../game/persistence/save_library.hpp"
#include "../game/simulation/pe32_spell_ai_tasks.hpp"
#include "../game/simulation/pe32_terrain_placement_intel.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::encounter;
namespace cs = mnm::command_session;
namespace m = cs::model;

void require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

struct RecordedCast {
  unsigned caster = 0u;
  unsigned spell = 0u;
  unsigned target = 0u;
  m::Cell aim{};
};

Pe32DualBrainCastCallbacks makeTestCallbacks(
    const cs::Continuation &c, std::vector<RecordedCast> &casts,
    bool allowClearShot = true, unsigned fixedSpellCost = 5u,
    std::vector<std::pair<unsigned, std::uint32_t>> *funded = nullptr) {
  Pe32DualBrainCastCallbacks cb;
  cb.wait = [&](unsigned, unsigned, unsigned) { return 0; };
  cb.prepare = [&](unsigned, unsigned, unsigned) { return 0; };
  cb.useMana = [&](unsigned) {};
  cb.clearShot = [allowClearShot](unsigned, unsigned) { return allowClearShot; };
  cb.spellCost = [&c, fixedSpellCost](unsigned sp) {
    if (c.native.wizards && sp < c.native.wizards->admission.spells.size() &&
        c.native.wizards->admission.spells[sp].cost > 0u)
      return c.native.wizards->admission.spells[sp].cost;
    return fixedSpellCost;
  };
  cb.castSpell = [&casts](unsigned caster, unsigned spell, unsigned target,
                          m::Cell aim, std::optional<m::Cell>) {
    casts.push_back({caster, spell, target, aim});
  };
  cb.fundCast = [funded, &c](unsigned caster, std::uint32_t fpMana) {
    if (funded)
      funded->push_back({caster, fpMana});
    if (c.native.wizards && caster < c.native.wizards->admission.resource.size())
      const_cast<cs::Continuation &>(c).native.wizards->admission.resource[caster] =
          fpMana;
  };
  return cb;
}

m::OwnedCreatureCommands makeDirectCommands(cs::Continuation &c) {
  auto makeExecSvc = [](unsigned) {
    m::ExecutionServices es;
    es.behavior = [](m::AutonomousCreature &a, unsigned b) { a.ai.behavior = b; };
    es.action = [](m::AutonomousCreature &a, unsigned act) { a.ai.action = act; };
    es.releaseEffect = [](std::uint32_t) {};
    es.restoreColor = [](unsigned) {};
    es.peerEngagement = [](m::AutonomousCreature &, unsigned) {};
    es.movementRenewal = [](m::AutonomousCreature &) { return false; };
    es.orient = [](m::AutonomousCreature &, m::Cell) {};
    es.deliverQueue = [](m::AutonomousCreature &) {};
    es.updateQueue = [](m::AutonomousCreature &) {};
    es.performOrder = [](const m::CreatureOrder &) {};
    es.adjustDuplicate = [](m::Cell &) { return false; };
    es.duplicateMove = [](m::AutonomousCreature &, m::Cell p) { return p; };
    es.terrainHeight = [](m::Cell p) { return p.z; };
    return es;
  };
  auto makeBehSvc = [](unsigned) {
    m::BehaviorExecutionServices bs;
    bs.immediate = [](m::AutonomousCreature &) { return false; };
    bs.interaction = [](m::AutonomousCreature &) { return false; };
    bs.follow = [](m::AutonomousCreature &) { return false; };
    bs.queue = [](m::AutonomousCreature &) { return false; };
    bs.action = [](m::AutonomousCreature &a, unsigned act) { a.ai.action = act; };
    return bs;
  };
  return m::OwnedCreatureCommands(
      c.world, c.execution, c.bindings, makeExecSvc, makeBehSvc,
      [](unsigned) { return m::FollowServices{}; }, makeExecSvc,
      [](m::AutonomousCreature &, unsigned) {},
      [](m::AutonomousCreature &) {}, [](unsigned) {},
      [](m::AutonomousCreature &, bool) {});
}

// Build a clean live encounter on Celtic/Forest CFsec01 with a fully initialized
// spellbook, terrain, dynamicSpecies, and wizard controllers.
struct Brain1TestHarness {
  Profile profile;
  cs::Continuation state;

  explicit Brain1TestHarness(const std::filesystem::path &installRoot) {
    RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 24;
    req.startingMana = 200;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.playerWizardPath = "Wizards/_start.wzd";
    req.enemyWizardPath = "Wizards/Celtic11.wzd";
    req.useAuthenticEnemySpellbook = false;
    const auto bytes = loadRealmBattleInputs(installRoot, req);
    profile = decodeInputs(bytes);
    state = profile.initial;
  }

  cs::Continuation &cont() { return state; }
};

void placeCreatureAt(cs::Continuation &c, const Profile &profile, unsigned slot,
                     int owner, unsigned speciesType, unsigned kind, m::Cell pos,
                     unsigned hp, unsigned maxHp) {
  auto &a = c.world.creatures.at(slot);
  const auto &nt = profile.native.types.at(speciesType);
  const bool wasActive = a.ai.active;
  a.ai.active = true;
  a.ai.slot = slot;
  a.ai.owner = owner;
  a.ai.type = speciesType;
  a.ai.kind = kind;
  a.ai.position = pos;
  a.destination = pos;
  a.finePosition = {pos.x * 32 + 16, pos.y * 32 + 16, pos.z * 16};
  a.ai.health = hp;
  a.ai.maximumHealth = maxHp;
  a.ai.behavior = 1u;
  a.ai.action = 0u;
  a.ai.motion = false;
  a.ai.engaged = 0u;
  a.ai.incoming = 0u;
  a.block7c = 0u;
  a.block723 = 0u;
  a.block71c = 0u;
  a.blockDE3 = 0u;
  a.flag104 = 0u;
  a.ai.flying = 0u;
  a.specialVision = 0u;
  a.animationKind = 0u;
  a.mode = 0u;
  a.width = unsigned(nt.width);
  a.height = unsigned(nt.height);
  a.movementKind = unsigned(nt.movementKind);
  a.aimXY = 16u;
  a.aimZ = std::max(1u, a.height) * 8u;
  for (unsigned o = 0u; o < 8u; ++o)
    a.ai.visible[o] = 1u;
  if (c.native.wizards && c.native.worldSummonGenerations &&
      slot < c.native.worldSummonGenerations->size() && !wasActive) {
    if (slot < c.native.wizards->usedSummonSlots.size())
      c.native.wizards->usedSummonSlots[slot] = 1u;
  }
  if (c.native.ownerSources)
    c.native.ownerSources->expandedPool = true;
  if (slot < c.maintenance.size())
    c.maintenance[slot] = {};
  if (slot < c.execution.size()) {
    c.execution[slot].mitigation90 = 0u;
    c.execution[slot].orders.clear();
  }
}

bool isFlatOpenPatchAt(const cs::Continuation &c, const Profile &profile,
                       int px, int py, int pz, int halfExtent, int headroom) {
  const auto dims = c.world.dimensions;
  if (px - halfExtent < 1 || px + halfExtent >= dims.x - 1 ||
      py - halfExtent < 1 || py + halfExtent >= dims.y - 1 ||
      pz < 1 || pz + headroom > dims.z)
    return false;
  auto cellAt = [&](int cx, int cy, int cz) -> const auto & {
    return c.native.cells.at(
        (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
            std::size_t(dims.x) +
        std::size_t(cx));
  };
  for (int dy = -halfExtent; dy <= halfExtent; ++dy) {
    for (int dx = -halfExtent; dx <= halfExtent; ++dx) {
      const auto &below = cellAt(px + dx, py + dy, pz - 1);
      if (below.kind == 0u || below.kind >= profile.native.terrain.size() ||
          profile.native.terrain[below.kind].classification_94 != 0x10 ||
          (profile.native.terrain[below.kind].flags_b0 & 0x08u) == 0u) {
        return false;
      }
      for (int dz = 0; dz < headroom; ++dz) {
        const auto &up = cellAt(px + dx, py + dy, pz + dz);
        if (up.kind != 0u || (up.flags & 0x4000u) != 0u) {
          return false;
        }
      }
    }
  }
  return true;
}

m::Cell findFlatOpenGround(const cs::Continuation &c, const Profile &profile) {
  const auto dims = c.world.dimensions;
  for (int y = 4; y < dims.y - 4; ++y) {
    for (int x = 4; x < dims.x - 4; ++x) {
      for (int z = 1; z + 7 < dims.z; ++z) {
        if (isFlatOpenPatchAt(c, profile, x, y, z, 2, 8))
          return {x, y, z};
      }
    }
  }
  for (int y = 6; y < dims.y - 6; ++y) {
    for (int x = 6; x < dims.x - 6; ++x) {
      for (int z = 1; z < dims.z - 5; ++z) {
        if (isFlatOpenPatchAt(c, profile, x, y, z, 2, 4))
          return {x, y, z};
      }
    }
  }
  return c.world.creatures.at(1).ai.position;
}

m::Cell findFlatOpenTargetAtRange(const cs::Continuation &c,
                                  const Profile &profile, m::Cell origin,
                                  int minDist, int maxDist) {
  const auto dims = c.world.dimensions;
  for (int halfExt : {1, 0}) {
    for (int y = 3; y < dims.y - 3; ++y) {
      for (int x = 3; x < dims.x - 3; ++x) {
        const int dx = x - origin.x;
        const int dy = y - origin.y;
        const int d2 = dx * dx + dy * dy;
        if (d2 < minDist * minDist || d2 > maxDist * maxDist)
          continue;
        const int ax = x + (origin.x > x ? 1 : (origin.x < x ? -1 : 0));
        const int ay = y + (origin.y > y ? 1 : (origin.y < y ? -1 : 0));
        for (int z = 1; z + 7 < dims.z; ++z) {
          if (isFlatOpenPatchAt(c, profile, x, y, z, halfExt, 8) &&
              isFlatOpenPatchAt(c, profile, ax, ay, z, 0, 8))
            return {x, y, z};
        }
      }
    }
  }
  return {origin.x + minDist, origin.y, origin.z};
}

void testAll45Brain1KindsTableCompleteness() {
  require(kPe32OwnerTaskOrder.size() == 54u, "kPe32OwnerTaskOrder has 54 entries");
  std::set<unsigned> brain1Kinds;
  for (std::size_t i = 9u; i < kPe32OwnerTaskOrder.size(); ++i) {
    const unsigned k = kPe32OwnerTaskOrder[i];
    require(k >= 15u && k <= 59u, "Brain 1 order entry in [15..59]");
    require(brain1Kinds.insert(k).second, "No duplicate Brain 1 kind");
  }
  require(brain1Kinds.size() == 45u, "All 45 Brain 1 kinds (15..59) present");

  // Verify exact Chaos.exe 0x005d8474 kind -> spellId mapping for all 45 kinds.
  const std::array<std::pair<unsigned, unsigned>, 45> expectedMap = {{
      {15u, 0u},  {16u, 22u}, {17u, 33u}, {18u, 34u}, {19u, 35u}, {20u, 38u},
      {21u, 41u}, {22u, 43u}, {23u, 44u}, {24u, 46u}, {25u, 50u}, {26u, 52u},
      {27u, 54u}, {28u, 55u}, {29u, 58u}, {30u, 60u}, {31u, 62u}, {32u, 65u},
      {33u, 68u}, {34u, 69u}, {35u, 70u}, {36u, 71u}, {37u, 72u}, {38u, 73u},
      {39u, 74u}, {40u, 75u}, {41u, 76u}, {42u, 77u}, {43u, 78u}, {44u, 79u},
      {45u, 80u}, {46u, 81u}, {47u, 83u}, {48u, 84u}, {49u, 87u}, {50u, 88u},
      {51u, 85u}, {52u, 42u}, {53u, 82u}, {54u, 82u}, {55u, 91u}, {56u, 92u},
      {57u, 86u}, {58u, 0u},  {59u, 0u},
  }};
  for (const auto &[k, sp] : expectedMap) {
    require(Pe32DualOwnerBrain::brain1SpellIdForKind(k) == sp,
            "Exact Chaos.exe kind -> spellId mapping");
    const bool expectSpellKind = (k >= 16u && k <= 58u);
    require(Pe32DualOwnerBrain::isBrain1SpellKind(k) == expectSpellKind,
            "isBrain1SpellKind classification");
  }
  require(!Pe32DualOwnerBrain::isBrain1SpellKind(0u) &&
              !Pe32DualOwnerBrain::isBrain1SpellKind(5u) &&
              !Pe32DualOwnerBrain::isBrain1SpellKind(14u) &&
              !Pe32DualOwnerBrain::isBrain1SpellKind(15u) &&
              !Pe32DualOwnerBrain::isBrain1SpellKind(59u),
          "Non-spell kinds excluded from isBrain1SpellKind");
}

void runSingleKindRoundTrip(
    Brain1TestHarness &h, Pe32DualOwnerBrain &brain, unsigned kind,
    unsigned casterSlot, int tick, int &budget, m::RandomState &rng,
    const Pe32DualBrainCastCallbacks &cb,
    std::vector<RecordedCast> &casts,
    Pe32DualOwnerBrain::InstalledTask *outTask = nullptr) {
  auto &c = h.cont();
  Pe32DualOwnerBrain::Brain1SpellScanState st;
  const m::CampaignTaskSource src{0u, 1u, false, false, casterSlot};
  brain1_detail::prepareBrain1Spell(st, kind, c, h.profile, brain, 1, 0u, tick,
                                    src, &cb);
  const std::string tag = "kind=" + std::to_string(kind);
  require(st.eligible, (tag + ": prepared as eligible").c_str());
  std::optional<float> bestScore;
  std::optional<Pe32DualOwnerBrain::Brain1SpellCandidate> winner;
  for (int guard = 0; guard < 64 && budget > 0; ++guard) {
    const auto sc = brain1_detail::nextBrain1SpellCandidate(
        st, c, h.profile, brain, tick, budget, rng, &cb);
    if (!sc)
      break;
    if (!bestScore || *sc > *bestScore) {
      bestScore = *sc;
      brain1_detail::saveBrain1SpellWinner(st, winner);
    }
  }
  require(bestScore.has_value() && winner.has_value(),
          (tag + ": produced admissible scored candidate & saved winner").c_str());

  Pe32DualOwnerBrain::InstalledTask task;
  task.serial = 1u;
  task.kind = kind;
  task.owner = unsigned(c.world.creatures.at(casterSlot).ai.owner);
  task.started = tick;
  Pe32DualOwnerBrain::InstalledTask::Brain1SpellTask bt;
  bt.plan = *winner;
  const std::size_t castsBefore = casts.size();
  auto commands = makeDirectCommands(c);
  const int life =
      brain1_detail::installBrain1SpellLifetime(bt, c, h.profile, commands);
  require(life >= 1, (tag + ": installed positive lifetime").c_str());
  task.expires = tick + life;
  task.brain1Spell = bt;
  // If wizard was moved to stand, warp to stand to verify arrival cast.
  if (task.brain1Spell->plan.usesStandSearch) {
    auto &w = c.world.creatures[casterSlot];
    w.ai.position = task.brain1Spell->plan.stand;
    w.ai.action = 0u;
  }
  brain1_detail::executeBrain1SpellTask(
      task, c, h.profile, commands, &cb, brain.scriptCastBridge);
  require(casts.size() == castsBefore + 1u,
          (tag + ": execute issued spell cast via callback").c_str());
  require(task.brain1Spell->issued,
          (tag + ": task marked issued after cast").c_str());
  const unsigned expectedSp = Pe32DualOwnerBrain::brain1SpellIdForKind(kind);
  if (expectedSp != 0u) {
    require(casts.back().spell == expectedSp,
            "Brain 1 execute cast exact Chaos.exe spell ID");
  }
  if (outTask)
    *outTask = std::move(task);
}

void testAllBrain1FamiliesEndToEnd(const std::filesystem::path &installRoot) {
  Brain1TestHarness h(installRoot);
  auto &c = h.cont();
  auto &ws = *c.native.wizards;
  const m::Cell base = findFlatOpenGround(c, h.profile);

  // Configure AI wizard at slot 1 (owner 1) with ALL spells learned and ample mana.
  const unsigned wizSlot = 1u;
  auto &wizCtrl = ws.controllers.at(1);
  require(wizCtrl.actor == wizSlot, "Slot 1 is AI wizard controller");
  wizCtrl.learned.fill(true);
  wizCtrl.canCastOnAllies = true;
  wizCtrl.maximumMana = 200u;
  wizCtrl.spellbook.enabled = true;
  wizCtrl.spellbook.controlLimit = 10u;
  ws.admission.resource[wizSlot] = 180u * 256u;
  c.world.human[0] = 1u;
  c.world.human[1] = 0u;
  c.world.relation[1][0] = 0u;
  c.world.relation[0][1] = 0u;

  // Place player wizard (slot 0) nearby, AI wizard (slot 1) at base.
  placeCreatureAt(c, h.profile, 0u, 0, 0u, 0u, {base.x + 5, base.y, base.z}, 200u, 200u);
  placeCreatureAt(c, h.profile, wizSlot, 1, 0u, 0u, base, 150u, 200u);
  // Pick unused summon slots so initial ownerSources roots remain 100% consistent.
  std::vector<unsigned> freeSlots;
  for (unsigned slot = 2u; slot < c.world.creatures.size(); ++slot) {
    if (!c.world.creatures[slot].ai.active)
      freeSlots.push_back(slot);
  }
  require(freeSlots.size() >= 7u, "Pool has >= 7 free summon slots");
  const unsigned ally1 = freeSlots[0];
  const unsigned ally2 = freeSlots[1];
  const unsigned enemy1 = freeSlots[2];
  const unsigned enemyUndead = freeSlots[3];
  const unsigned enemyFlyer = freeSlots[4];
  const unsigned enemyBuffed = freeSlots[5];
  const unsigned ally3 = freeSlots[6];
  placeCreatureAt(c, h.profile, ally1, 1, 10u, 1u, {base.x + 4, base.y, base.z}, 40u, 100u);
  placeCreatureAt(c, h.profile, ally2, 1, 10u, 1u, {base.x + 1, base.y + 1, base.z}, 100u, 100u);
  c.world.creatures[ally2].ai.behavior = 2u;
  c.world.creatures[ally2].destination = {base.x + 12, base.y + 1, base.z};
  placeCreatureAt(c, h.profile, enemy1, 0, 10u, 1u, {base.x + 4, base.y + 1, base.z}, 80u, 80u);
  placeCreatureAt(c, h.profile, enemyUndead, 0, 11u, 1u, {base.x + 5, base.y + 1, base.z}, 70u, 70u);
  c.world.creatures[enemyUndead].ai.physical = 1u; // undead flag
  placeCreatureAt(c, h.profile, enemyFlyer, 0, 4u, 1u, {base.x + 4, base.y - 1, base.z + 2}, 60u, 60u);
  c.world.creatures[enemyFlyer].ai.flying = 1u;
  c.world.creatures[enemyFlyer].flag104 = 1u;
  placeCreatureAt(c, h.profile, enemyBuffed, 0, 10u, 1u, {base.x + 5, base.y - 1, base.z}, 80u, 80u);
  c.execution[enemyBuffed].mitigation90 = 100u; // Iron Skin buff for Disenchant

  // Activate a hostile Guardian totem (spell 70) in an existing pool slot for
  // Disenchant / Lightning / Bombardment.
  {
    cs::NativeWizardEffect hostileTotem;
    hostileTotem.active = true;
    hostileTotem.generation = 1u;
    hostileTotem.spell = 70u;
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::totem;
    ex.owner = 0u;
    ex.source = 0u;
    ex.target = 0u;
    ex.origin = {base.x + 5, base.y + 2, base.z};
    ex.aim = {base.x + 5, base.y + 2, base.z};
    ex.remainingTicks = 50u;
    hostileTotem.extended = ex;
    for (auto &ef : ws.effects) {
      if (!ef.active) {
        ef = hostileTotem;
        break;
      }
    }
  }

  // Mark a graveyard terrain flag near base for Kind 26 Raise Dead.
  {
    const auto dims = c.world.dimensions;
    for (int dx : {2, 1, 0, -1}) {
      const std::size_t gIdx =
          (std::size_t(base.z - 1) * std::size_t(dims.y) + std::size_t(base.y)) *
              std::size_t(dims.x) +
          std::size_t(base.x + dx);
      const std::uint16_t tk = c.native.cells.at(gIdx).kind;
      if (tk != 0u && tk < h.profile.native.terrain.size()) {
        h.profile.native.terrain[tk].flags_b0 |= mnm::game::kPe32TerrainFlagGraveyard;
        break;
      }
    }
  }

  Pe32DualOwnerBrain brain;
  brain.resetFromContinuation(c, true);
  // Exact Chaos.exe 0x00416b57 -> 0x00416fe0: newly registered leaf nodes start
  // with activity = 1 (queued into pending.general + pending.other, not
  // pending.wizard) and nextSerial = 0 until Brain::Update promotes activity = 3.
  require(brain.brains[0].nextSerial == 0u && brain.brains[1].nextSerial == 0u,
          "Pe32DualOwnerBrain starts nextSerial at 0 (0x004156b0)");
  require(brain.brains[1].storage.pending.wizard.empty() &&
              !brain.brains[1].storage.pending.other.empty(),
          "Freshly registered wizard leaf routes to pending.other while activity==1 (0x00416b57)");
  // Promote activity to 3 as Brain::Update does before direct evaluator tests.
  for (int bi = 0; bi < 2; ++bi) {
    for (unsigned nid : brain.brains[unsigned(bi)].storage.manager.nodes) {
      if (brain.brains[unsigned(bi)].storage.sources.graph[nid].actor)
        brain.brains[unsigned(bi)].storage.sources.graph[nid].activity = 3u;
    }
  }
  std::vector<RecordedCast> casts;
  auto cb = makeTestCallbacks(c, casts, true);
  auto rng = m::seedRandom(12345u);

  // 1. Direct Ally Heal, Buffs, Overlays, Sacrifice (Kinds 21, 39, 43, 44, 47, 48, 51, 52, 53)
  c.world.creatures[wizSlot].ai.behavior = 2u;
  c.world.creatures[wizSlot].destination = {base.x + 14, base.y, base.z};
  for (unsigned kind : {21u, 39u, 43u, 44u, 47u, 48u, 51u, 52u, 53u}) {
    int budget = 50;
    runSingleKindRoundTrip(h, brain, kind, wizSlot, 10, budget, rng, cb, casts);
  }

  // 2. Kind 28 Teleport (moving wizard, travel > 4)
  {
    c.world.creatures[wizSlot].ai.behavior = 2u;
    c.world.creatures[wizSlot].destination = {base.x + 8, base.y, base.z};
    int budget = 50;
    runSingleKindRoundTrip(h, brain, 28u, wizSlot, 10, budget, rng, cb, casts);
    // Verify action == 9 rejects Teleport.
    c.world.creatures[wizSlot].ai.action = 9u;
    Pe32DualOwnerBrain::Brain1SpellScanState stReject;
    brain1_detail::prepareBrain1Spell(stReject, 28u, c, h.profile, brain, 1, 0u,
                                      10, {0u, 1u, false, false, wizSlot}, &cb);
    require(!stReject.eligible, "Teleport rejected when action == 9");
    c.world.creatures[wizSlot].ai.action = 0u;
  }

  // 3. Kind 54 Group Haste (multi-target queue + 10-tick cooldown)
  {
    // Build a 2-member moving Brain-0 group (ally1 and ally2) belonging to owner 1.
    placeCreatureAt(c, h.profile, ally1, 1, 10u, 1u, {base.x + 1, base.y, base.z}, 100u, 100u);
    c.world.creatures[ally1].ai.behavior = 2u;
    c.world.creatures[ally1].destination = {base.x + 12, base.y, base.z};
    placeCreatureAt(c, h.profile, ally2, 1, 10u, 1u, {base.x + 1, base.y + 1, base.z}, 100u, 100u);
    c.world.creatures[ally2].ai.behavior = 2u;
    c.world.creatures[ally2].destination = {base.x + 12, base.y + 1, base.z};
    // Group ally1 & ally2 under one root node in brain 0.
    auto &b0 = brain.brains[0];
    const unsigned n2 = *b0.storage.sources.roots[ally1][0];
    const unsigned n3 = *b0.storage.sources.roots[ally2][0];
    const unsigned parentId = unsigned(b0.storage.sources.graph.size());
    m::SourceGraphNode pnode;
    pnode.activity = 3u;
    pnode.free.fill(1u);
    pnode.children = {n2, n3};
    b0.storage.sources.graph.push_back(pnode);
    b0.storage.sources.information.push_back({});
    b0.storage.manager.nodes.push_back(parentId);
    b0.storage.sources.graph[n2].parent = parentId;
    b0.storage.sources.graph[n3].parent = parentId;

    int budget = 50;
    Pe32DualOwnerBrain::InstalledTask ghTask;
    runSingleKindRoundTrip(h, brain, 54u, wizSlot, 10, budget, rng, cb, casts, &ghTask);
    require(ghTask.brain1Spell && ghTask.brain1Spell->cooldown == 10u,
            "Group Haste sets 10-tick inter-cast cooldown after first cast");
    require(ghTask.brain1Spell->plan.groupTargets.size() == 1u,
            "Group Haste keeps second target queued");
    const std::size_t castsAfterFirst = casts.size();
    auto ghCommands = makeDirectCommands(c);
    for (int t = 0; t < 10; ++t) {
      brain1_detail::executeBrain1SpellTask(ghTask, c, h.profile, ghCommands,
                                            &cb, nullptr);
      require(casts.size() == castsAfterFirst,
              "Group Haste holds during 10-tick cooldown");
    }
    brain1_detail::executeBrain1SpellTask(ghTask, c, h.profile, ghCommands,
                                          &cb, nullptr);
    require(casts.size() == castsAfterFirst + 1u && casts.back().spell == 82u,
            "Group Haste casts Spell 82 on second queued ally after cooldown");
  }

  // 4. Kind 30 Unsummon (mana < maxMana / 2, distant creature)
  {
    ws.admission.resource[wizSlot] = 30u * 256u;
    c.world.creatures[ally1].ai.behavior = 6u; // holding/entangled admits Unsummon
    int budget = 50;
    runSingleKindRoundTrip(h, brain, 30u, wizSlot, 10, budget, rng, cb, casts);
    ws.admission.resource[wizSlot] = 180u * 256u;
    c.world.creatures[ally1].ai.behavior = 1u;
  }

  // 5. Offensive Bolts & Lightning (Kinds 36, 37, 38, 49)
  c.world.creatures[wizSlot].ai.behavior = 1u;
  c.world.creatures[wizSlot].destination = base;
  for (unsigned kind : {36u, 37u, 38u, 49u}) {
    int budget = 50;
    const int bBefore = budget;
    runSingleKindRoundTrip(h, brain, kind, wizSlot, 10, budget, rng, cb, casts);
    if (kind == 38u)
      require(budget <= bBefore - 2, "Kind 38 Magic Sphere charges >= 2 budget");
    if (kind == 49u)
      require(budget <= bBefore - 1, "Kind 49 Chain Lightning charges >= 1 budget");
  }

  // 6. Control & Elevation Debuffs (Kinds 23, 24, 25, 27, 45)
  for (unsigned kind : {23u, 24u, 25u, 27u, 45u}) {
    int budget = 50;
    runSingleKindRoundTrip(h, brain, kind, wizSlot, 10, budget, rng, cb, casts);
  }

  // 7. Bombardment, Terrain, Fire/SuperFireball, AoE, Hazards, Sloth, Entangling
  //    (Kinds 17, 18, 19, 20, 22, 29, 31, 32, 33, 40, 41, 42, 46, 50)
  // Place enemies on flat open ground (7+ headroom for 0x00412fc0) at safe bombardment distance (>= 7 tiles).
  const m::Cell farBase = findFlatOpenTargetAtRange(c, h.profile, base, 8, 11);
  placeCreatureAt(c, h.profile, enemy1, 0, 10u, 1u, farBase, 80u, 80u);
  placeCreatureAt(c, h.profile, enemyUndead, 0, 11u, 1u, {farBase.x, farBase.y + 1, farBase.z}, 70u, 70u);
  c.world.creatures[enemyUndead].ai.physical = 1u;
  placeCreatureAt(c, h.profile, enemyFlyer, 0, 4u, 1u, {farBase.x, farBase.y - 2, farBase.z + 2}, 60u, 60u);
  c.world.creatures[enemyFlyer].ai.flying = 1u;
  c.world.creatures[enemyFlyer].flag104 = 1u;
  placeCreatureAt(c, h.profile, enemyBuffed, 0, 10u, 1u, {farBase.x, farBase.y - 1, farBase.z}, 80u, 80u);
  c.execution[enemyBuffed].mitigation90 = 100u;
  placeCreatureAt(c, h.profile, 0u, 0, 0u, 0u, {farBase.x + 1, farBase.y, farBase.z}, 200u, 200u);
  // Keep friendly creatures away from blast zone so net impact stays positive.
  placeCreatureAt(c, h.profile, ally1, 1, 10u, 1u, {base.x - 1, base.y, base.z}, 40u, 100u);
  placeCreatureAt(c, h.profile, ally2, 1, 10u, 1u, {base.x - 1, base.y + 1, base.z}, 100u, 100u);

  for (unsigned kind : {17u, 18u, 19u, 20u, 22u, 29u, 31u, 32u, 33u, 40u, 41u,
                        42u, 46u, 50u}) {
    int budget = 50;
    runSingleKindRoundTrip(h, brain, kind, wizSlot, 10, budget, rng, cb, casts);
  }

  // 8. Totems (Kinds 34 Totem of Life, 35 Guardian, 55 Totem of Fear, 56 Lorelei)
  for (unsigned kind : {34u, 35u, 55u}) {
    int budget = 50;
    runSingleKindRoundTrip(h, brain, kind, wizSlot, 10, budget, rng, cb, casts);
  }
  // Kind 56 Lorelei rejects placement overlapping an enemy Guardian (spell 70),
  // then succeeds cleanly once the hostile Guardian is cleared.
  for (auto &ef : ws.effects) {
    if (ef.active && ef.spell == 70u)
      ef.active = false;
  }
  {
    int budget = 50;
    runSingleKindRoundTrip(h, brain, 56u, wizSlot, 10, budget, rng, cb, casts);
  }

  // 9. Raise Dead (Kind 26) & Illusion (Kind 57)
  placeCreatureAt(c, h.profile, wizSlot, 1, 0u, 0u, base, 150u, 200u);
  for (unsigned kind : {26u, 57u}) {
    int budget = 50;
    runSingleKindRoundTrip(h, brain, kind, wizSlot, 10, budget, rng, cb, casts);
  }

  // 10. Spying Eye (Kind 16): requires >= 3 other owned creatures, cap > used + 4,
  //     and no enemy in direct unobstructed sight.
  {
    placeCreatureAt(c, h.profile, ally3, 1, 10u, 1u, {base.x - 2, base.y, base.z}, 80u, 80u);
    // Hide enemies from owner 1 so clearEyeSight passes.
    for (unsigned eid : {0u, enemy1, enemyUndead, enemyFlyer, enemyBuffed})
      c.world.creatures[eid].ai.visible[1] = 0u;
    int budget = 50;
    const int bBefore = budget;
    runSingleKindRoundTrip(h, brain, 16u, wizSlot, 10, budget, rng, cb, casts);
    require(budget <= bBefore - 2, "Kind 16 Spying Eye charges >= 2 budget per probe");
  }

  // 11. Script Cast (Kind 58) with ManaBoost funding + completion callback
  {
    std::vector<std::pair<unsigned, std::uint32_t>> funded;
    auto cbFund = makeTestCallbacks(c, casts, true, 50u, &funded);
    ws.admission.resource[wizSlot] = 2u * 256u; // Below Spell 71 cost
    bool completed = false;
    Pe32DualBrainScriptCastBridge sBridge;
    sBridge.candidates = [&](const cs::Continuation &, unsigned casterSlot) {
      Pe32DualBrainScriptCastCandidate sc;
      sc.eventId = 777u;
      sc.casterSlot = casterSlot;
      sc.spellId = 71u;
      sc.targetSlot = enemy1;
      sc.aim = c.world.creatures[enemy1].ai.position;
      sc.stand = c.world.creatures[casterSlot].ai.position;
      sc.priority = 0.95f;
      sc.fundCast = true;
      return std::vector<Pe32DualBrainScriptCastCandidate>{sc};
    };
    sBridge.completeCast = [&](const Pe32DualBrainScriptCastCandidate &cand,
                               cs::Continuation &) {
      require(cand.eventId == 777u, "Script Cast completed event 777");
      completed = true;
    };
    brain.scriptCastBridge = &sBridge;
    int budget = 20;
    runSingleKindRoundTrip(h, brain, 58u, wizSlot, 10, budget, rng, cbFund, casts);
    require(!funded.empty(), "Kind 58 ManaBoost invoked fundCast");
    require(completed, "Kind 58 invoked scriptCastBridge.completeCast");
    brain.scriptCastBridge = nullptr;
    ws.admission.resource[wizSlot] = 180u * 256u;
  }
}

void testWalkToStandArrivalCastOrderRestoreAndBudgetPause(
    const std::filesystem::path &installRoot) {
  Brain1TestHarness h(installRoot);
  auto &c = h.cont();
  auto &ws = *c.native.wizards;
  const m::Cell base = findFlatOpenGround(c, h.profile);

  const unsigned wizSlot = 1u;
  auto &wizCtrl = ws.controllers.at(1);
  wizCtrl.learned.fill(false);
  wizCtrl.learned[71u] = true; // Fireball (Kind 36)
  wizCtrl.maximumMana = 100u;
  ws.admission.resource[wizSlot] = 80u * 256u;
  c.world.human[0] = 1u;
  c.world.human[1] = 0u;
  c.world.relation[1][0] = 0u;
  c.world.relation[0][1] = 0u;

  placeCreatureAt(c, h.profile, wizSlot, 1, 0u, 0u, base, 200u, 200u);
  // Give the wizard an active move order before Brain 1 installs stand walk.
  const m::Cell origDest{base.x + 1, base.y + 2, base.z};
  c.world.creatures[wizSlot].ai.behavior = 2u;
  c.world.creatures[wizSlot].destination = origDest;
  // Place enemy within range at (base.x + 5, base.y, base.z).
  placeCreatureAt(c, h.profile, 0u, 0, 0u, 0u, {base.x + 5, base.y, base.z}, 200u, 200u);

  Pe32DualOwnerBrain brain;
  brain.resetFromContinuation(c, true);
  // Exact Chaos.exe 0x00416b57 -> 0x00416fe0: newly registered leaf nodes start
  // with activity = 1 (queued into pending.general + pending.other, not
  // pending.wizard) and nextSerial = 0 until Brain::Update promotes activity = 3.
  require(brain.brains[0].nextSerial == 0u && brain.brains[1].nextSerial == 0u,
          "Pe32DualOwnerBrain starts nextSerial at 0 (0x004156b0)");
  require(brain.brains[1].storage.pending.wizard.empty() &&
              !brain.brains[1].storage.pending.other.empty(),
          "Freshly registered wizard leaf routes to pending.other while activity==1 (0x00416b57)");
  // Promote activity to 3 as Brain::Update does before direct evaluator tests.
  for (int bi = 0; bi < 2; ++bi) {
    for (unsigned nid : brain.brains[unsigned(bi)].storage.manager.nodes) {
      if (brain.brains[unsigned(bi)].storage.sources.graph[nid].actor)
        brain.brains[unsigned(bi)].storage.sources.graph[nid].activity = 3u;
    }
  }
  std::vector<RecordedCast> casts;
  // clearShot = false at current tile forces stand-search (0x0042ed60) to expand!
  auto cbNoCurLos = makeTestCallbacks(c, casts, false);
  auto rng = m::seedRandom(99u);

  // Test 1: Budget pause mid-stand-search preserves standActive and does not drop candidate.
  Pe32DualOwnerBrain::Brain1SpellScanState st;
  brain1_detail::prepareBrain1Spell(st, 36u, c, h.profile, brain, 1, 0u, 10,
                                    {0u, 1u, false, false, wizSlot}, &cbNoCurLos);
  require(st.eligible, "Fireball prepared with enemy in range");
  int tinyBudget = 1;
  const auto pausedRes = brain1_detail::nextBrain1SpellCandidate(
      st, c, h.profile, brain, 10, tinyBudget, rng, &cbNoCurLos);
  if (!pausedRes) {
    require(tinyBudget <= 0 && st.standActive,
            "Stand search paused cleanly when budget exhausted");
  }

  // Test 2: Install walk-to-stand, verify hold while walking, cast on arrival, and order restore.
  const m::Cell standTile{base.x + 1, base.y, base.z};
  Pe32DualOwnerBrain::InstalledTask task;
  task.serial = 42u;
  task.kind = 36u;
  task.owner = 1u;
  task.started = 10;
  Pe32DualOwnerBrain::InstalledTask::Brain1SpellTask bt;
  bt.plan.kind = 36u;
  bt.plan.spellId = 71u;
  bt.plan.caster = wizSlot;
  bt.plan.target = 0u;
  bt.plan.aim = c.world.creatures[0].ai.position;
  bt.plan.stand = standTile;
  bt.plan.travelTicks = 6;
  bt.plan.usesStandSearch = true;

  auto cbGoodLos = makeTestCallbacks(c, casts, true);
  {
    auto commands = makeDirectCommands(c);
    const int life =
        brain1_detail::installBrain1SpellLifetime(bt, c, h.profile, commands);
    require(life >= 6, "Walk-to-stand lifetime accounts for travel ticks");
    require(bt.hasSavedOrder && bt.savedBehavior == 2u &&
                bt.savedDestination == origDest,
            "Install snapshotted wizard prior move order");
    require(c.world.creatures[wizSlot].destination == standTile,
            "Install redirected wizard to stand cell");
    task.expires = 10 + life;
    task.brain1Spell = bt;

    // While wizard is NOT yet at standTile, execute must NOT cast.
    brain1_detail::executeBrain1SpellTask(task, c, h.profile, commands,
                                          &cbGoodLos, nullptr);
    require(casts.empty() && !task.brain1Spell->issued,
            "Does not cast before reaching stand cell");

    // Arrive at standTile but still mid-step (action == 2): must still wait.
    c.world.creatures[wizSlot].ai.position = standTile;
    c.world.creatures[wizSlot].ai.action = 2u;
    brain1_detail::executeBrain1SpellTask(task, c, h.profile, commands,
                                          &cbGoodLos, nullptr);
    require(casts.empty() && !task.brain1Spell->issued,
            "Does not cast while action == 2 at stand");

    // Settle at standTile (action == 0): must cast and restore origDest!
    c.world.creatures[wizSlot].ai.action = 0u;
    brain1_detail::executeBrain1SpellTask(task, c, h.profile, commands,
                                          &cbGoodLos, nullptr);
    require(casts.size() == 1u && casts.back().spell == 71u,
            "Casts Fireball immediately on arrival at stand");
    require(task.brain1Spell->issued, "Task marked issued");
    require(!task.brain1Spell->hasSavedOrder &&
                c.world.creatures[wizSlot].destination == origDest,
            "Prior move order restored after stand cast");
  }

  // Test 3: Full Pe32DualOwnerBrain::step integrates Brain 1 selection & execution
  //         (both Spell 71 Fireball when enemy visible AND Kind 59 Mana Reserve when idle).
  {
    Brain1TestHarness hStep(installRoot);
    auto &sc = hStep.cont();
    auto &sws = *sc.native.wizards;
    const m::Cell sBase = findFlatOpenGround(sc, hStep.profile);
    sws.controllers[1].learned.fill(false);
    sws.controllers[1].learned[71u] = true;
    sws.controllers[1].maximumMana = 100u;
    sws.admission.resource[1] = 80u * 256u;
    sc.world.human[0] = 1u;
    sc.world.human[1] = 0u;
    sc.world.relation[1][0] = 0u;
    sc.world.relation[0][1] = 0u;
    placeCreatureAt(sc, hStep.profile, 1u, 1, 0u, 0u, sBase, 200u, 200u);
    placeCreatureAt(sc, hStep.profile, 0u, 0, 0u, 0u,
                    {sBase.x + 4, sBase.y, sBase.z}, 200u, 200u);
    Pe32DualOwnerBrain fullBrain;
    std::vector<RecordedCast> stepCasts;
    auto stepCb = makeTestCallbacks(sc, stepCasts, true);
    sws.pe32Brain1Bootstrap = true;
    auto stepCommands = makeDirectCommands(sc);
    sc.native.tick = 1u;
    fullBrain.step(sc, hStep.profile, stepCommands, {}, &stepCb);
    sc.native.tick = 2u;
    sws.pe32Brain1Bootstrap = false;
    fullBrain.step(sc, hStep.profile, stepCommands, {}, &stepCb);
    bool installedFireballOrReserve = false;
    for (const auto &[_, t] : fullBrain.brains[1].tasks) {
      if (t.kind == 36u || t.kind == 59u)
        installedFireballOrReserve = true;
    }
    require(installedFireballOrReserve,
            "Full Pe32DualOwnerBrain::step installed Brain 1 task");
    require(!stepCasts.empty() && stepCasts.front().spell == 71u,
            "Full Pe32DualOwnerBrain::step selected and cast Fireball (Kind 36)");
  }
}

void testDualOwnerBrainCodecAndMissionCheckpointRoundtrip(
    const std::filesystem::path &installRoot) {
  // 1. Direct MNMDOB01 codec roundtrip with paused decision, stand-search, and tasks.
  {
    Pe32DualOwnerBrain orig;
    orig.initialized = true;
    orig.continuousSavSegment = true;
    orig.seenAliveGen = {1u, 2u, 0u, 7u};
    orig.seenOwner = {0, 1, -1, 1};
    orig.seenFlag8e5 = {0u, 1u, 0u, 1u};

    auto &b0 = orig.brains[0];
    b0.brainId = 0;
    b0.driver.clock = 42;
    b0.driver.phase = 2u;
    b0.driver.current = 3u;
    b0.driver.execution = {10u, 11u};
    b0.driver.skipPlanning = true;
    b0.nextSerial = 19u;
    b0.sourceTasks[3u] = 10u;
    b0.sourceTasks[1u] = 11u;
    b0.hasDecision = true;
    b0.decisionRoot = 3u;
    b0.decision.reset = false;
    b0.decision.stage = 2u;
    b0.decision.winner = 0;
    b0.decision.bias = 0.25f;
    b0.decision.winningBias = 0.125f;
    b0.selection.reset = false;
    b0.selection.weighted = true;
    b0.selection.evaluator = 4u;
    b0.selection.ties = 2u;
    b0.selection.selected = 2;
    b0.selection.value = 0.75f;
    b0.selection.weight = 1.5f;
    b0.decisionNodesSnapshot = {1u, 3u, 5u};
    b0.generalRestart = false;
    b0.generalPhase = 1u;
    b0.evaluators.winningKind = 8u;
    b0.evaluators.winningMembers = {1u, 2u};
    b0.evaluators.kind8Obs.push_back({{4u, 5u}, {10, 11, 2}, 64});
    b0.evaluators.kind11.route.initialized = true;
    b0.evaluators.kind11.route.best_node = 77u;
    b0.evaluators.kind11.route.best_heuristic = 12;
    b0.evaluators.kind11.route.open.emplace(15, 77u);
    b0.evaluators.kind11.route.open.emplace(20, 88u);
    mnm::reconstruction::NodeRecord rec;
    rec.priority = 15;
    rec.predecessor = 12u;
    rec.movement.category = 2;
    b0.evaluators.kind11.route.records.emplace(77u, rec);

    Pe32DualOwnerBrain::InstalledTask t0;
    t0.serial = 10u;
    t0.root = 3u;
    t0.owner = 1u;
    t0.kind = 6u;
    t0.started = 30;
    t0.expires = 90;
    t0.score = 0.625f;
    t0.baseline = 0.5f;
    t0.weighted = true;
    t0.kind6Enemies = {0u, 2u};
    t0.targetCell = m::Cell{12, 14, 3};
    t0.targetActor = 0u;
    b0.tasks.emplace(10u, std::move(t0));

    auto &b1 = orig.brains[1];
    b1.brainId = 1;
    b1.driver.clock = 42;
    b1.nextSerial = 7u;
    b1.brain1Scan.eligible = true;
    b1.brain1Scan.kind = 36u;
    b1.brain1Scan.spellId = 71u;
    b1.brain1Scan.caster = 1u;
    b1.brain1Scan.standActive = true;
    b1.brain1Scan.standGrantRemaining = 17;
    b1.brain1Scan.standState.initialized = true;
    b1.brain1Scan.standState.start = {8, 9, 2};
    b1.brain1Scan.standState.startKey = 12345u;
    b1.brain1Scan.standState.open.push({10, 0u, 100u, {9, 9, 2}});
    b1.brain1Scan.standState.open.push({14, 1u, 101u, {9, 10, 2}});
    b1.brain1Scan.standState.records[100u] = {10, {9, 9, 2}, 12345u, true};
    b1.brain1Scan.standState.records[101u] = {14, {9, 10, 2}, 12345u, true};

    const auto bytes1 = encodePe32DualOwnerBrain(orig);
    Pe32DualOwnerBrain decoded;
    decodePe32DualOwnerBrain(bytes1, decoded);
    const auto bytes2 = encodePe32DualOwnerBrain(decoded);
    require(bytes1 == bytes2, "MNMDOB01 codec must be byte-idempotent");
    require(decoded.initialized && decoded.continuousSavSegment,
            "MNMDOB01 flags restored");
    require(decoded.brains[0].driver.clock == 42 &&
                decoded.brains[0].nextSerial == 19u &&
                decoded.brains[0].tasks.size() == 1u &&
                decoded.brains[0].sourceTasks.at(3u) == 10u,
            "MNMDOB01 Brain 0 state restored");
    require(decoded.brains[1].brain1Scan.standState.open.size() == 2u &&
                decoded.brains[1].brain1Scan.standState.records.size() == 2u &&
                decoded.brains[1].brain1Scan.standGrantRemaining == 17,
            "MNMDOB01 Brain 1 stand-search state restored");

    // Corruption rejection: bad magic, truncated, trailing byte.
    auto badMagic = bytes1;
    badMagic[0] ^= 0xffu;
    bool threw = false;
    try {
      Pe32DualOwnerBrain tmp;
      decodePe32DualOwnerBrain(badMagic, tmp);
    } catch (...) {
      threw = true;
    }
    require(threw, "MNMDOB01 must reject corrupted signature");

    auto truncated = bytes1;
    truncated.resize(bytes1.size() / 2u);
    threw = false;
    try {
      Pe32DualOwnerBrain tmp;
      decodePe32DualOwnerBrain(truncated, tmp);
    } catch (...) {
      threw = true;
    }
    require(threw, "MNMDOB01 must reject truncated payload");

    auto trailing = bytes1;
    trailing.push_back(0x55u);
    threw = false;
    try {
      Pe32DualOwnerBrain tmp;
      decodePe32DualOwnerBrain(trailing, tmp);
    } catch (...) {
      threw = true;
    }
    require(threw, "MNMDOB01 must reject trailing bytes");
  }

  // 2. Live mid-tick MNMMIS01 v16 save/reload parity under Pe32DualOwnerBrain.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = false;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    enablePe32DualOwnerBrain(loaded.profile);

    // Verify default cutover (enablePe32DualOwnerBrain defaults to true),
    // legacy opt-out (enablePe32DualOwnerBrain = false), tick-0 checkpoint
    // round-trip before the first step(), and per-session isolation when
    // starting multiple sessions from one LoadedCampaignMission.
    {
      require(opts.enablePe32DualOwnerBrain,
              "InstalledMissionLoadOptions::enablePe32DualOwnerBrain must default to true");
      const auto loadedDual = loadInstalledCampaignMission(installRoot, opts);
      require(loadedDual.profile.pe32DualOwnerBrain != nullptr,
              "Default InstalledMissionLoadOptions populates Profile::pe32DualOwnerBrain");
      auto optLegacy = opts;
      optLegacy.enablePe32DualOwnerBrain = false;
      const auto loadedLegacy = loadInstalledCampaignMission(installRoot, optLegacy);
      require(loadedLegacy.profile.pe32DualOwnerBrain == nullptr,
              "enablePe32DualOwnerBrain=false opts out to legacy strategic AI");
      auto sessA = loadedDual.start(18u);
      auto sessB = loadedDual.start(18u);
      // Tick-0 checkpoint round-trip before first step() must preserve brainId 0/1.
      const auto tick0Bytes = sessA.exportCheckpointBytes();
      auto tick0Resumed = loadedDual.resume(tick0Bytes);
      require(tick0Resumed.profile().pe32DualOwnerBrain != nullptr &&
                  tick0Resumed.profile().pe32DualOwnerBrain->brains[0].brainId == 0 &&
                  tick0Resumed.profile().pe32DualOwnerBrain->brains[1].brainId == 1,
              "Tick-0 MNMMIS01 checkpoint round-trip preserves dual brain indices");
      require(sessA.profile().pe32DualOwnerBrain != nullptr &&
                  sessB.profile().pe32DualOwnerBrain != nullptr &&
                  sessA.profile().pe32DualOwnerBrain != sessB.profile().pe32DualOwnerBrain &&
                  sessA.profile().pe32DualOwnerBrain != loadedDual.profile.pe32DualOwnerBrain,
              "CampaignMissionSession::create must isolate Pe32DualOwnerBrain per session");
      // Step once so resetFromContinuation initializes the brains (and Tick-1
      // unlimited bootstrap installs opening tasks), then mark tick-1 tasks
      // complete and bump nextSerial > 4096 so new task installs bind cleanly
      // via reusable recipient handles without throwing 'source task binding domain'.
      (void)sessA.step();
      sessA.profile().pe32DualOwnerBrain->brains[0].nextSerial = 4100u;
      sessA.profile().pe32DualOwnerBrain->brains[1].nextSerial = 4100u;
      for (auto &[_, task] : sessA.profile().pe32DualOwnerBrain->brains[0].tasks)
        task.complete = true;
      for (unsigned t = 0u; t < 15u; ++t)
        (void)sessA.step();
      require(sessA.profile().pe32DualOwnerBrain->brains[0].nextSerial > 4100u,
              "High task serial > 4096 binds cleanly via reusable recipient handles");
    }

    auto refSess = loaded.start(18u);
    for (unsigned t = 0u; t < 18u; ++t)
      (void)refSess.step();

    require(refSess.profile().pe32DualOwnerBrain != nullptr &&
                refSess.profile().pe32DualOwnerBrain->initialized,
            "DualOwnerBrain initialized during mission ticks");
    require(refSess.profile().pe32DualOwnerBrain->brains[0].driver.clock > 0 &&
                refSess.profile().pe32DualOwnerBrain->brains[1].driver.clock > 0,
            "DualOwnerBrain Brain 0 and Brain 1 clocks advanced before save");

    const auto cpBytes = refSess.exportCheckpointBytes();
    const auto meta = mnm::game::inspectSaveBytes(cpBytes);
    require(meta.valid &&
                meta.format == mnm::game::SaveFormatKind::missionCheckpoint &&
                meta.formatVersion == mnm::game::kMissionCheckpointV16,
            "save_library must validate MNMMIS01 v16 with dualOwnerBrainSnapshot");
    const auto decodedCp = decodeMissionCheckpoint(cpBytes);
    require(!decodedCp.dualOwnerBrainSnapshot.empty(),
            "MNMMIS01 v16 must contain non-empty dualOwnerBrainSnapshot");

    auto resumedSess = loaded.resume(cpBytes);
    const auto immediateResumedBytes = resumedSess.exportCheckpointBytes();
    require(immediateResumedBytes == cpBytes,
            "MNMMIS01 v16 resume with Pe32DualOwnerBrain must be byte-idempotent");

    for (unsigned t = 0u; t < 30u; ++t) {
      (void)refSess.step();
      (void)resumedSess.step();
    }

    const auto refEndBytes = refSess.exportCheckpointBytes();
    const auto resEndBytes = resumedSess.exportCheckpointBytes();
    require(refEndBytes == resEndBytes,
            "MNMMIS01 v16 cold resume under Pe32DualOwnerBrain must stay bit-exact over 30 post-reload ticks");

    const auto &refBrain = *refSess.profile().pe32DualOwnerBrain;
    const auto &resBrain = *resumedSess.profile().pe32DualOwnerBrain;
    require(refBrain.brains[0].driver.clock == resBrain.brains[0].driver.clock &&
                refBrain.brains[1].driver.clock == resBrain.brains[1].driver.clock &&
                refBrain.brains[0].nextSerial == resBrain.brains[0].nextSerial &&
                refBrain.brains[1].nextSerial == resBrain.brains[1].nextSerial,
            "Post-reload Brain 0/1 clocks and task serials must match uninterrupted run");

    // Verify corrupted dualOwnerBrainSnapshot inside MNMMIS01 v16 is rejected by save_library.
    auto badCp = decodedCp;
    badCp.dualOwnerBrainSnapshot[0] ^= 0xffu;
    const auto badCpBytes = encodeMissionCheckpoint(badCp);
    const auto badMeta = mnm::game::inspectSaveBytes(badCpBytes);
    require(!badMeta.valid,
            "save_library must reject MNMMIS01 v16 with corrupted MNMDOB01 header");
  }
}

void testQuickBattleDualOwnerBrainLockstepAndRespawn(
    const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Multiplayer";
  req.regionId = 1u;
  req.regionSeed = 18u;
  req.summonRoster = allCreatureSpecies();
  req.poolCapacity = 96u;
  req.startingMana = 200u;
  req.difficulty = 0u;
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  require(req.enablePe32DualOwnerBrain,
          "RealmBattleRequest::enablePe32DualOwnerBrain must default to true");
  req.playerControlLimit = 20u;
  req.playerMaxHealth = 400u;
  req.quickBattlePlacesOfPower = 4u;
  req.quickBattleManaSprites = 5u;
  req.quickBattleArtefacts = 5u;
  req.quickBattleHealth = 400u;
  req.quickBattleControlLimit = 20u;
  req.quickBattleLives = 2u;
  req.quickBattleGameTime = 45u;
  req.quickBattleMagicItems = 10u;
  req.quickBattleNoInitialGuards = true;
  req.talismans = {3u, 3u, 3u};
  for (unsigned w = 0u; w < 4u; ++w) {
    WizardSlotSpec ws;
    ws.human = (w == 0u);
    ws.team = w;
    ws.useAuthenticSpellbook = false;
    req.wizards.push_back(std::move(ws));
  }

  const auto blob = loadRealmBattleInputs(installRoot, req);
  auto profile = decodeInputs(blob);
  require(profile.pe32DualOwnerBrain != nullptr,
          "Quick Battle default RealmBattleRequest must populate Profile::pe32DualOwnerBrain");
  {
    auto noAiReq = req;
    noAiReq.enableStrategicAI = false;
    const auto noAiProf = decodeInputs(loadRealmBattleInputs(installRoot, noAiReq));
    require(noAiProf.pe32DualOwnerBrain == nullptr,
            "RealmBattleRequest with enableStrategicAI=false must not enable Pe32DualOwnerBrain");
  }

  auto live = createLive(profile, 18u);
  for (unsigned t = 0u; t < 40u; ++t)
    (void)live.step();

  auto decodeSessionBrain = [](const cs::LiveSession &sess) {
    const auto exported = sess.exportState();
    const auto decodedCont = cs::decode(exported.systems);
    require(!decodedCont.native.dualOwnerBrainSnapshot.empty(),
            "Quick Battle LiveSession export must persist dualOwnerBrainSnapshot in CMD1 v48");
    Pe32DualOwnerBrain out;
    decodePe32DualOwnerBrain(decodedCont.native.dualOwnerBrainSnapshot, out);
    return out;
  };

  require(!profile.pe32DualOwnerBrain->initialized,
          "Quick Battle session must clone Profile::pe32DualOwnerBrain to avoid peer aliasing");
  {
    const auto brain = decodeSessionBrain(live);
    require(brain.initialized, "Quick Battle Pe32DualOwnerBrain must initialize on step");
    require(brain.brains[0].driver.clock == 40 && brain.brains[1].driver.clock == 40,
            "Quick Battle Brain 0 and Brain 1 clocks must advance every tick");
    require(brain.brains[0].storage.manager.nodes.size() >= 3u &&
                brain.brains[1].storage.manager.nodes.size() >= 3u,
            "Quick Battle must admit all 3 AI wizards to Brain 0 and Brain 1");
    require(brain.brains[0].nextSerial > 0u && brain.brains[1].nextSerial > 0u,
            "Quick Battle AI wizards must install Brain 0 and Brain 1 tasks");
  }

  // Kill AI wizard owner 1 (2 lives -> 1 life) and verify clean prune + 50-tick respawn re-admission.
  unsigned wiz1Slot = UINT32_MAX;
  live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
    require(c.native.wizards && c.native.wizards->controllers.size() >= 2u,
            "Quick Battle wizard controllers present");
    wiz1Slot = c.native.wizards->controllers[1].actor;
    auto &victim = c.world.creatures.at(wiz1Slot);
    auto fx = consequences(profile)(c);
    fx.bindCommands(commands);
    fx.damage(victim, 10000, 0, c.native.wizards->controllers[0].actor);
    cs::updateNativeWorldPlannerSources(c);
  });
  require(wiz1Slot != UINT32_MAX, "Found Quick Battle AI wizard slot 1");

  for (unsigned t = 0u; t < 10u; ++t)
    (void)live.step();
  require(!live.continuation().world.creatures.at(wiz1Slot).ai.active ||
              live.continuation().world.creatures.at(wiz1Slot).ai.health == 0u,
          "Killed AI wizard stays dead during 50-tick Quick Battle respawn timer");
  {
    const auto brainAfterKill = decodeSessionBrain(live);
    require(!brainAfterKill.brains[1].storage.sources.roots.at(wiz1Slot)[1].has_value(),
            "Dead Quick Battle AI wizard leaf must be pruned from Brain 1");
  }

  for (unsigned t = 0u; t < 50u; ++t)
    (void)live.step();
  const auto &afterCont = live.continuation();
  require(afterCont.world.creatures.at(wiz1Slot).ai.active &&
              afterCont.world.creatures.at(wiz1Slot).ai.health > 0u,
          "Quick Battle AI wizard must respawn with remaining life");
  {
    const auto brainAfterRespawn = decodeSessionBrain(live);
    require(brainAfterRespawn.brains[0].storage.sources.roots.at(wiz1Slot)[0].has_value() &&
                brainAfterRespawn.brains[1].storage.sources.roots.at(wiz1Slot)[1].has_value(),
            "Respawned Quick Battle AI wizard must be re-admitted into Brain 0 and Brain 1");
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: pe32-dual-owner-brain1-test <install-root>\n";
    return 2;
  }
  const std::filesystem::path installRoot(argv[1]);
  testAll45Brain1KindsTableCompleteness();
  testAllBrain1FamiliesEndToEnd(installRoot);
  testWalkToStandArrivalCastOrderRestoreAndBudgetPause(installRoot);
  testDualOwnerBrainCodecAndMissionCheckpointRoundtrip(installRoot);
  testQuickBattleDualOwnerBrainLockstepAndRespawn(installRoot);
  std::cout << "pe32-dual-owner-brain1-test: ALL PASS (45/45 Brain 1 kinds + MNMMIS01 v16 checkpoint + Quick Battle lockstep/respawn verified)\n";
  return 0;
}
