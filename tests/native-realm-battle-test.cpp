#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/combat_internal.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../apps/command-session/native_owner_sources.hpp"
#include "../apps/command-session/native_providers.hpp"
#include "../reconstruction/creature-ai/regional_graph.hpp"
#include "../reconstruction/creature-ai/regional_maintenance.hpp"
#include "../game/persistence/snapshot.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

template <class Fn> void expectFailure(Fn fn, const char *label) {
  bool failed = false;
  try {
    fn();
  } catch (const std::exception &) {
    failed = true;
  }
  if (!failed)
    throw std::runtime_error(std::string("Expected refusal: ") + label);
}

bool hasSummonThrowInFlight(const command_session::LiveSession &live,
                            unsigned owner) {
  if (!live.continuation().native.wizards)
    return false;
  for (const auto &ef : live.continuation().native.wizards->effects) {
    if (ef.active && ef.extended &&
        ef.extended->kind ==
            command_session::NativeExtendedEffectKind::summonThrow &&
        ef.extended->owner == owner) {
      return true;
    }
  }
  return false;
}

unsigned stepUntilSummonThrowsLand(command_session::LiveSession &live,
                                   unsigned owner, unsigned maxTicks = 24u) {
  unsigned ticks = 0u;
  while (ticks < maxTicks && hasSummonThrowInFlight(live, owner)) {
    live.step();
    ++ticks;
  }
  require(!hasSummonThrowInFlight(live, owner),
          "summonThrow did not land within travel window");
  return ticks;
}

} // namespace

