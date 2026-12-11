#include "../apps/command-session/native_geometry.hpp"
#include "../apps/command-session/native_owner_planner.hpp"
#include "../apps/command-session/native_owner_sources.hpp"
#include "../apps/command-session/native_regional.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/wizards.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../reconstruction/creature-ai/owner_task_inputs.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
namespace cs = mnm::command_session;
namespace en = mnm::encounter;
namespace game = mnm::game;
namespace {
int mixedTaskLifecycle(const std::filesystem::path &install) {
  auto p = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  en::enableRegionalNavigation(p);
  const unsigned seed = 42;
  en::enableOwnerPlanner(p, install / "AI/Brain.dat", seed);
  auto check = [](bool condition, const char *reason) {
    if (!condition)
      throw std::runtime_error(reason);
  };
  auto reject = [&](auto action) {
    bool failed = false;
    try {
      action();
    } catch (const std::invalid_argument &) {
      failed = true;
    }
    check(failed, "invalid mixed continuation was accepted");
  };
  check(cs::encode(p.initial).at(4) == 23, "mixed CMD1 version");
  reject([&] { (void)cs::encode(p.initial, 22); });
  reject([&] { (void)cs::encode(p.initial, 21); });
  reject([&] { (void)cs::encode(p.initial, 20); });
  auto bad = p.initial;
  bad.native.wizards->mixed->pendingRoots = {99};
  reject([&] { (void)cs::encode(bad); });
  bad = p.initial;
  ++bad.native.worldSummonGenerations->at(6);
  reject([&] { (void)cs::encode(bad); });

  std::optional<cs::model::OwnerGroupOrder> order;
  unsigned bornSlot = 0;
  auto session = en::create(p, seed, [&](const cs::NativeOwnerTaskExecution &visit) {
    const auto slot = visit.members.at(0);
    if (slot == bornSlot && visit.world.creatures.at(slot).ai.action != 8)
      order = visit.result.orders.at(0);
  });
  auto previous = cs::decode(session.world().state().systems);
  auto verifyResume = [&](const game::State &state) {
    game::World world(0);
    world.restore(game::decodeSnapshot(game::encodeSnapshot(state)));
    game::CreatureRuleSession resumed(std::move(world), en::runtime(p));
    auto expected = session;
    expected.step({});
    resumed.step({});
    check(game::encodeSnapshot(expected.world().state()) ==
              game::encodeSnapshot(resumed.world().state()),
          "mixed task checkpoint diverged");
  };
  auto legacy = p;
  legacy.initial.native.worldSummonGenerations.reset();
  auto v22 = en::create(legacy, seed);
  for (unsigned i = 0; i < 8; ++i)
    v22.step({});
  game::World v22World(0);
  v22World.restore(game::decodeSnapshot(game::encodeSnapshot(v22.world().state())));
  game::CreatureRuleSession v22Resume(std::move(v22World), en::runtime(p));
  v22.step({});
  v22Resume.step({});
  const auto v22State = cs::decode(v22Resume.world().state().systems);
  check(v22Resume.world().state().systems.at(4) == 22 &&
            v22State.native.wizards->summons &&
            !v22State.native.worldSummonGenerations &&
            game::encodeSnapshot(v22Resume.world().state()) ==
                game::encodeSnapshot(v22.world().state()),
        "v22 combined checkpoint changed summon ownership");
  legacy.initial.native.mixedSummonSources.reset();
  auto v21 = en::create(legacy, seed);
  v21.step({});
  game::World v21World(0);
  v21World.restore(game::decodeSnapshot(game::encodeSnapshot(v21.world().state())));
  game::CreatureRuleSession v21Resume(std::move(v21World), en::runtime(p));
  for (unsigned i = 0; i < 12; ++i) {
    v21.step({});
    v21Resume.step({});
  }
  const auto v21State = cs::decode(v21Resume.world().state().systems);
  check(v21Resume.world().state().systems.at(4) == 21 &&
            v21State.native.wizards->summons &&
            !v21State.native.mixedSummonSources &&
            game::encodeSnapshot(v21Resume.world().state()) ==
                game::encodeSnapshot(v21.world().state()),
        "v21 combined checkpoint changed source admission");
  legacy.initial.native.wizards->mixed.reset();
  auto legacySession = en::create(legacy, seed);
  legacySession.step({});
  game::World oldWorld(0);
  oldWorld.restore(game::decodeSnapshot(game::encodeSnapshot(legacySession.world().state())));
  game::CreatureRuleSession oldResume(std::move(oldWorld), en::runtime(p));
  legacySession.step({});
  oldResume.step({});
  check(oldResume.world().state().systems.at(4) == 20 &&
            game::encodeSnapshot(oldResume.world().state()) ==
                game::encodeSnapshot(legacySession.world().state()),
        "v20 combined checkpoint changed scheduling mode");

  unsigned movementSerial = 0, summonSerial = 0;
  unsigned birthFrame = 0, installedFrame = 0, issuedFrame = 0, movedFrame = 0;
  unsigned bornGeneration = 0;
  unsigned movingSummonSerial = 0, resumedTicks = 0;
  std::optional<game::CreatureRuleSession> bornResume;
  std::optional<cs::model::OwnerGroupOrder> installedOrder;
  auto followsOrder = [](const auto &actor, const auto &o) {
    if (o.stop)
      return false;
    if (o.kind == cs::model::OwnerHostileOrderKind::target)
      return actor.ai.target == o.target;
    return o.kind == cs::model::OwnerHostileOrderKind::move &&
           actor.destination == o.position;
  };
  bool pendingRestore = false, completionRestore = false, summonRetired = false;
  for (unsigned frame = 1; frame <= 192; ++frame) {
    order.reset();
    session.step({});
    const auto &state = session.world().state();
    const auto c = cs::decode(state.systems);
    const auto &planner = *c.native.ownerPlanner;
    const auto &wizard = *c.native.wizards;
    check(cs::encode(c) == state.systems, "mixed checkpoint roundtrip");
    check(wizard.mixed->driver.clock == int(frame), "mixed driver tick drift");
    std::set<unsigned> active;
    if (planner.activeSerial)
      active.insert(planner.activeSerial);
    for (const auto &source : wizard.controllers)
      if (source.active)
        check(active.insert(source.active->serial).second, "mixed serial collision");
    auto bornSource = [&](const auto &state, unsigned slot) {
      const auto &sources = *state.native.mixedSummonSources;
      return std::find_if(sources.begin(), sources.end(),
                          [=](const auto &source) { return source.actor == slot; });
    };
    const auto &sources = *c.native.mixedSummonSources;
    for (const auto &source : sources)
      if (source.activeSerial)
        check(active.insert(source.activeSerial).second, "mixed summon serial collision");

    if (bornResume) {
      bornResume->step({});
      ++resumedTicks;
      check(game::encodeSnapshot(bornResume->world().state()) == game::encodeSnapshot(state),
            "summon-to-movement resume diverged");
    }
    if (birthFrame && !movedFrame) {
      const auto source = bornSource(c, bornSlot);
      const auto prior = bornSource(previous, bornSlot);
      const auto &actor = c.world.creatures.at(bornSlot);
      if (source != sources.end() && source->activeSerial) {
        const auto serial = source->activeSerial;
        const bool sameTask = prior != previous.native.mixedSummonSources->end() &&
                              serial == prior->activeSerial;
        if (!sameTask) {
          installedFrame = frame;
          installedOrder.reset();
        }
        if (order && followsOrder(actor, *order)) {
          installedOrder = order;
          issuedFrame = frame;
        }
        if (sameTask && installedOrder && followsOrder(actor, *installedOrder) &&
            !(actor.ai.position == previous.world.creatures.at(bornSlot).ai.position)) {
          check(actor.ai.active && actor.ai.health &&
                    c.generations.at(bornSlot) == bornGeneration,
                "summoned actor identity changed");
          movedFrame = frame;
          movingSummonSerial = serial;
        }
      }
    }

    const auto oldSerial = previous.native.ownerPlanner->activeSerial;
    if (oldSerial && oldSerial == planner.activeSerial &&
        !(previous.world.creatures[planner.actor].ai.position ==
          c.world.creatures[planner.actor].ai.position))
      movementSerial = oldSerial;
    if (!pendingRestore && wizard.mixed->driver.current) {
      verifyResume(state);
      pendingRestore = true;
    }
    if (wizard.summons > previous.native.wizards->summons) {
      const auto completed = std::find_if(wizard.controllers.begin(), wizard.controllers.end(),
          [](const auto &source) {
            return source.active && source.active->spell == 17 &&
                   source.active->issued && source.executionComplete;
          });
      check(completed != wizard.controllers.end(), "birth has no completed kind 15 task");
      for (unsigned slot = 0; slot < c.world.creatures.size(); ++slot) {
        if (!wizard.usedSummonSlots[slot] || previous.native.wizards->usedSummonSlots[slot])
          continue;
        const auto &actor = c.world.creatures[slot];
        check(actor.ai.active && actor.ai.health &&
                  actor.ai.owner == c.world.creatures[completed->actor].ai.owner &&
                  bornSource(c, slot) != sources.end() &&
                  !bornSource(c, slot)->activeSerial,
              "kind 15 birth did not register its ordinary source");
        if (!birthFrame) {
          birthFrame = frame;
          bornSlot = slot;
          bornGeneration = c.generations.at(slot);
          game::World birthWorld(0);
          birthWorld.restore(game::decodeSnapshot(game::encodeSnapshot(state)));
          bornResume.emplace(std::move(birthWorld), en::runtime(p));
          bad = c;
          bad.native.mixedSummonSources->clear();
          reject([&] { (void)cs::encode(bad); });
        }
      }
      if (!summonSerial)
        summonSerial = completed->active->serial;
      if (!completionRestore) {
        verifyResume(state);
        completionRestore = true;
      }
    }
    if (summonSerial && !active.count(summonSerial))
      summonRetired = true;
    previous = c;
  }
  check(movementSerial != 0, "mixed kind 6 movement witness missing");
  check(summonSerial && movementSerial != summonSerial && summonRetired,
        "mixed kind 15 installation or retirement witness missing");
  check(pendingRestore, "mixed budget continuation witness missing");
  check(completionRestore, "mixed summon completion checkpoint missing");
  check(birthFrame && installedFrame > birthFrame && issuedFrame >= installedFrame &&
            movedFrame >= issuedFrame && movedFrame > installedFrame &&
            resumedTicks >= movedFrame - birthFrame && movingSummonSerial != summonSerial,
        "native summoned source has no resumed kind 6 movement witness");
  std::cout << "{\"success\":true,\"movement_serial\":" << movementSerial
            << ",\"summon_serial\":" << summonSerial
            << ",\"summon_retired\":true,\"pending_restore\":true,"
               "\"completion_restore\":true,\"legacy_restore\":true,\"v21_restore\":true,\"v22_restore\":true"
            << ",\"born_slot\":" << bornSlot << ",\"birth_tick\":" << birthFrame
            << ",\"summoned_kind6_serial\":" << movingSummonSerial
            << ",\"kind6_install_tick\":" << installedFrame
            << ",\"kind6_order_tick\":" << issuedFrame
            << ",\"kind6_move_tick\":" << movedFrame
            << ",\"birth_resume_ticks\":" << resumedTicks << "}\n";
  return 0;
}

int worldSourceLifecycle(const std::filesystem::path &install) {
  auto profile = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  en::enableRegionalNavigation(profile);
  constexpr unsigned seed = 42, slot = 6;
  en::enableOwnerPlanner(profile, install / "AI/Brain.dat", seed);
  auto check = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  auto source = [](const cs::Continuation &c) -> const cs::NativeOwnerPlanner * {
    for (const auto &p : *c.native.mixedSummonSources)
      if (p.actor == slot)
        return &p;
    return nullptr;
  };
  struct Death { unsigned tick = 0, serial = 0; } death;
  auto runtime = [&](const en::Profile &p) {
    return std::make_shared<const cs::Runtime>(
        p.initial, p.bytes,
        cs::nativeProviders(p.native, [&, lower = en::consequences(p)](auto &c) {
          auto fx = lower(c);
          fx.worldWork = [&, effects = fx](auto &commands) {
            en::advanceWizardWorld(c, p, commands, effects);
            const auto *planner = source(c);
            const auto &driver = c.native.wizards->mixed->driver;
            if (c.generations[slot] == 1 && planner && planner->activeSerial &&
                driver.current == slot && c.world.creatures[slot].ai.health) {
              death = {c.native.tick, planner->activeSerial};
              auto &actor = c.world.creatures[slot];
              effects.maintenance.health(actor, -int(actor.ai.health), 1, true);
              check(!actor.ai.health, "controlled native damage did not kill the summon");
            }
          };
          return fx;
        }));
  };
  game::CreatureRuleSession session(runtime(profile), profile.bytes, seed,
                                    unsigned(profile.initial.world.creatures.size()));
  const auto coldProfile = en::decodeInputs(profile.bytes);
  std::optional<game::CreatureRuleSession> resumed;
  unsigned checkpoint = 0, released = 0, reborn = 0, newSerial = 0;
  const game::Handle oldHandle{slot, 1};
  for (unsigned tick = 1; tick <= 240; ++tick) {
    session.step({});
    const auto &state = session.world().state();
    const auto c = cs::decode(state.systems);
    const auto &mixed = *c.native.wizards->mixed;
    const auto *planner = source(c);
    if (resumed) {
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(state),
            "World source resume diverged across death or reuse");
    } else if (!death.tick && planner && planner->activeSerial &&
               (mixed.driver.current || !mixed.driver.execution.empty())) {
      game::World world(0);
      world.restore(game::decodeSnapshot(game::encodeSnapshot(state)));
      resumed.emplace(std::move(world), runtime(coldProfile));
      checkpoint = tick;
    }
    if (death.tick == tick) {
      check(!planner && mixed.driver.current != slot &&
                std::find(mixed.pendingRoots.begin(), mixed.pendingRoots.end(), slot) ==
                    mixed.pendingRoots.end() &&
                std::find(mixed.driver.execution.begin(), mixed.driver.execution.end(), death.serial) ==
                    mixed.driver.execution.end(),
            "World retained a dead source or its pending work");
    }
    if (death.tick && !released && !c.world.creatures[slot].ai.active)
      released = tick;
    if (!reborn && c.generations[slot] == 2) {
      check(released && released < tick && planner && !planner->activeSerial &&
                planner->selection.reset && planner->features.empty() &&
                !planner->grouped->replanning->previous &&
                c.execution[slot].orders.empty() &&
                c.world.creatures[slot].ai.active && c.world.creatures[slot].ai.health &&
                !session.world().find(oldHandle) && session.world().find({slot, 2}),
            "reused source inherited state from the previous occupant");
      reborn = tick;
      game::CreatureIntent stale;
      stale.actor = oldHandle;
      stale.kind = game::CreatureOrderKind::clear;
      bool rejected = false;
      try {
        session.command(stale);
      } catch (const std::invalid_argument &) {
        rejected = true;
      }
      check(rejected, "retired World actor handle accepted a command");
    }
    if (reborn && planner && planner->activeSerial) {
      newSerial = planner->activeSerial;
      break;
    }
  }
  check(checkpoint && checkpoint < death.tick && death.tick <= released &&
            released < reborn && newSerial > death.serial,
        "World source fixture did not complete the death and reuse journey");
  std::cout << "{\"success\":true,\"slot\":" << slot
            << ",\"pending_checkpoint\":" << checkpoint << ",\"death_tick\":" << death.tick
            << ",\"release_tick\":" << released << ",\"rebirth_tick\":" << reborn
            << ",\"old_task_serial\":" << death.serial << ",\"new_task_serial\":" << newSerial
            << ",\"stale_handle_rejected\":true,\"byte_identical_resume\":true}\n";
  return 0;
}

