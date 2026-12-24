#include "../apps/command-session/native_geometry.hpp"
#include "../apps/command-session/native_owner_visibility.hpp"
#include "../apps/native-encounter/encounter.hpp"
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
namespace cs = mnm::command_session;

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

std::uint64_t digestBytes(const game::Bytes &bytes) {
  std::uint64_t h = 1469598103934665603ull;
  for (auto b : bytes)
    h = (h ^ b) * 1099511628211ull;
  return h;
}

void verifyColdResume(command_session::LiveSession &live, unsigned extraTicks,
                      const char *label) {
  const auto saved = game::encodeSnapshot(live.exportState());
  auto decoded = game::decodeSnapshot(saved);
  auto coldProfile = encounter::decodeInputs(decoded.campaign);
  auto coldLive = command_session::LiveSession::fromState(
      decoded, encounter::runtime(coldProfile));
  for (unsigned i = 0; i < extraTicks; ++i) {
    live.step();
    coldLive.step();
  }
  if (game::encodeSnapshot(live.exportState()) !=
      game::encodeSnapshot(coldLive.exportState()))
    throw std::runtime_error(std::string("Cold checkpoint resume diverged: ") +
                             label);
}

} // namespace

int main(int argc, char **argv) try {
  require(argc == 2, "usage: native-all-species-test INSTALL_ROOT");
  const std::filesystem::path install(argv[1]);
  const auto started = std::chrono::steady_clock::now();

  unsigned totalTicks = 0;
  unsigned totalProjectilesObserved = 0;

  // =========================================================================
  // 1. All 23 species catalog, CFG/HTH/ANI decoding, and dynamic summoning
  // =========================================================================
  {
    const auto all23 = encounter::allCreatureSpecies();
    require(all23.size() == 23, "expected 23 supported creature species");
    for (unsigned sp : all23) {
      require(encounter::isSupportedSpecies(sp), "isSupportedSpecies mismatch");
      const auto meta = encounter::speciesMetadata(sp);
      require(meta.has_value() && meta->type == sp, "species metadata missing");
    }

    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = all23;
    req.initialGuards = {{5, 0}, {21, 1}};
    req.poolCapacity = 32; // 2 wizards + 2 guards + 28 dynamic pool slots (23 player + AI headroom)
    req.startingMana = 3000;
    req.humanPlayer = true;
    const auto bytes = encounter::loadRealmBattleInputs(install, req);
    auto profile = encounter::decodeInputs(bytes);
    require(profile.dynamicSpecies.size() == 23u + profile.dynamicSpecies.count(27u),
            "expected all 23 dynamic species decoded (plus optional Hermes 27)");
    for (unsigned sp : all23)
      require(profile.dynamicSpecies.count(sp) == 1u,
              "expected requested species 1..23 decoded");

    // Verify exact installed species capabilities for all groups.
    const std::set<unsigned> expectedFlyers{4, 6, 12, 15, 18};
    const std::set<unsigned> expectedRanged{1, 2, 3, 8, 9, 10, 18, 20, 23};
    const std::set<unsigned> expectedUndead{11, 12, 13, 14, 23};
    const std::set<unsigned> expectedNonPhysical{8, 11, 22};
    const std::set<unsigned> expectedFireImmune{6, 13};

    for (unsigned sp : all23) {
      const auto &ls = profile.dynamicSpecies.at(sp);
      const auto &nt = profile.native.types.at(sp);
      require(ls.canFly == (expectedFlyers.count(sp) != 0),
              "species canFly classification mismatch");
      require((ls.rangedSpell != 0) == (expectedRanged.count(sp) != 0),
              "species ranged classification mismatch");
      if (sp == 1u)
        require(ls.rangedSpell == 94u, "Brownie must throw Stone (SPELL_94)");
      if (sp == 2u)
        require(ls.rangedSpell == 95u, "Centaur must throw Spear (SPELL_95)");
      if (sp == 3u)
        require(ls.rangedSpell == 93u, "Elf must shoot Arrow (SPELL_93)");
      if (sp == 10u)
        require(ls.rangedSpell == 94u, "Redcap must throw Stone (SPELL_94)");
      require(ls.isUndead == (expectedUndead.count(sp) != 0),
              "species undead classification mismatch");
      require((!ls.isPhysical) == (expectedNonPhysical.count(sp) != 0),
              "species physical classification mismatch");
      require((ls.burnTime == 0 && ls.burnDamage == 0) ==
                  (expectedFireImmune.count(sp) != 0),
              "species fire-immune classification mismatch");
      if (ls.canFly) {
        unsigned flightSum = 0;
        for (unsigned k = 24; k < 48; ++k)
          flightSum += nt.scalar.type_d8[k];
        require(flightSum > 0 && nt.regionalFlightClearance > 0,
                "flyer flight ANI movement bank missing");
      }
    }

    // Dynamically summon all 23 species in one battle + step + cold resume.
    // Keep enemy AI wizard out of the 28-slot pool while Wizard 0 steps through
    // all 23 summonThrow travel arcs.
    profile.initial.native.wizards->admission.resource[1] = 0;
    auto live = encounter::createLive(profile, 31);
    const game::Handle wiz0{0, live.continuation().generations[0]};
    std::set<unsigned> summonedTypes;
    // Launch in three compact batches within the 16-slot wizard effect pool and
    // step each batch through its summonThrow travel arc before checking spawns.
    for (std::size_t idx = 0; idx < all23.size(); ++idx) {
      const unsigned sp = all23[idx];
      game::CreatureIntent cast{wiz0, game::CreatureOrderKind::cast, {}, {}};
      cast.spell = sp;
      live.command(cast);
      require(hasSummonThrowInFlight(live, 0),
              "all-23 summon did not launch summonThrow arc");
      summonedTypes.insert(sp);
      if ((idx + 1u) == 8u || (idx + 1u) == 16u || (idx + 1u) == all23.size())
        totalTicks += stepUntilSummonThrowsLand(live, 0);
    }
    require(summonedTypes.size() == 23, "failed to summon all 23 species");

    // Verify all 23 species landed as active owner-0 creatures, Wraith (13)
    // spawned stealthed, and Eye (22) spawned non-physical immobile.
    std::set<unsigned> liveOwner0Types;
    bool sawWraithStealth = false, sawEyeProfile = false;
    for (const auto &a : live.continuation().world.creatures) {
      if (a.ai.active && a.ai.owner == 0 && a.ai.type != 0)
        liveOwner0Types.insert(a.ai.type);
      if (a.ai.active && a.ai.type == 13) {
        // Exact Chaos.exe 0x0050652e..0x00506542: Wraith spawns with +0x8c = 100 (0x64).
        require(a.specialVision == 100, "Wraith did not spawn stealthed (+0x8c == 100)");
        sawWraithStealth = true;
      }
      if (a.ai.active && a.ai.type == 22) {
        require(!profile.native.types[22].isPhysical && !a.ai.physical &&
                    a.movementKind == 0,
                "Eye did not bind non-physical immobile profile");
        sawEyeProfile = true;
      }
    }
    require(liveOwner0Types == summonedTypes,
            "not all 23 summoned species landed in dynamic pool");
    require(sawWraithStealth && sawEyeProfile,
            "missing Wraith or Eye after all-23 summon");

    for (unsigned t = 0; t < 32; ++t) {
      live.step();
      ++totalTicks;
    }
    verifyColdResume(live, 16, "all-23 dynamic summon battle");
    totalTicks += 16;
  }

  // =========================================================================
  // 2. Pillar 1: Ranged attackers, general projectile pool, 3D LOS, mid-flight resume
  // =========================================================================
  {
    struct RangedCase {
      const char *label;
      unsigned attacker;
      unsigned defender;
      unsigned expectedSpell;
      bool expectBurn;
      bool expectStun;
      bool expectDamage;
    };
    const std::vector<RangedCase> rangedCases = {
        {"Redcap-Stone-vs-Zombie", 10, 14, 94, false, false, true},
        {"Manticore-Quill-vs-Hero", 9, 5, 96, false, false, true},
        {"Elf-Arrow-vs-Troll", 3, 21, 93, false, false, true},
        {"Centaur-Spear-vs-Troll", 2, 21, 95, false, false, true},
        {"Brownie-Stone-vs-Troll", 1, 21, 94, false, false, true},
        {"Dragon-Fire-vs-Troll", 18, 21, 99, true, false, true},
        {"BlackDog-Gaze-vs-Hero", 8, 5, 97, false, true, false},
        {"ChampLaw-Gaze-vs-ChampChaos", 20, 23, 101, false, true, false},
        {"ChampChaos-Pestilence-vs-Hero", 23, 5, 102, false, false, true},
    };

    for (const auto &rc : rangedCases) {
      auto bytes = encounter::loadSpeciesSkirmishInputs(
          install, {0, 0, 14, 14}, {{rc.attacker, 0}, {rc.defender, 1}});
      auto profile = encounter::decodeInputs(bytes);
      // Place attacker and defender within ranged distance (>1 cell apart, clear LOS).
      auto &c = profile.initial;
      cs::NativeCreatureGeometry geom(c, profile.native);
      const auto stands0 = geom.initialStands(0);
      bool placed = false;
      const int sep = c.world.creatures[0].width == 2 ? 4 : 3;
      for (const auto &p0 : stands0) {
        if (p0.x < 2 || p0.x > 7 || p0.y < 2 || p0.y > 10)
          continue;
        const cs::model::Cell p1{p0.x + sep, p0.y, p0.z};
        if (p1.x >= 12)
          continue;
        auto &a0 = c.world.creatures[0];
        auto &a1 = c.world.creatures[1];
        geom.reserve(a0, a0.ai.position, false);
        geom.reserve(a1, a1.ai.position, false);
        if (geom.legal(a0, p0) && geom.ground(a0, p0) &&
            geom.legal(a1, p1) && geom.ground(a1, p1)) {
          a0.ai.position = a0.destination = a0.ai.home = p0;
          a1.ai.position = a1.destination = a1.ai.home = p1;
          c.execution[0].roamHome = p0;
          c.execution[1].roamHome = p1;
          geom.snap(a0, p0);
          geom.snap(a1, p1);
          geom.reserve(a0, p0, true);
          geom.reserve(a1, p1, true);
          if (encounter::hasClearProjectileShot(c, profile, 0, 1,
                                                rc.expectedSpell)) {
            placed = true;
            break;
          }
          geom.reserve(a0, p0, false);
          geom.reserve(a1, p1, false);
        } else {
          geom.reserve(a0, a0.ai.position, true);
          geom.reserve(a1, a1.ai.position, true);
        }
      }
      if (!placed)
        throw std::runtime_error(std::string("failed to place: ") + rc.label);
      // Keep defender stationary (non-autonomous) so ranged firing is isolated.
      c.world.ownerEligible[1] = false;
      cs::prepareNativeContinuation(c, profile.native);

      auto live = encounter::createLive(profile, 17);
      // Issue attack order to attacker (slot 0) against defender (slot 1); hold defender still.
      live.command({{0, live.continuation().generations[0]},
                    game::CreatureOrderKind::attack,
                    {},
                    game::Handle{1, live.continuation().generations[1]}});
      live.command({{1, live.continuation().generations[1]},
                    game::CreatureOrderKind::clear,
                    {},
                    {}});

      const unsigned initialHp = live.continuation().world.creatures[1].ai.health;
      bool sawProjectile = false;
      bool verifiedMidFlightCold = false;
      bool sawBurn = false;
      bool sawStun = false;
      bool sawDamage = false;

      for (unsigned t = 0; t < 240; ++t) {
        live.step();
        ++totalTicks;
        const auto &cur = live.continuation();
        for (const auto &pr : cur.native.projectiles) {
          if (pr.active && pr.spell == rc.expectedSpell) {
            sawProjectile = true;
            ++totalProjectilesObserved;
            if (!verifiedMidFlightCold) {
              verifyColdResume(live, 4, rc.label);
              totalTicks += 4;
              verifiedMidFlightCold = true;
            }
          }
        }
        const auto &curAfter = live.continuation();
        if (curAfter.world.creatures[1].ai.health < initialHp)
          sawDamage = true;
        if (curAfter.maintenance[1].status744 > 0)
          sawBurn = true;
        if (encounter::statistics(curAfter).stuns > 0)
          sawStun = true;
        if (sawProjectile && verifiedMidFlightCold &&
            (!rc.expectDamage || sawDamage) &&
            (!rc.expectBurn || sawBurn) &&
            (!rc.expectStun || sawStun))
          break;
      }
      if (!sawProjectile) {
        const auto &a0 = live.continuation().world.creatures[0];
        const auto &a1 = live.continuation().world.creatures[1];
        std::cerr << "DIAG " << rc.label << " a0=(" << a0.ai.position.x << ","
                  << a0.ai.position.y << "," << a0.ai.position.z
                  << ") beh=" << a0.ai.behavior << " act=" << a0.ai.action
                  << " tgt=" << a0.ai.target << " rngD=" << a0.rangedDistance
                  << " a1=(" << a1.ai.position.x << "," << a1.ai.position.y
                  << "," << a1.ai.position.z << ") hp=" << a1.ai.health << "/"
                  << a1.ai.maximumHealth
                  << " clear=" << encounter::hasClearProjectileShot(live.continuation(), profile, 0, 1, rc.expectedSpell)
                  << " hits=" << encounter::statistics(live.continuation()).hits
                  << "\n";
        throw std::runtime_error(std::string("no projectile fired: ") + rc.label);
      }
      if (!verifiedMidFlightCold)
        throw std::runtime_error(std::string("no mid-flight cold resume: ") + rc.label);
      if (rc.expectDamage && !sawDamage)
        throw std::runtime_error(std::string("no damage dealt: ") + rc.label);
      if (rc.expectBurn && !sawBurn)
        throw std::runtime_error(std::string("no burn applied: ") + rc.label);
      if (rc.expectStun && !sawStun)
        throw std::runtime_error(std::string("no stun applied: ") + rc.label);
    }

    // 3D LOS negative check: invalid indices / self-shot must return false.
    auto losProfile = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
        install, {0, 0, 12, 12}, {{10, 0}, {14, 1}}));
    require(!encounter::hasClearProjectileShot(losProfile.initial, losProfile, 0,
                                               0, 95),
            "self-shot LOS should be false");
    require(!encounter::hasClearProjectileShot(losProfile.initial, losProfile, 0,
                                               99, 95),
            "out-of-range LOS should be false");
  }

  // =========================================================================
  // 3. Pillar 2: Flyers (Griffin, Phoenix, Vampire, Bat, Dragon) —
  //    3D air occupancy, ascent/descent, landing, fall damage, Dragon air gate
  // =========================================================================
  {
    // 3a. Griffin (4) ascent -> 3D air occupancy -> mid-flight cold resume ->
    //     forced descent (behavior 16) -> ground landing + fall damage!
    auto bytes = encounter::loadSpeciesSkirmishInputs(
        install, {0, 0, 14, 14}, {{4, 0}, {18, 1}});
    auto profile = encounter::decodeInputs(bytes);
    auto &init = profile.initial;
    const int startZ = init.world.creatures[0].ai.position.z;
    // Start Griffin in behavior 15 / action 23 (tickAscendingAction).
    init.world.creatures[0].ai.behavior = 15;
    init.world.creatures[0].ai.action = 23;
    init.execution[0].actionCallback = 23;
    init.bindings[0] = static_cast<cs::model::CommandBehaviorBinding>(15);
    // Keep Dragon passive so we measure pure flight & fall damage cleanly.
    init.world.creatures[1].ai.owner = 0;

    auto live = encounter::createLive(profile, 17);
    bool climbedAirborne = false;
    int peakZ = startZ;
    for (unsigned t = 0; t < 16; ++t) {
      live.step();
      ++totalTicks;
      const auto &g = live.continuation().world.creatures[0];
      if (g.ai.position.z > peakZ)
        peakZ = g.ai.position.z;
      if (g.ai.position.z >= startZ + 4) {
        climbedAirborne = true;
        break;
      }
    }
    require(climbedAirborne && peakZ >= startZ + 4,
            "Griffin failed to ascend into 3D air cells");

    // Verify 3D air cell occupancy is reserved at peakZ!
    {
      const auto &c = live.continuation();
      const auto pos = c.world.creatures[0].ai.position;
      const auto d = c.world.dimensions;
      const auto idx =
          (std::size_t(pos.z) * std::size_t(d.y) + std::size_t(pos.y)) *
              std::size_t(d.x) +
          std::size_t(pos.x);
      require(c.native.cells[idx].occupant == 1,
              "Griffin air cell missing 3D occupancy reservation");
    }

    // Trigger forced descent (behavior 16 / action 24, tickDescendingAction)
    // and verify cold checkpoint resume mid-descent + fall damage on landing!
    auto state = live.exportState();
    auto cont = cs::decode(state.systems);
    cont.world.creatures[0].ai.flying = 1;
    cont.world.creatures[0].ai.behavior = 16;
    cont.world.creatures[0].ai.action = 24;
    cont.execution[0].actionCallback = 24;
    cont.bindings[0] = static_cast<cs::model::CommandBehaviorBinding>(16);
    cont.movement[0].landingKind = unsigned(peakZ);
    state.systems = cs::encode(cont);
    auto descLive = command_session::LiveSession::fromState(
        state, encounter::runtime(profile));

    const unsigned hpBeforeFall =
        descLive.continuation().world.creatures[0].ai.health;
    verifyColdResume(descLive, 2, "Griffin mid-descent");
    totalTicks += 2;
    bool landed = false;
    for (unsigned t = 0; t < 40; ++t) {
      descLive.step();
      ++totalTicks;
      const auto &g = descLive.continuation().world.creatures[0];
      if (!g.ai.flying && g.ai.position.z <= startZ + 1) {
        landed = true;
        break;
      }
    }
    require(landed, "Griffin failed to land during tickDescendingAction");
    require(descLive.continuation().world.creatures[0].ai.health < hpBeforeFall,
            "Griffin did not receive fall damage after high drop");

    // 3b. Bat (15) forced fall -> instant lethal fall damage (type == 15 rule)!
    auto batProfile = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
        install, {0, 0, 14, 14}, {{15, 0}, {6, 1}}));
    auto &bc = batProfile.initial;
    const int batStartZ = bc.world.creatures[0].ai.position.z;
    bc.world.creatures[0].ai.behavior = 15;
    bc.world.creatures[0].ai.action = 23;
    bc.execution[0].actionCallback = 23;
    bc.bindings[0] = static_cast<cs::model::CommandBehaviorBinding>(15);
    bc.world.creatures[1].ai.owner = 0;
    auto batLive = encounter::createLive(batProfile, 17);
    for (unsigned t = 0; t < 6; ++t) {
      batLive.step();
      ++totalTicks;
    }
    auto batState = batLive.exportState();
    auto batCont = cs::decode(batState.systems);
    require(batCont.world.creatures[0].ai.position.z > batStartZ,
            "Bat failed to ascend");
    batCont.world.creatures[0].ai.flying = 1;
    batCont.world.creatures[0].ai.behavior = 16;
    batCont.world.creatures[0].ai.action = 24;
    batCont.execution[0].actionCallback = 24;
    batCont.bindings[0] = static_cast<cs::model::CommandBehaviorBinding>(16);
    batCont.movement[0].landingKind =
        unsigned(batCont.world.creatures[0].ai.position.z);
    batState.systems = cs::encode(batCont);
    auto batFall = command_session::LiveSession::fromState(
        batState, encounter::runtime(batProfile));
    for (unsigned t = 0; t < 40; ++t) {
      batFall.step();
      ++totalTicks;
      if (batFall.continuation().world.creatures[0].ai.health == 0)
        break;
    }
    require(batFall.continuation().world.creatures[0].ai.health == 0,
            "Bat failed lethal fall-damage rule");

    // 3c. Dragon (18) airborne ranged gate: flying Dragon does not shoot,
    //     while grounded Dragon shoots Fire Attack!
    auto dragonProfile =
        encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
            install, {0, 0, 14, 14}, {{18, 0}, {21, 1}}));
    dragonProfile.initial.world.creatures[0].ai.flying = 1;
    auto dragonAir = encounter::createLive(dragonProfile, 17);
    dragonAir.command({{0, 1}, game::CreatureOrderKind::attack, {}, game::Handle{1, 1}});
    dragonAir.command({{1, 1}, game::CreatureOrderKind::clear, {}, {}});
    for (unsigned t = 0; t < 20; ++t) {
      dragonAir.step();
      ++totalTicks;
      for (const auto &pr : dragonAir.continuation().native.projectiles)
        require(!pr.active, "airborne Dragon should not fire breath");
    }
  }

  // =========================================================================
  // 4. Pillar 3: Undead, non-physical magic-only immunity, fire immunity,
  //    Vampire life drain, Basilisk venom, Black Dog explosion, Phoenix burst,
  //    Wraith stealth vs Eye true sight
  // =========================================================================
  {
    // 4a. Non-physical magic-only missile immunity: Elf (physical Arrow 93) vs
    //     non-physical Eye (22) deals 0 missile damage; Champ of Law (Magic
    //     Arrow 98) damages Eye (22)!
    auto runRangedPair = [&](unsigned atk, unsigned def, unsigned spell) {
      auto prof = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
          install, {0, 0, 14, 14}, {{atk, 0}, {def, 1}}));
      auto &c = prof.initial;
      cs::NativeCreatureGeometry geom(c, prof.native);
      const auto stands0 = geom.initialStands(0);
      bool placed = false;
      for (const auto &p0 : stands0) {
        if (p0.x < 2 || p0.x > 8 || p0.y < 2 || p0.y > 10)
          continue;
        const cs::model::Cell p1{p0.x + 3, p0.y, p0.z};
        auto &a0 = c.world.creatures[0], &a1 = c.world.creatures[1];
        geom.reserve(a0, a0.ai.position, false);
        geom.reserve(a1, a1.ai.position, false);
        if (geom.legal(a0, p0) && geom.ground(a0, p0) &&
            geom.legal(a1, p1) && geom.ground(a1, p1)) {
          a0.ai.position = a0.destination = a0.ai.home = p0;
          a1.ai.position = a1.destination = a1.ai.home = p1;
          c.execution[0].roamHome = p0;
          c.execution[1].roamHome = p1;
          geom.snap(a0, p0);
          geom.snap(a1, p1);
          geom.reserve(a0, p0, true);
          geom.reserve(a1, p1, true);
          if (encounter::hasClearProjectileShot(c, prof, 0, 1, spell)) {
            placed = true;
            break;
          }
          geom.reserve(a0, p0, false);
          geom.reserve(a1, p1, false);
        } else {
          geom.reserve(a0, a0.ai.position, true);
          geom.reserve(a1, a1.ai.position, true);
        }
      }
      require(placed, "failed to place ranged immunity test pair");
      // Keep defender peaceful/stationary so only ranged projectiles are measured.
      c.world.relation[1][0] = 1;
      cs::prepareNativeContinuation(c, prof.native);
      auto live = encounter::createLive(prof, 17);
      const unsigned hp0 = live.continuation().world.creatures[1].ai.health;
      live.command({{0, 1}, game::CreatureOrderKind::attack, {}, game::Handle{1, 1}});
      live.command({{1, 1}, game::CreatureOrderKind::clear, {}, {}});
      bool fired = false;
      for (unsigned t = 0; t < 160; ++t) {
        live.step();
        ++totalTicks;
        bool anyActive = false;
        for (const auto &pr : live.continuation().native.projectiles) {
          if (pr.active) {
            fired = true;
            anyActive = true;
          }
        }
        if (fired && (!anyActive || live.continuation().world.creatures[1].ai.health < hp0))
          break;
      }
      require(fired, "ranged immunity pair did not fire");
      return std::pair<unsigned, unsigned>{
          hp0 - live.continuation().world.creatures[1].ai.health,
          live.continuation().maintenance[1].status744};
    };

    const auto [elfVsEyeDmg, elfVsEyeBurn] = runRangedPair(3, 22, 93);
    (void)elfVsEyeBurn;
    require(elfVsEyeDmg == 0,
            "physical Arrow should not damage non-physical Eye");

    // Champion of Chaos (23) fires magical spell 102 (per PE32 0x005034b7).
    const auto [chaosVsEyeDmg, chaosVsEyeBurn] = runRangedPair(23, 22, 102);
    (void)chaosVsEyeBurn;
    require(chaosVsEyeDmg > 0,
            "magical Champion of Chaos bolt (102) must damage non-physical Eye");

    // 4b. Fire immunity: Dragon Fire Attack (99) deals 0 damage & 0 burn to
    //     fire-immune Phoenix (6)!
    const auto [dragonVsPhoenixDmg, dragonVsPhoenixBurn] =
        runRangedPair(18, 6, 99);
    require(dragonVsPhoenixDmg == 0 && dragonVsPhoenixBurn == 0,
            "Phoenix should be immune to Dragon Fire Attack");

    // 4c. Undead Cure refusal in wizard battle!
    {
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Plains";
      req.section = "CPsec01";
      req.summonRoster = {14, 17}; // Zombie + Crocodile
      req.initialGuards = {{14, 0}, {17, 1}};
      req.poolCapacity = 8;
      req.startingMana = 200;
      req.humanPlayer = true;
      auto prof = encounter::decodeInputs(
          encounter::loadRealmBattleInputs(install, req));
      prof.initial.world.creatures[2].ai.health = 20; // wounded Zombie
      auto live = encounter::createLive(prof, 17);
      expectFailure(
          [&] {
            game::CreatureIntent cure{{0, live.continuation().generations[0]},
                                      game::CreatureOrderKind::cast,
                                      {},
                                      game::Handle{2, live.continuation().generations[2]}};
            cure.spell = 41;
            live.command(cure);
          },
          "Cure on undead Zombie");
    }

    // 4d. Vampire (12) life drain on living Troll (21) melee!
    {
      auto prof = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
          install, {0, 0, 12, 12}, {{12, 0}, {21, 1}}));
      prof.initial.world.creatures[0].ai.health = 60; // wounded Vampire
      auto live = encounter::createLive(prof, 17);
      live.command({{0, 1}, game::CreatureOrderKind::attack, {}, game::Handle{1, 1}});
      live.command({{1, 1}, game::CreatureOrderKind::clear, {}, {}});
      bool drained = false;
      unsigned prevHp = 60;
      for (unsigned t = 0; t < 300; ++t) {
        live.step();
        ++totalTicks;
        const unsigned curHp = live.continuation().world.creatures[0].ai.health;
        if (curHp > prevHp) {
          drained = true;
          break;
        }
        prevHp = curHp;
      }
      require(drained, "Vampire life drain did not heal on living melee hit");
    }

    // 4e. Basilisk (16) venom poisons living Troll (21) but not undead Zombie (14)!
    {
      auto runBasilisk = [&](unsigned targetSpecies) {
        auto prof = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
            install, {0, 0, 12, 12}, {{16, 0}, {targetSpecies, 1}}));
        prof.initial.world.relation[1][0] = 1; // let 21-HP Basilisk land its strike first
        auto live = encounter::createLive(prof, 17);
        live.command({{0, 1}, game::CreatureOrderKind::attack, {}, game::Handle{1, 1}});
        live.command({{1, 1}, game::CreatureOrderKind::clear, {}, {}});
        unsigned maxPoison = 0;
        for (unsigned t = 0; t < 300; ++t) {
          live.step();
          ++totalTicks;
          maxPoison =
              std::max(maxPoison, live.continuation().maintenance[1].status8d5);
          if (encounter::statistics(live.continuation()).hits > 0 &&
              live.continuation().world.creatures[1].ai.health > 0)
            break;
        }
        require(encounter::statistics(live.continuation()).hits > 0,
                "Basilisk did not land melee hit");
        return maxPoison;
      };
      require(runBasilisk(21) > 0, "Basilisk did not poison living Troll");
      require(runBasilisk(14) == 0, "Basilisk should not poison undead Zombie");
    }

    // 4f. Black Dog (8) death explosion & Phoenix (6) death fire burst!
    {
      auto testDeathBurst = [&](unsigned dyingType, unsigned victimType,
                                bool expectDamage) {
        auto prof = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
            install, {0, 0, 12, 12}, {{dyingType, 0}, {victimType, 1}}));
        auto &c = prof.initial;
        cs::NativeCreatureGeometry geom(c, prof.native);
        // Place victim adjacent (distance 1-2) to dying actor, set dying HP to 1
        // and let enemy kill it in melee!
        const auto p0 = c.world.creatures[0].ai.position;
        geom.reserve(c.world.creatures[1], c.world.creatures[1].ai.position,
                     false);
        bool adj = false;
        for (int dy = -2; dy <= 2 && !adj; ++dy) {
          for (int dx = -2; dx <= 2 && !adj; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != 2)
              continue;
            const cs::model::Cell q{p0.x + dx, p0.y + dy, p0.z};
            if (q.x >= 1 && q.x < 10 && q.y >= 1 && q.y < 10 &&
                geom.legal(c.world.creatures[1], q) &&
                geom.ground(c.world.creatures[1], q)) {
              c.world.creatures[1].ai.position = q;
              c.world.creatures[1].destination = q;
              c.world.creatures[1].ai.home = q;
              c.execution[1].roamHome = q;
              geom.snap(c.world.creatures[1], q);
              geom.reserve(c.world.creatures[1], q, true);
              adj = true;
            }
          }
        }
        require(adj, "failed to place adjacent enemy for death burst");
        c.world.creatures[0].ai.health = 1;
        cs::prepareNativeContinuation(c, prof.native);
        auto live = encounter::createLive(prof, 17);
        const unsigned victimHp0 =
            live.continuation().world.creatures[1].ai.health;
        // Command victim to kill the 1-HP Black Dog / Phoenix; hold dying actor idle.
        live.command({{0, 1}, game::CreatureOrderKind::clear, {}, {}});
        live.command({{1, 1}, game::CreatureOrderKind::attack, {}, game::Handle{0, 1}});
        for (unsigned t = 0; t < 200; ++t) {
          live.step();
          ++totalTicks;
          if (!live.continuation().world.creatures[0].ai.active)
            break;
        }
        require(!live.continuation().world.creatures[0].ai.active,
                "dying burst actor was not removed");
        const unsigned victimHp1 =
            live.continuation().world.creatures[1].ai.health;
        if (expectDamage)
          require(victimHp1 < victimHp0,
                  "death burst did not damage adjacent enemy");
        else
          require(victimHp1 == victimHp0,
                  "fire-immune enemy should not take Phoenix death burst");
      };
      testDeathBurst(8, 5, true);  // Black Dog explosion hits Hero
      testDeathBurst(6, 5, true);  // Phoenix death fire burst hits Hero
      testDeathBurst(6, 13, false); // Phoenix death fire burst spares fire-immune Wraith
    }

    // 4g. Wraith (13) natural stealth vs Hero (5) vs Eye (22) true sight!
    {
      auto prof = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
          install, {0, 0, 14, 14}, {{13, 0}, {5, 1}, {22, 2}}));
      encounter::enableRegionalNavigation(prof);
      encounter::enableOwnerVisibility(prof);
      auto live = encounter::createLive(prof, 17);
      // Keep all 3 idle so Wraith isn't engaged.
      for (unsigned slot = 0; slot < 3; ++slot)
        live.command({{slot, 1}, game::CreatureOrderKind::clear, {}, {}});
      for (unsigned t = 0; t < 40; ++t) {
        live.step();
        ++totalTicks;
      }
      const auto &wraith = live.continuation().world.creatures[0];
      require(wraith.specialVision == 100, "Wraith lost permanent stealth (+0x8c == 100)");
      require(wraith.ai.visible[1] == 0,
              "Hero should not see stealthed Wraith");
      require(wraith.ai.visible[2] > 0,
              "Eye true sight must reveal stealthed Wraith");
    }
  }

  // =========================================================================
  // 5. Pillar 4: World objects, artifacts (pickup/use/chest/destructible),
  //    and observation-point fog-of-war beyond creature sight
  // =========================================================================
  {
    // 5a. Artifacts (food heal, food pickup, mana artifact, talisman spell grant,
    //     chest open, destructible crate -> loot drop) + non-collector Bat refusal.
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {5, 15, 21}; // Hero, Bat, Troll (spell 10 Redcap not yet learned)
    req.initialGuards = {{5, 0}, {21, 1}};
    req.poolCapacity = 8;
    req.startingMana = 100;
    req.humanPlayer = true;
    auto prof = encounter::decodeInputs(
        encounter::loadRealmBattleInputs(install, req));
    require(!prof.initial.native.wizards->controllers[0].learned[10],
            "spell 10 should start unlearned before talisman");
    // Wound Hero (slot 2) to test immediate food heal, and place mana/chest near Wizard 0.
    prof.initial.world.creatures[2].ai.health =
        prof.initial.world.creatures[2].ai.maximumHealth - 40;

    const auto wizPos = prof.initial.world.creatures[0].ai.position;
    const auto heroPos = prof.initial.world.creatures[2].ai.position;

    cs::NativeWorldObject foodObj;
    foodObj.category = cs::NativeWorldObjectKind::food;
    foodObj.objectType = 0;
    foodObj.position = heroPos;
    foodObj.magnitude = 25;
    const unsigned foodId = encounter::addWorldObject(prof.initial, foodObj);

    cs::NativeWorldObject manaObj;
    manaObj.category = cs::NativeWorldObjectKind::manaArtifact;
    manaObj.objectType = 19;
    manaObj.position = wizPos;
    manaObj.magnitude = 30;
    const unsigned manaId = encounter::addWorldObject(prof.initial, manaObj);

    cs::NativeWorldObject talismanObj;
    talismanObj.category = cs::NativeWorldObjectKind::talisman;
    talismanObj.objectType = 20;
    talismanObj.position = heroPos;
    talismanObj.magnitude = 10;
    talismanObj.spellGrant = 10; // grants Redcap spell!
    const unsigned talismanId =
        encounter::addWorldObject(prof.initial, talismanObj);

    cs::NativeWorldObject chestObj;
    chestObj.category = cs::NativeWorldObjectKind::chest;
    chestObj.objectType = 62;
    chestObj.position = wizPos;
    chestObj.magnitude = 20;
    const unsigned chestId = encounter::addWorldObject(prof.initial, chestObj);

    cs::NativeWorldObject crateObj;
    crateObj.category = cs::NativeWorldObjectKind::destructible;
    crateObj.objectType = 65;
    crateObj.position = {std::min(prof.initial.world.dimensions.x - 2, heroPos.x + 2),
                         heroPos.y, heroPos.z};
    crateObj.health = crateObj.maximumHealth = 20;
    crateObj.magnitude = 15; // drops food on destruction
    const unsigned crateId = encounter::addWorldObject(prof.initial, crateObj);
    require(!prof.initial.actions.objects.objects.empty(),
            "interactive/destructible objects did not link into ObjectActionWorld");

    const unsigned manaBefore =
        prof.initial.native.wizards->admission.resource[0];
    const unsigned heroHpBefore = prof.initial.world.creatures[2].ai.health;

    // Verify CMD1 v33 cold checkpoint round-trip BEFORE stepping, then step through
    // the full Chaos.exe Effect 38 EAT_FOOD (39t) and Effect 39 OBJECT_TELEPORT (55t) lifecycles.
    auto live = encounter::createLive(prof, 17);
    verifyColdResume(live, 0, "world objects & artifacts pickup");
    for (int t = 0; t < 58; ++t) {
      live.step();
      ++totalTicks;
    }

    const auto &afterObj = live.continuation();
    require(!afterObj.native.worldObjects[foodId].active,
            "wounded Hero did not eat adjacent food artifact");
    require(afterObj.world.creatures[2].ai.health > heroHpBefore,
            "food artifact did not heal Hero");
    require(!afterObj.native.worldObjects[manaId].active,
            "Wizard did not collect adjacent mana artifact");
    require(!afterObj.native.worldObjects[chestId].active,
            "Wizard did not open adjacent chest");
    require(afterObj.native.wizards->admission.resource[0] > manaBefore,
            "mana artifact/chest did not increase Wizard mana");
    require(!afterObj.native.worldObjects[talismanId].active,
            "Hero did not pick up talisman artifact");
    require(afterObj.native.wizards->controllers[0].learned[10],
            "talisman did not teach Redcap spell to owner wizard");

    // Damage & destroy the destructible crate -> spawns food drop!
    auto state = live.exportState();
    auto cont = cs::decode(state.systems);
    const std::size_t countBefore = cont.native.worldObjects.size();
    require(!encounter::damageWorldObject(cont, crateId, 10),
            "crate should survive 10/20 damage");
    require(cont.native.worldObjects[crateId].health == 10,
            "crate health did not decrement");
    require(encounter::damageWorldObject(cont, crateId, 10),
            "crate should break at 0 HP");
    require(!cont.native.worldObjects[crateId].active,
            "destroyed crate stayed active");
    require(cont.native.worldObjects.size() == countBefore + 1 &&
                cont.native.worldObjects.back().active &&
                cont.native.worldObjects.back().category ==
                    cs::NativeWorldObjectKind::food,
            "destroyed crate did not drop loot food artifact");

    // Verify ArtifactUse=NONE creature (Bat 15) cannot pick up artifacts!
    {
      auto batProf = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
          install, {0, 0, 12, 12}, {{15, 0}, {13, 1}}));
      cs::NativeWorldObject item;
      item.category = cs::NativeWorldObjectKind::food;
      item.position = batProf.initial.world.creatures[0].ai.position;
      item.magnitude = 20;
      const unsigned itemId = encounter::addWorldObject(batProf.initial, item);
      batProf.initial.world.creatures[0].ai.health = 10;
      auto batLive = encounter::createLive(batProf, 17);
      batLive.step();
      ++totalTicks;
      require(batLive.continuation().native.worldObjects[itemId].active,
              "Bat (ArtifactUse=NONE) should not consume food artifact");
    }

    // 5b. Observation-point fog-of-war beyond creature sight (including expiry
    //     and trueSight vs stealthed Wraith)!
    {
      encounter::RealmMapRequest mreq;
      mreq.realm = "Celtic/Plains";
      mreq.section = "CPsec01";
      mreq.loadMps = true;
      auto mapProf = encounter::decodeInputs(
          encounter::loadRealmMapSkirmishInputs(install, mreq, {{5, 0}, {13, 1}}));
      // Separate Hero (owner 0) and Wraith (owner 1) by > 20 cells so Hero has
      // zero direct creature sight of Wraith.
      auto &mc = mapProf.initial;
      cs::NativeCreatureGeometry geom(mc, mapProf.native);
      const auto p0 = mc.world.creatures[0].ai.position;
      geom.reserve(mc.world.creatures[1], mc.world.creatures[1].ai.position,
                   false);
      bool farPlaced = false;
      for (int y = 2; y < mc.world.dimensions.y - 2 && !farPlaced; ++y) {
        for (int x = 2; x < mc.world.dimensions.x - 2 && !farPlaced; ++x) {
          if (std::max(std::abs(x - p0.x), std::abs(y - p0.y)) < 22)
            continue;
          for (int z = 1; z < mc.world.dimensions.z - 2; ++z) {
            const cs::model::Cell q{x, y, z};
            if (geom.legal(mc.world.creatures[1], q) &&
                geom.ground(mc.world.creatures[1], q)) {
              mc.world.creatures[1].ai.position = q;
              mc.world.creatures[1].destination = q;
              mc.world.creatures[1].ai.home = q;
              mc.execution[1].roamHome = q;
              geom.snap(mc.world.creatures[1], q);
              geom.reserve(mc.world.creatures[1], q, true);
              farPlaced = true;
              break;
            }
          }
        }
      }
      require(farPlaced, "failed to separate actors for observation-point fog test");
      cs::prepareNativeContinuation(mc, mapProf.native);
      encounter::enableRegionalNavigation(mapProf);
      encounter::enableOwnerVisibility(mapProf);
      const auto targetPos = mapProf.initial.world.creatures[1].ai.position;
      require(!encounter::cellObservedByOwner(mapProf.initial, mapProf, 0,
                                              targetPos),
              "distant cell should be in fog before observation point");

      // Add a non-trueSight observation point near stealthed Wraith: cell is
      // observed, but stealthed Wraith remains hidden!
      cs::NativeObservationPoint normalObs;
      normalObs.position = targetPos;
      normalObs.owner = 0;
      normalObs.range = 8;
      normalObs.permanent = false;
      normalObs.remaining = 3;
      normalObs.trueSight = false;
      encounter::addObservationPoint(mapProf.initial, normalObs);
      require(encounter::cellObservedByOwner(mapProf.initial, mapProf, 0,
                                             targetPos),
              "observation point should reveal distant cell");

      auto fogLive = encounter::createLive(mapProf, 17);
      fogLive.command({{0, 1}, game::CreatureOrderKind::clear, {}, {}});
      fogLive.command({{1, 1}, game::CreatureOrderKind::clear, {}, {}});
      fogLive.step();
      ++totalTicks;
      require(fogLive.continuation().world.creatures[1].ai.visible[0] == 0,
              "non-trueSight observation point should not reveal stealthed Wraith");
      verifyColdResume(fogLive, 1, "active timed observation point");
      totalTicks += 1;
      // Step past expiry (remaining was 3, 2 steps elapsed -> 1 more step expires it).
      fogLive.step();
      ++totalTicks;
      require(fogLive.continuation().native.observationPoints.empty(),
              "timed observation point did not expire");
      require(!encounter::cellObservedByOwner(fogLive.continuation(), mapProf,
                                              0, targetPos),
              "expired observation point should restore fog");

      // Now add a trueSight observation point -> reveals stealthed Wraith!
      auto tsState = fogLive.exportState();
      auto tsCont = cs::decode(tsState.systems);
      cs::NativeObservationPoint trueObs;
      trueObs.position = targetPos;
      trueObs.owner = 0;
      trueObs.range = 8;
      trueObs.permanent = true;
      trueObs.trueSight = true;
      encounter::addObservationPoint(tsCont, trueObs);
      tsState.systems = cs::encode(tsCont);
      auto tsLive = command_session::LiveSession::fromState(
          tsState, encounter::runtime(mapProf));
      tsLive.step();
      ++totalTicks;
      require(tsLive.continuation().world.creatures[1].ai.visible[0] == 30,
              "trueSight observation point did not reveal stealthed Wraith");
    }
  }

  // =========================================================================
  // 6. Determinism & CMD1 v33 negative controls
  // =========================================================================
  {
    const auto runMixed = [&]() {
      auto bytes = encounter::loadSpeciesSkirmishInputs(
          install, {0, 0, 16, 16},
          {{10, 0}, {4, 0}, {12, 0}, {9, 1}, {18, 1}, {11, 1}});
      auto prof = encounter::decodeInputs(bytes);
      encounter::enableRegionalNavigation(prof);
      encounter::enableOwnerVisibility(prof);
      auto live = encounter::createLive(prof, 73);
      for (unsigned t = 0; t < 128; ++t) {
        live.step();
        ++totalTicks;
      }
      return digestBytes(game::encodeSnapshot(live.exportState()));
    };
    const auto d1 = runMixed();
    const auto d2 = runMixed();
    require(d1 == d2, "non-deterministic all-species skirmish replay");

    // Negative control: CMD1 v32 write must refuse non-empty v33 state!
    auto prof = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
        install, {0, 0, 12, 12}, {{10, 0}, {14, 1}}));
    cs::NativeObservationPoint op;
    op.position = {1, 1, 1};
    op.owner = 0;
    op.range = 6;
    encounter::addObservationPoint(prof.initial, op);
    expectFailure([&] { (void)cs::encode(prof.initial, 32); },
                  "CMD1 v32 write with v33 observationPoints");
    // Out-of-bounds observation point must refuse.
    expectFailure(
        [&] {
          cs::NativeObservationPoint bad;
          bad.position = {999, 0, 0};
          bad.owner = 0;
          encounter::addObservationPoint(prof.initial, bad);
        },
        "out-of-bounds observation point");
  }

  const auto elapsedMs =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - started)
          .count();
  std::cout << "native-all-species-test PASS: species=23/23 ranged_cases=9"
            << " flyers=5 undead=5 non_physical=3 fire_immune=2"
            << " projectiles_observed=" << totalProjectilesObserved
            << " world_objects=ok obs_fog=ok ticks=" << totalTicks
            << " elapsed_ms=" << elapsedMs << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-all-species-test FAIL: " << error.what() << '\n';
  return 1;
}