int main(int argc, char **argv) try {
  require(argc == 2, "usage: native-realm-battle-test INSTALL_ROOT");
  const std::filesystem::path install(argv[1]);
  const auto started = std::chrono::steady_clock::now();

  // 1. Dynamic multi-species summon pool allocation, pool exhaustion refusal
  //    + mana preservation, death recycling into a DIFFERENT species/footprint
  //    (Brownie 1x3 -> Troll 2x4), generation bump, stale handle refusal,
  //    utility spells (Blood Lust / Cure), and cold checkpoint round-trip.
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = encounter::ordinaryGroundSpecies();
    req.initialGuards = {{1, 0}, {21, 1}}; // Brownie vs Troll
    req.poolCapacity = 6; // slots 0,1 wizards; 2,3 guards; 4,5 dynamic pool
    req.startingMana = 400;
    req.humanPlayer = true;
    const auto bytes = encounter::loadRealmBattleInputs(install, req);
    require(encounter::isRealmBattle(bytes), "MNMBAT01 magic missing");
    auto profile = encounter::decodeInputs(bytes);
    require(profile.dynamicSpecies.size() == 9u + profile.dynamicSpecies.count(27u),
            "expected all 9 dynamic species (plus optional Hermes 27)");
    for (unsigned sp : req.summonRoster)
      require(profile.dynamicSpecies.count(sp) == 1u,
              "expected requested dynamic species decoded");
    // Isolate Wizard 0's 2-slot dynamic pool allocation and recycling from
    // enemy AI summons while stepping through summonThrow travel arcs.
    profile.initial.native.wizards->admission.resource[1] = 0;
    auto live = encounter::createLive(profile, 17);

    const game::Handle wiz0{0, live.continuation().generations[0]};
    // Summon Basilisk (16, 1x3 melee) into pool slot 4 so it charges directly
    // into enemy Troll melee and dies cleanly to exercise slot recycling.
    {
      game::CreatureIntent cast{wiz0, game::CreatureOrderKind::cast, {}, {}};
      cast.spell = 16;
      live.command(cast);
      require(hasSummonThrowInFlight(live, 0),
              "first dynamic summon did not launch summonThrow arc");
      stepUntilSummonThrowsLand(live, 0);
    }
    const auto &afterFirst = live.continuation();
    require(afterFirst.world.creatures[4].ai.active &&
                afterFirst.world.creatures[4].ai.type == 16 &&
                afterFirst.world.creatures[4].ai.owner == 0 &&
                afterFirst.world.creatures[4].width == 1 &&
                afterFirst.world.creatures[4].height == 3 &&
                afterFirst.generations[4] == 1,
            "first dynamic summon did not bind Basilisk in slot 4");

    // Summon Faun (19, 1x4) into pool slot 5.
    {
      game::CreatureIntent cast{wiz0, game::CreatureOrderKind::cast, {}, {}};
      cast.spell = 19;
      live.command(cast);
      require(hasSummonThrowInFlight(live, 0),
              "second dynamic summon did not launch summonThrow arc");
      stepUntilSummonThrowsLand(live, 0);
    }
    require(live.continuation().world.creatures[5].ai.active &&
                live.continuation().world.creatures[5].ai.type == 19 &&
                live.continuation().world.creatures[5].width == 1 &&
                live.continuation().world.creatures[5].height == 4,
            "second dynamic summon did not bind Faun in slot 5");

    // Pool is now full (slots 4 and 5 active): 3rd summon must fail cleanly
    // with zero state/mana mutation.
    const auto fullSnap = game::encodeSnapshot(live.exportState());
    expectFailure(
        [&] {
          game::CreatureIntent cast{wiz0, game::CreatureOrderKind::cast, {}, {}};
          cast.spell = 21;
          live.command(cast);
        },
        "summon when dynamic pool is full");
    require(game::encodeSnapshot(live.exportState()) == fullSnap,
            "failed pool-full summon mutated state or mana");

    // Send Brownie (slot 4, gen 1) to attack enemy Troll (slot 3) until slot 4
    // dies and finishes removal so it becomes recyclable.
    const game::Handle brownieOld{4, live.continuation().generations[4]};
    const game::Handle enemyGuard{3, live.continuation().generations[3]};
    live.command({brownieOld, game::CreatureOrderKind::attack, {}, enemyGuard});
    // Hold player guard (slot 2) and Faun (slot 5) back so enemy Troll kills Brownie quickly.
    live.command({{2, live.continuation().generations[2]},
                  game::CreatureOrderKind::clear,
                  {},
                  {}});
    live.command({{5, live.continuation().generations[5]},
                  game::CreatureOrderKind::clear,
                  {},
                  {}});

    bool sawCorpseDecay = false;
    bool recyclable = false;
    for (unsigned t = 0; t < 1400; ++t) {
      live.step();
      const auto &s4 = live.continuation().world.creatures[4];
      if (s4.ai.active && s4.ai.health == 0u && s4.ai.action == 3u &&
          (s4.ai.corpseA != 0u || s4.ai.corpseB != 0u))
        sawCorpseDecay = true;
      if (command_session::nativeWorldSummonAvailable(live.continuation(), 4)) {
        recyclable = true;
        break;
      }
    }
    require(sawCorpseDecay, "slot 4 Brownie never entered PE32 corpse decay");
    require(recyclable, "slot 4 Brownie never died, decayed, and became recyclable");

    // Recycle slot 4 as a Centaur (2, 2x4) — different species & larger footprint!
    // Clear any enemy AI summonThrow launched on the same tick slot 4 became
    // recyclable and re-zero Wizard 1's mana so Wizard 0 owns the recycled slot.
    live.mutate([](command_session::Continuation &c) {
      c.native.wizards->admission.resource[1] = 0;
      c.native.wizards->controllers[1].nextThink = c.native.tick + 64u;
      auto &w0 = c.world.creatures[0];
      w0.mode = 0u;
      w0.blockDE3 = 0u;
      w0.block71c = 0u;
      w0.block723 = 0u;
      if (w0.ai.behavior == 8u)
        w0.ai.behavior = 1u;
      for (auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.extended &&
            ef.extended->kind ==
                command_session::NativeExtendedEffectKind::summonThrow &&
            ef.extended->owner == 1u) {
          ef.active = false;
          ef.extended.reset();
        }
      }
    });
    {
      game::CreatureIntent cast{wiz0, game::CreatureOrderKind::cast, {}, {}};
      cast.spell = 2;
      live.command(cast);
      require(hasSummonThrowInFlight(live, 0),
              "recycled summon did not launch summonThrow arc");
      stepUntilSummonThrowsLand(live, 0);
    }
    const auto &recycled = live.continuation();
    require(recycled.world.creatures[4].ai.active &&
                recycled.world.creatures[4].ai.type == 2 &&
                recycled.world.creatures[4].ai.owner == 0 &&
                recycled.world.creatures[4].width == 2 &&
                recycled.world.creatures[4].height == 4 &&
                recycled.world.creatures[4].ai.maximumHealth ==
                    profile.dynamicSpecies.at(2).maximumHealth &&
                recycled.generations[4] == 2,
            "recycled slot 4 did not re-bind as Centaur (2x4) with generation 2");

    // Stale handle {4, 1} MUST be rejected!
    expectFailure(
        [&] {
          live.command({brownieOld, game::CreatureOrderKind::clear, {}, {}});
        },
        "stale handle on recycled summon slot");

    // Fresh handle {4, 2} MUST accept commands AND Blood Lust (spell 42)!
    // Idle Brownie (slot 2) at exact PE32 FireRange may finish off enemyGuard (slot 3)
    // during slot 4's corpse decay; fall back to enemy wizard (slot 1) if slot 3 died.
    const game::Handle trollNew{4, recycled.generations[4]};
    const game::Handle liveEnemyTarget =
        (recycled.world.creatures[3].ai.active && recycled.world.creatures[3].ai.health > 0u)
            ? enemyGuard
            : game::Handle{1, recycled.generations[1]};
    live.command({trollNew, game::CreatureOrderKind::attack, {}, liveEnemyTarget});
    {
      game::CreatureIntent bl{wiz0, game::CreatureOrderKind::cast, {}, trollNew};
      bl.spell = 42;
      live.command(bl);
    }

    // Cold checkpoint round-trip with recycled slot 4 + active Blood Lust effect.
    const auto savedRecycled = game::encodeSnapshot(live.exportState());
    auto restoredState = game::decodeSnapshot(savedRecycled);
    auto coldProfile = encounter::decodeInputs(restoredState.campaign);
    auto coldLive = command_session::LiveSession::fromState(
        restoredState, encounter::runtime(coldProfile));
    for (unsigned t = 0; t < 32; ++t) {
      live.step();
      coldLive.step();
    }
    require(game::encodeSnapshot(live.exportState()) ==
                game::encodeSnapshot(coldLive.exportState()),
            "post-recycle cold resume diverged");

    // Negative control: tampered dynamic pool slot profile in snapshot must fail closed.
    auto tamperedState = game::decodeSnapshot(savedRecycled);
    auto tamperedCont = command_session::decode(tamperedState.systems);
    tamperedCont.world.creatures[4].ai.maximumHealth += 77;
    tamperedState.systems = command_session::encode(tamperedCont);
    expectFailure(
        [&] {
          (void)command_session::LiveSession::fromState(
              tamperedState, encounter::runtime(coldProfile));
        },
        "tampered dynamic summon slot maximumHealth");
  }

  // 2. All 9 ordinary ground species dynamically summoned in one battle.
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = encounter::ordinaryGroundSpecies();
    req.initialGuards = {{5, 0}, {17, 1}};
    req.poolCapacity = 14; // 2 wizards + 2 guards + 10 dynamic pool slots
    req.startingMana = 800;
    req.humanPlayer = true;
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    // Keep enemy AI wizard from claiming dynamic pool slots 4..12 while
    // stepping through Wizard 0's 9 summonThrow travel arcs.
    profile.initial.native.wizards->admission.resource[1] = 0;
    auto live = encounter::createLive(profile, 29);
    const game::Handle wiz0{0, live.continuation().generations[0]};
    std::set<unsigned> summonedTypes;
    for (unsigned sp : encounter::ordinaryGroundSpecies()) {
      game::CreatureIntent cast{wiz0, game::CreatureOrderKind::cast, {}, {}};
      cast.spell = sp;
      live.command(cast);
      require(hasSummonThrowInFlight(live, 0),
              "ordinary ground summon did not launch summonThrow arc");
      summonedTypes.insert(sp);
    }
    stepUntilSummonThrowsLand(live, 0);
    require(summonedTypes.size() == 9, "expected all 9 summon spells");
    std::set<unsigned> livePoolTypes;
    for (unsigned slot = 4; slot < 13; ++slot) {
      const auto &a = live.continuation().world.creatures[slot];
      require(a.ai.active && a.ai.health == profile.dynamicSpecies.at(a.ai.type).maximumHealth,
              "summoned species missing active health");
      livePoolTypes.insert(a.ai.type);
    }
    require(livePoolTypes == summonedTypes, "all 9 species not live in pool");
    for (unsigned t = 0; t < 64; ++t)
      live.step();
  }

  // 3. Real MPS power-point mana control (powerPointsOnly = true on CFsec01).
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1, 5, 19, 21};
    req.initialGuards = {{5, 0}, {19, 1}};
    req.poolCapacity = 8;
    req.startingMana = 50; // Below wizard maxMana (100) so regeneration is observable.
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    // Isolate the nearest MPS power point from enemy spawn contention on CFsec01
    // (where the enemy wizard anchor sits directly on the nearest PoP) so Wizard 0
    // walks onto an uncontested real MPS power point and observes PoP regeneration.
    {
      auto &init = profile.initial;
      init.native.wizards->admission.resource[1] = 0;
      const auto initSites = encounter::realmPowerSites(init, profile);
      require(initSites.size() >= 2, "CFsec01 should expose at least two MPS power points");
      const auto wizPos0 = init.world.creatures[0].ai.position;
      auto farSite = initSites.front().position;
      int farDist = -1;
      for (const auto &site : initSites) {
        const int d = std::abs(site.position.x - wizPos0.x) +
                      std::abs(site.position.y - wizPos0.y);
        if (d > farDist) {
          farDist = d;
          farSite = site.position;
        }
      }
      command_session::NativeCreatureGeometry geom(init, profile.native);
      auto &enemyWiz = init.world.creatures[1];
      geom.reserve(enemyWiz, enemyWiz.ai.position, false);
      if (geom.legal(enemyWiz, farSite) && geom.ground(enemyWiz, farSite)) {
        enemyWiz.ai.position = enemyWiz.destination = enemyWiz.ai.home = farSite;
        init.execution[1].roamHome = farSite;
        geom.snap(enemyWiz, farSite);
      }
      geom.reserve(enemyWiz, enemyWiz.ai.position, true);
      auto &enemyGuard = init.world.creatures[3];
      geom.reserve(enemyGuard, enemyGuard.ai.position, false);
      bool movedGuard = false;
      for (int r = 1; r <= 4 && !movedGuard; ++r) {
        for (int dy = -r; dy <= r && !movedGuard; ++dy) {
          for (int dx = -r; dx <= r && !movedGuard; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != r)
              continue;
            const command_session::model::Cell q{farSite.x + dx, farSite.y + dy, farSite.z};
            if (q.x >= 1 && q.x < init.world.dimensions.x - 1 &&
                q.y >= 1 && q.y < init.world.dimensions.y - 1 &&
                geom.legal(enemyGuard, q) && geom.ground(enemyGuard, q)) {
              enemyGuard.ai.position = enemyGuard.destination = enemyGuard.ai.home = q;
              init.execution[3].roamHome = q;
              geom.snap(enemyGuard, q);
              movedGuard = true;
            }
          }
        }
      }
      geom.reserve(enemyGuard, enemyGuard.ai.position, true);
      command_session::prepareNativeContinuation(init, profile.native);
    }
    auto live = encounter::createLive(profile, 17);
    const auto sites = encounter::realmPowerSites(live.continuation(), profile);
    require(!sites.empty(), "CFsec01 should expose MPS power points");

    // Pick the nearest MPS power point to Wizard 0.
    const auto wizPos = live.continuation().world.creatures[0].ai.position;
    auto bestSite = sites.front().position;
    int bestDist = 1 << 30;
    for (const auto &site : sites) {
      const int d = std::abs(site.position.x - wizPos.x) +
                    std::abs(site.position.y - wizPos.y);
      if (d < bestDist) {
        bestDist = d;
        bestSite = site.position;
      }
    }

    // Move Wizard 0 toward the MPS power point and confirm mana increases once
    // player 0 controls an uncontested MPS power point.
    const unsigned initialMana = live.continuation().native.wizards->admission.resource[0];
    live.command({{0, live.continuation().generations[0]},
                  game::CreatureOrderKind::move,
                  {bestSite.x, bestSite.y, bestSite.z},
                  {}});
    bool heldPowerSite = false;
    bool regenerated = false;
    for (unsigned t = 0; t < 300; ++t) {
      live.step();
      for (const auto &site : encounter::realmPowerSites(live.continuation(), profile)) {
        if (site.control == encounter::ManaControl::player)
          heldPowerSite = true;
      }
      if (live.continuation().native.wizards->admission.resource[0] > initialMana) {
        regenerated = true;
        break;
      }
    }
    require(heldPowerSite && regenerated,
            "controlling real MPS power point did not regenerate wizard mana");
  }

  // 4. Cross-realm AI-vs-AI Wizard Battles across 6 installed realms via LiveSession.
  struct BattleRealmCase {
    const char *realm;
    const char *section;
    std::vector<unsigned> roster;
    unsigned seed;
    unsigned ticks;
  };
  const std::vector<BattleRealmCase> battleRealms = {
      {"Celtic/Forest", "CFsec01", {1, 5, 19, 21}, 17, 256},
      {"Celtic/Plains", "CPsec01", {2, 7, 17, 19}, 23, 256},
      {"Celtic/Swamp", "CSsec00", {3, 16, 17, 21}, 31, 256},
      {"Greek/Plains", "GPsec01", {2, 5, 16, 19}, 41, 256},
      {"Medieval/Camelot", "MCsec00", {1, 5, 7, 21}, 53, 256},
      {"Medieval/Forest", "MFsec01", {1, 3, 16, 19}, 67, 256},
  };
  unsigned totalBattleTicks = 0, totalCasts = 0, totalSummons = 0, totalHits = 0;
  for (const auto &bc : battleRealms) {
    encounter::RealmBattleRequest req;
    req.realm = bc.realm;
    req.section = bc.section;
    req.summonRoster = bc.roster;
    req.poolCapacity = 10;
    req.startingMana = 120;
    req.humanPlayer = false;
    const auto bytes = encounter::loadRealmBattleInputs(install, req);
    auto profile = encounter::decodeInputs(bytes);
    auto live = encounter::createLive(profile, bc.seed);
    bool checkedCold = false;
    for (unsigned t = 0; t < bc.ticks; ++t) {
      if (t == 128) {
        const auto saved = game::encodeSnapshot(live.exportState());
        auto restored = game::decodeSnapshot(saved);
        auto coldProfile = encounter::decodeInputs(restored.campaign);
        auto coldLive = command_session::LiveSession::fromState(
            restored, encounter::runtime(coldProfile));
        live.step();
        coldLive.step();
        require(game::encodeSnapshot(live.exportState()) ==
                    game::encodeSnapshot(coldLive.exportState()),
                "AI realm battle cold resume diverged");
        checkedCold = true;
      } else {
        live.step();
      }
      ++totalBattleTicks;
    }
    require(checkedCold, bc.section);
    const auto &w = *live.continuation().native.wizards;
    require(w.casts > 0 && w.summons > 0, bc.section);
    totalCasts += w.casts;
    totalSummons += w.summons;
    totalHits += encounter::statistics(live.continuation()).hits;
  }

  // 5. Negative controls.
  expectFailure(
      [&] {
        encounter::RealmBattleRequest bad;
        bad.realm = "Celtic/Plains";
        bad.section = "CPsec01";
        bad.summonRoster = {0}; // Wizard (0) is not a summon species
        (void)encounter::loadRealmBattleInputs(install, bad);
      },
      "wizard species in realm battle roster");
  expectFailure(
      [&] {
        encounter::RealmBattleRequest bad;
        bad.realm = "Celtic/Plains";
        bad.section = "CPsec01";
        bad.summonRoster = {24}; // Wizard1 (24) unsupported
        (void)encounter::loadRealmBattleInputs(install, bad);
      },
      "invalid species in realm battle roster");
  expectFailure(
      [&] {
        encounter::RealmBattleRequest bad;
        bad.realm = "Celtic/Plains";
        bad.section = "CPsec01";
        bad.summonRoster = {17};
        bad.initialGuards = {{17, 0}}; // missing owner-1 AI guard
        (void)encounter::loadRealmBattleInputs(install, bad);
      },
      "missing AI owner-1 guard");
  expectFailure(
      [&] {
        encounter::RealmBattleRequest bad;
        bad.realm = "Celtic/Plains";
        bad.section = "CPsec01";
        bad.summonRoster = {17};
        bad.poolCapacity = 4; // too small for 2 wizards + 2 guards + >=1 pool slot
        (void)encounter::loadRealmBattleInputs(install, bad);
      },
      "poolCapacity too small");
  expectFailure(
      [&] {
        encounter::RealmBattleRequest bad;
        bad.realm = "Celtic/Plains";
        bad.section = "CPsec01";
        bad.summonRoster = {17};
        bad.poolCapacity = 126; // exceeds retail Chaos.exe 125-actor pool bound
        (void)encounter::loadRealmBattleInputs(install, bad);
      },
      "poolCapacity above retail 125 bound");
  {
    // Verify expanded retail-scale poolCapacity (>32, up to 125) encodes/decodes/steps cleanly.
    encounter::RealmBattleRequest largeReq;
    largeReq.realm = "Celtic/Plains";
    largeReq.section = "CPsec01";
    largeReq.summonRoster = {17};
    largeReq.poolCapacity = 96;
    auto largeProfile =
        encounter::decodeInputs(encounter::loadRealmBattleInputs(install, largeReq));
    require(largeProfile.initial.world.creatures.size() == 96u,
            "expanded poolCapacity=96 creature pool size");
    auto largeLive = encounter::createLive(largeProfile, 17);
    largeLive.step();
    require(largeLive.continuation().world.creatures.size() == 96u,
            "expanded poolCapacity=96 steps cleanly");
  }
  expectFailure(
      [&] {
        encounter::RealmBattleRequest req;
        req.realm = "Celtic/Plains";
        req.section = "CPsec01";
        req.summonRoster = {17}; // only Crocodile learned
        req.poolCapacity = 8;
        auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
        auto live = encounter::createLive(profile, 17);
        game::CreatureIntent unlearned{{0, live.continuation().generations[0]},
                                       game::CreatureOrderKind::cast,
                                       {},
                                       {}};
        unlearned.spell = 21; // Troll not learned
        live.command(unlearned);
      },
      "unlearned summon spell");

  // 7. Live PE32 chaos.cfg water/drowning/timer/speech wiring & per-tick drowning check.
  {
    encounter::RealmBattleRequest drownReq;
    drownReq.realm = "Celtic/Plains";
    drownReq.section = "CPsec01";
    drownReq.summonRoster = {17}; // Crocodile (amphibious swimmingAbility == 3)
    drownReq.initialGuards = {{17, 0}, {17, 1}};
    drownReq.poolCapacity = 8;
    drownReq.humanPlayer = true;
    drownReq.enableFullSpellbook = true;
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, drownReq));
    require(profile.pe32WaterDrowning == game::canonicalPe32WaterDrowningConfig(),
            "retail chaos.cfg water/drowning/SelectTolerence parsed");
    require(profile.pe32RecoveryTimers == game::canonicalPe32RecoveryTimersConfig(),
            "retail chaos.cfg PoisonDelay=4, MRDelay=60->25, AlignDrift=128 parsed");
    require(profile.pe32SpeechBox == game::canonicalPe32SpeechBoxConfig(),
            "retail chaos.cfg 3-tier SPEECH_BOX parsed");
    require(profile.native.maintenance.poisonInterval == 4u,
            "maintenance.poisonInterval matches retail PoisonDelay=4");

    // Raise map waterLevel above both slot 0 (land wizard, swimmingAbility!=3)
    // and slot 2 (Crocodile guard, swimmingAbility==3): only non-aquatic drowns.
    const auto &wiz0 = profile.initial.world.creatures.at(0);
    const auto &croc = profile.initial.world.creatures.at(2);
    require(wiz0.movementKind != 3u, "wizard is non-aquatic");
    require(croc.movementKind == 3u, "crocodile is aquatic (swimmingAbility == 3)");
    const int submergeLevel =
        std::max(wiz0.ai.position.z + int(std::max(1u, wiz0.height)),
                 croc.ai.position.z + int(std::max(1u, croc.height))) + 2;
    profile.waterLevel = unsigned(submergeLevel);
    auto live = encounter::createLive(profile, 17);
    const unsigned wizHpBefore = live.continuation().world.creatures.at(0).ai.health;
    const unsigned crocHpBefore = live.continuation().world.creatures.at(2).ai.health;
    live.step();
    const unsigned wizHpAfter = live.continuation().world.creatures.at(0).ai.health;
    const unsigned crocHpAfter = live.continuation().world.creatures.at(2).ai.health;
    require(wizHpBefore - wizHpAfter == unsigned(profile.pe32WaterDrowning.rateOfDrowning),
            "submerged non-aquatic unit takes exact -RateOfDrowning HP/tick");
    require(crocHpAfter == crocHpBefore,
            "amphibious/aquatic unit (swimmingAbility == 3) never drowns");
  }

  // 8. Stage-3 512B-1KB combat/damage/stun/teleport/resurrect guard parity
  //    (GAP-512B-13, GAP-512B-21, GAP-512B-38, GAP-512B-39).
  {
    namespace rc = reconstruction::combat;
    // 8a. GAP-512B-13 portable ApplyDirectDamage (0x00514990):
    {
      rc::State st;
      st.health = 50;
      st.credit = {10, 20};
      rc::Inputs in;
      in.baseMaximum = 50;
      in.contributions = true;
      in.creditAvailable = {true, true};
      in.feedbackValue = 7;
      in.speciesKind = 24; // Wizard species -> 2x credit
      in.specialDefeatBranch = true;
      in.manaFp8 = 12u << 8;
      in.popFlag = true;
      const auto rDefeat = rc::apply(st, in, rc::Entry::directDamage, 80);
      require(rDefeat.state.health == 50u,
              "GAP-512B-13 specialDefeatBranch preserves health and skips behavior-5 death");
      require(std::any_of(rDefeat.events.begin(), rDefeat.events.end(),
                          [](const rc::Event &e) {
                            return e.kind == rc::Effect::specialDefeat;
                          }),
              "GAP-512B-13 specialDefeat event emitted");
      require(std::none_of(rDefeat.events.begin(), rDefeat.events.end(),
                           [](const rc::Event &e) {
                             return e.kind == rc::Effect::behavior && e.a == 5u;
                           }),
              "GAP-512B-13 specialDefeat skips behavior 5");
      require(std::any_of(rDefeat.events.begin(), rDefeat.events.end(),
                          [](const rc::Event &e) {
                            return e.kind == rc::Effect::feedback && e.a == 0u &&
                                   e.b == 12u && e.c == 1u;
                          }),
              "GAP-512B-13 lethal feedback carries mana>>8 and popFlag");
      require(rDefeat.state.credit[0] == 24u && rDefeat.state.credit[1] == 34u,
              "GAP-512B-13 wizard victim doubles AI task credit (+14)");

      // Lucifer's Farewell lethal branch skips behavior 5
      rc::Inputs inLuc = in;
      inLuc.specialDefeatBranch = false;
      inLuc.lucifersFarewell = true;
      inLuc.speciesKind = 17; // ordinary species -> 1x credit
      const auto rLuc = rc::apply(st, inLuc, rc::Entry::directDamage, 80);
      require(rLuc.state.health == 0u, "GAP-512B-13 Lucifer lethal zeroes health");
      require(std::any_of(rLuc.events.begin(), rLuc.events.end(),
                          [](const rc::Event &e) {
                            return e.kind == rc::Effect::lucifersFarewell;
                          }),
              "GAP-512B-13 lucifersFarewell event emitted");
      require(std::none_of(rLuc.events.begin(), rLuc.events.end(),
                           [](const rc::Event &e) {
                             return e.kind == rc::Effect::behavior && e.a == 5u;
                           }),
              "GAP-512B-13 Lucifer lethal skips behavior 5");
      require(rLuc.state.credit[0] == 17u && rLuc.state.credit[1] == 27u,
              "GAP-512B-13 non-wizard victim gets 1x AI task credit (+7)");

      // Airborne stationary death emits airborneFallDeath instead of behavior 5
      rc::Inputs inAir = inLuc;
      inAir.lucifersFarewell = false;
      inAir.airborneStationary = true;
      const auto rAir = rc::apply(st, inAir, rc::Entry::directDamage, 80);
      require(std::any_of(rAir.events.begin(), rAir.events.end(),
                          [](const rc::Event &e) {
                            return e.kind == rc::Effect::airborneFallDeath;
                          }),
              "GAP-512B-13 airborne stationary death emits airborneFallDeath");
      require(std::none_of(rAir.events.begin(), rAir.events.end(),
                           [](const rc::Event &e) {
                             return e.kind == rc::Effect::behavior && e.a == 5u;
                           }),
              "GAP-512B-13 airborne stationary death skips behavior 5");
    }

    // 8b. Live GAP-512B-13, GAP-512B-21, GAP-512B-38, GAP-512B-39 via encounter runtime:
    encounter::RealmBattleRequest pReq;
    pReq.realm = "Celtic/Plains";
    pReq.section = "CPsec01";
    pReq.summonRoster = {17};
    pReq.initialGuards = {{17, 0}, {17, 1}};
    pReq.poolCapacity = 10;
    pReq.humanPlayer = true;
    pReq.enableFullSpellbook = true;
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, pReq));
    profile.spellCfg[52].loaded = true;
    profile.spellCfg[52].data1 = 80; // Custom SPELL_52.Data1 (not hardcoded 75)
    profile.spellCfg[79].loaded = true;
    profile.spellCfg[79].data1 = 2;

    // Helper to build a live Continuation + OwnedCreatureCommands + Combat adapter
    auto live = encounter::createLive(profile, 17);
    auto makeTestCommands = [](command_session::Continuation &cont) {
      auto execSvcs = [](unsigned) {
        rc::ExecutionServices s;
        s.behavior = [](rc::AutonomousCreature &a, unsigned beh) { a.ai.behavior = beh; };
        s.action = [](rc::AutonomousCreature &a, unsigned act) { a.ai.action = act; };
        s.releaseEffect = [](std::uint32_t) {};
        s.restoreColor = [](unsigned) {};
        s.peerEngagement = [](rc::AutonomousCreature &peer, unsigned) {
          if (peer.ai.incoming > 0u)
            --peer.ai.incoming;
        };
        return s;
      };
      auto idleSvcs = [](unsigned) {
        rc::BehaviorExecutionServices b;
        b.immediate = [](rc::AutonomousCreature &) { return false; };
        b.interaction = [](rc::AutonomousCreature &) { return false; };
        b.follow = [](rc::AutonomousCreature &) { return false; };
        b.queue = [](rc::AutonomousCreature &) { return false; };
        b.blocked = [](rc::AutonomousCreature &) { return false; };
        b.rangedOpponent = [](rc::AutonomousCreature &) { return false; };
        b.action = [](rc::AutonomousCreature &a, unsigned act) { a.ai.action = act; };
        b.behavior = [](rc::AutonomousCreature &a, unsigned beh) { a.ai.behavior = beh; };
        b.restoreForm = [](rc::AutonomousCreature &, unsigned) {};
        b.reset = [](rc::AutonomousCreature &a) { a.ai.behavior = 1u; };
        b.beginMotion = [](rc::AutonomousCreature &) {};
        b.ranged = [](rc::AutonomousCreature &) {};
        b.maintainTarget = [](rc::AutonomousCreature &) {};
        return b;
      };
      rc::OwnedCreatureCommands out(
          cont.world, cont.execution, cont.bindings, execSvcs, idleSvcs,
          [](unsigned) { return rc::FollowServices{}; }, execSvcs,
          [](rc::AutonomousCreature &a, unsigned beh) { a.ai.behavior = beh; },
          [](rc::AutonomousCreature &) {}, [](unsigned) {},
          [](rc::AutonomousCreature &peer, bool) {
            if (peer.ai.incoming > 0u)
              --peer.ai.incoming;
          });
      out.installBodies([](rc::AutonomousCreature &, unsigned, rc::OwnedCreatureCommands &) {},
                        /*original=*/true);
      return out;
    };
    auto c = live.continuation();
    auto cmds = makeTestCommands(c);
    auto pShared = std::make_shared<encounter::Profile>(profile);
    encounter::combat_detail::Combat combat(c, pShared);
    combat.setCommands(&cmds);

    // (1) GAP-512B-38: BeginStun live adapter (savedHeight, form=1, action-20 alternateTarget, release effects)
    {
      auto &guard0 = c.world.creatures.at(2);
      auto &guard1 = c.world.creatures.at(3);
      guard0.ai.flying = 1u;
      guard0.ai.position.z = 2;
      guard0.mode = 0u;
      guard0.form = 0u;
      combat.stun(guard0, 20u, 1u);
      require(guard0.ai.behavior == 16u, "GAP-512B-38 airborne stun enters behavior 16");
      require(c.movement.at(2).landingKind == 2u,
              "GAP-512B-38 airborne stun persists savedHeight into landingKind");

      // Form override writes a.form = 1 back
      guard0.ai.flying = 0u;
      guard0.ai.behavior = 1u;
      guard0.mode = 0u;
      guard0.form = 2u;
      combat.stun(guard0, 15u, 1u);
      require(guard0.form == 1u && guard0.mode == 1u,
              "GAP-512B-38 form-override stun persists a.form=1 and mode");

      // Grounded stun with action==20 disengages alternateTarget & releases route/order effects without throwing
      guard0.form = 0u;
      guard0.mode = 0u;
      guard0.ai.behavior = 3u;
      guard0.ai.engaged = 1u;
      guard0.ai.action = 20u;
      guard0.ai.target = 0; // primary target (should NOT be decremented)
      guard0.alternateTarget = 3; // guard1 (SHOULD be decremented)
      c.world.creatures.at(0).ai.incoming = 5u;
      guard1.ai.incoming = 2u;
      c.execution.at(2).routeEffect = 99u;
      rc::CreatureOrder moveOrd;
      moveOrd.kind = 2u;
      moveOrd.effect = 100u;
      c.execution.at(2).orders = {moveOrd};
      combat.stun(guard0, 18u, 0u);
      require(guard0.ai.engaged == 0u, "GAP-512B-38 action-20 stun clears engaged");
      require(guard1.ai.incoming == 1u,
              "GAP-512B-38 action-20 stun decrements alternateTarget.incoming");
      require(c.world.creatures.at(0).ai.incoming == 5u,
              "GAP-512B-38 action-20 stun leaves primary target.incoming untouched");
      require(!c.execution.at(2).routeEffect.has_value() &&
                  !c.execution.at(2).orders[0].effect.has_value(),
              "GAP-512B-38 stun releases move-marker and queued kind-2 effects without throwing");
    }

    // (2) GAP-512B-13 live: airborne stationary death -> behavior 16 + landingKind; Lucifer's Farewell scaled blast
    {
      auto &guard0 = c.world.creatures.at(2);
      guard0.ai.active = true;
      guard0.ai.health = 20u;
      guard0.ai.flying = 1u;
      guard0.ai.motion = false;
      guard0.ai.behavior = 1u;
      guard0.ai.position.z = 3;
      guard0.mode = 0u;
      c.movement.at(2).landingKind = 0u;
      combat.health(guard0, rc::Entry::defendedDamage, 50, 1, 3, true);
      require(guard0.ai.health == 0u, "GAP-512B-13 airborne death zeroes health");
      require(guard0.ai.behavior == 16u,
              "GAP-512B-13 airborne stationary death transitions to behavior 16 (0x00521670)");
      require(c.movement.at(2).landingKind == 3u,
              "GAP-512B-13 airborne stationary death records Z into landingKind");

      // Lucifer's Farewell: status78c=25 -> min(150, 25*2 + 50) = 100 damage (not flat 50)
      auto &bomb = c.world.creatures.at(2);
      auto &bystander = c.world.creatures.at(3);
      bomb.ai.active = true;
      bomb.ai.health = 10u;
      bomb.ai.flying = 0u;
      bomb.ai.behavior = 1u;
      bomb.ai.owner = 0;
      bystander.ai.active = true;
      bystander.ai.health = 200u;
      bystander.ai.owner = 0; // same team as bomb -> damaged under originalRules (0x520100)
      bystander.ai.position = bomb.ai.position;
      c.maintenance.at(2).status78c = 25u;
      c.maintenance.at(2).damageEffect = 2u;
      if (c.native.wizards) {
        c.native.wizards->economy.originalRules = true;
        if (c.native.wizards->spellMeta.size() > 79u) {
          c.native.wizards->spellMeta[79].damage = 50;
          c.native.wizards->spellMeta[79].strength = 8;
        }
      }
      combat.health(bomb, rc::Entry::defendedDamage, 50, 1, -1, true);
      require(!bomb.ai.active, "GAP-512B-13 Lucifer bomb removed without corpse");
      require(bomb.ai.behavior != 5u, "GAP-512B-13 Lucifer death skips behavior 5");
      require(bystander.ai.health < 150u,
              "GAP-512B-13 Lucifer blast uses scaled min(150, status78c*scale+base)=100 and hits allies");
    }

    // (3) GAP-512B-21 live: performTeleport stun/form cleanup, landing fire hazard, & airborneDrop behavior-16 fallback
    {
      auto cTp = live.continuation();
      auto cmdsTp = makeTestCommands(cTp);
      auto &actor = cTp.world.creatures.at(2);
      actor.mode = 2u;
      cTp.execution.at(2).absorptionTimer = 25u;
      actor.form = 1u;
      actor.ai.flying = 1u;
      actor.flag104 = 1u;
      actor.blockDE3 = 1u;
      actor.block723 = 1u;
      cTp.execution.at(2).block962 = 1u;
      cTp.execution.at(2).block963 = 1u;
      cTp.maintenance.at(2).status819 = 30u;
      const auto dest = actor.ai.position;
      if (cTp.native.wizards) {
        command_session::NativeWizardEffect fireEf;
        fireEf.active = true;
        fireEf.spell = 58u;
        fireEf.extended = command_session::NativeExtendedEffect{};
        fireEf.extended->kind = command_session::NativeExtendedEffectKind::persistentZone;
        fireEf.extended->aim = dest;
        fireEf.extended->radius = 2u;
        fireEf.extended->owner = 1u;
        cTp.native.wizards->effects.push_back(fireEf);
      }
      const bool tpOk = encounter::performTeleport(cTp, profile, cmdsTp, 2u, dest);
      require(tpOk, "GAP-512B-21 performTeleport succeeds");
      require(actor.mode == 0u && cTp.execution.at(2).absorptionTimer == 0u,
              "GAP-512B-21 performTeleport clears stun mode and absorptionTimer");
      require(actor.form == 0u && cTp.maintenance.at(2).status819 == 0u &&
                  actor.ai.flying == 0u && actor.flag104 == 0u,
              "GAP-512B-21 performTeleport drains form/Levitate and clears saved flag104");
      require(actor.blockDE3 == 0u && actor.block723 == 0u &&
                  cTp.execution.at(2).block962 == 0u &&
                  cTp.execution.at(2).block963 == 0u,
              "GAP-512B-21 performTeleport clears forced-move flags");
      require(cTp.maintenance.at(2).status744 > 0u,
              "GAP-512B-21 performTeleport runs 0x51aa30 landing fire ignition");

      // Airborne drop (+0x718) onto high air cell enters falling behavior 16
      const int highZ = std::min(cTp.world.dimensions.z - 1, actor.ai.position.z + 2);
      const rc::Cell airDest{actor.ai.position.x, actor.ai.position.y, highZ};
      if (highZ > actor.ai.position.z) {
        actor.flag104 = 0u;
        actor.ai.behavior = 1u;
        (void)encounter::performTeleport(cTp, profile, cmdsTp, 2u, airDest, /*airborneDrop=*/true);
        if (actor.ai.position.z == highZ) {
          require(actor.flag104 == 0u, "GAP-512B-21 airborneDrop restores flag104=0");
          require(actor.ai.behavior == 16u,
                  "GAP-512B-21 airborneDrop onto unsupported cell enters falling behavior 16");
          require(cTp.movement.at(2).landingKind == unsigned(highZ),
                  "GAP-512B-21 airborneDrop records landing Z into landingKind");
        }
      }
    }

    // (4) GAP-512B-39 live: Creature::Resurrect living-target undead conversion + dynamic SPELL[52].Data1 + stun preserve
    {
      auto cRes = live.continuation();
      auto cmdsRes = makeTestCommands(cRes);
      auto &livingTarget = cRes.world.creatures.at(3);
      livingTarget.ai.active = true;
      livingTarget.ai.health = 100u;
      livingTarget.ai.physical = 0u;
      cRes.maintenance.at(3).random98 = 0u;
      const bool convOk = encounter::performSpecialSummon(
          cRes, profile, cmdsRes, 0u, 52u, 3u, livingTarget.ai.position);
      require(convOk, "GAP-512B-39 living-target undead conversion succeeds");
      require(livingTarget.ai.health == 80u,
              "GAP-512B-39 living conversion scales HP by dynamic SPELL[52].Data1 (80%)");
      require(livingTarget.ai.physical == 1u && cRes.maintenance.at(3).random98 == 1u,
              "GAP-512B-39 living conversion sets +0xf8 and +0x98 flags");

      // Phase 2 dead-corpse revival uses dynamic SPELL[52].Data1 (80 - 20 = 60% at corpseB=1)
      // and preserves stunned behavior == 8
      encounter::combat_detail::Combat resCombat(cRes, pShared);
      resCombat.setCommands(&cmdsRes);
      auto &corpse = cRes.world.creatures.at(2);
      command_session::NativeCreatureGeometry gRes(cRes, profile.native);
      gRes.reserve(corpse, corpse.ai.position, false);
      corpse.ai.active = true;
      corpse.ai.health = 0u;
      corpse.ai.maximumHealth = 100u;
      corpse.ai.corpseA = 10u;
      corpse.ai.corpseB = 1u;
      corpse.ai.behavior = 8u;
      corpse.mode = 1u;
      cRes.maintenance.at(2).animation8bd = 1u;
      resCombat.handleMaintenanceOwnerEvent(corpse, 1u);
      require(corpse.ai.health == 60u,
              "GAP-512B-39 Phase 2 reads dynamic SPELL[52].Data1 (80 - 80/4 = 60%)");
      require(corpse.ai.behavior == 8u && corpse.mode == 1u,
              "GAP-512B-39 Phase 2 preserves stunned behavior 8 on owner transfer");
    }
  }

  // 9. GAP-12 (RegionalGraph Category-3 underwater Z-clamp) &
  //    Option-2 native_providers.cpp parity (GAP-512B-23, 37, 46, 47, 50, 58).
  {
    namespace rc = reconstruction::combat;
    // 9a. GAP-12: TestConnectionClearance (0x0053ce50) & ProbeClearance (0x005416d0)
    //     group == 2 (PE32 category 3 -> clearance[6..8], SwimmingAbility == 2)
    //     underwater Z-clamp to s.boundary - height + explicit budget override.
    {
      std::array<rc::RegionalCreatureShape, 28> shapes{};
      shapes[10] = {2, 1, 2}; // height=2, width=1, SwimmingAbility==2
      shapes[11] = {3, 1, 2}; // height=3, width=1, SwimmingAbility==2

      std::vector<int> probedFromZ;
      std::vector<int> probedToZ;
      int seenRouteBudget = 0;
      rc::RegionalGraphServices svcs;
      svcs.dimensions = {16, 16, 10};
      svcs.boundary = 6; // waterLevel = 6
      svcs.legal = [&](rc::Cell q, const reconstruction::CreatureMovementParameters &) {
        return q.z >= 0 && q.z < 10;
      };
      svcs.move = [&](rc::Cell a, rc::Cell b,
                      const reconstruction::CreatureMovementParameters &) {
        return a.z == b.z && std::abs(a.x - b.x) <= 1 && std::abs(a.y - b.y) <= 1;
      };
      svcs.route = [&](rc::Cell a, rc::Cell b,
                       const reconstruction::CreatureMovementParameters &, int &budget) {
        seenRouteBudget = budget;
        probedFromZ.push_back(a.z);
        probedToZ.push_back(b.z);
        return std::vector<rc::Cell>{a, b};
      };
      svcs.resumeRoute = [&](rc::Cell a, rc::Cell b,
                             const reconstruction::CreatureMovementParameters &,
                             int &budget, bool, rc::NavigationProbeState &) {
        probedFromZ.push_back(a.z);
        probedToZ.push_back(b.z);
        budget -= 1;
        return std::vector<rc::Cell>{a, b};
      };

      // Force A* fallback by placing endpoints 2 tiles apart where greedy move rejects x==4
      svcs.move = [](rc::Cell, rc::Cell,
                     const reconstruction::CreatureMovementParameters &) {
        return false;
      };
      rc::RegionConnection conn{};
      conn.destination = 1;
      conn.clearance.fill(0);
      // from.z = 2 (< boundary=6) -> clamped to 6 - height (4 for h=2, 3 for h=3)
      // to.z = 7 (>= boundary=6) -> kept at 7!
      rc::probeNavigationConnectionClearance(
          {2, 2, 2}, {4, 2, 7}, /*group=*/2, /*width=*/1, /*free=*/0, /*kind=*/2,
          shapes, /*adjustment=*/0, conn, svcs, /*explicitBudget=*/19);
      require(conn.clearance[6] == 1 && conn.clearance[7] == 3,
              "GAP-12 TestConnectionClearance writes clearance[6..7] for group 2");
      require(probedFromZ.size() >= 2u && probedFromZ[0] == 4 && probedFromZ[1] == 3,
              "GAP-12 submerged from.z clamped to waterLevel - height (6-2=4, 6-3=3)");
      require(probedToZ[0] == 7 && probedToZ[1] == 7,
              "GAP-12 above-water to.z >= boundary preserved");
      require(seenRouteBudget > 0 && seenRouteBudget <= 19,
              "GAP-12 explicit nonzero budget override honored (0x0053cfe6, direct route charges <= 1 unit)");

      // Contrast with default explicitBudget == 0 (uses 62 + adjustment):
      seenRouteBudget = 0;
      rc::RegionConnection defaultConn{};
      defaultConn.destination = 1;
      defaultConn.clearance.fill(0);
      rc::probeNavigationConnectionClearance(
          {2, 2, 2}, {4, 2, 7}, /*group=*/2, /*width=*/1, /*free=*/0, /*kind=*/2,
          shapes, /*adjustment=*/0, defaultConn, svcs, /*explicitBudget=*/0);
      require(seenRouteBudget >= 60,
              "GAP-12 default explicitBudget=0 uses standard 62-unit budget");

      // Maintenance ProbeClearance (0x005416d0) group == 2 underwater Z-clamp:
      probedFromZ.clear();
      probedToZ.clear();
      rc::NavigationMaintenance maint{};
      maint.other = 1;
      int budget = 25;
      const bool done = rc::probeNavigationMaintenanceClearance(
          {2, 2, 1}, {4, 2, 2}, /*group=*/2, /*width=*/1, /*free=*/0, /*kind=*/2,
          /*reset=*/true, budget, maint, shapes, svcs);
      require(done, "GAP-12 maintenance ProbeClearance completes");
      require(maint.working.clearance[6] == 1 && maint.working.clearance[7] == 3,
              "GAP-12 maintenance ProbeClearance records clearance[6..7]");
      require(probedFromZ.size() >= 2u && probedFromZ[0] == 4 && probedFromZ[1] == 3 &&
                  probedToZ[0] == 4 && probedToZ[1] == 3,
              "GAP-12 maintenance ProbeClearance clamps both submerged endpoints to waterLevel - height");
    }

    // 9b. Option-2 native_providers.cpp (GAP-512B-23, 37, 46, 47, 50, 58):
    //     Verify OrientToFineCoord (animationKind 2/3 & block855), SelectAttackAnimation
    //     with Gooey Blob (kind 26), Excalibur overlay damage (SPELL[83].Damage),
    //     Hell Hound DeathEnvironment explosionBase/Scale/Mode, and DisplaceRouteBlocker
    //     diagnostic flag all execute cleanly without throwing.
    {
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Plains";
      req.section = "CPsec01";
      req.summonRoster = {17};
      req.initialGuards = {{17, 0}, {17, 1}};
      req.poolCapacity = 8;
      req.humanPlayer = true;
      req.enableFullSpellbook = true;
      auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      auto live = encounter::createLive(profile, 17);

      // Step with animationKind == 2, 3, and block855 == 1 (GAP-512B-50) +
      // route.diagnostic == 1 (GAP-512B-58) + Excalibur animationKind == 1 (GAP-512B-46/37):
      live.mutate([&](command_session::Continuation &c) {
        c.native.route.diagnostic = 1u;
        auto &g0 = c.world.creatures.at(2);
        auto &g1 = c.world.creatures.at(3);
        g0.animationKind = 3u;
        c.execution.at(2).block855 = 1u;
        g1.animationKind = 2u;
        // Also link a Gooey Blob (kind 26) object at g0.destination to exercise
        // SelectAttackAnimation object lookup (GAP-512B-47).
        const auto d = c.world.dimensions;
        if (d.x > 0 && d.y > 0 && d.z > 0) {
          if (c.actions.objects.heads.empty())
            c.actions.objects.heads.assign(
                std::size_t(d.x) * std::size_t(d.y) * std::size_t(d.z), 0xffffu);
          const auto pos = g0.ai.position;
          const std::size_t idx =
              (std::size_t(pos.z) * std::size_t(d.y) + std::size_t(pos.y)) *
                  std::size_t(d.x) +
              std::size_t(pos.x);
          if (idx < c.actions.objects.heads.size()) {
            const std::uint16_t objIdx = std::uint16_t(c.actions.objects.objects.size());
            rc::ActionObject blobObj{};
            blobObj.kind = 26u;
            blobObj.next = c.actions.objects.heads[idx];
            c.actions.objects.objects.push_back(blobObj);
            c.actions.objects.heads[idx] = objIdx;
          }
        }
        // Trigger Excalibur SPELL[83] damage config & Hell Hound (type 8) death explosion
        // via DeathBehavior (GAP-512B-23):
        if (c.native.wizards && c.native.wizards->spellMeta.size() > 83u) {
          c.native.wizards->spellMeta[79u].damage = 50;
          c.native.wizards->spellMeta[79u].strength = 8;
          c.native.wizards->spellMeta[83u].damage = 18;
        }
      });
      for (int t = 0; t < 5; ++t)
        live.step();

      // Verify direct Hell Hound DeathEnvironment explosion power via nativeProviders (GAP-512B-23):
      auto cDeath = live.continuation();
      int observedExplosionPower = 0;
      unsigned observedExplosionMode = 0u;
      auto hooksFactory = command_session::nativeProviders(
          profile.native, [&](command_session::Continuation &) {
            command_session::NativeConsequences fx;
            fx.death.explode = [&](rc::AutonomousCreature &, int power, unsigned mode) {
              observedExplosionPower = power;
              observedExplosionMode = mode;
            };
            fx.death.releaseReference = [](rc::AutonomousCreature &) {};
            fx.death.remove = [](rc::AutonomousCreature &a) { a.ai.active = false; };
            return fx;
          });
      auto hooks = hooksFactory(cDeath);
      rc::OwnedCreatureCommands cmdsDeath(
          cDeath.world, cDeath.execution, cDeath.bindings, hooks.execution,
          hooks.idle, hooks.follow, hooks.queue,
          [](rc::AutonomousCreature &, unsigned) {},
          [](rc::AutonomousCreature &) {}, [](unsigned) {}, hooks.peer);
      cmdsDeath.installBodies(hooks.commandBodies, /*original=*/true);
      auto &hh = cDeath.world.creatures.at(2);
      hh.ai.active = true;
      hh.ai.type = 8u; // Hell Hound
      hh.ai.health = 0u;
      hh.ai.behavior = 5u;
      hh.ai.action = 19u; // death animation complete -> triggers 0x50d601 explosion
      hh.ai.corpseA = 0u;
      hh.ai.corpseB = 0u;
      cDeath.maintenance.at(2).status78c = 30u; // 30 * 2 + 50 = 110 (<= 150)
      hooks.commandBodies(hh, 5u, cmdsDeath);
      require(observedExplosionPower == 110 && observedExplosionMode == 8u,
              "GAP-512B-23 DeathBehavior populates explosionBase=50, scale=2, mode=8 -> power=110");

      // Clamp at 150 when status78c * 2 + 50 > 150 (0x0050d61d):
      observedExplosionPower = 0;
      cDeath.maintenance.at(2).status78c = 80u; // 80 * 2 + 50 = 210 -> clamped to 150
      hooks.commandBodies(hh, 5u, cmdsDeath);
      require(observedExplosionPower == 150,
              "GAP-512B-23 DeathBehavior clamps Hell Hound explosion power at 150");
    }
  }

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  std::cout << "native-realm-battle-test PASS:"
            << " recycle=Basilisk(1x3)->Centaur(2x4,gen2)"
            << " all_species=9/9"
            << " mps_power_regen=ok"
            << " battle_realms=6"
            << " battle_ticks=" << totalBattleTicks
            << " ai_casts=" << totalCasts
            << " ai_summons=" << totalSummons
            << " hits=" << totalHits
            << " total_ms=" << totalMs << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-realm-battle-test FAIL: " << error.what() << '\n';
  return 1;
}