int mixedGroupLifecycle(const std::filesystem::path &install) {
  auto profile = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  constexpr unsigned seed = 42, leader = 1, ally = 2, summon = 6;
  const std::vector<unsigned> initial{leader, ally}, full{leader, ally, summon},
                              survivors{ally, summon};
  en::enableRegionalNavigation(profile);
  auto &setup = profile.initial;
  auto &wing = setup.world.creatures[ally];
  cs::NativeCreatureGeometry geometry(setup, profile.native);
  const auto start = setup.world.creatures[leader].ai.position;
  const auto query = cs::nativeRegionalQuery(geometry, wing, {ally, wing.ai.owner, 0, 0});
  const auto services = cs::nativeRegionalServices(setup, profile.native, geometry, wing);
  auto region = [&](cs::model::Cell at) {
    return cs::model::lookupNavigationRegion(setup.native.regions, at, query,
                                            setup.world.dimensions, profile.native.boundary,
                                            0, 0, services);
  };
  geometry.reserve(wing, wing.ai.position, false);
  const int startRegion = region(start);
  int nearest = 32;
  std::optional<cs::model::Cell> stand;
  for (const auto &candidate : setup.native.regions) {
    const auto at = candidate.position;
    const int distance = cs::model::creatureDistance(start, at, setup.world.dimensions);
    if (distance < 10 || distance >= nearest ||
        !geometry.legal(wing, at) || !geometry.ground(wing, at))
      continue;
    const int memberRegion = region(at);
    if (memberRegion >= 0 && memberRegion != startRegion) {
      stand = at;
      nearest = distance;
    }
  }
  if (!stand)
    throw std::runtime_error("mixed group fixture needs a distant legal member stand");
  wing.ai.position = wing.ai.home = wing.destination = *stand;
  setup.execution[ally].roamHome = *stand;
  geometry.snap(wing, *stand);
  geometry.reserve(wing, *stand, true);
  en::enableOwnerPlanner(profile, install / "AI/Brain.dat", seed);
  en::enableMixedGroupPlanner(profile);
  profile.initial.native.wizards->planningAllocation = 1;
  auto check = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  auto reject = [&](auto action) {
    try {
      action();
    } catch (const std::invalid_argument &) {
      return;
    }
    throw std::runtime_error("invalid mixed group checkpoint was accepted");
  };
  check(profile.initial.native.ownerPlanner->members == initial &&
            cs::encode(profile.initial).at(4) == 24,
        "mixed group initial membership or wire version differs");
  reject([&] { (void)cs::encode(profile.initial, 23); });
  auto bad = profile.initial;
  bad.native.ownerPlanner->members.pop_back();
  reject([&] { (void)cs::encode(bad); });
  bad = profile.initial;
  bad.native.mixedGroupBase->back() = summon;
  reject([&] { (void)cs::encode(bad); });

  unsigned deathTick = 0, deathSerial = 0, threeSerial = 0, threeStarted = 0,
           survivorSerial = 0;
  auto runtime = [&](const en::Profile &p) {
    return std::make_shared<const cs::Runtime>(
        p.initial, p.bytes,
        cs::nativeProviders(p.native, [&, lower = en::consequences(p)](auto &c) {
          auto fx = lower(c);
          fx.verifyOwnerTask = [&](const cs::NativeOwnerTaskExecution &visit) {
            const auto &planner = *c.native.ownerPlanner;
            if (!threeSerial && visit.members == full &&
                visit.result.orders.size() == full.size()) {
              threeSerial = planner.activeSerial;
              threeStarted = unsigned(planner.grouped->replanning->previous->started);
            }
            if (visit.members == survivors && visit.result.orders.size() == survivors.size())
              survivorSerial = planner.activeSerial;
          };
          fx.worldWork = [&, effects = fx](auto &commands) {
            en::advanceWizardWorld(c, p, commands, effects);
            const auto &planner = *c.native.ownerPlanner;
            const auto &mixed = *c.native.wizards->mixed;
            if (c.native.tick > 44 && planner.members == full && planner.activeSerial &&
                mixed.driver.current == leader && !planner.selection.reset) {
              deathTick = c.native.tick;
              deathSerial = planner.activeSerial;
              auto &actor = c.world.creatures[leader];
              effects.maintenance.health(actor, -int(actor.ai.health), 1, true);
              check(!actor.ai.health, "controlled native damage did not kill the group leader");
            }
          };
          return fx;
        }));
  };
  game::CreatureRuleSession session(runtime(profile), profile.bytes, seed,
                                    unsigned(profile.initial.world.creatures.size()));
  auto coldProfile = en::decodeInputs(profile.bytes);
  coldProfile.initial.native.wizards->planningAllocation = 1;
  std::optional<game::CreatureRuleSession> resumed;
  unsigned joined = 0, checkpoint = 0, firstGroupTask = 0, continuedTicks = 0;
  bool multiMemberPath = false;
  for (unsigned tick = 1; tick <= 192; ++tick) {
    session.step({});
    const auto &state = session.world().state();
    const auto c = cs::decode(state.systems);
    const auto &planner = *c.native.ownerPlanner;
    const auto &wizard = *c.native.wizards;
    const auto &mixed = *wizard.mixed;
    if (resumed) {
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(state),
            "mixed group resume diverged across member loss");
      ++continuedTicks;
    }
    if (!joined && planner.members == full) {
      check(wizard.usedSummonSlots[summon] && c.world.creatures[summon].ai.active &&
                std::any_of(wizard.controllers.begin(), wizard.controllers.end(),
                            [](const auto &v) {
                              return v.actor == 0 && v.active && v.active->spell == 17 &&
                                     v.active->issued && v.executionComplete;
                            }),
            "kind 15 birth did not join the ordinary source");
      joined = tick;
    }
    if (joined) {
      const auto &solo = *c.native.mixedSummonSources;
      check(std::none_of(solo.begin(), solo.end(),
                        [](const auto &s) { return s.actor == summon; }),
            "grouped summon also received a singleton source");
    }
    if (!deathTick && planner.members == full) {
      multiMemberPath |= planner.grouped->memberCursor > 0;
      if (!firstGroupTask && threeSerial)
        firstGroupTask = threeSerial;
      if (!resumed && mixed.driver.current == leader && !planner.selection.reset) {
        game::World world(0);
        world.restore(game::decodeSnapshot(game::encodeSnapshot(state)));
        resumed.emplace(std::move(world), runtime(coldProfile));
        checkpoint = tick;
      }
    }
    if (deathTick == tick) {
      check(planner.members == survivors && planner.actor == ally &&
                planner.activeSerial == deathSerial && planner.selection.reset &&
                !planner.grouped->memberCursor && !planner.grouped->probe.search.initialized &&
                mixed.driver.current != leader &&
                std::find(mixed.pendingRoots.begin(), mixed.pendingRoots.end(), leader) ==
                    mixed.pendingRoots.end(),
            "World retained the old root or partial search after group member loss");
    }
    if (deathTick && survivorSerial == deathSerial)
      break;
  }
  const bool success = joined && firstGroupTask && threeStarted >= joined && multiMemberPath &&
      checkpoint && checkpoint < deathTick && continuedTicks >= deathTick - checkpoint &&
      survivorSerial == deathSerial;
  std::cout << "{\"success\":" << (success ? "true" : "false") << ",\"joined_at\":" << joined
            << ",\"first_group_task\":" << firstGroupTask
            << ",\"group_task_installed_at\":" << threeStarted
            << ",\"pending_checkpoint\":" << checkpoint << ",\"death_tick\":" << deathTick
            << ",\"task_at_death\":" << deathSerial
            << ",\"continuing_group_task\":" << survivorSerial
            << ",\"per_member_paths\":" << (multiMemberPath ? "true" : "false")
            << ",\"resume_ticks\":" << continuedTicks << "}\n";
  return success ? 0 : 1;
}

int automaticMixedLifecycle(const std::filesystem::path &install,
                            const std::filesystem::path &checkpointPath) {
  auto profile = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  constexpr unsigned seed = 42, summon = 6, allocation = 8;
  en::enableRegionalNavigation(profile);
  en::enableOwnerPlanner(profile, install / "AI/Brain.dat", seed);
  cs::prepareNativeMixedAutomaticSources(profile.initial, false);
  profile.initial.native.wizards->planningAllocation = allocation;
  auto check = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  const auto &initial = *profile.initial.native.ownerSources;
  for (unsigned slot : {1u, 2u}) {
    const auto leaf = initial.storage.sources.roots.at(slot)[0];
    check(leaf && !initial.storage.sources.graph.at(*leaf).parent,
          "automatic mixed encounter must start with independent sources");
  }
  auto encoded = cs::encode(profile.initial);
  check(!initial.storage.sources.roots.at(summon)[0] && encoded.at(4) == 25,
        "automatic mixed initial state differs");
  auto reject = [&](auto operation) {
    try {
      operation();
    } catch (const std::invalid_argument &) {
      return;
    }
    check(false, "legacy continuation accepted an automatic mixed graph");
  };
  reject([&] { (void)cs::encode(profile.initial, 24); });
  encoded.at(4) = 24;
  reject([&] { (void)cs::decode(encoded); });

  unsigned executedTick = 0;
  std::vector<unsigned> executedMembers;
  auto session = en::create(profile, seed, [&](const cs::NativeOwnerTaskExecution &visit) {
    if (visit.owner == 0 && visit.members.size() >= 2 &&
        std::find(visit.members.begin(), visit.members.end(), summon) != visit.members.end()) {
      executedTick = unsigned(visit.tick);
      executedMembers = visit.members;
    }
  });
  auto coldProfile = en::decodeInputs(profile.bytes);
  coldProfile.initial.native.wizards->planningAllocation = allocation;
  std::optional<game::CreatureRuleSession> resumed;
  struct PendingMerge {
    unsigned left, right, leftTask, rightTask, retirements;
    game::Bytes snapshot;
  };
  std::optional<PendingMerge> pending;
  std::vector<unsigned> retired;
  unsigned born = 0, checkpoint = 0, merged = 0, installed = 0, task = 0,
           resumeTicks = 0, previousMerges = 0;
  for (unsigned tick = 1; tick <= 224; ++tick) {
    session.step({});
    const auto &state = session.world().state();
    const auto c = cs::decode(state.systems);
    const auto &s = *c.native.ownerSources;
    const auto &wizard = *c.native.wizards;
    check(s.driver->clock == int(tick) && !wizard.mixed->driver.clock,
          "automatic mixed encounter ran more than one scheduler");
    if (resumed) {
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(state),
            "automatic mixed merge continuation diverged");
      ++resumeTicks;
    }
    if (!born && wizard.usedSummonSlots[summon]) {
      const auto leaf = s.storage.sources.roots.at(summon)[0];
      check(leaf && !s.storage.sources.graph.at(*leaf).parent &&
                wizard.summons && c.world.creatures.at(summon).ai.active,
            "kind 15 birth did not enter as an independent source");
      born = tick;
    }
    if (pending && s.merges > previousMerges && !merged)
      for (const auto &row : s.planners) {
        if (!row.planner || row.planner->owner != 0 || !row.planner->active ||
            std::find(row.planner->members.begin(), row.planner->members.end(), summon) ==
                row.planner->members.end())
          continue;
        const auto &storage = s.storage;
        const auto recipient = storage.sources.information.at(row.source).recipient;
        auto belongs = [&](unsigned root) {
          return root == row.source || storage.sources.graph.at(root).parent == row.source;
        };
        if (!belongs(pending->left) || !belongs(pending->right))
          continue;
        check(recipient && storage.sources.recipientRoot.at(*recipient) == row.source,
              "merged kind 6 source lost its task binding");
        for (auto source : {pending->left, pending->right}) {
          if (source == row.source)
            continue;
          check(!storage.sources.information.at(source).recipient &&
                    std::find(storage.pendingRoots.begin(), storage.pendingRoots.end(), source) ==
                        storage.pendingRoots.end(),
                "obsolete source retained task or queue ownership");
        }
        const auto saved = game::decodeSnapshot(pending->snapshot);
        if (!checkpointPath.empty())
          game::writeSnapshot(checkpointPath, saved);
        game::World world(0);
        world.restore(saved);
        resumed.emplace(std::move(world), en::runtime(coldProfile));
        resumed->step({});
        check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(state),
              "automatic mixed checkpoint diverged on the merge tick");

        for (auto serial : {pending->leftTask, pending->rightTask}) {
          const auto contains = [&](const auto &queue) {
            return std::find(queue.begin(), queue.end(), serial) != queue.end();
          };
          check(serial && !contains(s.driver->execution) && !contains(s.lastExecutions) &&
                    std::none_of(s.planners.begin(), s.planners.end(), [&](const auto &old) {
                      return old.planner && old.planner->activeSerial == serial;
                    }),
                "automatic merge left obsolete installed or queued work");
          retired.push_back(serial);
        }
        check(s.retirements >= pending->retirements + retired.size(),
              "automatic merge did not retire both previous tasks");
        checkpoint = tick - 1;
        resumeTicks = 1;
        merged = tick;
        installed = row.planner->activeSerial;
        break;
      }
    if (merged && executedTick == tick)
      for (const auto &row : s.planners)
        if (row.planner && row.planner->members == executedMembers &&
            row.planner->active && row.planner->activeSerial == installed)
          task = row.planner->activeSerial;
    if (!merged && born && s.search && s.search->hasOther &&
        s.search->decision.stage == 2 && s.search->scratch.owner == 0 &&
        s.search->currentSerial && s.search->otherSerial &&
        std::find(s.search->scratch.members.begin(), s.search->scratch.members.end(), summon) !=
            s.search->scratch.members.end())
      pending = PendingMerge{s.search->source, s.search->other,
                             s.search->currentSerial, s.search->otherSerial,
                             s.retirements, game::encodeSnapshot(state)};
    else
      pending.reset();
    previousMerges = s.merges;
    if (task)
      break;
  }
  const bool success = born && checkpoint && merged > checkpoint && task && retired.size() == 2 &&
                       resumeTicks >= merged - checkpoint;
  std::cout << "{\"success\":" << (success ? "true" : "false")
            << ",\"birth_tick\":" << born << ",\"merge_checkpoint\":" << checkpoint
            << ",\"merge_tick\":" << merged << ",\"kind6_serial\":" << task
            << ",\"kind6_execution_tick\":" << executedTick
            << ",\"retired_serials\":[";
  for (unsigned i = 0; i < retired.size(); ++i)
    std::cout << (i ? "," : "") << retired[i];
  std::cout << "],\"members\":[";
  for (unsigned i = 0; i < executedMembers.size(); ++i)
    std::cout << (i ? "," : "") << executedMembers[i];
  std::cout << "],\"resumed_ticks\":" << resumeTicks
            << ",\"merges\":" << previousMerges << "}\n";
  return success ? 0 : 1;
}

int automaticMixedSplit(const std::filesystem::path &install,
                        const std::filesystem::path &checkpointPath) {
  constexpr unsigned seed = 42, allocation = 8;
  const std::set<unsigned> originalMembers{1, 2, 6};
  auto profile = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  en::enableRegionalNavigation(profile);
  en::enableOwnerPlanner(profile, install / "AI/Brain.dat", seed);
  cs::prepareNativeMixedAutomaticSources(profile.initial);
  profile.initial.native.wizards->planningAllocation = allocation;
  auto check = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  check(cs::encode(profile.initial).at(4) == 26, "mixed split command version");
  auto reject = [&](auto operation) {
    try {
      operation();
    } catch (const std::invalid_argument &) {
      return;
    }
    check(false, "invalid mixed split continuation accepted");
  };
  reject([&] { (void)cs::encode(profile.initial, 25); });
  auto malformed = profile.initial;
  malformed.native.ownerSources->splitReplanRoot = 0;
  reject([&] { (void)cs::encode(malformed); });

  auto session = en::create(profile, seed);
  auto coldProfile = en::decodeInputs(profile.bytes);
  coldProfile.initial.native.wizards->planningAllocation = allocation;
  std::optional<game::CreatureRuleSession> resumed;
  struct Source {
    std::set<unsigned> members;
    unsigned serial = 0, execution = 0;
  };
  std::map<unsigned, Source> partition;
  std::optional<unsigned> groupRoot;
  game::Bytes pending;
  unsigned merged = 0, sharedSerial = 0, retired = 0, checkpoint = 0,
           split = 0, resumeTicks = 0, previousSplits = 0;
  bool replanning = false;
  for (unsigned tick = 1; tick <= 224; ++tick) {
    session.step({});
    const auto &state = session.world().state();
    const auto c = cs::decode(state.systems);
    const auto &s = *c.native.ownerSources;
    check(s.driver->clock == int(tick) && !c.native.wizards->mixed->driver.clock,
          "automatic split ran more than one scheduler");
    const auto executed = [&](unsigned serial) {
      return std::find(s.lastExecutions.begin(), s.lastExecutions.end(), serial) !=
             s.lastExecutions.end();
    };
    if (resumed) {
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(state),
            "automatic mixed split continuation diverged");
      ++resumeTicks;
    }

    for (const auto &row : s.planners) {
      if (!row.planner || row.planner->owner != 0)
        continue;
      const auto &p = *row.planner;
      const std::set<unsigned> members(p.members.begin(), p.members.end());
      if (!split && p.active && members == originalMembers) {
        if (!merged) {
          check(s.merges && c.native.wizards->usedSummonSlots[6],
                "the split fixture must start with an automatically formed group");
          groupRoot = row.source;
          merged = tick;
        }
        if (row.source == groupRoot && p.activeSerial != sharedSerial) {
          sharedSerial = p.activeSerial;
          retired = 0;
        }
      }
      if (groupRoot == row.source && members == originalMembers &&
          sharedSerial && !retired && !p.activeSerial)
        retired = tick;
    }
    if (!split && !pending.empty() && s.splits > previousSplits) {
      auto saved = game::decodeSnapshot(pending);
      if (!checkpointPath.empty())
        game::writeSnapshot(checkpointPath, saved);
      game::World world(0);
      world.restore(std::move(saved));
      resumed.emplace(std::move(world), en::runtime(coldProfile));
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(state),
            "pending split restore diverged on commit");
      split = tick;
      resumeTicks = 1;
    }
    if (split) {
      const auto &storage = s.storage;
      std::map<unsigned, Source> live;
      std::set<unsigned> assigned;
      for (const auto &row : s.planners) {
        if (!row.planner || row.planner->owner != 0)
          continue;
        const auto &p = *row.planner;
        auto &entry = live[row.source];
        for (auto actor : p.members) {
          entry.members.insert(actor);
          check(assigned.insert(actor).second, "split assigned an actor twice");
        }
        check(p.activeSerial != sharedSerial, "split retained the old shared task");
        if (p.active) {
          const auto recipient = storage.sources.information.at(row.source).recipient;
          check(recipient && storage.sources.recipientRoot.at(*recipient) == row.source &&
                    p.activeSerial > sharedSerial,
                "new kind 6 task is not bound to its split source");
          entry.serial = p.activeSerial;
        }
      }
      check(live.size() == 2 && live.count(*groupRoot) && assigned == originalMembers &&
                !executed(sharedSerial) &&
                std::find(s.driver->execution.begin(), s.driver->execution.end(), sharedSerial) ==
                    s.driver->execution.end(),
            "split did not preserve two independent sources or retire the shared work");
      if (partition.empty())
        partition = live;
      for (auto &[root, entry] : partition) {
        const auto &current = live.at(root);
        check(entry.members == current.members, "split roster changed before its first execution");
        if (!entry.execution && current.serial && executed(current.serial)) {
          entry.serial = current.serial;
          entry.execution = tick;
        }
      }
      replanning |= s.splitReplanRoot && live.count(*s.splitReplanRoot);
      if (std::all_of(partition.begin(), partition.end(),
                      [](const auto &entry) { return entry.second.execution != 0; }))
        break;
    } else if (groupRoot && s.search && s.search->source == *groupRoot &&
               s.search->decision.stage == 4) {
      pending = game::encodeSnapshot(state);
      checkpoint = tick;
    } else {
      pending.clear();
    }
    previousSplits = s.splits;
  }
  const bool success = merged && retired > merged && checkpoint >= retired &&
                       split > checkpoint && replanning && partition.size() == 2 &&
                       std::all_of(partition.begin(), partition.end(),
                                   [](const auto &entry) { return entry.second.execution != 0; });
  std::cout << "{\"success\":" << (success ? "true" : "false")
            << ",\"merge_tick\":" << merged << ",\"shared_serial\":" << sharedSerial
            << ",\"retirement_tick\":" << retired << ",\"split_checkpoint\":" << checkpoint
            << ",\"split_tick\":" << split << ",\"resumed_ticks\":" << resumeTicks
            << ",\"sources\":[";
  bool first = true;
  for (const auto &[root, source] : partition) {
    std::cout << (first ? "" : ",") << "{\"root\":" << root
              << ",\"serial\":" << source.serial << ",\"execution_tick\":" << source.execution
              << ",\"members\":[";
    bool firstMember = true;
    for (auto member : source.members) {
      std::cout << (firstMember ? "" : ",") << member;
      firstMember = false;
    }
    std::cout << "]}";
    first = false;
  }
  std::cout << "]}\n";
  return success ? 0 : 1;
}
int mixedRetreatLifecycle(const std::filesystem::path &install,
                          const std::filesystem::path &checkpointPath) {
  constexpr unsigned seed = 19;
  auto profile = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  const auto brain = install / "AI/Brain.dat";
  en::enableRegionalNavigation(profile);
  en::enableOwnerPlanner(profile, brain, seed);
  en::enableMixedRetreatPlanner(profile, brain);
  auto check = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  check(cs::encode(profile.initial).at(4) == 27, "mixed retreat continuation version");
  bool refused = false;
  try {
    (void)cs::encode(profile.initial, 26);
  } catch (const std::invalid_argument &) {
    refused = true;
  }
  check(refused, "lossy mixed retreat checkpoint write");

  auto session = en::create(profile, seed);
  const auto coldProfile = en::decodeInputs(profile.bytes);
  std::optional<game::CreatureRuleSession> resumed;
  const std::vector<unsigned> members{0, 1};
  unsigned pending = 0, installed = 0, serial = 0, execution = 0, resumedTicks = 0;
  unsigned orders = 0;
  cs::model::Cell destination{};
  for (unsigned tick = 1; tick <= 80; ++tick) {
    session.step({});
    const auto &snapshot = session.world().state();
    const auto c = cs::decode(snapshot.systems);
    const auto &s = *c.native.ownerSources;
    const auto &r = *s.defence;
    const auto &storage = s.storage;
    const auto queued = [&](const auto &queue) {
      return std::find(queue.begin(), queue.end(), r.root) != queue.end();
    };
    check(s.driver->clock == int(tick) && !c.native.wizards->mixed->driver.clock,
          "retreat ran outside the mixed scheduler");
    if (resumed) {
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(snapshot),
            "pending retreat continuation diverged");
      ++resumedTicks;
    }
    if (!pending && r.search) {
      const auto &q = *r.search;
      check(s.driver->phase == 1 && s.driver->current == r.root &&
                queued(storage.pending.general) && q.scan.group.members == members &&
                !r.active && !r.installations && !r.orders,
            "retreat checkpoint was not a budgeted general queue visit");
      const auto saved = game::decodeSnapshot(game::encodeSnapshot(snapshot));
      if (!checkpointPath.empty())
        game::writeSnapshot(checkpointPath, saved);
      game::World world(0);
      world.restore(saved);
      resumed.emplace(std::move(world), en::runtime(coldProfile));
      pending = tick;
    }
    if (r.active) {
      const auto &a = *r.active;
      check(r.installations == 1 && a.members == members &&
                storage.sources.information.at(r.root).recipient == r.recipient &&
                storage.sources.recipientRoot.at(r.recipient) == r.root &&
                !queued(storage.pending.wizard) && !queued(storage.pending.other) &&
                !queued(storage.pendingRoots),
            "retreat installation left duplicate bindings or obsolete queue visits");
      if (!installed) {
        installed = tick;
        serial = a.serial;
        destination = a.destination;
      }
      check(a.serial == serial && a.destination == destination,
            "retreat changed the installed order after resuming");
      if (r.orders) {
        check(r.orders == members.size() &&
                  std::find(s.lastExecutions.begin(), s.lastExecutions.end(), serial) !=
                      s.lastExecutions.end() && !queued(storage.pending.general),
              "retreat did not execute both orders from one binding");
        for (auto id : members)
          check(c.world.creatures.at(id).destination == destination,
                "retreat order did not reach the creature command session");
        orders = r.orders;
        execution = tick;
        break;
      }
    }
  }
  const bool success = pending && installed > pending && execution >= installed &&
                       resumedTicks == execution - pending;
  std::cout << "{\"success\":" << (success ? "true" : "false")
            << ",\"pending_tick\":" << pending << ",\"install_tick\":" << installed
            << ",\"execution_tick\":" << execution << ",\"serial\":" << serial
            << ",\"orders\":" << orders << ",\"resumed_ticks\":" << resumedTicks
            << ",\"destination\":[" << destination.x << ',' << destination.y << ','
            << destination.z << "]}\n";
  return success ? 0 : 1;
}
int mixedGuardLifecycle(const std::filesystem::path &install,
                        const std::filesystem::path &checkpointPath) {
  constexpr unsigned seed = 19;
  auto profile = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  const auto brain = install / "AI/Brain.dat";
  en::enableRegionalNavigation(profile);
  en::enableOwnerPlanner(profile, brain, seed);
  en::enableMixedGuardPlanner(profile, brain);
  const auto check = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  check(cs::encode(profile.initial).at(4) == 28, "mixed guard continuation version");
  bool refused = false;
  try {
    (void)cs::encode(profile.initial, 27);
  } catch (const std::invalid_argument &) {
    refused = true;
  }
  check(refused, "lossy mixed guard checkpoint write");

  auto session = en::create(profile, seed);
  const auto coldProfile = en::decodeInputs(profile.bytes);
  const std::vector<unsigned> members{0, 1, 2};
  std::optional<game::CreatureRuleSession> resumed;
  unsigned pending = 0, installed = 0, executed = 0, serial = 0, resumedTicks = 0;
  for (unsigned tick = 1; tick <= 80; ++tick) {
    session.step({});
    const auto &snapshot = session.world().state();
    const auto c = cs::decode(snapshot.systems);
    const auto &s = *c.native.ownerSources;
    const auto &guard = *s.defence;
    const auto &storage = s.storage;
    const auto &general = storage.pending.general;
    const bool queued = std::find(general.begin(), general.end(), guard.root) != general.end();
    check(s.driver->clock == int(tick) && !c.native.wizards->mixed->driver.clock,
          "guard ran outside the mixed scheduler");
    if (resumed) {
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(snapshot),
            "pending guard continuation diverged");
      ++resumedTicks;
    }
    if (!pending && guard.guardSearch) {
      const auto &q = *guard.guardSearch;
      const auto &wizard = c.world.creatures.at(guard.wizard).ai;
      check(guard.guarding() && guard.completedInteractionVisits == 1 &&
                s.driver->phase == 1 && s.driver->current == guard.root && queued &&
                q.scan.members == members && q.task.commander == 0 && q.scan.probe.started &&
                wizard.health > wizard.maximumHealth / 2 &&
                !guard.active && !guard.installations && !guard.orders,
            "guard must yield after an exhausted primary interaction visit");
      const auto saved = game::decodeSnapshot(game::encodeSnapshot(snapshot));
      if (!checkpointPath.empty())
        game::writeSnapshot(checkpointPath, saved);
      game::World world(0);
      world.restore(saved);
      resumed.emplace(std::move(world), en::runtime(coldProfile));
      pending = tick;
    }
    if (!guard.active)
      continue;
    const auto &order = *guard.active;
    check(guard.installations == 1 && guard.completedInteractionVisits == 1 && !guard.guardSearch &&
              order.members == members && !queued &&
              storage.sources.information.at(guard.root).recipient == guard.recipient &&
              storage.sources.recipientRoot.at(guard.recipient) == guard.root,
          "guard must install exactly one task on the source");
    if (!installed) {
      installed = tick;
      serial = order.serial;
    }
    check(order.serial == serial, "guard unexpectedly replaced the installed task");
    if (!guard.orders)
      continue;
    check(guard.orders == 2 &&
              std::find(s.lastExecutions.begin(), s.lastExecutions.end(), serial) != s.lastExecutions.end(),
          "guard orders did not come from the installed task");
    for (const auto id : {1u, 2u})
      check(c.world.creatures.at(id).destination == c.world.creatures.at(0).ai.position,
            "guard order did not reach the ally");
    executed = tick;
    break;
  }
  const bool success = pending && installed > pending && executed >= installed &&
                       resumedTicks == executed - pending;
  std::cout << "{\"success\":" << (success ? "true" : "false")
            << ",\"pending_tick\":" << pending << ",\"install_tick\":" << installed
            << ",\"execution_tick\":" << executed << ",\"serial\":" << serial
            << ",\"orders\":" << (executed ? 2 : 0) << ",\"resumed_ticks\":" << resumedTicks
            << "}\n";
  return success ? 0 : 1;
}
int mixedInteractionLifecycle(const std::filesystem::path &install,
                              const std::filesystem::path &checkpointPath) {
  constexpr unsigned seed = 19;
  auto profile = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  en::enableRegionalNavigation(profile);
  en::enableOwnerPlanner(profile, install / "AI/Brain.dat", seed);
  en::enableMixedInteractionPlanner(profile);
  const auto check = [](bool condition, const char *message) {
    if (!condition)
      throw std::runtime_error(message);
  };
  check(cs::encode(profile.initial).at(4) == 29, "mixed interaction continuation version");
  bool refused = false;
  try {
    (void)cs::encode(profile.initial, 28);
  } catch (const std::invalid_argument &) {
    refused = true;
  }
  check(refused, "lossy mixed interaction checkpoint write");

  auto session = en::create(profile, seed);
  const auto coldProfile = en::decodeInputs(profile.bytes);
  const auto target = profile.initial.native.ownerSources->defence->interaction->target;
  std::optional<game::CreatureRuleSession> resumed;
  unsigned pending = 0, installed = 0, issued = 0, completed = 0, cleared = 0;
  unsigned serial = 0, resumedTicks = 0, finalTick = 0;
  for (unsigned tick = 1; tick <= 300; ++tick) {
    session.step({});
    const auto &snapshot = session.world().state();
    const auto c = cs::decode(snapshot.systems);
    const auto &s = *c.native.ownerSources;
    const auto &general = *s.defence;
    const auto &script = *general.interaction;
    const auto &actor = c.world.creatures.at(script.actor);
    const auto &storage = s.storage;
    const auto queued = [&](const auto &queue) {
      return std::find(queue.begin(), queue.end(), general.root) != queue.end();
    };
    check(s.driver->clock == int(tick) && !c.native.wizards->mixed->driver.clock &&
              !general.guardSearch && !general.completedInteractionVisits,
          "kind 5 ran outside its primary mixed queue visit");
    if (resumed) {
      resumed->step({});
      check(game::encodeSnapshot(resumed->world().state()) == game::encodeSnapshot(snapshot),
            "mixed interaction resume diverged");
      ++resumedTicks;
    }
    if (!pending && script.search) {
      check(script.search->probe.started && s.driver->phase == 1 &&
                s.driver->current == general.root && queued(storage.pending.general) &&
                script.state == cs::NativeInteraction::State::idle &&
                !general.active && !general.installations && !general.orders,
            "kind 5 must checkpoint inside its primary route probe");
      const auto saved = game::decodeSnapshot(game::encodeSnapshot(snapshot));
      if (!checkpointPath.empty())
        game::writeSnapshot(checkpointPath, saved);
      game::World world(0);
      world.restore(saved);
      resumed.emplace(std::move(world), en::runtime(coldProfile));
      pending = tick;
    }
    if (general.active) {
      const auto &order = *general.active;
      const auto &winner = *script.task->winner;
      check(general.installations == 1 && !script.search && !queued(storage.pending.general) &&
                storage.sources.information.at(general.root).recipient == general.recipient &&
                storage.sources.recipientRoot.at(general.recipient) == general.root &&
                winner.actor == script.actor && winner.actorSource != general.root &&
                winner.destination == target,
            "kind 5 must own one winning task bound to its original scout");
      if (!installed) {
        installed = tick;
        serial = order.serial;
        check(!queued(storage.pending.wizard) && !queued(storage.pending.other) &&
                  !queued(storage.pendingRoots),
              "kind 5 installation left obsolete queue work");
      }
      check(order.serial == serial, "kind 5 task was unexpectedly replaced");
    }
    if (!issued && general.orders) {
      check(actor.destination == target && actor.ai.behavior == 2,
            "kind 5 move did not reach the scout");
      issued = tick;
    }
    if (script.state == cs::NativeInteraction::State::finished) {
      if (!completed) {
        check(actor.ai.position == target && (!general.active || general.active->complete),
              "kind 5 completed without the scout arriving");
        completed = tick;
      }
      if (!general.active) {
        const auto &queue = s.driver->execution;
        check(!script.task && general.installations == 1 && !queued(storage.pending.general) &&
                  !storage.sources.information.at(general.root).recipient &&
                  std::find(queue.begin(), queue.end(), serial) == queue.end(),
              "completed kind 5 task retained a source or execution binding");
        if (!cleared)
          cleared = tick;
        if (tick == cleared + 2) {
          finalTick = tick;
          break;
        }
      }
    }
  }
  const bool success = pending && installed > pending && issued >= installed &&
                       completed > issued && cleared >= completed && finalTick > cleared &&
                       resumedTicks == finalTick - pending;
  std::cout << "{\"success\":" << (success ? "true" : "false")
            << ",\"pending_tick\":" << pending << ",\"install_tick\":" << installed
            << ",\"order_tick\":" << issued << ",\"completion_tick\":" << completed
            << ",\"clear_tick\":" << cleared << ",\"final_tick\":" << finalTick
            << ",\"serial\":" << serial << ",\"resumed_ticks\":" << resumedTicks
            << ",\"target\":[" << target.x << ',' << target.y << ',' << target.z << "]}\n";
  return success ? 0 : 1;
}
int mixedGeneralBankLifecycle(const std::filesystem::path &install,
                              const std::filesystem::path &guardCheckpoint,
                              const std::filesystem::path &retreatCheckpoint) {
  constexpr unsigned seed = 19;
  auto p = en::decodeInputs(en::loadInputs(install, {0, 0, 32, 32}, 10));
  const auto brain = install / "AI/Brain.dat";
  en::enableRegionalNavigation(p);
  en::enableOwnerPlanner(p, brain, seed);
  en::enableMixedGeneralPlanner(p, brain);
  const auto check = [](bool condition, const char *what) {
    if (!condition)
      throw std::runtime_error(what);
  };
  check(cs::encode(p.initial).at(4) == 30, "general bank continuation version");
  bool refused = false;
  try {
    (void)cs::encode(p.initial, 29);
  } catch (const std::invalid_argument &) {
    refused = true;
  }
  check(refused, "lossy general bank checkpoint write");

  auto session = en::create(p, seed);
  const auto coldProfile = en::decodeInputs(p.bytes);
  const auto &initial = *p.initial.native.ownerSources->defence;
  const auto root = initial.root;
  const auto recipient = initial.recipient;
  const auto wizard = initial.wizard;
  const auto scout = initial.interaction->actor;
  const auto target = initial.interaction->target;
  const std::vector<unsigned> members{wizard, scout};
  std::optional<game::CreatureRuleSession> fromGuard, fromRetreat;
  const auto restore = [&](auto &replay, const game::State &world,
                           const std::filesystem::path &destination) {
    const auto saved = game::decodeSnapshot(game::encodeSnapshot(world));
    if (!destination.empty())
      game::writeSnapshot(destination, saved);
    game::World cold(0);
    cold.restore(saved);
    replay.emplace(std::move(cold), en::runtime(coldProfile));
  };

  unsigned firstPending = 0, interactionTick = 0, interactionSerial = 0, interactionFinished = 0;
  unsigned guardPending = 0, guardTick = 0, guardSerial = 0, guardOrders = 0, guardRetired = 0;
  unsigned damageTick = 0, healthBeforeDamage = 0, healthAfterDamage = 0;
  unsigned retreatPending = 0, retreatTick = 0, retreatSerial = 0, firstRetreatOrder = 0, retreatOrders = 0;
  unsigned guardReplayTicks = 0, retreatReplayTicks = 0;
  unsigned lastHealth = p.initial.world.creatures.at(wizard).ai.health;
  unsigned lastDamage = 0;
  for (unsigned tick = 1; tick <= 620; ++tick) {
    session.step({});
    const auto &snapshot = session.world().state();
    const auto c = cs::decode(snapshot.systems);
    const auto &s = *c.native.ownerSources;
    const auto &g = *s.defence;
    const auto &script = *g.interaction;
    const auto &storage = s.storage;
    const auto &commander = c.world.creatures.at(wizard).ai;
    const auto &danger = c.native.regionalDanger->state;
    const int pressure = danger.dangerTotals.at(unsigned(commander.owner));
    const int support = danger.deductionTotals.at(unsigned(commander.owner));
    const bool distressed = cs::model::ownerTaskDistressed(commander.kind,
        c.world.creatures.at(wizard).block7c != 0, commander.health,
        commander.maximumHealth, pressure, support);
    const auto damage = en::statistics(c).damage;
    const auto binding = storage.sources.information.at(root).recipient;
    const auto staged = [&](unsigned serial) {
      const auto &tasks = s.driver->execution;
      return std::find(tasks.begin(), tasks.end(), serial) != tasks.end();
    };
    const auto pending = [&] {
      return s.driver->phase == 1 && s.driver->current == root &&
          std::find(storage.pending.general.begin(), storage.pending.general.end(), root) !=
              storage.pending.general.end();
    };
    check(g.bank && g.root == root && g.recipient == recipient && s.driver->clock == int(tick) &&
              !c.native.wizards->mixed->driver.clock,
          "general bank changed source or scheduler");
    if (fromGuard || fromRetreat) {
      const auto bytes = game::encodeSnapshot(snapshot);
      if (fromGuard) {
        fromGuard->step({});
        check(game::encodeSnapshot(fromGuard->world().state()) == bytes,
              "general bank replay diverged after the guard checkpoint");
        ++guardReplayTicks;
      }
      if (fromRetreat) {
        fromRetreat->step({});
        check(game::encodeSnapshot(fromRetreat->world().state()) == bytes,
              "general bank replay diverged after the retreat checkpoint");
        ++retreatReplayTicks;
      }
    }
    if (script.search && !firstPending) {
      check(pending() && !g.active && !g.installations, "interaction must yield on the primary visit");
      firstPending = tick;
    }
    if (g.active) {
      check(binding == recipient && storage.sources.recipientRoot.at(recipient) == root &&
                g.active->members == members,
            "general task installed outside the shared group binding");
      if (g.activeKind() == 5 && !interactionTick) {
        check(firstPending && g.installations == 1 && g.orders == 1 && script.task &&
                  script.task->winner->actor == scout && script.task->winner->actorSource != root,
              "interaction did not install the scout's leaf task");
        interactionTick = tick;
        interactionSerial = g.active->serial;
      }
      if (g.activeKind() == 14 && !guardTick) {
        check(interactionFinished && guardPending && !distressed && g.installations == 2 &&
                  !script.task && !staged(interactionSerial),
              "guard must follow the retired interaction on a healthy source");
        guardTick = tick;
        guardSerial = g.active->serial;
      }
      if (g.activeKind() == 14 && g.orders > 1 && !guardOrders) {
        check(g.orders == 2 && c.world.creatures.at(scout).destination == commander.position,
              "guard did not issue its owned commander move");
        guardOrders = tick;
      }
      if (g.activeKind() == 12 && !retreatTick) {
        check(damageTick && guardRetired && retreatPending && distressed && g.installations == 3 &&
                  !staged(guardSerial),
              "retreat must follow retirement of the distressed commander's guard");
        retreatTick = tick;
        retreatSerial = g.active->serial;
      }
      if (g.activeKind() == 12 && g.orders > 2 && !firstRetreatOrder) {
        check(g.orders == 3 && c.world.creatures.at(scout).destination == g.active->destination &&
                  commander.behavior == 8,
              "retreat counted an order refused by the stunned commander");
        firstRetreatOrder = tick;
      }
      if (g.activeKind() == 12 && g.orders >= 4) {
        check(g.orders == 4 && std::all_of(members.begin(), members.end(), [&](unsigned id) {
                  return c.world.creatures.at(id).destination == g.active->destination;
                }),
              "retreat did not issue both group orders");
        retreatOrders = tick;
        break;
      }
    }
    if (script.state == cs::NativeInteraction::State::finished && !interactionFinished) {
      check(interactionTick && !binding && !staged(interactionSerial) &&
                c.world.creatures.at(scout).ai.position == target,
            "interaction did not complete and retire at arrival");
      interactionFinished = tick;
    }
    if (g.guardSearch && !guardPending) {
      check(interactionFinished && pending() && !g.active && !distressed &&
                !staged(interactionSerial),
            "guard should yield with the interaction retired");
      guardPending = tick;
      restore(fromGuard, snapshot, guardCheckpoint);
    }
    if (distressed && !damageTick) {
      check(guardOrders && lastHealth > commander.maximumHealth / 2 &&
                commander.health <= commander.maximumHealth / 2 && damage > lastDamage,
            "guard handoff did not start with native combat damage crossing the distress threshold");
      damageTick = tick;
      healthBeforeDamage = lastHealth;
      healthAfterDamage = commander.health;
    }
    if (guardTick && !guardRetired && g.activeKind() != 14) {
      check(damageTick && !binding && !staged(guardSerial), "guard retained an obsolete task binding");
      guardRetired = tick;
    }
    if (g.search && !retreatPending) {
      check(guardRetired && pending() && !g.active && distressed,
            "retreat should yield after guard retirement");
      retreatPending = tick;
      restore(fromRetreat, snapshot, retreatCheckpoint);
    }
    lastHealth = commander.health;
    lastDamage = damage;
  }
  const bool success = firstPending && interactionTick > firstPending &&
      interactionFinished > interactionTick && guardPending > interactionFinished &&
      guardTick > guardPending && guardOrders >= guardTick && damageTick > guardOrders &&
      guardRetired >= damageTick && retreatPending > guardRetired && retreatTick > retreatPending &&
      firstRetreatOrder >= retreatTick && retreatOrders > firstRetreatOrder &&
      interactionSerial < guardSerial && guardSerial < retreatSerial &&
      guardReplayTicks == retreatOrders - guardPending &&
      retreatReplayTicks == retreatOrders - retreatPending;
  std::cout << "{\"success\":" << (success ? "true" : "false")
            << ",\"interaction_pending\":" << firstPending << ",\"interaction_tick\":" << interactionTick
            << ",\"interaction_serial\":" << interactionSerial
            << ",\"interaction_finished\":" << interactionFinished << ",\"guard_pending\":" << guardPending
            << ",\"guard_tick\":" << guardTick << ",\"guard_serial\":" << guardSerial
            << ",\"guard_orders\":" << guardOrders << ",\"damage_tick\":" << damageTick
            << ",\"health_before_damage\":" << healthBeforeDamage
            << ",\"health_after_damage\":" << healthAfterDamage << ",\"guard_retired\":" << guardRetired
            << ",\"retreat_pending\":" << retreatPending << ",\"retreat_tick\":" << retreatTick
            << ",\"retreat_serial\":" << retreatSerial << ",\"first_retreat_order\":" << firstRetreatOrder
            << ",\"retreat_orders\":" << retreatOrders
            << ",\"guard_replay_ticks\":" << guardReplayTicks
            << ",\"retreat_replay_ticks\":" << retreatReplayTicks << "}\n";
  return success ? 0 : 1;
}
} // namespace
int main(int argc, char **argv) try {
  if (argc == 3 && std::string(argv[2]) == "--mixed-lifecycle")
    return mixedTaskLifecycle(argv[1]);
  if (argc == 3 && std::string(argv[2]) == "--world-source-lifecycle")
    return worldSourceLifecycle(argv[1]);
  if (argc == 3 && std::string(argv[2]) == "--mixed-group-lifecycle")
    return mixedGroupLifecycle(argv[1]);
  if ((argc == 3 || argc == 4) && std::string(argv[2]) == "--automatic-mixed-lifecycle")
    return automaticMixedLifecycle(argv[1], argc == 4 ? argv[3] : "");
  if ((argc == 3 || argc == 4) && std::string(argv[2]) == "--automatic-mixed-split")
    return automaticMixedSplit(argv[1], argc == 4 ? argv[3] : "");
  if ((argc == 3 || argc == 4) && std::string(argv[2]) == "--mixed-retreat")
    return mixedRetreatLifecycle(argv[1], argc == 4 ? argv[3] : "");
  if ((argc == 3 || argc == 4) && std::string(argv[2]) == "--mixed-guard")
    return mixedGuardLifecycle(argv[1], argc == 4 ? argv[3] : "");
  if ((argc == 3 || argc == 4) && std::string(argv[2]) == "--mixed-interaction")
    return mixedInteractionLifecycle(argv[1], argc == 4 ? argv[3] : "");
  if (argc >= 3 && argc <= 5 && std::string(argv[2]) == "--mixed-general")
    return mixedGeneralBankLifecycle(argv[1], argc >= 4 ? argv[3] : "", argc == 5 ? argv[4] : "");
  if (argc != 3) throw std::runtime_error("INSTALL NEW_OUTPUT");
  const std::filesystem::path output = argv[2];
  if (!std::filesystem::create_directories(output)) throw std::runtime_error("output exists");
  unsigned checks=0, restores=0, refusals=0, rollbacks=0, pending=0,
           issued=0, cureFrames=0, projectileFrames=0, casts=0, heals=0,
           impacts=0, summons=0, manaUses=0, regeneration=0, deaths=0, wizardDefeats=0, cleanups=0, frames=0;
  std::uint64_t digest=1469598103934665603ull;
  auto check=[&](bool b,const char *why){if(!b)throw std::runtime_error(why);++checks;};
  auto reject=[&](auto f){bool failed=false;try{f();}catch(const std::exception &){failed=true;}check(failed,"expected wizard refusal");++refusals;};
  std::ofstream snapshots(output/"snapshots.jsonl");
  for (unsigned journey=0;journey<4;++journey) {
    const unsigned seed=journey==1?31:17;
    auto p=en::decodeInputs(en::loadInputs(argv[1],{0,0,32,32},10));
    auto &initial=*p.initial.native.wizards;
    const std::string name=journey<2?"mixed-"+std::to_string(seed):journey==2?"care":"duel";
    if(journey==2) {
      for(auto &v:initial.controllers){v.learned.fill(false);v.learned[41]=true;v.producing=true;}
      initial.admission.resource[0]=256;
      auto &item=p.initial.world.creatures[0].inventory[0];
      item.kind=19;item.available=1;item.count=2;item.magnitude=40;
      p.initial.world.creatures[1].ai.health=100;
    }
    if(journey==3) {
      for(auto &v:initial.controllers){v.learned.fill(false);if(v.actor==0)v.learned[73]=true;}
      for(auto &a:p.initial.world.creatures)if(a.ai.type!=0){a.ai.active=false;a.ai.health=0;}
      p.initial.world.creatures[3].ai.health=40;
      for(auto &a:p.initial.world.creatures){a.ai.hth.fill(0);a.ai.enemyRadius.fill(0);a.ai.allyRadius.fill(0);}
      for(auto &cell:p.initial.native.cells){cell.occupant=0xffff;cell.flags&=std::uint16_t(~3u);}
      cs::prepareNativeContinuation(p.initial,p.native);
    }
    check(cs::encode(p.initial).at(4)==20,"wizard CMD1 version");
    reject([&]{(void)cs::encode(p.initial,19);});
    auto bad=p.initial;bad.native.wizards->nextSerial=0;
    reject([&]{(void)cs::encode(bad);});
    bad=p.initial;bad.native.wizards->controllers[0].actor=99;
    reject([&]{(void)cs::encode(bad);});
    bad=p.initial;bad.native.wizards->admission.direction[0]=8;
    reject([&]{(void)cs::encode(bad);});
    bad=p.initial;bad.native.wizards->tick=1;
    reject([&]{(void)cs::encode(bad);});
    bool inject=false, visited=false;
    std::array<bool,8> activated{};
    auto verifier=[&](const cs::Continuation &c){
      visited=true;
      for(unsigned i=0;i<activated.size();++i)
        if(c.native.wizards->usedSummonSlots[i]&&!activated[i]){
          check(c.execution[i].roamHome==c.world.creatures[i].ai.home,"summon wander home differs from spawn");
          activated[i]=true;
        }
      check(c.native.wizards->tick==c.native.tick,"wizard verifier clock");
      if(inject)throw std::runtime_error("injected wizard verifier failure");
    };
    auto session=en::create(p,seed,{},verifier);
    auto write=[&](const game::State &state,const std::string &suffix,unsigned tick){
      const auto file=name+"-"+suffix+".snapshot";
      game::writeSnapshot(output/file,state);
      if(journey<2)snapshots<<"{\"file\":\""<<file<<"\",\"seed\":"<<seed<<",\"tick\":"<<tick<<"}\n";
    };
    write(session.world().state(),"0",0);
    auto invalid=session.world().state();
    bad=cs::decode(invalid.systems);++bad.native.wizards->admission.spells[41].cost;
    invalid.systems=cs::encode(bad);
    reject([&]{en::runtime(p)->validate(invalid);});
    const auto paused=game::encodeSnapshot(session.world().state());
    session.step({false,false,false});
    check(game::encodeSnapshot(session.world().state())==paused,"paused wizard state changed");
    bool savedCure=false,savedProjectile=false,checkedEffect=false;
    const unsigned end=journey<2?2048:512;
    std::ofstream trace(output/(name+".jsonl"));
    std::vector<unsigned> health;
    for(const auto &a:p.initial.world.creatures)health.push_back(a.ai.health);
    for(unsigned frame=1;frame<=end;++frame) {
      try{session.step({});}catch(const std::exception &e){throw std::runtime_error(name+" frame="+std::to_string(frame)+": "+e.what());}
      ++frames;
      const auto state=session.world().state();const auto c=cs::decode(state.systems);
      const auto &s=*c.native.wizards;
      for(unsigned i=0;i<health.size();++i){
        if(health[i]&&!c.world.creatures[i].ai.health){++deaths;wizardDefeats+=c.world.creatures[i].ai.type==0;}
        health[i]=c.world.creatures[i].ai.health;
      }
      check(cs::encode(c)==state.systems,"wizard exact wire roundtrip");
      check(s.tick==frame,"wizard clock drift");
      bool activeCure=false,activeProjectile=false;
      for(const auto &v:s.controllers){
        pending+=!v.selection.reset;
        issued+=v.active&&v.active->issued;
        check(s.admission.resource[v.actor]<=v.maximumMana*256u,"wizard exceeded mana maximum");
      }
      for(const auto &e:s.effects)if(e.active){activeCure|=e.spell==41;activeProjectile|=e.spell==73;}
      cureFrames+=activeCure;projectileFrames+=activeProjectile;
      if(!checkedEffect&&activeProjectile){
        auto malformed=c;
        for(auto &e:malformed.native.wizards->effects)if(e.active&&e.spell==73){e.placement.units[0]=UINT32_MAX;break;}
        reject([&]{(void)cs::encode(malformed);});checkedEffect=true;
      }
      if(frame<=8||frame%64==0||(!savedCure&&activeCure)||(!savedProjectile&&activeProjectile)) {
        game::World world(0);world.restore(game::decodeSnapshot(game::encodeSnapshot(state)));
        game::CreatureRuleSession resumed(std::move(world),en::runtime(p));
        auto expected=session;expected.step({});resumed.step({});
        check(game::encodeSnapshot(expected.world().state())==game::encodeSnapshot(resumed.world().state()),"wizard sliced restore differs");
        ++restores;
      }
      if(frame==32){
        visited=false;inject=true;bool failed=false;
        try{session.step({});}catch(const std::exception &e){if(std::string(e.what()).find("injected wizard verifier failure")==std::string::npos)throw;failed=true;}
        inject=false;
        check(visited&&failed,"wizard verifier did not fail transaction");
        check(game::encodeSnapshot(session.world().state())==game::encodeSnapshot(state),"wizard rollback changed complete snapshot");
        ++rollbacks;
      }
      if(!savedCure&&activeCure){write(state,"cure",frame);savedCure=true;}
      if(!savedProjectile&&activeProjectile){write(state,"projectile",frame);savedProjectile=true;}
      if(frame==1||frame==3||frame==16||frame==64||frame==128||frame==256||frame==512)write(state,std::to_string(frame),frame);
      trace<<"{\"frame\":"<<frame<<",\"casts\":"<<s.casts<<",\"heals\":"<<s.heals<<",\"impacts\":"<<s.impacts<<",\"summons\":"<<s.summons<<",\"mana\":[";
      bool comma=false;for(const auto &v:s.controllers){trace<<(comma?",":"")<<s.admission.resource[v.actor];comma=true;}
      trace<<"],\"health\":[";comma=false;
      for(const auto &a:c.world.creatures){trace<<(comma?",":"")<<a.ai.health;comma=true;}
      trace<<"]}\n";
      for(auto byte:state.systems)digest=(digest^byte)*1099511628211ull;
      if(frame==end){
        casts+=s.casts;heals+=s.heals;impacts+=s.impacts;summons+=s.summons;manaUses+=s.manaUses;regeneration+=s.regeneration;
        if(journey<2){check(s.summons==2&&s.heals&&s.impacts,"mixed encounter omitted spell delivery");check(savedCure&&savedProjectile,"mixed encounter omitted effect checkpoint");}
        if(journey==2)check(s.manaUses&&s.regeneration&&s.heals,"care fixture omitted inventory/production/heal");
        if(journey==3)check(!c.world.creatures[3].ai.health&&s.impacts,"wizard projectile defeat missing");
        for(const auto &a:c.world.creatures)if(!a.ai.health&&!a.ai.active){
          ++cleanups;for(const auto &cell:c.native.cells)check(cell.occupant!=a.ai.slot+1,"dead actor retains occupancy");
          if(a.ai.type==0)for(const auto &v:s.controllers)if(v.actor==a.ai.slot)check(!v.active&&!v.best&&!v.candidate,"dead wizard retains task");
        }
        write(state,"end",frame);
      }
    }
  }
  check(pending&&issued&&cureFrames&&projectileFrames&&casts&&heals&&impacts&&summons&&manaUses&&regeneration&&deaths&&wizardDefeats,"wizard lifecycle witnesses missing");
  std::cout<<"{\"success\":true,\"checks\":"<<checks<<",\"frames\":"<<frames<<",\"restores\":"<<restores<<",\"refusals\":"<<refusals<<",\"rollbacks\":"<<rollbacks<<",\"pending\":"<<pending<<",\"issued\":"<<issued<<",\"cure_frames\":"<<cureFrames<<",\"projectile_frames\":"<<projectileFrames<<",\"casts\":"<<casts<<",\"heals\":"<<heals<<",\"impacts\":"<<impacts<<",\"summons\":"<<summons<<",\"mana_uses\":"<<manaUses<<",\"regeneration\":"<<regeneration<<",\"deaths\":"<<deaths<<",\"wizard_defeats\":"<<wizardDefeats<<",\"cleanups\":"<<cleanups<<",\"digest\":\""<<digest<<"\"}\n";
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
