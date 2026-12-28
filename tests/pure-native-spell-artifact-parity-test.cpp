#include "../apps/command-session/native_geometry.hpp"
#include "../apps/command-session/native_owner_task_inputs.hpp"
#include "../apps/command-session/native_owner_visibility.hpp"
#include "../apps/command-session/native_regional.hpp"
#include "../apps/command-session/native_regional_graph.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/commander.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../apps/native-encounter/spell_catalog_internal.hpp"
#include "../apps/native-encounter/strategic_ai.hpp"
#include "../reconstruction/creature-ai/owner_task6_owner.hpp"
#include "../reconstruction/creature-ai/regional_startup_graph.hpp"
#include "../reconstruction/rendering/actor_ownership.hpp"
#include "../reconstruction/rendering/creature_footprint.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_los_projectile.hpp"
#include "../game/simulation/pe32_spell_ai_scoring.hpp"
#include "../game/simulation/pe32_spell_handlers.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>

namespace {
namespace cs = mnm::command_session;
namespace m = cs::model;
namespace encounter = mnm::encounter;
namespace game = mnm::game;

void require(bool ok, const char *why) {
  if (!ok)
    throw std::runtime_error(why);
}

game::CreatureIntent makeActorCast(const cs::LiveSession &live, unsigned caster,
                                   unsigned spell, unsigned target) {
  const auto &c = live.continuation();
  game::CreatureIntent intent{{caster, c.generations.at(caster)},
                              game::CreatureOrderKind::cast,
                              {},
                              {}};
  intent.spell = spell;
  intent.target = game::Handle{target, c.generations.at(target)};
  return intent;
}

game::CreatureIntent makeGroundCast(const cs::LiveSession &live, unsigned caster,
                                    unsigned spell, m::Cell aim) {
  const auto &c = live.continuation();
  game::CreatureIntent intent{{caster, c.generations.at(caster)},
                              game::CreatureOrderKind::cast,
                              {aim.x, aim.y, aim.z},
                              {}};
  intent.spell = spell;
  return intent;
}

void ensureWizardReady(cs::LiveSession &live, unsigned caster) {
  live.mutate([caster](cs::Continuation &c) {
    auto &w = c.world.creatures.at(caster);
    w.ai.motion = false;
    w.ai.engaged = 0;
    w.ai.incoming = 0;
    w.ai.target = -1;
    w.ai.action = 0;
    w.ai.behavior = 0;
    w.ai.pending = 0;
    w.ai.readiness = 0;
    w.block7c = 0;
    w.blockDE3 = 0;
    w.block71c = 0;
    w.block723 = 0;
    c.execution.at(caster).rangedDeadline = 0;
    if (c.native.wizards) {
      c.native.wizards->admission.resource.at(caster) = 2000u * 256u;
      c.native.wizards->blastPoolLeases.clear();
    }
  });
}

encounter::Profile makeTestProfile(const std::filesystem::path &install,
                                   std::vector<unsigned> roster,
                                   std::vector<encounter::SkirmishUnitSpec> guards,
                                   std::vector<unsigned> extraSpells) {
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = std::move(roster);
  req.initialGuards = std::move(guards);
  req.poolCapacity = 10;
  req.startingMana = 2000;
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.extraSpells = std::move(extraSpells);
  auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
  prof.initial.native.wizards->admission.resource[1] = 0;
  return prof;
}

void placeActorAt(cs::Continuation &c, const encounter::Profile &prof,
                  unsigned slot, m::Cell target) {
  cs::NativeCreatureGeometry geom(c, prof.native);
  auto &a = c.world.creatures.at(slot);
  geom.reserve(a, a.ai.position, false);
  for (int r = 0; r <= 6; ++r) {
    for (int dy = -r; dy <= r; ++dy) {
      for (int dx = -r; dx <= r; ++dx) {
        const m::Cell q{std::clamp(target.x + dx, 1, c.world.dimensions.x - 3),
                        std::clamp(target.y + dy, 1, c.world.dimensions.y - 3),
                        target.z};
        if (geom.legal(a, q) && geom.ground(a, q)) {
          a.ai.position = q;
          a.ai.home = a.destination = q;
          c.execution.at(slot).roamHome = q;
          geom.snap(a, q);
          geom.reserve(a, q, true);
          return;
        }
      }
    }
  }
  geom.reserve(a, a.ai.position, true);
}

// 1. SPELL_90 (Creature Explode) via applyTargetedStatus & direct cast
void testSpell90CreatureExplode(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {90});
  auto live = encounter::createLive(prof, 101);
  // Place enemy Troll (slot 3) right beside friendly Brownie (slot 2),
  // and configure positive blast damage to exercise the 0x005201ce AoE path
  // (retail spells.cfg has SPELL_90 Damage=0, tested separately in FuzzFrontierPe32Parity).
  live.mutate([&](cs::Continuation &c) {
    const auto p2 = c.world.creatures[2].ai.position;
    placeActorAt(c, prof, 3, {p2.x + 1, p2.y, p2.z});
    c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
    c.native.wizards->spellMeta[90].damage = 50;
  });
  const unsigned enemyHpBefore = live.continuation().world.creatures[3].ai.health;

  // Route SPELL_90 explicitly through createExtendedSpellEffect -> applyTargetedStatus (case 90:)!
  live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
    auto fx = encounter::consequences(prof)(c);
    fx.bindCommands(commands);
    mnm::reconstruction::casting::CastEffectDescriptor d{};
    const auto p2 = c.world.creatures[2].ai.position;
    d[3] = unsigned(p2.x * 32 + 16);
    d[4] = unsigned(p2.y * 32 + 16);
    d[5] = unsigned(p2.z * 16 + 8);
    d[6] = 0u; // wizard 0
    d[7] = 2u; // friendly Brownie
    d[8] = 90u;
    encounter::createExtendedSpellEffect(c, prof, commands, fx, 0u, 11u, d);
  });
  live.step();
  const auto &after = live.continuation();
  require(after.world.creatures[2].ai.health == 0u,
          "SPELL_90 applyTargetedStatus did not kill sacrificed friendly creature");
  require(after.world.creatures[3].ai.health < enemyHpBefore,
          "SPELL_90 applyTargetedStatus did not deal AoE blast damage to adjacent enemy");
}

// 2. SPELL_79 (Lucifer's Farewell): arm without immediate kill, -1 HP / 2 ticks, explode on death
void testSpell79LucifersFarewell(const std::filesystem::path &install) {
  // (a) DOT-until-death detonation + duplicate arm refund
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {79});
    auto live = encounter::createLive(prof, 102);
    live.mutate([&](cs::Continuation &c) {
      const auto p2 = c.world.creatures[2].ai.position;
      placeActorAt(c, prof, 3, {p2.x + 1, p2.y, p2.z});
      c.world.creatures[2].ai.health = 4u; // Small HP so DOT runs 8 ticks cleanly
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
      // Disable combat motion/attacks on enemy troll so only DOT kills Brownie
      c.world.creatures[3].block723 = 1;
      c.world.creatures[3].block71c = 1;
    });
    const unsigned enemyHpBefore = live.continuation().world.creatures[3].ai.health;
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 79, 2));
    // Authentic PE32 EffectType 0x49 animation takes 19 ticks before 0x00520690 arms status78c.
    for (int t = 0; t < 19 && live.continuation().maintenance[2].status78c == 0u; ++t)
      live.step();
    {
      const auto &c = live.continuation();
      require(c.world.creatures[2].ai.health == 4u,
              "SPELL_79 must NOT kill creature immediately on cast");
      require(c.maintenance[2].status78c == 4u &&
                  c.maintenance[2].damageEffect.has_value(),
              "SPELL_79 did not arm status78c and damageEffect (+0x794)");
    }
    // Duplicate cast on already-armed creature must refund ManaCost << 8 once warmup lands
    ensureWizardReady(live, 0);
    const unsigned manaBeforeDup = live.continuation().native.wizards->admission.resource[0];
    live.command(makeActorCast(live, 0, 79, 2));
    live.step(); // tick+1: detonateTick == tick -> tick > detonateTick is false, still 4 HP!
    require(live.continuation().world.creatures[2].ai.health == 4u,
            "SPELL_79 should not tick before tick > detonateTick");

    live.step(); // tick+2: tick > detonateTick -> -1 HP (now 3 HP), reload status790 = tick + 1
    require(live.continuation().world.creatures[2].ai.health == 3u,
            "SPELL_79 did not deal -1 HP on tick > detonateTick");
    live.step(); // tick+3: still 3 HP
    require(live.continuation().world.creatures[2].ai.health == 3u,
            "SPELL_79 ticked every 1 tick instead of every 2 ticks (Duration=1)");

    // Step until DOT finishes the creature -> AoE explosion triggers and duplicate cast refunds!
    for (int t = 0; t < 24 && live.continuation().world.creatures[2].ai.health > 0u; ++t)
      live.step();
    // Finish duplicate cast warmup so refund settles cleanly if still in flight
    for (int t = 0; t < 20 && live.continuation().native.wizards->admission.resource[0] < manaBeforeDup; ++t)
      live.step();
    require(live.continuation().native.wizards->admission.resource[0] >= manaBeforeDup,
            "Duplicate SPELL_79 on already-armed target did not refund ManaCost << 8");
    const auto &afterDot = live.continuation();
    require(afterDot.world.creatures[2].ai.health == 0u,
            "SPELL_79 DOT did not finish armed creature");
    require(afterDot.maintenance[2].status78c == 0u,
            "SPELL_79 did not clear status78c on detonation");
    require(afterDot.world.creatures[3].ai.health < enemyHpBefore,
            "SPELL_79 death detonation did not deal AoE damage to adjacent enemy");
  }

  // (b) Combat kill while armed triggers AoE explosion immediately
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {79, 72});
    auto live = encounter::createLive(prof, 103);
    live.mutate([&](cs::Continuation &c) {
      const auto p2 = c.world.creatures[2].ai.position;
      placeActorAt(c, prof, 3, {p2.x + 1, p2.y, p2.z});
      c.world.creatures[2].ai.health = 20u;
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
      c.world.creatures[3].block723 = 1;
      c.world.creatures[3].block71c = 1;
    });
    const unsigned enemyHpBefore = live.continuation().world.creatures[3].ai.health;
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 79, 2));
    for (int t = 0; t < 19 && live.continuation().maintenance[2].status78c == 0u; ++t)
      live.step();
    require(live.continuation().world.creatures[2].ai.health == 20u &&
                live.continuation().maintenance[2].status78c == 20u,
            "SPELL_79 combat-kill setup failed to arm");
    // Simulate lethal external hit on the armed creature -> must explode!
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[2], 50, 1, 3u);
    });
    require(live.continuation().world.creatures[2].ai.health == 0u,
            "External hit did not kill armed creature");
    require(live.continuation().world.creatures[3].ai.health < enemyHpBefore,
            "Killing an armed SPELL_79 creature via combat did not trigger AoE explosion");
  }
}

// 3. SPELL_46 (Gorgon Stare: 0x00499680 -> Creature::Stun mode=1) vs SPELL_65 (Pestilence) separation
void testSpell46GorgonVsPestilence(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {43, 46, 65});
  auto live = encounter::createLive(prof, 104);
  live.mutate([](cs::Continuation &c) {
    c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
  });

  // Cast Gorgon Stare (46) on enemy Troll (slot 3) and wait through EffectType 0x43 warmup (17 ticks)
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 46, 3));
  for (int t = 0; t < 28 && live.continuation().world.creatures[3].ai.behavior != 8u; ++t)
    live.step();
  {
    const auto &c = live.continuation();
    require(c.world.creatures[3].ai.behavior == 8u && c.world.creatures[3].mode == 1u,
            "Gorgon Stare did not apply PE32 Creature::Stun(5000/MR, mode=1)");
    require(c.maintenance[3].status114 == 0u,
            "Gorgon Stare must NOT overload Pestilence status114");
    require(c.maintenance[3].status8cd == 0,
            "Gorgon Stare must NOT touch Unsummon fade status8cd");
  }

  // Co-infect with Pestilence (status114 = 2) and step 10 ticks; Gorgon Stare stun remains active
  live.mutate([](cs::Continuation &c) {
    c.maintenance[3].status114 = 2u;
    c.maintenance[3].status118 = c.native.tick;
    c.maintenance[3].status74c = 0u;
  });
  for (int t = 0; t < 10; ++t)
    live.step();
  {
    const auto &c = live.continuation();
    require(c.world.creatures[3].ai.behavior == 8u && c.world.creatures[3].mode == 1u,
            "Gorgon Stare stun did not persist while co-infected with Pestilence");
  }

  // Clearing Pestilence (status114 = 0) must NOT break Gorgon Stare stun!
  live.mutate([](cs::Continuation &c) {
    c.maintenance[3].status114 = 0u;
    c.maintenance[3].status118 = 0u;
  });
  live.step();
  require(live.continuation().world.creatures[3].ai.behavior == 8u &&
              live.continuation().world.creatures[3].mode == 1u,
          "Clearing Pestilence disturbed Gorgon Stare stone stun");

  // Disenchant (43) clears Gorgon Stare stone stun cleanly!
  // Target the petrified Troll actor (as Chaos.exe UI does when clicking a creature;
  // ground-aiming at a 2x2 height-4 Troll's feet cell is blocked by its own body in 0x004e26a8).
  for (int attempt = 0; attempt < 15 && live.continuation().world.creatures[3].mode == 1u;
       ++attempt) {
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 43, 3));
    for (int t = 0; t < 20 && live.continuation().world.creatures[3].mode == 1u; ++t)
      live.step();
  }
  // Exact Chaos.exe 0x0048bc49 -> tickStunAction: Disenchant sets absorptionTimer = 1,
  // which clears mode = 0 on the next tick and sets animationBreak = true so the
  // stone stun animation finishes cleanly before returning behavior to idle (1).
  for (int t = 0; t < 30 && live.continuation().world.creatures[3].ai.behavior == 8u; ++t)
    live.step();
  require(live.continuation().world.creatures[3].mode == 0u &&
              live.continuation().world.creatures[3].ai.behavior != 8u,
          "Disenchant (43) did not cleanse Gorgon Stare stone stun");
}

void stepUntilCastDeliveriesLand(cs::LiveSession &live, unsigned maxTicks = 24u) {
  for (unsigned t = 0u; t < maxTicks; ++t) {
    bool inFlight = false;
    if (live.continuation().native.wizards) {
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.extended &&
            (ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery ||
             ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow)) {
          inFlight = true;
          break;
        }
      }
    }
    if (!inFlight)
      return;
    live.step();
  }
}

// 4. SPELL_78 (Scythian Bow): non-ranged Hero/Wizard fires SPELL_98 Magic Arrow projectiles
void testSpell78ScythianBow(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {5, 21}, {{5, 0}, {21, 1}}, {78});
  auto live = encounter::createLive(prof, 105);
  // Hero (slot 2, species 5) has nt.rangedSpell == 0 natively!
  require(prof.native.types[5].rangedSpell == 0u,
          "Hero species 5 should have no native ranged spell");
  live.mutate([&](cs::Continuation &c) {
    const auto p2 = c.world.creatures[2].ai.position;
    // Place enemy Troll 5 tiles away with clear sight & freeze it so bow shoots it cleanly
    placeActorAt(c, prof, 3, {p2.x + 5, p2.y, p2.z});
    c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
    c.world.creatures[3].ai.visible[0] = 30;
    c.world.creatures[2].ai.motion = false;
  });
  auto freezeTroll = [&]() {
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[3].ai.motion = false;
      c.world.creatures[3].ai.behavior = 1;
      c.world.creatures[3].ai.action = 1;
      c.world.creatures[3].ai.target = -1;
      c.actions.segments[3].count = 0;
      c.actions.segments[3].cursor = 0;
    });
  };
  const unsigned enemyWizHpBefore = live.continuation().world.creatures[1].ai.health;
  const unsigned enemyHpBefore = live.continuation().world.creatures[3].ai.health;
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 78, 2)); // Scythian Bow on Hero (slot 2, PE32 AGENT3 30)
  stepUntilCastDeliveriesLand(live);
  // Exact Chaos.exe 0x00498c69: EffectType 0x1e equip animation runs 29 ticks before EffectType 0x34 equips.
  for (int t = 0; t < 32; ++t) {
    freezeTroll();
    live.step();
    if (live.continuation().maintenance[2].status8c5 > 0u &&
        live.continuation().world.creatures[2].rangedDistance > 0)
      break;
  }
  require(live.continuation().maintenance[2].status8c5 > 0u &&
              live.continuation().world.creatures[2].rangedDistance > 0,
          "Scythian Bow did not equip status8c5 and rangedDistance");

  bool sawMagicArrow = false;
  bool damagedEnemy = false;
  // Exact Chaos.exe 0x00498cb3: EffectType 0x33 draws 31 ticks before releasing SPELL_98 arrow,
  // plus flight time across 5 tiles to impact.
  for (int t = 0; t < 80; ++t) {
    freezeTroll();
    live.step();
    for (const auto &pr : live.continuation().native.projectiles) {
      if (pr.active && pr.spell == 98u && pr.attacker == 2u)
        sawMagicArrow = true;
    }
    if (live.continuation().world.creatures[1].ai.health < enemyWizHpBefore ||
        live.continuation().world.creatures[3].ai.health < enemyHpBefore) {
      damagedEnemy = true;
    }
    if (sawMagicArrow && damagedEnemy)
      break;
  }
  require(sawMagicArrow,
          "Scythian Bow did not fire SPELL_98 Magic Arrow projectile from melee Hero");
  require(damagedEnemy,
          "Scythian Bow SPELL_98 Magic Arrow did not damage enemy target");
}

// 5. SPELL_52 (Raise Dead) corpse registration, preference, consumption, and fallback
void testSpell52RaiseDeadCorpses(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5, 11, 13, 14, 21}, {{1, 0}, {21, 1}}, {52});
  auto live = encounter::createLive(prof, 106);

  // Move Brownie (slot 2) 4 tiles away from Wizard 0 and kill it to register a corpse.
  m::Cell corpsePos{};
  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    placeActorAt(c, prof, 2, {w0.x + 4, w0.y, w0.z});
    corpsePos = c.world.creatures[2].ai.position;
  });
  live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
    auto fx = encounter::consequences(prof)(c);
    fx.bindCommands(commands);
    fx.damage(c.world.creatures[2], 500, 1, 3u);
  });
  for (int t = 0; t < 80; ++t) {
    live.step();
    const auto &b = live.continuation().world.creatures[2];
    if (b.ai.health == 0u && b.ai.action == 3u && (b.ai.corpseA != 0u || b.ai.corpseB != 0u))
      break;
  }
  require(live.continuation().world.creatures[2].ai.active &&
              live.continuation().world.creatures[2].ai.health == 0u &&
              live.continuation().world.creatures[2].ai.action == 3u &&
              live.continuation().world.creatures[2].ai.corpseA > 0u,
          "Fallen Brownie did not enter active decaying corpse state (action 3)");
  const auto corpsesBefore = encounter::registeredCorpseCells(live.continuation());
  require(!corpsesBefore.empty(),
          "Fallen ordinary creature did not register a corpse cell");

  // Exact Chaos.exe 0x0048c748..0x0048ca4e: on a non-graveyard tile under originalRules,
  // a ground cast (target == -1) at corpsePos fizzles with 1011 + mana refund even when
  // a decaying corpse sits on that cell, leaving the corpse unconsumed.
  ensureWizardReady(live, 0);
  const auto w0Pos = live.continuation().world.creatures[0].ai.position;
  const unsigned summonsBefore = live.continuation().native.wizards->summons;
  live.command(makeGroundCast(live, 0, 52, corpsePos));
  live.step();
  const unsigned manaAfterSpend = live.continuation().native.wizards->admission.resource.at(0);
  stepUntilCastDeliveriesLand(live);
  require(live.continuation().native.wizards->summons == summonsBefore,
          "Raise Dead ground cast (target=-1) on non-graveyard tile under originalRules must fizzle");
  require(live.continuation().native.wizards->admission.resource.at(0) > manaAfterSpend,
          "Raise Dead ground cast (target=-1) fizzle under originalRules must refund mana");
  require(live.continuation().world.creatures[2].ai.active,
          "Raise Dead ground cast (target=-1) fizzle must leave corpse intact");

  // Cast Raise Dead (52) targeting the corpse directly (0x0048ca61 -> 0x00518140):
  // resurrects the corpse in-place under caster ownership after the 12-tick rise animation!
  live.step();
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 52, 2));
  stepUntilCastDeliveriesLand(live);
  require(live.continuation().native.wizards->summons == summonsBefore + 1u,
          "Raise Dead targeting corpse did not spawn undead");
  for (int t = 0; t < 20 && live.continuation().world.creatures[2].ai.health == 0u; ++t)
    live.step();
  require(live.continuation().world.creatures[2].ai.active &&
              live.continuation().world.creatures[2].ai.health > 0u &&
              live.continuation().world.creatures[2].ai.owner == 0u,
          "Raise Dead targeting corpse did not resurrect corpse in-place under owner 0");
  const auto corpsesAfter = encounter::registeredCorpseCells(live.continuation());
  require(corpsesAfter.size() + 1u == corpsesBefore.size(),
          "Raise Dead did not consume registered corpse");

  // Under originalRules (0x0048c748), bare non-graveyard ground with no corpses
  // launches the authentic vertical ET 6 THROWCAST orb and fizzles without spawning;
  // outside originalRules, fallback spawns near aim upon orb delivery.
  live.step();
  ensureWizardReady(live, 0);
  live.command(makeGroundCast(live, 0, 52, w0Pos));
  stepUntilCastDeliveriesLand(live);
  require(live.continuation().native.wizards->summons == summonsBefore + 1u,
          "Raise Dead on bare non-graveyard ground under originalRules must fizzle without spawning");
  live.mutate([](cs::Continuation &c) { c.native.wizards->economy.originalRules = false; });
  live.step();
  ensureWizardReady(live, 0);
  live.command(makeGroundCast(live, 0, 52, w0Pos));
  stepUntilCastDeliveriesLand(live);
  require(live.continuation().native.wizards->summons == summonsBefore + 2u,
          "Raise Dead non-originalRules fallback without corpses failed");
}

// 6. Buff artifact sync (7, 15, 17, 21, 24), Salamander Skin fire immunity, Hex Pendant magic immunity
void testArtifactBuffSyncAndImmunities(const std::filesystem::path &install) {
  auto makeArtObj = [](unsigned id, unsigned objType, m::Cell pos) {
    cs::NativeWorldObject o;
    o.active = true;
    o.id = id;
    o.objectType = objType;
    o.category = cs::NativeWorldObjectKind::manaArtifact;
    o.position = pos;
    return o;
  };

  auto prof = makeTestProfile(install, {5, 21}, {{5, 0}, {21, 1}, {21, 1}},
                              {43, 46, 58, 62, 71, 72});
  auto live = encounter::createLive(prof, 107);
  // Equip:
  // - Wizard 0: Gauntlet of Might (7) + Glasses of Vision (15)
  // - Enemy Troll 3: Salamander Skin (24)
  // - Enemy Troll 4: Hex Pendant (17)
  // - Friendly Hero 2: Amulet of Protection (21)
  auto findInvSlot = [&](unsigned actorSlot, unsigned objKind) -> unsigned {
    const auto &inv = live.continuation().world.creatures[actorSlot].inventory;
    for (unsigned idx = 0u; idx < inv.size(); ++idx) {
      if (inv[idx].available && inv[idx].count > 0u && inv[idx].kind == objKind)
        return idx;
    }
    return UINT32_MAX;
  };
  auto giveInvItem = [&](cs::Continuation &c, unsigned actorSlot, unsigned objKind,
                         unsigned charges = 1u) {
    auto &a = c.world.creatures[actorSlot];
    for (auto &s : a.inventory) {
      if (!s.available) {
        s = {objKind, 1u, charges, 1u};
        ++a.inventoryCount;
        return;
      }
    }
  };
  int wizSightBefore = 0;
  live.mutate([&](cs::Continuation &c) {
    if (c.native.ownerVisibility)
      wizSightBefore = c.native.ownerVisibility->definitions[0].range;
    c.native.worldObjects.clear();
    c.native.worldObjects.push_back(makeArtObj(1, 7u, c.world.creatures[0].ai.position));
    c.native.worldObjects.push_back(makeArtObj(2, 15u, c.world.creatures[0].ai.position));
    // Place enemy Trolls stationary & near wizard 0 for spell checks, and seed their
    // carried artifacts for explicit UseItem activation parity.
    const auto w0 = c.world.creatures[0].ai.position;
    placeActorAt(c, prof, 3, {w0.x + 3, w0.y, w0.z});
    placeActorAt(c, prof, 4, {w0.x + 4, w0.y, w0.z});
    giveInvItem(c, 2u, 21u, 1u);
    giveInvItem(c, 3u, 24u, 1u);
    giveInvItem(c, 4u, 17u, 1u);
    c.world.creatures[3].block723 = 1;
    c.world.creatures[4].block723 = 1;
  });
  live.step();
  {
    // Chaos.exe Switch 1 (0x0046873d): Wizard pickup stores full Data4 charges in inventory
    // and spawns Effect 88 (wizardPickup) without auto-triggering!
    const auto &c = live.continuation();
    require(c.maintenance[0].status81d == 0u,
            "Gauntlet of Might (7) must NOT auto-trigger on pickup before inventory use");
    const unsigned gSlot = findInvSlot(0u, 7u);
    const unsigned glSlot = findInvSlot(0u, 15u);
    require(gSlot != UINT32_MAX && glSlot != UINT32_MAX,
            "Wizard pickup did not store Gauntlet (7) and Glasses (15) in inventory");
    require(encounter::activateInventoryArtifact(live, prof, 0u, gSlot),
            "Failed to activate Gauntlet of Might (7) from inventory");
    require(encounter::activateInventoryArtifact(live, prof, 0u, glSlot),
            "Failed to activate Glasses of Vision (15) from inventory");
    require(encounter::activateInventoryArtifact(live, prof, 2u, findInvSlot(2u, 21u)),
            "Failed to activate Amulet of Protection (21) from inventory");
    require(encounter::activateInventoryArtifact(live, prof, 3u, findInvSlot(3u, 24u)),
            "Failed to activate Salamander Skin (24) from inventory");
    require(encounter::activateInventoryArtifact(live, prof, 4u, findInvSlot(4u, 17u)),
            "Failed to activate Hex Pendant (17) from inventory");
  }
  {
    const auto &c = live.continuation();
    require(c.maintenance[0].status81d >= 998u && c.maintenance[0].status821 == 0u,
            "Gauntlet of Might (7) must set status81d without overwriting status821");
    require(c.maintenance[0].status819 == 0u,
            "Glasses of Vision (15) must NOT touch Levitate status819");
    if (c.native.ownerVisibility) {
      require(c.native.ownerVisibility->definitions[0].range > wizSightBefore,
              "Glasses of Vision (15) did not expand live sight range");
    }
    require(c.maintenance[2].status8c5 >= 998u && c.world.creatures[2].rangedDistance == 0,
            "Amulet of Protection (21) must set status8c5 without setting rangedDistance");
    require(c.world.creatures[3].protection8c9 >= 998u,
            "Salamander Skin (24) did not sync into protection8c9");
    require(c.maintenance[4].status821 >= 998u,
            "Hex Pendant (17) did not sync into status821");
  }

  // Test Salamander Skin (24) exact PE32 behavior (0x004938c0 + 0x0050d9f0):
  // - Blocks ET 14 Ground Fire (58) hazard damage and Creature::Ignite burn (status744 == 0).
  // - Does NOT block direct projectile impact damage from Fireball (71) / Super Fireball (62),
  //   while still blocking burn ignition on those impacts.
  const unsigned troll3HpBefore = live.continuation().world.creatures[3].ai.health;
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 58, 3));
  for (int t = 0; t < 12; ++t)
    live.step();
  require(live.continuation().world.creatures[3].ai.health == troll3HpBefore &&
              live.continuation().maintenance[3].status744 == 0u,
          "Salamander Skin (24) did not block ground Fire (58) hazard damage & ignition");
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 71, 3));
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 62, 3));
  for (int t = 0; t < 12; ++t)
    live.step();
  require(live.continuation().world.creatures[3].ai.health < troll3HpBefore &&
              live.continuation().maintenance[3].status744 == 0u &&
              live.continuation().maintenance[3].status78c == 0u,
          "Salamander Skin (24) should allow direct Fireball/Super Fireball impact damage while blocking burn ignition");

  // Test Hex Pendant (17) magic immunity on Troll 4 against Lightning (72) & Gorgon Stare (46)
  const unsigned troll4HpBefore = live.continuation().world.creatures[4].ai.health;
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 72, 4));
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 46, 4));
  live.step();
  live.step();
  require(live.continuation().world.creatures[4].ai.health == troll4HpBefore &&
              live.continuation().maintenance[4].status8cd == 0,
          "Hex Pendant (17) did not block Lightning (72) and Gorgon Stare (46)");

  // Disenchant (43) clears Hex Pendant (status821) -> Lightning (72) now damages Troll 4!
  for (int attempt = 0; attempt < 15 && live.continuation().maintenance[4].status821 > 0u;
       ++attempt) {
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 43, 4));
    live.step();
    live.step();
  }
  require(live.continuation().maintenance[4].status821 == 0u,
          "Disenchant (43) did not strip Hex Pendant (status821)");
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 72, 4));
  for (int t = 0; t < 7; ++t)
    live.step();
  require(live.continuation().world.creatures[4].ai.health < troll4HpBefore,
          "Lightning (72) did not damage Troll 4 after Disenchant stripped Hex Pendant");
}

// 7. Multi-charge Data4 inventory retention & on-demand activateInventoryArtifact()
void testMultiChargeInventoryAndActivation(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5, 11, 21}, {{5, 0}, {21, 1}}, {});
  auto live = encounter::createLive(prof, 108);

  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    placeActorAt(c, prof, 3, {w0.x + 3, w0.y, w0.z});
    c.world.creatures[1].block723 = 1;
    c.world.creatures[2].block723 = 1;
    c.world.creatures[3].block723 = 1;
    c.native.worldObjects.clear();
    auto addObj = [&](unsigned id, unsigned objType) {
      cs::NativeWorldObject o;
      o.active = true;
      o.id = id;
      o.objectType = objType;
      o.category = cs::NativeWorldObjectKind::manaArtifact;
      o.position = w0;
      c.native.worldObjects.push_back(o);
    };
    addObj(1, 12u); // Dragon's Teeth (Data4=6 -> stored with full 6 charges)
    addObj(2, 22u); // Talisman of Spite (Data4=6 -> stored with full 6 charges)
    addObj(3, 7u);  // Gauntlet of Might (Data4=3 -> stored with full 3 charges)
  });

  const unsigned summonsBefore = live.continuation().native.wizards->summons;
  live.step();

  const auto &c1 = live.continuation();
  require(c1.native.wizards->summons == summonsBefore,
          "Dragon's Teeth must not auto-summon on pickup before inventory activation");
  for (const auto &ef : c1.native.wizards->effects) {
    require(!(ef.active && ef.spell == 71u),
            "Talisman of Spite must not auto-fire SPELL_71 on pickup before inventory activation");
  }
  const auto pickups1 = encounter::activeArtifactPickups(c1);
  require(pickups1.size() >= 3u &&
              pickups1[0].kind == encounter::ArtifactPickupKind::wizardPickup,
          "Wizard direct pickup must spawn Effect 88 floating-above-head visuals");

  // Verify full Data4 charges stored in Wizard 0's inventory
  unsigned teethSlot = UINT32_MAX, spiteSlot = UINT32_MAX, gauntletSlot = UINT32_MAX;
  for (unsigned idx = 0; idx < c1.world.creatures[0].inventory.size(); ++idx) {
    const auto &slot = c1.world.creatures[0].inventory[idx];
    if (!slot.available)
      continue;
    if (slot.kind == 12u) {
      require(slot.count == 6u, "Dragon's Teeth should retain all 6 Data4 charges on pickup");
      teethSlot = idx;
    } else if (slot.kind == 22u) {
      require(slot.count == 6u, "Talisman of Spite should retain all 6 Data4 charges on pickup");
      spiteSlot = idx;
    } else if (slot.kind == 7u) {
      require(slot.count == 3u, "Gauntlet of Might should retain all 3 Data4 charges on pickup");
      gauntletSlot = idx;
    }
  }
  require(teethSlot != UINT32_MAX && spiteSlot != UINT32_MAX && gauntletSlot != UINT32_MAX,
          "Multi-charge artifacts did not retain full Data4 charges in inventory");

  // Activate Dragon's Teeth charge #1 on demand via activateInventoryArtifact
  require(encounter::activateInventoryArtifact(live, prof, 0u, teethSlot),
          "activateInventoryArtifact failed on Dragon's Teeth");
  require(live.continuation().native.wizards->summons == summonsBefore + 1u &&
              live.continuation().world.creatures[0].inventory[teethSlot].count == 5u,
          "Dragon's Teeth inventory activation did not summon Skeleton and decrement count");

  // Activate Talisman of Spite charge #1 on demand via activateInventoryArtifact
  const unsigned enemyHpBefore = live.continuation().world.creatures[3].ai.health;
  require(encounter::activateInventoryArtifact(live, prof, 0u, spiteSlot),
          "activateInventoryArtifact failed on Talisman of Spite");
  {
    const auto &cSpite = live.continuation();
    bool sawSpiteFireball = false;
    for (const auto &ef : cSpite.native.wizards->effects) {
      if (ef.active && ef.spell == 71u)
        sawSpiteFireball = true;
    }
    require(sawSpiteFireball,
            "Talisman of Spite (22) did not emit SPELL_71 Fireball projectile");
    require(cSpite.world.creatures[0].inventory[spiteSlot].count == 5u,
            "Talisman of Spite inventory activation did not decrement count");
  }
  for (int t = 0; t < 16 && live.continuation().world.creatures[3].ai.health == enemyHpBefore; ++t)
    live.step();
  require(live.continuation().world.creatures[3].ai.health < enemyHpBefore,
          "Talisman of Spite SPELL_71 Fireball projectile did not damage hostile target");

  // Activate Gauntlet of Might charge #1 on demand via activateInventoryArtifact
  require(encounter::activateInventoryArtifact(live, prof, 0u, gauntletSlot),
          "activateInventoryArtifact failed on Gauntlet of Might");
  require(live.continuation().maintenance[0].status81d >= 998u &&
              live.continuation().world.creatures[0].inventory[gauntletSlot].count == 2u,
          "Gauntlet of Might inventory activation did not grant buff and decrement count");

  // Put Skull of Baaal (14) into inventory -> activateInventoryArtifact must return false & keep count
  unsigned skullSlot = UINT32_MAX;
  live.mutate([&](cs::Continuation &c) {
    auto &w0 = c.world.creatures[0];
    for (unsigned idx = 0; idx < w0.inventory.size(); ++idx) {
      if (!w0.inventory[idx].available) {
        w0.inventory[idx] = {14u, 1u, 1u, 1u};
        ++w0.inventoryCount;
        skullSlot = idx;
        break;
      }
    }
  });
  require(skullSlot != UINT32_MAX, "No free slot for Skull of Baaal");
  require(!encounter::activateInventoryArtifact(live, prof, 0u, skullSlot) &&
              live.continuation().world.creatures[0].inventory[skullSlot].count == 1u,
          "Skull of Baaal (14) buzzer item must not consume charge on activation");
}

// 8. Locked chests (50) + Chest Key (52) / Hand of Glory (16) + Scrolls (53..56)
void testLockedChestsKeysAndScrolls(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5}, {{5, 0}, {1, 1}}, {});
  auto live = encounter::createLive(prof, 109);

  // Place locked chest (object 50, magnitude 0, spellGrant 0) at wizard 0 with NO key -> must stay locked
  live.mutate([&](cs::Continuation &c) {
    c.native.wizards->admission.resource[0] = 100u * 256u;
    c.native.worldObjects.clear();
    cs::NativeWorldObject chest;
    chest.category = cs::NativeWorldObjectKind::chest;
    chest.objectType = 50u;
    chest.position = c.world.creatures[0].ai.position;
    chest.magnitude = 0u;
    chest.spellGrant = 0u;
    encounter::addWorldObject(c, chest);
  });
  live.step();
  require(live.continuation().native.worldObjects[0].active,
          "Locked chest (50) opened without Chest Key (52) or Hand of Glory (16)");

  // Give Wizard 0 a Chest Key (52) + Scroll #3 (55) on the ground -> key unlocks chest + loot + scroll recorded!
  const unsigned manaBefore = live.continuation().native.wizards->admission.resource[0];
  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    cs::NativeWorldObject key;
    key.category = cs::NativeWorldObjectKind::manaArtifact;
    key.objectType = 52u; // Chest Key
    key.position = w0;
    encounter::addWorldObject(c, key);

    cs::NativeWorldObject scroll;
    scroll.category = cs::NativeWorldObjectKind::manaArtifact;
    scroll.objectType = 55u; // Scroll #3 (55 - 52 = 3)
    scroll.position = w0;
    encounter::addWorldObject(c, scroll);
    // Simulate tile-entry trigger (0x0051a8f0) for the stationary test wizard.
    encounter::recordCreaturePickupAnchor(c, 0u, w0, true);
  });
  live.step(); // picks up Chest Key & Scroll #3
  live.mutate([&](cs::Continuation &c) {
    encounter::recordCreaturePickupAnchor(c, 0u, c.world.creatures[0].ai.position, true);
  });
  live.step(); // Exact Chaos.exe 0x0046824d two-step unlock: spends Chest Key, chest remains closed until next tick
  require(live.continuation().native.worldObjects[0].active &&
              live.continuation().native.worldObjects[0].owner == 1 &&
              live.continuation().native.worldObjects[0].health == 0u,
          "Locked chest (50) must unlock on tick 1 without opening on the same tick (0x0046824d)");
  live.mutate([&](cs::Continuation &c) {
    encounter::recordCreaturePickupAnchor(c, 0u, c.world.creatures[0].ai.position, true);
  });
  live.step(); // opens unlocked Chest 50
  const auto &after = live.continuation();
  require(!after.native.worldObjects[0].active,
          "Unlocked chest (50) did not open on the following tick");
  require(!after.native.worldObjects[1].active && !after.native.worldObjects[2].active,
          "Chest Key (52) and Scroll #3 (55) should both be collected");
  require(after.native.wizards->admission.resource[0] > manaBefore,
          "Locked chest with magnitude=0 did not grant deterministic loot/mana reward");
  bool stillHasKey52 = false;
  for (const auto &slot : after.world.creatures[0].inventory) {
    if (slot.available && slot.kind == 52u && slot.count > 0u)
      stillHasKey52 = true;
  }
  require(!stillHasKey52, "Opening locked chest did not consume Chest Key (52)");

  const auto scrollId = encounter::lastCollectedScrollId(after);
  const auto scrollEvents = encounter::collectedScrollEvents(after);
  require(scrollId.has_value() && *scrollId == 3u && scrollEvents.size() == 1u &&
              scrollEvents[0].scrollId == 3u && scrollEvents[0].actorSlot == 0u,
          "Scroll #3 (object 55) pickup was not recorded in queryable session scroll events");
}

// 9. Top-down 104-spell descriptor table, SPELLS.CFG Data1/LOFType, and closed combat.cpp providers
void testProviderAndSpellMatrix(const std::filesystem::path &install) {
  const auto &tbl = encounter::pe32SpellDescriptorTable();
  require(tbl.size() == 104u, "expected 104 PE32 spell descriptors");
  std::set<std::uint32_t> uniqueVas;
  for (unsigned i = 0; i < 104u; ++i) {
    require(tbl[i].spellId == i, "descriptor spellId mismatch");
    if (i < 103u)
      uniqueVas.insert(tbl[i].pe32EffectHandlerVa);
  }
  require(uniqueVas.size() == 41u,
          "expected exactly 41 unique Chaos.exe 0x0048b0f0 handler VAs across spells 0..102");
  require(encounter::pe32SpellDescriptor(33u).kind == encounter::Pe32SpellHandlerKind::gooeyBlob &&
              encounter::pe32SpellDescriptor(33u).warmupTicks == 14u,
          "SPELL_33 Gooey Blob descriptor mismatch");
  require(encounter::pe32SpellDescriptor(102u).pe32EffectHandlerVa == 0x0048b3eeu &&
              encounter::pe32SpellDescriptor(103u).pe32EffectHandlerVa == 0x00000000u,
          "SPELL_102/103 VA boundary mismatch");

  auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {33, 46, 58, 84});
  require(prof.spellCfg[46].loaded && prof.spellCfg[46].data1 == 30 &&
              prof.spellCfg[46].lofType == 7u,
          "SPELL_46 Data1/LOFType not loaded from SPELLS.CFG");
  require(prof.spellCfg[33].loaded && prof.spellCfg[33].data1 == 18 &&
              prof.spellCfg[33].lofType == 6u,
          "SPELL_33 Data1/LOFType not loaded from SPELLS.CFG");

  auto live = encounter::createLive(prof, 109);
  live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
    auto fx = encounter::consequences(prof)(c);
    fx.bindCommands(commands);

    // (a) death.registerCorpse + death.releaseReference (0x0052af60) lifecycle
    auto &brownie = c.world.creatures[2];
    fx.death.registerCorpse(brownie);
    require(!encounter::registeredCorpseCells(c).empty(),
            "death.registerCorpse did not record corpse");
    fx.death.releaseReference(brownie);
    require(encounter::registeredCorpseCells(c).empty(),
            "death.releaseReference (0x0052af60) did not unregister decayed corpse");

    // (b) completion.terrain / movement.invalidate (0x0051aa30): step onto active SPELL_58 Fire tile
    auto &troll = c.world.creatures[3];
    troll.protection8c9 = 0u;
    c.maintenance[3].status744 = 0u;
    cs::NativeWizardEffect fireEff;
    fireEff.active = true;
    fireEff.spell = 58u;
    fireEff.extended.emplace();
    fireEff.extended->kind = cs::NativeExtendedEffectKind::persistentZone;
    fireEff.extended->owner = 0u;
    fireEff.extended->aim = troll.ai.position;
    fireEff.extended->radius = 2u;
    c.native.wizards->effects.push_back(fireEff);
    fx.completion.terrain(troll);
    require(c.maintenance[3].status744 > 0u,
            "completion.terrain (0x0051aa30) did not ignite creature stepping onto SPELL_58 fire");
    c.maintenance[3].status744 = 0u;
    // Stepping adjacent (not on the burning cell) must NOT ignite even when ex.radius == 2.
    c.native.wizards->effects.back().extended->aim.x =
        (troll.ai.position.x + 2) % std::max(1, c.world.dimensions.x);
    fx.completion.terrain(troll);
    require(c.maintenance[3].status744 == 0u,
            "completion.terrain (0x0051aa30) must not ignite creature standing outside burning tile");
    // Stepping onto a spread trailCell DOES ignite.
    c.native.wizards->effects.back().extended->trailCells.push_back(
        c.native.wizards->effects.back().extended->aim);
    c.native.wizards->effects.back().extended->trailCells.push_back(troll.ai.position);
    fx.completion.terrain(troll);
    require(c.maintenance[3].status744 > 0u,
            "completion.terrain (0x0051aa30) must ignite creature stepping onto spread fire trailCell");
    c.maintenance[3].status744 = 0u;
    troll.protection8c9 = 50u; // Fire immunity blocks ignition
    fx.movement.invalidate(troll);
    require(c.maintenance[3].status744 == 0u,
            "movement.invalidate ignored fire immunity (+0x8c9)");
    c.native.wizards->effects.pop_back();

    // (c) maintenance.repairFlight (0x0051ef60): Ornithopter forced landing
    auto &wiz0 = c.world.creatures[0];
    wiz0.flag104 = 1u;
    wiz0.ai.flying = 1u;
    wiz0.block71c = 0u;
    c.maintenance[0].block71d = 1u; // Exact maintenance.cpp:157 Ornithopter expiry latch
    fx.maintenance.repairFlight(wiz0);
    require(wiz0.flag104 == 0u && c.maintenance[0].block71d == 0u &&
                c.movement[0].landingKind == unsigned(wiz0.ai.position.z),
            "maintenance.repairFlight (0x0051ef60) did not clear flight104/block71d and record landingKind");

    // (d) execution.adjustDuplicate (0x00514630): flying duplicate waypoint vertical probe
    m::Cell probe = wiz0.ai.position;
    const int origZ = probe.z;
    const bool adjusted = fx.execution.adjustDuplicate(probe);
    if (c.world.dimensions.z > 2) {
      require(adjusted && probe.z != origZ,
              "execution.adjustDuplicate (0x00514630) did not select an open vertical layer");
    }

    // (e) execution.duplicateMove (0x00517e80 + 0x00517db0 + 0x005e5408):
    // flying duplicate-waypoint spiral scatter must pick a distinct legal spiral cell
    // and deterministically advance when orders.back().destination already matches a spiral slot.
    wiz0.flag104 = 1u;
    wiz0.ai.flying = 1u;
    const m::Cell dupBase = adjusted ? probe : wiz0.ai.position;
    c.execution[0].orders.clear();
    const m::Cell scatter1 = fx.execution.duplicateMove(wiz0, dupBase);
    require(!(scatter1 == dupBase),
            "execution.duplicateMove (0x00517e80) did not scatter flying duplicate waypoint");
    m::CreatureOrder prevOrder;
    prevOrder.kind = 2u;
    prevOrder.destination = scatter1;
    prevOrder.referenceDestination = dupBase;
    c.execution[0].orders.push_back(prevOrder);
    const m::Cell scatter2 = fx.execution.duplicateMove(wiz0, dupBase);
    require(!(scatter2 == dupBase) && !(scatter2 == scatter1),
            "execution.duplicateMove (0x00517e80) did not advance spiral step deterministically");
    c.execution[0].orders.clear();

    // (f) execution.movementRenewal (0x00516fd0): adjacent visible enemy triggers disengage delay,
    // while invisibility or Levitate (+0x798 -> status819) suppresses it.
    brownie.ai.active = true;
    brownie.ai.health = brownie.ai.maximumHealth;
    brownie.block723 = 0u;
    c.maintenance[2].status819 = 0u;
    troll.ai.active = true;
    troll.ai.health = troll.ai.maximumHealth;
    const m::Cell savedTrollPos = troll.ai.position;
    const m::Cell adjacentToBrownie{
        std::clamp(brownie.ai.position.x + 1, 0, c.world.dimensions.x - 1),
        brownie.ai.position.y, brownie.ai.position.z};
    troll.ai.position = adjacentToBrownie;
    troll.ai.visible[unsigned(brownie.ai.owner)] = 1u;
    require(fx.execution.movementRenewal(brownie),
            "execution.movementRenewal (0x00516fd0) returned false despite visible adjacent enemy");
    troll.ai.visible[unsigned(brownie.ai.owner)] = 0u;
    require(!fx.execution.movementRenewal(brownie),
            "execution.movementRenewal (0x00516fd0) ignored visibility check");
    troll.ai.visible[unsigned(brownie.ai.owner)] = 1u;
    c.maintenance[2].status819 = 50u; // Levitate suppresses renewal delay
    require(!fx.execution.movementRenewal(brownie),
            "execution.movementRenewal (0x00516fd0) ignored Levitate (+0x798/status819) guard");
    c.maintenance[2].status819 = 0u;
    troll.ai.position = savedTrollPos;

    // (g) movement.fallback (0x0050ed80 + 0x0050ef94): adjacent Gooey Blob / flag-0x20 obstacle
    // excludes wizards (species 0), pauses when blob remainingTicks <= 10, and strikes (action 18) otherwise.
    const auto dFb = c.world.dimensions;
    const std::size_t adjIdx =
        (std::size_t(adjacentToBrownie.z) * std::size_t(dFb.y) + std::size_t(adjacentToBrownie.y)) *
            std::size_t(dFb.x) +
        std::size_t(adjacentToBrownie.x);
    const std::uint16_t savedAdjFlags = c.native.cells[adjIdx].flags;
    c.native.cells[adjIdx].flags =
        static_cast<std::uint16_t>((savedAdjFlags & ~0x30u) | 0x20u); // Authentic Gooey Blob flag 0x20
    wiz0.destination = {std::clamp(wiz0.ai.position.x + 1, 0, c.world.dimensions.x - 1),
                        wiz0.ai.position.y, wiz0.ai.position.z};
    brownie.destination = adjacentToBrownie;
    cs::NativeWizardEffect blobEff;
    blobEff.active = true;
    blobEff.spell = 33u;
    blobEff.extended.emplace();
    blobEff.extended->kind = cs::NativeExtendedEffectKind::persistentZone;
    blobEff.extended->owner = 1u;
    blobEff.extended->aim = adjacentToBrownie;
    blobEff.extended->radius = 1u;
    blobEff.extended->remainingTicks = 8u;
    c.native.wizards->effects.push_back(blobEff);
    require(!fx.movement.fallback(wiz0),
            "movement.fallback (0x0050ed80) did not exclude wizard species 0 (0x0050ef94)");
    brownie.routePhase = 0u;
    brownie.cooldown = 0u;
    require(fx.movement.fallback(brownie),
            "movement.fallback (0x0050ed80) did not handle adjacent short-remaining Gooey Blob");
    require(brownie.routePhase == 1u && brownie.cooldown == 10u && brownie.ai.action == 15u,
            "movement.fallback (0x0050ed80) did not pause (action 15, routePhase 1, cooldown 10) for blob <= 10 ticks");
    c.native.wizards->effects.back().extended->remainingTicks = 40u;
    require(fx.movement.fallback(brownie) && brownie.ai.action == 18u,
            "movement.fallback (0x0050ed80) did not issue action 18 strike for active Gooey Blob (> 10 ticks)");
    c.native.wizards->effects.pop_back();
    c.native.cells[adjIdx].flags = savedAdjFlags;

    // (h) maintenance.repairStatus (0x00514040 + 0x00515270): Lure pulls nearby non-wizard
    // and latches block784 = 1, while Terror/Fear (status780 without statusEffect == 50) does not.
    troll.ai.position = {
        std::clamp(brownie.ai.position.x + 2, 0, c.world.dimensions.x - 1),
        brownie.ai.position.y, brownie.ai.position.z};
    troll.ai.target = -1;
    troll.block784 = 0u;
    troll.blockDE3 = 0u;
    troll.block723 = 0u;
    troll.block71c = 0u;
    troll.mode = 0u;
    troll.ai.pending = 0u;
    troll.ai.behavior = 1u;
    c.maintenance[2].status780 = 60u;
    c.maintenance[2].statusEffect.reset(); // Terror/Fear marker without Lure spell 50
    for (int i = 0; i < 40; ++i)
      fx.maintenance.repairStatus(brownie);
    require(troll.block784 == 0u,
            "maintenance.repairStatus falsely pulsed Lure aura for non-Lure status780 (Terror/Fear)");
    c.maintenance[2].statusEffect = 50u; // Authentic SPELL_50 Lure
    for (int i = 0; i < 120 && troll.block784 == 0u; ++i)
      fx.maintenance.repairStatus(brownie);
    require(troll.block784 == 1u && troll.ai.target == int(brownie.ai.slot),
            "maintenance.repairStatus (0x00514040) did not pull nearby non-wizard onto Lured victim");
    troll.block784 = 0u;
    troll.ai.position = savedTrollPos;
  });

  // (i) completion.terrain crushable tile morph (0x0051aa30 +0xc8 -> 0x004eb820):
  // Verify real installed Terrain.ttd contains +0xc8 crush morphs and stepping morphs tile + flags.
  auto crushProf = prof;
  require(crushProf.native.terrain.size() > 2u, "expected terrain catalog entries");
  const std::uint16_t srcKind = 1u;
  const std::int32_t dstKind = 2;
  crushProf.native.terrain[srcKind].classification_94 = 1u;
  std::memcpy(crushProf.native.terrain[srcKind].unknown_b1.data() + 0x17, &dstKind,
              sizeof(dstKind));
  crushProf.native.terrain[std::size_t(dstKind)].classification_94 = 16u;
  cs::prepareNativeContinuation(crushProf.initial, crushProf.native);
  auto crushLive = encounter::createLive(crushProf, 113);
  crushLive.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
    auto fx = encounter::consequences(crushProf)(c);
    fx.bindCommands(commands);
    auto &actor = c.world.creatures[2];
    const auto d = c.world.dimensions;
    const std::size_t idx =
        (std::size_t(actor.ai.position.z) * std::size_t(d.y) +
         std::size_t(actor.ai.position.y)) *
            std::size_t(d.x) +
        std::size_t(actor.ai.position.x);
    c.native.cells[idx].kind = srcKind;
    c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x0001u);
    const unsigned epochBefore = c.native.cellEpoch;
    fx.completion.terrain(actor);
    require(c.native.cells[idx].kind == std::uint16_t(dstKind) &&
                (c.native.cells[idx].flags & 0x0001u) != 0u &&
                c.native.cellEpoch > epochBefore,
            "completion.terrain (0x0051aa30 -> 0x004eb820) did not morph crushable tile +0xc8 and flags");
  });

  // (j) ranged.closeResponse (0x0050b650): 3D kiting selector considers all visible hostiles
  // within 20, skips tiles with flags & 0x30 != 0, and verifies ranged LOS from candidate cell.
  {
    auto kiteProf = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {});
    cs::prepareNativeContinuation(kiteProf.initial, kiteProf.native);
    auto kiteLive = encounter::createLive(kiteProf, 119);
    kiteLive.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(kiteProf)(c);
      fx.bindCommands(commands);
      auto &brownie = c.world.creatures[2]; // species 1 (Brownie, SPELL_94 Stone, FireRange=8)
      auto &troll = c.world.creatures[3];   // species 21 (enemy Troll)
      cs::NativeCreatureGeometry geom(c, kiteProf.native);
      const auto d = c.world.dimensions;
      // Find a clean flat open patch on the real installed Celtic map where center, its 3x3 ring,
      // and both east (+3,0) and west (-3,0) positions are legal walkable ground without flag 0x30.
      geom.reserve(c.world.creatures[0], c.world.creatures[0].ai.position, false);
      geom.reserve(c.world.creatures[1], c.world.creatures[1].ai.position, false);
      geom.reserve(brownie, brownie.ai.position, false);
      geom.reserve(troll, troll.ai.position, false);
      std::optional<m::Cell> openCenter;
      for (int z = 1; z < d.z - 1 && !openCenter; ++z) {
        for (int y = 5; y < d.y - 6 && !openCenter; ++y) {
          for (int x = 5; x < d.x - 6 && !openCenter; ++x) {
            bool ok = true;
            for (int dy = -1; dy <= 1 && ok; ++dy) {
              for (int dx = -3; dx <= 3 && ok; ++dx) {
                const m::Cell q{x + dx, y + dy, z};
                const std::size_t qIdx =
                    (std::size_t(q.z) * std::size_t(d.y) + std::size_t(q.y)) * std::size_t(d.x) +
                    std::size_t(q.x);
                if (!geom.legal(brownie, q) || !geom.ground(brownie, q) ||
                    (c.native.cells[qIdx].flags & 0x30u) != 0u) {
                  ok = false;
                }
              }
            }
            if (ok && geom.legal(troll, {x + 3, y, z}) && geom.ground(troll, {x + 3, y, z}) &&
                geom.legal(c.world.creatures[1], {x - 3, y, z}) &&
                geom.ground(c.world.creatures[1], {x - 3, y, z})) {
              openCenter = m::Cell{x, y, z};
            }
          }
        }
      }
      require(openCenter.has_value(), "could not find flat open patch for 0x0050b650 kite test");
      const m::Cell center = *openCenter;
      auto placeExact = [&](unsigned slot, m::Cell q) {
        auto &a = c.world.creatures[slot];
        a.ai.position = q;
        a.ai.home = a.destination = q;
        c.execution[slot].roamHome = q;
        geom.snap(a, q);
        geom.reserve(a, q, true);
      };
      // Park both wizards far outside the 20-dist scan window initially.
      placeActorAt(c, kiteProf, 0, {(center.x + 25) % d.x, (center.y + 25) % d.y, center.z});
      placeActorAt(c, kiteProf, 1, {(center.x + 27) % d.x, (center.y + 27) % d.y, center.z});
      placeExact(2, center);
      placeExact(3, {center.x + 3, center.y, center.z});
      brownie.ai.target = int(troll.ai.slot);
      troll.ai.visible[unsigned(brownie.ai.owner)] = 1u;

      const bool ok1 = fx.ranged.closeResponse(brownie, brownie.ai.position, troll.ai.position);
      require(ok1 && brownie.chosenDestination.x == center.x - 1 &&
                  brownie.chosenDestination.y == center.y + 1,
              "ranged.closeResponse (0x0050b650) did not pick SW (0x005e50a0 idx=6) retreat away from east enemy");

      // Mark SW (center.x - 1, center.y + 1, center.z) with flag 0x10 (0x0050b7d6 flags & 0x30 != 0):
      // selector must skip that blocked tile and fall back to W (idx=7, center.x - 1, center.y).
      const std::size_t swIdx =
          (std::size_t(center.z) * std::size_t(d.y) + std::size_t(center.y + 1)) * std::size_t(d.x) +
          std::size_t(center.x - 1);
      c.native.cells[swIdx].flags |= 0x0010u;
      const bool ok2 = fx.ranged.closeResponse(brownie, brownie.ai.position, troll.ai.position);
      require(ok2 && brownie.chosenDestination.x == center.x - 1 &&
                  brownie.chosenDestination.y == center.y,
              "ranged.closeResponse (0x0050b650) did not skip cell with flags & 0x30 != 0 and fall back to W");
      c.native.cells[swIdx].flags &= static_cast<std::uint16_t>(~0x0010u);

      // Bring enemy wizard directly west at (center.x - 3, center.y): multi-enemy min-dist
      // must avoid retreating west into the second hostile and instead step north/south.
      geom.reserve(c.world.creatures[1], c.world.creatures[1].ai.position, false);
      placeExact(1, {center.x - 3, center.y, center.z});
      c.world.creatures[1].ai.visible[unsigned(brownie.ai.owner)] = 1u;
      const bool ok3 = fx.ranged.closeResponse(brownie, brownie.ai.position, troll.ai.position);
      require(ok3 && brownie.chosenDestination.x == center.x &&
                  brownie.chosenDestination.y != center.y,
              "ranged.closeResponse (0x0050b650) did not avoid second visible hostile during multi-enemy scan");
    });
  }

  // (k) Magic Sphere (SPELL_73) 0x0048ee40 / 0x004f6ae0 ricochet reflection:
  // bouncing off a solid vertical voxel wall reverses X trajectory, preserves Y drift,
  // clears source (parameters[6] == UINT32_MAX), decrements remaining, and stays active.
  {
    auto bounceProf = makeTestProfile(install, {1}, {}, {73});
    // Ensure terrain entry 1 is an empty open block and entry 2 is a full solid voxel block.
    require(bounceProf.native.terrain.size() > 2u, "expected terrain catalog entries for bounce test");
    bounceProf.native.terrain[1].unknown_00.fill(std::byte{0});
    bounceProf.native.terrain[2].unknown_00.fill(std::byte{0xff});
    cs::prepareNativeContinuation(bounceProf.initial, bounceProf.native);
    auto bounceLive = encounter::createLive(bounceProf, 120);
    bounceLive.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const int z = 2;
      // Carve an open corridor at x=8..11, y=8..13, z=1..3 and a solid vertical wall at x=12.
      for (int tz = 1; tz <= 3 && tz < d.z; ++tz) {
        for (int ty = 8; ty <= 13 && ty < d.y; ++ty) {
          for (int tx = 8; tx <= 12 && tx < d.x; ++tx) {
            const std::size_t idx =
                (std::size_t(tz) * std::size_t(d.y) + std::size_t(ty)) * std::size_t(d.x) +
                std::size_t(tx);
            c.native.cells[idx].kind = (tx == 12) ? 2u : 1u;
            c.native.cells[idx].flags &= static_cast<std::uint16_t>(~(0x4000u | 0x0080u | 0x0030u));
          }
        }
      }
      cs::NativeWizardEffect eff{};
      eff.active = true;
      eff.spell = 73u;
      eff.projectile.type = 3u;
      eff.projectile.spell = 73u;
      eff.projectile.source = 0u;
      eff.projectile.attacker = 0u;
      eff.projectile.remaining = 10u;
      std::array<std::uint32_t, 63> desc{};
      desc[0] = 10u * 32u + 16u; // start X
      desc[1] = 10u * 32u + 16u; // start Y
      desc[2] = unsigned(z * 16 + 8);
      desc[3] = 12u * 32u + 16u; // aim X (+64)
      desc[4] = 11u * 32u + 16u; // aim Y (+32)
      desc[5] = unsigned(z * 16 + 8);
      desc[6] = 0u;
      desc[7] = UINT32_MAX;
      desc[8] = 73u;
      desc[9] = 16u;
      encounter::initializeType3Projectile(c, desc, eff.placement, eff.movement.movement);
      // Simulate impact at wall boundary x=12*32 (prevOpen = x=12*32-4).
      eff.movement.movement.motion.previousUnits = {12u * 32u - 4u, 11u * 32u + 14u, unsigned(z * 16 + 8)};
      eff.placement.units = {12u * 32u, 11u * 32u + 16u, unsigned(z * 16 + 8)};

      const bool continued = encounter::bounceType3Projectile(c, bounceProf, eff);
      require(continued, "bounceType3Projectile (0x0048ee40/0x004f6ae0) did not continue reflected Magic Sphere");
      require(eff.placement.parameters[9] == 15u && eff.projectile.remaining == 10u,
              "bounceType3Projectile must decrement +0x50 (parameters[9]) without mutating +0x1d2 (projectile.remaining)");
      require(eff.placement.parameters[6] == 0u,
              "bounceType3Projectile (0x0048ee40) must preserve creator slot (+0x44)");
      require(eff.placement.parameters[3] < eff.placement.parameters[0],
              "bounceType3Projectile did not reflect X trajectory back west off vertical wall");
      require(eff.placement.parameters[4] > eff.placement.parameters[1],
              "bounceType3Projectile did not preserve +Y drift on vertical wall ricochet");

      // Exact 0x0048eec1: 0x4000 flag on start cell skips cell-list relink without aborting bounce.
      const std::size_t prevCellIdx =
          (std::size_t(z) * std::size_t(d.y) + std::size_t(11)) * std::size_t(d.x) + 11u;
      const auto savedFlags = c.native.cells[prevCellIdx].flags;
      c.native.cells[prevCellIdx].flags |= 0x4000u;
      desc[9] = 2u;
      encounter::initializeType3Projectile(c, desc, eff.placement, eff.movement.movement);
      eff.movement.movement.motion.previousUnits = {12u * 32u - 4u, 11u * 32u + 14u, unsigned(z * 16 + 8)};
      eff.placement.units = {12u * 32u, 11u * 32u + 16u, unsigned(z * 16 + 8)};
      require(encounter::bounceType3Projectile(c, bounceProf, eff) && eff.placement.parameters[9] == 1u,
              "bounceType3Projectile (0x0048eec1) must reflect even when start cell has 0x4000 flag");
      c.native.cells[prevCellIdx].flags = savedFlags;

      // Exhaust +0x50 (parameters[9]) to 1 -> exact 0x0048f0f1..0x0048f104 updates reflected trajectory BEFORE
      // decrementing +0x50 to 0 and returning false (so releaseOnExpire==false keeps reflected ray).
      desc[9] = 1u;
      encounter::initializeType3Projectile(c, desc, eff.placement, eff.movement.movement);
      eff.movement.movement.motion.previousUnits = {12u * 32u - 4u, 11u * 32u + 14u, unsigned(z * 16 + 8)};
      eff.placement.units = {12u * 32u, 11u * 32u + 16u, unsigned(z * 16 + 8)};
      eff.placement.parameters[3] = 12u * 32u + 16u;
      const bool expired = encounter::bounceType3Projectile(c, bounceProf, eff);
      require(!expired && eff.placement.parameters[9] == 0u &&
                  eff.placement.parameters[3] < eff.placement.parameters[0],
              "bounceType3Projectile must reflect trajectory before returning false on +0x50==0");
    });
  }
}

// 10. PE32 corpse lifecycle parity (0x0050d580, 0x0050f360, 0x00518f80, 0x00519100, 0x0052af60)
void testCorpseLifecycleParity(const std::filesystem::path &install) {
  // (a) Verify CreatureDieTime=200 parsed from chaos.cfg and full 4-stage decay (corpseB 0..3 -> 4).
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {52});
    require(prof.native.corpseLifetime == 200u,
            "Retail chaos.cfg [GLOBAL_OPTIONS] CreatureDieTime=200 not loaded");
    // Use a fast 12-tick per-stage lifetime to observe every decay stage cleanly.
    prof.native.corpseLifetime = 12u;
    cs::prepareNativeContinuation(prof.initial, prof.native);
    auto live = encounter::createLive(prof, 114);
    live.mutate([&](cs::Continuation &c) {
      // Keep enemy Troll far away so it does not eat the Brownie during decay check.
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {w0.x + 2, w0.y, w0.z});
      c.world.creatures[3].ai.active = false;
      c.world.creatures[3].ai.health = 0u;
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[2], 500, 1, 3u);
    });
    std::array<bool, 4> sawStage{};
    bool decayedRemoved = false;
    for (int t = 0; t < 160; ++t) {
      live.step();
      const auto &b = live.continuation().world.creatures[2];
      if (b.ai.active && b.ai.health == 0u && b.ai.action == 3u && b.ai.corpseB < 4u) {
        sawStage[b.ai.corpseB] = true;
      } else if (!b.ai.active) {
        decayedRemoved = true;
        break;
      }
    }
    require(sawStage[0] && sawStage[1] && sawStage[2] && sawStage[3],
            "Corpse did not step through all 4 PE32 decay stages (corpseB 0..3)");
    require(decayedRemoved, "Corpse was not removed at corpseB == 4");
    require(encounter::registeredCorpseCells(live.continuation()).empty(),
            "Decayed corpse was not unregistered via releaseReference (0x0052af60)");
  }

  // (b) Exact Chaos.exe 0x0050d64b..0x0050d686 species eligibility + Illusion exclusion.
  const std::vector<std::pair<unsigned, bool>> speciesCases = {
      {1u, true},   // Brownie (living physical) -> corpse
      {11u, true},  // Skeleton (explicitly exempted Undead) -> corpse
      {14u, true},  // Zombie (explicitly exempted Undead) -> corpse
      {12u, false}, // Vampire (IsUndead=TRUE) -> no corpse
      {13u, false}, // Wraith (IsUndead=TRUE) -> no corpse
      {23u, false}, // Champion of Chaos (IsUndead=TRUE) -> no corpse
      {22u, false}, // Eye (IsPhysical=FALSE) -> no corpse
      {6u, false},  // Phoenix (special removal) -> no corpse
      {8u, false},  // Black Dog (explode) -> no corpse
  };
  for (const auto &[sp, expectCorpse] : speciesCases) {
    auto prof = makeTestProfile(install, {sp, 1u}, {{sp, 1u}}, {});
    auto live = encounter::createLive(prof, 120u + sp);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {w0.x + 3, w0.y, w0.z});
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[2], 5000, 0, 0u);
    });
    for (int t = 0; t < 80; ++t) {
      live.step();
      const auto &a = live.continuation().world.creatures[2];
      if (!a.ai.active ||
          (a.ai.health == 0u && a.ai.action == 3u && (a.ai.corpseA != 0u || a.ai.corpseB != 0u)))
        break;
    }
    const auto &a = live.continuation().world.creatures[2];
    const bool hasCorpseActor =
        a.ai.active && a.ai.health == 0u && a.ai.action == 3u && a.ai.corpseA > 0u;
    const bool hasRegistered = !encounter::registeredCorpseCells(live.continuation()).empty();
    require(hasCorpseActor == expectCorpse && hasRegistered == expectCorpse,
            ("Corpse eligibility mismatch for species " + std::to_string(sp)).c_str());
  }

  // Illusion of a physical creature leaves no corpse when killed by damage.
  {
    auto prof = makeTestProfile(install, {1u}, {{1u, 1u}}, {});
    auto live = encounter::createLive(prof, 150u);
    live.mutate([&](cs::Continuation &c) {
      c.maintenance[2].lifespan = 300;
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[2], 5000, 0, 0u);
    });
    for (int t = 0; t < 80 && live.continuation().world.creatures[2].ai.active; ++t)
      live.step();
    require(!live.continuation().world.creatures[2].ai.active &&
                encounter::registeredCorpseCells(live.continuation()).empty(),
            "Killed illusion left a corpse");
  }

  // (c) Troll (21, 0x00518f80) selects living physical corpse (Brownie) while skipping
  //     Undead corpse (Skeleton), and Redcap (10, 0x00519100) selects hostile corpse.
  {
    auto prof = makeTestProfile(install, {1u, 11u, 10u, 21u},
                                {{21u, 0u}, {10u, 0u}, {1u, 1u}, {11u, 1u}}, {});
    auto live = encounter::createLive(prof, 151u);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {w0.x + 1, w0.y, w0.z}); // Troll (owner 0)
      placeActorAt(c, prof, 3, {w0.x + 1, w0.y + 1, w0.z}); // Redcap (owner 0)
      placeActorAt(c, prof, 4, {w0.x + 2, w0.y, w0.z}); // Brownie (owner 1)
      placeActorAt(c, prof, 5, {w0.x + 2, w0.y + 1, w0.z}); // Skeleton (owner 1)
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[4], 5000, 0, 0u);
      fx.damage(c.world.creatures[5], 5000, 0, 0u);
    });
    for (int t = 0; t < 80; ++t) {
      live.step();
      const auto &br = live.continuation().world.creatures[4];
      const auto &sk = live.continuation().world.creatures[5];
      if (br.ai.action == 3u && br.ai.corpseA > 0u && sk.ai.action == 3u && sk.ai.corpseA > 0u)
        break;
    }
    const auto &c = live.continuation();
    require(c.world.creatures[4].ai.physical == 0u && c.world.creatures[5].ai.physical == 1u,
            "actor+0xf8 (ai.physical) must reflect IsUndead (0 for Brownie, 1 for Skeleton)");
    m::AiWorld aiWorld;
    aiWorld.dimensions = c.world.dimensions;
    aiWorld.human = c.world.human;
    aiWorld.relation = c.world.relation;
    aiWorld.creatures.reserve(c.world.creatures.size());
    for (const auto &cr : c.world.creatures)
      aiWorld.creatures.push_back(cr.ai);
    const auto trollPick = m::selectCorpse(c.world.creatures[2].ai, aiWorld, true,
                                           [](std::uint32_t) { return true; });
    require(trollPick.target.has_value() && *trollPick.target == 4u,
            "Troll (0x00518f80) must select living Brownie corpse and skip Skeleton undead corpse");
    const auto redcapPick = m::selectCorpse(c.world.creatures[3].ai, aiWorld, false,
                                            [](std::uint32_t) { return true; });
    require(redcapPick.target.has_value() && (*redcapPick.target == 4u || *redcapPick.target == 5u),
            "Redcap (0x00519100) must select hostile active corpse");
  }

  // (d) Cold CMD1 checkpoint save/reload preserves active corpse for Raise Dead.
  {
    auto prof = makeTestProfile(install, {1u, 11u, 13u, 14u}, {{1u, 1u}}, {52u});
    auto live = encounter::createLive(prof, 152u);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {w0.x + 3, w0.y, w0.z});
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[2], 5000, 0, 0u);
    });
    for (int t = 0; t < 80; ++t) {
      live.step();
      const auto &b = live.continuation().world.creatures[2];
      if (b.ai.active && b.ai.health == 0u && b.ai.action == 3u && b.ai.corpseA > 0u)
        break;
    }
    const auto saved = game::encodeSnapshot(live.exportState());
    auto decoded = game::decodeSnapshot(saved);
    auto coldProf = encounter::decodeInputs(decoded.campaign);
    auto resumed = cs::LiveSession::fromState(decoded, encounter::runtime(coldProf));
    require(!encounter::registeredCorpseCells(resumed.continuation()).empty(),
            "Cold CMD1 resume lost active corpse visibility");
    ensureWizardReady(resumed, 0);
    resumed.command(makeActorCast(resumed, 0, 52, 2));
    stepUntilCastDeliveriesLand(resumed);
    for (int t = 0; t < 20 && resumed.continuation().world.creatures[2].ai.health == 0u; ++t)
      resumed.step();
    require(resumed.continuation().world.creatures[2].ai.active &&
                resumed.continuation().world.creatures[2].ai.health > 0u &&
                encounter::registeredCorpseCells(resumed.continuation()).empty(),
            "Raise Dead after cold CMD1 resume did not resurrect live corpse actor");
  }
}

// 11. Exact Chaos.exe creature pickup -> float -> eat / teleport-to-wizard -> appear over wizard -> deliver
void testArtifactPickupFloatEatTeleport(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {5, 21}, {{5, 0}, {21, 1}}, {});
  auto live = encounter::createLive(prof, 111);

  // Move friendly Hero (slot 2) away from Wizard 0 and freeze enemies.
  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    placeActorAt(c, prof, 2, {w0.x + 4, w0.y, w0.z});
    c.world.creatures[1].ai.active = false;
    c.world.creatures[2].block723 = 1;
    c.world.creatures[3].ai.active = false;
    c.native.worldObjects.clear();
    cs::NativeWorldObject gauntlet;
    gauntlet.active = true;
    gauntlet.id = 1;
    gauntlet.objectType = 7u; // Gauntlet of Might (Data4=3)
    gauntlet.category = cs::NativeWorldObjectKind::manaArtifact;
    gauntlet.position = c.world.creatures[2].ai.position;
    c.native.worldObjects.push_back(gauntlet);
  });

  // Case A: Creature picks up Gauntlet -> risingOnCarrier -> teleportOut -> teleportIn -> descendingOnWizard -> wizard inventory
  live.step();
  {
    const auto &c1 = live.continuation();
    require(!c1.native.worldObjects[0].active, "Hero did not pick up Gauntlet of Might");
    require(c1.world.creatures[0].inventoryCount == 0u,
            "Gauntlet must not arrive in wizard inventory before teleport finishes");
    const auto pks = encounter::activeArtifactPickups(c1);
    require(pks.size() == 1u &&
                pks[0].kind == encounter::ArtifactPickupKind::objectTeleport &&
                pks[0].phase == encounter::ArtifactPickupPhase::risingOnCarrier &&
                pks[0].carrierSlot == 2u && pks[0].wizardSlot == 0u,
            "Creature pickup must start Effect 39 risingOnCarrier on creature");
  }
  bool sawTeleportOut = false, sawTeleportIn = false, sawDescendWizard = false, sawTeleportSfx = false;
  for (int t = 0; t < 60; ++t) {
    live.step();
    const auto pks = encounter::activeArtifactPickups(live.continuation());
    for (const auto &pk : pks) {
      if (pk.phase == encounter::ArtifactPickupPhase::teleportOut)
        sawTeleportOut = true;
      if (pk.phase == encounter::ArtifactPickupPhase::teleportIn)
        sawTeleportIn = true;
      if (pk.phase == encounter::ArtifactPickupPhase::descendingOnWizard)
        sawDescendWizard = true;
    }
    for (const auto &cue : encounter::simulationCues(live.continuation())) {
      if (cue.kind == encounter::SimulationCueKind::artifactAudio && cue.spellOrCueId == 1022u)
        sawTeleportSfx = true;
    }
    if (pks.empty())
      break;
  }
  require(sawTeleportOut && sawTeleportIn && sawDescendWizard && sawTeleportSfx,
          "Creature artifact pickup did not progress through teleportOut(1022)->teleportIn->descendingOnWizard");
  {
    const auto &cDone = live.continuation();
    bool wizHasGauntlet = false;
    for (const auto &slot : cDone.world.creatures[0].inventory) {
      if (slot.available && slot.kind == 7u && slot.count == 3u)
        wizHasGauntlet = true;
    }
    require(wizHasGauntlet,
            "Teleported Gauntlet of Might did not arrive in Wizard 0 inventory with full 3 charges");
  }

  // Case B: Wounded creature picks up Meat (0, Data1=25 -> 100 HP over 4 bites) -> floats & eats
  unsigned heroHpStart = 0u;
  live.mutate([&](cs::Continuation &c) {
    auto &hero = c.world.creatures[2];
    hero.ai.health = hero.ai.maximumHealth > 120u ? (hero.ai.maximumHealth - 120u) : 10u;
    heroHpStart = hero.ai.health;
    c.native.worldObjects.clear();
    cs::NativeWorldObject meat;
    meat.active = true;
    meat.id = 2;
    meat.objectType = 0u; // Meat (Data1=25 -> 100 HP)
    meat.category = cs::NativeWorldObjectKind::food;
    meat.position = hero.ai.position;
    c.native.worldObjects.push_back(meat);
    encounter::recordCreaturePickupAnchor(c, 2u, hero.ai.position, true);
  });
  live.step();
  {
    const auto &c1 = live.continuation();
    require(!c1.native.worldObjects[0].active, "Wounded hero did not pick up Meat");
    require(c1.world.creatures[2].ai.health == heroHpStart,
            "Food must heal progressively during 4 bites rather than instantly on pickup tick");
    const auto pks = encounter::activeArtifactPickups(c1);
    require(pks.size() == 1u &&
                pks[0].kind == encounter::ArtifactPickupKind::eatFood &&
                pks[0].phase == encounter::ArtifactPickupPhase::eating &&
                pks[0].carrierSlot == 2u,
            "Wounded creature food pickup must spawn Effect 38 EAT_FOOD");
  }
  for (int t = 0; t < 64; ++t)
    live.step();
  require(live.continuation().world.creatures[2].ai.health == heroHpStart + 100u &&
              encounter::activeArtifactPickups(live.continuation()).empty(),
          "Effect 38 EAT_FOOD did not heal wounded hero by exact Data1*4 (+100 HP) across 4 bites");

  // Case C: Full-HP creature picks up Wine (4, 120 HP) -> teleports to wizard -> wizard drinks from inventory
  live.mutate([&](cs::Continuation &c) {
    auto &hero = c.world.creatures[2];
    hero.ai.health = hero.ai.maximumHealth;
    c.native.worldObjects.clear();
    cs::NativeWorldObject wine;
    wine.active = true;
    wine.id = 3;
    wine.objectType = 4u; // Wine (Data1=30 -> 120 HP)
    wine.category = cs::NativeWorldObjectKind::food;
    wine.position = hero.ai.position;
    c.native.worldObjects.push_back(wine);
    encounter::recordCreaturePickupAnchor(c, 2u, hero.ai.position, true);
  });
  for (int t = 0; t < 60; ++t)
    live.step();
  unsigned wineSlot = UINT32_MAX;
  for (unsigned idx = 0u; idx < live.continuation().world.creatures[0].inventory.size(); ++idx) {
    const auto &slot = live.continuation().world.creatures[0].inventory[idx];
    if (slot.available && slot.kind == 4u && slot.count == 1u)
      wineSlot = idx;
  }
  require(wineSlot != UINT32_MAX,
          "Full-HP creature did not teleport Wine (4) into Wizard 0 inventory");

  unsigned wizHpStart = 0u;
  live.mutate([&](cs::Continuation &c) {
    auto &wiz = c.world.creatures[0];
    wiz.ai.health = wiz.ai.maximumHealth > 150u ? (wiz.ai.maximumHealth - 150u) : 10u;
    wizHpStart = wiz.ai.health;
  });
  require(encounter::activateInventoryArtifact(live, prof, 0u, wineSlot),
          "Wizard failed to activate Wine (4) from inventory");
  require(live.continuation().world.creatures[0].inventory[wineSlot].count == 0u,
          "Activating Wine from inventory did not decrement charge");
  {
    const auto pks = encounter::activeArtifactPickups(live.continuation());
    require(pks.size() == 1u &&
                pks[0].kind == encounter::ArtifactPickupKind::eatFood &&
                pks[0].carrierSlot == 0u,
            "Wizard using food from inventory must spawn Effect 38 EAT_FOOD over wizard");
  }
  for (int t = 0; t < 64; ++t)
    live.step();
  require(live.continuation().world.creatures[0].ai.health == wizHpStart + 120u,
          "Wizard drinking Wine (4) from inventory did not heal +120 HP across 4 bites");
}

// ============================================================================
// Suite 12: 0x004F5B00 Exit-Portal Regional A* Snap + 0x00579D30/0x00579F70 AI
//           Wizard Loadout Scorer & R250 Isolation Parity
// ============================================================================
void testPortalSnapAndAiLoadoutParity(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 13, 16}, {}, {});
  require(prof.initial.native.wizards.has_value(), "expected wizard state for loadout parity");
  const auto &ws = *prof.initial.native.wizards;

  // (a) Verify installed AI_CreatureCategory (+0x595) & SpellDef metadata populate Pe32AiLoadoutCatalog.
  const auto cat = encounter::buildPe32AiLoadoutCatalog(prof, ws);
  bool anyRole = false;
  for (unsigned sp : {1u, 13u, 16u}) {
    if (cat.creatures[sp].roleFlags != 0u)
      anyRole = true;
  }
  require(anyRole, "installed creatures.cfg AI_CreatureCategory role flags not loaded");
  require(cat.spells[71].manaCost > 0u && cat.spells[71].damage > 0u,
          "installed Fireball (71) manaCost/damage missing from Pe32AiLoadoutCatalog");
  require(cat.spells[42].aiOffensivePowerUp || cat.spells[74].aiDefensivePowerUp,
          "installed AI_*PowerUp flags missing from Pe32AiLoadoutCatalog");
  require(cat.recipes[1][0] == 41u && cat.recipes[1][1] == 71u && cat.recipes[1][2] == 52u,
          "installed Brimstone recipes missing from Pe32AiLoadoutCatalog");

  // (b) Verify initializeWizardSpellbook with 0x00579D30/0x00579F70 optimizer slots
  //     authentic ingredients, respects explicit startSpells, and is deterministic.
  mnm::assets::WizardDefinition wzd;
  wzd.stats.startTalismansLaw = 2;
  wzd.stats.startTalismansNeutral = 2;
  wzd.stats.startTalismansChaos = 2;
  for (unsigned id : {1u, 2u, 3u, 7u, 10u, 12u, 18u})
    wzd.startMagicItems[id] = true;

  encounter::Pe32AiLoadoutOptimizeOptions opt;
  opt.enabled = true;
  opt.maxMana = 150u;
  opt.trials = 32u;
  opt.seed = 0x579d30u;
  opt.catalog = &cat;

  cs::NativeWizardController c1{}, c2{};
  encounter::initializeWizardSpellbook(c1, wzd, ws.ingredientRecipes, {}, {}, std::nullopt, false,
                                       &opt);
  encounter::initializeWizardSpellbook(c2, wzd, ws.ingredientRecipes, {}, {}, std::nullopt, false,
                                       &opt);
  require(c1.spellbook.assignments == c2.spellbook.assignments && c1.learned == c2.learned,
          "0x00579D30/0x00579F70 AI wizard spellbook optimization must be deterministic");
  unsigned slotted = 0u;
  for (int ing : c1.spellbook.assignments)
    if (ing >= 0)
      ++slotted;
  require(slotted == 6u, "AI wizard spellbook optimizer must fill all 6 talisman slots from 7 items");

  // (c) Verify battle-simulation R250 state is NOT touched by AI loadout optimization.
  auto live = encounter::createLive(prof, 42);
  const auto battleRngBefore = live.continuation().native.random;
  const auto wizRngBefore = live.continuation().native.wizards->random;
  cs::NativeWizardController c3{};
  encounter::initializeWizardSpellbook(c3, wzd, ws.ingredientRecipes, {}, {}, std::nullopt, false,
                                       &opt);
  require(live.continuation().native.random == battleRngBefore &&
              live.continuation().native.wizards->random == wizRngBefore,
          "pre-match 0x00579D30 loadout optimization must not touch battle R250 streams");

  // (d) Live-terrain 0x004F5B00 nativeSnapPortalToReachableRegion on installed Celtic map:
  //     find three distinct legal wizard ground stands on real terrain and build a disconnected
  //     2-island regional graph; unreachable portal must snap to closest reachable island node.
  {
    auto c = live.continuation();
    cs::NativeCreatureGeometry geom(c, prof.native);
    const auto &wiz = c.world.creatures[0];
    const auto d = c.world.dimensions;
    std::vector<m::Cell> legalStands;
    for (int x = 3; x < d.x - 3 && legalStands.size() < 40u; x += 4) {
      for (int y = 3; y < d.y - 3 && legalStands.size() < 40u; y += 4) {
        for (int z = 1; z < d.z - 1; ++z) {
          const m::Cell q{x, y, z};
          if (cs::nativeRegionalLegal(geom, wiz, q, prof.native.boundary) && geom.ground(wiz, q)) {
            legalStands.push_back(q);
            break;
          }
        }
      }
    }
    require(legalStands.size() >= 3u, "expected at least 3 legal ground stands on installed map");
    const m::Cell p0 = legalStands.front();
    const m::Cell pMid = legalStands[legalStands.size() / 2u];
    const m::Cell pFar = legalStands.back();

    c.native.regions.assign(3u, {});
    c.native.regions[0].position = p0;
    c.native.regions[1].position = pMid;
    c.native.regions[2].position = pFar;
    std::sort(c.native.regions.begin(), c.native.regions.end(),
              [](const m::NavigationRegion &a, const m::NavigationRegion &b) {
                return a.position.x < b.position.x;
              });
    // Connect region 0 <-> region 1 (Island A); leave region 2 isolated (Island B).
    c.native.regions[0].connections[0].destination = 1;
    c.native.regions[0].connections[0].cost = 20;
    c.native.regions[0].connections[0].clearance.fill(8);
    c.native.regions[1].connections[0].destination = 0;
    c.native.regions[1].connections[0].cost = 20;
    c.native.regions[1].connections[0].clearance.fill(8);

    auto &w0 = c.world.creatures[0];
    geom.reserve(w0, w0.ai.position, false);
    w0.ai.position = c.native.regions[0].position;
    geom.snap(w0, w0.ai.position);
    geom.reserve(w0, w0.ai.position, true);

    auto snapLegal = [&](m::Cell q) -> std::optional<m::Cell> {
      if (cs::nativeRegionalLegal(geom, w0, q, prof.native.boundary))
        return q;
      return std::nullopt;
    };
    const auto reachable = cs::nativeSnapPortalToReachableRegion(
        c, prof.native, geom, w0, c.native.regions[1].position, snapLegal, 500);
    require(reachable.ok && !reachable.snappedToNearestRegion &&
                reachable.position == c.native.regions[1].position,
            "live-terrain 0x004F5B00 must preserve reachable portal on Island A");

    const auto unreachable = cs::nativeSnapPortalToReachableRegion(
        c, prof.native, geom, w0, c.native.regions[2].position, snapLegal, 500);
    require(unreachable.ok && unreachable.snappedToNearestRegion &&
                unreachable.bestRegion != unreachable.targetRegion &&
                (unreachable.position == c.native.regions[0].position ||
                 unreachable.position == c.native.regions[1].position),
            "live-terrain 0x004F5B00 must snap unreachable Island B portal onto Island A");

    // (e) Live-terrain 0x0049F6E0 / 0x0049F7E0 propagateNativeBlastWave:
    //     carve open air at z=2 around (10,10,2) with a solid voxel wall at x=12,
    //     and verify blast power drops to 0 behind the wall while open west tiles retain power.
    auto blastProf = prof;
    require(blastProf.native.terrain.size() > 2u, "expected terrain entries for blast wave test");
    blastProf.native.terrain[1].unknown_00.fill(std::byte{0});
    blastProf.native.terrain[2].unknown_00.fill(std::byte{0xff});
    for (int tz = 1; tz <= 3 && tz < d.z; ++tz) {
      for (int ty = 6; ty <= 14 && ty < d.y; ++ty) {
        for (int tx = 6; tx <= 15 && tx < d.x; ++tx) {
          const std::size_t idx =
              (std::size_t(tz) * std::size_t(d.y) + std::size_t(ty)) * std::size_t(d.x) +
              std::size_t(tx);
          c.native.cells[idx].kind = (tx == 12) ? 2u : 1u;
          c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x4000u);
        }
      }
    }
    const auto wave =
        encounter::propagateNativeBlastWave(c, blastProf, {10, 10, 2}, 100, 10, false);
    require(wave.atOffset(0, 0, 0) == 100 && wave.atOffset(-2, 0, 0) == 80 &&
                wave.atOffset(2, 0, 0) == 80 && wave.atOffset(3, 0, 0) == 0,
            "live-terrain 0x0049F6E0/0x0049F7E0 blast wave must shield tiles behind solid voxel wall");

    // (f) triggerSpellAreaBlast(..., &blastProf) & evaluateNativeBlastTarget:
    //     place an exposed enemy west of (10,10,2) at (8,10,2), a wall-shielded enemy
    //     east of the solid voxel wall (x=12) at (13,10,2), and a wall-shielded ally
    //     at (13,11,2). Verify blast damage + burn hits only the exposed enemy and
    //     evaluateNativeBlastTarget excludes both wall-shielded units.
    c.native.ownerVisibility.reset();
    require(c.world.creatures.size() >= 6u, "expected at least 6 creature slots");
    auto setupTestUnit = [&](unsigned slot, int owner, m::Cell pos, unsigned hp) {
      auto &u = c.world.creatures[slot];
      u.ai.active = true;
      u.ai.owner = owner;
      u.ai.kind = 1u;
      u.ai.type = 1u;
      u.ai.health = hp;
      u.ai.maximumHealth = hp;
      u.ai.position = pos;
      u.ai.visible[0] = 30u;
      u.specialVision = 0u;
      u.protection8c9 = 0u;
      c.maintenance[slot].status744 = 0u;
      c.maintenance[slot].status8c5 = 0u;
    };
    const unsigned exposedEnemy = 3u;
    const unsigned shieldedEnemy = 4u;
    const unsigned shieldedAlly = 5u;
    setupTestUnit(exposedEnemy, 1, {8, 10, 2}, 100u);
    setupTestUnit(shieldedEnemy, 1, {13, 10, 2}, 100u);
    setupTestUnit(shieldedAlly, 0, {13, 11, 2}, 100u);

    const auto blastEst = encounter::evaluateNativeBlastTarget(
        c, blastProf, /*casterOwner=*/0, {10, 10, 2}, 4u, 80, 10,
        /*fireDamage=*/true, /*affectAllies=*/true, /*affectWizards=*/false);
    require(blastEst.exposedEnemies == 1u && blastEst.exposedAllies == 0u &&
                blastEst.enemyDamageTotal == 60 && blastEst.allyDamageTotal == 0,
            "evaluateNativeBlastTarget must count exposed enemy (60) and exclude wall-shielded enemy/ally");

    std::vector<unsigned> damagedSlots;
    encounter::triggerSpellAreaBlast(
        c,
        [&](m::AutonomousCreature &victim, int dmg, int, unsigned) {
          damagedSlots.push_back(victim.ai.slot);
          victim.ai.health = victim.ai.health > unsigned(dmg) ? (victim.ai.health - unsigned(dmg)) : 0u;
        },
        /*source=*/0u, /*owner=*/0u, {10, 10, 2}, 4u, 40,
        /*affectAllies=*/false, /*affectWizards=*/false, /*applyBurn=*/true,
        &blastProf);
    require(damagedSlots.size() == 1u && damagedSlots[0] == exposedEnemy &&
                c.world.creatures[exposedEnemy].ai.health == 60u &&
                c.maintenance[exposedEnemy].status744 > 0u,
            "triggerSpellAreaBlast must damage & ignite exposed enemy");
    require(c.world.creatures[shieldedEnemy].ai.health == 100u &&
                c.maintenance[shieldedEnemy].status744 == 0u,
            "triggerSpellAreaBlast must shield wall-occluded enemy from both damage and burn");

    // (g) Strategic AI Meteor Shower (34) terrain-aware blast evaluation:
    //     place wizard 0 at (7,10,2) with only Meteor Shower (34) learned and ready.
    //     With ally safely behind the solid wall at (13,11,2) (within raw radius 3 of
    //     (10,10,2) or (11,10,2)), strategic AI still casts Meteor Shower on exposed enemy
    //     at (11,10,2); moving that ally into open air at (10,10,2) blocks Meteor Shower!
    c.world.creatures[0].ai.active = true;
    c.world.creatures[0].ai.health = 100u;
    c.world.creatures[0].ai.maximumHealth = 100u;
    c.world.creatures[0].ai.position = {5, 10, 2};
    c.world.creatures[1].ai.active = false;
    c.world.creatures[exposedEnemy].ai.position = {11, 10, 2};
    c.world.creatures[exposedEnemy].ai.health = 100u;
    c.world.creatures[shieldedEnemy].ai.active = false;
    c.world.creatures[shieldedAlly].ai.position = {13, 10, 2}; // distance 2 from (11,10,2), behind x=12 wall
    auto &ws = *c.native.wizards;
    auto &ctrl0 = ws.controllers.at(0);
    std::fill(ctrl0.learned.begin(), ctrl0.learned.end(), 0u);
    ctrl0.learned[34] = 1u;
    ctrl0.pendingCast.reset();
    ws.admission.resource[0] = 200u * 256u;
    auto waitOk = [](unsigned, unsigned, unsigned) { return 0; };
    auto clearOk = [](unsigned, unsigned) { return true; };

    const auto planBehindWall =
        encounter::selectFullWizardTacticalPlan(c, blastProf, ctrl0, waitOk, clearOk);
    require(planBehindWall.has_value() && planBehindWall->spell == 34u,
            "Strategic AI must cast Meteor Shower (34) when nearby ally is safely shielded behind solid wall");

    c.world.creatures[shieldedAlly].ai.position = {10, 10, 2}; // now exposed in open air beside enemy
    const auto planExposedAlly =
        encounter::selectFullWizardTacticalPlan(c, blastProf, ctrl0, waitOk, clearOk);
    require(!planExposedAlly.has_value() || planExposedAlly->spell != 34u ||
                planExposedAlly->score < planBehindWall->score,
            "Strategic AI must penalize or withhold Meteor Shower (34) when an ally is exposed in the blast wave");

    // Also verify Super Fireball (89) prefers aiming when ally is wall-shielded
    // over when the ally is exposed inside the 3D blast wave.
    std::fill(ctrl0.learned.begin(), ctrl0.learned.end(), 0u);
    ctrl0.learned[89] = 1u;
    c.world.creatures[shieldedAlly].ai.position = {13, 10, 2};
    const auto planSfBehindWall =
        encounter::selectFullWizardTacticalPlan(c, blastProf, ctrl0, waitOk, clearOk);
    c.world.creatures[shieldedAlly].ai.position = {10, 10, 2};
    const auto planSfExposedAlly =
        encounter::selectFullWizardTacticalPlan(c, blastProf, ctrl0, waitOk, clearOk);
    require(planSfBehindWall.has_value() && planSfBehindWall->spell == 89u &&
                (!planSfExposedAlly.has_value() ||
                 planSfExposedAlly->score < planSfBehindWall->score),
            "Strategic AI Super Fireball (89) must score higher when nearby ally is shielded behind solid wall");

    // (h) Live-terrain TTD +0x9C blastResistance & 0x004A02E0 / 0x004EB040
    //     destructible terrain blast morphing:
    //     In retail Celtic Forest Terrain.ttd, tile 5 has cls94=16, res9c=60, morph=0.
    //     Verify a 100-power blast penetrates tile 5 with residual power (100 - 60 = 40
    //     minus radial falloff) AND shatters tile 5 -> 0 while sparing indestructible tile 2.
    require(blastProf.native.terrain.size() > 5u, "expected retail tile 5 for destructible wall test");
    const auto tile5Rec = game::pe32DecodeBlastTerrainRecord(&blastProf.native.terrain[5]);
    require(tile5Rec.blastResistance == 60u && tile5Rec.destroyedMorphKind == 0u,
            "retail Celtic Forest tile 5 must decode TTD +0x9C=60, +0xA4=0");
    blastProf.native.terrain[5].unknown_00.fill(std::byte{0xff});
    const std::size_t wallIdx =
        (std::size_t(2) * std::size_t(d.y) + std::size_t(10)) * std::size_t(d.x) + std::size_t(11);
    const std::size_t indestIdx =
        (std::size_t(2) * std::size_t(d.y) + std::size_t(10)) * std::size_t(d.x) + std::size_t(12);
    c.native.cells[wallIdx].kind = 5u;
    c.native.cells[wallIdx].occupant = 0xffffu;
    c.native.cells[wallIdx].flags = 0x0001u;
    c.native.cells[indestIdx].kind = 2u; // res9c = 0xFF indestructible
    c.native.cells[indestIdx].occupant = 0xffffu;
    c.native.cells[indestIdx].flags = 0x0001u;

    const auto breachWave =
        encounter::propagateNativeBlastWave(c, blastProf, {10, 10, 2}, 100, 0, false);
    require(breachWave.atOffset(1, 0, 0) == 100 && breachWave.atOffset(2, 0, 0) == 40 &&
                breachWave.atOffset(3, 0, 0) == 0,
            "TTD +0x9C blastResistance=60 must attenuate 100->40 through tile 5 while 0xFF tile 2 blocks to 0");

    const std::uint64_t epochBefore = c.native.cellEpoch;
    const std::size_t morphed =
        encounter::applyNativeBlastTerrainDamage(c, blastProf, {10, 10, 2}, 100, 20, false);
    require(morphed >= 1u && c.native.cells[wallIdx].kind == 0u &&
                c.native.cells[indestIdx].kind == 2u && c.native.cellEpoch > epochBefore,
            "applyNativeBlastTerrainDamage must shatter destructible tile 5->0, preserve 0xFF tile 2, and bump cellEpoch");
  }
}

// 13. Group A (500-999 B) effect state-machine parity:
//     Fire spread (0x0048a540), Gooey Blob 2x2 wrap (0x0048ad20),
//     Raise Dead graveyard collapse (0x00492090), 25-cell spiral snap (0x00493530),
//     and Judgement persistent 3-tick area-zap (0x00493a20).
void testGroupAEffectSubHandlersParity(const std::filesystem::path &install) {
  // (a) Fire spread (0x0048a540): flammable retail neighbor tile grows trailCells on pulse
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {58});
    // Pick the most flammable real retail TTD tile in Celtic Plains (TTD +0xa0).
    std::uint16_t bestFlamKind = 0u;
    std::uint32_t bestFlamVal = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      std::uint32_t flam = 0u;
      std::memcpy(&flam, prof.native.terrain[k].unknown_98.data() + 8, sizeof(flam));
      if (flam > bestFlamVal) {
        bestFlamVal = flam;
        bestFlamKind = std::uint16_t(k);
      }
    }
    require(bestFlamKind != 0u && bestFlamVal > 0u,
            "expected at least one flammable retail TTD (+0xa0 > 0) tile in Celtic Plains");
    auto live = encounter::createLive(prof, 1301);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      auto setTile = [&](int x, int y, int z, std::uint16_t k) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
            std::size_t(x);
        c.native.cells[idx].kind = k;
        c.native.cells[idx].flags = 0u;
      };
      setTile(10, 10, 1, bestFlamKind);
      setTile(10, 9, 1, bestFlamKind);
      setTile(11, 10, 1, bestFlamKind);
      setTile(10, 11, 1, bestFlamKind);
      setTile(9, 10, 1, bestFlamKind);
      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 58u;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = {10, 10, 1};
      ex.aim = {10, 10, 1};
      ex.radius = 1u;
      ex.damage = 10;
      ex.remainingTicks = 200u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.trailCells = {{10, 10, 1}};
      ef.extended = std::move(ex);
    });
    for (int t = 0; t < 40; ++t) {
      live.step();
      const auto &ef = live.continuation().native.wizards->effects.at(0);
      if (ef.active && ef.extended && ef.extended->trailCells.size() >= 2u)
        break;
    }
    const auto &efAfter = live.continuation().native.wizards->effects.at(0);
    require(efAfter.active && efAfter.extended && efAfter.extended->trailCells.size() >= 2u,
            "SPELL_58 Fire pulse (0x0048a540) did not spread onto flammable cardinal neighbor");
  }

  // (b) Gooey Blob 2x2 creature wrap (0x0048ad20): corner hit expands to all 4 footprint tiles
  {
    // Species 17 has authentic retail TileSizeXY = 2 (2x2 footprint).
    auto prof = makeTestProfile(install, {1, 5, 17}, {{1, 0}, {17, 1}}, {33});
    // (b1) Non-originalRules synthetic GOOEY_BLOBNORM corner wrap + block723 immobilization.
    {
      auto live = encounter::createLive(prof, 1302);
      m::Cell root{};
      live.mutate([&](cs::Continuation &c) {
        c.native.wizards->economy.originalRules = false;
        const auto &enemy = c.world.creatures.at(3);
        require(enemy.width == 2u, "expected species 17 to have 2x2 footprint");
        root = enemy.ai.position;
        auto &ef = c.native.wizards->effects.at(0);
        ef.active = true;
        ef.generation = 1u;
        ef.spell = 33u;
        cs::NativeExtendedEffect ex;
        ex.kind = cs::NativeExtendedEffectKind::persistentZone;
        ex.source = 0u;
        ex.owner = 0u;
        ex.origin = root;
        // Place initial Gooey Blob cell on the (+1, +1) corner of the 2x2 enemy footprint
        const m::Cell corner{root.x + 1, root.y + 1, root.z};
        ex.aim = corner;
        ex.radius = 1u;
        ex.damage = 4;
        ex.strength = 180;
        ex.remainingTicks = 60u;
        ex.pulseInterval = 18u;
        ex.pulseCounter = 2u;
        ex.appliedCount = 1u; // active GOOEY_BLOBNORM
        ex.trailCells = {corner};
        ef.extended = std::move(ex);
      });
      live.step();
      const auto &efAfter = live.continuation().native.wizards->effects.at(0);
      require(efAfter.active && efAfter.extended && efAfter.extended->trailCells.size() >= 4u,
              "SPELL_33 Gooey Blob (0x0048ad20) did not expand across all 4 tiles of 2x2 creature");
      require(live.continuation().world.creatures.at(3).block723 != 0u,
              "SPELL_33 Gooey Blob did not immobilize 2x2 creature via non-root footprint overlap");
    }
    // (b2) Authentic originalRules Chaos.exe 0x00495514 -> 0x0048ad20 + 0x0050cf30:
    // casting SPELL_33 at the (+1, +1) corner of a 2x2 creature expands to 4 active
    // sibling cells upon ET 25 landing and enters behavior 6 (Entangled) on the 2x2 occupant.
    {
      auto origProf = prof;
      origProf.initial.native.wizards->economy.originalRules = true;
      auto live = encounter::createLive(origProf, 1303);
      live.mutate([&](cs::Continuation &c) {
        c.world.creatures[1].ai.active = false;
        c.world.creatures[2].ai.active = false;
        const auto d = c.world.dimensions;
        auto cellIdx = [&](int x, int y, int z) {
          return (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                 std::size_t(x);
        };
        std::uint16_t solidKind = 1u;
        for (std::uint16_t k = 1u; k < origProf.native.terrain.size(); ++k) {
          if (origProf.native.terrain[k].classification_94 == 0x10 &&
              (origProf.native.terrain[k].flags_b0 & 0x08u) != 0u) {
            solidKind = k;
            break;
          }
        }
        for (int y = 8; y <= 14 && y < d.y; ++y) {
          for (int x = 8; x <= 14 && x < d.x; ++x) {
            c.native.cells[cellIdx(x, y, 1)].kind = solidKind;
            c.native.cells[cellIdx(x, y, 1)].flags = 0u;
            for (int z = 2; z < d.z; ++z) {
              c.native.cells[cellIdx(x, y, z)].kind = 0u;
              c.native.cells[cellIdx(x, y, z)].flags = 0u;
            }
          }
        }
        ++c.native.cellEpoch;
        placeActorAt(c, origProf, 0u, m::Cell{12, 12, 2});
        placeActorAt(c, origProf, 3u, m::Cell{9, 9, 2});
        const auto &enemy = c.world.creatures.at(3);
        require(enemy.width == 2u, "expected species 17 to have 2x2 footprint (originalRules)");
      });
      ensureWizardReady(live, 0u);
      live.command(makeActorCast(live, 0u, 33u, 3u));
      bool expanded = false;
      bool entangled = false;
      for (int t = 0; t < 30; ++t) {
        live.step();
        const auto &c = live.continuation();
        unsigned activeBlobs = 0u;
        for (const auto &ef : c.native.wizards->effects) {
          if (ef.active && ef.spell == 33u && ef.extended &&
              ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
            ++activeBlobs;
            if (ef.extended->trailCells.size() >= 4u)
              expanded = true;
          }
        }
        if (activeBlobs >= 4u)
          expanded = true;
        if (c.world.creatures.at(3).ai.behavior == game::kPe32EntangledBehavior)
          entangled = true;
        if (expanded && entangled)
          break;
      }
      require(expanded,
              "SPELL_33 Gooey Blob (originalRules 0x0048ad20) did not wrap 2x2 creature footprint");
      require(entangled,
              "SPELL_33 Gooey Blob (originalRules 0x0050cf30) did not transition 2x2 creature to behavior 6");
    }
  }

  // (c) Raise Dead staggered 3-step EffectType 0x18 graveyard collapse & depletion (0x00492090)
  {
    auto prof = makeTestProfile(install, {1, 11, 14}, {{1, 0}, {11, 1}}, {52});
    auto graveProf = prof;
    // Mark a dedicated tile kind with graveyard flag (flags_b0 & 4) and configure TileDef[466]+0xa4
    const std::uint16_t graveKind = 2u;
    const std::uint16_t graveTopKind = 3u;
    const std::uint16_t depletedKind = 1u;
    require(graveProf.native.terrain.size() > 466u, "terrain catalog expected >= 467 records");
    graveProf.native.terrain[graveKind].flags_b0 |= game::kPe32GraveyardTileFlag;
    graveProf.native.terrain[graveTopKind].flags_b0 |= game::kPe32GraveyardTileFlag;
    graveProf.native.terrain[depletedKind].flags_b0 &= std::uint8_t(~game::kPe32GraveyardTileFlag);
    const std::uint32_t replVal = depletedKind;
    std::memcpy(graveProf.native.terrain[466].unknown_98.data() + 12, &replVal, sizeof(replVal));

    auto live = encounter::createLive(prof, 1303);
    const m::Cell graveCell{10, 10, 3}; // 3-layer graveyard column at z=1,2,3 (baseZ=1)
    auto idxAt = [](const cs::Continuation &c, int x, int y, int z) -> std::size_t {
      const auto d = c.world.dimensions;
      return (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
             std::size_t(x);
    };
    live.mutate([&](cs::Continuation &c) {
      c.native.cells[idxAt(c, 10, 10, 1)].kind = graveKind;
      c.native.cells[idxAt(c, 10, 10, 1)].links |= 0x0080u;
      c.native.cells[idxAt(c, 10, 10, 1)].flags &= std::uint16_t(~0x4000u);
      c.native.cells[idxAt(c, 10, 10, 1)].occupant = 0xffffu;
      c.native.cells[idxAt(c, 10, 10, 2)].kind = graveKind;
      c.native.cells[idxAt(c, 10, 10, 2)].occupant = 0xffffu;
      c.native.cells[idxAt(c, 10, 10, 3)].kind = graveTopKind;
      c.native.cells[idxAt(c, 10, 10, 3)].occupant = 0xffffu;
    });
    bool raised = false;
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      raised = encounter::performSpecialSummon(c, graveProf, commands, 0u, 52u, UINT32_MAX, graveCell);
      // Step 1 ran immediately on spawn: baseZ=1 linked (bit 0x80 cleared), z=3 shifted -> z=2, z=3 cleared.
      require(raised &&
                  c.native.cells[idxAt(c, 10, 10, 3)].kind == 0u &&
                  c.native.cells[idxAt(c, 10, 10, 2)].kind == graveTopKind &&
                  c.native.cells[idxAt(c, 10, 10, 1)].kind != depletedKind &&
                  (c.native.cells[idxAt(c, 10, 10, 1)].links & 0x0080u) == 0u,
              "EffectType 0x18 step 1 must link baseZ (clear 0x80), shift z+2 -> z+1, and clear z+2");

      // Advance 3 ticks through advanceExtendedWizardEffects -> step 2 shifts z+1 -> baseZ and clears z+1.
      const cs::NativeConsequences dummyFx{};
      for (int t = 0; t < 3; ++t)
        encounter::advanceExtendedWizardEffects(c, graveProf, commands, dummyFx);
      require(c.native.cells[idxAt(c, 10, 10, 2)].kind == 0u &&
                  c.native.cells[idxAt(c, 10, 10, 1)].kind == graveTopKind,
              "EffectType 0x18 step 2 (+3 ticks) must shift z+1 -> baseZ and clear z+1");

      // Advance 3 more ticks -> step 3 morphs baseZ to TileDef[466]+0xa4 (depletedKind).
      for (int t = 0; t < 3; ++t)
        encounter::advanceExtendedWizardEffects(c, graveProf, commands, dummyFx);
      require(c.native.cells[idxAt(c, 10, 10, 1)].kind == depletedKind &&
                  c.native.wizards->terrainEdits >= 3u,
              "EffectType 0x18 step 3 (+6 ticks) must morph baseZ to TileDef[466]+0xa4");
    });
  }

  // (d) Judgement 25-cell spiral snap (0x00493530) + persistent 3-tick area-zap (0x00493a20)
  {
    require(encounter::pe32SpellDescriptor(81u).pulseInterval ==
                game::kPe32JudgementZapCooldownTicks,
            "SPELL_81 Judgement descriptor pulseInterval must match 0x00493b6b (3 ticks)");
    auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {81});
    auto live = encounter::createLive(prof, 1304);
    live.mutate([&](cs::Continuation &c) {
      // Non-originalRules Judgement retains persistent 3-tick cadence; under originalRules
      // ET 69 (Effects10.ani seq 1) fires event 2 (0x00493a20) once at t+20 and holds 43t.
      c.native.wizards->economy.originalRules = false;
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 3, {p0.x + 2, p0.y, p0.z});
      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 81u;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = p0;
      ex.aim = p0;
      ex.radius = 2u;
      ex.damage = 75;
      ex.remainingTicks = 10u;
      ex.pulseInterval = game::kPe32JudgementZapCooldownTicks;
      ex.pulseCounter = 0u;
      ex.trailCells = {p0};
      ef.extended = std::move(ex);
    });
    // Step 5 ticks: Judgement must pulse at tick 1 AND tick 5 (appliedCount >= 2, not single-shot)
    for (int t = 0; t < 5; ++t)
      live.step();
    const auto &efAfter = live.continuation().native.wizards->effects.at(0);
    require(efAfter.active && efAfter.extended && efAfter.extended->appliedCount >= 2u &&
                !efAfter.extended->resolved,
            "SPELL_81 Judgement (0x00493a20) must pulse persistently on 3-tick cadence");
  }
}

void testSectionCGameplayParity(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {73});
  auto live = encounter::createLive(prof, 1305);

  // 1. 0x00517A50: 17-slot spiral group destination spreader on installed map.
  live.mutate([&](cs::Continuation &c) {
    const auto anchor = c.world.creatures[0].ai.position;
    int cursor = 0;
    const auto s0 = encounter::spreadGroupDestination(
        c, prof.native, 0u, anchor, cursor, true);
    require(s0 == anchor && cursor == 1,
            "spreadGroupDestination (0x00517a50) slot 0 must return anchor and cursor=1");
    const auto s1 = encounter::spreadGroupDestination(
        c, prof.native, 0u, anchor, cursor, false);
    const auto s2 = encounter::spreadGroupDestination(
        c, prof.native, 0u, anchor, cursor, false);
    require(!(s1 == anchor) && !(s2 == anchor) && !(s1 == s2),
            "spreadGroupDestination (0x00517a50) must spread consecutive members to distinct cells");
  });

  // 2. 0x00515350: coordinate-targeted ballistic (spell 94) and direct-fire (spell 98) checks.
  {
    const auto &c = live.continuation();
    const auto &a = c.world.creatures[0];
    const std::array<std::int32_t, 3> nearTarget{
        a.finePosition.x + 64, a.finePosition.y, a.finePosition.z + a.aimZ};
    require(encounter::hasClearProjectileShotToPoint(c, prof, 0u, nearTarget, 94u, 8u * 32u),
            "hasClearProjectileShotToPoint (0x00515350) ballistic Stone should clear open target");
    require(!encounter::hasClearProjectileShotToPoint(c, prof, 0u, nearTarget, 94u, 32u),
            "hasClearProjectileShotToPoint (0x00515350) must reject target beyond rangeFine");
    require(encounter::hasClearProjectileShotToPoint(c, prof, 0u, nearTarget, 98u, 8u * 32u),
            "hasClearProjectileShotToPoint (0x00515350) direct Magic Arrow should clear open target");
  }
  // Exact 0x00515598 -> 0x004e1740 directRayCheck: intervening creature blocks direct-fire spell (98).
  live.mutate([&](cs::Continuation &c) {
    if (c.world.creatures.size() > 1u) {
      const auto p0 = c.world.creatures[0].ai.position;
      const auto dims = c.world.dimensions;
      const m::Cell midCell{std::min(dims.x - 3, p0.x + 1), p0.y, p0.z};
      const auto savedPos = c.world.creatures[1].ai.position;
      const bool savedActive = c.world.creatures[1].ai.active;
      const unsigned savedHealth = c.world.creatures[1].ai.health;
      c.world.creatures[1].ai.active = true;
      if (c.world.creatures[1].ai.health == 0u)
        c.world.creatures[1].ai.health = std::max(1u, c.world.creatures[1].ai.maximumHealth);
      placeActorAt(c, prof, 1u, midCell);
      const auto &b = c.world.creatures[1];
      const std::array<std::int32_t, 3> throughBlocker{
          b.finePosition.x + b.aimXY, b.finePosition.y + b.aimXY,
          b.finePosition.z + b.aimZ};
      require(!encounter::hasClearProjectileShotToPoint(c, prof, 0u, throughBlocker, 98u, 12u * 32u),
              "hasClearProjectileShotToPoint (0x0051559f) directRayCheck must block on intervening creature");
      c.world.creatures[1].ai.active = savedActive;
      c.world.creatures[1].ai.health = savedHealth;
      placeActorAt(c, prof, 1u, savedPos);
    }
  });

  // 3. 0x004EB8A0: resetNativeTerrainCells resets animated/solid tile + flags/links + nav repair.
  live.mutate([&](cs::Continuation &c) {
    const auto p0 = c.world.creatures[0].ai.position;
    const auto dims = c.world.dimensions;
    const m::Cell editCell{std::min(dims.x - 2, p0.x + 3), p0.y, p0.z};
    const std::size_t idx =
        (std::size_t(editCell.z) * std::size_t(dims.y) + std::size_t(editCell.y)) *
            std::size_t(dims.x) +
        std::size_t(editCell.x);
    std::uint16_t solidKind = 1u;
    for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (game::pe32DecodeBlastTerrainRecord(&prof.native.terrain[k]).classification94 == 0x10) {
        solidKind = k;
        break;
      }
    }
    c.native.cells[idx].kind = solidKind;
    c.native.cells[idx].occupant = 0xffffu;
    c.native.cells[idx].flags = 0x019bu; // includes animated bit 0x0008 + solid bits
    c.native.cells[idx].links = 0x0003u;
    const auto epochBefore = c.native.cellEpoch;
    cs::resetNativeTerrainCells(c, prof.native, {editCell});
    require(c.native.cellEpoch == epochBefore + 1u,
            "resetNativeTerrainCells (0x004eb8a0) must bump cellEpoch");
    require(c.native.cells[idx].kind == 0u,
            "resetNativeTerrainCells (0x004eb8a0) must reset cell kind to air");
    require((c.native.cells[idx].flags & 0x0198u) == 0u,
            "resetNativeTerrainCells (0x004eb8a0) must clear animated and reset flag bits");
    require((c.native.cells[idx].links & 0x0080u) != 0u,
            "resetNativeTerrainCells (0x004eb8a0) must set empty-cell link bit 0x0080");
  });

  // 4. 0x0052B8A0 / 0x004F38D0 / 0x004F3900: PoP fog-of-war ownership intel pass.
  live.mutate([&](cs::Continuation &c) {
    const auto p0 = c.world.creatures[0].ai.position;
    const m::Cell pop{p0.x + 2, p0.y, p0.z};
    c.native.wizards->strategic.powerPoints = {pop};
    c.native.mapObservationIntel.reset();
    // Place enemy creature (owner 1, slot 3) directly on the PoP; owner 0 is at distance 2 (<= 10).
    placeActorAt(c, prof, 3, pop);
    cs::updateNativeOwnerVisibility(c, prof.native);
    const auto obs0 = cs::nativeObservedPowerPointHolder(c, 0u, 0);
    const auto obs2 = cs::nativeObservedPowerPointHolder(c, 0u, 2);
    require(obs0.has_value() && *obs0 == 1,
            "updateNativeOwnerVisibility (0x0052b8a0) must record owner 1 holding PoP for nearby owner 0");
    require(!obs2.has_value(),
            "updateNativeOwnerVisibility (0x0052b8a0) must leave distant owner 2 unseen");
  });
}

void testGroup3CreatureCombatStatusTerrainParity(const std::filesystem::path &install) {
  // 1. 0x00513AF0 (petrified/frozen fall-shatter in apps/command-session/native_providers.cpp):
  //    A petrified non-wizard creature descending onto solid ground with guaranteed
  //    drop chance (> 99%) must shatter (active=false, health=0, no corpse, occupancy released).
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}}, {});
    auto live = encounter::createLive(prof, 1501);
    m::Cell fallCell{};
    live.mutate([&](cs::Continuation &c) {
      auto &a = c.world.creatures.at(2);
      fallCell = a.ai.position;
      a.mode = 1u; // Petrified (Gorgon Stare)
      a.ai.behavior = 16u;
      a.ai.action = 24u;
      c.execution.at(2).actionCallback = 24u;
      // Drop of 12 layers above solid ground => chance = 120 (> 99, even if soft => 60;
      // use 24 layers => >= 120 even on soft ground for 100% deterministic shatter).
      c.movement.at(2).landingKind = unsigned(fallCell.z + 24);
    });
    live.step();
    const auto &after = live.continuation();
    const auto &a = after.world.creatures.at(2);
    require(!a.ai.active && a.ai.health == 0u && a.ai.corpseA == 0u && a.ai.corpseB == 0u,
            "0x00513af0 petrified fall-shatter must destroy creature without leaving a corpse");
    const auto d = after.world.dimensions;
    const std::size_t idx =
        (std::size_t(fallCell.z) * std::size_t(d.y) + std::size_t(fallCell.y)) *
            std::size_t(d.x) +
        std::size_t(fallCell.x);
    require(after.native.cells.at(idx).occupant != 3u,
            "0x00513af0 petrified fall-shatter must release cell occupancy");
  }

  // 2. 0x00514C60 (bonusMode124 == 2 Lord-rank owner conversion aura):
  //    Lord creature scans 10 slots/tick via reconstruction::combat::scanOwnerConversion
  //    and converts nearby hostile same-species creature without clearing bonusMode124.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}}, {});
    auto live = encounter::createLive(prof, 1502);
    live.mutate([&](cs::Continuation &c) {
      const auto p2 = c.world.creatures.at(2).ai.position;
      placeActorAt(c, prof, 3, {p2.x + 1, p2.y, p2.z});
      c.execution.at(2).bonusMode124 = 2u;
      c.world.creatures.at(2).ai.health = c.world.creatures.at(2).ai.maximumHealth;
      c.world.creatures.at(3).ai.health = c.world.creatures.at(3).ai.maximumHealth;
      // Prevent immediate combat death during the 2-tick scan window.
      c.world.creatures.at(2).ai.action = 0u;
      c.world.creatures.at(3).ai.action = 0u;
    });
    for (int t = 0; t < 3; ++t) {
      live.step();
      if (live.continuation().world.creatures.at(3).ai.owner == 0)
        break;
    }
    const auto &after = live.continuation();
    require(after.execution.at(2).bonusMode124 == 2u,
            "0x00514c60 Lord-rank bonusMode124==2 must remain active across aura ticks");
    require(after.world.creatures.at(3).ai.owner == 0,
            "0x00514c60 owner conversion aura must convert adjacent hostile same-species creature");
  }

  // 3. 0x0050EC80 (Gooey Blob action-18 HTH[22] strike) & 0x00509630 (falling corpse flags)
  //    & 0x004F61F0 (3D Bresenham path check):
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {5, 1}}, {33});
    auto live = encounter::createLive(prof, 1503);

    // 3a. 0x00509630 falling corpse cell flags via NativeCreatureGeometry::relocateDead
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      auto &corpse = c.world.creatures.at(3);
      cs::NativeCreatureGeometry geom(c, prof.native);
      geom.reserve(corpse, corpse.ai.position, false);
      const m::Cell oldPos{corpse.ai.position.x, corpse.ai.position.y,
                           std::min(corpse.ai.position.z + 1, d.z - 1)};
      const m::Cell newPos{corpse.ai.position.x, corpse.ai.position.y, corpse.ai.position.z};
      const std::size_t oldIdx =
          (std::size_t(oldPos.z) * std::size_t(d.y) + std::size_t(oldPos.y)) *
              std::size_t(d.x) +
          std::size_t(oldPos.x);
      const std::size_t newIdx =
          (std::size_t(newPos.z) * std::size_t(d.y) + std::size_t(newPos.y)) *
              std::size_t(d.x) +
          std::size_t(newPos.x);
      corpse.ai.health = 0u;
      corpse.ai.corpseA = 1u;
      corpse.ai.position = oldPos;
      c.native.cells[oldIdx].kind = 0u;
      c.native.cells[oldIdx].occupant = 0xffffu;
      c.native.cells[oldIdx].flags |= 0x2000u;
      c.native.cells[oldIdx].links &= static_cast<std::uint16_t>(~0x0080u);
      c.native.cells[newIdx].flags &= static_cast<std::uint16_t>(~0x2000u);
      c.native.cells[newIdx].links |= 0x0080u;

      geom.relocateDead(corpse, newPos);
      require((c.native.cells[oldIdx].flags & 0x2000u) == 0u,
              "0x00509630 relocateDead must clear corpse bit 0x2000 on vacated sole cell");
      require((c.native.cells[oldIdx].links & 0x0080u) != 0u,
              "0x00509630 relocateDead must set open bit 0x0080 on vacated empty cell");
      require((c.native.cells[newIdx].flags & 0x2000u) != 0u,
              "0x00509630 relocateDead must set corpse bit 0x2000 on destination cell");
      require((c.native.cells[newIdx].links & 0x0080u) == 0u,
              "0x00509630 relocateDead must clear open bit 0x0080 on destination cell");
    });

    // 3b. 0x004F61F0 3D Bresenham path check via NativeCreatureGeometry::bresenhamPath
    live.mutate([&](cs::Continuation &c) {
      const auto &a = c.world.creatures.at(2);
      const auto d = c.world.dimensions;
      cs::NativeCreatureGeometry geom(c, prof.native);
      require(geom.bresenhamPath(a, a.ai.position, a.ai.position),
              "0x004f61f0 zero-length Bresenham path must pass");
      const m::Cell mid{a.ai.position.x + 1, a.ai.position.y, a.ai.position.z};
      const m::Cell far{a.ai.position.x + 2, a.ai.position.y, a.ai.position.z};
      if (far.x < d.x - 1) {
        std::uint16_t solidKind = 1u;
        for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
          if (prof.native.terrain[k].classification_94 == 16) {
            solidKind = k;
            break;
          }
        }
        const std::size_t midIdx =
            (std::size_t(mid.z) * std::size_t(d.y) + std::size_t(mid.y)) *
                std::size_t(d.x) +
            std::size_t(mid.x);
        const auto saved = c.native.cells[midIdx];
        c.native.cells[midIdx].kind = solidKind;
        c.native.cells[midIdx].flags |= 0x4000u;
        ++c.native.cellEpoch;
        geom.syncEditedCell(midIdx);
        require(!geom.bresenhamPath(a, a.ai.position, far),
                "0x004f61f0 Bresenham path must reject blocked intermediate wall cell");
        c.native.cells[midIdx] = saved;
        ++c.native.cellEpoch;
        geom.syncEditedCell(midIdx);
      }
    });

    // 3c. 0x0050EC80 Gooey Blob action-18 HTH[22] strike:
    //     First verifies HTH[22] damage formula ([hth22, 2*hth22-1]) on a surviving blob,
    //     then verifies low-HP destroy (< 11), actor+0x688 (routePhase=1) latch, and flag 0x20 clear.
    m::Cell blobCell{};
    auto prof3c = makeTestProfile(install, {5, 1}, {{5, 0}, {1, 1}}, {33});
    auto live3c = encounter::createLive(prof3c, 1504);
    live3c.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      c.environment.suppressRoutes = true;
      auto &a = c.world.creatures.at(2); // Hero (species 5, melee strike event 2)
      blobCell = {a.ai.position.x + 1, a.ai.position.y, a.ai.position.z};
      a.ai.hth.at(a.ai.type) = 1;                        // Distinguishes HTH[22] from HTH[type]
      a.ai.hth.at(game::kPe32GooeyBlobHthColumn) = 20;   // Exact 0x0050ec80 damage in [20, 39]
      a.destination = blobCell;
      a.routePhase = 0u;
      a.ai.behavior = 2u; // Movement behavior (exact caller of 0x0050ed80 -> action 18)
      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 33u;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 1u;
      ex.owner = 1u;
      ex.origin = blobCell;
      ex.aim = blobCell;
      ex.radius = 0u; // Occupies only blobCell (adjacent to attacker, not under attacker's feet)
      ex.damage = 4;
      ex.remainingTicks = 25u; // 25 - [20..39] <= 5 (< 11) => guaranteed destroy before natural expiry
      ex.pulseInterval = 18u;
      ex.pulseCounter = 10u;
      ex.appliedCount = 1u;
      ex.trailCells = {blobCell};
      ef.extended = std::move(ex);
      const auto d = c.world.dimensions;
      const std::size_t bIdx =
          (std::size_t(blobCell.z) * std::size_t(d.y) + std::size_t(blobCell.y)) *
              std::size_t(d.x) +
          std::size_t(blobCell.x);
      c.native.cells[bIdx].flags |= 0x20u;
      commands.action(a, 18u);
    });
    for (int t = 0; t < 20; ++t) {
      live3c.step();
      if (!live3c.continuation().native.wizards->effects.at(0).active)
        break;
    }
    const auto &afterBlob = live3c.continuation();
    require(!afterBlob.native.wizards->effects.at(0).active,
            "0x0050ec80 Gooey Blob action-18 HTH[22] strike must destroy low-HP blob");
    require(afterBlob.world.creatures.at(2).routePhase == 1u,
            "0x0050ec80 destroying Gooey Blob must latch actor+0x688 (routePhase = 1)");
    {
      const auto d = afterBlob.world.dimensions;
      const std::size_t bIdx =
          (std::size_t(blobCell.z) * std::size_t(d.y) + std::size_t(blobCell.y)) *
              std::size_t(d.x) +
          std::size_t(blobCell.x);
      require((afterBlob.native.cells[bIdx].flags & 0x20u) == 0u,
              "0x0050ec80 destroying Gooey Blob must clear cell flag 0x20");
    }
  }

  // 4. 0x004F0E70 (RNG unused-PoP allocation in Quick Battle realm setup):
  {
    encounter::RealmBattleRequest req;
    req.realm = "Greek/Plains";
    req.section = "GPsec01";
    req.summonRoster = {1u, 17u};
    req.initialGuards = {{1u, 0u}, {17u, 1u}};
    req.poolCapacity = 16u;
    req.startingMana = 120u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.quickBattlePlacesOfPower = 4u;
    const auto bytes = encounter::loadRealmBattleInputs(install, req);
    const auto qbProf = encounter::decodeInputs(bytes);
    const auto &w0 = qbProf.initial.world.creatures.at(0);
    const auto &w1 = qbProf.initial.world.creatures.at(1);
    require(!(w0.ai.position == w1.ai.position),
            "0x004f0e70 Quick Battle PoP allocation must spawn wizards at distinct PoP positions");
  }
}

// 16. Group 2 (250-499 B) Spell & Hazard Mechanics parity:
//     Sloth 60-deg cone (0x0052a150), Fire placement drop/validation (0x0048a770),
//     Tangle Vine perpendicular wall split/spread (0x00492360 / 0x00492890),
//     Scythian Bow autonomous turret while moving (0x004919d0 / 0x00491b30),
//     EnterEntangledBehavior6 including wizards & melee incoming cleanup (0x0050cf30),
//     and DropToGroundSurface pre-snap (0x0048a0c0).
void testGroup2SpellAndHazardParity(const std::filesystem::path &install) {
  // (a) 0x0052a150 Sloth 60-deg forward cone: slows enemy & ally in front (status77c=500,
  //     clears status778=0) while sparing enemy behind origin.
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {1, 1}, {21, 1}}, {68});
    auto live = encounter::createLive(prof, 1601);
    live.mutate([&](cs::Continuation &c) {
      const m::Cell w0 = c.world.creatures[0].ai.position;
      const m::Cell origin = w0;
      const m::Cell aim{std::min(c.world.dimensions.x - 4, w0.x + 2), w0.y, w0.z};
      // Directly set positions along the East cone axis so terrain elevation never displaces them.
      c.world.creatures[2].ai.position = {std::min(c.world.dimensions.x - 3, aim.x + 2), aim.y, aim.z};
      c.world.creatures[3].ai.position = {std::min(c.world.dimensions.x - 3, aim.x + 3),
                                          std::min(c.world.dimensions.y - 3, aim.y + 1), aim.z};
      c.world.creatures[4].ai.position = {std::max(1, origin.x - 3), origin.y, origin.z};
      c.maintenance[2].status778 = 200u;     // Ally was Hasted (+0x778)
      c.maintenance[3].status778 = 200u;
      c.maintenance[4].status77c = 0u;
      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 68u;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = origin;
      ex.aim = aim;
      ex.radius = 3u;
      ex.strength = 300;
      ex.remainingTicks = 20u;
      ex.pulseInterval = 5u;
      ex.pulseCounter = 0u;
      ex.trailCells = {aim};
      ef.extended = std::move(ex);
    });
    live.step();
    const auto &cAfter = live.continuation();
    require(cAfter.maintenance[2].status77c >= 498u && cAfter.maintenance[2].status778 == 0u,
            "0x0052a150 Sloth cone must hit allied creature in front, set status77c=500 and clear status778");
    require(cAfter.maintenance[3].status77c >= 498u && cAfter.maintenance[3].status778 == 0u,
            "0x0052a150 Sloth cone must hit hostile creature in 60-deg cone");
    require(cAfter.maintenance[4].status77c == 0u,
            "0x0052a150 Sloth cone must spare hostile behind cone (dot < 0)");
  }

  // (b) 0x0048a770 Fire placement air-drop & burnTime/waterLevel validation:
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {58});
    std::uint16_t burnKind = 0u;
    std::uint16_t stoneKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      std::uint32_t bt = 0u;
      std::memcpy(&bt, prof.native.terrain[k].unknown_b1.data() + 0x13, sizeof(bt));
      if (bt > 0u && burnKind == 0u && (prof.native.terrain[k].flags_b0 & 0x20u) == 0u &&
          prof.native.terrain[k].classification_94 == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u)
        burnKind = std::uint16_t(k);
      if (bt == 0u && stoneKind == 0u)
        stoneKind = std::uint16_t(k);
    }
    require(burnKind != 0u && stoneKind != 0u,
            "expected both burnable (TTD+0xc4>0) and non-burnable tiles in Celtic Plains");
    auto live = encounter::createLive(prof, 1602);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      auto setCell = [&](int x, int y, int z, std::uint16_t kind) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
            std::size_t(x);
        c.native.cells[idx].kind = kind;
        c.native.cells[idx].flags = 0u;
      };
      // Column (12, 12): flammable tile at z=1, air at z=2..d.z-1 -> casting at z=4 drops to z=1!
      setCell(11, 12, 1, stoneKind);
      setCell(12, 12, 1, burnKind);
      for (int x = 11; x <= 14; ++x)
        for (int z = 2; z < d.z; ++z)
          setCell(x, 12, z, 0u);
      // Column (14, 12): non-burnable stone at z=1, air above -> must be rejected!
      setCell(14, 12, 1, stoneKind);
      placeActorAt(c, prof, 0, {12, 12, 2});
      c.native.wizards->economy.originalRules = false;
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 58, {12, 12, 4}));
    stepUntilCastDeliveriesLand(live);
    bool landedOnBurnable = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 58u && ef.extended &&
          ef.extended->aim == m::Cell{12, 12, 1}) {
        landedOnBurnable = true;
      }
    }
    require(landedOnBurnable,
            "0x0048a770 Fire must drop through air from z=4 onto flammable tile z=1");
    live.mutate([](cs::Continuation &c) { c.native.wizards->economy.originalRules = true; });

    // Cast Fire onto non-burnable stone column (14,12,2) on next tick (respecting RBF-08):
    // must reject stone tile placement!
    live.step();
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 58, {14, 12, 2}));
    stepUntilCastDeliveriesLand(live);
    for (int t = 0; t < 18; ++t)
      live.step();
    bool spawnedOnStone = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 58u && ef.extended) {
        if (ef.extended->hopsRemaining == 64u) {
          for (const auto &tc : ef.extended->trailCells) {
            if (tc.x == 14 && tc.y == 12)
              spawnedOnStone = true;
          }
        } else if (ef.extended->aim.x == 14 && ef.extended->aim.y == 12) {
          spawnedOnStone = true;
        }
      }
    }
    require(!spawnedOnStone,
            "0x0048a770 Fire must reject tile with TileDef.burnTime (+0xc4) == 0");
  }

  // (c) 0x00492360 / 0x00492890 Tangle Vine perpendicular wall split & directional spread:
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {35});
    std::uint16_t walkableFullKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
        walkableFullKind = std::uint16_t(k);
        break;
      }
    }
    require(walkableFullKind != 0u, "expected walkable full-height tile in Celtic Plains");
    auto live = encounter::createLive(prof, 1603);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      for (int y = 6; y <= 14; ++y) {
        for (int x = 6; x <= 14; ++x) {
          c.native.cells[(std::size_t(0) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                         std::size_t(x)]
              .kind = walkableFullKind;
          c.native.cells[(std::size_t(1) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                         std::size_t(x)]
              .kind = 0u;
          if (d.z > 2) {
            c.native.cells[(std::size_t(2) * std::size_t(d.y) + std::size_t(y)) *
                               std::size_t(d.x) +
                           std::size_t(x)]
                .kind = 0u;
          }
        }
      }
      // Chaos.exe 0x00492360 reads live Creature[source].ai.position at heightStep==1.
      c.world.creatures.at(0).ai.position = {8, 10, 1};
      c.world.creatures.at(0).ai.home = {8, 10, 1};
      c.world.creatures.at(0).destination = {8, 10, 1};
      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 35u;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = {8, 10, 1}; // Facing East (+x) -> perpendicular wall grows North (0,-1) & South (0,+1)
      ex.aim = {10, 10, 1};
      ex.radius = 2u;
      ex.damage = 0;          // Root pillar sentinel (wingDir = -1 -> splits N/S)
      ex.strength = 5;        // Max pillar height (SPELL_35.SpellStrength = 5)
      ex.hopsRemaining = 3u;  // Wing chain length (Data1 - 2)
      ex.remainingTicks = 40u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.trailCells = {{10, 10, 1}};
      ef.extended = std::move(ex);
    });
    for (int t = 0; t < 15; ++t)
      live.step();
    const auto &cAfter = live.continuation();
    const auto d = cAfter.world.dimensions;
    bool hasNorth = false, hasSouth = false, allSameX = true;
    unsigned vineColumns = 0u;
    for (int y = 0; y < d.y; ++y) {
      for (int x = 0; x < d.x; ++x) {
        const std::size_t idx =
            (std::size_t(1) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
            std::size_t(x);
        const unsigned kind = cAfter.native.cells[idx].kind;
        if (kind >= 0x75u && kind <= 0x89u) {
          ++vineColumns;
          if (x != 10)
            allSameX = false;
          if (y < 10)
            hasNorth = true;
          if (y > 10)
            hasSouth = true;
        }
      }
    }
    require(hasNorth && hasSouth && allSameX && vineColumns >= 3u,
            "0x00492360/0x00492890 East-cast Tangle Vine must spread perpendicular N/S wall along x=10");
  }

  // (d) 0x004919d0 / 0x00491b30 Scythian Bow autonomous hovering turret fires while owner moves:
  {
    auto prof = makeTestProfile(install, {5, 21}, {{5, 0}, {21, 1}}, {78});
    auto live = encounter::createLive(prof, 1604);
    m::Cell moveDest{};
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 3, {w0.x + 5, w0.y, w0.z}); // Enemy Troll 5 tiles (< 9 tile range)
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
      c.world.creatures[3].ai.visible[0] = 30;
      c.world.creatures[3].block723 = 1;
      c.world.creatures[3].block71c = 1;
      c.maintenance[0].status8c5 = 400u;
      c.world.creatures[0].rangedDistance = 9;
      c.execution[0].rangedDeadline = 0u;
      moveDest = {w0.x, std::clamp(w0.y + 4, 1, c.world.dimensions.y - 3), w0.z};
    });
    // Issue a real movement command to wizard 0 so the owner is actively walking while the bow fires!
    {
      game::CreatureIntent mv{{0u, live.continuation().generations.at(0)},
                              game::CreatureOrderKind::move,
                              {moveDest.x, moveDest.y, moveDest.z},
                              {}};
      live.command(mv);
    }
    const unsigned wizHpBefore = live.continuation().world.creatures[1].ai.health;
    const unsigned hpBefore = live.continuation().world.creatures[3].ai.health;
    bool sawAutonomousArrow = false;
    bool sawWizardMoving = false;
    bool damagedEnemy = false;
    for (int t = 0; t < 60; ++t) {
      live.mutate([&](cs::Continuation &c) {
        c.world.creatures[3].ai.motion = false;
        c.world.creatures[3].ai.behavior = 1;
        c.world.creatures[3].ai.action = 1;
        c.actions.segments[3].count = 0;
        c.actions.segments[3].cursor = 0;
      });
      live.step();
      if (live.continuation().world.creatures[0].ai.motion ||
          live.continuation().world.creatures[0].ai.behavior == 2u) {
        sawWizardMoving = true;
      }
      for (const auto &pr : live.continuation().native.projectiles) {
        if (pr.active && pr.spell == 98u && pr.attacker == 0u)
          sawAutonomousArrow = true;
      }
      if (live.continuation().world.creatures[1].ai.health < wizHpBefore ||
          live.continuation().world.creatures[3].ai.health < hpBefore) {
        damagedEnemy = true;
      }
      if (sawAutonomousArrow && damagedEnemy)
        break;
    }
    require(sawWizardMoving, "Expected wizard 0 to be actively moving during Scythian Bow test");
    require(sawAutonomousArrow,
            "0x004919d0/0x00491b30 Scythian Bow turret must fire SPELL_98 autonomously while wizard moves");
    require(damagedEnemy,
            "Autonomous Scythian Bow SPELL_98 arrow must hit enemy within 9-tile range");
  }

  // (e) 0x0050cf30 EnterEntangledBehavior6: entangles wizard & decrements melee target incoming,
  //     while rejecting mode != 0 (petrified/frozen) target.
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {33});
    // (e1) Non-originalRules multi-trail synthetic pulse + block723 lock.
    {
      auto live = encounter::createLive(prof, 1605);
      live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
        c.native.wizards->economy.originalRules = false;
        const m::Cell pos = c.world.creatures[1].ai.position;
        const m::Cell trollPos = c.world.creatures[3].ai.position;
        c.world.creatures[1].blockDE3 = 1u;
        c.world.creatures[1].ai.readiness = 1u;
        c.world.creatures[1].ai.engaged = 1u;
        c.world.creatures[1].ai.behavior = 3u;
        c.world.creatures[1].ai.action = 10u;
        c.world.creatures[1].ai.target = 2;
        c.world.creatures[2].ai.incoming = 2u;

        // Enemy Troll (slot 3) on blob cell, but petrified (mode = 1) -> must NOT enter beh=6!
        c.world.creatures[3].mode = 1u;
        c.world.creatures[3].ai.behavior = 1u;

        auto &ef = c.native.wizards->effects.at(0);
        ef.active = true;
        ef.generation = 1u;
        ef.spell = 33u;
        cs::NativeExtendedEffect ex;
        ex.kind = cs::NativeExtendedEffectKind::persistentZone;
        ex.source = 0u;
        ex.owner = 0u;
        ex.origin = pos;
        ex.aim = pos;
        ex.radius = 1u;
        ex.damage = 4;
        ex.strength = 60;
        ex.remainingTicks = 80u;
        ex.pulseInterval = 18u;
        ex.pulseCounter = 0u;
        ex.appliedCount = 1u; // active GOOEY_BLOBNORM (links kind-26 action object on pulse)
        ex.trailCells = {pos, trollPos};
        ef.extended = std::move(ex);

        cs::NativeConsequences noopFx{};
        noopFx.damage = [](m::AutonomousCreature &, int, int, unsigned) {};
        encounter::advanceExtendedWizardEffects(c, prof, commands, noopFx);
      });
      {
        const auto &cMid = live.continuation();
        require(cMid.world.creatures[1].block723 != 0u &&
                    cMid.world.creatures[1].ai.behavior == 6u &&
                    cMid.world.creatures[1].blockDE3 == 0u &&
                    cMid.world.creatures[1].ai.readiness == 0u &&
                    cMid.world.creatures[1].ai.engaged == 0u &&
                    cMid.world.creatures[2].ai.incoming == 1u,
                "0x0050cf30 must entangle wizard (beh=6), clear flags, and decrement melee target incoming");
        require(cMid.world.creatures[3].ai.behavior != 6u && cMid.world.creatures[3].block723 == 0u,
                "0x0050cf30 must reject petrified (mode != 0) creature");
      }
      live.step();
      {
        const auto &cAfter = live.continuation();
        require(cAfter.world.creatures[1].block723 != 0u &&
                    cAfter.world.creatures[1].ai.behavior == 6u,
                "Entangled wizard must remain locked in beh=6 while standing in active sticky hazard");
        require(cAfter.world.creatures[3].ai.behavior != 6u && cAfter.world.creatures[3].block723 == 0u,
                "Petrified creature must remain unentangled across live step");
      }
    }
    // (e2) Authentic originalRules ET 26 (0x00497d93 -> 0x0050cf30): entangles MapCell(aim).occupant
    //      into beh=6, clears flags & decrements incoming without touching block723, and rejects mode!=0.
    {
      auto origProf = prof;
      origProf.initial.native.wizards->economy.originalRules = true;
      auto live = encounter::createLive(origProf, 1606);
      live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
        const m::Cell pos = c.world.creatures[1].ai.position;
        const m::Cell trollPos = c.world.creatures[3].ai.position;
        c.world.creatures[1].blockDE3 = 1u;
        c.world.creatures[1].ai.readiness = 1u;
        c.world.creatures[1].ai.engaged = 1u;
        c.world.creatures[1].ai.behavior = 3u;
        c.world.creatures[1].ai.action = 10u;
        c.world.creatures[1].ai.target = 2;
        c.world.creatures[2].ai.incoming = 2u;
        c.world.creatures[3].mode = 1u;
        c.world.creatures[3].ai.behavior = 1u;

        auto makeBlob = [&](unsigned slot, m::Cell cell) {
          auto &ef = c.native.wizards->effects.at(slot);
          ef.active = true;
          ef.generation = 1u;
          ef.spell = 33u;
          cs::NativeExtendedEffect ex;
          ex.kind = cs::NativeExtendedEffectKind::persistentZone;
          ex.source = 0u;
          ex.owner = 0u;
          ex.origin = cell;
          ex.aim = cell;
          ex.radius = 1u;
          ex.damage = 4;
          ex.strength = 60;
          ex.remainingTicks = 80u;
          ex.pulseInterval = 18u;
          ex.pulseCounter = 2u; // ET 26 tick
          ex.appliedCount = 1u;
          ex.trailCells = {cell};
          ef.extended = std::move(ex);
        };
        makeBlob(0u, pos);
        makeBlob(1u, trollPos);

        cs::NativeConsequences noopFx{};
        noopFx.damage = [](m::AutonomousCreature &, int, int, unsigned) {};
        encounter::advanceExtendedWizardEffects(c, origProf, commands, noopFx);
      });
      const auto &cMid = live.continuation();
      require(cMid.world.creatures[1].ai.behavior == 6u &&
                  cMid.world.creatures[1].blockDE3 == 0u &&
                  cMid.world.creatures[1].ai.readiness == 0u &&
                  cMid.world.creatures[1].ai.engaged == 0u &&
                  cMid.world.creatures[2].ai.incoming == 1u,
              "originalRules 0x00497d93->0x0050cf30 must entangle wizard (beh=6) and clear flags");
      require(cMid.world.creatures[3].ai.behavior != 6u,
              "originalRules 0x0050cf30 must reject petrified (mode != 0) creature");
    }
  }

  // (f) 0x0048a0c0 DropToGroundSurface pre-snap on Judgement cast in mid-air:
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {81});
    std::uint16_t walkableFullKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
        walkableFullKind = std::uint16_t(k);
        break;
      }
    }
    require(walkableFullKind != 0u, "expected walkable full-height tile for Judgement drop");
    auto live = encounter::createLive(prof, 1606);
    int colX = 0, colY = 0, castZ = 4;
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      colX = std::clamp(w0.x + 2, 2, d.x - 3);
      colY = std::clamp(w0.y, 2, d.y - 3);
      castZ = std::min(d.z - 2, std::max(4, w0.z));
      // Clear vertical column (colX,colY) above z=0 so casting Judgement in mid-air drops to z=1!
      c.native.cells[(std::size_t(0) * std::size_t(d.y) + std::size_t(colY)) * std::size_t(d.x) +
                     std::size_t(colX)]
          .kind = walkableFullKind;
      for (int z = 1; z < d.z; ++z) {
        auto &cell = c.native.cells[(std::size_t(z) * std::size_t(d.y) + std::size_t(colY)) *
                                        std::size_t(d.x) +
                                    std::size_t(colX)];
        cell.kind = 0u;
        cell.occupant = 0xffffu;
      }
      const int midX = std::clamp(w0.x + 1, 1, d.x - 2);
      for (int z = w0.z; z < d.z; ++z) {
        auto &cell = c.native.cells[(std::size_t(z) * std::size_t(d.y) + std::size_t(colY)) *
                                        std::size_t(d.x) +
                                    std::size_t(midX)];
        cell.kind = 0u;
        cell.occupant = 0xffffu;
      }
      // Place enemy creature airborne at (colX, colY, castZ) above the cleared pit
      // so the authentic PE32 ET 6 live ballistic Judgement orb impacts in mid-air
      // at z = castZ and 0x0048a0c0 DropToGroundSurface drops it straight down onto z = 1.
      cs::NativeCreatureGeometry geom(c, prof.native);
      auto &airTarget = c.world.creatures[3];
      geom.reserve(airTarget, airTarget.ai.position, false);
      airTarget.ai.flying = 1u;
      airTarget.flag104 = 1u;
      airTarget.ai.position = {colX, colY, castZ};
      airTarget.ai.home = airTarget.destination = {colX, colY, castZ};
      geom.snap(airTarget, airTarget.ai.position);
      geom.reserve(airTarget, airTarget.ai.position, true);
      airTarget.block723 = 1u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 81, 3));
    stepUntilCastDeliveriesLand(live);
    bool droppedToGround = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 81u && ef.extended &&
          ef.extended->aim == m::Cell{colX, colY, 1}) {
        droppedToGround = true;
      }
    }
    require(droppedToGround,
            "0x0048a0c0 must drop mid-air Judgement cast from z=4 onto ground cell z=1 before spiral snap");
  }
}

// ============================================================================
// Suite 17: 0x004694e0 FindDropCell & 0x00469170 SpawnWorldObjectOrTriggerPedestal
// ============================================================================
void testArtifactDropAndPedestalParity(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5}, {{5, 0}, {1, 1}}, {42});
  std::uint16_t standableFullKind = 0u;
  std::uint16_t wallBit10Kind = 0u;
  for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
    if (standableFullKind == 0u &&
        prof.native.terrain[k].classification_94 == 0x10 &&
        (prof.native.terrain[k].flags_b0 & 0x08u) != 0u) {
      standableFullKind = static_cast<std::uint16_t>(k);
    }
    if (wallBit10Kind == 0u &&
        (prof.native.terrain[k].flags_b0 & 0x10u) != 0u) {
      wallBit10Kind = static_cast<std::uint16_t>(k);
    }
  }
  require(standableFullKind != 0u, "expected full-height standable terrain kind");

  auto live = encounter::createLive(prof, 1701);
  live.mutate([&](cs::Continuation &c) {
    const auto d = c.world.dimensions;
    const m::Cell base{std::clamp(d.x / 2, 3, d.x - 4),
                       std::clamp(d.y / 2, 3, d.y - 4), 2};
    auto cellAt = [&](int x, int y, int z) -> cs::NativeGeometryCell & {
      return c.native.cells[(std::size_t(z) * std::size_t(d.y) + std::size_t(y)) *
                                std::size_t(d.x) +
                            std::size_t(x)];
    };
    // Prepare a clean 5x5 patch: z=1 solid standable ground, z=2..4 clear air.
    for (int dy = -2; dy <= 2; ++dy) {
      for (int dx = -2; dx <= 2; ++dx) {
        cellAt(base.x + dx, base.y + dy, 1).kind = standableFullKind;
        cellAt(base.x + dx, base.y + dy, 1).flags &= std::uint16_t(~0x4000u);
        for (int z = 2; z < std::min(d.z, 5); ++z) {
          cellAt(base.x + dx, base.y + dy, z).kind = 0u;
          cellAt(base.x + dx, base.y + dy, z).flags &= std::uint16_t(~0x4008u);
        }
      }
    }

    // 1. Origin occupied by a Place of Power (0x3d) is still a valid drop cell.
    cs::NativeWorldObject popObj;
    popObj.active = true;
    popObj.objectType = game::kPe32PlaceOfPowerObjectType;
    popObj.category = cs::NativeWorldObjectKind::manaArtifact;
    popObj.position = base;
    (void)encounter::addWorldObject(c, popObj);
    const auto dropOnPop = encounter::findArtifactDropCell(c, prof, base);
    require(dropOnPop && *dropOnPop == base,
            "0x004694e0 must accept cell holding a Place of Power (0x3d)");

    // 2. Replace with regular artifact (type 7): spiral must step to (0, -1) -> (base.x, base.y - 1, base.z).
    c.native.worldObjects.back().objectType = 7u;
    const auto dropSpiral = encounter::findArtifactDropCell(c, prof, base);
    require(dropSpiral && *dropSpiral == m::Cell{base.x, base.y - 1, base.z},
            "0x004694e0 must advance to first spiral neighbor (0,-1) when origin has non-PoP object");

    // 3. Scroll spawn (0x35..0x38) via 0x00469170 forces +0x76 = 1.
    cs::NativeWorldObject scrollObj;
    scrollObj.active = true;
    scrollObj.objectType = 0x36u; // Scroll #2
    scrollObj.category = cs::NativeWorldObjectKind::manaArtifact;
    scrollObj.position = {base.x, base.y - 1, base.z};
    scrollObj.magnitude = 10u;
    const auto scrollRes = encounter::spawnWorldObjectOrTriggerPedestal(
        c, prof, std::move(scrollObj), /*checkPedestalFlag=*/false, /*charges=*/4u);
    require(scrollRes.spawned && !scrollRes.triggeredPedestal &&
                scrollRes.spawnData76 == 1u,
            "0x00469170 must force +0x76 = 1 when spawning scroll 0x36");

    // 4. Pedestal 0x32 trigger: cardinal neighbor dir=0 (0,-1) wall with +0xb0 & 0x10 and upper tile 0xda.
    if (wallBit10Kind != 0u && base.z + 1 < d.z) {
      const m::Cell pedPos{base.x + 1, base.y, base.z};
      cs::NativeWorldObject pedObj;
      pedObj.active = true;
      pedObj.objectType = game::kPe32PedestalObjectType;
      pedObj.category = cs::NativeWorldObjectKind::chest;
      pedObj.position = pedPos;
      const unsigned pedId = encounter::addWorldObject(c, pedObj);
      cellAt(pedPos.x, pedPos.y - 1, pedPos.z).kind = wallBit10Kind;
      cellAt(pedPos.x, pedPos.y - 1, pedPos.z + 1).kind = 0xdau; // in 0xd9..0xdc -> +8
      cellAt(pedPos.x, pedPos.y - 1, pedPos.z + 1).flags &= std::uint16_t(~0x0008u);

      const std::size_t countBefore = c.native.worldObjects.size();
      cs::NativeWorldObject offered;
      offered.active = true;
      offered.objectType = 120u; // The Grail
      offered.category = cs::NativeWorldObjectKind::manaArtifact;
      offered.position = pedPos;
      const auto pedRes = encounter::spawnWorldObjectOrTriggerPedestal(
          c, prof, std::move(offered), /*checkPedestalFlag=*/true, /*charges=*/1u,
          [&](std::uint32_t seq) -> std::optional<std::uint16_t> {
            return seq == 12u ? std::optional<std::uint16_t>(standableFullKind)
                              : std::nullopt;
          });
      require(pedRes.triggeredPedestal && !pedRes.spawned,
              "0x00469170 must trigger pedestal 0x32 without allocating a new WorldObject");
      require(c.native.worldObjects.size() == countBefore,
              "0x00469170 pedestal trigger must not grow worldObjects");
      require(c.native.worldObjects[pedId].magnitude == 120u,
              "0x00469170 must store offered itemType at pedestal +0x6a");
      require(pedRes.doorsAniSequence == 12u,
              "0x00469170 dir=0 with upper tile 0xda must select sequence 0 + 8 + 4 == 12");
      require(pedRes.modifiedUpperCell &&
                  *pedRes.modifiedUpperCell == m::Cell{pedPos.x, pedPos.y - 1, pedPos.z + 1},
              "0x00469170 must modify upper cell (x+dx, y+dy, z+1)");
      const auto &upCell = cellAt(pedPos.x, pedPos.y - 1, pedPos.z + 1);
      require((upCell.flags & 0x0008u) != 0u && upCell.kind == standableFullKind,
              "0x00469170 must set animated bit 0x0008 and apply doors.ani upper tile swap");
    }

    // 5. excludedCell must skip a reserved tile (e.g. open portal) even when it holds only a PoP.
    const m::Cell exclBase{base.x + 2, base.y, base.z};
    const auto dropExcl = encounter::findArtifactDropCell(c, prof, exclBase, exclBase);
    require(dropExcl && *dropExcl == m::Cell{exclBase.x, exclBase.y - 1, exclBase.z},
            "findArtifactDropCell must skip excludedCell and step to first spiral neighbor");

    // 6. 0x005137d0 -> 0x00469000 dropActorInventoryOnDeath: drops >96 relics/ingredients first,
    //    then remaining items (skipping Mana Sprite 19 in MP), clearing inventory slots.
    {
      auto &victim = c.world.creatures[1];
      victim.ai.active = true;
      victim.ai.health = 100u;
      victim.ai.position = {base.x - 1, base.y, base.z};
      victim.inventoryCount = 0u;
      for (auto &sl : victim.inventory)
        sl = {};
      victim.inventory[0] = {19u, 30u, 1u, 1u}; // Mana Sprite (skipped in MP)
      victim.inventory[1] = {2u, 40u, 1u, 1u};  // Fruit (Pass 2)
      victim.inventory[2] = {99u, 1u, 1u, 1u};  // Tincal ingredient (Pass 1 > 96)
      victim.inventoryCount = 3u;

      const std::size_t beforeObjs = c.native.worldObjects.size();
      const unsigned droppedMp =
          encounter::dropActorInventoryOnDeath(c, prof, victim, /*skipManaSpriteInMp=*/true);
      require(droppedMp == 2u && c.native.worldObjects.size() == beforeObjs + 2u,
              "0x005137d0 MP death drop must drop ingredient 99 and food 2 while skipping Mana Sprite 19");
      require(c.native.worldObjects[beforeObjs].objectType == 99u &&
                  c.native.worldObjects[beforeObjs + 1u].objectType == 2u,
              "0x005137d0 must drop campaign relic/ingredient (>96) in Pass 1 before other items");
      require(victim.inventoryCount == 1u && victim.inventory[0].available == 1u &&
                  victim.inventory[1].available == 0u && victim.inventory[2].available == 0u,
              "0x005137d0 must clear dropped slots while preserving skipped MP Mana Sprite");

      const unsigned droppedSp =
          encounter::dropActorInventoryOnDeath(c, prof, victim, /*skipManaSpriteInMp=*/false);
      require(droppedSp == 1u && victim.inventoryCount == 0u &&
                  c.native.worldObjects.back().objectType == 19u,
              "0x005137d0 SP death drop must drop Mana Sprite 19 as well");
    }
  });

  // 7. 0x0052ae60 (King-death successor promotion) & 0x0049e170->0x00490260 (dead-wizard totem teardown).
  {
    auto prof = makeTestProfile(install, {21}, {{21, 0}, {21, 0}, {21, 0}, {21, 1}}, {69, 70});
    auto live = encounter::createLive(prof, 2241);
    auto fxFactory = encounter::consequences(prof);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const auto &th = prof.pe32SpeciesRankThresholds.at(21u);
      require(th.lordXp > 0 && th.kingXp > th.lordXp,
              "Troll must have valid PE32 Lord/King XP thresholds");
      const game::Handle h2{2u, c.generations.at(2u)};
      const game::Handle h3{3u, c.generations.at(3u)};
      const game::Handle h4{4u, c.generations.at(4u)};
      const unsigned count = unsigned(c.world.creatures.size());
      const unsigned xpBase = 8u + count * 31u * 4u + 24u;
      auto setSlotXp = [&](unsigned slot, unsigned xp) {
        const unsigned off = xpBase + 8u * slot + 4u;
        for (unsigned b = 0; b < 4u; ++b)
          c.backend.at(off + b) = std::uint8_t(xp >> (8u * b));
      };
      // Promote slot 2 to King, and slots 3 & 4 to Lord with XP > kingXp (slot 4 higher XP than slot 3).
      require(encounter::grantPe32TrapPromotion(c, prof, h2, game::Pe32TrapPromotion::King),
              "failed to promote slot 2 to King");
      require(encounter::grantPe32TrapPromotion(c, prof, h3, game::Pe32TrapPromotion::Lord),
              "failed to promote slot 3 to Lord");
      require(encounter::grantPe32TrapPromotion(c, prof, h4, game::Pe32TrapPromotion::Lord),
              "failed to promote slot 4 to Lord");
      setSlotXp(3u, unsigned(th.kingXp) + 5u);
      setSlotXp(4u, unsigned(th.kingXp) + 50u);
      require(c.execution.at(2u).bonusMode124 == 2u &&
                  encounter::pe32CreatureRank(c, prof, h2) == 2u,
              "promoted King must have bonusMode124 == 2 and rank 2");
      require(c.execution.at(3u).bonusMode124 == 1u &&
                  c.execution.at(4u).bonusMode124 == 1u &&
                  encounter::pe32CreatureRank(c, prof, h3) == 1u &&
                  encounter::pe32CreatureRank(c, prof, h4) == 1u,
              "rivals must remain Lord while existing King is alive");
      const unsigned slot4LordMaxHp = c.world.creatures.at(4u).ai.maximumHealth;

      // Kill the King (slot 2) via live combat health callback -> slot 4 (highest XP) must become King!
      auto fx = fxFactory(c);
      fx.bindCommands(commands);
      fx.maintenance.health(c.world.creatures.at(2u), -100000, 1, false);
      require(c.world.creatures.at(2u).ai.health == 0u &&
                  c.execution.at(2u).bonusMode124 == 0u,
              "dead King must clear bonusMode124");
      require(c.execution.at(4u).bonusMode124 == 2u &&
                  encounter::pe32CreatureRank(c, prof, h4) == 2u,
              "0x0052ae60 must promote highest-XP living survivor (slot 4) to King");
      require(c.world.creatures.at(4u).ai.maximumHealth > slot4LordMaxHp,
              "0x0052ae60 King promotion must apply King maxHealth boost to successor");
      require(c.execution.at(3u).bonusMode124 == 1u &&
                  encounter::pe32CreatureRank(c, prof, h3) == 1u,
              "lower-XP survivor (slot 3) must remain Lord after slot 4 takes King rank");

      // Dead-wizard active totem teardown (0x0049e170 -> 0x00490260):
      // Spawn one totem for owner 1 (enemy wizard) and one for owner 0 (player wizard),
      // then kill enemy wizard (slot 1) and verify only owner 1's totem collapses & unblocks terrain.
      const auto dims = c.world.dimensions;
      const m::Cell enemyTotemCell{std::clamp(c.world.creatures[1].ai.position.x + 2, 2, dims.x - 3),
                                   c.world.creatures[1].ai.position.y, 1};
      const m::Cell playerTotemCell{std::clamp(c.world.creatures[0].ai.position.x + 2, 2, dims.x - 3),
                                    c.world.creatures[0].ai.position.y, 1};
      auto makeTotem = [&](unsigned spellId, unsigned owner, m::Cell pos) {
        cs::NativeWizardEffect ef;
        ef.active = true;
        ef.spell = spellId;
        cs::NativeExtendedEffect ex;
        ex.kind = cs::NativeExtendedEffectKind::totem;
        ex.owner = owner;
        ex.source = owner;
        ex.origin = pos;
        ex.aim = pos;
        ex.remainingTicks = 200u;
        ef.extended = ex;
        const auto spec = game::pe32TotemPillarSpec(spellId);
        for (int dz = 0; dz < spec.pillarHeight && pos.z + dz < dims.z; ++dz) {
          const std::size_t idx =
              (std::size_t(pos.z + dz) * std::size_t(dims.y) + std::size_t(pos.y)) *
                  std::size_t(dims.x) +
              std::size_t(pos.x);
          c.native.cells[idx].flags |= 0x4000u;
          c.native.cells[idx].kind =
              static_cast<std::uint16_t>(spec.baseTileId + std::uint16_t(dz));
        }
        std::size_t chosenIdx = c.native.wizards->effects.size();
        for (std::size_t i = 0; i < c.native.wizards->effects.size(); ++i) {
          if (!c.native.wizards->effects[i].active) {
            chosenIdx = i;
            break;
          }
        }
        require(chosenIdx < c.native.wizards->effects.size(), "no free wizard effect slot");
        ef.generation = c.native.wizards->effects[chosenIdx].generation + 1u;
        c.native.wizards->effects[chosenIdx] = std::move(ef);
        return chosenIdx;
      };
      const std::size_t enemyTotemIdx = makeTotem(70u, 1u, enemyTotemCell);
      const std::size_t playerTotemIdx = makeTotem(69u, 0u, playerTotemCell);
      fx.maintenance.health(c.world.creatures.at(1u), -100000, 0, false);
      require(!c.native.wizards->effects.at(enemyTotemIdx).active,
              "0x0049e170 must deactivate dead wizard's active totem");
      const std::size_t eBaseIdx =
          (std::size_t(enemyTotemCell.z) * std::size_t(dims.y) + std::size_t(enemyTotemCell.y)) *
              std::size_t(dims.x) +
          std::size_t(enemyTotemCell.x);
      require((c.native.cells[eBaseIdx].flags & 0x4000u) == 0u &&
                  c.native.cells[eBaseIdx].kind == 0u,
              "0x00490260 must clear dead wizard's totem pillar terrain tiles and blocked flag");
      require(c.native.wizards->effects.at(playerTotemIdx).active,
              "0x0049e170 must leave other living wizards' totems untouched");
    });
  }
}


void testGroup1SpellsAndWorldEffectsParity(const std::filesystem::path &install) {
  // (a) 0x00521580 Creature::EnterTornadoAirborneState + 0x00493010 sway phase advance:
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {75});
    auto live = encounter::createLive(prof, 1701);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto &troll = c.world.creatures[3];
      const m::Cell pos = troll.ai.position;
      troll.mode = 0u;
      troll.ai.pending = 1u;
      troll.ai.behavior = 3u;
      troll.ai.action = 10u;
      troll.ai.target = 2;
      troll.ai.engaged = 1u;
      troll.ai.marker = 1u;
      troll.blockDE3 = 1u;
      troll.block723 = 1u;
      troll.ai.readiness = 1u;
      c.maintenance[3].status8cd = 10u; // Active snare so advanceSecondaryStatuses keeps block723=1 until Tornado clears it
      c.execution[3].block962 = 1u;
      c.execution[3].block963 = 1u;
      c.execution[3].block722 = 1u;
      c.world.creatures[2].ai.incoming = 2u;

      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 75u; // Tornado
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = pos;
      ex.aim = pos;
      ex.radius = 2u;
      ex.damage = 5;
      ex.strength = 5;
      ex.remainingTicks = 80u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.appliedCount = 9u; // Past 9-tick 0x00492b40 spin-up -> 0x00492de0 fullVortex!
      ex.hopsRemaining = 0u; // sway phase 0 -> advances to 1
      ef.extended = std::move(ex);

      cs::NativeConsequences noopFx{};
      noopFx.damage = [](m::AutonomousCreature &, int, int, unsigned) {};
      noopFx.maintenance.health = [](m::AutonomousCreature &, int, int, bool) {};
      encounter::advanceExtendedWizardEffects(c, prof, commands, noopFx);
    });
    const auto &cAfter = live.continuation();
    const auto &troll = cAfter.world.creatures[3];
    const auto &exec = cAfter.execution[3];
    require(troll.ai.behavior == game::kPe32TornadoAirborneBehavior &&
                troll.ai.marker == 0u && troll.blockDE3 == 0u && troll.block723 == 0u &&
                exec.block962 == 0u && exec.block963 == 0u && exec.block722 == 0u &&
                troll.ai.readiness == 0u && troll.ai.engaged == 0u &&
                cAfter.world.creatures[2].ai.incoming == 1u,
            "0x00521580 must lift inner-vortex creature to beh=15, clear flags incl. block722/723, and decrement incoming");
    require(cAfter.native.wizards->effects.at(0).extended->hopsRemaining == 1u,
            "0x00493010 must advance Tornado vertical sway phase in fullVortex");
  }

  // (b) 0x00493e20 Ground-targeted Lightning vs Gooey Blob (EffectType 0x1a) counter:
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {33, 72});
    std::uint16_t fullBlockKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 16) {
        fullBlockKind = std::uint16_t(k);
        break;
      }
    }
    require(fullBlockKind != 0u, "expected full-height block for 0x00493e20 z+1 check");
    // (b1) Non-originalRules synthetic ET 21 tick draining active ET 26 (appliedCount=1) Gooey Blob at z+1.
    {
      auto live = encounter::createLive(prof, 1702);
      live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
        c.native.wizards->economy.originalRules = false;
        const auto dims = c.world.dimensions;
        const m::Cell groundBlock{std::clamp(c.world.creatures[0].ai.position.x + 2, 2, dims.x - 3),
                                  std::clamp(c.world.creatures[0].ai.position.y, 2, dims.y - 3), 1};
        const m::Cell blobCell{groundBlock.x, groundBlock.y, 2};
        c.native.cells[(std::size_t(1) * std::size_t(dims.y) + std::size_t(groundBlock.y)) *
                           std::size_t(dims.x) +
                       std::size_t(groundBlock.x)]
            .kind = fullBlockKind;
        for (int z = 2; z < dims.z; ++z) {
          auto &above = c.native.cells[(std::size_t(z) * std::size_t(dims.y) +
                                        std::size_t(groundBlock.y)) *
                                           std::size_t(dims.x) +
                                       std::size_t(groundBlock.x)];
          above.kind = 0u;
          above.occupant = 0xffffu;
        }
        ++c.native.cellEpoch;

        // Active ET 26 Gooey Blob at z=2 with remainingTicks = 200
        auto &blob = c.native.wizards->effects.at(0);
        blob.active = true;
        blob.generation = 1u;
        blob.spell = 33u;
        cs::NativeExtendedEffect bex;
        bex.kind = cs::NativeExtendedEffectKind::persistentZone;
        bex.source = 1u;
        bex.owner = 1u;
        bex.origin = blobCell;
        bex.aim = blobCell;
        bex.remainingTicks = 200u;
        bex.pulseInterval = 18u;
        bex.pulseCounter = 10u;
        bex.appliedCount = 1u; // active ET 26 GOOEY_BLOBNORM
        bex.trailCells = {blobCell};
        blob.extended = std::move(bex);

        // Ground-targeted Lightning (target == UINT32_MAX) striking full block at z=1
        auto &bolt = c.native.wizards->effects.at(1);
        bolt.active = true;
        bolt.generation = 1u;
        bolt.spell = 72u;
        cs::NativeExtendedEffect lex;
        lex.kind = cs::NativeExtendedEffectKind::lightning;
        lex.source = 0u;
        lex.owner = 0u;
        lex.target = UINT32_MAX;
        lex.origin = c.world.creatures[0].ai.position;
        lex.aim = groundBlock;
        lex.damage = 90;
        lex.pulseCounter = 0u;
        lex.remainingTicks = 4u;
        bolt.extended = std::move(lex);

        cs::NativeConsequences noopFx{};
        noopFx.damage = [](m::AutonomousCreature &, int, int, unsigned) {};
        noopFx.maintenance.health = [](m::AutonomousCreature &, int, int, bool) {};
        encounter::advanceExtendedWizardEffects(c, prof, commands, noopFx);
      });
      // Blob started at 200, decremented by 1 on its own tick -> 199, then Lightning hit -90 -> 109!
      const unsigned remAfterFirst = live.continuation().native.wizards->effects.at(0).extended->remainingTicks;
      require(remAfterFirst == 109u || remAfterFirst == 110u,
              "0x00493e20 ground Lightning on full block z=1 must subtract SPELL_72.Damage (90) from z=2 Gooey Blob");
    }
    // (b2) Authentic originalRules 0x00495459 -> 0x00493e20: ground Lightning cast drains
    //      active ET 26 Gooey Blob at z+1 immediately at ET 21 spawn.
    {
      auto origProf = prof;
      origProf.initial.native.wizards->economy.originalRules = true;
      auto live = encounter::createLive(origProf, 17021);
      m::Cell groundBlock{};
      live.mutate([&](cs::Continuation &c) {
        const auto dims = c.world.dimensions;
        groundBlock = m::Cell{std::clamp(c.world.creatures[0].ai.position.x + 2, 2, dims.x - 3),
                              std::clamp(c.world.creatures[0].ai.position.y, 2, dims.y - 3), 1};
        const m::Cell blobCell{groundBlock.x, groundBlock.y, 2};
        c.native.cells[(std::size_t(1) * std::size_t(dims.y) + std::size_t(groundBlock.y)) *
                           std::size_t(dims.x) +
                       std::size_t(groundBlock.x)]
            .kind = fullBlockKind;
        for (int z = 2; z < dims.z; ++z) {
          auto &above = c.native.cells[(std::size_t(z) * std::size_t(dims.y) +
                                        std::size_t(groundBlock.y)) *
                                           std::size_t(dims.x) +
                                       std::size_t(groundBlock.x)];
          above.kind = 0u;
          above.occupant = 0xffffu;
        }
        ++c.native.cellEpoch;
        auto &blob = c.native.wizards->effects.at(0);
        blob.active = true;
        blob.generation = 1u;
        blob.spell = 33u;
        cs::NativeExtendedEffect bex;
        bex.kind = cs::NativeExtendedEffectKind::persistentZone;
        bex.source = 1u;
        bex.owner = 1u;
        bex.origin = blobCell;
        bex.aim = blobCell;
        bex.remainingTicks = 200u;
        bex.pulseInterval = 18u;
        bex.pulseCounter = 10u;
        bex.appliedCount = 1u; // active ET 26 GOOEY_BLOBNORM
        bex.trailCells = {blobCell};
        blob.extended = std::move(bex);
      });
      ensureWizardReady(live, 0u);
      live.command(makeGroundCast(live, 0u, 72u, groundBlock));
      const unsigned remAtSpawn = live.continuation().native.wizards->effects.at(0).extended->remainingTicks;
      require(remAtSpawn == 110u,
              "originalRules 0x00495459->0x00493e20 ground Lightning spawn must subtract 90 from z=2 Gooey Blob");
    }
  }

  // (c) 0x00543f30 WorldObject::ConvertToFallingEffect3D + 0x0049a195 landing restoration:
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {38});
    std::uint16_t walkableFullKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
        walkableFullKind = std::uint16_t(k);
        break;
      }
    }
    require(walkableFullKind != 0u, "expected walkable full tile for falling WorldObject landing");
    auto live = encounter::createLive(prof, 1703);
    int colX = 0, colY = 0;
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      colX = std::clamp(c.world.creatures[0].ai.position.x + 3, 2, d.x - 3);
      colY = std::clamp(c.world.creatures[0].ai.position.y, 2, d.y - 3);
      c.native.cells[(std::size_t(0) * std::size_t(d.y) + std::size_t(colY)) * std::size_t(d.x) +
                     std::size_t(colX)]
          .kind = walkableFullKind;
      for (int z = 1; z < std::min(d.z, 6); ++z) {
        auto &cell = c.native.cells[(std::size_t(z) * std::size_t(d.y) + std::size_t(colY)) *
                                        std::size_t(d.x) +
                                    std::size_t(colX)];
        cell.kind = 0u;
        cell.occupant = 0xffffu;
      }
      cs::NativeWorldObject obj;
      obj.active = false;
      obj.id = 77u;
      obj.objectType = 50u;
      obj.category = cs::NativeWorldObjectKind::chest;
      obj.position = {colX, colY, 4};
      c.native.worldObjects.push_back(obj);

      game::Pe32WorldObjectFallSource src{};
      src.cell = {colX, colY, 4};
      src.objectTypeId = 50;
      src.payload6a = 77;
      const auto params = game::pe32ConvertWorldObjectToFallingEffect3D(src, true);
      require(params.spawned && params.startSubcell.z == 64, "0x00543f30 subcell Z must be 4*16=64");

      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 38u;
      ef.placement.active = true;
      ef.placement.units = {unsigned(params.startSubcell.x), unsigned(params.startSubcell.y),
                            unsigned(params.startSubcell.z)};
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.resolved = true;
      ex.radius = 1u;
      ex.hopsRemaining = params.effectType; // 0x3d (61)
      ex.damage = params.payload6a;         // WorldObject ID 77
      ex.strength = params.startSubcell.z;
      ex.origin = {colX, colY, 4};
      ex.aim = {colX, colY, 4};
      ex.pulseInterval = 1u;
      ex.remainingTicks = 128u;
      ef.extended = std::move(ex);
    });
    for (int t = 0; t < 20; ++t)
      live.step();
    bool restored = false;
    for (const auto &obj : live.continuation().native.worldObjects) {
      if (obj.id == 77u && obj.active && obj.position == m::Cell{colX, colY, 1})
        restored = true;
    }
    require(restored,
            "0x00543f30 EffectType 0x3d falling WorldObject must land and re-anchor at z=1");
  }

  // (d) 0x004937c0 StepUpOneZCell on Terror ground-cast & 0x004882b0 cell+8 bit 0x80 clear:
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {76});
    std::uint16_t walkableFullKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
        walkableFullKind = std::uint16_t(k);
        break;
      }
    }
    require(walkableFullKind != 0u, "expected walkable full tile for Terror StepUpOneZCell");
    auto live = encounter::createLive(prof, 1704);
    int colX = 0, colY = 0;
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      colX = std::clamp(w0.x + 2, 2, d.x - 3);
      colY = std::clamp(w0.y, 2, d.y - 3);
      const int midX = std::clamp(w0.x + 1, 1, d.x - 2);
      for (int x : {w0.x, midX, colX}) {
        c.native.cells[(std::size_t(0) * std::size_t(d.y) + std::size_t(colY)) * std::size_t(d.x) +
                       std::size_t(x)]
            .kind = walkableFullKind;
        for (int z = 1; z < d.z; ++z) {
          auto &cell = c.native.cells[(std::size_t(z) * std::size_t(d.y) + std::size_t(colY)) *
                                          std::size_t(d.x) +
                                      std::size_t(x)];
          cell.kind = 0u;
          cell.occupant = 0xffffu;
          cell.flags &= static_cast<std::uint16_t>(~0x4000u);
          if (x == colX)
            cell.links |= 0x80u;
        }
      }
      placeActorAt(c, prof, 0, {w0.x, colY, 1});
    });
    ensureWizardReady(live, 0);
    // Cast onto the walkable floor (z=0) so live ballistic ET 6 Terror impacts
    // colX, snaps to z=1 via SnapToNearestValidGroundCell25, and steps up to z=2.
    live.command(makeGroundCast(live, 0, 76, {colX, colY, 0}));
    stepUntilCastDeliveriesLand(live);
    bool steppedUpToZ2 = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 76u && ef.extended &&
          ef.extended->aim == m::Cell{colX, colY, 2}) {
        steppedUpToZ2 = true;
      }
    }
    const auto d = live.continuation().world.dimensions;
    const std::size_t z2Idx =
        (std::size_t(2) * std::size_t(d.y) + std::size_t(colY)) * std::size_t(d.x) +
        std::size_t(colX);
    const bool clearedBit80 = (live.continuation().native.cells[z2Idx].links & 0x80u) == 0u;
    require(steppedUpToZ2 && clearedBit80,
            "0x004937c0 + 0x004882b0 must step Terror ground-cast from snapped z=1 up to z=2 and clear cell+8 bit 0x80");
  }
}

void testPriority1ForcedMoveAndWaterlineParity(const std::filesystem::path &install) {
  // 0x00522970 Creature::ApplyTimedForcedMove wired into pulseTerrorZone:
  // - Spying Eye (species == 22 / 0x16) is immune to Terror forced-move.
  // - Already forced-moving creature (blockDE3 != 0) is ignored by Terror.
  // - Normal eligible creature (e.g. Brownie species 1) receives blockDE3=1,
  //   block963 > 0, and exec.routeRenewal=1 (+0x6ac, without corrupting ai.readiness +0x164).
  auto prof = makeTestProfile(install, {1, 22}, {{1, 1}, {22, 1}, {1, 1}}, {76});
  auto live = encounter::createLive(prof, 1711);
  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    const auto d = c.world.dimensions;
    const m::Cell targetCell{std::clamp(w0.x + 2, 1, d.x - 2), w0.y, w0.z};
    // Place enemy Brownie (slot 2), enemy Spying Eye (slot 3), and already-forced Brownie (slot 4)
    // right beside targetCell with bravery = 0 so Terror resist always triggers.
    for (unsigned slot : {2u, 3u, 4u}) {
      auto &cr = c.world.creatures.at(slot);
      cr.ai.position = {std::clamp(targetCell.x + int(slot - 2u), 1, d.x - 2), targetCell.y,
                        targetCell.z};
      cr.ai.bravery = 0;
      cr.ai.motion = 0u;
      cr.blockDE3 = (slot == 4u) ? 1u : 0u;
      c.execution[slot].block963 = (slot == 4u) ? 77u : 0u;
      c.maintenance[slot].status780 = 0u;
    }
    if (c.native.wizards && 76u < c.native.wizards->spells.size()) {
      c.native.wizards->spells[76].duration = 15;
    }
  });
  const auto aim = [&]() {
    const auto w0 = live.continuation().world.creatures[0].ai.position;
    const auto d = live.continuation().world.dimensions;
    return m::Cell{std::clamp(w0.x + 2, 1, d.x - 2), w0.y, w0.z};
  }();
  ensureWizardReady(live, 0);
  live.command(makeGroundCast(live, 0, 76, aim));
  stepUntilCastDeliveriesLand(live);
  bool sawSlot2Forced = false;
  // Exact PE32 Terror warmup is 15 ticks (0x0048e5ff) before pulsing 0x00522970,
  // which sets blockDE3=1, block963=duration, and exec.routeRenewal=1 (+0x6ac).
  for (int i = 0; i < 20; ++i) {
    const auto &cur = live.continuation();
    if (cur.world.creatures[2].blockDE3 == 1u && cur.execution[2].block963 > 0u &&
        cur.execution[2].routeRenewal == 1u && cur.world.creatures[2].ai.readiness == 0u) {
      sawSlot2Forced = true;
      break;
    }
    live.step();
  }

  const auto &c = live.continuation();
  // Slot 2: normal Brownie -> feared, blockDE3 == 1, block963 > 0, status780 > 0.
  const std::string slot2Msg =
      "0x00522970 Terror must set blockDE3=1 and timed countdown block963 on eligible creature (got de3=" +
      std::to_string(c.world.creatures[2].blockDE3) +
      " b963=" + std::to_string(c.execution[2].block963) +
      " s780=" + std::to_string(c.maintenance[2].status780) +
      " type=" + std::to_string(c.world.creatures[2].ai.type) +
      " owner=" + std::to_string(c.world.creatures[2].ai.owner) +
      " pos=" + std::to_string(c.world.creatures[2].ai.position.x) + "," +
      std::to_string(c.world.creatures[2].ai.position.y) + "," +
      std::to_string(c.world.creatures[2].ai.position.z) + ")";
  require(sawSlot2Forced, slot2Msg.c_str());
  // Slot 3: Spying Eye (species 22) -> immune, no forced move or fear status.
  require(c.world.creatures[3].ai.type == 22u && c.world.creatures[3].blockDE3 == 0u &&
              c.execution[3].block963 == 0u && c.maintenance[3].status780 == 0u,
          "0x00522970 Terror must reject Spying Eye (species 22 / 0x16)");
  // Slot 4: already blockDE3 == 1 -> rejected without overwriting block963 or status780.
  require(c.world.creatures[4].blockDE3 == 1u && c.execution[4].block963 == 77u &&
              c.maintenance[4].status780 == 0u,
          "0x00522970 Terror must skip creatures already under forced-move (+0xde3 != 0)");
}

void testSlice1ATotemOfLifePoisonCureParity(const std::filesystem::path &install) {
  // Exact Chaos.exe 0x004912d0 (Totem of Life) + 0x00498b73..0x00498be7 (ET 42 / 0x2a):
  // 1) Does not draw SIM PRNG when target is not poisoned (status114 == 0) and leaves status8d5 intact.
  // 2) When wounded (health < maxHealth) and poisoned (status114 > 0), draws SIM PRNG and cures
  //    strictly when roll > threshold, never clearing status8d5 (0x00516150 clears +0x114 only).
  // 3) GAP-512B-03 (0x004913ef): Full-HP poisoned allies (health >= maxHealth) are skipped completely.
  auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {69});
  auto clearAirBox = [](cs::Continuation &c, m::Cell a, m::Cell b) {
    const auto dims = c.world.dimensions;
    const int minX = std::max(0, std::min(a.x, b.x) - 1);
    const int maxX = std::min(dims.x - 1, std::max(a.x, b.x) + 1);
    const int minY = std::max(0, std::min(a.y, b.y) - 1);
    const int maxY = std::min(dims.y - 1, std::max(a.y, b.y) + 1);
    const int minZ = std::max(1, std::min(a.z, b.z));
    for (int z = minZ; z < dims.z; ++z) {
      for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                  std::size_t(dims.x) +
              std::size_t(x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
          }
        }
      }
    }
    ++c.native.cellEpoch;
  };
  auto plantTotemOfLifeNear = [&](cs::Continuation &c, m::Cell allyPos) {
    const auto dims = c.world.dimensions;
    const m::Cell totemCell{std::clamp(allyPos.x + 2, 2, dims.x - 3), allyPos.y, allyPos.z};
    clearAirBox(c, allyPos, totemCell);
    auto &ef = c.native.wizards->effects.at(0);
    ef = cs::NativeWizardEffect{};
    ef.active = true;
    ef.generation = 1u;
    ef.spell = 69u;
    cs::NativeExtendedEffect ex{};
    ex.kind = cs::NativeExtendedEffectKind::totem;
    ex.owner = 0u;
    ex.source = 0u;
    ex.origin = totemCell;
    ex.aim = totemCell;
    ex.damage = 12;
    ex.radius = 6u;
    ex.remainingTicks = 200u;
    ex.pulseInterval = 50u;
    ex.pulseCounter = 0u;
    ef.extended = ex;
  };

  // Case A: wounded ally with status114 == 0 -> heals ally, preserves status8d5.
  auto live = encounter::createLive(prof, 1801);
  live.mutate([&](cs::Continuation &c) {
    c.native.wizards->economy.originalRules = true;
    auto &ally = c.world.creatures.at(2);
    require(ally.ai.owner == 0, "expected guard slot 2 to belong to owner 0");
    ally.ai.health = std::max(1u, ally.ai.maximumHealth / 2u);
    auto &maint = c.maintenance.at(ally.ai.slot);
    maint.status114 = 0u;
    maint.status118 = c.native.tick + 100u;
    maint.status8d5 = 25u;
    maint.status8d9 = c.native.tick + 100u;
    plantTotemOfLifeNear(c, ally.ai.position);
  });

  const unsigned hpBeforeA = live.continuation().world.creatures.at(2).ai.health;
  live.step();
  require(live.continuation().world.creatures.at(2).ai.health > hpBeforeA,
          "Totem of Life must heal wounded ally under originalRules");
  require(live.continuation().maintenance.at(2).status8d5 == 25u,
          "ET 42 (0x00516150) must NOT clear non-poison status8d5 under originalRules");

  // Case B: Wounded poisoned ally (health < maxHealth, status114 > 0) across deterministic pulses
  // verifies probabilistic cure (strictly roll > threshold) rather than unconditional wipe.
  int resistHits = 0;
  int cureHits = 0;
  for (int seed = 1810; seed < 1850; ++seed) {
    auto trial = encounter::createLive(prof, seed);
    trial.mutate([&](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      auto &ally = c.world.creatures.at(2);
      ally.ai.health = std::max(1u, ally.ai.maximumHealth - 5u);
      auto &maint = c.maintenance.at(ally.ai.slot);
      maint.status114 = 30u;
      maint.status118 = c.native.tick + 100u;
      maint.status8d5 = 17u;
      maint.status8d9 = c.native.tick + 100u;
      plantTotemOfLifeNear(c, ally.ai.position);
    });
    trial.step();
    require(trial.continuation().maintenance.at(2).status8d5 == 17u,
            "ET 42 must preserve status8d5 when evaluating poisoned ally");
    if (trial.continuation().maintenance.at(2).status114 == 0u)
      ++cureHits;
    else
      ++resistHits;
  }
  require(cureHits > 0 && resistHits > 0,
          "ET 42 Totem of Life poison cure must be probabilistic (roll > threshold), not unconditional");

  // Case C (GAP-512B-03 / 0x004913ef): Full-HP poisoned ally (health == maxHealth) must be skipped.
  auto fullHpTrial = encounter::createLive(prof, 1825);
  fullHpTrial.mutate([&](cs::Continuation &c) {
    c.native.wizards->economy.originalRules = true;
    auto &ally = c.world.creatures.at(2);
    ally.ai.health = ally.ai.maximumHealth;
    auto &maint = c.maintenance.at(ally.ai.slot);
    maint.status114 = 30u;
    maint.status118 = c.native.tick + 100u;
    plantTotemOfLifeNear(c, ally.ai.position);
  });
  fullHpTrial.step();
  require(fullHpTrial.continuation().maintenance.at(2).status114 == 30u,
          "GAP-512B-03 (0x004913ef): Totem of Life must skip full-HP poisoned allies");
}

// 21. Coverage-driven blind-spot suite: untested artifact dispatches (food, manaSprite,
//     holyWater, summoningStatue, shiftingSands, syrinxPipes conversion success).
void testZeroHitArtifactDispatchesAndConversion(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 11}, {{1, 1}, {11, 1}}, {});
  auto live = encounter::createLive(prof, 1720);
  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    placeActorAt(c, prof, 2, {w0.x + 2, w0.y, w0.z}); // Enemy Brownie (non-undead)
    placeActorAt(c, prof, 3, {w0.x + 2, w0.y + 1, w0.z}); // Enemy Skeleton (undead)
    for (unsigned slot : {1u, 2u, 3u})
      c.world.creatures[slot].block723 = 1;
    // Wound wizard 0 so food heals cleanly
    c.world.creatures[0].ai.health = std::max(1u, c.world.creatures[0].ai.maximumHealth / 2u);
    auto &inv = c.world.creatures[0].inventory;
    for (auto &it : inv)
      it = {};
    auto put = [&](unsigned idx, unsigned kind, unsigned count, unsigned mag) {
      inv[idx].available = 1;
      inv[idx].kind = kind;
      inv[idx].count = count;
      inv[idx].magnitude = mag;
    };
    put(0, 0u, 1u, 35u);  // Meat (food)
    put(1, 19u, 1u, 40u); // Mana Sprite (manaSprite)
    put(2, 18u, 1u, 0u);  // Holy Water (holyWater)
    put(3, 28u, 1u, 0u);  // Summon Brownie statue (summoningStatue)
    put(4, 9u, 1u, 0u);   // Shifting Sands (shiftingSands)
    put(5, 27u, 12u, 0u); // Syrinx Pipes (syrinxPipes, multi-charge for conversion hit)
  });

  // 1. Food (object 0 Meat): spawns Effect 38 EAT_FOOD and heals over bites.
  // Hold combat during the 40-tick eating check so Wizard 0 does not brawl with
  // the undead Skeleton (which now survives longer under PE32 living-vs-undead /3).
  live.mutate([](cs::Continuation &c) {
    c.world.creatures[0].block723 = 1;
    c.world.relation[0][1] = 1;
    c.world.relation[1][0] = 1;
  });
  const unsigned hpBefore = live.continuation().world.creatures[0].ai.health;
  require(encounter::activateInventoryArtifact(live, prof, 0u, 0u),
          "activateInventoryArtifact failed on food (Meat)");
  for (int i = 0; i < 40; ++i)
    live.step();
  require(live.continuation().world.creatures[0].ai.health > hpBefore,
          "food dispatch did not heal wounded wizard");
  live.mutate([](cs::Continuation &c) {
    c.world.creatures[0].block723 = 0;
    c.world.relation[0][1] = 0;
    c.world.relation[1][0] = 0;
  });

  // 2. Mana Sprite (object 19): lower mana below cap first so grant is observable
  live.mutate([](cs::Continuation &c) {
    if (c.native.wizards)
      c.native.wizards->admission.resource[0] = 10u * 256u;
  });
  const unsigned manaBefore = live.continuation().native.wizards->admission.resource[0];
  require(encounter::activateInventoryArtifact(live, prof, 0u, 1u),
          "activateInventoryArtifact failed on manaSprite (19)");
  require(live.continuation().native.wizards->admission.resource[0] > manaBefore,
          "manaSprite dispatch did not grant owner mana");
  // 2b. World Mana Sprite pickup (Chaos.exe 0x00468597): stores object 19 in wizard
  // inventory for on-demand click activation rather than wasting mana at full cap,
  // emits 3D sound 1025 (0x401), and does NOT spawn a floating wizardPickup icon.
  {
    const auto wPos = live.continuation().world.creatures[0].ai.position;
    live.mutate([&](cs::Continuation &c) {
      if (c.native.wizards)
        c.native.wizards->admission.resource[0] =
            c.native.wizards->controllers[0].maximumMana * 256u;
      cs::NativeWorldObject ms{};
      ms.active = true;
      ms.objectType = 19u;
      ms.category = cs::NativeWorldObjectKind::manaArtifact;
      ms.position = wPos;
      ms.magnitude = 30u;
      encounter::addWorldObject(c, ms);
      encounter::recordCreaturePickupAnchor(c, 0u, wPos, true);
    });
    const auto cuesBefore = encounter::simulationCues(live.continuation()).size();
    live.step();
    const auto &afterMs = live.continuation();
    bool hasInvManaSprite = false;
    for (const auto &sl : afterMs.world.creatures[0].inventory) {
      if (sl.available && sl.kind == 19u && sl.count > 0u) {
        hasInvManaSprite = true;
        break;
      }
    }
    require(hasInvManaSprite,
            "0x00468597: world Mana Sprite pickup must store object 19 in wizard inventory");
    bool played1025 = false;
    const auto cuesAfter = encounter::simulationCues(afterMs);
    for (std::size_t ci = cuesBefore; ci < cuesAfter.size(); ++ci) {
      if (cuesAfter[ci].kind == encounter::SimulationCueKind::artifactAudio &&
          cuesAfter[ci].spellOrCueId == 1025u) {
        played1025 = true;
        break;
      }
    }
    require(played1025,
            "0x004685cb: world Mana Sprite pickup must emit sound cue 1025 (0x401)");
    for (const auto &pk : encounter::activeArtifactPickups(afterMs)) {
      require(!(pk.kind == encounter::ArtifactPickupKind::wizardPickup && pk.objectType == 19u),
              "0x004685dc: world Mana Sprite pickup must play in-place ANI_37, not wizardPickup");
    }
  }

  // 3. Holy Water (object 18): re-anchor enemy undead Skeleton & living Brownie nearby
  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    placeActorAt(c, prof, 2, {w0.x + 2, w0.y, w0.z});
    placeActorAt(c, prof, 3, {w0.x + 2, w0.y + 1, w0.z});
    c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
    c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
  });
  const unsigned brownieHpBefore = live.continuation().world.creatures[2].ai.health;
  const unsigned skelHpBefore = live.continuation().world.creatures[3].ai.health;
  require(encounter::activateInventoryArtifact(live, prof, 0u, 2u),
          "activateInventoryArtifact failed on holyWater (18)");
  if (live.continuation().native.wizards &&
      live.continuation().native.wizards->economy.originalRules) {
    require(!live.continuation().native.wizards->holyWaterNodes.empty(),
            "holyWater (originalRules) did not schedule SPELL_38 BlastWave Bury nodes");
    // Step through BlastWave propagation + 17-tick Bury animation; Skeleton (undead)
    // must be buried (block723 != 0 or dead) while living non-undead Brownie is spared.
    bool skelBuried = false;
    for (int t = 0; t < 28; ++t) {
      live.step();
      const auto &sk = live.continuation().world.creatures[3];
      if (sk.block723 != 0u || !sk.ai.active || sk.ai.health < skelHpBefore)
        skelBuried = true;
    }
    require(skelBuried, "holyWater BlastWave did not bury nearby undead Skeleton");
  } else {
    require(live.continuation().world.creatures[3].ai.health < skelHpBefore,
            "holyWater did not damage nearby undead Skeleton");
  }
  require(live.continuation().world.creatures[2].ai.health == brownieHpBefore &&
              live.continuation().world.creatures[2].block723 == 0u,
          "holyWater must not damage or bury living non-undead Brownie");

  // 4. Summoning Statue (object 28 -> Brownie)
  const unsigned summonsBefore = live.continuation().native.wizards->summons;
  require(encounter::activateInventoryArtifact(live, prof, 0u, 3u),
          "activateInventoryArtifact failed on summoningStatue (28)");
  require(live.continuation().native.wizards->summons > summonsBefore,
          "summoningStatue did not summon creature");

  // 5. Syrinx Pipes (object 27): charm enemy Brownie (slot 2) before shifting away
  const unsigned subBefore = live.continuation().native.wizards->subversions;
  bool charmed = false;
  for (int attempt = 0; attempt < 12; ++attempt) {
    if (!encounter::activateInventoryArtifact(live, prof, 0u, 5u))
      break;
    if (live.continuation().world.creatures[2].ai.owner == 0) {
      charmed = true;
      break;
    }
  }
  require(charmed && live.continuation().native.wizards->subversions > subBefore,
          "syrinxPipes did not convert enemy Brownie and increment subversions");

  // 6. Shifting Sands (object 9): random teleport within radius
  require(encounter::activateInventoryArtifact(live, prof, 0u, 4u),
          "activateInventoryArtifact failed on shiftingSands (9)");
}

// 21. Coverage-driven blind-spot suite: Totem of Fear (91), Lorelei (92), Lure (50),
//     sticky hazard trail spreading & Gooey Blob unlink (33, 35), and Scythian Bow
//     ballistic/linear arc parity (78).
void testZeroHitTotemsHazardsLureAndScythianArc(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 3}, {{3, 0}, {1, 1}, {1, 1}},
                              {33, 35, 50, 76, 78, 91, 92});
  auto live = encounter::createLive(prof, 1721);
  live.mutate([&](cs::Continuation &c) {
    const auto w0 = c.world.creatures[0].ai.position;
    placeActorAt(c, prof, 2, {w0.x + 2, w0.y, w0.z}); // Ally Hero (slot 2)
    placeActorAt(c, prof, 3, {w0.x + 4, w0.y, w0.z}); // Enemy Brownie near (slot 3)
    placeActorAt(c, prof, 4, {w0.x + 8, w0.y, w0.z}); // Enemy Brownie mid-range (slot 4)
    c.world.creatures[1].block723 = 1;
    c.world.creatures[3].ai.bravery = 0;
    c.world.creatures[4].ai.bravery = 0;
    c.world.creatures[3].ai.visible[0] = 30;
    c.world.creatures[4].ai.visible[0] = 30;
  });

  // (a) Cast SPELL_91 (Totem of Fear) and SPELL_92 (Lorelei) and step through pulses
  const auto w0 = live.continuation().world.creatures[0].ai.position;
  const auto dims = live.continuation().world.dimensions;
  const m::Cell nearAim{std::clamp(w0.x + 3, 1, dims.x - 2), w0.y, w0.z};
  ensureWizardReady(live, 0);
  live.command(makeGroundCast(live, 0, 91, nearAim));
  stepUntilCastDeliveriesLand(live);
  ensureWizardReady(live, 0);
  live.command(makeGroundCast(live, 0, 92, {std::clamp(w0.x + 3, 1, dims.x - 2),
                                            std::clamp(w0.y + 1, 1, dims.y - 2), w0.z}));
  stepUntilCastDeliveriesLand(live);
  for (int i = 0; i < 24; ++i)
    live.step();

  // (b) Cast SPELL_50 (Lure) onto enemy Brownie (slot 4)
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 50, 4));
  stepUntilCastDeliveriesLand(live);
  for (int i = 0; i < 8; ++i)
    live.step();

  // (c) Cast SPELL_33 (Gooey Blob) and SPELL_35 (Tangle Vine), let them spread and expire (unlinkGooeyActionObject)
  ensureWizardReady(live, 0);
  live.command(makeGroundCast(live, 0, 33, {std::clamp(w0.x + 2, 1, dims.x - 2),
                                            std::clamp(w0.y + 2, 1, dims.y - 2), w0.z}));
  stepUntilCastDeliveriesLand(live);
  ensureWizardReady(live, 0);
  live.command(makeGroundCast(live, 0, 35, {std::clamp(w0.x + 4, 1, dims.x - 2),
                                            std::clamp(w0.y + 2, 1, dims.y - 2), w0.z}));
  stepUntilCastDeliveriesLand(live);
  // Shorten gooey/vine remaining ticks so both trail spread pulses and expiry unlink run quickly
  live.mutate([](cs::Continuation &c) {
    if (!c.native.wizards)
      return;
    for (auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.extended && (ef.spell == 33u || ef.spell == 35u)) {
        ef.extended->pulseInterval = 2u;
        ef.extended->pulseCounter = 1u;
        ef.extended->remainingTicks = 12u;
      }
    }
  });
  for (int i = 0; i < 18; ++i)
    live.step();

  // (d) Equip SPELL_78 (Scythian Bow) on Hero (slot 2) and exercise both ballistic (<144) and linear (>=144) clear-shot arcs
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 78, 2));
  stepUntilCastDeliveriesLand(live);
  live.mutate([&](cs::Continuation &c) {
    c.execution[2].rangedDeadline = 0;
    const auto hPos = c.world.creatures[2].ai.position;
    placeActorAt(c, prof, 3, {hPos.x + 3, hPos.y, hPos.z}); // ~96 fine (<144 -> ballistic arc)
    placeActorAt(c, prof, 4, {hPos.x + 6, hPos.y, hPos.z}); // ~192 fine (>=144 -> linear arc)
    c.world.creatures[3].ai.visible[0] = 30;
    c.world.creatures[4].ai.visible[0] = 30;
    c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
    c.world.creatures[4].ai.health = c.world.creatures[4].ai.maximumHealth;
  });
  bool firedBowArrow = false;
  for (int i = 0; i < 40; ++i) {
    live.step();
    for (const auto &pr : live.continuation().native.projectiles) {
      if (pr.active && pr.spell == 98u)
        firedBowArrow = true;
    }
  }
  require(firedBowArrow, "Scythian Bow did not fire SPELL_98 arrow through ballisticArc-aware clearShot");
}

void testStage1DeferredLiveEncounterWiring(const std::filesystem::path &install) {
  // 1. Spells 101 & 102 cataloged (0x0057b710) and LOF_PARTICLE self-cast returns 30u (0x0057c0da).
  require(cs::classifyWizardSpell(101u) == cs::NativeSpellCategory::enemyDebuff,
          "Spell 101 must be classified as enemyDebuff");
  require(cs::classifyWizardSpell(102u) == cs::NativeSpellCategory::projectile,
          "Spell 102 must be classified as projectile");
  require(cs::pe32SpellCastDeliveryType(85u, 0u, 0u) == 30u,
          "LOF_PARTICLE spell 85 self-cast must keep Effect 30 delivery per 0x0057c0da");

  auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {21, 1}}, {60, 69, 79, 58, 33});
  auto live = encounter::createLive(prof, 2401);

  // 2. 0x0057c730 guards: Unsummon (60) rejects enemy target at command ingress,
  //    accepts distant same-owner ally (unlimited range), and blocked-allied-wizard
  //    rejects Cure (41) on blocked wizard under originalRules.
  live.mutate([&](cs::Continuation &c) {
    c.native.wizards->economy.originalRules = true;
    const auto &wiz = c.world.creatures.at(0);
    placeActorAt(c, prof, 3, {wiz.ai.position.x + 2, wiz.ai.position.y, wiz.ai.position.z});
  });
  ensureWizardReady(live, 0);
  bool refusedEnemyUnsummon = false;
  try {
    live.command(makeActorCast(live, 0, 60, 3)); // enemy Troll
  } catch (const std::exception &) {
    refusedEnemyUnsummon = true;
  }
  require(refusedEnemyUnsummon,
          "Unsummon (60) targeting enemy creature must be refused");

  // 2b. 0x004e1db0 ballistic throw-arc clearance: clear open tile succeeds, tall solid wall blocks.
  live.mutate([&](cs::Continuation &c) {
    const auto dims = c.world.dimensions;
    const auto wp = c.world.creatures.at(0).ai.position;
    const m::Cell dst{std::clamp(wp.x + 4, 2, dims.x - 3), wp.y, std::max(1, wp.z)};
    cs::NativeCreatureGeometry geom(c, prof.native);
    for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
      auto &cr = c.world.creatures[s];
      if (cr.ai.active && cr.ai.position.y == wp.y &&
          cr.ai.position.x >= std::min(wp.x, dst.x) &&
          cr.ai.position.x <= std::max(wp.x, dst.x)) {
        geom.reserve(cr, cr.ai.position, false);
        cr.ai.active = false;
        cr.ai.health = 0u;
      }
    }
    for (int x = std::min(wp.x, dst.x); x <= std::max(wp.x, dst.x); ++x) {
      for (int z = 1; z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(wp.y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx < c.native.cells.size()) {
          c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
          if (x != wp.x) {
            c.native.cells[idx].flags &= std::uint16_t(~0x3u);
            c.native.cells[idx].occupant = 0xffffu;
          }
          c.native.cells[idx].kind = (z == wp.z) ? 1u : 0u;
        }
      }
    }
    require(encounter::hasClearBallisticThrowArc(c, prof, 0u, dst, 58u),
            "0x004e1db0 ballistic throw arc must succeed over clear open terrain");
    // Erect a full-height solid wall at midpoint x = wp.x + 2 blocking every Z layer.
    const int wallX = std::clamp(wp.x + 2, 1, dims.x - 2);
    for (int z = 0; z < dims.z; ++z) {
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(wp.y)) *
              std::size_t(dims.x) +
          std::size_t(wallX);
      if (idx < c.native.cells.size())
        c.native.cells[idx].flags |= 0x4000u;
    }
    require(!encounter::hasClearBallisticThrowArc(c, prof, 0u, dst, 58u),
            "0x004e1db0 ballistic throw arc must fail through full-height solid wall");
  });

  // 3. 0x004906f0 totem validation (creature-occupied base rejects + refunds mana) &
  //    0x0048fdd0 valid totem placement cancels overlapping Fire (58) / Gooey Blob (33).
  live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
    c.native.wizards->economy.originalRules = true;
    auto fx = encounter::consequences(prof)(c);
    fx.bindCommands(commands);
    const auto dims = c.world.dimensions;
    const auto &ally = c.world.creatures.at(2);
    const m::Cell occ = ally.ai.position;
    c.native.wizards->admission.resource.at(0) = 500u * 256u;
    const unsigned manaBefore = c.native.wizards->admission.resource.at(0);
    // Direct Totem of Life (69) creation on ally-occupied cell -> rejected & refunded.
    mnm::reconstruction::casting::CastEffectDescriptor d{};
    d[3] = unsigned(occ.x * 32 + 16);
    d[4] = unsigned(occ.y * 32 + 16);
    d[5] = unsigned(occ.z * 16 + 8);
    d[6] = 0u;
    d[7] = UINT32_MAX;
    d[8] = 69u;
    auto &ef0 = c.native.wizards->effects.at(0);
    ef0 = {};
    ef0.active = true;
    ef0.generation = 1u;
    ef0.spell = 69u;
    cs::NativeExtendedEffect ex0{};
    ex0.kind = cs::NativeExtendedEffectKind::totem;
    ex0.owner = 0u;
    ex0.source = 0u;
    ex0.origin = occ;
    ex0.aim = occ;
    ex0.remainingTicks = 200u;
    ex0.pulseInterval = 10u;
    ef0.extended = ex0;
    const bool okOcc = encounter::spell_detail::validateTotemPlacementAndClearHazards(
        c, prof, *c.native.wizards, ef0);
    require(!okOcc, "0x004906f0 must reject Totem of Life on creature-occupied cell");
    require(c.native.wizards->admission.resource.at(0) > manaBefore,
            "0x004906f0 rejection must refund wizard mana");

    // Pick a clear open cell with full 8-cell headroom (air at z..z+8 above walkable solid
    // floor at z-1 per 0x004f4330 / 0x004915d0) and plant an overlapping Fire (58) effect.
    std::uint16_t walkableFloorKind = 1u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
        walkableFloorKind = static_cast<std::uint16_t>(k);
        break;
      }
    }
    m::Cell openCell{std::clamp(occ.x + 3, 2, dims.x - 3),
                     std::clamp(occ.y + 3, 2, dims.y - 3),
                     std::max(1, occ.z)};
    const std::size_t floorIdx =
        (std::size_t(openCell.z - 1) * std::size_t(dims.y) + std::size_t(openCell.y)) *
            std::size_t(dims.x) +
        std::size_t(openCell.x);
    if (floorIdx < c.native.cells.size()) {
      c.native.cells[floorIdx].flags &= std::uint16_t(~0x4000u);
      c.native.cells[floorIdx].kind = walkableFloorKind;
    }
    for (int z = openCell.z; z < std::min(dims.z, openCell.z + 9); ++z) {
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(openCell.y)) *
              std::size_t(dims.x) +
          std::size_t(openCell.x);
      if (idx < c.native.cells.size()) {
        c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
        c.native.cells[idx].kind = 0u;
      }
    }
    ++c.native.cellEpoch;
    auto &fireEf = c.native.wizards->effects.at(1);
    fireEf = {};
    fireEf.active = true;
    fireEf.generation = 1u;
    fireEf.spell = 58u;
    cs::NativeExtendedEffect fex{};
    fex.kind = cs::NativeExtendedEffectKind::persistentZone;
    fex.owner = 1u;
    fex.source = 1u;
    fex.origin = openCell;
    fex.aim = openCell;
    fex.remainingTicks = 100u;
    fex.pulseInterval = 10u;
    fireEf.extended = fex;

    ef0.extended->aim = openCell;
    const bool okOpen = encounter::spell_detail::validateTotemPlacementAndClearHazards(
        c, prof, *c.native.wizards, ef0);
    require(okOpen, "0x004906f0 must accept Totem of Life on clear 8-cell headroom cell");
    require(!fireEf.active,
            "0x0048fdd0 valid totem placement must cancel overlapping Fire (58) effect");

    // 4. 0x0050e7a0 / 0x0050f090 / 0x00570a90 / 0x005705e0 / 0x00570bd0 live actionAudio cue emission.
    const std::size_t cuesBefore = encounter::simulationCues(c).size();
    fx.callbacks.effect(c.world.creatures.at(2), 0x36u, occ); // Redcap cap-dip (54)
    fx.callbacks.cue(c.world.creatures.at(2), m::ActionCue::interaction, 0u); // Taunt (auxArg 1)
    fx.callbacks.cue(c.world.creatures.at(2), m::ActionCue::idle, 0u);        // Idle (auxArg 4)
    fx.callbacks.cue(c.world.creatures.at(2), m::ActionCue::remove, 0u);      // Remove (auxArg 5)
    const auto &cuesAfter = encounter::simulationCues(c);
    require(cuesAfter.size() >= cuesBefore + 4u,
            "combat.cpp callbacks.effect and callbacks.cue must emit actionAudio SimulationCues");
    const auto &c1 = cuesAfter[cuesAfter.size() - 4u];
    const auto &c2 = cuesAfter[cuesAfter.size() - 3u];
    const auto &c3 = cuesAfter[cuesAfter.size() - 2u];
    const auto &c4 = cuesAfter[cuesAfter.size() - 1u];
    require(c1.kind == encounter::SimulationCueKind::actionAudio &&
            c1.spellOrCueId == 0x36u && c1.auxArg == 0u,
            "callbacks.effect must emit direct actionAudio cue id 0x36");
    require(c2.kind == encounter::SimulationCueKind::actionAudio &&
            c2.auxArg == 1u && c2.spellOrCueId == unsigned(c.world.creatures.at(2).ai.type),
            "callbacks.cue(interaction) must emit species taunt actionAudio cue");
    require(c3.kind == encounter::SimulationCueKind::actionAudio &&
            c3.auxArg == 4u && c3.spellOrCueId == unsigned(c.world.creatures.at(2).ai.type),
            "0x0050f090 G6: callbacks.cue(idle) must emit species idle actionAudio cue (auxArg 4)");
    require(c4.kind == encounter::SimulationCueKind::actionAudio &&
            c4.auxArg == 5u && c4.spellOrCueId == unsigned(c.world.creatures.at(2).ai.type),
            "0x0050f090 G6: callbacks.cue(remove) must emit species remove actionAudio cue (auxArg 5)");
  });
}

// 24. Stage-2 1-2 KB Guard-Gap Parity Fixes (GAP-1K-01..GAP-1K-07)
void testStage2GuardGaps1k2kParity(const std::filesystem::path &install) {
  // GAP-1K-04 (0x0051f715): actor_lifecycle::cleanup must invoke 0x50eb60(0) on the engaged
  // TARGET creature ([actor+0x64c] for action 10, [actor+0x6a8] for action 20), NOT on actor.
  {
    struct MockMem {
      std::unordered_map<std::uint32_t, std::uint32_t> mem32;
      std::unordered_map<std::uint32_t, std::uint8_t> mem8;
      std::vector<std::tuple<std::uint32_t, std::uint32_t, std::vector<std::uint32_t>>> calls;
      std::uint32_t get32(std::uint32_t a) const {
        auto it = mem32.find(a);
        return it == mem32.end() ? 0u : it->second;
      }
      std::uint8_t get8(std::uint32_t a) const {
        auto it = mem8.find(a);
        return it == mem8.end() ? 0u : it->second;
      }
      void set32(std::uint32_t a, std::uint32_t v) { mem32[a] = v; }
      std::uint32_t invoke(std::uint32_t fn, std::uint32_t self,
                           std::initializer_list<std::uint32_t> args) {
        calls.emplace_back(fn, self, std::vector<std::uint32_t>(args));
        return 0u;
      }
    };
    const std::uint32_t base = 0x100000u;
    const std::uint32_t stride = mnm::reconstruction::actor_lifecycle::Stride;
    for (const std::uint32_t action : {10u, 20u}) {
      MockMem m;
      m.set32(0x6def58u, base);
      m.set32(0x6def5cu, 4u);
      m.set32(0x6df180u, 0u);
      m.set32(0x6898dcu, 0u);
      const std::uint32_t actor = base + 1u * stride;
      const std::uint32_t expectedTarget = base + 2u * stride;
      m.set32(actor + 0x0u, 1u);
      m.set32(actor + 0xac, 0x200000u);
      m.set32(0x200000u, 1u); // non-wizard species
      m.set32(actor + 0x664u, 1u);
      m.set32(actor + 0x5fcu, action);
      m.set32(actor + (action == 10u ? 0x64cu : 0x6a8u), 2u);
      mnm::reconstruction::actor_lifecycle::cleanup(m, actor, 1u);
      bool sawTargetDisengage = false;
      for (const auto &[fn, self, args] : m.calls) {
        if (fn == 0x50eb60u) {
          require(self == expectedTarget && args.size() == 1u && args[0] == 0u,
                  "0x0051f715 cleanup must call 0x50eb60(0) on engaged target, not actor");
          sawTargetDisengage = true;
        }
      }
      require(sawTargetDisengage && m.get32(actor + 0x664u) == 0u,
              "0x0051f715 cleanup did not disengage engaged target and clear +0x664");
    }
  }

  // GAP-1K-01 (0x00507971 & 0x00507941): death mana bounty goes to KILLER's wizard,
  // and non-illusion wizard death cascades lethal kills to all owned minions.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {1, 0}, {21, 1}}, {});
    auto live = encounter::createLive(prof, 2401);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto &ws = *c.native.wizards;
      ws.admission.resource.at(0) = 50u * 256u; // victim's wizard (owner 0)
      ws.admission.resource.at(1) = 50u * 256u; // killer's wizard (owner 1)
      const unsigned w0Before = ws.admission.resource.at(0);
      const unsigned w1Before = ws.admission.resource.at(1);
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      // Owner 1 kills Owner 0's Brownie (slot 2): mana bounty must go to Owner 1's wizard!
      fx.damage(c.world.creatures.at(2), 500, /*sourceOwner=*/1, /*sourceSlot=*/4u);
      require(c.world.creatures.at(2).ai.health == 0u, "Brownie should die");
      require(ws.admission.resource.at(0) == w0Before,
              "GAP-1K-01: victim's wizard must NOT receive kill mana bounty");
      require(ws.admission.resource.at(1) > w1Before,
              "GAP-1K-01: killer's wizard must receive kill mana bounty");

      // Exact Chaos.exe 0x00507786: non-illusion wizard death cascade-kills owned minions
      // in Quick Battle / Multiplayer (0x00689920 == 1 || 2, non-empty quickBattleRuntimes),
      // while Campaign mode (0x00689920 == 0) skips the army sweep.
      require(c.world.creatures.at(3).ai.active && c.world.creatures.at(3).ai.health > 0u,
              "second Brownie should be alive before wizard death");
      ws.quickBattleRuntimes.emplace_back();
      fx.damage(c.world.creatures.at(0), 5000, /*sourceOwner=*/1, /*sourceSlot=*/1u);
      require(c.world.creatures.at(0).ai.health == 0u, "Owner 0 wizard should die");
      require(c.world.creatures.at(3).ai.health == 0u,
              "GAP-1K-01 (0x00507941): non-illusion wizard death must cascade-kill owned minions in QB/MP");
    });
    // Also verify Campaign mode (empty quickBattleRuntimes, 0x00689920 == 0): minions survive!
    auto liveCamp = encounter::createLive(prof, 24011);
    liveCamp.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      require(c.native.wizards->quickBattleRuntimes.empty(), "expected campaign mode");
      fx.damage(c.world.creatures.at(0), 5000, /*sourceOwner=*/1, /*sourceSlot=*/1u);
      require(c.world.creatures.at(0).ai.health == 0u, "Campaign Owner 0 wizard should die");
      require(c.world.creatures.at(3).ai.active && c.world.creatures.at(3).ai.health > 0u,
              "0x00507786: Campaign wizard death must NOT cascade-kill surviving minions");
    });
  }

  // GAP-1K-03 (0x00520100): performCreatureExplosion removes exploded victim with no corpse
  // and damages nearby allied creatures as well as enemies under originalRules.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {1, 0}, {21, 1}}, {90});
    auto live = encounter::createLive(prof, 2402);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const auto p2 = c.world.creatures[2].ai.position;
      placeActorAt(c, prof, 3, {p2.x + 1, p2.y, p2.z}); // allied Brownie adjacent
      placeActorAt(c, prof, 4, {p2.x - 1, p2.y, p2.z}); // enemy Troll adjacent
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth = 100u;
      c.world.creatures[4].ai.health = c.world.creatures[4].ai.maximumHealth = 100u;
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      encounter::performCreatureExplosion(c, prof, fx, /*source=*/0u, /*victim=*/2u, 40, 3u);
      const auto &v = c.world.creatures.at(2);
      require(!v.ai.active && v.ai.corpseA == 0u && v.ai.corpseB == 0u,
              "GAP-1K-03: exploded creature must be removed without leaving a corpse");
      require(c.world.creatures.at(3).ai.health < 100u,
              "GAP-1K-03: Creature Explode must damage nearby allies under originalRules");
      require(c.world.creatures.at(4).ai.health < 100u,
              "GAP-1K-03: Creature Explode must damage nearby enemies");
    });
  }

  // GAP-1K-05 (0x00490aa2): Totem of Fear skips Levitating (+0x798 = status819) targets,
  // does NOT skip ordinary moving targets, and does not exclude enemy wizards under originalRules.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{21, 1}, {21, 1}}, {91});
    auto live = encounter::createLive(prof, 2403);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {p0.x + 1, p0.y, p0.z}); // enemy Troll A (Levitating)
      placeActorAt(c, prof, 3, {p0.x + 2, p0.y, p0.z}); // enemy Troll B (moving, NOT Levitating)
      placeActorAt(c, prof, 1, {p0.x - 1, p0.y, p0.z}); // enemy Wizard
      c.world.creatures[2].ai.bravery = 0u;
      c.world.creatures[3].ai.bravery = 0u;
      c.world.creatures[1].ai.bravery = 0u;
      c.maintenance[2].status819 = 50u; // Levitating -> must be skipped
      c.world.creatures[3].ai.motion = true; // Moving, not Levitating -> must be feared
      c.world.creatures[1].ai.motion = false;
      c.world.creatures[2].blockDE3 = 0u;
      c.world.creatures[3].blockDE3 = 0u;
      c.world.creatures[1].blockDE3 = 0u;

      auto &ws = *c.native.wizards;
      auto &ef = ws.effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 91u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.owner = 0u;
      ex.source = 0u;
      ex.origin = p0;
      ex.aim = p0;
      ex.radius = 6u;
      ex.strength = 100;
      ex.remainingTicks = 200u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ef.extended = ex;

      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      encounter::advanceExtendedWizardEffects(c, prof, commands, fx);
      require(c.world.creatures[2].blockDE3 == 0u,
              "GAP-1K-05 (0x00490aa2): Totem of Fear must skip Levitating (status819 != 0) targets");
      require(c.world.creatures[3].blockDE3 != 0u,
              "GAP-1K-05: Totem of Fear must NOT skip non-Levitating moving targets");
      require(c.world.creatures[1].blockDE3 != 0u,
              "GAP-1K-05 (0x004909bb): Totem of Fear must affect enemy wizards under originalRules");
    });
  }

  // GAP-1K-07 (0x0057c730): Subversion (54) refuses same-owner creature, and 9 ally-buff/status
  // spells refuse ANY allied creature with block7c != 0 (not just wizards).
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {54, 74});
    auto live = encounter::createLive(prof, 2404);
    live.mutate([&](cs::Continuation &c) {
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {p0.x + 1, p0.y, p0.z}); // allied non-wizard Brownie
      c.world.creatures[2].block7c = 1u;
      c.native.wizards->admission.resource.at(0) = 2000u * 256u;
    });
    const unsigned refusedBefore = live.continuation().native.wizards->refusedCasts;
    const unsigned castsBefore = live.continuation().native.wizards->casts;
    // 1. Iron Skin (74) on allied non-wizard with block7c != 0 must be refused.
    bool refusedBlockedAlly = false;
    try {
      live.command(makeActorCast(live, 0u, 74u, 2u));
      for (int t = 0; t < 20; ++t)
        live.step();
      refusedBlockedAlly = live.continuation().native.wizards->refusedCasts > refusedBefore &&
                           live.continuation().native.wizards->casts == castsBefore;
    } catch (const std::exception &) {
      refusedBlockedAlly = true;
    }
    require(refusedBlockedAlly,
            "GAP-1K-07 (0x0057cc73): must refuse Iron Skin (74) on non-wizard ally with block7c != 0");

    // 2. Subversion (54) on own creature must be refused.
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[2].block7c = 0u;
      c.native.wizards->controllers[0].pendingCast.reset();
    });
    const unsigned refusedBeforeSub = live.continuation().native.wizards->refusedCasts;
    const unsigned castsBeforeSub = live.continuation().native.wizards->casts;
    bool refusedOwnSubv = false;
    try {
      live.command(makeActorCast(live, 0u, 54u, 2u));
      for (int t = 0; t < 20; ++t)
        live.step();
      refusedOwnSubv = live.continuation().native.wizards->refusedCasts > refusedBeforeSub &&
                       live.continuation().native.wizards->casts == castsBeforeSub;
    } catch (const std::exception &) {
      refusedOwnSubv = true;
    }
    require(refusedOwnSubv,
            "GAP-1K-07 (0x0057cbf6): must refuse Subversion (54) on own creature");
  }
}

// 25. Batch A Combat, Ranged & Cleanup Parity (GAP-01, GAP-04, GAP-1K-01 G07, GAP-1K-02, GAP-1K-04).
void testBatchACombatAndCleanupParity(const std::filesystem::path &install) {
  // 1) GAP-04 (0x0050c0d0): resolveMelee extended guards (recoil stun-skip, Basilisk poison
  //    bypass, Vampire +2 living heal vs undead skip, subverted owner, illusion disbelief).
  {
    auto fixedZero = []() -> std::uint32_t { return 0u; };
    auto fixedMid = []() -> std::uint32_t { return 128u; };

    m::MeleeInputs rec;
    rec.base = 20;
    rec.stunThreshold = 99;
    rec.targetRecoil = true;
    rec.stunHandled = false;
    int drawIdx = 0;
    const auto recRes = m::resolveMelee(rec, [&]() -> std::uint32_t {
      return drawIdx++ == 0 ? 128u : 0u;
    });
    require(recRes.amount == 20 && recRes.draws.size() == 2u,
            "GAP-04 recoil must still draw stun PRNG word after damage");
    for (const auto &ev : recRes.events) {
      require(ev.kind != m::MeleeEffect::stunQuery &&
                  ev.kind != m::MeleeEffect::stunHandled &&
                  ev.kind != m::MeleeEffect::stunFallback,
              "GAP-04 targetRecoil must skip stunQuery/stunHandled/stunFallback");
    }

    m::MeleeInputs bas;
    bas.base = 24;
    bas.attackerSpecies = 16u;
    bas.subverted = true;
    bas.attackerOwner = 0;
    bas.subvertedOwner = 1;
    const auto basRes = m::resolveMelee(bas, fixedMid);
    require(basRes.effectiveOwner == 1,
            "GAP-04 subverted owner must override attackerOwner");
    bool sawPoison = false, sawDirectDmg = false;
    for (const auto &ev : basRes.events) {
      if (ev.kind == m::MeleeEffect::poisonDamage && ev.value == 24)
        sawPoison = true;
      if (ev.kind == m::MeleeEffect::damage)
        sawDirectDmg = true;
    }
    require(sawPoison && !sawDirectDmg,
            "GAP-04 species 16 (Basilisk) must emit poisonDamage bypassing direct damage");

    m::MeleeInputs vamp;
    vamp.base = 20;
    vamp.attackerSpecies = 12u;
    vamp.attackerPhysical = true;
    vamp.targetPhysical = false; // living (+0xf8 == 0)
    const auto vampLiving = m::resolveMelee(vamp, fixedMid);
    bool healedLiving = false;
    for (const auto &ev : vampLiving.events)
      if (ev.kind == m::MeleeEffect::attackerHeal && ev.value == 2)
        healedLiving = true;
    require(healedLiving,
            "GAP-04 species 12 (Vampire) must emit attackerHeal(2) vs living target");
    vamp.targetPhysical = true; // undead (+0xf8 != 0)
    const auto vampUndead = m::resolveMelee(vamp, fixedMid);
    for (const auto &ev : vampUndead.events)
      require(ev.kind != m::MeleeEffect::attackerHeal,
              "GAP-04 species 12 (Vampire) must not heal vs undead target");

    m::MeleeInputs ill;
    ill.attackerIllusion = true;
    ill.targetIntelligence = 80;
    ill.illusionSpellStrength = 20;
    ill.distance = 4;
    const auto illAtk = m::resolveMelee(ill, fixedZero);
    require(illAtk.events.size() == 1u &&
                illAtk.events[0].kind == m::MeleeEffect::dispelAttackerIllusion,
            "GAP-04 attacker illusion disbelief must emit dispelAttackerIllusion and return");
    ill.attackerIllusion = false;
    ill.targetIllusion = true;
    ill.attackerIntelligence = 80;
    const auto illTgt = m::resolveMelee(ill, fixedZero);
    require(illTgt.events.size() == 1u &&
                illTgt.events[0].kind == m::MeleeEffect::dispelTargetIllusion,
            "GAP-04 target illusion disbelief must emit dispelTargetIllusion and return");
  }

  // 2) GAP-1K-01 G07 (0x004656c0): friendly-fire alliance betrayal at cumulative >= 100 dmg.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {});
    auto live = encounter::createLive(prof, 1801);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      c.world.relation[0][1] = 1;
      c.world.relation[1][0] = 1;
      c.world.creatures.at(3).ai.health = 200;
      c.world.creatures.at(3).ai.maximumHealth = 200;
      fx.damage(c.world.creatures.at(3), 60, 0, 0u);
      require(c.world.relation[0][1] == 1 && c.world.relation[1][0] == 1,
              "GAP-1K-01 friendly fire < 100 must keep alliance intact");
      fx.damage(c.world.creatures.at(3), 40, 0, 0u);
      require(c.world.relation[0][1] == 0 && c.world.relation[1][0] == 0,
              "GAP-1K-01 cumulative friendly fire >= 100 must break mutual alliance");
    });
  }

  // 3) GAP-04 live Basilisk/Vampire + GAP-1K-02 gaze illusion disbelief + GAP-1K-04 live remove.
  {
    auto prof = makeTestProfile(install, {1, 8, 11, 12, 16},
                                {{16, 0}, {12, 0}, {1, 1}, {11, 1}, {8, 0}}, {});
    auto live = encounter::createLive(prof, 1802);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);

      auto &bas = c.world.creatures.at(2);
      auto &vamp = c.world.creatures.at(3);
      auto &brownie = c.world.creatures.at(4);
      auto &skel = c.world.creatures.at(5);
      auto &bdog = c.world.creatures.at(6);

      const unsigned brownieHp0 = brownie.ai.health;
      bas.ai.target = int(brownie.ai.slot);
      c.maintenance.at(brownie.ai.slot).status8d5 = 0u;
      for (int attempt = 0; attempt < 8 && c.maintenance.at(brownie.ai.slot).status8d5 == 0u; ++attempt)
        fx.callbacks.hit(bas);
      require(c.maintenance.at(brownie.ai.slot).status8d5 > 0u &&
                  brownie.ai.health == brownieHp0,
              "GAP-04 live Basilisk melee must accumulate status8d5 without direct HP loss");

      vamp.ai.health = 30;
      vamp.ai.target = int(skel.ai.slot);
      fx.callbacks.hit(vamp);
      require(vamp.ai.health == 30u,
              "GAP-04 live Vampire must not heal against undead Skeleton (+0xf8 != 0)");
      vamp.ai.target = int(brownie.ai.slot);
      for (int attempt = 0; attempt < 8 && vamp.ai.health == 30u; ++attempt)
        fx.callbacks.hit(vamp);
      require(vamp.ai.health == 32u,
              "GAP-04 live Vampire must heal +2 HP against living Brownie (+0xf8 == 0)");

      // GAP-1K-02 gaze beam illusion disbelief triggers PRINTFX_8 vanish fade (0x00514a0f)
      // or lethal kill, increments dispels, and emits 0x2dd.
      bdog.block7c = 1u;
      bdog.ai.position = brownie.ai.position;
      const unsigned dispelsBefore = c.native.wizards->dispels;
      for (int attempt = 0;
           attempt < 64 && bdog.ai.health > 0 && c.maintenance.at(bdog.ai.slot).status8cd >= 0;
           ++attempt) {
        if (c.native.projectiles.empty())
          c.native.projectiles.resize(4);
        auto &pr = c.native.projectiles[0];
        pr = {};
        pr.active = true;
        pr.spell = 97u;
        pr.attacker = bdog.ai.slot;
        pr.target = brownie.ai.slot;
        pr.owner = bdog.ai.owner;
        pr.damage = 20;
        pr.placement.type = 34u;
        fx.postCreatureWorldWork(commands);
      }
      require((bdog.ai.health == 0u || c.maintenance.at(bdog.ai.slot).status8cd < 0) &&
                  c.native.wizards->dispels > dispelsBefore,
              "GAP-1K-02 ranged illusion disbelief must kill illusion and increment dispels");

      // GAP-1K-04 live Combat::remove clears Levitate/mount and disengages target incoming.
      auto &m = c.maintenance.at(brownie.ai.slot);
      m.status819 = 35u;
      m.flight809 = 40u;
      brownie.animationKind = 3u;
      brownie.ai.flying = 1u;
      brownie.ai.engaged = 1u;
      brownie.ai.action = 10u;
      brownie.ai.target = int(vamp.ai.slot);
      vamp.ai.incoming = 2u;
      fx.death.remove(brownie);
      require(!brownie.ai.active && m.status819 == 0u && m.flight809 == 0u &&
                  brownie.animationKind == 0u && brownie.ai.engaged == 0u &&
                  vamp.ai.incoming == 1u,
              "GAP-1K-04 live Combat::remove must clear Levitate/mount and disengage target");
    });
  }
}

void testStage2GuardGaps1k2kWaveAParity(const std::filesystem::path &install) {
  // GAP-1K-11 (0x0048fdd0): Obstructed totem warmup slice aborts cleanly under originalRules.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{21, 1}}, {91});
    auto live = encounter::createLive(prof, 2501);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {p0.x + 2, p0.y, p0.z});
      const m::Cell totemCell = c.world.creatures[2].ai.position; // exact cell occupied by actor 2!
      auto &ws = *c.native.wizards;
      auto &ef = ws.effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 91u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.owner = 0u;
      ex.source = 0u;
      ex.origin = p0;
      ex.aim = totemCell;
      ex.radius = 6u;
      ex.remainingTicks = 200u;
      ex.pulseInterval = 13u;
      ex.pulseCounter = 11u; // warmup slice 0
      ef.extended = ex;
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      encounter::advanceExtendedWizardEffects(c, prof, commands, fx);
      require(!ws.effects.at(0).active,
              "GAP-1K-11 (0x0048fdd0): obstructed totem warmup slice must abort totem effect");
    });
  }

  // GAP-1K-14 (0x00468b10): Chest Key (52) unlocks adjacent locked chest via inventory use,
  // and full effect pool rejects Food (1) without spending its inventory charge.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{21, 1}}, {71});
    auto live = encounter::createLive(prof, 2502);
    live.mutate([&](cs::Continuation &c) {
      const auto p0 = c.world.creatures[0].ai.position;
      auto &wiz = c.world.creatures[0];
      cs::NativeWorldObject chest{};
      chest.active = true;
      chest.objectType = 50u;
      chest.category = cs::NativeWorldObjectKind::chest;
      chest.position = {p0.x + 1, p0.y, p0.z};
      chest.health = 100u; // locked
      chest.maximumHealth = 100u;
      chest.magnitude = 35u;
      encounter::addWorldObject(c, chest);

      wiz.inventory[0].available = 1u;
      wiz.inventory[0].kind = 52u; // Chest Key (keyUnlock)
      wiz.inventory[0].count = 1u;
      wiz.inventory[0].magnitude = 1u;
      wiz.inventory[1].available = 1u;
      wiz.inventory[1].kind = 1u; // Food
      wiz.inventory[1].count = 2u;
      wiz.inventory[1].magnitude = 40u;
      wiz.inventoryCount = 2u;
    });
    const bool unlocked = encounter::activateInventoryArtifact(live, prof, 0u, 0u);
    require(unlocked && !live.continuation().native.worldObjects.back().active &&
                live.continuation().world.creatures[0].inventory[0].count == 0u,
            "GAP-1K-14 (0x00468b10): Chest Key (52) must unlock adjacent locked chest and consume 1 charge");

    // Fill all effect slots -> Food activation must fail and keep count == 2.
    live.mutate([&](cs::Continuation &c) {
      for (auto &ef : c.native.wizards->effects) {
        ef = {};
        ef.active = true;
        ef.generation = 1u;
        ef.spell = 74u;
        cs::NativeExtendedEffect ex{};
        ex.kind = cs::NativeExtendedEffectKind::targetedBuff;
        ex.owner = 0u;
        ex.source = 0u;
        ex.target = 0u;
        ex.remainingTicks = 20u;
        ef.extended = ex;
      }
    });
    const bool foodWhenFull = encounter::activateInventoryArtifact(live, prof, 0u, 1u);
    require(!foodWhenFull && live.continuation().world.creatures[0].inventory[1].count == 2u,
            "GAP-1K-14 (0x00468b56): Food must refuse activation without spending charge when effect pool is full");
  }
}

void testBatchBSpellsTotemsTerrainParity(const std::filesystem::path &install) {
  // Batch B (512 B - 1 KB spell/totem parity) live encounter suite covering:
  //   - GAP-512B-01 (0x0048a540): live upward Fire spread into origin.z + 1
  //   - GAP-512B-02 (0x004915d0): live totem 8-neighbor spacing & upper-slice rejection
  //   - GAP-512B-03 (0x00490ed0 & 0x004912d0): Guardian nearest+LOS & Totem of Life 1-target+LOS
  //   - GAP-512B-06 (0x0048f120): Chain Lightning LOS + caster bounce + 3D Euclidean distance
  auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 0}, {5, 0}, {21, 1}, {21, 1}},
                              {58, 69, 70, 87});

  std::uint16_t solidWallKind = 1u;
  std::uint16_t walkableFloorKind = 1u;
  std::uint16_t flammableKind = 0u;
  for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
    const auto rec = game::pe32DecodeBlastTerrainRecord(&prof.native.terrain[k]);
    if (walkableFloorKind == 1u && rec.classification94 == 16 &&
        (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
      walkableFloorKind = static_cast<std::uint16_t>(k);
    }
    if (solidWallKind == 1u && rec.classification94 == 16) {
      int solidCount = 0;
      for (std::size_t b = 0u; b < 32u; ++b)
        solidCount += __builtin_popcount(std::to_integer<unsigned>(prof.native.terrain[k].unknown_00[b]));
      if (solidCount == 256)
        solidWallKind = static_cast<std::uint16_t>(k);
    }
    if (flammableKind == 0u && k < 0x14du) {
      std::uint32_t flam = 0u;
      std::memcpy(&flam, prof.native.terrain[k].unknown_98.data() + 8, sizeof(flam));
      if (flam >= 99u)
        flammableKind = static_cast<std::uint16_t>(k);
    }
  }
  require(solidWallKind != 0u, "expected full-solid terrain tile in profile");

  auto clearRegion = [](cs::Continuation &c, int x0, int x1, int y0, int y1, int zMin) {
    const auto dims = c.world.dimensions;
    for (int z = std::max(1, zMin); z < dims.z; ++z) {
      for (int y = std::max(0, y0); y <= std::min(dims.y - 1, y1); ++y) {
        for (int x = std::max(0, x0); x <= std::min(dims.x - 1, x1); ++x) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                  std::size_t(dims.x) +
              std::size_t(x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
          }
        }
      }
    }
    ++c.native.cellEpoch;
  };

  // 1. GAP-512B-02 (0x004915d0): adjacent totem spacing & upper-slice rejection live.
  {
    auto live = encounter::createLive(prof, 2601);
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures.at(0).ai.position;
      const m::Cell baseCell{std::clamp(wp.x + 4, 3, dims.x - 4),
                             std::clamp(wp.y + 4, 3, dims.y - 4),
                             std::max(1, wp.z)};
      clearRegion(c, baseCell.x - 2, baseCell.x + 2, baseCell.y - 2, baseCell.y + 2, baseCell.z);
      for (int dx = 0; dx <= 1; ++dx) {
        const std::size_t underIdx =
            (std::size_t(baseCell.z - 1) * std::size_t(dims.y) + std::size_t(baseCell.y)) *
                std::size_t(dims.x) +
            std::size_t(baseCell.x + dx);
        c.native.cells[underIdx].flags &= std::uint16_t(~0x4000u);
        c.native.cells[underIdx].kind = walkableFloorKind;
      }
      ++c.native.cellEpoch;

      // Build an active Totem of Life (69 -> tiles 0x153..0x158) at baseCell.
      encounter::spell_detail::setTotemColumnBlocked(c, prof, baseCell, true, 69u);

      // Placing a second totem adjacent at (baseCell.x + 1, baseCell.y) must be rejected!
      const m::Cell adjCell{baseCell.x + 1, baseCell.y, baseCell.z};
      auto &efAdj = c.native.wizards->effects.at(1);
      efAdj = {};
      efAdj.active = true;
      efAdj.generation = 1u;
      efAdj.spell = 70u;
      cs::NativeExtendedEffect exAdj{};
      exAdj.kind = cs::NativeExtendedEffectKind::totem;
      exAdj.owner = 0u;
      exAdj.source = 0u;
      exAdj.origin = adjCell;
      exAdj.aim = adjCell;
      exAdj.remainingTicks = 200u;
      exAdj.pulseInterval = 100u;
      efAdj.extended = exAdj;
      const bool adjOk = encounter::spell_detail::validateTotemPlacementAndClearHazards(
          c, prof, *c.native.wizards, efAdj);
      require(!adjOk, "GAP-512B-02 (0x004915d0): must reject totem adjacent to existing totem pillar");
      efAdj.active = false;
      efAdj.extended.reset();
    });
  }

  // 2. GAP-512B-01 (0x0048a540): live pulseFireZone spreads straight upward into (x, y, z+1).
  if (flammableKind != 0u) {
    auto live = encounter::createLive(prof, 2603);
    m::Cell fireOrigin{};
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      const auto dims = c.world.dimensions;
      fireOrigin = {std::clamp(dims.x / 2, 3, dims.x - 4),
                    std::clamp(dims.y / 2, 3, dims.y - 4), 2};
      const std::size_t aboveIdx =
          (std::size_t(fireOrigin.z + 1) * std::size_t(dims.y) + std::size_t(fireOrigin.y)) *
              std::size_t(dims.x) +
          std::size_t(fireOrigin.x);
      c.native.cells[aboveIdx].kind = flammableKind;
      c.native.cells[aboveIdx].flags &= std::uint16_t(~game::kPe32FireBlockedCellFlag);
      ++c.native.cellEpoch;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 58u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.owner = 0u;
      ex.source = 0u;
      ex.origin = fireOrigin;
      ex.aim = fireOrigin;
      ex.remainingTicks = 60u;
      ex.pulseInterval = 10u;
      ex.pulseCounter = 0u;
      ex.trailCells.push_back(fireOrigin);
      ef.extended = ex;
    });
    live.step();
    const auto &trail = live.continuation().native.wizards->effects.at(0).extended->trailCells;
    const m::Cell expectedUp{fireOrigin.x, fireOrigin.y, fireOrigin.z + 1};
    require(std::find(trail.begin(), trail.end(), expectedUp) != trail.end(),
            "GAP-512B-01 (0x0048a59f): live pulseFireZone must spread upward into (x, y, z+1)");
  }

  // 3. GAP-512B-03 (0x00490ed0 Guardian & 0x004912d0 Totem of Life):
  //    - Guardian chooses NEAREST enemy (even at higher slot index) and respects solid-wall LOS.
  //    - Totem of Life heals ONLY ONE wounded ally per pulse and respects solid-wall LOS.
  {
    auto live = encounter::createLive(prof, 2604);
    m::Cell totemPos{};
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      const auto dims = c.world.dimensions;
      const int cx = std::clamp(dims.x / 2, 5, dims.x - 6);
      const int cy = std::clamp(dims.y / 2, 5, dims.y - 6);
      totemPos = {cx, cy, 1};
      clearRegion(c, cx - 5, cx + 5, cy - 5, cy + 5, 1);
      placeActorAt(c, prof, 2, {cx - 2, cy, 1});
      placeActorAt(c, prof, 3, {cx - 3, cy, 1});
      placeActorAt(c, prof, 4, {cx + 4, cy, 1}); // lower slot, FARTHER (dist 4)
      placeActorAt(c, prof, 5, {cx + 2, cy, 1}); // higher slot, NEARER (dist 2)
      c.world.creatures[0].ai.health = c.world.creatures[0].ai.maximumHealth;
      c.world.creatures[1].block723 = 1u;
      c.world.creatures[2].ai.health = std::max(1u, c.world.creatures[2].ai.maximumHealth / 2u);
      c.world.creatures[3].ai.health = std::max(1u, c.world.creatures[3].ai.maximumHealth / 2u);
      c.world.creatures[4].ai.health = c.world.creatures[4].ai.maximumHealth;
      c.world.creatures[5].ai.health = c.world.creatures[5].ai.maximumHealth;

      auto &gEf = c.native.wizards->effects.at(0);
      gEf = {};
      gEf.active = true;
      gEf.generation = 1u;
      gEf.spell = 70u;
      cs::NativeExtendedEffect gex{};
      gex.kind = cs::NativeExtendedEffectKind::totem;
      gex.owner = 0u;
      gex.source = 0u;
      gex.origin = totemPos;
      gex.aim = totemPos;
      gex.damage = 20;
      gex.radius = 7u;
      gex.remainingTicks = 200u;
      gex.pulseInterval = 100u;
      gex.pulseCounter = 0u;
      gEf.extended = gex;

      const m::Cell lifePos{cx - 1, cy - 2, 1};
      auto &lEf = c.native.wizards->effects.at(1);
      lEf = {};
      lEf.active = true;
      lEf.generation = 1u;
      lEf.spell = 69u;
      cs::NativeExtendedEffect lex{};
      lex.kind = cs::NativeExtendedEffectKind::totem;
      lex.owner = 0u;
      lex.source = 0u;
      lex.origin = lifePos;
      lex.aim = lifePos;
      lex.damage = 12;
      lex.radius = 7u;
      lex.remainingTicks = 200u;
      lex.pulseInterval = 50u;
      lex.pulseCounter = 0u;
      lEf.extended = lex;
    });
    const unsigned a2Before = live.continuation().world.creatures[2].ai.health;
    const unsigned a3Before = live.continuation().world.creatures[3].ai.health;
    const unsigned e4Before = live.continuation().world.creatures[4].ai.health;
    const unsigned e5Before = live.continuation().world.creatures[5].ai.health;
    live.step();
    const auto &cAfter = live.continuation();
    require(cAfter.world.creatures[5].ai.health < e5Before &&
                cAfter.world.creatures[4].ai.health == e4Before,
            "GAP-512B-03 (0x004910ba): Guardian Totem must hit NEAREST enemy (slot 5), not lower-slot far enemy (slot 4)");
    const bool healedA2 = cAfter.world.creatures[2].ai.health > a2Before;
    const bool healedA3 = cAfter.world.creatures[3].ai.health > a3Before;
    require(healedA2 != healedA3,
            "GAP-512B-03 (0x00491432): Totem of Life must heal EXACTLY ONE wounded ally per pulse");

    // Solid-wall LOS check: erect full-height solid wall between Guardian and enemies -> must NOT shoot!
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      for (int z = 1; z < dims.z; ++z) {
        for (int dy = -2; dy <= 2; ++dy) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(dims.y) + std::size_t(totemPos.y + dy)) *
                  std::size_t(dims.x) +
              std::size_t(totemPos.x + 1);
          c.native.cells[idx].kind = solidWallKind;
        }
      }
      ++c.native.cellEpoch;
      c.world.creatures[4].ai.health = c.world.creatures[4].ai.maximumHealth;
      c.world.creatures[5].ai.health = c.world.creatures[5].ai.maximumHealth;
      c.native.wizards->effects.at(0).extended->pulseCounter = 0u;
    });
    const unsigned e4WallBefore = live.continuation().world.creatures[4].ai.health;
    const unsigned e5WallBefore = live.continuation().world.creatures[5].ai.health;
    live.step();
    require(live.continuation().world.creatures[4].ai.health == e4WallBefore &&
                live.continuation().world.creatures[5].ai.health == e5WallBefore,
            "GAP-512B-03 (0x00491030): Guardian Totem must NOT shoot through a solid voxel wall");

    // Regression: Guardian incremental scan cursor (0..124, kPe32GuardianScanPoolCap=125)
    // and Tangle Vine packed 4+4-bit branch counts (0..255) stored in ex.hopsRemaining
    // must pass CMD1 validation and round-trip cleanly (Medieval R15 Guardian hops=72 fix).
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->effects.at(0).extended->hopsRemaining = 72u;
    });
    const auto g72Snap = game::encodeSnapshot(live.exportState());
    auto g72Dec = game::decodeSnapshot(g72Snap);
    auto g72Prof = encounter::decodeInputs(g72Dec.campaign);
    auto g72Resumed = cs::LiveSession::fromState(g72Dec, encounter::runtime(g72Prof));
    require(g72Resumed.continuation().native.wizards->effects.at(0).extended->hopsRemaining == 72u,
            "Guardian hopsRemaining=72 scan cursor must round-trip through CMD1");

    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->effects.at(0).extended->hopsRemaining = 124u;
      auto &tv = c.native.wizards->effects.at(1);
      tv.spell = 35u;
      tv.extended->kind = cs::NativeExtendedEffectKind::persistentZone;
      tv.extended->hopsRemaining = 0x55u; // 5 left + 5 right branch steps
    });
    const auto tvSnap = game::encodeSnapshot(live.exportState());
    auto tvDec = game::decodeSnapshot(tvSnap);
    auto tvProf = encounter::decodeInputs(tvDec.campaign);
    auto tvResumed = cs::LiveSession::fromState(tvDec, encounter::runtime(tvProf));
    require(tvResumed.continuation().native.wizards->effects.at(0).extended->hopsRemaining == 124u &&
                tvResumed.continuation().native.wizards->effects.at(1).extended->hopsRemaining == 0x55u,
            "Guardian cursor (124) and Tangle Vine packed branch steps (0x55) must round-trip through CMD1");
  }

  // 4. GAP-512B-06 (0x0057c426 + 0x0048f120 Chain Lightning):
  //    - Seeds visited[0] = casterId (0x0057c426), so it skips caster (slot 0) and arcs
  //      to an unvisited visible creature (slot 2).
  //    - Blocked by solid voxel wall (G02: 0x00515270 -> 0x004e14a0).
  {
    auto live = encounter::createLive(prof, 2605);
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      const auto dims = c.world.dimensions;
      const int cx = std::clamp(dims.x / 2, 5, dims.x - 6);
      const int cy = std::clamp(dims.y / 2, 5, dims.y - 6);
      clearRegion(c, cx - 5, cx + 5, cy - 5, cy + 5, 1);
      placeActorAt(c, prof, 0, {cx, cy, 1});
      placeActorAt(c, prof, 2, {cx + 4, cy, 1});
      placeActorAt(c, prof, 4, {cx + 2, cy, 1});
      for (std::size_t i = 1u; i < c.world.creatures.size(); ++i) {
        if (i != 2u && i != 4u)
          c.world.creatures[i].ai.active = false;
      }
      c.world.creatures[0].ai.health = c.world.creatures[0].ai.maximumHealth;
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
      c.world.creatures[4].ai.health = c.world.creatures[4].ai.maximumHealth;

      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 87u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::lightning;
      ex.owner = 0u;
      ex.source = 0u;
      ex.target = 4u;
      ex.origin = {cx, cy, 1};
      ex.aim = {cx + 2, cy, 1};
      ex.damage = 30;
      ex.strength = 10;
      ex.hopsRemaining = 4u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 20u;
      ef.extended = ex;
    });
    live.step();
    const auto &clEx = live.continuation().native.wizards->effects.at(0).extended;
    require(clEx.has_value() && !clEx->resolved && clEx->target == 2u,
            "GAP-512B-06 (0x0057c426/0x0048f120): Chain Lightning must skip seeded caster (0) and arc to unvisited visible creature (2)");

    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto vPos = c.world.creatures[4].ai.position;
      for (int z = 1; z < dims.z; ++z) {
        for (int dy = -2; dy <= 2; ++dy) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(dims.y) + std::size_t(vPos.y + dy)) *
                  std::size_t(dims.x) +
              std::size_t(vPos.x + 1);
          c.native.cells[idx].kind = solidWallKind;
        }
      }
      ++c.native.cellEpoch;
      auto &ef = c.native.wizards->effects.at(0);
      ef.active = true;
      ef.extended->resolved = false;
      ef.extended->visitedActors.clear();
      ef.extended->source = 0u;
      ef.extended->owner = 0u;
      ef.extended->target = 4u;
      ef.extended->damage = 30;
      ef.extended->hopsRemaining = 4u;
      ef.extended->pulseInterval = 1u;
      ef.extended->pulseCounter = 0u;
      ef.extended->remainingTicks = 20u;
    });
    live.step();
    const auto &clWall = live.continuation().native.wizards->effects.at(0);
    require(!clWall.active || !clWall.extended || clWall.extended->resolved,
            "GAP-512B-06 G02 (0x0048f1c5): Chain Lightning must NOT arc through a solid voxel wall");
  }
}

// 27. Stage 3 PE32 512B-1KB CFG guard parity (GAP-512B-05, GAP-512B-07, GAP-512B-09, GAP-512B-15).
void testStage3GuardGaps512bStatusArtParity(const std::filesystem::path &install) {
  // 1. GAP-512B-09 (0x00507cd0 Creature::TickPestilence):
  //    (a) Raised/physical undead (a.ai.physical != 0) skips Pestilence DOT damage.
  //    (b) Same-Z 8/12 neighbor ring infects AT MOST ONE neighbor per 50-tick cycle
  //        and never infects creatures on a different Z layer.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}, {1, 1}, {1, 1}}, {65});
    auto live = encounter::createLive(prof, 3509);
    live.mutate([&](cs::Continuation &c) {
      const auto p = c.world.creatures[2].ai.position;
      placeActorAt(c, prof, 3, {p.x + 1, p.y, p.z});     // same-Z neighbor 1
      placeActorAt(c, prof, 4, {p.x, p.y + 1, p.z});     // same-Z neighbor 2
      placeActorAt(c, prof, 5, {p.x - 1, p.y, p.z});     // same-Z neighbor 3
      // Set slot 2 as raised undead (physical=1) infected with Pestilence expiring next tick
      c.world.creatures[2].ai.physical = 1u;
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
      c.maintenance[2].status114 = 2u;
      c.maintenance[2].status118 = c.native.tick + 1u;
      c.maintenance[2].status74c = 1u;
      // Give slot 2 low intelligence (0) so spreadChance == 100% for every adjacent neighbor!
      prof.dynamicSpecies[1].intelligence = 0u;
      // Keep actors from walking away during the 1-tick expiry
      for (unsigned s : {2u, 3u, 4u, 5u})
        c.world.creatures[s].block723 = 1u;
    });
    const unsigned hpBefore = live.continuation().world.creatures[2].ai.health;
    live.step();
    live.step();
    require(live.continuation().world.creatures[2].ai.health == hpBefore,
            "GAP-512B-09 (0x00507d6f): physical (+0xf8 != 0) actor must skip Pestilence DOT");
    unsigned newlyInfected = 0u;
    for (unsigned s : {3u, 4u, 5u}) {
      if (live.continuation().maintenance[s].status114 == 2u)
        ++newlyInfected;
    }
    require(newlyInfected == 1u,
            ("GAP-512B-09 (0x00507ea4): expected strictly 1 neighbor infected per cycle, got " +
             std::to_string(newlyInfected))
                .c_str());
  }

  // 2. GAP-512B-15 (0x004677f0 Artifact::UseSyrinxPipes):
  //    (a) Dead/absent owner wizard refuses activation (notTriggered, no charm).
  //    (b) Wizard controlLimit (maxCreatures > activeCreatures) caps total charms.
  //    (c) Dynamic runtime caster->+0x84 (e.power84) governs charm threshold.
  {
    auto prof = makeTestProfile(install, {1}, {{1, 0}, {1, 1}, {1, 1}}, {});
    auto live = encounter::createLive(prof, 3515);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {w0.x + 1, w0.y, w0.z}); // Ally Brownie (1 active creature)
      placeActorAt(c, prof, 3, {w0.x + 2, w0.y, w0.z}); // Enemy Brownie 1
      placeActorAt(c, prof, 4, {w0.x + 2, w0.y + 1, w0.z}); // Enemy Brownie 2
      // Put Syrinx Pipes (27) with 10 charges on wizard 0 (slot 0) and ally 2
      c.world.creatures[0].inventory[0] = {27u, 10u, 1u, 1u};
      c.world.creatures[0].inventoryCount = 1u;
      c.world.creatures[2].inventory[0] = {27u, 10u, 1u, 1u};
      c.world.creatures[2].inventoryCount = 1u;
      // Set controlLimit = 2 (currently 1 ally -> at most 1 charm allowed!)
      c.native.wizards->controllers[0].spellbook.controlLimit = 2u;
      // Set dynamic runtime power84 = 0 so charm threshold = 100% (always passes roll <= 100)
      c.execution[0].power84 = 0u;
    });
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u),
            "GAP-512B-15: Syrinx Pipes must activate with living wizard");
    unsigned owner0NonWizards = 0u;
    for (unsigned s : {2u, 3u, 4u}) {
      if (live.continuation().world.creatures[s].ai.owner == 0)
        ++owner0NonWizards;
    }
    require(owner0NonWizards == 2u,
            "GAP-512B-15 (0x004679c9): Syrinx Pipes must stop charming at wizard controlLimit (2)");

    // Now test high runtime power84 (9999 -> floor(8000 / 10079) = 0% threshold) vs slot 4:
    // raise cap to 4, set power84 = 999999 so threshold == 0 (nearly never charms, and 0 if roll > 0)
    // and test dead wizard refusal using ally slot 2 while wizard 0 is dead.
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->controllers[0].spellbook.controlLimit = 6u;
      c.world.creatures[0].ai.health = 0u;
      c.world.creatures[0].ai.active = false;
    });
    require(!encounter::activateInventoryArtifact(live, prof, 2u, 0u),
            "GAP-512B-15 (0x00467863): Syrinx Pipes must refuse activation when owner wizard is dead");
  }

  // 3. GAP-512B-05 (0x0050ed80 Creature::TryAdjacentHazardOrObstacleInteract) &
  //    GAP-512B-07 (0x0051ef60 Creature::ForceOrnithopterLanding):
  //    Verify grounded +0x71d teardown, grounded no-op, airborne forced drop clearing block71c,
  //    and flag-0x20 obstacle fallback staying in action 15 when no Gooey Blob is present.
  {
    auto prof = makeTestProfile(install, {1, 18}, {{1, 0}, {18, 1}}, {33, 84});
    auto live = encounter::createLive(prof, 3505);

    // (a) GAP-512B-07 grounded +0x71d teardown vs grounded no-op (0x0051ef87 / 0x0051f18e).
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(cmds);
      auto &unit = c.world.creatures[2];
      auto &mt = c.maintenance[2];
      // Grounded with block71d == 0 -> pure no-op (preserves flag104)
      unit.ai.flying = 0u;
      unit.flag104 = 1u;
      unit.mode = 3u;
      mt.block71d = 0u;
      unit.ai.behavior = 1u;
      fx.maintenance.repairFlight(unit);
      require(unit.flag104 == 1u && unit.mode == 3u && unit.ai.behavior == 1u,
              "GAP-512B-07 (0x0051f18e): grounded repairFlight with block71d == 0 must be no-op");
      // Grounded with block71d == 1 -> clears flag104, mode 3 -> 0, block71d -> 0, stays non-behavior-16
      mt.block71d = 1u;
      unit.protection8c9 = 50u;
      fx.maintenance.repairFlight(unit);
      require(unit.flag104 == 0u && mt.block71d == 0u && unit.mode == 0u &&
                  unit.protection8c9 == 0u && unit.ai.behavior != 16u && unit.block71c == 0u,
              "GAP-512B-07 (0x0051ef87/0x0051f18e): grounded +0x71d teardown must clear flag104/mode/block71d without entering behavior 16");
    });

    // (b) GAP-512B-07 airborne forced drop (no reachable ground stand):
    //     block all tiles at z <= pos.z in radius 5 so forced drop triggers behavior 16
    //     and clears block71c = 0, marker = 0, blockDE3 = 0, block962 = 0, block963 = 0.
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(cmds);
      auto &unit = c.world.creatures[2];
      auto &mt = c.maintenance[2];
      auto &ex = c.execution[2];
      const auto dims = c.world.dimensions;
      const int airZ = std::max(2, dims.z - 2);
      cs::NativeCreatureGeometry geom(c, prof.native);
      geom.reserve(unit, unit.ai.position, false);
      unit.ai.position.z = airZ;
      unit.destination = unit.ai.position;
      unit.chosenDestination = unit.ai.position;
      geom.snap(unit, unit.ai.position);
      geom.reserve(unit, unit.ai.position, true);
      // Mark all cells in 11x11 column around unit void (0x4000) except unit's own air cell
      for (int z = 0; z < dims.z; ++z) {
        for (int dy = -5; dy <= 5; ++dy) {
          for (int dx = -5; dx <= 5; ++dx) {
            if (dx == 0 && dy == 0 && z == airZ)
              continue;
            const int nx = (unit.ai.position.x + dx + dims.x) % dims.x;
            const int ny = (unit.ai.position.y + dy + dims.y) % dims.y;
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(ny)) *
                    std::size_t(dims.x) +
                std::size_t(nx);
            if (idx < c.native.cells.size())
              c.native.cells[idx].flags |= 0x4000u;
          }
        }
      }
      unit.ai.flying = 1u;
      unit.flag104 = 1u;
      unit.block71c = 1u;
      mt.block71d = 1u;
      unit.ai.marker = 1u;
      unit.blockDE3 = 1u;
      ex.block962 = 1u;
      ex.block963 = 1u;
      unit.ai.engaged = 1u;
      fx.maintenance.repairFlight(unit);
      require(unit.ai.behavior == 16u && unit.block71c == 0u && mt.block71d == 0u &&
                  unit.flag104 == 0u && unit.ai.marker == 0u && unit.blockDE3 == 0u &&
                  ex.block962 == 0u && ex.block963 == 0u && unit.ai.engaged == 0u &&
                  c.movement[2].landingKind == unsigned(airZ),
              "GAP-512B-07 (0x0051f070..0x0051f0e3): forced drop must clear block71c/combat flags and enter behavior 16");
    });

    // (c) GAP-512B-05 (0x0050ed80 Creature::TryAdjacentHazardOrObstacleInteract):
    //     Verify mandatory (flags & 0x30) == 0x20, exact 2x2 12-tile perimeter (rejecting
    //     dx=-2 and interior (1,0), accepting perimeter (2,0)), and staying in action 15
    //     (not action 18) with marker = 0 when no Gooey Blob is present on the cell.
    auto liveObs = encounter::createLive(prof, 3506);
    liveObs.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(cmds);
      auto &troll = c.world.creatures[3]; // 2x2 Troll (species 21)
      require(troll.width == 2u, "expected 2x2 Troll for GAP-512B-05 perimeter test");
      const auto dims = c.world.dimensions;
      auto setFlag20 = [&](m::Cell p, std::uint16_t mask20) {
        const m::Cell w{(p.x + dims.x) % dims.x, (p.y + dims.y) % dims.y, p.z};
        const std::size_t idx =
            (std::size_t(w.z) * std::size_t(dims.y) + std::size_t(w.y)) *
                std::size_t(dims.x) +
            std::size_t(w.x);
        c.native.cells[idx].flags =
            static_cast<std::uint16_t>((c.native.cells[idx].flags & ~0x30u) | mask20);
      };
      const auto base = troll.ai.position;
      // 1. Missing (flags & 0x30) == 0x20 must return false even on valid perimeter tile (2, 0).
      troll.destination = {base.x + 2, base.y, base.z};
      setFlag20(troll.destination, 0x00u);
      require(!fx.movement.fallback(troll),
              "GAP-512B-05 (0x0050edce): must reject destination lacking (flags & 0x30) == 0x20");
      // 2. Flag 0x10 set alongside 0x20 (0x30) must return false.
      setFlag20(troll.destination, 0x30u);
      require(!fx.movement.fallback(troll),
              "GAP-512B-05 (0x0050edd7): must reject destination with bit 0x10 set");
      // 3. 2x2 wrong offsets dx=-2 and interior (1,0) must return false even with flag 0x20.
      troll.destination = {base.x - 2, base.y, base.z};
      setFlag20(troll.destination, 0x20u);
      require(!fx.movement.fallback(troll),
              "GAP-512B-05 (0x0050ee8e): 2x2 creature must reject dx == -2");
      troll.destination = {base.x + 1, base.y, base.z};
      setFlag20(troll.destination, 0x20u);
      require(!fx.movement.fallback(troll),
              "GAP-512B-05 (0x0050ee8e): 2x2 creature must reject interior footprint cell (1,0)");
      // 4. Valid 2x2 perimeter cell (2,0) with flag 0x20 and NO Gooey Blob -> action 15, marker = 0!
      troll.destination = {base.x + 2, base.y, base.z};
      setFlag20(troll.destination, 0x20u);
      troll.ai.marker = 1u;
      require(fx.movement.fallback(troll),
              "GAP-512B-05 (0x0050ee8e): 2x2 creature must accept valid perimeter cell (2,0)");
      require(troll.ai.action == 15u && troll.ai.marker == 0u,
              "GAP-512B-05 (0x0050ef14): flag-0x20 cell without Gooey Blob must stay in action 15 with marker=0");
      // 5. Same perimeter cell WITH active Gooey Blob (remaining > 10) -> strike action 18!
      cs::NativeWizardEffect blob;
      blob.active = true;
      blob.spell = 33u;
      blob.extended.emplace();
      blob.extended->kind = cs::NativeExtendedEffectKind::persistentZone;
      blob.extended->aim = troll.destination;
      blob.extended->remainingTicks = 25u;
      c.native.wizards->effects.push_back(blob);
      require(fx.movement.fallback(troll) && troll.ai.action == 18u,
              "GAP-512B-05 (0x0050ef4f): Gooey Blob with remainingTicks > 10 must issue action 18");
      // 6. Gooey Blob with remainingTicks <= 10 -> pause (action 15, routePhase=1, cooldown=10).
      c.native.wizards->effects.back().extended->remainingTicks = 8u;
      require(fx.movement.fallback(troll) && troll.ai.action == 15u &&
                  troll.routePhase == 1u && troll.cooldown == 10u,
              "GAP-512B-05 (0x0050ef4f): Gooey Blob with remainingTicks <= 10 must pause in action 15");
      c.native.wizards->effects.pop_back();
    });
  }
}

void testStage2GuardGaps1k2kWaveCParity(const std::filesystem::path &install) {
  // (a) #64 G02 (0x00520160): performCreatureExplosion emits 0x3ff actionAudio cue
  //     for non-Phoenix species and skips 0x3ff for Phoenix (species 6).
  {
    auto prof = makeTestProfile(install, {1, 6, 21}, {{1, 0}, {6, 0}, {21, 1}}, {90});
    auto live = encounter::createLive(prof, 3601);
    auto hasExplosionCueFor = [](const cs::Continuation &c, unsigned slot) {
      for (const auto &cue : encounter::simulationCues(c)) {
        if (cue.kind == encounter::SimulationCueKind::actionAudio &&
            cue.spellOrCueId == 0x3ffu && cue.actorSlot == slot)
          return true;
      }
      return false;
    };
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      encounter::drainSimulationCues(c);
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      // Slot 2 is Brownie (species 1): must emit 0x3ff cue.
      require(c.world.creatures[2].ai.type == 1u, "expected Brownie in slot 2");
      encounter::performCreatureExplosion(c, prof, fx, 0u, 2u, 80, 3u);
      require(hasExplosionCueFor(c, 2u),
              "Wave C #64 G02 (0x00520160): non-Phoenix explosion must emit 0x3ff audio cue");

      // Slot 3 is Phoenix (species 6): must skip 0x3ff cue.
      encounter::drainSimulationCues(c);
      require(c.world.creatures[3].ai.type == 6u, "expected Phoenix in slot 3");
      encounter::performCreatureExplosion(c, prof, fx, 0u, 3u, 80, 3u);
      require(!hasExplosionCueFor(c, 3u),
              "Wave C #64 G02 (0x00520160): Phoenix (species 6) explosion must skip 0x3ff cue");
    });
  }

  // (b) #30 G05 (0x00491d0f): Scythian Bow passes half-range fineCheckOverride to
  //     hasClearProjectileShotFrom (true within range/2, false beyond range/2) and fires
  //     beyond half-range with parabolic throw arc.
  {
    auto prof = makeTestProfile(install, {5, 21}, {{5, 0}, {21, 1}}, {78});
    auto live = encounter::createLive(prof, 3602);
    live.mutate([&](cs::Continuation &c) {
      const auto p2 = c.world.creatures[2].ai.position;
      // Place enemy Troll 10 tiles away (> half of Scythian Bow range ~14 -> half = 7).
      placeActorAt(c, prof, 3, {p2.x + 10, p2.y, p2.z});
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
      c.world.creatures[3].ai.visible[0] = 30;
      c.world.creatures[3].block723 = 1;
      c.world.creatures[3].block71c = 1;
      c.world.creatures[2].ai.motion = false;
      const std::array<std::int32_t, 3> bowOrigin{
          p2.x * 32 + 16, p2.y * 32 + 16, p2.z * 16 + 24};
      require(encounter::hasClearProjectileShotFrom(c, prof, 2u, 3u, 98u, bowOrigin, true, true) &&
                  encounter::hasClearProjectileShotFrom(c, prof, 2u, 3u, 98u, bowOrigin, true, false),
              "Wave C #30 G05: clear open ballistic shot must succeed under both fineCheck modes");
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 78, 2));
    stepUntilCastDeliveriesLand(live);
    for (int t = 0; t < 32; ++t) {
      live.step();
      if (live.continuation().maintenance[2].status8c5 > 0u)
        break;
    }
    bool sawLongRangeArrow = false;
    for (int t = 0; t < 50 && !sawLongRangeArrow; ++t) {
      live.step();
      for (const auto &pr : live.continuation().native.projectiles) {
        if (pr.active && pr.spell == 98u && pr.attacker == 2u)
          sawLongRangeArrow = true;
      }
    }
    require(sawLongRangeArrow,
            "Wave C #30 G05 (0x00491d0f): Scythian Bow must fire beyond half-range with fineCheck=false");
  }

  // (c) #14 G01/G02 (0x00433cd0): live Kind-7 Cautious Attack aborts via exact 0x52a3a0
  //     wizard distress (hp <= maxHp/2 && danger > wizPower/2).
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {});
    auto live = encounter::createLive(prof, 3603);
    live.mutate([&](cs::Continuation &c) {
      auto &wiz = c.world.creatures[0];
      auto &ally = c.world.creatures[2];
      auto &enemy = c.world.creatures[3];
      // Set wizard to exactly 50% HP (which old `< 1/3 HP` heuristic missed!) and
      // give its region / vicinity high hostile danger so 0x52a3a0 triggers.
      wiz.ai.health = wiz.ai.maximumHealth / 2u;
      placeActorAt(c, prof, 3, {wiz.ai.position.x + 1, wiz.ai.position.y, wiz.ai.position.z});
      enemy.ai.health = enemy.ai.maximumHealth;
      if (c.native.regionalDanger && wiz.region >= 0 &&
          std::size_t(wiz.region) < c.native.regions.size()) {
        auto &reg = c.native.regions[std::size_t(wiz.region)];
        reg.danger[0][0] = 250u;
        reg.danger[0][3] = 250u;
        reg.dangerBase = 250u;
      }
      auto &ws = *c.native.wizards;
      ws.strategic.enabled = true;
      ws.strategic.orders.clear();
      cs::NativeStrategicOrder ord{};
      ord.source = ally.ai.slot;
      ord.owner = 0u;
      ord.kind = 7u;
      ord.serial = 999u;
      ord.started = ws.tick;
      ord.expires = ws.tick + 200u;
      ord.destination = enemy.ai.position;
      ord.members = {ally.ai.slot};
      ws.strategic.orders.push_back(ord);
    });
    live.step();
    const auto &after = live.continuation();
    bool stillActive = false;
    if (after.native.wizards) {
      for (const auto &o : after.native.wizards->strategic.orders) {
        if (o.serial == 999u && !o.complete)
          stillActive = true;
      }
    }
    require(!stillActive,
            "Wave C #14 G02 (0x00433dba -> 0x0052a3a0): Kind-7 order must abort at 50% HP with high danger");
  }
}

void testWave1GuardGaps512bArtifactsSpawnsParity(const std::filesystem::path &install) {
  // (a) GAP-512B-43 (#34 G06, 0x00506542): Wraith (species 13) spawns with exact specialVision = 100 (0x64).
  {
    auto prof = makeTestProfile(install, {13, 21}, {{13, 0}, {21, 1}}, {});
    auto live = encounter::createLive(prof, 3701);
    require(live.continuation().world.creatures[2].ai.type == 13u &&
                live.continuation().world.creatures[2].specialVision == 100u,
            "GAP-512B-43 (0x00506542): Wraith must spawn with exact specialVision == 100 (0x64)");
  }

  // (b) GAP-512B-08 (#110, 0x00467ce0): Tangle Seed air-drop, solid-climb, trailCells, & root wingDir.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {35});
    auto live = encounter::createLive(prof, 3702);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      auto &w0 = c.world.creatures[0];
      const auto base = w0.ai.position;
      // Face South (dir 4) so behindDir = North (dir 0 -> dy = -1).
      c.actions.motion[0].direction = 4u;
      const int bx = base.x;
      const int by = (base.y - 1 + dims.y) % dims.y;
      // 1. Air-drop: place caster 2 layers above ground with air at (bx, by, base.z + 2) and (bx, by, base.z + 1).
      auto cellAt = [&](int x, int y, int z) -> auto & {
        return c.native.cells[(std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                                  std::size_t(dims.x) +
                              std::size_t(x)];
      };
      if (base.z + 2 < dims.z) {
        w0.ai.position = {base.x, base.y, base.z + 2};
        cellAt(bx, by, base.z + 2).kind = 0u;
        cellAt(bx, by, base.z + 1).kind = 0u;
        // Find a non-0x10 non-air terrain ID for landing support at base.z.
        std::uint16_t nonSolidKind = 1u;
        for (std::size_t k = 1; k < prof.native.terrain.size(); ++k) {
          if (prof.native.terrain[k].classification_94 != 0x10) {
            nonSolidKind = std::uint16_t(k);
            break;
          }
        }
        cellAt(bx, by, base.z).kind = nonSolidKind;
        require(encounter::spawnTangleSeedTrap(c, prof, 0u, 100u),
                "GAP-512B-08: spawnTangleSeedTrap air-drop must succeed");
        const auto &ef = *std::find_if(
            c.native.wizards->effects.begin(), c.native.wizards->effects.end(),
            [](const auto &e) { return e.active && e.spell == 35u; });
        require(ef.extended && ef.extended->aim.z == base.z &&
                    ef.extended->damage == 0 &&
                    ef.extended->hopsRemaining > 0u &&
                    ef.extended->trailCells.size() == 1u &&
                    ef.extended->trailCells[0] == ef.extended->aim,
                "GAP-512B-08 (0x00467e0e): Tangle Seed must air-drop, seed trailCells, and set root wingDir/Data1");
      }
      // 2. Solid-climb: place a classification_94 == 0x10 block at (bx, by, base.z) and air at base.z + 1.
      std::uint16_t solidKind = 0u;
      for (std::size_t k = 1; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10) {
          solidKind = std::uint16_t(k);
          break;
        }
      }
      if (solidKind != 0u && base.z + 1 < dims.z) {
        for (auto &e : c.native.wizards->effects)
          e.active = false;
        w0.ai.position = base;
        cellAt(bx, by, base.z).kind = solidKind;
        cellAt(bx, by, base.z + 1).kind = 0u;
        require(encounter::spawnTangleSeedTrap(c, prof, 0u, 100u),
                "GAP-512B-08: spawnTangleSeedTrap solid-climb must succeed");
        const auto &ef = *std::find_if(
            c.native.wizards->effects.begin(), c.native.wizards->effects.end(),
            [](const auto &e) { return e.active && e.spell == 35u; });
        require(ef.extended && ef.extended->aim.z == base.z + 1,
                "GAP-512B-08 (0x00467e4e): Tangle Seed must climb above classification_94 == 0x10 solid blocks");
      }
    });
  }

  // (c) GAP-512B-16 (#98, 0x00466f40): Thor's Hammer enforces LOS (0x515620) and spawns Effect 0x39.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {});
    auto live = encounter::createLive(prof, 3703);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      // Deactivate enemy Wizard 1 so slot 3 is the sole enemy candidate in range.
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
      // Place enemy 4 tiles East and build an opaque solid pillar right between them at x+2.
      placeActorAt(c, prof, 3, {w0.x + 4, w0.y, w0.z});
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
      c.world.creatures[3].ai.visible[0] = 30;
      c.world.creatures[3].block723 = 1;
      std::uint16_t solidKind = 1u;
      for (std::size_t k = 1; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10) {
          solidKind = std::uint16_t(k);
          break;
        }
      }
      // Surround Wizard 0 with a sealed 1-tile opaque wall ring so no LOS ray can escape.
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0)
            continue;
          const int wx = std::clamp(w0.x + dx, 0, dims.x - 1);
          const int wy = std::clamp(w0.y + dy, 0, dims.y - 1);
          for (int dz = 0; dz < 6 && w0.z + dz < dims.z; ++dz) {
            const std::size_t idx =
                (std::size_t(w0.z + dz) * std::size_t(dims.y) + std::size_t(wy)) *
                    std::size_t(dims.x) +
                std::size_t(wx);
            c.native.cells[idx].kind = solidKind;
            c.native.cells[idx].flags |= 0x4000u;
          }
        }
      }
      auto &wiz = c.world.creatures[0];
      wiz.inventory[0] = {10u, 1u, 3u, 1u}; // Thor's Hammer (OBJECT_10)
      wiz.inventoryCount = 1u;
    });
    const unsigned hpBlockedBefore = live.continuation().world.creatures[3].ai.health;
    require(!encounter::activateInventoryArtifact(live, prof, 0u, 0u) &&
                live.continuation().world.creatures[3].ai.health == hpBlockedBefore &&
                live.continuation().world.creatures[0].inventory[0].count == 3u,
            "GAP-512B-16 (0x00467022): Thor's Hammer must refuse to strike through opaque wall");

    // Clear the wall ring -> Thor's Hammer must now hit AND spawn Effect 0x39 (radius=20, strength=10).
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0)
            continue;
          const int wx = std::clamp(w0.x + dx, 0, dims.x - 1);
          const int wy = std::clamp(w0.y + dy, 0, dims.y - 1);
          for (int dz = 0; dz < 6 && w0.z + dz < dims.z; ++dz) {
            const std::size_t idx =
                (std::size_t(w0.z + dz) * std::size_t(dims.y) + std::size_t(wy)) *
                    std::size_t(dims.x) +
                std::size_t(wx);
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags &= ~0x4000u;
          }
        }
      }
    });
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u) &&
                live.continuation().world.creatures[0].inventory[0].count == 2u,
            "GAP-512B-16 (0x00467164): Thor's Hammer must activate on clear-LOS target and spend 1 charge");
    bool sawHammerEffect = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::areaProjectile &&
          ef.extended->radius == 20u && ef.extended->strength == 10 &&
          ef.extended->hopsRemaining == 0x39u)
        sawHammerEffect = true;
    }
    require(sawHammerEffect,
            "GAP-512B-16 (0x00467164): Thor's Hammer must spawn Effect 0x39 projectile (Data3=10, param=20)");
    for (int t = 0; t < 16; ++t) {
      live.step();
      if (live.continuation().world.creatures[3].ai.health < hpBlockedBefore)
        break;
    }
    require(live.continuation().world.creatures[3].ai.health < hpBlockedBefore,
            "GAP-512B-16 (0x00467164): Thor's Hammer Effect 0x39 projectile must damage clear-LOS target on impact");
  }

  // (d) GAP-512B-17 (#95, 0x004681f0) & GAP-512B-42 (#97, 0x005097b0):
  //     Wizard-only key use, authored MPS chest payload, 26-unique-item cap with >=97 exemption,
  //     distinct slots without merging, and 0x322 pickup audio cue.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{5, 0}, {1, 1}}, {});
    auto live = encounter::createLive(prof, 3704);
    live.mutate([&](cs::Continuation &c) {
      encounter::drainSimulationCues(c);
      auto &wiz = c.world.creatures[0];
      auto &hero = c.world.creatures[2]; // Hero (species 5, has ArtifactUseOpenChest)
      // Place locked chest beside Hero (far from Wizard 0), with Wizard 0 holding Chest Key (52).
      const auto hp = hero.ai.position;
      placeActorAt(c, prof, 0, {hp.x + 8, hp.y, hp.z});
      wiz.inventory[0] = {52u, 1u, 1u, 1u}; // Chest Key
      wiz.inventoryCount = 1u;
      c.native.worldObjects.clear();
      cs::NativeWorldObject chest{};
      chest.active = true;
      chest.category = cs::NativeWorldObjectKind::chest;
      chest.objectType = 50u;
      chest.position = {hp.x + 1, hp.y, hp.z};
      chest.health = 1u;
      chest.maximumHealth = 1u;
      chest.magnitude = 1007u; // Authored MPS payload: OBJECT_7 (Gauntlet of Might)
      chest.owner = -1;
      encounter::addWorldObject(c, chest);
    });
    live.step();
    require(live.continuation().native.worldObjects[0].active &&
                live.continuation().native.worldObjects[0].health == 1u &&
                live.continuation().world.creatures[0].inventory[0].available == 1u,
            "GAP-512B-17 (0x0046822c): non-wizard minion must NOT spend owner wizard's Chest Key");

    // Move Wizard 0 beside the chest: tick 1 unlocks only; tick 2 opens & delivers Gauntlet (kind 7) + 0x322 cue.
    live.mutate([&](cs::Continuation &c) {
      encounter::drainSimulationCues(c);
      const auto cp = c.native.worldObjects[0].position;
      placeActorAt(c, prof, 0, {cp.x, cp.y, cp.z});
    });
    live.step();
    require(live.continuation().native.worldObjects[0].active &&
                live.continuation().native.worldObjects[0].owner == 1 &&
                live.continuation().world.creatures[0].inventory[0].available == 0u,
            "GAP-512B-17 (0x0046824d): wizard must unlock chest and return without opening on same tick");
    live.step();
    const auto &afterOpen = live.continuation();
    require(afterOpen.native.worldObjects[0].active &&
                afterOpen.native.worldObjects[0].owner == 2 &&
                afterOpen.native.worldObjects[0].magnitude == 0u,
            "GAP-512B-17 (0x00468404/0x00468463): unlocked authored chest must open and stay active with emptied payload on next tick");
    bool gotGauntlet = false;
    for (const auto &sl : afterOpen.world.creatures[0].inventory) {
      if (sl.available && sl.kind == 7u)
        gotGauntlet = true;
    }
    require(gotGauntlet,
            "GAP-512B-17 (0x00468404): authored MPS chest payload (1007 -> Gauntlet 7) must be delivered");
    bool sawPickup322 = false;
    for (const auto &cue : encounter::simulationCues(afterOpen)) {
      if (cue.kind == encounter::SimulationCueKind::artifactAudio &&
          cue.spellOrCueId == 0x322u)
        sawPickup322 = true;
    }
    require(sawPickup322,
            "GAP-512B-42 (0x005099a8): local-player inventory insert must emit 0x322 pickup cue");

    // Verify distinct-slot allocation + 26-unique-item cap (regular blocked, duplicate & >=97 relic admitted).
    live.mutate([&](cs::Continuation &c) {
      auto &wiz = c.world.creatures[0];
      wiz.inventory.fill({});
      wiz.inventoryCount = 0u;
      // Fill 26 distinct item IDs (kinds 28..53) into slots 0..25.
      for (unsigned i = 0; i < 26u; ++i) {
        wiz.inventory[i] = {28u + i, 1u, 1u, 1u};
        ++wiz.inventoryCount;
      }
      c.native.worldObjects.clear();
      const auto wp = wiz.ai.position;
      // 1. Regular 27th unique item (kind 12, Dragon's Teeth): must be refused!
      cs::NativeWorldObject blockedObj{};
      blockedObj.active = true;
      blockedObj.category = cs::NativeWorldObjectKind::manaArtifact;
      blockedObj.objectType = 12u;
      blockedObj.position = wp;
      encounter::addWorldObject(c, blockedObj);
      // 2. Duplicate existing item (kind 28): must be admitted into a DISTINCT slot (slot 26)!
      cs::NativeWorldObject dupObj{};
      dupObj.active = true;
      dupObj.category = cs::NativeWorldObjectKind::manaArtifact;
      dupObj.objectType = 28u;
      dupObj.position = wp;
      encounter::addWorldObject(c, dupObj);
      // 3. Campaign relic >= 97 (kind 120, Holy Grail): must bypass 26-unique cap into slot 27!
      cs::NativeWorldObject relicObj{};
      relicObj.active = true;
      relicObj.category = cs::NativeWorldObjectKind::manaArtifact;
      relicObj.objectType = 120u;
      relicObj.position = wp;
      encounter::addWorldObject(c, relicObj);
      encounter::recordCreaturePickupAnchor(c, 0u, wp, true);
    });
    live.step();
    const auto &afterCap = live.continuation();
    require(afterCap.native.worldObjects[0].active,
            "GAP-512B-42 (0x005097c9): 27th unique non-relic item must be refused at 26-unique cap");
    require(!afterCap.native.worldObjects[1].active &&
                !afterCap.native.worldObjects[2].active &&
                afterCap.world.creatures[0].inventoryCount == 28u,
            "GAP-512B-42 (0x005097ce/0x00509868): duplicate ID and >=97 relic must bypass 26-cap and allocate distinct slots");
  }
}


// 30. Batch D: Spell effects, Artifacts, Inventory, Spawns & Terrain Collapse parity
//     (GAP-512B-08, 16, 17, 35, 39, 40, 42, 43, 53, 55)
void testBatchDSpellsArtifactsTerrainParity(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5, 13, 21}, {{1, 0}, {13, 0}, {21, 1}}, {35, 52, 58, 73, 81});

  // 1. GAP-512B-08 (0x00467ce0): Tangle Seed drops through air, climbs above class94==0x10 solid,
  //    sets root wingDir=-1 (damage=0), hopsRemaining=SPELL[35].Data1, trailCells, & EffectType 0x28.
  {
    auto live = encounter::createLive(prof, 1401);
    std::uint16_t solidKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 0x10) {
        solidKind = static_cast<std::uint16_t>(k);
        break;
      }
    }
    require(solidKind != 0u, "Batch D: expected class94==0x10 solid terrain tile");
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      auto &wiz = c.world.creatures.at(0);
      wiz.ai.position = {6, 6, 3};
      c.actions.motion.at(0).direction = 0u; // facing North -> behind is South (6, 7)
      // Behind cell (6, 7): solid floor at z=1, air at z=2..4 -> must drop from z=3 to z=2!
      for (int z = 0; z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + 7u) * std::size_t(dims.x) + 6u;
        c.native.cells[idx].kind = (z <= 1) ? solidKind : 0u;
      }
      ++c.native.cellEpoch;
      for (auto &ef : c.native.wizards->effects)
        ef.active = false;
      require(encounter::spawnTangleSeedTrap(c, prof, 0u, 80u),
              "GAP-512B-08: spawnTangleSeedTrap air-drop must succeed");
      bool sawVine = false, sawBurst28 = false;
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active || !ef.extended)
          continue;
        if (ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone && ef.spell == 35u) {
          sawVine = true;
          require(ef.extended->aim == cs::model::Cell{6, 7, 2},
                  "GAP-512B-08: Tangle Seed must drop through air onto z=2 above z=1 solid");
          require(ef.extended->damage == 0 && ef.extended->hopsRemaining > 0u &&
                      !ef.extended->trailCells.empty(),
                  "GAP-512B-08: Tangle Seed must set root damage=0, Data1 hopsRemaining, and trailCells");
        } else if (ef.placement.type == 0x28u && ef.placement.parameters[0] == 0x1fu) {
          sawBurst28 = true;
        }
      }
      require(sawVine && sawBurst28,
              "GAP-512B-08: Tangle Seed must spawn vine root + secondary EffectType 0x28 burst");

      // Now place a solid 0x10 column at (6, 7, z=0..4) -> must climb from z=3 up to z=5!
      for (int z = 0; z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + 7u) * std::size_t(dims.x) + 6u;
        c.native.cells[idx].kind = (z <= 4) ? solidKind : 0u;
      }
      ++c.native.cellEpoch;
      for (auto &ef : c.native.wizards->effects)
        ef.active = false;
      require(encounter::spawnTangleSeedTrap(c, prof, 0u, 80u),
              "GAP-512B-08: spawnTangleSeedTrap climb must succeed");
      require(c.native.wizards->effects[0].extended->aim == cs::model::Cell{6, 7, 5},
              "GAP-512B-08: Tangle Seed must climb above class94==0x10 solid column to z=5");
    });
  }

  // 2. GAP-512B-16 (0x00466f40): Thor's Hammer blocks through solid wall LOS and spawns ET 0x39 when clear.
  {
    auto wallProf = prof;
    require(wallProf.native.terrain.size() > 2u, "expected terrain entries for Thor LOS test");
    wallProf.native.terrain[2].unknown_00.fill(std::byte{0xff});
    cs::prepareNativeContinuation(wallProf.initial, wallProf.native);
    auto live = encounter::createLive(wallProf, 1402);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      auto &wiz = c.world.creatures.at(0);
      auto setPosDirect = [&](m::AutonomousCreature &cr, cs::model::Cell pos) {
        cr.ai.position = pos;
        cr.ai.home = cr.destination = pos;
        cr.finePosition = {pos.x * 32, pos.y * 32, pos.z * 16};
      };
      const int baseZ = wiz.ai.position.z;
      const cs::model::Cell wPos{4, std::clamp(wiz.ai.position.y, 2, dims.y - 3), baseZ};
      const cs::model::Cell fPos{8, wPos.y, baseZ};
      setPosDirect(wiz, wPos);
      // Place all hostile creatures behind solid wall plane x=6 (explicitly visible so the test
      // verifies voxel LOS rejection rather than the visibility gate).
      for (auto &cr : c.world.creatures) {
        if (cr.ai.active && cr.ai.owner != wiz.ai.owner) {
          setPosDirect(cr, fPos);
          cr.ai.visible[wiz.ai.owner] = 30u;
        }
      }
      // Solid full-height wall at x=6 (all Y and Z) blocking direct LOS between x=4 and x=8.
      for (int z = 0; z < dims.z; ++z) {
        for (int y = 0; y < dims.y; ++y) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) + 6u;
          c.native.cells[idx].kind = 2u;
          c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x0080u);
        }
      }
      ++c.native.cellEpoch;
      // Give wizard Thor's Hammer (object 10) in slot 0.
      wiz.inventory[0] = {10u, 1u, 1u, 1u};
      wiz.inventoryCount = 1u;
    });
    const bool blockedUse = encounter::activateInventoryArtifact(live, wallProf, 0u, 0u);
    require(!blockedUse && live.continuation().world.creatures[0].inventory[0].count == 1u,
            "GAP-512B-16: Thor's Hammer must reject target behind solid wall LOS without spending charge");
  }

  // 3. GAP-512B-17 (0x004681f0) & GAP-512B-42 (0x005097b0):
  //    Minion cannot spend wizard's chest key; wizard unlocks tick 1 and opens tick 2 with authored payload;
  //    distinct slot allocation (no stacking) + 26-unique cap + >=97 relic exemption + sound 0x322.
  {
    auto live = encounter::createLive(prof, 1403);
    live.mutate([&](cs::Continuation &c) {
      c.native.worldObjects.clear();
      const auto dims = c.world.dimensions;
      auto &wiz = c.world.creatures.at(0);
      auto &minion = c.world.creatures.at(2); // allied Brownie
      // Give wizard a Chest Key (52), keep wizard at w0, place locked chest + minion 5 tiles away.
      wiz.inventory[0] = {52u, 1u, 1u, 1u};
      wiz.inventoryCount = 1u;
      const auto w0 = wiz.ai.position;
      const cs::model::Cell chestPos{
          (w0.x + 5 < dims.x - 1) ? (w0.x + 5) : std::max(1, w0.x - 5),
          w0.y, w0.z};
      minion.ai.position = chestPos;
      minion.ai.home = minion.destination = chestPos;
      minion.finePosition = {chestPos.x * 32, chestPos.y * 32, chestPos.z * 16};
      // Move any enemy wizard away so it doesn't interfere with the chest.
      for (auto &cr : c.world.creatures) {
        if (cr.ai.active && cr.ai.slot != 0u && cr.ai.slot != 2u) {
          cr.ai.position = {std::max(1, dims.x - 2), std::max(1, dims.y - 2), w0.z};
          cr.ai.home = cr.destination = cr.ai.position;
        }
      }
      cs::NativeWorldObject chest{};
      chest.active = true;
      chest.objectType = 50u;
      chest.category = cs::NativeWorldObjectKind::chest;
      chest.position = chestPos;
      chest.health = 1u;
      chest.maximumHealth = 1u;
      chest.magnitude = 1008u; // Authored MPS payload: Cloak of Invisibility (object 8)
      chest.owner = -1;
      encounter::addWorldObject(c, chest);
    });
    live.step();
    require(live.continuation().native.worldObjects[0].active &&
                live.continuation().native.worldObjects[0].health == 1u &&
                live.continuation().world.creatures[0].inventory[0].count == 1u,
            "GAP-512B-17: Minion must NOT spend wizard's key to unlock a locked chest");

    // Move wizard onto chest (and minion away): tick 1 unlocks only; tick 2 opens & delivers authored item 8!
    live.mutate([&](cs::Continuation &c) {
      const auto chestPos = c.native.worldObjects[0].position;
      auto &wiz = c.world.creatures.at(0);
      auto &minion = c.world.creatures.at(2);
      wiz.ai.position = chestPos;
      wiz.ai.home = wiz.destination = chestPos;
      wiz.finePosition = {chestPos.x * 32, chestPos.y * 32, chestPos.z * 16};
      minion.ai.position = {1, 1, chestPos.z};
      minion.ai.home = minion.destination = minion.ai.position;
    });
    live.step();
    require(live.continuation().native.worldObjects[0].active &&
                live.continuation().native.worldObjects[0].health == 0u,
            "GAP-512B-17: Wizard unlock tick must unlock chest (+0x6e=-1) without opening yet");
    live.step();
    const auto &afterOpen = live.continuation();
    require(afterOpen.native.worldObjects[0].active &&
                afterOpen.native.worldObjects[0].owner == 2 &&
                afterOpen.native.worldObjects[0].magnitude == 0u,
            "GAP-512B-17: Unlocked authored chest must open and stay active with emptied payload on subsequent tick");
    bool receivedCloak8 = false;
    for (const auto &sl : afterOpen.world.creatures[0].inventory) {
      if (sl.available && sl.kind == 8u && sl.count > 0u)
        receivedCloak8 = true;
    }
    require(receivedCloak8,
            "GAP-512B-17: OpenChest must deliver authored chest payload (object 8)");
    require(!afterOpen.native.grimoireDiscoveryQueue.empty(),
            "GAP-512B-42: Local player pickup must record Grimoire discovery queue entry");

    // Verify distinct-slot allocation + 26-unique-item cap + >= 97 relic exemption.
    live.mutate([&](cs::Continuation &c) {
      auto &wiz = c.world.creatures.at(0);
      for (auto &sl : wiz.inventory)
        sl = {};
      wiz.inventoryCount = 0u;
      // Fill 26 distinct unique items (IDs 1..26).
      for (unsigned k = 0u; k < 26u; ++k) {
        wiz.inventory[k] = {k + 1u, 1u, 1u, 1u};
        ++wiz.inventoryCount;
      }
      c.native.worldObjects.clear();
      // Drop a 27th unique non-relic item (object 28): must be REJECTED by 26-unique cap!
      cs::NativeWorldObject blocked{};
      blocked.active = true;
      blocked.objectType = 28u;
      blocked.category = cs::NativeWorldObjectKind::manaArtifact;
      blocked.position = wiz.ai.position;
      encounter::addWorldObject(c, blocked);
      // Drop a campaign relic (object 100 >= 97): must BYPASS 26-unique cap and be collected!
      cs::NativeWorldObject relic{};
      relic.active = true;
      relic.objectType = 100u;
      relic.category = cs::NativeWorldObjectKind::manaArtifact;
      relic.position = wiz.ai.position;
      encounter::addWorldObject(c, relic);
      // Drop a duplicate of existing ID 8: must BYPASS 26-unique cap and occupy a DISTINCT slot!
      cs::NativeWorldObject dup{};
      dup.active = true;
      dup.objectType = 8u;
      dup.category = cs::NativeWorldObjectKind::manaArtifact;
      dup.position = wiz.ai.position;
      encounter::addWorldObject(c, dup);
      encounter::recordCreaturePickupAnchor(c, 0u, wiz.ai.position, true);
    });
    live.step();
    const auto &afterCap = live.continuation();
    require(afterCap.native.worldObjects[0].active,
            "GAP-512B-42: 27th unique non-relic item must be blocked by 26-unique-item cap");
    require(!afterCap.native.worldObjects[1].active,
            "GAP-512B-42: Relic >= 97 must bypass 26-unique-item cap");
    require(!afterCap.native.worldObjects[2].active &&
                afterCap.world.creatures[0].inventoryCount == 28u,
            "GAP-512B-42: Duplicate item must bypass cap and allocate a distinct slot (no stacking)");
  }

  // 4. GAP-512B-35 (0x00493a20): Judgement resolves Wandering fallback owner, obeys exact
  //    SPELL[81].Duration range without ex.radius widening, and aborts scan on full effect pool.
  {
    auto live = encounter::createLive(prof, 1404);
    live.mutate([&](cs::Continuation &c) {
      const auto p0 = c.world.creatures[0].ai.position;
      // Place hostile creature within range, set Judgement owner=UINT32_MAX, source=UINT32_MAX.
      placeActorAt(c, prof, 4, {p0.x + 2, p0.y, p0.z});
      c.world.creatures[4].ai.health = c.world.creatures[4].ai.maximumHealth;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 81u;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = UINT32_MAX;
      ex.owner = 0u;
      ex.hopsRemaining = 4u; // flag54 == 4 unassigned trap Judgement sentinel
      ex.origin = p0;
      ex.aim = p0;
      ex.radius = 25u; // must NOT widen SPELL[81].Duration under originalRules
      ex.damage = 75;
      ex.remainingTicks = 6u;
      ex.pulseInterval = game::kPe32JudgementZapCooldownTicks;
      ex.pulseCounter = 0u;
      ex.trailCells = {p0};
      ef.extended = std::move(ex);
    });
    live.step();
    const auto &jEf = live.continuation().native.wizards->effects.at(0);
    require(jEf.extended && jEf.extended->owner >= 2u && jEf.extended->hopsRemaining == 0u,
            "GAP-512B-35: Judgement with owner=-1 & flag54=4 must resolve Wandering owner");
  }

  // 5. GAP-512B-43 (0x00506290): Wraith spawns with specialVision == 100 (0x64).
  {
    auto live = encounter::createLive(prof, 1405);
    bool checkedWraith = false;
    for (const auto &a : live.continuation().world.creatures) {
      if (a.ai.active && a.ai.type == 13u) {
        require(a.specialVision == 100u,
                "GAP-512B-43: Wraith (species 13) must spawn with specialVision == 100 (0x64)");
        checkedWraith = true;
      }
    }
    require(checkedWraith, "Batch D: expected active Wraith in test encounter");
  }

  // 6. GAP-512B-53 (0x004ec8b0) & GAP-512B-55 (0x0046f3c0):
  //    enqueueCellCollapse deduplicates in c.native.collapseDeque; triggerUnsupportedDropsAndFalls
  //    gates layer z+1 on class94==0x10 and arms gravity (+0x222) on attached Fire/Gooey Blob effects.
  {
    auto live = encounter::createLive(prof, 1406);
    std::uint16_t solidKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 0x10) {
        solidKind = static_cast<std::uint16_t>(k);
        break;
      }
    }
    live.mutate([&](cs::Continuation &c) {
      c.native.collapseDeque.clear();
      const cs::model::Cell cA{5, 5, 2};
      require(encounter::enqueueCellCollapse(c, cA),
              "GAP-512B-55: first enqueueCellCollapse must enqueue cell");
      require(!encounter::enqueueCellCollapse(c, cA) && c.native.collapseDeque.size() == 1u,
              "GAP-512B-55: duplicate enqueueCellCollapse must deduplicate");

      // Place a Fire (spell 58 / ET 14) effect at (5, 5, 3) directly above cleared solid (5, 5, 2).
      auto &fireEf = c.native.wizards->effects.at(0);
      fireEf = {};
      fireEf.active = true;
      fireEf.generation = 1u;
      fireEf.spell = 58u;
      fireEf.placement.type = 14u;
      fireEf.placement.parameters[26] = 0u;
      fireEf.placement.parameters[27] = 5u;
      cs::NativeExtendedEffect fex;
      fex.kind = cs::NativeExtendedEffectKind::persistentZone;
      fex.origin = {5, 5, 3};
      fex.aim = {5, 5, 3};
      fex.pulseInterval = 1u;
      fex.remainingTicks = 20u;
      fireEf.extended = std::move(fex);

      encounter::triggerUnsupportedDropsAndFalls(c, prof, nullptr, {{cA, solidKind}});
      require(fireEf.placement.parameters[26] == 1u && fireEf.placement.parameters[27] == 0u,
              "GAP-512B-53: clearing class94==0x10 cell must arm gravity (+0x222=1, fallSpeed=0) on attached Fire at z+1");
    });
  }
}

void testFinal26GuardGapsParity(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1, 5, 21}, {{1, 0}, {21, 1}}, {33, 58, 70, 73});

  // 1. 0x0048ee40 (#67 G1): RicochetProjectile releaseOnExpire cell unlink guard.
  {
    auto live = encounter::createLive(prof, 1501);
    live.mutate([&](cs::Continuation &c) {
      cs::NativeWizardEffect eff{};
      eff.active = true;
      eff.spell = 73u;
      eff.projectile.remaining = 3u;
      eff.placement.cell = 17u;
      eff.placement.next = 9u;
      eff.placement.units = {64u, 64u, 32u};
      eff.movement.movement.motion.previousUnits = {64u, 64u, 32u};
      unsigned unlinkedCell = UINT32_MAX;
      (void)encounter::bounceType3Projectile(
          c, prof, eff, false, [&](unsigned cell) { unlinkedCell = cell; });
      require(unlinkedCell == UINT32_MAX && eff.placement.next == 9u,
              "0x0048ee4f releaseOnExpire==false must skip old cell unlink");
      eff.projectile.remaining = 3u;
      eff.placement.cell = 17u;
      (void)encounter::bounceType3Projectile(
          c, prof, eff, true, [&](unsigned cell) { unlinkedCell = cell; });
      require(unlinkedCell == 17u && eff.placement.next == mnm::reconstruction::NoEffect,
              "0x0048ee4f releaseOnExpire==true must unlink effect from previous cell");
    });
  }

  // 2. 0x0048ad20 (#88 G02/G03/G05/G07): Gooey Blob 2x2 mid-move relocation + sibling pool exhaustion.
  {
    auto live = encounter::createLive(prof, 1502);
    cs::Continuation c = live.continuation();
    {
      const auto dims = c.world.dimensions;
      auto &big = c.world.creatures.at(3);
      big.width = 2u;
      big.ai.active = true;
      big.ai.health = 100u;
      const m::Cell root{std::clamp(dims.x / 2, 2, dims.x - 4),
                         std::clamp(dims.y / 2, 2, dims.y - 4),
                         big.ai.position.z};
      big.ai.position = root;
      const std::size_t rootIdx =
          (std::size_t(root.z) * std::size_t(dims.y) + std::size_t(root.y)) *
              std::size_t(dims.x) +
          std::size_t(root.x);
      if (rootIdx < c.native.cells.size())
        c.native.cells[rootIdx].occupant = static_cast<std::uint16_t>(big.ai.slot + 1u);
      big.ai.motion = true;
      auto &seg = c.actions.segments.at(big.ai.slot);
      seg.cursor = 0u;
      seg.count = 1u;
      seg.route[0].position = {root.x + 1, root.y, root.z};

      auto &ws = *c.native.wizards;
      for (auto &ef : ws.effects) {
        ef.active = false;
        ef.extended.reset();
      }
      const std::size_t n = ws.effects.size();
      cs::NativeExtendedEffect fillerEx{};
      fillerEx.kind = cs::NativeExtendedEffectKind::persistentZone;
      fillerEx.source = 0u;
      fillerEx.owner = 0u;
      fillerEx.aim = {0, 0, 0};
      fillerEx.remainingTicks = 10u;
      fillerEx.pulseInterval = 1u;
      fillerEx.radius = 1u;
      for (std::size_t i = 0u; i + 2u < n; ++i) {
        ws.effects[i].active = true;
        ws.effects[i].generation = std::max(1u, ws.effects[i].generation);
        ws.effects[i].spell = 58u;
        ws.effects[i].extended = fillerEx;
      }
      auto &parent = ws.effects[0];
      parent.active = true;
      parent.generation = std::max(1u, parent.generation);
      parent.spell = 33u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.aim = root;
      ex.remainingTicks = 440u;
      ex.pulseInterval = 1u;
      ex.radius = 1u;
      ex.strength = 60;
      ex.hopsRemaining = 0u;
      ex.trailCells.push_back(root);
      parent.extended = ex;

      encounter::spell_detail::expandGooeyBlob2x2Footprint(c, prof, *parent.extended);
      require(parent.extended->aim == m::Cell{root.x + 1, root.y, root.z},
              "0x0048adbf/0x0048addb mid-move 2x2 must relocate parent to active route step");
      require(parent.extended->hopsRemaining == 2u,
              "0x0048af0f pool exhaustion must cap sibling reservation at 2 available slots");
      unsigned spawnedSibs = 0u;
      for (std::size_t i = n - 2u; i < n; ++i) {
        if (ws.effects[i].active && ws.effects[i].spell == 33u && ws.effects[i].extended) {
          require(ws.effects[i].extended->remainingTicks == 380u,
                  "0x0048af92 sibling EffectType 0x19 must inherit parentDur - SpellStrength (380)");
          ++spawnedSibs;
        }
      }
      require(spawnedSibs == 2u,
              "0x0048af92 must initialize exactly the 2 reserved non-null sibling Effect slots");
    }
  }

  // (e) Exact Chaos.exe 0x0051e890 (Creature::OnEffectCallback) live dispatch:
  //     G1 range check (<5 / >14), G2 event 5/14 block7c + localOwner color cue (12 for sp 13, 7 else),
  //     event 8 forced removal, and event 9 teleport delegation.
  {
    auto live = encounter::createLive(prof, 1503);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const unsigned slot = 3u;
      auto &actor = c.world.creatures.at(slot);
      const auto savedActor = actor;
      actor.ai.active = true;
      actor.ai.health = 100u;
      actor.ai.owner = 0;
      actor.ai.type = 13u; // species 13 -> color bit 12
      actor.block7c = 0u;
      // G1: out-of-range events return false without touching color mask.
      require(!encounter::dispatchCreatureEffectCallback(c, prof, commands, slot, 4u),
              "0x0051e8d5 event 4 outside 5..14 must return false");
      require(!encounter::dispatchCreatureEffectCallback(c, prof, commands, slot, 15u),
              "0x0051e8d5 event 15 outside 5..14 must return false");
      // G2 taken: block7c == 0 suppresses event 5/14 color cue.
      require(!encounter::dispatchCreatureEffectCallback(c, prof, commands, slot, 5u),
              "0x0051e8ef block7c==0 must suppress event 5 color cue");
      require((encounter::actorColorMask(c, slot) & ((1u << 12u) | (1u << 7u))) == 0u,
              "color mask must stay clear when block7c==0");
      // G2 fallthrough: block7c != 0 && owner == localOwner pushes bit 12 for species 13 and bit 7 for others.
      actor.block7c = 1u;
      require(encounter::dispatchCreatureEffectCallback(c, prof, commands, slot, 5u, {}, false, 0),
              "0x0051e8ef event 5 with block7c!=0 must push color bit 12 for species 13");
      require((encounter::actorColorMask(c, slot) & (1u << 12u)) != 0u,
              "species 13 event 5 must set color bit 12");
      actor.ai.type = 10u;
      require(encounter::dispatchCreatureEffectCallback(c, prof, commands, slot, 14u, {}, false, 0),
              "0x0051e8ef event 14 with block7c!=0 must push color bit 7 for non-13 species");
      require((encounter::actorColorMask(c, slot) & (1u << 7u)) != 0u,
              "non-13 species event 14 must set color bit 7");
      // Event 8: forced death/removal.
      require(encounter::dispatchCreatureEffectCallback(c, prof, commands, slot, 8u),
              "0x0051e930 event 8 must force removal");
      require(!actor.ai.active && actor.ai.health == 0u,
              "event 8 must deactivate creature and zero health");
      actor = savedActor;
    });
  }
}

void testHighValueLiveTailsParity(const std::filesystem::path &install) {
  // 1. 0x00468470 G02: Campaign non-player item pickup guard.
  //    In single-player (!multiplayer), non-player actors (owner != localOwner) may only
  //    pick up Food (0..6), Mana Sprite (19), and PoP (61) — blocking campaign ingredients,
  //    relics, scrolls, chests, and artefacts from being stolen by enemy AI.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{5, 0}, {1, 1}}, {});
    require(!prof.multiplayer, "single-player profile must default multiplayer=false");
    auto live = encounter::createLive(prof, 1601);
    live.mutate([&](cs::Continuation &c) {
      c.native.worldObjects.clear();
      const auto ePos = c.world.creatures[1].ai.position; // Enemy Wizard 1 (owner 1 != localOwner 0)
      const auto pPos = c.world.creatures[0].ai.position; // Player Wizard 0 (owner 0 == localOwner 0)
      c.world.creatures[1].ai.health = c.world.creatures[1].ai.maximumHealth / 2u;
      c.native.wizards->admission.resource[1] = 20u * 256u;

      auto spawnAt = [&](m::Cell pos, unsigned objType, cs::NativeWorldObjectKind cat,
                         unsigned mag = 0u, int ownerSentinel = -1) {
        cs::NativeWorldObject o{};
        o.active = true;
        o.objectType = objType;
        o.category = cat;
        o.position = pos;
        o.magnitude = mag;
        o.owner = ownerSentinel;
        return encounter::addWorldObject(c, o);
      };
      // Blocked for enemy AI in single-player:
      spawnAt(ePos, 99u, cs::NativeWorldObjectKind::manaArtifact);         // [0] Tincal ingredient
      spawnAt(ePos, 118u, cs::NativeWorldObjectKind::manaArtifact);        // [1] Campaign relic
      spawnAt(ePos, 53u, cs::NativeWorldObjectKind::manaArtifact, 1u);     // [2] Scroll 1
      spawnAt(ePos, 10u, cs::NativeWorldObjectKind::manaArtifact);         // [3] Thor's Hammer
      spawnAt(ePos, 50u, cs::NativeWorldObjectKind::chest, 20u, 1);        // [4] Unlocked chest
      // Allowed for enemy AI in single-player:
      spawnAt(ePos, 0u, cs::NativeWorldObjectKind::food, 25u);             // [5] Food
      spawnAt(ePos, 19u, cs::NativeWorldObjectKind::manaArtifact, 25u);    // [6] Mana Sprite
      // Allowed for player wizard in single-player:
      spawnAt(pPos, 99u, cs::NativeWorldObjectKind::manaArtifact);         // [7] Tincal for Player 0
    });
    live.step();
    const auto &afterSp = live.continuation();
    require(afterSp.native.worldObjects[0].active,
            "0x00468470 G02: enemy AI must not steal campaign ingredient (99) in single-player");
    require(afterSp.native.worldObjects[1].active,
            "0x00468470 G02: enemy AI must not steal campaign relic (118) in single-player");
    require(afterSp.native.worldObjects[2].active,
            "0x00468470 G02: enemy AI must not steal scroll (53) in single-player");
    require(afterSp.native.worldObjects[3].active,
            "0x00468470 G02: enemy AI must not steal artefact (10) in single-player");
    require(afterSp.native.worldObjects[4].active,
            "0x00468470 G02: enemy AI must not open chest (50) in single-player");
    require(!afterSp.native.worldObjects[5].active,
            "0x00468470 G02: enemy AI must still be allowed to pick up food (0..6)");
    require(!afterSp.native.worldObjects[6].active ||
                (afterSp.native.worldObjects[6].owner == 2 &&
                 afterSp.native.worldObjects[6].maximumHealth == 7u),
            "0x00468470 G02: enemy AI must still be allowed to pick up Mana Sprite (19)");
    require(!afterSp.native.worldObjects[7].active,
            "0x00468470 G02: local player wizard must still collect ingredient (99)");

    // Multiplayer (multiplayer = true): enemy AI wizard CAN pick up artefact (10).
    auto profMp = prof;
    profMp.multiplayer = true;
    auto liveMp = encounter::createLive(profMp, 1602);
    liveMp.mutate([&](cs::Continuation &c) {
      c.native.worldObjects.clear();
      cs::NativeWorldObject hammer{};
      hammer.active = true;
      hammer.objectType = 10u;
      hammer.category = cs::NativeWorldObjectKind::manaArtifact;
      hammer.position = c.world.creatures[1].ai.position;
      encounter::addWorldObject(c, hammer);
    });
    liveMp.step();
    require(!liveMp.continuation().native.worldObjects[0].active,
            "0x00468470 G02: enemy AI wizard must be allowed to pick up artefact (10) in multiplayer");
  }

  // 2. 0x004883f0 G01/G06/G07: SparseType3ProjectilePool::step live tails.
  //    - G01: SPELL_68 (0x44) bypasses creature collision; SPELL_34 (0x22) allows creator self-hit.
  //    - G06: EffectType 3 latches return 0 and completes all sub-steps vs non-type-3 immediate exit.
  //    - G07: EffectTypes {3, 23, 71} are range-exempt; EffectType 0x39 uses (OBJECT[10].Data1+1)<<5.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}}, {73});
    auto live = encounter::createLive(prof, 1603);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto base = c.world.creatures[0].ai.position;
      // Place 1x1 enemy Brownie (slot 3) 1 tile away from Wizard 0 on open ground.
      placeActorAt(c, prof, 3, {std::clamp(base.x + 1, 1, dims.x - 4), base.y, base.z});
      const auto &w0 = c.world.creatures[0];
      const auto &e3 = c.world.creatures[3];
      // Clear any blocking terrain around Wizard 0 and Brownie 3 so the ray stays in open air.
      for (int dz = 0; dz < 2 && base.z + dz < dims.z; ++dz) {
        for (int dy = -3; dy <= 3; ++dy) {
          for (int dx = -3; dx <= 3; ++dx) {
            const int tx = (base.x + dx + dims.x) % dims.x;
            const int ty = (base.y + dy + dims.y) % dims.y;
            const std::size_t idx =
                (std::size_t(base.z + dz) * std::size_t(dims.y) + std::size_t(ty)) *
                    std::size_t(dims.x) +
                std::size_t(tx);
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags &= ~0x4000u;
          }
        }
      }

      auto runShot = [&](unsigned effectType, unsigned kind, unsigned creator,
                         std::array<std::uint32_t, 3> fromSub,
                         std::array<std::uint32_t, 3> toSub,
                         unsigned iterations, unsigned maxSubRange,
                         unsigned initialChanges,
                         mnm::reconstruction::EffectPlacementRecord &outRec,
                         mnm::reconstruction::EffectCreatureTransitionState &outState) {
        std::array<std::uint32_t, 63> in{};
        in[0] = fromSub[0];
        in[1] = fromSub[1];
        in[2] = fromSub[2];
        in[3] = toSub[0];
        in[4] = toSub[1];
        in[5] = toSub[2];
        in[6] = creator;
        in[7] = UINT32_MAX;
        in[8] = kind;
        in[9] = iterations;
        in[20] = maxSubRange;
        mnm::encounter::initializeType3Projectile(c, in, outRec, outState.movement);
        outRec.type = effectType;
        outState.candidate = mnm::reconstruction::NoCreature;
        outState.movement.motion.changes = initialChanges;
        mnm::encounter::SparseType3ProjectilePool pool(c, 4u);
        pool.addSlot(0u, outRec, c);
        const unsigned res = pool.step(0u, outState, c, prof);
        outRec = pool.records()[0u];
        return res;
      };

      auto wrapFine = [](int v, int span) -> std::uint32_t {
        int m = v % span;
        return std::uint32_t(m < 0 ? m + span : m);
      };
      const int fx0 = w0.finePosition.x + w0.aimXY;
      const int fy0 = w0.finePosition.y + w0.aimXY;
      const int fz0 = w0.finePosition.z + std::min<int>(w0.aimZ, 10);
      const int fxT = e3.finePosition.x + e3.aimXY;
      const int fyT = e3.finePosition.y + e3.aimXY;
      const int fzT = e3.finePosition.z + std::min<int>(e3.aimZ, 10);
      const std::array<std::uint32_t, 3> fromW0{
          wrapFine(fx0, dims.x * 32), wrapFine(fy0, dims.y * 32),
          std::uint32_t(std::clamp(fz0, 0, dims.z * 16 - 1))};
      const std::array<std::uint32_t, 3> toPastE3{
          wrapFine(fx0 + 2 * (fxT - fx0), dims.x * 32),
          wrapFine(fy0 + 2 * (fyT - fy0), dims.y * 32),
          std::uint32_t(std::clamp(fzT, 0, dims.z * 16 - 1))};

      // (a) G01: SPELL_68 (0x44) skips creature scan and passes through enemy slot 3.
      mnm::reconstruction::EffectPlacementRecord r68{}, r73{};
      mnm::reconstruction::EffectCreatureTransitionState s68{}, s73{};
      const unsigned res68 = runShot(2u, 68u, 0u, fromW0, toPastE3, 64u, 512u, 0u, r68, s68);
      const unsigned res73 = runShot(2u, 73u, 0u, fromW0, toPastE3, 64u, 512u, 0u, r73, s73);
      require(res68 == 3u && r68.parameters[7] == UINT32_MAX,
              "0x0048843d G01: SPELL_68 (0x44) must bypass creature collision scan");
      require(res73 == 0u && r73.parameters[7] == 3u,
              "0x0048843d G01: non-0x44 projectile must hit intervening creature slot 3");

      // (b) G01: SPELL_34 (0x22) allows creator self-hit, whereas kind 73 skips creator.
      mnm::reconstruction::EffectPlacementRecord r34{}, rNoSelf{};
      mnm::reconstruction::EffectCreatureTransitionState s34{}, sNoSelf{};
      const unsigned res34 = runShot(2u, 34u, 0u, fromW0, toPastE3, 4u, 512u, 0u, r34, s34);
      const unsigned resNoSelf = runShot(2u, 73u, 0u, fromW0, toPastE3, 4u, 512u, 0u, rNoSelf, sNoSelf);
      require(res34 == 0u && r34.parameters[7] == 0u,
              "0x00488501 G01: SPELL_34 (0x22) must allow self-collision with creator");
      require(resNoSelf == 3u,
              "0x00488501 G01: non-0x22 projectile must skip creator self-collision");

      // (c) G06: EffectType 3 latches hit=0 and finishes all remaining sub-steps vs type 2 early break.
      mnm::reconstruction::EffectPlacementRecord rT3{};
      mnm::reconstruction::EffectCreatureTransitionState sT3{};
      const unsigned resT3 = runShot(3u, 73u, 0u, fromW0, toPastE3, 64u, 0u, 0u, rT3, sT3);
      require(resT3 == 0u && rT3.parameters[7] == 3u,
              "0x00488a61 G06: EffectType 3 must still return 0 and record hit target 3");
      require(sT3.movement.motion.changes > s73.movement.motion.changes,
              "0x00488a61 G06: EffectType 3 must continue remaining sub-steps after hit (unlike type 2)");

      // (d) G07: Range limit exempts types {3, 23, 71}; type 0x39 uses (OBJECT[10].Data1 + 1) << 5.
      auto runRange = [&](unsigned etype, unsigned initialChanges) {
        mnm::reconstruction::EffectPlacementRecord rr{};
        mnm::reconstruction::EffectCreatureTransitionState sr{};
        return runShot(etype, 68u, 0u, fromW0, toPastE3, 2u, 32u, initialChanges, rr, sr);
      };
      require(runRange(2u, 200u) == 4u,
              "0x00488b3f G07: standard projectile exceeding maxSubRange+32 must return 4");
      require(runRange(3u, 200u) == 3u && runRange(23u, 200u) == 3u && runRange(71u, 200u) == 3u,
              "0x00488ae6/0x00488b45/0x00488b4e G07: types {3, 23, 71} must be exempt from range cutoff");
      const auto *hammerSpec = prof.artifactCatalog.find(10u);
      const unsigned hammerLimit =
          (hammerSpec && hammerSpec->data1 > 0)
              ? ((unsigned(hammerSpec->data1) + 1u) << 5u)
              : 64u;
      require(runRange(0x39u, 200u) == 3u,
              "0x00488af2 G07: EffectType 0x39 must use OBJECT[10].Data1 range rather than tiny parameters[20]");
      require(runRange(0x39u, hammerLimit * 2u + 4u) == 4u,
              "0x00488af2 G07: EffectType 0x39 must return 4 once changes/2 > (OBJECT[10].Data1 + 1) << 5");
    });
  }
}

void testCastAdmissibilityAndCombatTailsParity(const std::filesystem::path &install) {
  // 1. 0x0057c730 CastManager::CheckCastAdmissible (G01/G03/G08) live wiring.
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{21, 0}, {21, 1}, {21, 1}},
                                {35, 46, 52, 74});
    auto live = encounter::createLive(prof, 1701);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto base = c.world.creatures[0].ai.position;
      // Clear a 9-tile open horizontal corridor East of Wizard 0 across chest height.
      for (int dx = 0; dx <= 9; ++dx) {
        const int tx = (base.x + dx) % dims.x;
        for (int dz = 0; dz < 3 && base.z + dz < dims.z; ++dz) {
          const std::size_t idx =
              (std::size_t(base.z + dz) * std::size_t(dims.y) + std::size_t(base.y)) *
                  std::size_t(dims.x) +
              std::size_t(tx);
          c.native.cells[idx].kind = 0u;
          c.native.cells[idx].flags &= ~0x4000u;
        }
      }
      auto snapDirectly = [&](unsigned slot, m::Cell p) {
        cs::NativeCreatureGeometry geom(c, prof.native);
        auto &a = c.world.creatures[slot];
        geom.reserve(a, a.ai.position, false);
        a.ai.position = p;
        geom.snap(a, p);
        geom.reserve(a, p, true);
      };
      // Move Wizard 1, Ally Troll (slot 2), and Enemy Troll B (slot 4) off the lane.
      snapDirectly(1u, {base.x, (base.y + 5) % dims.y, base.z});
      snapDirectly(2u, {base.x, (base.y + 3) % dims.y, base.z});
      snapDirectly(4u, {base.x, (base.y + 4) % dims.y, base.z});
      // Place Enemy Troll A (slot 3) exactly 4 tiles East along the open corridor.
      const m::Cell e3Pos{(base.x + 4) % dims.x, base.y, base.z};
      snapDirectly(3u, e3Pos);
      c.world.creatures[3].ai.visible[0] = 30;
      c.world.creatures[4].ai.visible[0] = 30;

      // (a) G01 (0x0057c827): Spell 52 (Raise Dead) on dead corpse snaps aim to corpse tile center.
      auto &corpse = c.world.creatures[2];
      corpse.ai.health = 0u;
      corpse.ai.active = true;
      corpse.ai.corpseA = 100u;
      require(encounter::checkPe32CastAdmissible(
                  c, prof, 0u, 52u, 2u, m::Cell{0, 0, 0}) == 0,
              "0x0057c827 G01: Raise Dead on dead corpse must snap aim to corpse tile center and return 0");
      corpse.ai.health = corpse.ai.maximumHealth;
      corpse.ai.corpseA = 0u;

      // (b) G03 (0x0057ca6f / 0x0057cac8): LOFType 1 (Gorgon Stare 46, lofType == 7u).
      require(prof.spellCfg[46].lofType == 7u, "expected SPELL_46 to have LOF_STRAIGHTCAST (7)");
      const int rcClear = encounter::checkPe32CastAdmissible(c, prof, 0u, 46u, 3u, e3Pos);
      require(rcClear == 0,
              ("0x0057cac8 G03: clear LOFType 1 shot to visible enemy must return 0 (got " +
                  std::to_string(rcClear) + ")").c_str());
      c.world.creatures[3].ai.visible[0] = 0;
      const int rcHidden = encounter::checkPe32CastAdmissible(c, prof, 0u, 46u, 3u, e3Pos);
      require(rcHidden == 5,
              ("0x0057ca6f G03: unseen LOFType 1 actor target must return 5 (got " +
                  std::to_string(rcHidden) + ")").c_str());
      c.world.creatures[3].ai.visible[0] = 30;

      // Intervening solid terrain wall (3 cells tall, covering wizard chest height)
      // mid-corridor -> return 6 (rayRc == 3).
      const int midX = (base.x + 2) % dims.x;
      const int midY = base.y;
      std::uint16_t solidTid = 1u;
      for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10) {
          solidTid = std::uint16_t(k);
          break;
        }
      }
      std::vector<std::tuple<std::size_t, std::uint16_t, std::uint16_t>> savedWall;
      for (int dz = 0; dz < 3 && base.z + dz < dims.z; ++dz) {
        const std::size_t idx =
            (std::size_t(base.z + dz) * std::size_t(dims.y) + std::size_t(midY)) *
                std::size_t(dims.x) +
            std::size_t(midX);
        savedWall.emplace_back(idx, c.native.cells[idx].kind, c.native.cells[idx].flags);
        c.native.cells[idx].kind = solidTid;
        c.native.cells[idx].flags |= 0x4000u;
      }
      const int rcWall = encounter::checkPe32CastAdmissible(c, prof, 0u, 46u, 3u, e3Pos);
      require(rcWall == 6,
              ("0x0057cac8 G03: terrain voxel blocking LOFType 1 ray must return 6 (got " +
                  std::to_string(rcWall) + ")").c_str());
      for (const auto &[idx, k, f] : savedWall) {
        c.native.cells[idx].kind = k;
        c.native.cells[idx].flags = f;
      }

      // Intervening ally at (midX, midY, base.z) -> return 2 (rayRc == 4);
      // intervening hostile at same cell -> return 3 (rayRc == 5).
      snapDirectly(2u, {midX, midY, base.z});
      const int rcAlly = encounter::checkPe32CastAdmissible(c, prof, 0u, 46u, 3u, e3Pos);
      require(rcAlly == 2,
              ("0x0057cac8 G03: intervening allied creature on LOFType 1 ray must return 2 (got " +
                  std::to_string(rcAlly) + ")").c_str());
      snapDirectly(2u, {base.x, (base.y + 3) % dims.y, base.z});
      snapDirectly(4u, {midX, midY, base.z});
      const int rcHostile = encounter::checkPe32CastAdmissible(c, prof, 0u, 46u, 3u, e3Pos);
      require(rcHostile == 3,
              ("0x0057cac8 G03: intervening hostile creature on LOFType 1 ray must return 3 (got " +
                  std::to_string(rcHostile) + ")").c_str());
      snapDirectly(4u, {base.x, (base.y + 4) % dims.y, base.z});

      // (c) G08 (0x0057ce21): ground-target AllowedTargets 0x20/0x2c requires flags_b0 & 8;
      //     creature-only AllowedTargets rejects ground target & wrong allegiance.
      std::uint16_t walkableTid = 0u, nonWalkableTid = 0u;
      for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
        const bool b8 = (prof.native.terrain[k].flags_b0 & 8u) != 0u;
        if (b8 && walkableTid == 0u)
          walkableTid = std::uint16_t(k);
        if (!b8 && nonWalkableTid == 0u)
          nonWalkableTid = std::uint16_t(k);
      }
      require(walkableTid != 0u && nonWalkableTid != 0u,
              "expected both flags_b0&8 and !(flags_b0&8) terrain defs in catalog");
      const m::Cell testGround{std::clamp(base.x + 2, 1, dims.x - 2), base.y, base.z};
      const std::size_t tgIdx =
          (std::size_t(testGround.z) * std::size_t(dims.y) + std::size_t(testGround.y)) *
              std::size_t(dims.x) +
          std::size_t(testGround.x);
      // Force synthetic mask 0x20 on spell 35 to test exact flags_b0 & 8 gate.
      c.native.wizards->spellMeta[35].allowedTargets = 0x20u;
      c.native.cells[tgIdx].kind = nonWalkableTid;
      require(encounter::checkPe32CastAdmissible(c, prof, 0u, 35u, std::nullopt, testGround) == 4,
              "0x0057ce21 G08: mask 0x20 on tile lacking flags_b0 & 8 must return 4");
      c.native.cells[tgIdx].kind = walkableTid;
      require(encounter::checkPe32CastAdmissible(c, prof, 0u, 35u, std::nullopt, testGround) == 0,
              "0x0057ce21 G08: mask 0x20 on tile with flags_b0 & 8 must return 0");
      // Creature-only enemy spell (46, mask 0x04) on ground or on ally -> return 4.
      c.native.wizards->spellMeta[46].allowedTargets = 0x04u;
      require(encounter::checkPe32CastAdmissible(c, prof, 0u, 46u, std::nullopt, testGround) == 4,
              "0x0057ce21 G08: creature-only spell without actor target must return 4");
      require(encounter::checkPe32CastAdmissible(c, prof, 0u, 46u, 2u, c.world.creatures[2].ai.position) == 4,
              "0x0057ce21 G08: enemy-only spell targeting allied creature must return 4");
    });
  }

  // 2. 0x00506d30 G05/G08 (Combat::remove): non-illusion wizard removal snapshots local-player
  //    inventory, tears down owner totems & surviving minions, and recursively releases
  //    same-species wizard illusions without touching rival real wizards.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}, {1, 0}}, {69});
    auto live = encounter::createLive(prof, 1702);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto &w0 = c.world.creatures[0];
      auto &w1 = c.world.creatures[1];
      auto &allyMinion = c.world.creatures[2];
      // Put an item in Player Wizard 0's inventory for G05 snapshot check.
      w0.inventory[0] = {10u, 1u, 2u, 1u};
      w0.inventoryCount = 1u;
      // Turn owner-0 guard slot 4 into an active wizard illusion (block7c = 1, type = w0.ai.type) for G08.
      auto &wizIllusion = c.world.creatures[4];
      wizIllusion.ai.active = true;
      wizIllusion.ai.health = 50u;
      wizIllusion.ai.maximumHealth = 50u;
      wizIllusion.ai.owner = w0.ai.owner;
      wizIllusion.ai.type = w0.ai.type;
      wizIllusion.ai.kind = w0.ai.kind;
      wizIllusion.width = w0.width;
      wizIllusion.height = w0.height;
      wizIllusion.movementKind = w0.movementKind;
      wizIllusion.block7c = 1u;
      // Place an active Totem of Life (69) owned by Owner 0.
      auto &totemEf = c.native.wizards->effects.at(0);
      totemEf = {};
      totemEf.active = true;
      totemEf.generation = 1u;
      totemEf.spell = 69u;
      cs::NativeExtendedEffect tex{};
      tex.kind = cs::NativeExtendedEffectKind::totem;
      tex.source = 0u;
      tex.owner = 0u;
      tex.origin = w0.ai.position;
      tex.aim = w0.ai.position;
      tex.remainingTicks = 200u;
      tex.pulseInterval = 10u;
      totemEf.extended = tex;

      // Enable Quick Battle / Multiplayer mode (0x00689920 != 0) to verify cascade-kill.
      c.native.wizards->quickBattleRuntimes.emplace_back();
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.death.remove(w0);

      const auto snapInv = encounter::lastRemovedPlayerWizardInventory(c);
      require(!snapInv.empty() && snapInv[0].available != 0u && snapInv[0].kind == 10u,
              "0x00506e73 G05: Combat::remove on local player wizard must snapshot inventory");
      require(!totemEf.active,
              "0x00506d30 G05: Combat::remove on non-illusion wizard must tear down owned totems");
      require(allyMinion.ai.health == 0u,
              "0x00506d30 G05: Combat::remove on non-illusion wizard must cascade-kill surviving minions");
      require(!wizIllusion.ai.active && wizIllusion.ai.health == 0u,
              "0x00507022 G08: Combat::remove on non-illusion wizard must recursively release same-species illusions");
      require(w1.ai.active && w1.ai.health > 0u,
              "0x00507022 G08: rival non-illusion wizard must NOT be released");
    });
  }

  // 3. 0x00520100 G05/G06 (performCreatureExplosion): exact (dist3D/4) < (damage/falloff)
  //    linear falloff and 0x4e1db0 throw-arc LOS occlusion.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}, {1, 1}, {1, 1}, {1, 1}}, {90});
    auto live = encounter::createLive(prof, 1703);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const auto dims = c.world.dimensions;
      const auto center = c.world.creatures[2].ai.position;
      // Clear open air around explosion center in [-8, +8] along X and [-3, +3] along Y.
      for (int dz = 0; dz < 4 && center.z + dz < dims.z; ++dz) {
        for (int dy = -3; dy <= 3; ++dy) {
          for (int dx = -8; dx <= 8; ++dx) {
            const int tx = (center.x + dx + dims.x) % dims.x;
            const int ty = (center.y + dy + dims.y) % dims.y;
            const std::size_t idx =
                (std::size_t(center.z + dz) * std::size_t(dims.y) + std::size_t(ty)) *
                    std::size_t(dims.x) +
                std::size_t(tx);
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags &= ~0x4000u;
          }
        }
      }
      auto snapDirectly = [&](unsigned slot, m::Cell p) {
        cs::NativeCreatureGeometry geom(c, prof.native);
        auto &a = c.world.creatures[slot];
        geom.reserve(a, a.ai.position, false);
        a.ai.position = p;
        geom.snap(a, p);
        geom.reserve(a, p, true);
        a.ai.health = a.ai.maximumHealth = 100u;
      };
      // damage = 40, falloff = 10 -> maxSteps = 4.
      // Slot 3 at dx=+1: dist3D=2, steps=0 -> dealt = 40 (HP 100 -> 60).
      // Slot 4 at dx=+2: dist3D=4, steps=1 -> dealt = 30 (HP 100 -> 70).
      // Slot 5 at dx=+8: dist3D=16, steps=4 >= maxSteps -> dealt = 0 (HP 100).
      // Slot 6 at dx=-2 behind full-height solid wall at dx=-1 -> LOS blocked, dealt = 0 (HP 100).
      snapDirectly(3u, {(center.x + 1) % dims.x, center.y, center.z});
      snapDirectly(4u, {(center.x + 2) % dims.x, center.y, center.z});
      snapDirectly(5u, {(center.x + 8) % dims.x, center.y, center.z});
      snapDirectly(6u, {(center.x + dims.x - 2) % dims.x, center.y, center.z});
      // Build full-height wall column at dx=-1 to occlude 0x4e1db0 throw arc to slot 6.
      const int wallX = (center.x + dims.x - 1) % dims.x;
      for (int z = 0; z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(center.y)) *
                std::size_t(dims.x) +
            std::size_t(wallX);
        c.native.cells[idx].flags |= 0x4000u;
      }

      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      encounter::performCreatureExplosion(c, prof, fx, 0u, 2u, /*damage=*/40,
                                          /*radius=*/4u, /*falloff=*/10);
      require(c.world.creatures[3].ai.health == 60u,
              "0x00520339 G05: victim at steps=0 must take exact full damage (40 -> 60 HP)");
      require(c.world.creatures[4].ai.health == 70u,
              "0x00520339 G05: victim at steps=1 with falloff=10 must take exact 30 damage (70 HP)");
      require(c.world.creatures[5].ai.health == 100u,
              "0x00520339 G05: victim at steps >= damage/falloff must take 0 damage");
      require(c.world.creatures[6].ai.health == 100u,
              "0x005203dd G06: victim occluded by wall blocking 0x4e1db0 throw arc must take 0 damage");
    });
  }

  // 4. 0x004908a0 G08 (Aura spell-journal discovery): Pestilence (65), Totem of Fear (91),
  //    and Lorelei (92) record local-player spell discovery with dedup and emit cue auxArg=5.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}}, {65, 91, 92});
    auto live = encounter::createLive(prof, 1704);
    auto runAura = [&](unsigned spellId) {
      live.mutate([&](cs::Continuation &c) {
        const auto p2 = c.world.creatures[2].ai.position; // owner 0 == localOwner
        c.world.creatures[2].ai.bravery = 0u;
        c.world.creatures[2].block723 = 0u;
        c.world.creatures[2].block71c = 0u;
        c.world.creatures[2].blockDE3 = 0u;
        c.execution[2].block962 = 0u;
        c.execution[2].block963 = 0u;
        c.maintenance[2].status114 = 0u;
        c.maintenance[2].status819 = 0u;
        auto &ef = c.native.wizards->effects.at(0);
        ef = {};
        ef.active = true;
        ef.generation = 1u;
        ef.spell = spellId;
        cs::NativeExtendedEffect ex{};
        ex.kind = spellId == 65u ? cs::NativeExtendedEffectKind::persistentZone
                                 : cs::NativeExtendedEffectKind::totem;
        ex.source = 1u;
        ex.owner = 1u;
        ex.origin = p2;
        ex.aim = p2;
        ex.radius = 6u;
        ex.strength = 5000;
        ex.pulseInterval = 1u;
        ex.pulseCounter = 0u;
        ex.remainingTicks = 10u;
        ef.extended = ex;
      });
      for (int t = 0; t < 2; ++t)
        live.step();
    };
    live.mutate([&](cs::Continuation &c) { encounter::drainSimulationCues(c); });
    runAura(65u);
    runAura(65u); // repeated pulse must deduplicate
    runAura(91u);
    runAura(92u);
    const auto journal = encounter::spellJournalState(live.continuation());
    require(journal.discoveredSpells[65] == 1u &&
                journal.discoveredSpells[91] == 1u &&
                journal.discoveredSpells[92] == 1u,
            "0x00490e1f G08: live Pestilence (65), Totem of Fear (91), and Lorelei (92) pulses must record player spell discovery");
    require(journal.popupQueue.size() == 3u,
            "0x00490e1f G08: spell-journal discovery must deduplicate repeated pulses to exactly 3 popups");
    bool sawDiscoveryCue = false;
    for (const auto &cue : encounter::simulationCues(live.continuation())) {
      if (cue.kind == encounter::SimulationCueKind::visibilityNotice &&
          cue.auxArg == 5u && cue.spellOrCueId == 65u)
        sawDiscoveryCue = true;
    }
    require(sawDiscoveryCue,
            "0x00490e1f G08: aura spell discovery must emit notification cue with auxArg == 5");
  }

  // 5. #50 0x004e1740 Map::TraceStraightCastRay G04:
  //    Active Magic Mist (EffectType 0xa / SPELL_77) along a clear ray adds
  //    SPELL[77].Data1 (ds:0x6becc6) attenuation per entered mist cell, turning a
  //    clear shot (rc == 0) into out-of-range (rc == 1).
  {
    auto prof = makeTestProfile(install, {1, 5}, {{5, 0}, {1, 1}}, {77});
    auto live = encounter::createLive(prof, 1891);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      const auto d = c.world.dimensions;
      const int txCell = std::clamp(w0.x + 4, 1, d.x - 2);
      for (int x = w0.x; x <= txCell; ++x) {
        for (int z = w0.z; z <= std::min(d.z - 1, w0.z + 2); ++z) {
          auto &cl = c.native.cells[(std::size_t(z) * std::size_t(d.y) + std::size_t(w0.y)) *
                                        std::size_t(d.x) +
                                    std::size_t(x)];
          cl.kind = 0u;
          cl.occupant = 0xffffu;
          cl.flags &= static_cast<std::uint16_t>(~0x4000u);
        }
      }
      const std::array<std::int32_t, 3> tgtFine{
          txCell * 32 + 16, w0.y * 32 + 16, w0.z * 16 + c.world.creatures[0].aimZ};
      const int clearRc = encounter::tracePe32StraightCastRay(
          c, prof, 0u, tgtFine, 160, UINT32_MAX);
      require(clearRc == 0,
              "0x004e1740 G04 baseline: unobstructed 4-tile straight ray within range 160 must return 0");
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 77u;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.owner = 1u;
      ex.source = 1u;
      ex.origin = {w0.x + 2, w0.y, w0.z};
      ex.aim = {w0.x + 2, w0.y, w0.z};
      ex.radius = 2u;
      ex.remainingTicks = 60u;
      ex.trailCells = {{w0.x + 1, w0.y, w0.z}, {w0.x + 2, w0.y, w0.z}, {w0.x + 3, w0.y, w0.z}};
      ef.extended = std::move(ex);
      const int mistRc = encounter::tracePe32StraightCastRay(
          c, prof, 0u, tgtFine, 160, UINT32_MAX);
      require(mistRc == 1,
              "0x004e19b7 G04: Magic Mist (SPELL_77) along straight ray must add fog attenuation and return 1 (out of range)");
      ef.active = false;
      ef.extended.reset();
    });
  }
}

void testBatches123LiveParity(const std::filesystem::path &install) {
  // 1. Batch 1a/1b: 0x004e1740 (#50 G04) Magic Mist attenuation + 0x00515620 (#32 G8)
  //    direct-fire raycast accepts code 0 or 5 (intervening hostile) and rejects ally (4).
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{21, 0}, {21, 1}, {21, 1}}, {46, 77});
    auto live = encounter::createLive(prof, 1801);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto base = c.world.creatures[0].ai.position;
      for (int dx = 0; dx <= 8; ++dx) {
        const int tx = (base.x + dx) % dims.x;
        for (int dz = 0; dz < 3 && base.z + dz < dims.z; ++dz) {
          const std::size_t idx =
              (std::size_t(base.z + dz) * std::size_t(dims.y) + std::size_t(base.y)) *
                  std::size_t(dims.x) +
              std::size_t(tx);
          c.native.cells[idx].kind = 0u;
          c.native.cells[idx].flags &= ~0x4000u;
        }
      }
      auto snapDirectly = [&](unsigned slot, m::Cell p) {
        cs::NativeCreatureGeometry geom(c, prof.native);
        auto &a = c.world.creatures[slot];
        geom.reserve(a, a.ai.position, false);
        a.ai.position = p;
        geom.snap(a, p);
        geom.reserve(a, p, true);
      };
      snapDirectly(1u, {base.x, (base.y + 5) % dims.y, base.z});
      snapDirectly(2u, {base.x, (base.y + 3) % dims.y, base.z}); // ally Troll
      snapDirectly(4u, {base.x, (base.y + 4) % dims.y, base.z}); // enemy Troll B
      const m::Cell e3Pos{(base.x + 5) % dims.x, base.y, base.z};
      snapDirectly(3u, e3Pos); // enemy Troll A
      c.world.creatures[3].ai.visible[0] = 30;
      c.world.creatures[4].ai.visible[0] = 30;

      const auto &e3 = c.world.creatures[3];
      const std::array<std::int32_t, 3> tgtFine{
          e3.finePosition.x + e3.aimXY,
          e3.finePosition.y + e3.aimXY,
          e3.finePosition.z + e3.aimZ};
      // Clear shot at range 6 tiles (192 fine) -> 0.
      require(encounter::tracePe32StraightCastRay(c, prof, 0u, tgtFine, 192, 3u) == 0,
              "0x004e1740 G04: unobstructed ray within 192 fine units must return 0");
      // Place Magic Mist (spell 77) at midpoint covering 3 tiles along the lane:
      // each entered mist cell adds 100 to distSteps -> distSteps/2 >= 192 -> return 1!
      auto &mistEf = c.native.wizards->effects.at(0);
      mistEf = {};
      mistEf.active = true;
      mistEf.generation = 1u;
      mistEf.spell = 77u;
      cs::NativeExtendedEffect mex{};
      mex.kind = cs::NativeExtendedEffectKind::persistentZone;
      mex.owner = 1u;
      mex.source = 1u;
      mex.origin = {(base.x + 2) % dims.x, base.y, base.z + 1};
      mex.aim = mex.origin;
      mex.radius = 2u;
      mex.remainingTicks = 50u;
      mex.pulseInterval = 10u;
      mistEf.extended = mex;
      require(encounter::tracePe32StraightCastRay(c, prof, 0u, tgtFine, 192, 3u) == 1,
              "0x004e1740 G04: Magic Mist attenuation must exhaust ray range and return 1");
      mistEf.active = false;
      mistEf.extended.reset();

      // 0x00515620 G8: direct-fire creature shot (spell 98, ballisticMode=false)
      // accepts intervening hostile (rayRc == 5 -> true) and rejects ally (rayRc == 4 -> false).
      const auto &w0 = c.world.creatures[0];
      const std::array<std::int32_t, 3> originSub{
          w0.finePosition.x + w0.aimXY,
          w0.finePosition.y + w0.aimXY,
          w0.finePosition.z + w0.aimZ};
      const m::Cell midCell{(base.x + 2) % dims.x, base.y, base.z};
      snapDirectly(4u, midCell); // hostile blocker
      require(encounter::hasClearProjectileShotFrom(
                  c, prof, 0u, 3u, 98u, originSub, /*ballisticMode=*/false),
              "0x00515620 G8: direct-fire shot with intervening hostile (rayRc==5) must return true");
      snapDirectly(4u, {base.x, (base.y + 4) % dims.y, base.z});
      snapDirectly(2u, midCell); // allied blocker
      require(!encounter::hasClearProjectileShotFrom(
                  c, prof, 0u, 3u, 98u, originSub, /*ballisticMode=*/false),
              "0x00515620 G8: direct-fire shot with intervening ally (rayRc==4) must return false");
      snapDirectly(2u, {base.x, (base.y + 3) % dims.y, base.z});
    });
  }

  // 2. Batch 1c/1d: 0x004908a0 (#21 G01/G03) rolling cursor & Data1 3D range,
  //    0x004912d0 (#54 G07) Totem of Life journal discovery, and 0x0048b0f0 (#04 G07)
  //    totem warmup disruption mana refund.
  {
    auto prof = makeTestProfile(install, {1, 5}, {{1, 0}, {1, 1}}, {65, 69, 91});
    auto live = encounter::createLive(prof, 1802);
    live.mutate([&](cs::Continuation &c) {
      const auto p2 = c.world.creatures[2].ai.position;
      // Spawn active Pestilence (65) with cursor = 0, appliedCount = 1 (post-warmup).
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 65u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 1u;
      ex.owner = 1u;
      ex.origin = p2;
      ex.aim = p2;
      ex.radius = 6u;
      ex.strength = 500;
      ex.appliedCount = 1u;
      ex.hopsRemaining = 0u;
      ex.pulseInterval = 12u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 20u;
      ef.extended = ex;
    });
    live.step();
    const unsigned cursor1 = live.continuation().native.wizards->effects[0].extended->hopsRemaining;
    const unsigned counter1 = live.continuation().native.wizards->effects[0].extended->pulseCounter;
    require(cursor1 > 0u && counter1 == 0u,
            "0x004908a0 G01: Pestilence under originalRules must advance rolling batch cursor every tick");
    live.step();
    const unsigned cursor2 = live.continuation().native.wizards->effects[0].extended->hopsRemaining;
    require(cursor2 > cursor1,
            "0x004908a0 G01: second tick must advance Pestilence rolling batch cursor further");

    // 0x004912d0 (#54 G07): Totem of Life (69) healing wounded local-player ally records spell journal.
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->effects[0].active = false;
      c.native.wizards->effects[0].extended.reset();
      auto &ally = c.world.creatures[2];
      ally.ai.health = std::max(1u, ally.ai.maximumHealth / 2u);
      auto &ef = c.native.wizards->effects.at(1);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 69u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = ally.ai.position;
      ex.aim = ally.ai.position;
      ex.radius = 8u;
      ex.damage = 12;
      ex.appliedCount = 1u;
      ex.pulseInterval = 50u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 20u;
      ef.extended = ex;
    });
    live.step();
    const auto journal = encounter::spellJournalState(live.continuation());
    require(journal.discoveredSpells[69] == 1u,
            "0x004912d0 G07: Totem of Life heal pulse must record local-player spell-journal discovery");

    // 0x0048b0f0 (#04 G07): Totem warmup disruption refunds mana and destroys the effect.
    unsigned manaBefore = 0u;
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->effects[1].active = false;
      c.native.wizards->effects[1].extended.reset();
      auto &ws = *c.native.wizards;
      ws.admission.resource.at(0) = 100u * 256u;
      manaBefore = ws.admission.resource.at(0);
      const auto p2 = c.world.creatures[2].ai.position; // occupied by living creature!
      auto &ef = ws.effects.at(2);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 91u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = p2;
      ex.aim = p2;
      ex.appliedCount = 0u;
      ex.pulseInterval = 25u;
      ex.pulseCounter = 10u; // sliceIdx = 0, occupied by creature -> aborts warmup!
      ex.remainingTicks = 60u;
      ef.extended = ex;
    });
    live.step();
    const auto &wsAfter = *live.continuation().native.wizards;
    require(!wsAfter.effects[2].active && wsAfter.admission.resource.at(0) > manaBefore,
            "0x0048b0f0 G07: disrupted totem warmup must refund mana and destroy the effect");
  }

  // 3. Batch 3: 0x005093e0 (#116 G02/G05) ClearOccupancy flags&0x83 guard and y==1 clear,
  //    plus 0x0051f270 (#40 G6) pe32ConePushbackSpecialState.
  {
    require(!game::pe32ConePushbackSpecialState(0u, 1u) &&
                game::pe32ConePushbackSpecialState(1u, 1u) &&
                game::pe32ConePushbackSpecialState(0u, 14u),
            "0x0051f485 G6: pe32ConePushbackSpecialState must hold iff block723 != 0 || behavior == 14");

    auto prof = makeTestProfile(install, {1, 17}, {{17, 0}, {1, 1}}, {});
    auto live = encounter::createLive(prof, 1803);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      auto &troll = c.world.creatures[2]; // 2x2 Dragon
      require(troll.width == 2u, "expected 2x2 Dragon for ClearOccupancy test");
      cs::NativeCreatureGeometry geom(c, prof.native);
      const auto p = troll.ai.position;
      const std::size_t idx00 =
          (std::size_t(p.z) * std::size_t(dims.y) + std::size_t(p.y)) * std::size_t(dims.x) +
          std::size_t(p.x);
      const std::size_t idx01 =
          (std::size_t(p.z) * std::size_t(dims.y) + std::size_t((p.y + 1) % dims.y)) *
              std::size_t(dims.x) +
          std::size_t(p.x);
      // Clear flags & 0x83 on (0,0) while leaving occupant == troll.slot + 1:
      // 0x00509435 G02 must leave (0,0) occupant untouched, while 0x0050951b G05
      // still clears (0,1) unconditionally!
      const auto savedFlags00 = c.native.cells[idx00].flags;
      c.native.cells[idx00].flags &= std::uint16_t(~0x83u);
      geom.reserve(troll, p, false);
      require(c.native.cells[idx00].occupant == troll.ai.slot + 1u,
              "0x00509435 G02: y==0 cell lacking flags&0x83 must be left untouched on ClearOccupancy");
      require(c.native.cells[idx01].occupant == 0xffffu &&
                  (c.native.cells[idx01].flags & 3u) == 0u,
              "0x0050951b G05: y==1 column of 2x2 creature must clear unconditionally");
      // Restore valid occupancy so session validation remains clean.
      c.native.cells[idx00].flags = savedFlags00;
      geom.reserve(troll, p, false);
      geom.reserve(troll, p, true);
    });
  }
}

// 36. Live Combat, Spell, AI, Ballistics & Placement Parity Batch
void testCombatAiAndPlacementBatchParity(const std::filesystem::path &install) {
  // 1. 0x0050d060 (#99 G3) forced stun bypasses behavior 15/16 via f.flight.stun,
  //    0x00518420 (#90 G2) prepareAutonomyInteraction disengages incoming melee counter,
  //    and 0x00519330 (#37 G07) Guardian threatReachesActor uses strict < on fine 3D range.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {70});
    auto live = encounter::createLive(prof, 1901);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);

      // #99 G3: forced stun via f.flight.stun
      auto &actor = c.world.creatures[2];
      actor.ai.behavior = 15u;
      actor.mode = 0u;
      fx.flight.stun(actor, 20u, 1u, 0u);
      require(actor.ai.behavior == 15u && actor.mode == 0u,
              "0x0050d060 G3: non-forced stun must be ignored during behavior 15");
      fx.flight.stun(actor, 20u, 1u, 1u);
      require(actor.ai.behavior == 8u && actor.mode == 1u,
              "0x0050d060 G3: forced flight stun must bypass behavior 15 immunity");

      // #90 G2: prepareInteraction melee disengagement
      actor.ai.behavior = 1u;
      actor.mode = 0u;
      actor.ai.engaged = 1u;
      actor.ai.action = 10u;
      actor.ai.target = 3;
      auto &enemy = c.world.creatures[3];
      enemy.ai.incoming = 2u;
      fx.autonomy.prepareInteraction(actor);
      require(actor.ai.engaged == 0u && enemy.ai.incoming == 1u,
              "0x00518420 G2: prepareInteraction must disengage melee and decrement target incoming");

      // #37 G07: strict < on Guardian 3D fine range
      c.native.wizards->economy.originalRules = true;
      const int rangeTiles =
          (prof.spellCfg[70u].loaded && prof.spellCfg[70u].data1 > 0)
              ? prof.spellCfg[70u].data1
              : 10;
      const auto p = actor.ai.position;
      m::AiThreat exactEdge{};
      exactEdge.spell = 70u;
      exactEdge.owner = 1;
      exactEdge.position = {(p.x + rangeTiles) % c.world.dimensions.x, p.y, p.z};
      require(!fx.autonomy.geometry.threatReaches(actor, exactEdge),
              "0x00519670 G07: exact rangeTiles*32 boundary must return false (strict <)");
      m::AiThreat inside = exactEdge;
      inside.position = {(p.x + rangeTiles - 1) % c.world.dimensions.x, p.y, p.z};
      require(fx.autonomy.geometry.threatReaches(actor, inside),
              "0x00519670 G07: tile strictly inside Guardian range must return true");
    });
  }

  // 2. 0x00490ed0 (#20 G07) Guardian Totem records spell-journal discovery on fire.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {70});
    auto live = encounter::createLive(prof, 1902);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = true;
      c.world.localOwner = 0;
      const auto pTarget = c.world.creatures[2].ai.position; // owner 0 Brownie
      const m::Cell totemCell{(pTarget.x + 2) % c.world.dimensions.x, pTarget.y, pTarget.z};
      auto &ef = ws.effects[0];
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 70u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.owner = 1u; // hostile to local owner 0
      ex.source = 1u;
      ex.origin = totemCell;
      ex.aim = totemCell;
      ex.radius = 10u;
      ex.damage = 5;
      ex.pulseInterval = 50u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 100u;
      ex.hopsRemaining = 0u;
      ex.appliedCount = 1u;
      ex.resolved = true;
      ef.extended = ex;
    });
    live.step();
    const auto journal = encounter::spellJournalState(live.continuation());
    require(journal.discoveredSpells[70] == 1u,
            "0x00490ed0 G07: Guardian Totem firing on local-player unit must record spell 70 discovery");
  }

  // 3. 0x00412630 (#52 G06) AiCollectSlothConeTargets toroidal seam wrapping.
  {
    const game::Pe32AiGridCell caster{30, 10, 4};
    const game::Pe32AiGridCell aim{31, 10, 4};
    const std::vector<game::Pe32AiSlothCandidate> cands = {
        {10u, 1, 10, 4, false},  // 2 tiles forward across x=32 seam
        {11u, 27, 10, 4, false}, // behind caster
    };
    const auto wrapped =
        game::pe32AiCollectSlothConeTargets(caster, aim, 5, cands, 32, 32);
    require(wrapped.size() == 1u && wrapped[0] == 10u,
            "0x0041287c G06: toroidal Sloth cone must hit targets across map seam");
  }

  // 4. 0x005159c0 (#31 G08) ResolveRangedHit excludes species 8 & 20 from ranged XP.
  {
    auto prof = makeTestProfile(install, {8, 21}, {{8, 0}, {21, 1}}, {});
    auto live = encounter::createLive(prof, 1904);
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      placeActorAt(c, prof, 2, {10, 10, 4}); // species 8 (Black Dog)
      placeActorAt(c, prof, 3, {12, 10, 4}); // species 21 (enemy Troll)
      auto &dog = c.world.creatures[2];
      auto &troll = c.world.creatures[3];
      troll.ai.health = troll.ai.maximumHealth = 400u;
      if (c.native.projectiles.empty())
        c.native.projectiles.resize(4);
      auto &pr = c.native.projectiles[0];
      pr = {};
      pr.active = true;
      pr.generation = 1u;
      pr.attacker = 2u;
      pr.target = 3u;
      pr.owner = 0;
      pr.spell = 99u; // non-gaze ranged projectile path
      pr.damage = 25;
      pr.remaining = 20u;
      std::array<std::uint32_t, 63> input{};
      input[0] = unsigned(dog.finePosition.x + dog.aimXY);
      input[1] = unsigned(dog.finePosition.y + dog.aimXY);
      input[2] = unsigned(dog.finePosition.z + dog.aimZ);
      input[3] = unsigned(troll.finePosition.x + troll.aimXY);
      input[4] = unsigned(troll.finePosition.y + troll.aimXY);
      input[5] = unsigned(troll.finePosition.z + troll.aimZ);
      input[6] = 2u;
      input[7] = 3u;
      input[8] = 99u;
      input[9] = 24u;
      encounter::initializeCreatureProjectile(
          c, prof, 99u, 10u, input, pr.placement, pr.movement.movement);
    });
    const auto vetBefore = encounter::veterancy(
        live.continuation(), {2u, live.continuation().generations.at(2)});
    for (int t = 0; t < 16; ++t)
      live.step();
    require(live.continuation().world.creatures[3].ai.health < 400u,
            "expected species-8 attributed projectile to hit and damage enemy Troll");
    const auto vetAfter = encounter::veterancy(
        live.continuation(), {2u, live.continuation().generations.at(2)});
    if (vetBefore && vetAfter) {
      require(vetAfter->xp == vetBefore->xp,
              "0x00515ee8 G08: species 8 (Black Dog) must not gain ranged hit XP");
    }
  }

  // 5. 0x004e2e70 (#35 G03-G05) Vertical throw arc checks intervening creature hitboxes.
  {
    const game::Pe32IntVec3 startSub{10 * 32 + 16, 10 * 32 + 16, 4 * 16 + 8};
    const game::Pe32IntVec3 targetSub{10 * 32 + 16, 10 * 32 + 16, 7 * 16 + 8};
    const auto clearSol = game::pe32SolveBallisticThrowVelocity(
        startSub, targetSub, 24, 32, 32, 16, {}, true,
        game::kPe32BallisticGravity, nullptr, {});
    require(clearSol.clear, "unobstructed vertical throw arc should be clear");

    const auto blockedSol = game::pe32SolveBallisticThrowVelocity(
        startSub, targetSub, 24, 32, 32, 16, {}, true,
        game::kPe32BallisticGravity, nullptr,
        [](std::int32_t cx, std::int32_t cy, std::int32_t cz,
           std::int32_t, std::int32_t, bool,
           const std::function<void(std::int32_t, std::int32_t)> &blockSpan) {
          if (cx == 10 && cy == 10 && cz == 5)
            blockSpan(5 * 16, 16); // intervening creature at z=5
        });
    require(!blockedSol.clear,
            "0x004e2e70 G05: vertical throw arc must be blocked by intervening creature");
  }

  // 6. 0x00432900 (#13 G02/G06) TaskKind6 commander distress abort & wizard priority *4.
  {
    m::AutonomousWorld world{};
    world.dimensions = {32, 32, 8};
    world.creatures.resize(4);
    auto initUnit = [&](unsigned slot, int owner, unsigned kind, m::Cell pos) {
      auto &u = world.creatures[slot];
      u.ai.slot = slot;
      u.ai.active = true;
      u.ai.owner = owner;
      u.ai.kind = kind;
      u.ai.type = (kind == 0u) ? 0u : 1u;
      u.ai.health = 100u;
      u.ai.maximumHealth = 100u;
      u.ai.position = pos;
      u.ai.target = -1;
    };
    initUnit(0, 0, 1u, {5, 5, 4});   // our melee attacker
    initUnit(1, 1, 1u, {10, 5, 4});  // ordinary enemy
    initUnit(2, 1, 0u, {10, 6, 4});  // enemy wizard (same HP & threat)
    initUnit(3, 0, 0u, {4, 5, 4});   // our commander wizard

    m::OwnerKnowledge know{};
    m::OwnerGroupTask task{};
    task.groups.nodes.resize(4);
    task.groups.nodes[0].parent = -1;
    task.groups.nodes[0].children = {1};
    task.root = 1;
    task.groups.nodes[1].parent = 0;
    task.groups.nodes[1].children = {2, 3};
    task.groups.nodes[1].position = {10, 5, 4};
    task.groups.nodes[2].parent = 1;
    task.groups.nodes[2].memoryKey = 1;
    task.groups.nodes[2].position = {10, 5, 4};
    task.groups.nodes[3].parent = 1;
    task.groups.nodes[3].memoryKey = 2;
    task.groups.nodes[3].position = {10, 6, 4};
    m::OwnerMemory om1{};
    om1.memory.key = 1;
    om1.memory.actor.slot = 1;
    om1.memory.actor.owner = 1;
    om1.memory.actor.position = {10, 5, 4};
    om1.markedTick = 100;
    know.records[0].push_back(om1);
    m::OwnerMemory om2{};
    om2.memory.key = 2;
    om2.memory.actor.slot = 2;
    om2.memory.actor.owner = 1;
    om2.memory.actor.position = {10, 6, 4};
    om2.markedTick = 100;
    know.records[0].push_back(om2);

    const std::vector<int> threat = {100, 100, 100, 100};
    int budget = 100;
    // G02: commander in distress aborts TaskKind6 cleanly without stopping members.
    auto taskCopy = task;
    const auto aborted = m::executeOwnerSourceGroupTask(
        taskCopy, know, 100, 0, {0}, world, {0}, {0}, 100, threat, budget,
        /*allowWizardBystanders=*/true, /*commanderInDistress=*/true,
        /*applyWizardPriorityMultipliers=*/true);
    require(!aborted.continuing && !aborted.orders[0].stop,
            "0x004329ea G02: commander distress must abort TaskKind6 without stop orders");

    // G06: with wizard multipliers active, enemy wizard (slot 2) beats equal-HP ordinary enemy (slot 1).
    const auto chosen = m::executeOwnerSourceGroupTask(
        task, know, 100, 0, {0}, world, {0}, {0}, 100, threat, budget,
        /*allowWizardBystanders=*/true, /*commanderInDistress=*/false,
        /*applyWizardPriorityMultipliers=*/true);
    require(chosen.continuing &&
                chosen.orders[0].kind == m::OwnerHostileOrderKind::target &&
                chosen.orders[0].target == 2,
            "0x00432d28 G06: TaskKind6 must prioritize enemy wizard (*4) over equal ordinary enemy");
  }
}

// 37. Multi-Tick Resumable SpellStandSearch (0x0042ed60) & Owner::PlanAndCommitTask (0x00423590)
void testResumableStandSearchAndPlanCommitParity(const std::filesystem::path &) {
  // 1. 0x0042ed60 (#43 G01/G03/G04/G05/G07): multi-tick budget-paused Dijkstra stand search
  //    with non-pop pause, R250 swap-pop neighbor shuffle, relaxation-time canCastFrom,
  //    open.top().cost < bestCost optimality bound, and predecessor path reconstruction.
  {
    game::Pe32AiStandSearchInput in{};
    in.start = {5, 5, 4};
    in.mapWidth = 16;
    in.mapHeight = 16;
    in.mapDepth = 8;
    in.maxExpansions = 100;
    in.maxRadiusTiles = 5;
    in.motionSpeed = 720;
    in.wrapXY = false;

    // Two castable stands:
    //   - (7, 6, 4) reached via diagonal (14) + ortho (10) + ortho (10) = 34 (or 10+14 = 24? Let's place it at (7, 7, 4): 14+14 = 28)
    //   - (7, 5, 4) reached via 2 ortho steps (10 + 10 = 20) — strictly cheaper!
    // Put a wall at (6, 5, 4) so (7, 5, 4) requires going around or make (8, 5, 4) cost 30 vs (7, 7, 4) cost 28.
    // Even cleaner: castable at (7, 7, 4) (cost 28 via 2 diagonals) AND (8, 5, 4) (cost 30 via 3 ortho),
    // with budget = 2 per slice so multiple slices must pause WITHOUT popping the top node!
    auto canCast = [](game::Pe32AiGridCell p) {
      return (p.x == 7 && p.y == 7 && p.z == 4) ||
             (p.x == 8 && p.y == 5 && p.z == 4);
    };
    auto expand = [](game::Pe32AiGridCell from,
                     std::vector<game::Pe32AiStandNeighbor> &out) {
      constexpr int kDirs[8][3] = {
          {0, -1, 10}, {1, 0, 10}, {0, 1, 10}, {-1, 0, 10},
          {1, -1, 14}, {1, 1, 14}, {-1, 1, 14}, {-1, -1, 14}};
      for (const auto &d : kDirs) {
        const int nx = from.x + d[0], ny = from.y + d[1];
        if (nx >= 0 && nx < 16 && ny >= 0 && ny < 16)
          out.push_back({{nx, ny, from.z}, d[2]});
      }
    };

    game::Pe32AiStandSearchState state;
    auto rng = m::seedRandom(0x0042ed60u);
    auto nextRng = [&]() { return m::nextRandom(rng); };

    // Slice 1: budget = 1 expands start (5,5,4) and immediately pauses WITHOUT popping start!
    std::int32_t b1 = 1;
    const auto r1 = game::pe32AiAdvanceSpellCastStand(state, in, b1, canCast, expand, nextRng);
    require(r1.paused && !r1.found && state.initialized && !state.open.empty() &&
                state.open.top().cell.x == 5 && state.open.top().cell.y == 5,
            "0x0042ef50 G04: budget=1 slice must pause without popping open.top()");

    // Resume across small budget=3 slices until complete!
    int slices = 1;
    game::Pe32AiStandSearchResult finalRes{};
    while (slices < 64) {
      std::int32_t b = 3;
      finalRes = game::pe32AiAdvanceSpellCastStand(state, in, b, canCast, expand, nextRng);
      ++slices;
      if (!finalRes.paused)
        break;
    }
    require(!finalRes.paused && finalRes.found && !state.initialized && slices >= 3,
            "0x0042ed70 G01: multi-slice stand search must resume across ticks and complete");
    require(finalRes.stand.x == 7 && finalRes.stand.y == 7 && finalRes.stand.z == 4 &&
                finalRes.travelCost == 28,
            "0x0042ee8c G03: optimality bound must return strictly cheaper stand (cost 28 < 30)");
    require(finalRes.path.size() == 3u &&
                finalRes.path.front().x == 5 && finalRes.path.front().y == 5 &&
                finalRes.path.back().x == 7 && finalRes.path.back().y == 7,
            "0x0042f127 G07: completed stand search must reconstruct exact start->stand path");

    // Verify deterministic R250 shuffle reproducibility (G05).
    game::Pe32AiStandSearchState state2;
    auto rng2 = m::seedRandom(0x0042ed60u);
    std::int32_t bFull = 200;
    const auto singleRes = game::pe32AiAdvanceSpellCastStand(
        state2, in, bFull, canCast, expand, [&]() { return m::nextRandom(rng2); });
    require(singleRes.found && singleRes.stand.x == finalRes.stand.x &&
                singleRes.stand.y == finalRes.stand.y &&
                singleRes.travelCost == finalRes.travelCost &&
                singleRes.path.size() == finalRes.path.size(),
            "0x0042ef77 G05: multi-slice resumed R250 search must match single-slice result");
  }

  // 2. 0x00423590 (#08 G02/G03/G04/G05): full 5-phase multi-tick Owner::PlanAndCommitTask
  //    across an expanded 4-member squad + 2-member merge partner, pausing mid-sweep on budget,
  //    completing stages 0 -> 1/2 -> 3/4 -> 5, and directly installing when previous == nullptr.
  {
    m::OwnerSourceDecision decision{};
    m::OwnerTaskSelection sel{};
    m::OwnerSourceDecisionInputs in{};
    in.members = {0u, 1u, 2u, 3u};
    in.speeds = {10, 40, 20, 30};
    in.otherMembers = {4u, 5u};
    in.splitFirst = false;
    in.weighted = false;

    const auto splitKept = m::ownerSourceSplitMembers(in, 125u);
    require(splitKept.size() == 2u && splitKept[0] == 1u && splitKept[1] == 3u,
            "0x00423590: 4-member speed split must keep top ceil(4/2)=2 fastest members {1, 3}");

    auto rng = m::seedRandom(0x00423590u);
    std::vector<std::size_t> visitedSizes;
    m::OwnerSourceDecisionServices svcs{};
    svcs.select = [&](const std::vector<unsigned> &members, bool, float bias,
                      const m::OwnerPreviousTask *, bool, int &budget) -> bool {
      --budget;
      visitedSizes.push_back(members.size());
      sel.reset = true;
      // Score: stage 0 (4 members) = 0.2, stage 2 (6 members) = 0.4 + bias, stage 4 (2 members) = 0.85
      const float cand = (members.size() == 2u) ? 0.85f
                         : (members.size() == 6u) ? (0.4f + bias)
                                                  : 0.2f;
      if (cand > sel.value) {
        sel.value = cand;
        return true;
      }
      return false;
    };

    // Advance across small slices: tick 0 (budget=1) pauses without advancing stage 0,
    // subsequent budget=2 slices advance 0 -> 1/2 -> 3/4 -> 5 cleanly (G02/G03/G04).
    bool done = false;
    int ticks = 0;
    while (!done && ticks < 16) {
      int budget = (ticks == 0) ? 1 : 2;
      done = m::advanceOwnerSourceDecision(
          decision, sel, in, budget, rng, svcs,
          /*maxMembers=*/125u, /*continueToSplitAfterMerge=*/true);
      if (ticks == 0) {
        require(!done && decision.stage == 0u,
                "0x00423590: budget exhaustion on stage 0 must pause without advancing stage");
      }
      ++ticks;
    }
    require(done && decision.stage == 5u && ticks >= 3,
            "0x0042363f/0x00423a86 G02/G03: 5-phase sweep must resume across ticks to stage 5");
    require(visitedSizes.size() >= 3u &&
                std::find(visitedSizes.begin(), visitedSizes.end(), 4u) != visitedSizes.end() &&
                std::find(visitedSizes.begin(), visitedSizes.end(), 6u) != visitedSizes.end() &&
                std::find(visitedSizes.begin(), visitedSizes.end(), 2u) != visitedSizes.end(),
            "0x00423a8f G04: 5-phase sweep must evaluate current (4), merged (6), and split (2) proposals");
    require(decision.winner == 4,
            "0x00423590: highest-scoring stage 4 split proposal must win across all 5 phases");
    const m::OwnerReplacementPolicy policy{};
    require(m::replaceOwnerSourceTask(sel.value - decision.winningBias, nullptr, 100, policy),
            "0x00425a75 G05: absent previous task must directly admit winning proposal install");
  }
}

void testFinalSimParityTails(const std::filesystem::path &install) {
  // 1. 0x00490ed0 (#20 G07) Guardian Totem ET 0x2e & 0x004912d0 (#54 G07) Totem of Life ET 0x2a
  //    delayed traveling bolts: mid-range bolts fly across multiple ticks before delivering impact.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {69, 70});
    auto live = encounter::createLive(prof, 2001);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = true;
      c.world.localOwner = 0;
      const auto pTarget = c.world.creatures[2].ai.position; // owner 0 Brownie
      c.world.creatures[2].ai.health = 100u;
      c.world.creatures[2].ai.maximumHealth = 100u;
      c.world.creatures[2].ai.flag815 = 0u;
      // Place Guardian Totem at slot 2 and Totem of Life at slot 3 (leaving lower
      // slots 0..1 free, matching Chaos.exe 0x0049cdb0 recycled lower-slot allocation
      // where 1-tick ET 0x2e / ET 0x2a bolts execute on tick+1).
      const m::Cell guardCell{(pTarget.x + 5) % c.world.dimensions.x, pTarget.y, pTarget.z};
      auto &efG = ws.effects[2];
      efG = {};
      efG.active = true;
      efG.generation = 1u;
      efG.spell = 70u;
      cs::NativeExtendedEffect exG{};
      exG.kind = cs::NativeExtendedEffectKind::totem;
      exG.owner = 1u;
      exG.source = 1u;
      exG.origin = guardCell;
      exG.aim = guardCell;
      exG.radius = 12u;
      exG.damage = 12;
      exG.pulseInterval = 50u;
      exG.pulseCounter = 0u;
      exG.remainingTicks = 100u;
      exG.hopsRemaining = 0u;
      exG.appliedCount = 1u;
      exG.resolved = true;
      efG.extended = exG;

      // Place Totem of Life 5 tiles away from wounded owner-1 Troll (slot 3).
      const auto pAlly = c.world.creatures[3].ai.position;
      c.world.creatures[3].ai.maximumHealth = 120u;
      c.world.creatures[3].ai.health = 40u;
      const m::Cell lifeCell{(pAlly.x + 5) % c.world.dimensions.x, pAlly.y, pAlly.z};
      auto &efL = ws.effects[3];
      efL = {};
      efL.active = true;
      efL.generation = 1u;
      efL.spell = 69u;
      cs::NativeExtendedEffect exL{};
      exL.kind = cs::NativeExtendedEffectKind::totem;
      exL.owner = 1u;
      exL.source = 1u;
      exL.origin = lifeCell;
      exL.aim = lifeCell;
      exL.radius = 12u;
      exL.damage = 25;
      exL.pulseInterval = 50u;
      exL.pulseCounter = 0u;
      exL.remainingTicks = 100u;
      exL.hopsRemaining = 0u;
      exL.appliedCount = 1u;
      exL.resolved = true;
      efL.extended = exL;
    });

    // Tick 1: both totems spawn in-flight castDelivery bolts (0x2e and 0x2a);
    // neither target receives damage/heal yet while bolts are mid-flight!
    unsigned guardBoltTarget = UINT32_MAX;
    unsigned guardTargetHpBefore = 0u;
    live.step();
    {
      const auto &c = live.continuation();
      const auto &ws = *c.native.wizards;
      bool sawGuardBolt = false;
      bool sawLifeBolt = false;
      for (const auto &ef : ws.effects) {
        if (!ef.active || !ef.extended ||
            ef.extended->kind != cs::NativeExtendedEffectKind::castDelivery)
          continue;
        if (ef.placement.type == 0x2eu) {
          sawGuardBolt = true;
          guardBoltTarget = ef.extended->target;
        }
        if (ef.placement.type == 0x2au)
          sawLifeBolt = true;
      }
      require(sawGuardBolt && guardBoltTarget < c.world.creatures.size(),
              "0x00491100 G07: Guardian Totem must spawn in-flight ET 0x2e bolt at 5-tile range");
      require(sawLifeBolt,
              "0x00491481 G07: Totem of Life must spawn in-flight ET 0x2a bolt at 5-tile range");
      guardTargetHpBefore = c.world.creatures[guardBoltTarget].ai.health;
      require(c.world.creatures[guardBoltTarget].ai.flag815 == 0u,
              "0x00491100 G07: Guardian bolt must not apply flag815 before arrival");
      require(c.world.creatures[3].ai.health == 40u,
              "0x00491481 G07: Totem of Life bolt must not apply heal before arrival");
    }

    // Advance up to 4 more ticks: both bolts arrive, deactivate, and deliver impact.
    // Capture flag815 on the arrival tick before PriorityResponse (0x005195da) consumes it.
    bool sawGuardianFlag815 = false;
    for (int t = 0; t < 4; ++t) {
      live.step();
      if (live.continuation().world.creatures[guardBoltTarget].ai.flag815 == 1u)
        sawGuardianFlag815 = true;
    }
    {
      const auto &c = live.continuation();
      require(c.world.creatures[guardBoltTarget].ai.health < guardTargetHpBefore,
              "0x004970e0 G07: Guardian Totem ET 0x2e bolt must apply damage on arrival");
      require(sawGuardianFlag815,
              "0x004970e0 G07: Guardian Totem ET 0x2e bolt must set flag815=1 on arrival");
      require(c.world.creatures[3].ai.health > 40u,
              "0x00498b73 G07: Totem of Life ET 0x2a bolt must heal target on arrival");
    }
  }

  // 2. 0x00592780 (#07 G07): .wzd 10-slot scripted wizard action countdowns & dependencies.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {41});
    mnm::assets::Pe32LoadedWizardAction act1{};
    act1.valid = true;
    act1.slot = 1u;
    act1.waitingTimeTicks = 2;
    act1.numberOfActions = 1;
    act1.health = 80;
    act1.mana = 5;
    act1.spellType = 41; // Cure
    act1.spellTargetId = 1;
    mnm::assets::Pe32LoadedWizardAction act2{};
    act2.valid = true;
    act2.slot = 2u;
    act2.dependency = 1;
    act2.waitingTimeTicks = 1;
    act2.numberOfActions = 1;
    act2.xPosition = 12;
    act2.yPosition = 12;
    act2.zPosition = 4;
    prof.wizardScriptedActions.resize(2u);
    prof.wizardScriptedActions[1] = {act1, act2};

    auto live = encounter::createLive(prof, 2002);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      c.world.human[1] = false;
      c.world.creatures[1].ai.maximumHealth = 100u;
      c.world.creatures[1].ai.health = 50u;
      ws.admission.resource[1] = 200u * 256u;
      auto &ctrl = ws.controllers[1];
      ctrl.learned[41] = true;
      ctrl.nextThink = 9999u; // suppress normal planner so only scripted actions act
      ctrl.scriptedActionTimers[0] = {true, false, 1, 2};
      ctrl.scriptedActionTimers[1] = {true, false, 1, 1};
    });

    // Ticks 1 & 2 decrement slot 1 countdown (2 -> 1 -> 0); slot 2 waits on dependency 1.
    live.step();
    require(!live.continuation().native.wizards->controllers[1].scriptedActionTimers[0].completed &&
                live.continuation().native.wizards->controllers[1].scriptedActionTimers[0].countdownTicks == 1 &&
                live.continuation().native.wizards->controllers[1].scriptedActionTimers[1].countdownTicks == 1,
            "0x00592e42 G07: scripted action countdown must tick down and hold dependent actions");
    live.step();
    require(!live.continuation().native.wizards->controllers[1].scriptedActionTimers[0].completed &&
                live.continuation().native.wizards->controllers[1].scriptedActionTimers[0].countdownTicks == 0,
            "0x00592e42 G07: scripted action must reach 0 before firing on next tick");
    // Tick 3 executes slot 1 (Cure), marks it completed; tick 4 decrements slot 2; tick 5 fires slot 2.
    live.step();
    require(live.continuation().native.wizards->controllers[1].scriptedActionTimers[0].completed &&
                live.continuation().native.wizards->controllers[1].scriptedActionTimers[0].remainingActions == 0,
            "0x00592e42 G07: due scripted action must execute Cure and mark slot 1 completed");
    live.step();
    live.step();
    require(live.continuation().native.wizards->controllers[1].scriptedActionTimers[1].completed,
            "0x00592e42 G07: dependent slot 2 scripted move action must unlock and complete after slot 1");
  }

  // 3. 0x005076f0 (#33 G08): Creature::ChangeHealth multi-root heal task credit across ownerSources.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {});
    auto live = encounter::createLive(prof, 2003);
    cs::Continuation c = live.continuation();
    cs::NativeOwnerSources sources{};
    sources.storage.sources.mode = 3u;
    // Planner 0 does not contain slot 2; planner 1 contains slot 2 and has an active previous task.
    cs::NativeSourcePlanner sp0{};
    sp0.source = 0u;
    sp0.planner.emplace();
    sp0.planner->actor = 0u;
    cs::NativeSourcePlanner sp1{};
    sp1.source = 1u;
    sp1.planner.emplace();
    sp1.planner->actor = 2u;
    sp1.planner->members = {2u};
    sp1.planner->grouped.emplace();
    sp1.planner->grouped->replanning.emplace();
    sp1.planner->grouped->replanning->eventInputs = true;
    sp1.planner->grouped->replanning->previous.emplace();
    sp1.planner->grouped->replanning->previous->successes = 0u;
    sp1.planner->grouped->replanning->previous->started = 0;
    sp1.planner->grouped->replanning->previous->expires = 100;
    sources.planners.push_back(std::move(sp0));
    sources.planners.push_back(std::move(sp1));
    c.native.ownerSources = std::move(sources);

    cs::creditNativeOwnerHeal(c, 2u, 50u);
    require(c.native.ownerSources->planners[1].planner->grouped->replanning->previous->successes == 50u,
            "0x00507b3b G08: creditNativeOwnerHeal must credit matching secondary ownerSources root planner");
  }

  // 4. 0x00414180 (#11 G01/G05): Brain1::FindChokepointAlongPath directional step-passability
  //    and default (mapW + mapH) >> 1 search width.
  {
    const std::vector<game::Pe32AiGridCell> route = {
        {10, 10, 4}, {11, 10, 4}, {12, 10, 4}, {13, 10, 4}};
    // Directional barrier: cell (11, 11, 4) is standable on its own, but stepping FROM (11, 10, 4)
    // TO (11, 11, 4) is refused (e.g., cliff/wall transition checked by 0x514360).
    auto stepPassable = [](std::int32_t fromX, std::int32_t fromY, std::int32_t,
                           std::int32_t toX, std::int32_t toY, std::int32_t toZ) -> bool {
      if (toZ != 4)
        return false;
      if (fromX == 11 && fromY == 10 && toX == 11 && toY == 11)
        return false;
      if (fromX == 11 && fromY == 10 && toX == 11 && toY == 9)
        return false;
      return toY >= 2 && toY <= 18;
    };
    const std::int32_t pe32Width = (32 + 32) >> 1; // (mapW + mapH) >> 1
    const auto choke = game::pe32AiFindChokepointAlongPath(
        route, {13, 10, 4}, 1, pe32Width, stepPassable, 32, 32);
    require(choke.found && choke.cell.x == 11 && choke.cell.y == 10 && choke.corridorWidth == 1,
            "0x00414546 G01/G05: directional stepPassable must isolate width-1 chokepoint under (mapW+mapH)>>1");
  }

  // 5. 0x0045db60 (#11 G02): TaskKind54::NextGroupHasteCandidate mode-3 & root-group filter.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{1, 0}, {21, 1}}, {82});
    auto live = encounter::createLive(prof, 2005);
    cs::Continuation c = live.continuation();
    auto &ws = *c.native.wizards;
    ws.economy.originalRules = true;
    auto &ctrl = ws.controllers[1];
    ctrl.learned.fill(false);
    ctrl.learned[82] = true; // Only Group Haste known
    ws.admission.resource[1] = 300u * 256u;
    // Moving ally slot 3 away from wizard 1 so it would qualify for Group Haste if root & mode 3.
    auto &ally = c.world.creatures[3];
    ally.ai.behavior = 2u;
    ally.destination = {(ally.ai.position.x + 12) % c.world.dimensions.x,
                        ally.ai.position.y, ally.ai.position.z};
    // Build ownerSources with mode != 3 (mode = 2) and non-root child source (parent = 0):
    // Group Haste must reject the non-root/non-mode-3 source.
    cs::NativeOwnerSources sources{};
    sources.storage.sources.mode = 2u;
    sources.storage.sources.graph.resize(2u);
    sources.storage.sources.graph[0].parent.reset();
    sources.storage.sources.graph[1].parent = 0u; // non-root child
    cs::NativeSourcePlanner childSp{};
    childSp.source = 1u;
    childSp.planner.emplace();
    childSp.planner->owner = 1u;
    childSp.planner->actor = 3u;
    childSp.planner->members = {3u};
    sources.planners.push_back(std::move(childSp));
    c.native.ownerSources = std::move(sources);

    auto waitFn = [&](unsigned, unsigned, unsigned) { return 0; };
    auto clearFn = [&](unsigned, unsigned) { return true; };
    const auto planNonMode3 =
        encounter::selectFullWizardTacticalPlan(c, prof, ctrl, waitFn, clearFn, nullptr);
    require(!planNonMode3.has_value() || planNonMode3->spell != 82u,
            "0x0045dbf2 G02: Group Haste must reject non-mode-3 / non-root source groups");
  }
}

void testFuzzExpansionPe32Parity(const std::filesystem::path &install) {
  auto prof = makeTestProfile(
      install, {1u, 10u},
      {{1u, 1}, {10u, 1}},
      {33u, 46u, 58u, 65u, 75u, 77u, 86u});
  prof.initial.native.wizards->economy.originalRules = true;

  // 1. Wizard CREATURE_0 and loaded species populate markerOffsets (+0x78..+0xd7)
  //    and intelligence (+0x14) for reverse cardinal walks (block722) and Magic Mist.
  {
    auto hasAnyMarker = [](const std::array<int, 24> &m) {
      return std::any_of(m.begin(), m.end(), [](int v) { return v != 0; });
    };
    require(hasAnyMarker(prof.native.types[0].markerOffsets),
            "FuzzParity: Wizard CREATURE_0 must populate MarkerHoriz/Vert/Diag");
    require(prof.native.types[0].intelligence > 0u,
            "FuzzParity: Wizard CREATURE_0 must populate intelligence");
    require(hasAnyMarker(prof.native.types[10].markerOffsets) &&
                prof.native.types[10].intelligence > 0u,
            "FuzzParity: Elf species must populate markerOffsets and intelligence");
  }

  // 2. SPELL_33 Gooey Blob (0x0048d9b4..0x0048db28 & 0x004955f2):
  //    - Air impact drops onto ground surface via pe32DropEffectToGroundSurface
  //    - Duplicate blob on cell already having flags & 0x20 aborts
  //    - unlinkGooeyActionObject clears flags & 0x20 even if kind-26 was never linked
  {
    auto live = encounter::createLive(prof, 1501);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const m::Cell ground = c.world.creatures.at(0).ai.position;
      require(ground.z + 1 < dims.z, "FuzzParity: expected air layer above wizard");
      const m::Cell air{ground.x, ground.y, ground.z + 1};
      const std::size_t gIdx =
          (std::size_t(ground.z) * std::size_t(dims.y) + std::size_t(ground.y)) *
              std::size_t(dims.x) +
          std::size_t(ground.x);

      cs::NativeWizardEffect blob{};
      blob.active = true;
      blob.spell = 33u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.aim = air;
      ex.trailCells = {air};
      blob.extended = ex;

      const bool okDrop =
          encounter::spell_detail::snapGroundSpellAnchor25(c, prof, blob);
      require(okDrop && blob.extended->aim == ground &&
                  blob.extended->trailCells.at(0) == ground,
              "FuzzParity: SPELL_33 air impact must drop onto ground cell (0x0048d9b4)");

      // Simulate ET 25 (GOOEY_BLOBSTART) marking flags |= 0x20 before kind-26 link.
      c.native.cells[gIdx].flags |= 0x20u;
      cs::NativeWizardEffect dup = blob;
      dup.extended->aim = air;
      dup.extended->trailCells = {air};
      require(!encounter::spell_detail::snapGroundSpellAnchor25(c, prof, dup),
              "FuzzParity: duplicate SPELL_33 on cell with flags&0x20 must abort (0x0048db13)");

      // Unlinking ET 25 before kind-26 must still clear flags & 0x20.
      encounter::spell_detail::unlinkGooeyActionObject(c, prof, ground);
      require((c.native.cells[gIdx].flags & 0x20u) == 0u,
              "FuzzParity: unlinkGooeyActionObject must clear flags&0x20 on ET 25 expiry");
    });
  }

  // 3. SPELL_86 Illusion (0x0048ce99..0x0048cf56): spawned illusion marks block7c = 1
  //    so melee/ranged disbelief checks (0x0050c123 / 0x00515a06) execute.
  {
    auto live = encounter::createLive(prof, 1502);
    unsigned enemyElf = UINT32_MAX;
    live.mutate([&](cs::Continuation &c) {
      const m::Cell wizPos = c.world.creatures.at(0).ai.position;
      for (auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.owner == 1 && a.ai.type == 10u) {
          enemyElf = a.ai.slot;
          placeActorAt(c, prof, a.ai.slot, {wizPos.x + 3, wizPos.y, wizPos.z});
          break;
        }
      }
    });
    require(enemyElf != UINT32_MAX, "FuzzParity: expected enemy Elf for Illusion cast");
    ensureWizardReady(live, 0u);
    live.command(makeActorCast(live, 0u, 86u, enemyElf));
    for (int t = 0; t < 25; ++t)
      live.step();
    bool foundIllusion = false;
    for (const auto &a : live.continuation().world.creatures) {
      if (a.ai.active && a.ai.owner == 0 && a.ai.type == 10u && a.block7c == 1u) {
        foundIllusion = true;
        break;
      }
    }
    require(foundIllusion,
            "FuzzParity: SPELL_86 Illusion must spawn friendly copy with block7c == 1");
  }

  // 4. SPELL_46 Gorgon Stare: distance-scaled travelTicks clamp(lround(distFine/speed), 10, 20).
  {
    auto measureGorgonTravel = [&](int dxTiles, int dyTiles) -> unsigned {
      auto live = encounter::createLive(prof, 1503);
      unsigned targetSlot = UINT32_MAX;
      live.mutate([&](cs::Continuation &c) {
        const auto dims = c.world.dimensions;
        const m::Cell wNow = c.world.creatures.at(0).ai.position;
        const int tx = (wNow.x + dxTiles < dims.x - 2) ? (wNow.x + dxTiles)
                                                       : (wNow.x - dxTiles);
        const int ty = (wNow.y + dyTiles < dims.y - 2) ? (wNow.y + dyTiles)
                                                       : (wNow.y - dyTiles);
        for (auto &a : c.world.creatures) {
          if (a.ai.active && a.ai.owner == 1 && a.ai.type == 1u) {
            targetSlot = a.ai.slot;
            cs::NativeCreatureGeometry geom(c, prof.native);
            geom.reserve(a, a.ai.position, false);
            const m::Cell dst{std::clamp(tx, 1, dims.x - 2),
                              std::clamp(ty, 1, dims.y - 2), wNow.z};
            a.ai.position = a.ai.home = a.destination = dst;
            a.finePosition = {dst.x * 32, dst.y * 32, wNow.z * 16};
            geom.reserve(a, dst, true);
            // Clear any intervening hills/trees along the test corridor at ray height.
            const int x0 = std::min(wNow.x, dst.x);
            const int x1 = std::max(wNow.x, dst.x);
            for (int cx = x0; cx <= x1; ++cx) {
              for (int cz = wNow.z; cz <= std::min(dims.z - 1, wNow.z + 2); ++cz) {
                const std::size_t idx =
                    (std::size_t(cz) * std::size_t(dims.y) + std::size_t(wNow.y)) *
                        std::size_t(dims.x) +
                    std::size_t(cx);
                if (idx < c.native.cells.size()) {
                  c.native.cells[idx].kind = 0u;
                  c.native.cells[idx].flags &= ~0x4000u;
                }
              }
            }
            break;
          }
        }
      });
      require(targetSlot != UINT32_MAX, "FuzzParity: expected target for Gorgon Stare");
      ensureWizardReady(live, 0u);
      live.command(makeActorCast(live, 0u, 46u, targetSlot));
      for (int t = 0; t < 6; ++t) {
        if (live.continuation().native.wizards) {
          for (const auto &ef : live.continuation().native.wizards->effects) {
            if (ef.active && ef.spell == 46u && ef.extended &&
                ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery) {
              return ef.extended->pulseInterval;
            }
          }
        }
        live.step();
      }
      return 0u;
    };
    const unsigned nearTicks = measureGorgonTravel(2, 0);
    const unsigned farTicks = measureGorgonTravel(8, 0);
    const std::string gDiag = "FuzzParity: SPELL_46 travel near=" + std::to_string(nearTicks) +
                              " far=" + std::to_string(farTicks);
    require(nearTicks >= 1u && nearTicks <= 5u, gDiag.c_str());
    require(farTicks > nearTicks && farTicks <= 20u, gDiag.c_str());
  }

  // 5. SPELL_58 Fire (0x0048db4c): periodic ET 14 cluster damage applies FireDamage
  //    without calling SetOnFire (leaves status744 == 0 on stationary actor).
  {
    auto live = encounter::createLive(prof, 1504);
    unsigned victimSlot = UINT32_MAX;
    unsigned hpBefore = 0u;
    live.mutate([&](cs::Continuation &c) {
      const m::Cell wizPos = c.world.creatures.at(0).ai.position;
      for (auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.owner == 1 && a.ai.type == 1u) {
          victimSlot = a.ai.slot;
          placeActorAt(c, prof, a.ai.slot, {wizPos.x + 4, wizPos.y, wizPos.z});
          a.ai.health = a.ai.maximumHealth;
          a.block723 = 1u;
          hpBefore = a.ai.health;
          c.maintenance.at(victimSlot).status744 = 0u;
          c.maintenance.at(victimSlot).status748 = 0u;
          auto &fireEf = c.native.wizards->effects.at(0);
          fireEf = {};
          fireEf.active = true;
          fireEf.generation = 1u;
          fireEf.spell = 58u;
          fireEf.placement.parameters[0] = (c.native.tick & 0x3fffffu);
          cs::NativeExtendedEffect ex{};
          ex.kind = cs::NativeExtendedEffectKind::persistentZone;
          ex.owner = 0u;
          ex.source = 0u;
          ex.aim = a.ai.position;
          ex.origin = a.ai.position;
          ex.trailCells = {a.ai.position};
          ex.damage = 4;
          ex.hopsRemaining = 64u; // PE32 ET 14 Fire BlastWave cluster sentinel
          ex.appliedCount = 20u;  // Past BlastWave ring window (10..16): pure ET 14 ticks
          ex.pulseInterval = 1u;
          ex.pulseCounter = 0u;
          ex.remainingTicks = 200u;
          fireEf.extended = std::move(ex);
          break;
        }
      }
    });
    require(victimSlot != UINT32_MAX, "FuzzParity: expected victim for ET 14 Fire check");
    for (int t = 0; t < 12; ++t)
      live.step();
    require(live.continuation().world.creatures.at(victimSlot).ai.health < hpBefore,
            "FuzzParity: ET 14 periodic Fire (0x0048db4c) must deal FireDamage to actor above tile");
    require(live.continuation().maintenance.at(victimSlot).status744 == 0u,
            "FuzzParity: ET 14 periodic Fire damage (0x0048db4c) must not invoke SetOnFire");
  }
}

void testGameplayFeatureGapsBatch(const std::filesystem::path &install) {
  // 1. 0x00432900 (#13 G05/G07): TaskKind6::ExecuteAggressiveAttack
  //    - G05: skip member holding active sub-task kind != 59 (while admitting kind == 59)
  //    - G07: wizard standoff ((maxNonWiz + 3)^2) + 0x40ac70 slowest-member groupMarchSpeed.
  {
    m::AutonomousWorld world{};
    world.dimensions = {64, 64, 8};
    world.relation = {};
    for (unsigned i = 0; i < 8; ++i)
      world.relation[i][i] = 1;
    // Slot 0: owner 0 wizard at (12, 10, 4) -> dist 2 from target center (14, 10, 4) -> inside standoff!
    // Slot 1: owner 0 melee at (10, 10, 4) -> dist 4 from target center -> maxNonWiz = 4 -> standoff = 7^2 = 49
    // Slot 2: owner 0 melee at (9, 10, 4) with active sub-task kind 8 (!= 59) -> skipped!
    // Slot 3: owner 0 melee at (9, 11, 4) with active sub-task kind 59 -> admitted!
    // Slot 4: owner 1 enemy at (14, 10, 4)
    world.creatures.resize(5);
    auto setup = [&](unsigned slot, int owner, unsigned kind, m::Cell pos, unsigned hp) {
      auto &cr = world.creatures[slot];
      cr.ai.slot = slot;
      cr.ai.active = true;
      cr.ai.owner = owner;
      cr.ai.kind = kind;
      cr.ai.health = hp;
      cr.ai.maximumHealth = hp;
      cr.ai.position = pos;
      cr.ai.physical = 1;
    };
    setup(0u, 0, 0u, {12, 10, 4}, 200u);
    setup(1u, 0, 1u, {10, 10, 4}, 100u);
    setup(2u, 0, 1u, {9, 10, 4}, 100u);
    setup(3u, 0, 1u, {9, 11, 4}, 100u);
    setup(4u, 1, 1u, {14, 10, 4}, 100u);

    m::OwnerKnowledge know{};
    m::OwnerMemory obs{};
    obs.memory.key = 10;
    obs.memory.actor.slot = 4;
    obs.memory.actor.owner = 1;
    obs.markedTick = 100;
    know.records[0].push_back(obs);

    m::OwnerGroupTask task{};
    task.groups.nodes.resize(3);
    task.groups.nodes[0].parent = -1;
    task.groups.nodes[0].children = {1u};
    task.groups.nodes[1].parent = 0;
    task.groups.nodes[1].children = {2u};
    task.groups.nodes[1].position = {14, 10, 4};
    task.groups.nodes[2].parent = 1;
    task.groups.nodes[2].memoryKey = 10;
    task.groups.nodes[2].position = {14, 10, 4};
    task.root = 1u;
    task.risk = 1000;

    const std::vector<unsigned> members = {0u, 1u, 2u, 3u};
    const std::vector<int> raw = {0, 0, 0, 0};
    const std::vector<int> net = {0, 0, 0, 0};
    const std::vector<int> threat = {100, 100, 100, 100, 100};
    const std::vector<bool> actorRanged = {false, false, false, false, false};
    const std::vector<unsigned> activeTaskKinds = {0u, 0u, 8u, 59u, 0u};
    const std::vector<int> actorSpeeds = {18, 12, 16, 20, 14};
    int budget = 100;
    const auto res = m::executeOwnerSourceGroupTask(
        task, know, 100, 0u, members, world, raw, net, 100, threat, budget,
        /*allowWizardBystanders=*/true, /*commanderInDistress=*/false,
        /*applyWizardPriorityMultipliers=*/true, &actorRanged,
        &activeTaskKinds, &actorSpeeds);
    require(res.continuing && res.orders.size() == 4u,
            "0x00432900: TaskKind6 execution must continue across 4-member mixed squad");
    require(res.orders[0].stop && res.orders[0].target == -1,
            "0x00432e5d G07: wizard inside wizardStandOffSq must hold/stop instead of attacking");
    require(res.orders[1].kind == m::OwnerHostileOrderKind::target && res.orders[1].target == 4,
            "0x00432e5d G07: melee escort outside hold band must target enemy 4");
    require(res.orders[2].kind == m::OwnerHostileOrderKind::none && !res.orders[2].stop,
            "0x00432c59 G05: member holding active task kind 8 (!= 59) must be skipped");
    require(res.orders[3].kind == m::OwnerHostileOrderKind::target && res.orders[3].target == 4,
            "0x00432c59 G05: member holding active task kind 59 must NOT be skipped");

    // March case (stale observation -> no live target, march toward target center with group speed 12):
    m::OwnerGroupTask marchTask = task;
    know.records[0][0].markedTick = 50; // stale -> usable=true, targets empty -> march arm
    world.creatures[0].ai.position = {0, 10, 4}; // far from target (14,10) -> outside standoff
    int marchBudget = 100;
    const auto marchRes = m::executeOwnerSourceGroupTask(
        marchTask, know, 100, 0u, members, world, raw, net, 100, threat, marchBudget,
        true, false, true, &actorRanged, &activeTaskKinds, &actorSpeeds);
    require(marchRes.continuing && marchRes.orders[1].stop &&
                marchRes.orders[0].kind == m::OwnerHostileOrderKind::move &&
                marchRes.orders[0].groupMarchSpeed == 12,
            "0x00432ed4 G07: front unit must hold for cohesion while trailing unit marches at slowest member speed (0x40ac70 = 12)");
  }

  // 2. 0x00468b10 (#66 G06): Holy Water (18) spawns ET 0x0b (param 0x26) effect at caster tile
  //    alongside radius-6 undead hostile damage.
  {
    auto prof = makeTestProfile(install, {11}, {{11, 1}}, {});
    auto live = encounter::createLive(prof, 2102);
    live.mutate([&](cs::Continuation &c) {
      const auto wPos = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {(wPos.x + 2) % c.world.dimensions.x, wPos.y, wPos.z});
      c.world.creatures[2].ai.health = 200u;
      c.world.creatures[2].ai.maximumHealth = 200u;
      auto &inv = c.world.creatures[0].inventory[0];
      inv = {};
      inv.available = 1u;
      inv.kind = 18u; // Holy Water
      inv.count = 1u;
      inv.magnitude = 100u;
      c.world.creatures[0].inventoryCount = 1u;
    });
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u),
            "0x00468ea2 G06: Holy Water activation must succeed with free effect slot");
    bool sawEffect0b = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.placement.active && ef.placement.type == 0x0bu &&
          ef.placement.parameters[0] == 0x26u) {
        sawEffect0b = true;
        break;
      }
    }
    require(sawEffect0b,
            "0x00468ea2 G06: Holy Water must allocate active EffectType 0x0b (param 0x26)");
    if (live.continuation().native.wizards &&
        live.continuation().native.wizards->economy.originalRules) {
      require(!live.continuation().native.wizards->holyWaterNodes.empty(),
              "0x00468e48 G06: Holy Water must schedule SPELL_38 BlastWave Bury nodes");
      bool buried = false;
      for (int t = 0; t < 28 && !buried; ++t) {
        live.step();
        const auto &sk = live.continuation().world.creatures[2];
        if (sk.block723 != 0u || !sk.ai.active || sk.ai.health < 200u)
          buried = true;
      }
      require(buried, "0x00468e48 G06: Holy Water BlastWave must bury nearby undead hostile");
    } else {
      require(live.continuation().world.creatures[2].ai.health < 200u,
              "0x00468e48 G06: Holy Water must damage nearby undead hostile");
    }
  }

  // 3. 0x005093e0 (#116 G06/G07): Creature::ClearOccupancy (+6 WorldObject & 0x534520 smoke gate).
  {
    auto prof = makeTestProfile(install, {1}, {{1, 0}, {1, 1}}, {});
    auto live = encounter::createLive(prof, 2103);
    cs::Continuation c = live.continuation();
    const auto &a = c.world.creatures[2];
    const m::Cell p = a.ai.position;
    const auto d = c.world.dimensions;
    const std::size_t baseIdx =
        (std::size_t(p.z) * std::size_t(d.y) + std::size_t(p.y)) * std::size_t(d.x) +
        std::size_t(p.x);
    c.native.cells[baseIdx].kind = 0u;
    c.native.cells[baseIdx].flags &= std::uint16_t(~0x2000u);
    c.actions.objects.heads[baseIdx] = 0xffffu;
    cs::NativeCreatureGeometry geom(c, prof.native);

    // Case A: WorldObject at p (+6 != 0xffff) blocks setting open-cell bit 0x80.
    cs::NativeWorldObject obj{};
    obj.id = 9001u;
    obj.active = true;
    obj.position = p;
    c.native.worldObjects.push_back(obj);
    c.native.cells[baseIdx].links &= 0xff7fu;
    geom.reserve(a, p, false);
    require((c.native.cells[baseIdx].links & 0x80u) == 0u,
            "0x00509608 G06: ClearOccupancy must NOT set open-cell bit 0x80 when active WorldObject occupies cell");

    // Case B: Active Magic Mist (spell 77) covering p (0x534520 == 0) blocks setting 0x80.
    c.native.worldObjects.clear();
    geom.reserve(a, p, true);
    auto &mist = c.native.wizards->effects[0];
    mist = {};
    mist.active = true;
    mist.spell = 77u;
    cs::NativeExtendedEffect mex{};
    mex.kind = cs::NativeExtendedEffectKind::persistentZone;
    mex.aim = p;
    mex.radius = 4u;
    mex.remainingTicks = 20u;
    mist.extended = mex;
    geom.reserve(a, p, false);
    require((c.native.cells[baseIdx].links & 0x80u) == 0u,
            "0x0050961d G07: ClearOccupancy must NOT set open-cell bit 0x80 under active Magic Mist");

    // Case C: Clearing Mist leaves empty cell -> sets open-cell bit 0x80.
    mist.active = false;
    mist.extended.reset();
    geom.reserve(a, p, true);
    geom.reserve(a, p, false);
    require((c.native.cells[baseIdx].links & 0x80u) != 0u,
            "0x0050961d G06/G07: ClearOccupancy must set open-cell bit 0x80 when cell is completely empty");
  }

  // 4. 0x00428b40 (#56 G07): OwnerTask6Owner::retire conditionally calls enqueuePending (0x416fe0)
  //    iff mode-3 traversal yields an actor after unbinding source+5.
  {
    struct MockMem {
      std::unordered_map<std::uint32_t, std::uint8_t> mem;
      std::uint32_t nextAddr = 0x10000u;
      std::uint32_t allocate(std::uint32_t n) {
        const std::uint32_t p = nextAddr;
        nextAddr += ((n + 15u) & ~15u) + 16u;
        return p;
      }
      void free(std::uint32_t) {}
      void destroySource(std::uint32_t) {}
      std::uint8_t get8(std::uint32_t a) const {
        auto it = mem.find(a);
        return it == mem.end() ? 0u : it->second;
      }
      void set8(std::uint32_t a, std::uint8_t v) { mem[a] = v; }
      std::uint32_t get32(std::uint32_t a) const {
        return std::uint32_t(get8(a)) | (std::uint32_t(get8(a + 1u)) << 8) |
               (std::uint32_t(get8(a + 2u)) << 16) | (std::uint32_t(get8(a + 3u)) << 24);
      }
      void set32(std::uint32_t a, std::uint32_t v) {
        set8(a, std::uint8_t(v & 0xffu));
        set8(a + 1u, std::uint8_t((v >> 8) & 0xffu));
        set8(a + 2u, std::uint8_t((v >> 16) & 0xffu));
        set8(a + 3u, std::uint8_t((v >> 24) & 0xffu));
      }
    };
    MockMem mm;
    mm.set32(0x5d854cu, 3u); // active source traversal mode = 3
    // Build a minimal actor leaf source at 0x2000 with activity = 3 (+0x89) and actor = 0x3000 (+0x35).
    const std::uint32_t src = 0x2000u;
    mm.set32(src + 0x35u, 0x3000u);
    mm.set32(src + 0x41u, 0x01010101u);
    mm.set32(src + 0x45u, 0x01010101u);
    mm.set32(src + 0x89u, 3u);
    m::OwnerTask6Owner<MockMem> owner(mm, src);
    owner.prepareCached(src, 10u);
    owner.install(1u, 0.5f);
    std::vector<std::uint32_t> enqueued;
    require(owner.retire(12u, false, [&](std::uint32_t s) { enqueued.push_back(s); }),
            "0x00428df1 G07: retire must succeed once tick >= expires");
    require(enqueued.size() == 1u && enqueued[0] == src,
            "0x00428df1 G07: non-empty mode-3 source must be re-enqueued via 0x416fe0 callback");

    // Now lower source activity below mode 3 (+0x89 = 0): retire must NOT re-enqueue!
    mm.set32(src + 0x89u, 3u);
    owner.prepareCached(src, 10u);
    owner.install(20u, 0.5f);
    mm.set32(src + 0x89u, 0u); // mode-3 drain will yield 0
    enqueued.clear();
    require(owner.retire(35u, false, [&](std::uint32_t s) { enqueued.push_back(s); }),
            "0x00428df1 G07: retire must succeed for empty mode-3 source");
    require(enqueued.empty(),
            "0x00428df1 G07: empty mode-3 source must NOT be re-enqueued");
    owner.close();
  }
}

void testFuzzFrontierPe32Parity(const std::filesystem::path &install) {
  auto prof = makeTestProfile(
      install, {1u, 10u},
      {{1u, 1}, {10u, 1}},
      {34u, 50u, 52u, 55u, 70u, 75u, 90u, 91u});
  prof.initial.native.wizards->economy.originalRules = true;

  // 1. Initial wizard facing = 3 (SE, 0x005070e0), effectCapacity = 256 under full spellbook,
  //    and SPELL_91 Totem of Fear warmupTicks == 6.
  {
    require(prof.initial.actions.motion.size() >= 1u &&
                prof.initial.actions.motion[0].direction == 3u,
            "FuzzFrontier: spawned wizard slot 0 must start facing direction 3 (SE)");
    require(prof.initial.native.wizards->effectCapacity == 128u,
            "FuzzFrontier: full-spellbook arena must allocate 128 effect slots for collapse/bombardment bursts");
    require(encounter::pe32SpellDescriptor(91u).warmupTicks == 6u,
            "FuzzFrontier: SPELL_91 Totem of Fear must have 6-tick warmup");
  }

  // 2. Combat::prepareAutonomyInteraction (0x0050eb60) must NOT rotate actor facing
  //    toward a.ai.target when clearing movement/engagement.
  {
    auto live = encounter::createLive(prof, 1601);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto &w0 = c.world.creatures.at(0);
      auto &foe = c.world.creatures.at(2);
      placeActorAt(c, prof, 2u, {w0.ai.position.x, std::max(0, w0.ai.position.y - 2), w0.ai.position.z});
      w0.ai.target = 2;
      c.actions.motion.at(0).direction = 3u;
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.autonomy.prepareInteraction(w0);
      require(c.actions.motion.at(0).direction == 3u,
              "FuzzFrontier: prepareAutonomyInteraction (0x0050eb60) must preserve actor facing");
      (void)foe;
    });
  }

  // 3. SPELL_34 Meteor Shower (0x0048e014 / 0x0049813e / 0x0048ecf0):
  //    spawns falling ET 35 child effect at fineZ = (dims.z - 1) * 16 descending at
  //    SPELL_34.Speed fineZ/tick, and on ground impact skips terrain blast (0x0048ed40),
  //    destroying only totem pillar slices dz >= 1 (0x00490354) while keeping base tile dz = 0.
  {
    auto live = encounter::createLive(prof, 1602);
    m::Cell groundCell{};
    std::uint16_t origKind = 0u;
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wPos = c.world.creatures.at(0).ai.position;
      groundCell = {std::min(dims.x - 2, wPos.x + 3), wPos.y, wPos.z};
      const std::size_t gIdx =
          (std::size_t(groundCell.z) * std::size_t(dims.y) + std::size_t(groundCell.y)) *
              std::size_t(dims.x) +
          std::size_t(groundCell.x);
      origKind = c.native.cells[gIdx].kind;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 34u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::lightning;
      ex.source = 0u;
      ex.owner = 0u;
      ex.target = UINT32_MAX;
      ex.origin = {groundCell.x, groundCell.y, dims.z - 1};
      ex.aim = groundCell;
      ex.damage = 80;
      ex.strength = groundCell.z * 16 + 24;
      ex.pulseInterval = unsigned(groundCell.z * 16 + 8);
      ex.hopsRemaining = 24u;
      ex.remainingTicks = 20u;
      ef.extended = std::move(ex);
    });
    live.step();
    live.step();
    const auto &cAfter = live.continuation();
    const auto dims = cAfter.world.dimensions;
    const std::size_t gIdx =
        (std::size_t(groundCell.z) * std::size_t(dims.y) + std::size_t(groundCell.y)) *
            std::size_t(dims.x) +
        std::size_t(groundCell.x);
    require(cAfter.native.cells[gIdx].kind == origKind,
            "FuzzFrontier: SPELL_34 Meteor ground impact (0x0048ed40) must NOT blast non-totem terrain");
  }

  // 4. SPELL_90 Creature Explode (0x0052018c) respects retail Damage == 0 under originalRules
  //    (vanish/gib only, skipping AoE blast loop at 0x005201ce).
  {
    auto p90 = makeTestProfile(install, {1u, 5u, 21u}, {{1u, 0}, {21u, 1}}, {90u});
    p90.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(p90, 1603);
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->spellMeta[90].damage = 0;
      const auto p2 = c.world.creatures[2].ai.position;
      // Place enemy Troll at distance 2 away from both p2 and Wizard 0 (inside
      // SPELL_90 radius 3 blast, outside melee range 1 of both Wizard 0 and Brownie).
      placeActorAt(c, p90, 3u, {p2.x - 2, p2.y, p2.z});
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
    });
    const unsigned enemyHpBefore = live.continuation().world.creatures[3].ai.health;
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(p90)(c);
      fx.bindCommands(commands);
      mnm::reconstruction::casting::CastEffectDescriptor d{};
      const auto p2 = c.world.creatures[2].ai.position;
      d[3] = unsigned(p2.x * 32 + 16);
      d[4] = unsigned(p2.y * 32 + 16);
      d[5] = unsigned(p2.z * 16 + 8);
      d[6] = 0u;
      d[7] = 2u;
      d[8] = 90u;
      encounter::createExtendedSpellEffect(c, p90, commands, fx, 0u, 11u, d);
    });
    live.step();
    require(live.continuation().world.creatures[2].ai.health == 0u,
            "FuzzFrontier: SPELL_90 with Damage==0 must still sacrifice friendly target");
    require(live.continuation().world.creatures[3].ai.health == enemyHpBefore,
            "FuzzFrontier: SPELL_90 with Damage==0 under originalRules must skip AoE blast (0x0052018c)");
  }

  // 5. SPELL_70 Guardian Totem (0x00490ed0 / 0x00498a9e):
  //    compacts dormant wizard placeholders in rolling scan batches, fires 1-tick ET 46 bolt,
  //    and reloads cooldown to pulseInterval - 1 (matching pre-decrement 0x00490edf).
  {
    auto live = encounter::createLive(prof, 1604);
    unsigned foeSlot = UINT32_MAX;
    live.mutate([&](cs::Continuation &c) {
      const auto wPos = c.world.creatures.at(0).ai.position;
      for (auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.owner == 1 && a.ai.type == 1u) {
          foeSlot = a.ai.slot;
          placeActorAt(c, prof, foeSlot, {wPos.x + 3, wPos.y, wPos.z});
          a.ai.health = a.ai.maximumHealth;
          break;
        }
      }
      auto &ef = c.native.wizards->effects.at(2);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 70u;
      ef.placement.parameters[0] = 99u; // warmup complete
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.owner = 0u;
      ex.source = 0u;
      ex.aim = {wPos.x + 1, wPos.y, wPos.z};
      ex.origin = ex.aim;
      ex.radius = 12u;
      ex.damage = 24;
      ex.pulseInterval = 100u;
      ex.pulseCounter = 0u;
      ex.hopsRemaining = 0u;
      ex.remainingTicks = 200u;
      ef.extended = std::move(ex);
    });
    require(foeSlot != UINT32_MAX, "FuzzFrontier: expected enemy for Guardian Totem check");
    live.step();
    const auto &totemEf = live.continuation().native.wizards->effects.at(2);
    require(totemEf.active && totemEf.extended && totemEf.extended->appliedCount == 1u,
            "FuzzFrontier: Guardian Totem must fire on first batch after compacting dormant wizard slots");
    require(totemEf.extended->pulseCounter == 99u,
            "FuzzFrontier: Guardian Totem cooldown reload must be pulseInterval - 1 (0x00490edf)");
  }

  // 5b. SPELL_70 Guardian Totem 3D pillar warmup clears cell.links & 0x0080u (empty-cell skip bit)
  //     on stamped Terrain.ttd slices [0x159..0x15f] so terrain traversal renders the 3D pillar.
  {
    auto live = encounter::createLive(prof, 16041);
    const auto wPos = live.continuation().world.creatures.at(0).ai.position;
    const auto dims = live.continuation().world.dimensions;
    const m::Cell aim{std::min(dims.x - 2, wPos.x + 2), wPos.y, wPos.z};
    const int expectedSlices = std::min(7, std::max(0, dims.z - aim.z));
    live.mutate([&](cs::Continuation &c) {
      for (int dz = 0; dz < expectedSlices; ++dz) {
        const std::size_t idx =
            (std::size_t(aim.z + dz) * std::size_t(dims.y) + std::size_t(aim.y)) *
                std::size_t(dims.x) +
            std::size_t(aim.x);
        c.native.cells[idx].kind = 0u;
        c.native.cells[idx].links = 0x0080u;
      }
      auto &ef = c.native.wizards->effects.at(2);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 70u;
      ef.placement.parameters[0] = 0u; // run warmup from slice 0
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.owner = 0u;
      ex.source = 0u;
      ex.aim = aim;
      ex.origin = aim;
      ex.radius = 12u;
      ex.damage = 24;
      ex.pulseInterval = 100u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 200u;
      ef.extended = std::move(ex);
    });
    for (int t = 0; t < expectedSlices + 2; ++t)
      live.step();
    const auto &c = live.continuation();
    int visibleSlices = 0;
    for (int dz = 0; dz < expectedSlices; ++dz) {
      const std::size_t idx =
          (std::size_t(aim.z + dz) * std::size_t(dims.y) + std::size_t(aim.y)) *
              std::size_t(dims.x) +
          std::size_t(aim.x);
      if (c.native.cells[idx].kind >= 0x159u && c.native.cells[idx].kind <= 0x15fu) {
        require((c.native.cells[idx].links & 0x0080u) == 0u,
                "FuzzFrontier: stamped totem pillar slice must clear cell.links 0x0080 skip bit");
        ++visibleSlices;
      }
    }
    require(visibleSlices == expectedSlices && visibleSlices > 0,
            "FuzzFrontier: Guardian Totem must stamp visible 3D pillar slices [0x159..0x15f]");
  }

  // 6. SPELL_41 Cure on undead ally (0x0057b710) & SPELL_42 ET 11 long-range cast:
  //    accepted under originalRules (deducting mana and launching ET 11), while
  //    non-originalRules retains the undead Cure guard.
  {
    auto pUnd = makeTestProfile(install, {11u, 21u}, {{11u, 0}, {21u, 1}}, {41u, 42u});
    pUnd.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(pUnd, 1605);
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource.at(0);
    live.command(makeActorCast(live, 0u, 41u, 2u));
    require(live.continuation().native.wizards->admission.resource.at(0) < manaBefore,
            "FuzzFrontier: SPELL_41 Cure on undead ally must be accepted under originalRules");
    // Move ally >16 tiles away and verify ET 11 Blood Lust (42) still succeeds under originalRules.
    live.mutate([&](cs::Continuation &c) {
      const auto wPos = c.world.creatures.at(0).ai.position;
      placeActorAt(c, pUnd, 2u, {wPos.x + 17, wPos.y, wPos.z});
    });
    ensureWizardReady(live, 0u);
    const unsigned manaBeforeBl = live.continuation().native.wizards->admission.resource.at(0);
    live.command(makeActorCast(live, 0u, 42u, 2u));
    require(live.continuation().native.wizards->admission.resource.at(0) < manaBeforeBl,
            "FuzzFrontier: SPELL_42 ET 11 must not enforce cursor range cap under originalRules");
    // Outside originalRules, Cure on undead ally remains blocked.
    ensureWizardReady(live, 0u);
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = false;
    });
    bool rejectedNonOrig = false;
    try {
      live.command(makeActorCast(live, 0u, 41u, 2u));
    } catch (const std::exception &) {
      rejectedNonOrig = true;
    }
    require(rejectedNonOrig,
            "FuzzFrontier: SPELL_41 Cure on undead ally should remain guarded outside originalRules");
  }

  // 7. SPELL_46 Gorgon Stare close-range ET 7 Chebyshev ray flight (no 10-tick clamp).
  {
    auto p46 = makeTestProfile(install, {1u, 21u}, {{1u, 0}, {21u, 1}}, {46u});
    p46.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(p46, 1606);
    live.mutate([&](cs::Continuation &c) {
      const auto wPos = c.world.creatures.at(0).ai.position;
      placeActorAt(c, p46, 3u, {wPos.x + 1, wPos.y, wPos.z});
    });
    live.command(makeActorCast(live, 0u, 46u, 3u));
    unsigned travel = 99u;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 46u && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery) {
        travel = ef.extended->pulseInterval;
      }
    }
    require(travel <= 4u,
            "FuzzFrontier: close-range SPELL_46 ET 7 must use Chebyshev ray steps (no 10-tick floor)");
  }
}

void testFuzzPhase1And2Pe32Parity(const std::filesystem::path &install) {
  // 1. ET 30 (SPELL_78) exact ((dims.z*16 + targetAimXY - startZ)/12)+4 countdown
  //    & vertical dx==0&&dy==0 ballistic ET 6 launch (0x004e321f).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{1u, 0}, {21u, 1}}, {58u, 78u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 1801);
    live.command(makeActorCast(live, 0u, 78u, 0u));
    const auto &c = live.continuation();
    unsigned et30Interval = 0u;
    for (const auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.spell == 78u && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
          ef.extended->hopsRemaining == 30u) {
        et30Interval = ef.extended->pulseInterval;
      }
    }
    const auto &w0 = c.world.creatures.at(0);
    const int targetAimXY = w0.aimXY > 0 ? w0.aimXY : 16;
    const int startZ = w0.finePosition.z + (w0.aimZ > 0 ? w0.aimZ : int(w0.height) * 8);
    const unsigned expectedEt30 =
        std::max(1u, unsigned(std::max(0, c.world.dimensions.z * 16 + targetAimXY - startZ) / 12) + 4u);
    require(et30Interval == expectedEt30,
            "Phase1/2: SPELL_78 ET 30 countdown must match ((dims.z*16+aimXY-startZ)/12)+4");

    // Vertical self-cell Fire (58) throw launches ET 6 castDelivery rather than failing/skipping.
    ensureWizardReady(live, 0u);
    const m::Cell selfCell = live.continuation().world.creatures.at(0).ai.position;
    live.command(makeGroundCast(live, 0u, 58u, selfCell));
    bool launchedVertical = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 58u && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
          ef.extended->hopsRemaining == 6u) {
        launchedVertical = true;
      }
    }
    require(launchedVertical,
            "Phase1/2: self-cell SPELL_58 under originalRules must launch vertical ET 6 orb");
  }

  // 2. Excalibur (SPELL_83) sets animationKind=1u overlay without mutating valueScale8ed
  //    and without falsely granting Magic Immunity.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{1u, 0}, {21u, 1}}, {83u, 46u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 1802);
    const unsigned prevScale = live.continuation().execution.at(0).valueScale8ed;
    live.command(makeActorCast(live, 0u, 83u, 0u));
    for (int t = 0; t < 40; ++t)
      live.step();
    const auto &w0 = live.continuation().world.creatures.at(0);
    require(live.continuation().execution.at(0).valueScale8ed == prevScale,
            "Phase1/2: Excalibur (SPELL_83) must not mutate valueScale8ed");
    require(w0.animationKind == 1u,
            "Phase1/2: Excalibur (SPELL_83) must set creature animationKind=1u overlay");
  }

  // 3. Unsummon (SPELL_60) on dead corpse refunds mana without removing corpse
  //    (0x0049a4a0 missingTargetRefundTable), & lethal Illusion enters 9-tick
  //    status8cd = -1 fade-out (0x00514a0f).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{1u, 0}, {21u, 1}}, {60u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 1803);
    live.mutate([&](cs::Continuation &c) {
      const auto wPos = c.world.creatures.at(0).ai.position;
      placeActorAt(c, prof, 2u, {wPos.x + 2, wPos.y, wPos.z});
      auto &corpse = c.world.creatures.at(2);
      corpse.ai.health = 0u;
      corpse.ai.active = true;
      corpse.ai.corpseA = 120u;
      corpse.ai.behavior = 5u;
      c.native.wizards->admission.resource.at(0) = 50u * 256u;
    });
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource.at(0);
    live.command(makeActorCast(live, 0u, 60u, 2u));
    for (int t = 0; t < 30; ++t)
      live.step();
    require(live.continuation().world.creatures.at(2).ai.active,
            "Phase1/2: SPELL_60 Unsummon on dead corpse must leave corpse intact");
    require(live.continuation().native.wizards->admission.resource.at(0) >= manaBefore,
            "Phase1/2: SPELL_60 Unsummon on dead corpse must refund spell mana");
  }

  // 4. On-fire DOT (0x005076f0) bypasses Iron Skin (+0x90) while Fire-tile damage
  //    (0x00514860) is mitigated by Iron Skin; lethal death decrements peer.ai.incoming.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{1u, 0}, {21u, 1}}, {58u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 1804);
    live.mutate([&](cs::Continuation &c) {
      auto &ally = c.world.creatures.at(2);
      auto &foe = c.world.creatures.at(3);
      ally.ai.health = 50u;
      ally.ai.maximumHealth = 50u;
      ally.protection8c9 = 0u;
      // Grant strong Iron Skin (+0x90 statusTimer / armor buff) and set on fire.
      c.execution.at(2).mitigation90 = 200u;
      c.maintenance.at(2).status744 = 60u;
      c.maintenance.at(2).status748 = 1u;
      c.maintenance.at(2).status74c = 1u;
      // Wire ally as engaged melee attacker on foe to test 0x0051f5e0(0) incoming decrement.
      ally.ai.engaged = 1u;
      ally.ai.action = 10u;
      ally.ai.target = 3;
      foe.ai.incoming = 1u;
    });
    for (int t = 0; t < 6; ++t)
      live.step();
    require(live.continuation().world.creatures.at(2).ai.health < 50u,
            "Phase1/2: on-fire burning DOT (0x005076f0) must bypass Iron Skin");
    // Now kill ally via lethal on-fire tick and verify foe.ai.incoming decrements to 0.
    live.mutate([&](cs::Continuation &c) {
      auto &ally = c.world.creatures.at(2);
      auto &foe = c.world.creatures.at(3);
      ally.ai.health = 1u;
      ally.ai.engaged = 1u;
      ally.ai.action = 10u;
      ally.ai.target = 3;
      foe.ai.incoming = 1u;
      c.maintenance.at(2).status744 = 60u;
      c.maintenance.at(2).status748 = 1u;
    });
    for (int t = 0; t < 4; ++t)
      live.step();
    require(live.continuation().world.creatures.at(2).ai.health == 0u &&
                live.continuation().world.creatures.at(3).ai.incoming == 0u,
            "Phase1/2: lethal death mid-melee must decrement peer.ai.incoming (0x0051f5e0)");
  }

  // 5. EffectManager 1875-slot pool eviction (ET 26 -> ET 27 shrink keeping flags&0x20)
  //    & SPELL_43 Disenchant under originalRules preserves Fire/Gooey hazards while
  //    dispelling creature statuses, and playerCast is allowed while held by block723.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{1u, 0}, {21u, 1}}, {33u, 43u, 58u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 1805);
    m::Cell blobCell{};
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wPos = c.world.creatures.at(0).ai.position;
      blobCell = {std::clamp(wPos.x + 2, 1, dims.x - 2), wPos.y, wPos.z};
      // Hold player wizard with block723 (entangled) and verify cast admission still succeeds.
      c.world.creatures.at(0).block723 = 1u;
      c.world.creatures.at(0).ai.behavior = 6u;
      // Place an active ET 26 Gooey Blob at blobCell with map flag 0x20.
      const std::size_t idx =
          (std::size_t(blobCell.z) * std::size_t(dims.y) + std::size_t(blobCell.y)) *
              std::size_t(dims.x) +
          std::size_t(blobCell.x);
      c.native.cells[idx].flags |= 0x20u;
      auto &be = c.native.wizards->effects.at(3);
      be = {};
      be.active = true;
      be.generation = 1u;
      be.spell = 33u;
      cs::NativeExtendedEffect bex{};
      bex.kind = cs::NativeExtendedEffectKind::persistentZone;
      bex.owner = 1u;
      bex.source = 1u;
      bex.aim = blobCell;
      bex.origin = blobCell;
      bex.appliedCount = 1u;
      bex.hopsRemaining = 26u;
      bex.remainingTicks = 200u;
      bex.trailCells.push_back(blobCell);
      be.extended = std::move(bex);
      // Verify pool-full eviction morphs ET 26 -> ET 27 (13 ticks) while preserving flags & 0x20.
      encounter::evictPe32EffectsOnPoolFull(c, prof, *c.native.wizards);
      require(be.active && be.extended && be.extended->hopsRemaining == 27u &&
                  be.extended->remainingTicks == 13u,
              "Phase1/2: evictPe32EffectsOnPoolFull must morph ET 26 -> ET 27 (13 ticks)");
      require((c.native.cells[idx].flags & 0x20u) != 0u,
              "Phase1/2: ET 26 -> ET 27 shrink must preserve map flag 0x20 until expiry");
      // Reset back to active ET 26 and cast SPELL_43 Disenchant while held by block723.
      be.extended->hopsRemaining = 26u;
      be.extended->remainingTicks = 200u;
      c.execution.at(3).mitigation90 = 150u;
      placeActorAt(c, prof, 3u, {blobCell.x, blobCell.y, blobCell.z});
    });
    live.command(makeGroundCast(live, 0u, 43u, blobCell));
    for (int t = 0; t < 30; ++t)
      live.step();
    const auto &afterDis = live.continuation();
    require(afterDis.native.wizards->effects.at(3).active,
            "Phase1/2: SPELL_43 Disenchant under originalRules must not cancel Gooey Blob");
  }

  // 6. ET 23 falling collapsed terrain block solid-terrain landing impact
  //    (0x0049a0d1 -> 0x0048ecf0 -> 0x004eb040) morphs destructible tile below it.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{1u, 0}, {21u, 1}}, {38u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 1806);
    std::uint16_t destructibleKind = 0u;
    std::uint16_t expectedMorph = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      const auto rec = game::pe32DecodeBlastTerrainRecord(&prof.native.terrain[k]);
      if (rec.classification94 == 16 && rec.blastResistance > 0u && rec.blastResistance <= 40u &&
          rec.destroyedMorphKind != 0u && rec.destroyedMorphKind != k &&
          rec.chainGroup == game::kPe32BlastNoChainGroup) {
        destructibleKind = std::uint16_t(k);
        expectedMorph = std::uint16_t(rec.destroyedMorphKind);
        break;
      }
    }
    require(destructibleKind != 0u, "Phase1/2: expected destructible morphing terrain tile");
    m::Cell impactCell{};
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wPos = c.world.creatures.at(0).ai.position;
      impactCell = {std::clamp(wPos.x + 3, 1, dims.x - 2), wPos.y, std::max(1, wPos.z)};
      const std::size_t idx =
          (std::size_t(impactCell.z) * std::size_t(dims.y) + std::size_t(impactCell.y)) *
              std::size_t(dims.x) +
          std::size_t(impactCell.x);
      c.native.cells[idx].kind = destructibleKind;
      // Clear air above impactCell so ET 23 falls 2 cells onto it.
      for (int z = impactCell.z + 1; z <= impactCell.z + 3 && z < dims.z; ++z) {
        const std::size_t aIdx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(impactCell.y)) *
                std::size_t(dims.x) +
            std::size_t(impactCell.x);
        c.native.cells[aIdx].kind = 0u;
      }
      auto &ef = c.native.wizards->effects.at(4);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 38u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.resolved = true;
      ex.source = UINT32_MAX;
      ex.target = UINT32_MAX;
      ex.origin = {impactCell.x, impactCell.y, impactCell.z + 2};
      ex.aim = ex.origin;
      ex.radius = 0x17u;
      ex.damage = 100; // collapseWeight -> dmg = (100/2)*1 = 50 >= blastResistance
      ex.strength = ex.origin.z * 16;
      ex.remainingTicks = 64u;
      ef.extended = std::move(ex);
    });
    for (int t = 0; t < 20; ++t)
      live.step();
    const auto dims = live.continuation().world.dimensions;
    const std::size_t idx =
        (std::size_t(impactCell.z) * std::size_t(dims.y) + std::size_t(impactCell.y)) *
            std::size_t(dims.x) +
        std::size_t(impactCell.x);
    require(live.continuation().native.cells[idx].kind == expectedMorph,
            "Phase1/2: ET 23 falling block landing must apply blast damage to impacted tile");
  }
}

void testDiffPickupAllyPe32Parity(const std::filesystem::path &install) {
  // 1. CastSpell (0x0057b710) friendly-fire admission + SPELL_71 Fireball ET 2
  //    max-range expiration (0x00488b19..0x00488b51) under originalRules.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {1u, 1}}, {71u, 86u, 89u, 72u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6101);
    unsigned allySlot = 2u;
    int allyStartHp = 0;
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      const int floorZ = std::max(0, wp.z - 1);
      const std::uint16_t floorKind =
          c.native.cells[(std::size_t(floorZ) * std::size_t(dims.y) + std::size_t(wp.y)) *
                             std::size_t(dims.x) +
                         std::size_t(wp.x)]
              .kind;
      // Configure SPELL_71 range=4 (cutoff 4*32+32=160 fine units = 5 tiles), carve a flat
      // clear corridor x=4..14 at y=wp.y, place Cornelius at x=4 and friendly Redcap at x=14.
      c.native.wizards->spells.at(71).range = 4;
      for (int cx = 3; cx <= 15 && cx < dims.x; ++cx) {
        const std::size_t fIdx =
            (std::size_t(floorZ) * std::size_t(dims.y) + std::size_t(wp.y)) *
                std::size_t(dims.x) +
            std::size_t(cx);
        c.native.cells[fIdx].kind = floorKind;
        c.native.cells[fIdx].flags |= 0x4000u;
        for (int dz = 0; dz < 4 && wp.z + dz < dims.z; ++dz) {
          const std::size_t idx =
              (std::size_t(wp.z + dz) * std::size_t(dims.y) + std::size_t(wp.y)) *
                  std::size_t(dims.x) +
              std::size_t(cx);
          c.native.cells[idx].kind = 0u;
          c.native.cells[idx].flags &= ~0x4000u;
        }
      }
      // Disable enemy wizard (slot 1) & enemy guard (slot 3) so only Fireball could damage allySlot.
      cs::NativeCreatureGeometry geom(c, prof.native);
      for (unsigned es : {1u, 3u}) {
        geom.reserve(c.world.creatures[es], c.world.creatures[es].ai.position, false);
        c.world.creatures[es].ai.active = false;
        c.world.creatures[es].ai.health = 0u;
      }
      placeActorAt(c, prof, 0u, {4, wp.y, wp.z});
      placeActorAt(c, prof, allySlot, {14, wp.y, wp.z});
      allyStartHp = int(c.world.creatures[allySlot].ai.health);
    });
    ensureWizardReady(live, 0);
    // Under originalRules, CastSpell accepts hostile cast on ally even beyond SPELL[71].Range,
    // deducts mana, launches ET 2 Fireball, and ET 2 terminates at Range*32+32 before hitting.
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource[0];
    live.command(makeActorCast(live, 0u, 71u, allySlot));
    bool sawEt2Fireball = false;
    for (int t = 0; t < 25; ++t) {
      live.step();
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.spell == 71u && ef.placement.type == 2u &&
            ef.placement.parameters[20] == 4u * 32u) {
          sawEt2Fireball = true;
        }
      }
    }
    require(live.continuation().native.wizards->admission.resource[0] < manaBefore,
            "DPA (0x0057b710): CastSpell must admit Fireball cast on ally beyond range under originalRules");
    require(sawEt2Fireball,
            "DPA (0x00488b19): SPELL_71 Fireball under originalRules must launch as ET 2 with Range*32 limit");
    require(int(live.continuation().world.creatures[allySlot].ai.health) == allyStartHp,
            "DPA (0x00488b19): SPELL_71 Fireball ET 2 must expire at max range before hitting distant target");
  }

  // 2. Chest dist3 == 0, keep-open chest OBJECT_50, and Mana Sprite (19) 7-tick ANI_37
  //    transient WorldObject lifecycle under originalRules (0x00468428..0x00468466, 0x004685dc).
  {
    auto prof = makeTestProfile(install, {1u, 5u}, {{5u, 0}, {1u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6102);
    m::Cell chestPos{};
    live.mutate([&](cs::Continuation &c) {
      c.native.worldObjects.clear();
      const auto wp = c.world.creatures[0].ai.position;
      chestPos = {wp.x + 1, wp.y, wp.z};
      cs::NativeWorldObject chest{};
      chest.active = true;
      chest.category = cs::NativeWorldObjectKind::chest;
      chest.objectType = 50u;
      chest.position = chestPos;
      chest.health = 0u;
      chest.maximumHealth = 1u;
      chest.magnitude = 1019u; // Authored MPS payload: OBJECT_19 (Mana Sprite)
      chest.owner = 1;         // Unlocked sentinel
      encounter::addWorldObject(c, chest);
    });
    // Adjacent (dist3 == 1): chest must NOT open under originalRules (0x0051a8f0).
    live.step();
    require(live.continuation().native.worldObjects.size() == 1u &&
                live.continuation().native.worldObjects[0].magnitude == 1019u,
            "DPA (0x0051a8f0): chest must NOT open at dist3==1 under originalRules");
    // Step onto chest cell (dist3 == 0): chest stays active (owner=2, emptied) and spawns
    // transient Mana Sprite (19) WorldObject that despawns 7 ticks later.
    live.mutate([&](cs::Continuation &c) {
      chestPos = c.world.creatures[0].ai.position;
      c.native.worldObjects[0].position = chestPos;
      encounter::recordCreaturePickupAnchor(c, 0u, chestPos, true);
    });
    live.step(); // Open tick (t0): Mana Sprite spawned with health=7.
    {
      const auto &wobjs = live.continuation().native.worldObjects;
      require(wobjs.size() == 2u && wobjs[0].active && wobjs[0].owner == 2 && wobjs[0].magnitude == 0u,
              "DPA (0x00468463): opened chest OBJECT_50 must stay active with emptied payload under originalRules");
      require(wobjs[1].active && wobjs[1].objectType == 19u && wobjs[1].position == chestPos,
              "DPA (0x0046842d): Mana Sprite chest must spawn transient OBJECT_19 on open tick");
      bool hasSprite = false;
      for (const auto &sl : live.continuation().world.creatures[0].inventory) {
        if (sl.available && sl.kind == 19u)
          hasSprite = true;
      }
      require(hasSprite, "DPA (0x0046845e): Mana Sprite payload must enter wizard inventory on open tick");
    }
    for (int t = 0; t < 6; ++t) {
      live.step();
      require(live.continuation().native.worldObjects[1].active,
              "DPA (0x004685dc): transient Mana Sprite ANI_37 must remain active for ticks 1..6");
    }
    live.step(); // 7th tick after open: ANI_37 completes -> despawns.
    require(!live.continuation().native.worldObjects[1].active,
            "DPA (0x004685dc): transient Mana Sprite ANI_37 must despawn exactly 7 ticks after open");
  }

  // 3. Lightning ET 21 sky-down raycast (0x0048a270): under originalRules, moving creature
  //    that already released cell(tx, ty, tz).occupant is NOT hit when aiming at old tile.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {1u, 1}}, {72u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6103);
    const unsigned targetSlot = 2u;
    int startHp = 0;
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      // Place Redcap at (wp.x+4, wp.y-1, wp.z) so cell(wp.x+4, wp.y, wp.z).occupant is empty,
      // while its finePosition still sits near the old tile boundary (mimicking 1st motion tick).
      placeActorAt(c, prof, targetSlot, {wp.x + 4, wp.y - 1, wp.z});
      auto &rc = c.world.creatures[targetSlot];
      rc.finePosition = {(wp.x + 4) * 32, wp.y * 32 - 2, wp.z * 16 + 1};
      startHp = int(rc.ai.health);
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0u, 72u, targetSlot));
    for (int t = 0; t < 12; ++t)
      live.step();
    require(int(live.continuation().world.creatures[targetSlot].ai.health) == startHp,
            "DPA (0x0048a270): ET 21 Lightning under originalRules must miss creature that already vacated (tx,ty,tz).occupant");
  }

  // 4. SPELL_86 Illusion (ET 7) exact ceil(st/speed) travel via Pe32Ray3D.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 0}, {21u, 1}}, {86u, 89u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6104);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      const int floorZ = std::max(0, wp.z - 1);
      const std::uint16_t floorKind =
          c.native.cells[(std::size_t(floorZ) * std::size_t(dims.y) + std::size_t(wp.y)) *
                             std::size_t(dims.x) +
                         std::size_t(wp.x)]
              .kind;
      for (int cx = 3; cx <= 13 && cx < dims.x; ++cx) {
        const std::size_t fIdx =
            (std::size_t(floorZ) * std::size_t(dims.y) + std::size_t(wp.y)) *
                std::size_t(dims.x) +
            std::size_t(cx);
        c.native.cells[fIdx].kind = floorKind;
        c.native.cells[fIdx].flags |= 0x4000u;
        for (int dz = 0; dz < 4 && wp.z + dz < dims.z; ++dz) {
          const std::size_t idx =
              (std::size_t(wp.z + dz) * std::size_t(dims.y) + std::size_t(wp.y)) *
                  std::size_t(dims.x) +
              std::size_t(cx);
          c.native.cells[idx].kind = 0u;
          c.native.cells[idx].flags &= ~0x4000u;
        }
      }
      placeActorAt(c, prof, 0u, {4, wp.y, wp.z});
      placeActorAt(c, prof, 2u, {12, wp.y, wp.z});
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0u, 86u, 2u));
    bool sawIllusionCast = false;
    for (int t = 0; t < 16; ++t) {
      live.step();
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.spell == 86u && ef.extended &&
            ef.extended->remainingTicks >= 2u) {
          sawIllusionCast = true;
        }
      }
    }
    require(sawIllusionCast,
            "DPA: SPELL_86 Illusion must launch ET 7 straight-cast delivery with Pe32Ray3D travel ticks");
  }

  // 5. SPELL_50 Lure (0x0048d11d) calls Army::RecordDamage(100, casterOwner) and immediately
  //    breaks an unlocked alliance under originalRules.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 0}, {21u, 1}}, {50u});
    prof.initial.native.wizards->economy.originalRules = true;
    prof.wizardTeams.clear(); // Unlocked alliance
    auto live = encounter::createLive(prof, 6105);
    live.mutate([&](cs::Continuation &c) {
      // Make owner 1 allied with owner 0 (unlocked), and place owner 1's Troll (slot 3) near Cornelius.
      c.world.relation[0][1] = 1;
      c.world.relation[1][0] = 1;
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 3u, {wp.x + 3, wp.y, wp.z});
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0u, 50u, 3u));
    for (int t = 0; t < 25 && live.continuation().world.relation[0][1] != 0; ++t)
      live.step();
    require(live.continuation().world.relation[0][1] == 0 &&
                live.continuation().world.relation[1][0] == 0 &&
                live.continuation().maintenance[3].status780 > 0u,
            "DPA (0x0048d11d): SPELL_50 Lure on unlocked ally must record 100 friendly fire and break alliance");
  }
}

void testAuditHardeningParity(const std::filesystem::path &install) {
  // 1. Lightning ET 21 (0x0048a270): stale dead/corpse occupant in cell.occupant must NOT be targeted.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {1u, 1}}, {72u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6201);
    const unsigned corpseSlot = 2u;
    m::Cell strikeCell{};
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      strikeCell = {wp.x + 3, wp.y, wp.z};
      placeActorAt(c, prof, corpseSlot, strikeCell);
      auto &cr = c.world.creatures[corpseSlot];
      cr.ai.health = 0u; // dead corpse
      const std::size_t idx =
          (std::size_t(strikeCell.z) * std::size_t(dims.y) + std::size_t(strikeCell.y)) *
              std::size_t(dims.x) +
          std::size_t(strikeCell.x);
      c.native.cells[idx].occupant = static_cast<std::uint16_t>(corpseSlot + 1u);
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0u, 72u, strikeCell));
    live.step();
    bool lockedOnCorpse = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 72u && ef.extended &&
          ef.extended->target == corpseSlot) {
        lockedOnCorpse = true;
      }
    }
    require(!lockedOnCorpse,
            "Audit: resolvePe32SkyLightningColumn must ignore non-living occupant slots");
  }

  // 2. Meteor shattering a totem clears links bit 0x0200 (and restores 0x0080) on dz >= 1,
  //    and a direct dz == 0 meteor impact still emits both 1026 and 1013 audio cues.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {1u, 1}}, {69u, 34u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6202);
    m::Cell baseCell{};
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      baseCell = {wp.x + 3, wp.y, wp.z};
      const auto spec = game::pe32TotemPillarSpec(69u);
      for (int dz = 0; dz < spec.pillarHeight && baseCell.z + dz < dims.z; ++dz) {
        const std::size_t idx =
            (std::size_t(baseCell.z + dz) * std::size_t(dims.y) + std::size_t(baseCell.y)) *
                std::size_t(dims.x) +
            std::size_t(baseCell.x);
        c.native.cells[idx].kind = static_cast<std::uint16_t>(spec.baseTileId + dz);
        c.native.cells[idx].links = static_cast<std::uint16_t>((c.native.cells[idx].links & 0xff7cu) | 0x0200u);
        c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
      }
      auto &s = *c.native.wizards;
      // Place active totem effect and falling Meteor child into existing free effect slots.
      auto allocFreeEffect = [&]() -> cs::NativeWizardEffect & {
        for (auto &ef : s.effects) {
          if (!ef.active)
            return ef;
        }
        throw std::runtime_error("no free effect slot");
      };
      auto &totemEff = allocFreeEffect();
      totemEff.active = true;
      totemEff.spell = 69u;
      totemEff.generation = std::max(1u, totemEff.generation + 1u);
      cs::NativeExtendedEffect tex{};
      tex.kind = cs::NativeExtendedEffectKind::totem;
      tex.owner = 1u;
      tex.source = 1u;
      tex.aim = baseCell;
      tex.remainingTicks = 200u;
      tex.appliedCount = 1u;
      totemEff.extended = tex;
      // Falling Meteor child aimed directly at baseCell (dz == 0)
      auto &meteorEff = allocFreeEffect();
      meteorEff.active = true;
      meteorEff.spell = 34u;
      meteorEff.generation = std::max(1u, meteorEff.generation + 1u);
      cs::NativeExtendedEffect mex{};
      mex.kind = cs::NativeExtendedEffectKind::lightning;
      mex.owner = 0u;
      mex.source = 0u;
      mex.aim = baseCell;
      mex.target = UINT32_MAX;
      mex.hopsRemaining = 24u;
      mex.pulseInterval = unsigned(baseCell.z * 16 + 15);
      mex.strength = int(mex.pulseInterval) + 12;
      mex.remainingTicks = 20u;
      mex.resolved = false;
      meteorEff.extended = mex;
    });
    live.step();
    const auto &c = live.continuation();
    const auto dims = c.world.dimensions;
    const std::size_t upperIdx =
        (std::size_t(baseCell.z + 1) * std::size_t(dims.y) + std::size_t(baseCell.y)) *
            std::size_t(dims.x) +
        std::size_t(baseCell.x);
    require(c.native.cells[upperIdx].kind == 0u &&
                (c.native.cells[upperIdx].links & 0x0200u) == 0u &&
                (c.native.cells[upperIdx].links & 0x0080u) != 0u,
            "Audit: Meteor shattering totem must clear links bit 0x0200 and restore 0x0080 on dz >= 1");
    bool saw1026 = false;
    bool saw1013 = false;
    for (const auto &cue : encounter::simulationCues(c)) {
      if (cue.kind == encounter::SimulationCueKind::actionAudio && cue.spellOrCueId == 1026u)
        saw1026 = true;
      if (cue.kind == encounter::SimulationCueKind::actionAudio &&
          cue.spellOrCueId == game::kPe32SoundBlastExplode)
        saw1013 = true;
    }
    require(saw1026 && saw1013,
            "Audit: Meteor hitting totem at dz == 0 must emit both 1026 (totem destroy) and 1013 (impact)");
  }

  // 3. Padded Scythian Bow draw (parameters[57] == 1u) must NOT emit phantom 1031 SFX
  //    on t+31 if the target died before release.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {1u, 1}}, {78u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6203);
    unsigned bowProjIdx = 0u;
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 3u, {wp.x + 4, wp.y, wp.z});
      // Kill target before the padded draw reaches t+31 (parameters[62] == 2 -> 1).
      c.world.creatures[3].ai.health = 0u;
      cs::NativeCreatureProjectile *slotPtr = nullptr;
      for (unsigned i = 0u; i < c.native.projectiles.size(); ++i) {
        if (!c.native.projectiles[i].active) {
          slotPtr = &c.native.projectiles[i];
          bowProjIdx = i;
          break;
        }
      }
      if (!slotPtr) {
        bowProjIdx = unsigned(c.native.projectiles.size());
        c.native.projectiles.emplace_back();
        slotPtr = &c.native.projectiles.back();
      }
      auto &pr = *slotPtr;
      pr = {};
      pr.active = true;
      pr.generation = 1u;
      pr.spell = game::kPe32ScythianBowArrowSpellId;
      pr.attacker = 0u;
      pr.target = 3u;
      pr.owner = 0;
      pr.damage = 20;
      pr.remaining = 48u;
      pr.placement.active = true;
      pr.placement.initialized = true;
      pr.placement.type = 4u;
      pr.placement.parameters[57] = 1u; // padded recycled low slot
      pr.placement.parameters[62] = 2u; // next tick decrements to 1 (t+31 release tick)
      pr.placement.parameters[20] = 9u * 32u;
    });
    live.step();
    const auto &c = live.continuation();
    bool sawBowFire = false;
    for (const auto &cue : encounter::simulationCues(c)) {
      if (cue.kind == encounter::SimulationCueKind::effectCue &&
          cue.spellOrCueId == game::kPe32SoundScythianBowFire) {
        sawBowFire = true;
      }
    }
    require(!sawBowFire && !c.native.projectiles[bowProjIdx].active,
            "Audit: padded Scythian Bow draw must abort cleanly on t+31 without phantom 1031 SFX when target is dead");
  }

  // 4. Ornithopter (SPELL_84) ET 30 effect slot lifecycle (Chaos.exe 0x0048e3c5..0x0048e3d0 ->
  //    0x0048ce8d -> 0x004943f0): ET 30 occupies an active s.effects slot during warmup,
  //    then destroys itself immediately upon equipping the wizard (freeing its slot for
  //    later allocations, unlike Scythian Bow ET 52). Equip replacement and Earthbind still
  //    clear flight809 and animationKind cleanly.
  {
    auto hasActiveSpellForTarget = [](const cs::LiveSession &live, unsigned spell,
                                      unsigned targetSlot) -> bool {
      const auto &c = live.continuation();
      if (!c.native.wizards)
        return false;
      for (const auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.spell == spell && ef.extended &&
            ef.extended->target == targetSlot) {
          return true;
        }
      }
      return false;
    };

    // (a) Warmup slot + immediate free on equip, then equip replacement by Excalibur (83).
    {
      auto prof = makeTestProfile(install, {1u}, {}, {83u, 84u});
      prof.initial.native.wizards->economy.originalRules = true;
      auto live = encounter::createLive(prof, 7121);
      live.command(makeActorCast(live, 0, 84, 0));
      live.step();
      require(hasActiveSpellForTarget(live, 84u, 0u),
              "Audit: Ornithopter (84) ET 30 must occupy an active s.effects slot during warmup");
      for (int t = 0; t < 45 && live.continuation().maintenance.at(0).flight809 == 0u; ++t)
        live.step();
      require(live.continuation().world.creatures.at(0).animationKind == 3u &&
                  live.continuation().maintenance.at(0).flight809 > 0u &&
                  !hasActiveSpellForTarget(live, 84u, 0u),
              "Audit: Ornithopter (84) ET 30 must destroy itself immediately on equip (0x0048ce8d)");
      live.command(makeActorCast(live, 0, 83, 0));
      for (int t = 0; t < 45 && live.continuation().world.creatures.at(0).animationKind != 1u; ++t)
        live.step();
      require(live.continuation().world.creatures.at(0).animationKind == 1u &&
                  live.continuation().maintenance.at(0).flight809 == 0u &&
                  !hasActiveSpellForTarget(live, 83u, 0u),
              "Audit: replacing Ornithopter (84) with Excalibur (83) must clear flight809 and free ET 30");
    }

    // (b) Earthbind (44) grounding an Ornithopter-equipped wizard clears flight809 cleanly.
    {
      auto prof = makeTestProfile(install, {1u}, {}, {44u, 84u});
      prof.initial.native.wizards->economy.originalRules = true;
      auto live = encounter::createLive(prof, 7122);
      live.command(makeActorCast(live, 0, 84, 0));
      for (int t = 0; t < 45 && live.continuation().maintenance.at(0).flight809 == 0u; ++t)
        live.step();
      require(live.continuation().maintenance.at(0).flight809 > 0u &&
                  !hasActiveSpellForTarget(live, 84u, 0u),
              "Audit: Ornithopter (84) must be equipped with ET 30 freed before Earthbind test");
      live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
        auto fx = encounter::consequences(prof)(c);
        fx.bindCommands(commands);
        unsigned freeSlot = 0u;
        const auto &effects = c.native.wizards->effects;
        while (freeSlot < effects.size() && effects[freeSlot].active)
          ++freeSlot;
        mnm::reconstruction::casting::CastEffectDescriptor d{};
        const auto p0 = c.world.creatures[0].ai.position;
        d[3] = unsigned(p0.x * 32 + 16);
        d[4] = unsigned(p0.y * 32 + 16);
        d[5] = unsigned(p0.z * 16 + 8);
        d[6] = 1u; // enemy wizard 1
        d[7] = 0u; // target wizard 0
        d[8] = 44u; // Earthbind
        encounter::createExtendedSpellEffect(c, prof, commands, fx, freeSlot, 11u, d);
      });
      for (int t = 0; t < 15 && live.continuation().maintenance.at(0).flight110 == 0u; ++t)
        live.step();
      require(live.continuation().maintenance.at(0).flight110 > 0u &&
                  live.continuation().maintenance.at(0).flight809 == 0u &&
                  live.continuation().world.creatures.at(0).animationKind == 0u &&
                  !hasActiveSpellForTarget(live, 84u, 0u),
              "Audit: Earthbind (44) tearing down Ornithopter must clear flight809");
    }
  }

  // 5. 2x2 mid-segment North move (dy = -1): mission-level unreserve in relocateActor,
  //    defeatActor, and exitActorThroughPortal must release segPos first and never clobber
  //    a neighbor occupying the stale a.ai.position y == 1 row (Chaos.exe 0x0050951b).
  {
    const std::string trollScript =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = BigTroll\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Cornelius\n"
        "Temporary = True\n"
        "DeploymentLocation = CF50 Hermes1\n"
        "CreatureType = 17\n";
    encounter::InstalledMissionLoadOptions c1Opts;
    c1Opts.realm = "Celtic";
    c1Opts.regionId = 1;
    c1Opts.difficulty = 1;
    c1Opts.seed = 29u;
    c1Opts.regionSeed = 29u;
    c1Opts.autoCompleteDialogue = true;
    c1Opts.startEnemyWizardDormant = true;
    c1Opts.stitchFullRegion = true;
    c1Opts.scriptOverrideText = trollScript;
    auto loadedC1 = encounter::loadInstalledCampaignMission(install, c1Opts);
    auto mission = loadedC1.start(29u);
    for (int t = 0; t < 3 && !mission.findActor("BigTroll"); ++t)
      (void)mission.step();
    const auto *trollBinding = mission.findActor("BigTroll");
    require(trollBinding != nullptr, "Audit: BigTroll must deploy on Celtic 1");
    const unsigned trollSlot = trollBinding->slot;
    const auto &cDeploy = mission.continuation();
    const auto dims = cDeploy.world.dimensions;
    auto cellIdx = [&](int x, int y, int z) -> std::size_t {
      const int nx = ((x % dims.x) + dims.x) % dims.x;
      const int ny = ((y % dims.y) + dims.y) % dims.y;
      return (std::size_t(z) * std::size_t(dims.y) + std::size_t(ny)) * std::size_t(dims.x) +
             std::size_t(nx);
    };
    const auto startPos = cDeploy.world.creatures.at(trollSlot).ai.position;
    require(cDeploy.world.creatures.at(trollSlot).width == 2u,
            "Audit: BigTroll (species 21) must have 2x2 footprint");
    // Order BigTroll to walk North so it enters a live mid-segment dy = -1 step.
    game::CreatureIntent walkNorth;
    walkNorth.actor = game::Handle{trollSlot, cDeploy.generations.at(trollSlot)};
    walkNorth.kind = game::CreatureOrderKind::move;
    walkNorth.position = game::Point{startPos.x, std::max(2, startPos.y - 6), startPos.z};
    mission.command(walkNorth);
    m::Cell basePos{};
    m::Cell segPos{};
    bool sawNorthMidSeg = false;
    for (int t = 0; t < 40; ++t) {
      (void)mission.step();
      const auto &c = mission.continuation();
      const auto &tr = c.world.creatures.at(trollSlot);
      if (tr.ai.motion && trollSlot < c.actions.segments.size()) {
        const auto &seg = c.actions.segments[trollSlot];
        if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
          const auto sp = seg.route[seg.cursor].position;
          if (sp.x == tr.ai.position.x && sp.y == tr.ai.position.y - 1 &&
              sp.z == tr.ai.position.z &&
              c.native.cells.at(cellIdx(sp.x, sp.y, sp.z)).occupant ==
                  std::uint16_t(trollSlot + 1u)) {
            basePos = tr.ai.position;
            segPos = sp;
            sawNorthMidSeg = true;
            break;
          }
        }
      }
    }
    require(sawNorthMidSeg,
            "Audit: BigTroll must enter a mid-segment North (dy = -1) move holding segPos occupancy");
    // Place Cornelius on BigTroll's vacated stale y == 1 row: (basePos.x, basePos.y + 1, basePos.z).
    const m::Cell neighborPos{basePos.x, basePos.y + 1, basePos.z};
    require(mission.relocateActor("Cornelius",
                                  game::Point{neighborPos.x, neighborPos.y, neighborPos.z}),
            "Audit: Cornelius must relocate onto BigTroll's vacated y == 1 cell");
    const auto corneliusPos = mission.continuation().world.creatures.at(0).ai.position;
    require(corneliusPos == neighborPos &&
                mission.continuation().native.cells
                        .at(cellIdx(neighborPos.x, neighborPos.y, neighborPos.z))
                        .occupant == 1u,
            "Audit: Cornelius must own BigTroll's vacated stale y == 1 cell before unreserve");
    const auto cpBytes = mission.exportCheckpointBytes();

    // (a) relocateActor on mid-segment 2x2 BigTroll must preserve Cornelius on stale y == 1 row.
    {
      auto mReloc = loadedC1.resume(cpBytes);
      (void)mReloc.relocateActor("BigTroll", game::Point{startPos.x + 3, startPos.y, startPos.z});
      require(mReloc.continuation().native.cells
                      .at(cellIdx(neighborPos.x, neighborPos.y, neighborPos.z))
                      .occupant == 1u,
              "Audit: relocateActor must NOT clobber neighbor occupant on stale y == 1 row");
    }
    // (b) defeatActor on mid-segment 2x2 BigTroll must release segPos and preserve Cornelius.
    {
      auto mDefeat = loadedC1.resume(cpBytes);
      require(mDefeat.defeatActor("BigTroll"),
              "Audit: defeatActor must succeed on mid-segment 2x2 BigTroll");
      const auto &cellsAfter = mDefeat.continuation().native.cells;
      require(cellsAfter.at(cellIdx(segPos.x, segPos.y, segPos.z)).occupant == 0xffffu &&
                  cellsAfter.at(cellIdx(basePos.x, basePos.y, basePos.z)).occupant == 0xffffu,
              "Audit: defeatActor must release BigTroll's owned mid-segment footprint");
      require(cellsAfter.at(cellIdx(neighborPos.x, neighborPos.y, neighborPos.z)).occupant == 1u,
              "Audit: defeatActor must NOT clobber neighbor occupant on stale y == 1 row");
    }
    // (c) exitActorThroughPortal on mid-segment 2x2 BigTroll must release segPos and preserve Cornelius.
    {
      auto mExit = loadedC1.resume(cpBytes);
      require(mExit.exitActorThroughPortal("BigTroll"),
              "Audit: exitActorThroughPortal must succeed on mid-segment 2x2 BigTroll");
      const auto &cellsAfter = mExit.continuation().native.cells;
      require(cellsAfter.at(cellIdx(segPos.x, segPos.y, segPos.z)).occupant == 0xffffu &&
                  cellsAfter.at(cellIdx(basePos.x, basePos.y, basePos.z)).occupant == 0xffffu,
              "Audit: exitActorThroughPortal must release BigTroll's owned mid-segment footprint");
      require(cellsAfter.at(cellIdx(neighborPos.x, neighborPos.y, neighborPos.z)).occupant == 1u,
              "Audit: exitActorThroughPortal must NOT clobber neighbor occupant on stale y == 1 row");
    }
  }
}

void testArtifactUseLiveWineSweepParity(const std::filesystem::path &install) {
  // 1. 26-unique-item cap includes wizard's known spells (Creature+0x56c, 0x00509dd0).
  {
    auto prof = makeTestProfile(install, {1u}, {}, {41u, 42u, 43u, 55u, 71u, 72u, 73u, 74u, 82u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7110);
    unsigned knownSpells = 0u;
    for (const auto &ctrl : live.continuation().native.wizards->controllers) {
      if (ctrl.actor == 0u) {
        for (unsigned sp = 0u; sp < ctrl.learned.size(); ++sp) {
          if (ctrl.learned[sp] && sp != 0u && sp != 24u && sp != 25u && sp != 26u)
            ++knownSpells;
        }
      }
    }
    require(knownSpells >= 9u && knownSpells < 26u, "expected 9..25 known spells on test wizard");
    const unsigned room = 26u - knownSpells;
    const std::array<unsigned, 20> pool{0u, 1u, 2u, 3u, 4u, 6u, 7u, 8u, 9u, 10u,
                                        11u, 12u, 13u, 14u, 16u, 17u, 18u, 19u, 20u, 21u};
    for (unsigned i = 0u; i < room; ++i) {
      require(encounter::giveInventoryItem(live, prof, 0u, pool[i], false),
              "wizard must accept unique regular items up to (26 - knownSpells)");
    }
    require(!encounter::giveInventoryItem(live, prof, 0u, pool[room], false),
            "next unique regular item must be rejected once (knownSpells + uniqueItems) == 26");
    require(encounter::giveInventoryItem(live, prof, 0u, pool[0], false),
            "stacking into an existing item slot must still succeed at the 26-unique cap");
  }

  // 2. Inventory use_item rejects objectId > 84 (0x00509af8), and RBF-16 Effigy 84 (0x00509b32):
  //    default Native frees slot 84 at 0 charges, while strictPe32Effigy84SlotLeak keeps the ghost slot.
  for (bool strictLeak : {false, true}) {
    auto prof = makeTestProfile(install, {1u, 23u}, {{23u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    prof.strictPe32Effigy84SlotLeak = strictLeak;
    auto live = encounter::createLive(prof, 7107);
    require(encounter::giveInventoryItem(live, prof, 0u, 97u, false),
            "wizard must accept ingredient 97 into inventory");
    require(encounter::giveInventoryItem(live, prof, 0u, 84u, false),
            "wizard must accept Champion of Chaos Effigy 84 into inventory");
    // Find ingredient 97 slot and verify use_item refuses objectId > 84.
    unsigned slot97 = UINT32_MAX, slot84 = UINT32_MAX;
    for (unsigned i = 0u; i < live.continuation().world.creatures[0].inventory.size(); ++i) {
      const auto &sl = live.continuation().world.creatures[0].inventory[i];
      if (sl.available && sl.kind == 97u)
        slot97 = i;
      if (sl.available && sl.kind == 84u)
        slot84 = i;
    }
    require(slot97 != UINT32_MAX && slot84 != UINT32_MAX, "expected slots for 97 and 84");
    require(!encounter::activateInventoryArtifact(live, prof, 0u, slot97),
            "0x00509af8: use_item must reject objectId > 84 (ingredient 97)");
    // Exhaust all charges on Effigy 84.
    const unsigned charges = live.continuation().world.creatures[0].inventory[slot84].count;
    require(charges > 0u, "Effigy 84 must start with positive charges");
    for (unsigned k = 0u; k < charges; ++k) {
      require(encounter::activateInventoryArtifact(live, prof, 0u, slot84),
              "Effigy 84 activation must succeed while charges > 0");
    }
    const auto &after84 = live.continuation().world.creatures[0].inventory[slot84];
    if (strictLeak) {
      require(after84.available != 0u && after84.kind == 84u && after84.count == 0u,
              "strictPe32Effigy84SlotLeak must preserve retail 0-charge ghost slot 84");
    } else {
      require(after84.available == 0u && after84.count == 0u,
              "RBF-16 default native fix must clear Effigy 84 slot when charges reach 0");
    }
  }

  // 3. Campaniform Bell (11, 0x00467226): stuns Undead (physical != 0), spares living non-undead;
  //    Tangle Seed (60, 0x00467f0a): spawns with 100-tick germination fuse;
  //    Holy Water (18, 0x00468e48): spawns SPELL_38 BlastWave nodes + 1875 pool lease.
  {
    auto prof = makeTestProfile(install, {1u, 10u, 11u}, {{10u, 1}, {11u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7105);
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {wp.x + 2, wp.y, wp.z}); // Living Redcap (physical == 0)
      placeActorAt(c, prof, 3u, {wp.x + 3, wp.y, wp.z}); // Undead Skeleton (physical != 0)
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
    });
    require(encounter::giveInventoryItem(live, prof, 0u, 11u, false), "give Bell 11");
    require(encounter::giveInventoryItem(live, prof, 0u, 60u, false), "give Tangle Seed 60");
    require(encounter::giveInventoryItem(live, prof, 0u, 18u, false), "give Holy Water 18");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u), "activate Bell 11");
    require(live.continuation().world.creatures[2].ai.behavior != 8u,
            "0x00467226: Campaniform Bell must NOT stun living non-undead Redcap");
    require(live.continuation().world.creatures[3].ai.behavior == 8u,
            "0x00467226: Campaniform Bell must stun Undead Skeleton");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 1u), "activate Tangle Seed 60");
    bool sawSeedFuse = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 35u && ef.extended && ef.extended->pulseCounter == 100u)
        sawSeedFuse = true;
    }
    require(sawSeedFuse, "0x00467f0a: Tangle Seed 60 must spawn with 100-tick germination fuse");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 2u), "activate Holy Water 18");
    require(!live.continuation().native.wizards->holyWaterNodes.empty() &&
                !live.continuation().native.wizards->blastPoolLeases.empty(),
            "0x00468e48: Holy Water 18 must populate holyWaterNodes and BlastWave pool lease");
  }

  // 4. Talisman of Spite (22, 0x00467610) launches real SPELL_71 ET 2 Fireballs under originalRules;
  //    Keys (51/52/16, 0x00466bb0) consume 1 charge under originalRules when a free effect slot exists.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7104);
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {wp.x + 4, wp.y, wp.z});
      c.world.creatures[2].ai.visible[0] = 30u;
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
    });
    require(encounter::giveInventoryItem(live, prof, 0u, 22u, false), "give Spite 22");
    require(encounter::giveInventoryItem(live, prof, 0u, 51u, false), "give Door Key 51");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u), "activate Spite 22");
    bool sawSpiteFireball = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 71u && ef.placement.type == 2u)
        sawSpiteFireball = true;
    }
    require(sawSpiteFireball, "0x00467610: Talisman of Spite must spawn real SPELL_71 ET 2 Fireball");
    // Step 1 tick: SPELL_71 ET 2 must spawn an ET 19 trail slot under originalRules.
    live.step();
    bool sawFireballTrail19 = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.placement.type == 19u && ef.extended && ef.extended->hopsRemaining == 19u)
        sawFireballTrail19 = true;
    }
    require(sawFireballTrail19,
            "0x00497666: SPELL_71 Fireball must allocate ET 19 trail slot under originalRules");
    // Step until impact: Fireball slot must transition into ET 13 explosion smoke.
    bool sawFireballSmoke13 = false;
    for (int t = 0; t < 16 && !sawFireballSmoke13; ++t) {
      live.step();
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.placement.type == 13u && ef.extended &&
            ef.extended->hopsRemaining == 13u) {
          sawFireballSmoke13 = true;
          break;
        }
      }
    }
    require(sawFireballSmoke13,
            "0x0048b191: SPELL_71 Fireball must transition to ET 13 smoke on impact under originalRules");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 1u),
            "0x00466bb0: Key 51 must activate & consume charge under originalRules when effect slot free");
    require(live.continuation().world.creatures[0].inventory[1].count == 0u,
            "0x00466bb0: Key 51 charge must decrement on activation");
  }

  // 5. Thor's Hammer (10, ET 0x39) impact under originalRules must deal damage WITHOUT
  //    forging ai.recent retaliation (0x004990c9 -> 0x0048ecf0 -> 0x00514860).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7111);
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {wp.x + 2, wp.y, wp.z});
      c.world.creatures[2].ai.visible[0] = 30u;
      c.world.creatures[2].ai.recent = 0u;
      c.world.creatures[2].ai.age = 0;
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
    });
    const unsigned hpBefore = live.continuation().world.creatures[2].ai.health;
    require(encounter::giveInventoryItem(live, prof, 0u, 10u, false), "give Thor's Hammer 10");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u), "activate Thor's Hammer 10");
    for (int t = 0; t < 12; ++t) {
      live.step();
      if (live.continuation().world.creatures[2].ai.health < hpBefore)
        break;
    }
    const auto &victim = live.continuation().world.creatures[2];
    require(victim.ai.health < hpBefore, "ET 0x39 Thor's Hammer must damage enemy target");
    require(victim.ai.recent == 0u,
            "0x004990c9: ET 0x39 Thor's Hammer must NOT forge ai.recent retaliation under originalRules");
  }

  // 6. Syrinx Pipes (27, 0x0051ec80): only clears target on chasing/engaged peers
  //    (behavior in {3, 9, 10, 11}), leaving already-idle peers (behavior == 1) untouched.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {10u, 0}, {10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7112);
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {wp.x - 2, wp.y, wp.z}); // idle ally (behavior 1)
      placeActorAt(c, prof, 3u, {wp.x - 3, wp.y, wp.z}); // chasing ally (behavior 3)
      placeActorAt(c, prof, 4u, {wp.x + 2, wp.y, wp.z}); // enemy target
      c.world.creatures[2].ai.behavior = 1u;
      c.world.creatures[2].ai.action = 2u;
      c.world.creatures[2].ai.target = 4;
      c.world.creatures[3].ai.behavior = 3u;
      c.world.creatures[3].ai.action = 2u;
      c.world.creatures[3].ai.target = 4;
      c.world.creatures[4].ai.visible[0] = 30u;
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
      if (!c.execution.empty())
        c.execution[0].power84 = 0u;
      if (c.native.wizards && !c.native.wizards->controllers.empty())
        c.native.wizards->controllers[0].spellbook.controlLimit = 8u;
    });
    require(encounter::giveInventoryItem(live, prof, 0u, 27u, false), "give Syrinx Pipes 27");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u), "activate Syrinx Pipes 27");
    const auto &cAfter = live.continuation();
    require(cAfter.world.creatures[4].ai.owner == 0, "Syrinx Pipes must charm enemy target");
    require(cAfter.world.creatures[3].ai.behavior == 1u && cAfter.world.creatures[3].ai.action == 1u,
            "0x0051ec80: Syrinx Pipes must reset chasing peer (behavior 3) targeting charmed creature");
    require(cAfter.world.creatures[2].ai.behavior == 1u && cAfter.world.creatures[2].ai.action == 2u,
            "0x0051ec80: Syrinx Pipes must NOT reset already-idle peer (behavior 1) with stale target");
  }

  // 7. SPELL_58 Fire cluster EffectManager slot interleaving: creature projectile fired
  //    while an unassigned effect occupies ord 0 and Fire tiles occupy ord 1, 2, 4 must
  //    record kPe32ProjectileFireClusterOrdParam == 4 (ord 3, between Fire #2 and #3).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7113);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {wp.x - 2, wp.y, wp.z}); // allied Redcap
      placeActorAt(c, prof, 3u, {wp.x + 3, wp.y, wp.z}); // enemy Redcap
      c.world.creatures[3].ai.visible[0] = 30u;
      c.world.creatures[2].ai.visible[1] = 30u;
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
      commands.target(c.world.creatures[2], 3);
      // Put unassigned Lightning 72 in slot 0 (ord 0), Fire cluster in slot 1 (ords 1, 2, 4).
      auto &s = *c.native.wizards;
      auto &e0 = s.effects.at(0);
      e0 = {};
      e0.active = true;
      e0.generation = 1u;
      e0.spell = 72u;
      cs::NativeExtendedEffect ex0{};
      ex0.kind = cs::NativeExtendedEffectKind::lightning;
      ex0.pulseCounter = 30u;
      ex0.remainingTicks = 30u;
      e0.extended = ex0;

      auto &e1 = s.effects.at(1);
      e1 = {};
      e1.active = true;
      e1.generation = 1u;
      e1.spell = 58u;
      cs::NativeExtendedEffect ex1{};
      ex1.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex1.hopsRemaining = 64u;
      ex1.damage = 80;
      ex1.radius = 0u;
      ex1.appliedCount = 20u;
      ex1.remainingTicks = 200u;
      ex1.trailCells = {{wp.x, wp.y, wp.z}, {wp.x + 1, wp.y, wp.z}, {wp.x, wp.y + 1, wp.z}};
      e1.placement.parameters[0] = (1u << 22u) | (200u << 11u) | 1u;
      e1.placement.parameters[1] = (2u << 22u) | (200u << 11u) | 1u;
      e1.placement.parameters[2] = (4u << 22u) | (200u << 11u) | 1u;
      e1.extended = ex1;
    });
    // Step until allied Redcap launches a projectile, and check its FireClusterOrd == 4 (ord 3).
    unsigned foundOrd1 = 0u;
    for (int t = 0; t < 25 && foundOrd1 == 0u; ++t) {
      live.step();
      for (const auto &pr : live.continuation().native.projectiles) {
        if (pr.active && pr.placement.parameters[encounter::kPe32ProjectileFireClusterOrdParam] > 0u) {
          foundOrd1 = pr.placement.parameters[encounter::kPe32ProjectileFireClusterOrdParam];
          break;
        }
      }
    }
    require(foundOrd1 == 4u,
            "EffectManager Fire cluster interleaving: projectile must allocate ord 3 (param=4) when ord 0=Lightning and ords 1,2,4=Fire");
  }
}

void testEvtTrapsDiplomacyPe32Parity(const std::filesystem::path &install) {
  // (a) Greek 10: map-authored COLLAPSE door clears full Z=6..10 column,
  //     opened portal stamps 0x16e (366) pedestal tile, and player portal entry
  //     pre-arms Stun(beh=8/act=14), sets status8cd=-1 & victory at +25,
  //     records portalExited reward, and dematerializes after 9-tick PRINTFX_8 fade.
  {
    const std::string g10Script =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = TRAP\n"
        "NumberOfActions = 1\n"
        "TimeElapsed = 2\n"
        "TrapTargetLocation = GV62 Cell Two Door\n"
        "TrapTarget = LOCATION\n"
        "TerrainEvent = COLLAPSE\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = PORTAL\n"
        "NumberOfActions = 1\n"
        "Complete1 = 1\n"
        "PortalPosition = LOCATION\n"
        "PortalLocation = GV62 Deploy Portal\n";
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Greek";
    opts.regionId = 10;
    opts.difficulty = 1;
    opts.seed = 7105u;
    opts.regionSeed = 7105u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = g10Script;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto mission = loaded.start(7105u);
    for (int t = 0; t < 4; ++t)
      (void)mission.step();
    const auto &c4 = mission.continuation();
    const auto dims = c4.world.dimensions;
    auto cellKind = [&](int x, int y, int z) -> std::uint16_t {
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
          std::size_t(x);
      return c4.native.cells.at(idx).kind;
    };
    for (int z = 6; z <= 10; ++z) {
      require(cellKind(10, 39, z) == 0u && cellKind(10, 40, z) == 0u,
              "map-authored COLLAPSE door must clear full Z=6..10 column");
    }
    require(!mission.portals().empty(), "Greek 10 EVENT_2 portal must open");
    const auto pCell = mission.portals().front().arenaPosition;
    require(cellKind(pCell.x, pCell.y, pCell.z) == 0x16eu,
            "0x0049335c opened portal must stamp stone pedestal tile 0x16e (366)");
    game::CreatureIntent walkPortal;
    walkPortal.actor = game::Handle{0u, c4.generations.at(0)};
    walkPortal.kind = game::CreatureOrderKind::move;
    walkPortal.position = game::Point{pCell.x, pCell.y, pCell.z};
    mission.command(walkPortal);
    bool sawEntryStun = false;
    bool sawFadeAtVictory = false;
    bool sawVanishAfterFade = false;
    for (int t = 0; t < 90; ++t) {
      const auto rep = mission.step();
      const auto &c = mission.continuation();
      const auto &w = c.world.creatures.at(0);
      if (w.ai.active && w.ai.behavior == 8u && w.ai.action == 14u &&
          w.ai.position == pCell) {
        sawEntryStun = true;
      }
      if (rep.outcome == encounter::MissionOutcome::victory && w.ai.active &&
          c.maintenance.at(0).status8cd == -1) {
        sawFadeAtVictory = true;
      }
      if (sawFadeAtVictory && !w.ai.active) {
        sawVanishAfterFade = true;
        break;
      }
    }
    require(sawEntryStun && sawFadeAtVictory && sawVanishAfterFade,
            "player portal entry must stun (beh=8/act=14), set status8cd=-1 on victory, then vanish after 9-tick PRINTFX_8 fade");
    require(!mission.rewardHistory().empty() &&
                mission.rewardHistory().back().kind == encounter::MissionRewardKind::portalExited,
            "player portal exit must record MissionRewardKind::portalExited");
  }

  // (b) Celtic 1: mid-combat DIPLOMACY FriendlyArmy ceasefire resets active attackers
  //     (0x0056abe5 + 0x0051edf0) and CanView=True shares visibility (visible[0]==30).
  {
    const std::string dipScript =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = DipAlly\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Cornelius\n"
        "Temporary = True\n"
        "DeploymentLocation = CF50 Redcap1_1\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = DipFoe\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = True\n"
        "DeploymentLocation = CF50 Hermes1\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_3]\n"
        "Valid = True\n"
        "EventType = DIPLOMACY\n"
        "NumberOfActions = 1\n"
        "TimeElapsed = 12\n"
        "DiplomacyArmy = Camulos\n"
        "FriendlyArmy = Cornelius\n"
        "\n"
        "[EVENT_4]\n"
        "Valid = True\n"
        "EventType = DIPLOMACY\n"
        "NumberOfActions = 1\n"
        "Complete1 = 3\n"
        "PrePause = 2\n"
        "DiplomacyArmy = Cornelius\n"
        "ViewArmy = Camulos\n"
        "CanView = True\n";
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 7101u;
    opts.regionSeed = 7101u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = dipScript;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto mission = loaded.start(7101u);
    (void)mission.step();
    const auto *ally = mission.findActor("DipAlly");
    const auto *foe = mission.findActor("DipFoe");
    require(ally && foe, "diplomacy test actors must deploy");
    game::CreatureIntent atk;
    atk.actor = game::Handle{ally->slot, mission.continuation().generations.at(ally->slot)};
    atk.kind = game::CreatureOrderKind::attack;
    atk.target = game::Handle{foe->slot, mission.continuation().generations.at(foe->slot)};
    mission.command(atk);
    for (int t = 2; t <= 11; ++t)
      (void)mission.step();
    require(mission.continuation().world.creatures.at(ally->slot).ai.behavior == 3u,
            "DipAlly must be actively pursuing DipFoe before ceasefire");
    (void)mission.step(); // tick 12: FriendlyArmy ceasefire
    const auto &ally12 = mission.continuation().world.creatures.at(ally->slot);
    require(ally12.ai.behavior == 1u || ally12.ai.pending == 1u,
            "0x0056abe5 FriendlyArmy ceasefire must reset pursuing attacker to beh=1 (or pending=1 mid-step)");
    for (int t = 13; t <= 35; ++t)
      (void)mission.step();
    require(mission.continuation().world.creatures.at(ally->slot).ai.behavior == 1u,
            "0x0056abe5 FriendlyArmy ceasefire must settle pursuing attacker in beh=1");
    require(mission.continuation().world.creatures.at(foe->slot).ai.visible[0] == 30u,
            "0x0056af88 CanView=True must grant Cornelius full visibility (30) of Camulos units");
  }

  // (c) Celtic 1: synchronous Death Portal preserves pre-fatal HP, stays on boss's
  //     exact cell with pedestal 0x16e, sets status8cd=-1 at +26, and vanishes at +35.
  {
    const std::string dpScript =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = PortalBoss\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = True\n"
        "InitialHealth = 10\n"
        "DeploymentLocation = CF50 Redcap1_1\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = PORTAL\n"
        "NumberOfActions = 1\n"
        "DependentCharacter = PortalBoss\n"
        "DependentCharacterStatus = DEAD_IN_BATTLE\n"
        "PortalPosition = CHARACTER\n"
        "PortalCharacter = PortalBoss\n"
        "RangeFromCharacter = 0\n";
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 7106u;
    opts.regionSeed = 7106u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = dpScript;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    if (loaded.profile.initial.native.wizards &&
        !loaded.profile.initial.native.wizards->controllers.empty()) {
      loaded.profile.initial.native.wizards->controllers[0].learned[71u] = true;
    }
    auto mission = loaded.start(7106u);
    (void)mission.step();
    const auto *boss = mission.findActor("PortalBoss");
    require(boss != nullptr, "PortalBoss must deploy");
    const unsigned bossSlot = boss->slot;
    const auto bossCell = mission.continuation().world.creatures.at(bossSlot).ai.position;
    const unsigned bossPreHp = mission.continuation().world.creatures.at(bossSlot).ai.health;
    require(bossPreHp > 0u, "PortalBoss starts alive with low InitialHealth=10");
    game::CreatureIntent fb;
    fb.actor = game::Handle{0u, mission.continuation().generations.at(0)};
    fb.kind = game::CreatureOrderKind::cast;
    fb.spell = 71u;
    fb.target = game::Handle{bossSlot, mission.continuation().generations.at(bossSlot)};
    mission.command(fb);
    int openTick = -1;
    for (int t = 2; t <= 20; ++t) {
      (void)mission.step();
      if (!mission.portals().empty()) {
        openTick = t;
        break;
      }
    }
    require(openTick > 0, "lethal Fireball must open synchronous Death Portal");
    const auto &cOpen = mission.continuation();
    const auto &bOpen = cOpen.world.creatures.at(bossSlot);
    const auto dims = cOpen.world.dimensions;
    const std::size_t bossIdx =
        (std::size_t(bossCell.z) * std::size_t(dims.y) + std::size_t(bossCell.y)) *
            std::size_t(dims.x) +
        std::size_t(bossCell.x);
    require(bOpen.ai.active && bOpen.ai.health == bossPreHp &&
                bOpen.ai.position == bossCell &&
                mission.portals().front().arenaPosition == bossCell &&
                cOpen.native.cells.at(bossIdx).kind == 0x16eu &&
                bOpen.ai.behavior == 8u && bOpen.ai.action == 14u &&
                cOpen.maintenance.at(bossSlot).status8cd == 0x37,
            "0x00569934 Death Portal must keep boss on exact cell with 0x16e pedestal, pre-fatal HP, beh=8/act=14, status8cd=55");
    for (int dt = 1; dt <= 25; ++dt)
      (void)mission.step();
    require(mission.continuation().maintenance.at(bossSlot).status8cd == 30,
            "Death Portal stone timer must still be 30 at +25 ticks");
    (void)mission.step(); // +26
    require(mission.continuation().maintenance.at(bossSlot).status8cd == -1,
            "0x0049345a Death Portal must trigger Unsummon (status8cd=-1) at +26 ticks");
    for (int dt = 27; dt <= 35; ++dt)
      (void)mission.step();
    require(!mission.continuation().world.creatures.at(bossSlot).ai.active,
            "Death Portal captured actor must dematerialize at +35 ticks");
  }

  // (d) Celtic 1: SPELL_71 trap uses spells[71].speed (30), COMMAND DestinationType=CHARACTER
  //     starts moving on tick 20 with 0x00440b47 +/-1 approach offset ([11,70,4]), and
  //     chained PrePause COMMAND sets strategyGuard so CmdTroll does not hijack into beh=3.
  {
    const std::string cmdScript =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = CmdTroll\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Wandering\n"
        "Temporary = True\n"
        "DeploymentLocation = CF50 Hermes1\n"
        "CreatureType = 21\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = COMMAND\n"
        "NumberOfActions = 1\n"
        "TimeElapsed = 20\n"
        "CommandCharacter = CmdTroll\n"
        "DestinationType = CHARACTER\n"
        "DestinationCharacter = Cornelius\n"
        "\n"
        "[EVENT_3]\n"
        "Valid = True\n"
        "EventType = COMMAND\n"
        "NumberOfActions = 1\n"
        "Complete1 = 2\n"
        "PrePause = 30\n"
        "CommandCharacter = CmdTroll\n"
        "DestinationType = LOCATION\n"
        "DestinationLocation = CF50 Hermes1\n";
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 7103u;
    opts.regionSeed = 7103u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = cmdScript;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto mission = loaded.start(7103u);
    for (int t = 1; t <= 19; ++t)
      (void)mission.step();
    const auto *troll = mission.findActor("CmdTroll");
    require(troll != nullptr, "CmdTroll must deploy");
    const unsigned trollSlot = troll->slot;
    (void)mission.step(); // tick 20
    const auto &cr20 = mission.continuation().world.creatures.at(trollSlot);
    require(cr20.ai.behavior == 2u && cr20.ai.action == 2u &&
                cr20.destination.x == 11 && cr20.destination.y == 70,
            "0x00440b47 COMMAND DestinationType=CHARACTER must start walking on tick 20 toward +/-1 offset [11,70,4]");
    // Exact 0x004419e3 (TaskKind5::Update -> Map::FindNearestWalkable seeded by
    // linear cellIdx=31290 on 80x80 Celtic_R1): snaps Cornelius [10,71,4] to
    // [10,72,4], so octDist from [11,67,4] at tick 80 is 11 (>= 10) and EVENT_2
    // completes at the next periodic check (tick 100). On tick 101 Phase 11
    // (0x00440a50 / 0x004417a6), Brain TaskKind 5 arms EVENT_3 PrePause=30
    // (29 remaining), firing MoveTo in Phase 11 on tick 130 (100 + 30).
    for (int t = 21; t <= 100; ++t)
      (void)mission.step();
    require(mission.runner().isCompleted(2),
            "EVENT_2 must complete by tick 100 (after 0x004f5230 snap)");
    for (int t = 101; t <= 115; ++t) {
      (void)mission.step();
      if (t == 101) {
        require(mission.runner().hasActiveCommandEventForCharacter("CmdTroll"),
                "0x004417a6 Phase 11 must arm EVENT_3 PrePause on tick 101");
      }
      require(mission.continuation().world.creatures.at(trollSlot).ai.behavior != 3u,
              "0x005234da strategyGuard must suppress autonomous beh=3 attack during EVENT_3 PrePause");
    }
  }
}

void testTerrainWaterFlyingPe32Parity(const std::filesystem::path &install) {
  // Suite 47: Live-Wine terrain-water-flying differential parity regressions.

  // (a) realm_battle_decode: p.native.boundary must equal environment.waterline on water maps
  //     (so check_41a0 / test_boundary / A* RouteWorldSnapshot test against waterline, not 0).
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 7201u;
    opts.regionSeed = 7201u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    require(loaded.profile.native.environment.waterline > 0,
            "Celtic 1 must decode a positive waterline");
    require(loaded.profile.native.boundary ==
                loaded.profile.native.environment.waterline,
            "realm_battle_decode must propagate waterline into p.native.boundary for check_41a0");
  }

  // (b) Earthbind (44) ET 7 ray: out-of-range silent expiry ((dummy/2) > range*32+32) with no
  //     hit and no mana refund, plus in-range ceil(st/speed) grounding.
  {
    auto prof = makeTestProfile(install, {1, 13, 21}, {{13, 1}}, {44});
    auto live = encounter::createLive(prof, 7202);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      std::uint16_t solidKind = 0u;
      for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 16 &&
            (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
          solidKind = std::uint16_t(k);
          break;
        }
      }
      require(solidKind != 0u, "expected solid walkable tile for Earthbind test");
      for (int y = 8; y <= 18; ++y) {
        for (int x = 8; x <= std::min(d.x - 2, 24); ++x) {
          const std::size_t idx0 =
              (std::size_t(1) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
              std::size_t(x);
          c.native.cells[idx0].kind = solidKind;
          c.native.cells[idx0].flags = 0u;
          for (int z = 2; z < d.z; ++z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                std::size_t(x);
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags = 0u;
          }
        }
      }
      // Set Earthbind range to 6 tiles (max ray dist = 6*32 + 32 = 224 sub-units = 7 tiles)
      // so a 10-tile target stays well inside the toroidal half-span while exceeding max ray dist.
      c.native.wizards->spells[44u].range = 6;
      placeActorAt(c, prof, 0, {10, 12, 2});
      placeActorAt(c, prof, 1, {20, 12, 5}); // 10 tiles (> 7 tiles max ray dist)
      auto &griffin = c.world.creatures.at(1);
      griffin.ai.flying = true;
      griffin.flag104 = 1u;
      griffin.ai.behavior = 0u;
      griffin.ai.action = 0u;
      c.maintenance.at(1).flight110 = 0u;
      c.native.wizards->economy.originalRules = true;
      // Launch ET 7 Earthbind ray directly as happens when a target flees past range during windup.
      cs::NativeWizardEffect eb{};
      eb.active = true;
      eb.generation = 1u;
      eb.spell = 44u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::castDelivery;
      ex.source = 0u;
      ex.owner = 0u;
      ex.target = 1u;
      ex.origin = {10, 12, 2};
      ex.aim = {20, 12, 5};
      eb.extended = ex;
      require(mnm::encounter::spell_detail::initCastDeliveryFlight(
                  c, prof, *c.native.wizards, eb, 7u),
              "Earthbind ET 7 castDelivery must initialize");
      require(eb.extended->appliedCount == 1u && eb.extended->target == UINT32_MAX,
              "0x00488b19 Earthbind ray past (spRange*32+32) must arm silent out-of-range expiry");
      c.native.wizards->effects.at(0) = eb;
    });
    const unsigned manaOnLaunch = live.continuation().native.wizards->admission.resource.at(0);
    stepUntilCastDeliveriesLand(live, 32u);
    const unsigned manaAfterExpiry = live.continuation().native.wizards->admission.resource.at(0);
    const auto &gFarMaint = live.continuation().maintenance.at(1);
    require(manaAfterExpiry <= manaOnLaunch + 256u,
            "0x00488b19 Earthbind out-of-range ray expiry must NOT refund mana");
    require(gFarMaint.flight110 == 0u,
            "0x00488b19 Earthbind ray past (spRange*32+32) must expire silently without applying flight110");

    // Now move Griffin within Earthbind range (4 tiles away) and cast again: must ground it.
    live.mutate([&](cs::Continuation &c) {
      placeActorAt(c, prof, 1, {14, 12, 5});
      auto &g = c.world.creatures.at(1);
      g.ai.flying = true;
      g.flag104 = 1u;
      g.ai.behavior = 0u;
      g.ai.action = 0u;
      c.maintenance.at(1).flight110 = 0u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 44, 1));
    bool grounded = false;
    for (int t = 0; t < 20; ++t) {
      live.step();
      if (live.continuation().maintenance.at(1).flight110 > 0u &&
          live.continuation().world.creatures.at(1).flag104 == 0u) {
        grounded = true;
        break;
      }
    }
    require(grounded, "Earthbind (44) within range must hit and apply flight110 grounding");
  }

  // (c) Levitate (80) under originalRules: applies to wizards and uses native.types[type].weight.
  // (d) Downward vertical self-column BlastWave (38) into solid ground: no selfCell bypass,
  //     rejects throw and refunds mana.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{21, 1}}, {38, 80});
    auto live = encounter::createLive(prof, 7203);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      std::uint16_t solidKind = 0u;
      for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 16 &&
            (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
          solidKind = std::uint16_t(k);
          break;
        }
      }
      require(solidKind != 0u, "expected solid walkable tile for Levitate/BlastWave test");
      for (int y = 10; y <= 14; ++y) {
        for (int x = 10; x <= 14; ++x) {
          const std::size_t idx1 =
              (std::size_t(1) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
              std::size_t(x);
          c.native.cells[idx1].kind = solidKind;
          c.native.cells[idx1].flags = 0u;
          for (int z = 2; z < d.z; ++z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                std::size_t(x);
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags = 0u;
          }
        }
      }
      placeActorAt(c, prof, 0, {12, 12, 2});
      placeActorAt(c, prof, 1, {24, 24, 2});
      c.native.wizards->economy.originalRules = true;
    });
    // (d) Downward BlastWave (38) directly into solid floor cell (12, 12, 1): must fail LOS & refund.
    ensureWizardReady(live, 0);
    const unsigned manaBeforeBw = live.continuation().native.wizards->admission.resource.at(0);
    bool downwardThrowBlocked = false;
    try {
      live.command(makeGroundCast(live, 0, 38, {12, 12, 1}));
    } catch (const std::exception &) {
      downwardThrowBlocked = true;
    }
    for (int t = 0; t < 12; ++t)
      live.step();
    bool sawBw = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 38u)
        sawBw = true;
    }
    require(downwardThrowBlocked && !sawBw &&
                live.continuation().native.wizards->admission.resource.at(0) >= manaBeforeBw,
            "0x0057be09/0x004e2ee0 downward BlastWave into solid ground below wizard must fail LOS and refund mana");

    // (c) Self-cast Levitate (80) on wizard Cornelius under originalRules:
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 80, 0));
    bool levitated = false;
    for (int t = 0; t < 15; ++t) {
      live.step();
      if (live.continuation().maintenance.at(0).status819 > 0 &&
          live.continuation().world.creatures.at(0).flag104 != 0u) {
        levitated = true;
        break;
      }
    }
    require(levitated,
            "0x0048bd56/0x00520c70 Levitate (80) under originalRules must levitate wizards");
    const unsigned expectedWeight =
        (prof.native.types.size() > 0u && prof.native.types[0].weight > 0u)
            ? prof.native.types[0].weight
            : 4u;
    const unsigned sp80Dur =
        (80u < live.continuation().native.wizards->spells.size() &&
         live.continuation().native.wizards->spells[80u].duration > 0)
            ? unsigned(live.continuation().native.wizards->spells[80u].duration)
            : 700u;
    const unsigned expectedMax = sp80Dur / std::max(1u, expectedWeight) + 2u;
    require(unsigned(live.continuation().maintenance.at(0).status819) <= expectedMax,
            "0x00520c70 Levitate duration must divide by profile.native.types[type].weight");
  }

  // (e) triggerUnsupportedDropsAndFalls (0x004ec9ef): grounded flag104!=0 flyer does NOT fall
  //     when support collapses, while non-flying ground unit enters falling (behavior == 16).
  {
    auto prof = makeTestProfile(install, {1, 5, 21}, {{5, 1}}, {38});
    auto live = encounter::createLive(prof, 7204);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      std::uint16_t solidKind = 0u;
      std::uint16_t bridgeKind = 0u;
      for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
        const auto &td = prof.native.terrain[k];
        if (td.classification_94 != 16 || (td.flags_b0 & 8u) == 0u)
          continue;
        if (solidKind == 0u)
          solidKind = std::uint16_t(k);
        std::uint32_t blastRes = 0u;
        std::uint32_t morphA4 = 0u;
        std::memcpy(&blastRes, td.unknown_98.data() + 4, sizeof(blastRes));
        std::memcpy(&morphA4, td.unknown_98.data() + 12, sizeof(morphA4));
        if (bridgeKind == 0u && blastRes != 0xffu && morphA4 == 0u)
          bridgeKind = std::uint16_t(k);
      }
      require(solidKind != 0u && bridgeKind != 0u,
              "expected solid and collapsible bridge tile for collapse fall test");
      for (int y = 10; y <= 16; ++y) {
        for (int x = 10; x <= 18; ++x) {
          c.native.cells[(std::size_t(1) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                         std::size_t(x)]
              .kind = solidKind;
          c.native.cells[(std::size_t(1) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                         std::size_t(x)]
              .flags = 0u;
          for (int z = 2; z < d.z; ++z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                std::size_t(x);
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags = 0u;
          }
        }
      }
      // Put a collapsible bridge layer at z=3 over air z=2, solid floor at z=1 (leaving z=4..5 open).
      c.native.cells[(std::size_t(3) * std::size_t(d.y) + 12u) * std::size_t(d.x) + 13u].kind =
          bridgeKind;
      c.native.cells[(std::size_t(3) * std::size_t(d.y) + 12u) * std::size_t(d.x) + 15u].kind =
          bridgeKind;
      placeActorAt(c, prof, 0, {10, 12, 2});
      placeActorAt(c, prof, 1, {13, 12, 4}); // Airborne/levitated flag104=1, ai.flying=false
      placeActorAt(c, prof, 2, {15, 12, 4}); // Ground Hero with flag104=0
      require(c.world.creatures.at(1).ai.position == m::Cell{13, 12, 4} &&
                  c.world.creatures.at(2).ai.position == m::Cell{15, 12, 4},
              "collapse fall test actors must start on bridge layer z=4");
      c.world.creatures.at(1).ai.flying = false;
      c.world.creatures.at(1).flag104 = 1u;
      c.maintenance.at(1).status819 = 50u; // Active Levitate keeps flag104=1 across ticks
      c.world.creatures.at(2).ai.flying = false;
      c.world.creatures.at(2).flag104 = 0u;
      // Enqueue both floating solid bridge tiles (z=3) so the real
      // drainPendingTerrainCollapses -> triggerUnsupportedDropsAndFalls runs on live.step().
      c.native.wizards->economy.originalRules = true;
      c.native.collapseDeque.clear();
      encounter::enqueueCellCollapse(c, {13, 12, 3});
      encounter::enqueueCellCollapse(c, {15, 12, 3});
    });
    live.step();
    const auto &cAfter = live.continuation();
    require(cAfter.world.creatures.at(1).ai.behavior != 16u &&
                cAfter.world.creatures.at(1).ai.action != 11u &&
                cAfter.world.creatures.at(1).ai.position.z == 4,
            "0x004ec9ef triggerUnsupportedDropsAndFalls must skip flag104 != 0 flyers");
    require(cAfter.world.creatures.at(2).ai.behavior == 16u ||
                cAfter.world.creatures.at(2).ai.action == 11u ||
                cAfter.world.creatures.at(2).ai.position.z < 4,
            "0x004ec9ef triggerUnsupportedDropsAndFalls must drop unsupported flag104 == 0 unit");
  }

  // (f) overlapsFireCell (0x0051aa72) slope exemption & Lightning (72) non-flammable tile check
  //     (0x00495130 -> 0x0048a770) on targeted strikes under originalRules.
  {
    auto prof = makeTestProfile(install, {1, 21}, {{21, 1}}, {58, 72});
    std::uint16_t slopeKind = 0u;
    std::uint16_t flatSolidKind = 0u;
    std::uint16_t nonFlammableKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      std::uint32_t bt = 0u;
      std::memcpy(&bt, prof.native.terrain[k].unknown_b1.data() + 0x13, sizeof(bt));
      const int cls = prof.native.terrain[k].classification_94;
      if (slopeKind == 0u && cls != 16 && cls != 0 && (prof.native.terrain[k].flags_b0 & 8u) != 0u)
        slopeKind = std::uint16_t(k);
      if (flatSolidKind == 0u && cls == 16 && (prof.native.terrain[k].flags_b0 & 8u) != 0u)
        flatSolidKind = std::uint16_t(k);
      if (nonFlammableKind == 0u && bt == 0u && cls == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u)
        nonFlammableKind = std::uint16_t(k);
    }
    require(slopeKind != 0u && flatSolidKind != 0u && nonFlammableKind != 0u,
            "expected slope, flat solid, and non-flammable tiles in Celtic Plains");
    auto live = encounter::createLive(prof, 7205);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      auto setCell = [&](int x, int y, int z, std::uint16_t kind) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
            std::size_t(x);
        c.native.cells[idx].kind = kind;
        c.native.cells[idx].flags = 0u;
      };
      for (int y = 10; y <= 18; ++y) {
        for (int x = 10; x <= 18; ++x) {
          setCell(x, y, 1, flatSolidKind);
          for (int z = 2; z < d.z; ++z)
            setCell(x, y, z, 0u);
        }
      }
      setCell(14, 14, 1, slopeKind);
      placeActorAt(c, prof, 0, {10, 12, 2});
      placeActorAt(c, prof, 1, {14, 14, 2}); // z == fc.z + 1 above non-flat slope (14,14,1)
      c.world.creatures.at(1).ai.flying = true;
      c.world.creatures.at(1).flag104 = 1u;
      c.maintenance.at(1).status744 = 0u;
      c.native.wizards->economy.originalRules = true;
      // Inject an active persistent Fire zone at the slope tile (14,14,1).
      cs::NativeWizardEffect fireEff{};
      fireEff.active = true;
      fireEff.generation = 1u;
      fireEff.spell = 58u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.target = UINT32_MAX;
      ex.origin = {14, 14, 1};
      ex.aim = {14, 14, 1};
      ex.pulseInterval = 1u;
      ex.remainingTicks = 20u;
      ex.trailCells.push_back({14, 14, 1});
      fireEff.extended = ex;
      c.native.wizards->effects.at(0) = fireEff;
    });
    live.step();
    require(live.continuation().maintenance.at(1).status744 == 0u,
            "0x0051aa72 overlapsFireCell must NOT ignite unit at fc.z+1 above non-flat burning slope");

    // Now test targeted Lightning (72) onto a creature standing on a non-flammable tile (burnTime==0):
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      for (auto &ef : c.native.wizards->effects) {
        ef.active = false;
        ef.extended.reset();
      }
      const std::size_t idxFloor =
          (std::size_t(1) * std::size_t(d.y) + 12u) * std::size_t(d.x) + 15u;
      c.native.cells[idxFloor].kind = nonFlammableKind;
      c.native.cells[idxFloor].flags = 0u;
      placeActorAt(c, prof, 1, {15, 12, 2});
      c.world.creatures.at(1).ai.flying = false;
      c.world.creatures.at(1).flag104 = 0u;
      c.world.creatures.at(1).ai.health = 200u;
      c.maintenance.at(1).status744 = 0u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 72, 1));
    for (int t = 0; t < 20; ++t)
      live.step();
    bool spawnedFireOnNonFlammable = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.spell == 58u && ef.extended &&
          ef.extended->aim.x == 15 && ef.extended->aim.y == 12) {
        spawnedFireOnNonFlammable = true;
      }
    }
    require(!spawnedFireOnNonFlammable && live.continuation().maintenance.at(1).status744 == 0u,
            "0x00495130/0x0048a770 targeted Lightning on non-flammable tile (burnTime==0) must neither ignite nor spawn Fire");
  }
}

void testCreatureNavMeleePe32Parity(const std::filesystem::path &install) {
  // 1. CreatureDef +0x580 configFlags PICKUP bit (0x4) requires ArtifactUsePickup,
  //    NOT ArtifactUseFloat/Eat (Chaos.exe 0x0052c4e0).
  {
    auto prof = makeTestProfile(install, {1u, 15u, 17u}, {{1u, 0}, {15u, 0}, {17u, 1}}, {});
    const auto &c = prof.initial;
    // Slot 0 = Wizard (sp=0, pickup-capable), Slot 2 = Brownie (sp=1, pickup-capable),
    // Slot 3 = Bat (sp=15, non-pickup), Slot 4 = Crocodile (sp=17, non-pickup).
    require((c.world.creatures[0].configFlags & 0x4u) != 0u,
            "CNM (0x0052c4e0): Wizard must have configFlags PICKUP bit 0x4");
    require((c.world.creatures[2].configFlags & 0x4u) != 0u,
            "CNM (0x0052c4e0): Brownie (sp=1) must have configFlags PICKUP bit 0x4");
    require((c.world.creatures[3].configFlags & 0x4u) == 0u,
            "CNM (0x0052c4e0): Bat (sp=15) must NOT have configFlags PICKUP bit 0x4");
    require((c.world.creatures[4].configFlags & 0x4u) == 0u,
            "CNM (0x0052c4e0): Crocodile (sp=17) must NOT have configFlags PICKUP bit 0x4");
  }

  // 2. NativeCreatureGeometry::neighbors().object_d03 must reflect SegmentCompletionState::regionPending
  //    (Chaos.exe [object+0xd03]) so mode-0 route search only ignores occupants on final destination.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 0}, {21u, 1}}, {});
    auto live = encounter::createLive(prof, 6202);
    live.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, prof.native);
      auto &actor = c.world.creatures.at(2);
      const std::uint32_t objectToken = static_cast<std::uint32_t>(actor.ai.slot + 1u);
      c.actions.segments.at(2).regionPending = false;
      const auto nFalse = geom.neighbors(actor);
      require(nFalse.object_d03(objectToken) == 0,
              "CNM (0x004ec032): object_d03 must return 0 when regionPending is false");
      c.actions.segments.at(2).regionPending = true;
      const auto nTrue = geom.neighbors(actor);
      require(nTrue.object_d03(objectToken) == 1,
              "CNM (0x004ec032): object_d03 must return 1 when regionPending is true");
    });
  }

  // 3. ET 7 straight-cast (e.g. SPELL_54 Subversion) max-range expiry destroys projectile
  //    cleanly WITHOUT hitting target and WITHOUT refunding mana (Chaos.exe 0x00488b3d -> 4 -> 0x00499bcf).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 0}, {21u, 1}}, {54u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6203);
    unsigned manaFp8Before = 0u;
    int sp54Range = 0;
    ensureWizardReady(live, 0);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      // Place target Troll well beyond SPELL_54 range with clear air between caster and target.
      const int tx = (wp.x + std::min(d.x / 2, 18)) % d.x;
      placeActorAt(c, prof, 3u, {tx, wp.y, wp.z});
      // Clear any blocking terrain along the horizontal ray so it expires by range, not terrain hit.
      for (int step = 1; step < 20; ++step) {
        const int rx = (wp.x + step) % d.x;
        for (int rz = wp.z; rz <= wp.z + 3 && rz < d.z; ++rz)
          c.native.cells[(std::size_t(rz) * std::size_t(d.y) + std::size_t(wp.y)) *
                             std::size_t(d.x) + std::size_t(rx)].kind = 0u;
      }
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
      c.native.wizards->admission.resource.at(0) = 200u * 256u;
      c.native.wizards->regenerationRate = 0u;
      manaFp8Before = c.native.wizards->admission.resource.at(0);
      if (54u < c.native.wizards->spells.size())
        sp54Range = c.native.wizards->spells[54u].range;
    });
    // Verify spell 54 range is < 16 tiles so the cast truly exceeds range.
    if (sp54Range > 0 && sp54Range < 16) {
      live.command(makeActorCast(live, 0u, 54u, 3u));
      for (int t = 0; t < 40; ++t)
        live.step();
      const auto &cAfter = live.continuation();
      require(cAfter.world.creatures[3].ai.owner == 1,
              "CNM (0x00488b3d): out-of-range ET 7 Subversion must NOT subvert target");
      require(cAfter.native.wizards->admission.resource.at(0) < manaFp8Before,
              "CNM (0x0049712f): out-of-range ET 7 max-range expiry must NOT refund mana");
    }
  }

  // 4. SPELL_43 Disenchant BlastWave uses ignoreResistance = true so Magic Immune targets
  //    still enter the hyperbolic MR strip check (Chaos.exe 0x0048ba5d) and Petrified
  //    creatures get absorptionTimer = 1 rather than snapping immediately to idle (0x0048bc49).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 0}, {21u, 1}}, {43u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6204);
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 3u, {wp.x + 2, wp.y, wp.z});
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0u;
      // Grant Magic Shield (status821) + Haste (status778) + Petrified (mode=1, absorptionTimer=400)
      // + MR=0 so Disenchant strips Magic Shield/Haste and clamps absorptionTimer to 1.
      c.maintenance[3].status778 = 500u; // Haste
      c.maintenance[3].status821 = 500u; // Magic Shield / Magic Immunity
      c.world.creatures[3].mode = 1u;
      c.world.creatures[3].ai.behavior = 8u;
      c.world.creatures[3].ai.action = 14u;
      c.execution[3].absorptionTimer = 400u;
      c.execution[3].power84 = 0; // MR = 0 -> guaranteed strip when checked
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0u, 43u, 3u));
    bool sawAbsorptionClampedToOne = false;
    for (int t = 0; t < 30; ++t) {
      live.step();
      const auto &cur = live.continuation();
      if (cur.maintenance[3].status778 == 0u && cur.execution[3].absorptionTimer == 1u)
        sawAbsorptionClampedToOne = true;
    }
    require(live.continuation().maintenance[3].status778 == 0u,
            "CNM (0x0048ba5d): SPELL_43 Disenchant must not skip Magic Immune targets");
    require(sawAbsorptionClampedToOne || live.continuation().execution[3].absorptionTimer <= 1u,
            "CNM (0x0048bc49): SPELL_43 Disenchant must clamp petrify absorptionTimer (+0x9c) to 1");
  }

  // 5. Toroidal seam-wrapping RegionalStartupSection (Chaos.exe 0x0053faf0 / 0x0053f980 / 0x0053fa30):
  //    a 40x40 section placed at (80, 20) on a 100x100 world wraps x=[80..99, 0..19] as ONE section,
  //    so finalizeRegionalGraph accepts it and does not synthesize fake cross-section edges across x=99<->0.
  {
    std::vector<m::NavigationRegion> graph(2);
    graph[0].position = {98, 30, 1};
    graph[1].position = {2, 30, 1};
    // Deliberately leave no edge between them in the seed; since both lie inside the same wrapped
    // 40x40 section (rot=3 -> inner boundary at x==19 || y==20, neither 98 nor 2),
    // reconnectRegionalBoundaries must treat them as same-section interior nodes and NOT link them.
    const std::vector<m::RegionalStartupSection> sections{{80, 20, 40, 40, 3u}};
    std::array<m::RegionalCreatureShape, 28> shapes{};
    for (auto &sh : shapes)
      sh = {1, 1, 0};
    m::NavigationMaintenance maint{};
    m::RegionalGraphServices services{};
    services.dimensions = {100, 100, 8};
    services.boundary = 0;
    services.legal = [](m::Cell, const mnm::reconstruction::CreatureMovementParameters &) { return true; };
    services.move = [](m::Cell, m::Cell, const mnm::reconstruction::CreatureMovementParameters &) { return true; };
    services.line = [](m::Cell, m::Cell, const mnm::reconstruction::CreatureMovementParameters &) { return true; };
    services.route = [](m::Cell a, m::Cell b, const mnm::reconstruction::CreatureMovementParameters &, int &) {
      return std::vector<m::Cell>{a, b};
    };
    services.resumeRoute = [](m::Cell a, m::Cell b, const mnm::reconstruction::CreatureMovementParameters &,
                              int &, bool, m::NavigationProbeState &) {
      return std::vector<m::Cell>{a, b};
    };
    m::finalizeRegionalGraph(graph, 64u, sections, {}, shapes, maint, services);
    require(m::regionEdgeDistance(graph, 0, 1) == 0 && m::regionEdgeDistance(graph, 1, 0) == 0,
            "CNM (0x0053f980): wrapped 40x40 section must keep x=98 and x=2 in one section without fake seam edges");
  }
}

// ============================================================================
// Suite 49: Live-Wine Spells, Totems, Summons & Special Species PE32 Parity
// ============================================================================
void testSpellsTotemsSummonsPe32Parity(const std::filesystem::path &install) {
  // 1. Illusion (block7c != 0) takes normal defendedDamage (0x00514884 checks +0x8c5
  //    Amulet of Protection, NOT +0x7c isIllusion) and Black Dog (8) corpse explosion
  //    (0x00520100) deals exact (2*v0+v1+v2)/4 octant damage without burn ignition.
  {
    auto prof = makeTestProfile(install, {5u, 8u}, {{5u, 0}, {8u, 1}, {5u, 0}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    prof.pe32SpeciesRankThresholds[8u].lordXp = 1000;
    prof.pe32SpeciesRankThresholds[8u].kingXp = 2000;
    auto live = encounter::createLive(prof, 4801);
    m::Cell dogPos{}, allyPos{}, clonePos{};
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      placeActorAt(c, prof, 3, {w0.x + 4, w0.y, w0.z});
      dogPos = c.world.creatures[3].ai.position;
      placeActorAt(c, prof, 4, {dogPos.x + 1, dogPos.y, dogPos.z});
      placeActorAt(c, prof, 2, {dogPos.x - 2, dogPos.y, dogPos.z});
      allyPos = c.world.creatures[4].ai.position;
      clonePos = c.world.creatures[2].ai.position;
      c.world.creatures[2].block7c = 1u;
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
      c.world.creatures[4].ai.health = c.world.creatures[4].ai.maximumHealth;
      c.world.creatures[2].block723 = 1u;
      c.world.creatures[3].block723 = 1u;
      c.world.creatures[4].block723 = 1u;
      c.world.creatures[2].ai.target = -1;
      c.world.creatures[4].ai.target = -1;
      c.maintenance[2].status744 = 0u;
      c.maintenance[4].status744 = 0u;
    });
    auto octDist = [&](m::Cell a, m::Cell b) -> int {
      const auto dims = live.continuation().world.dimensions;
      int v0 = std::abs(game::pe32TorusSignedDelta(a.x, b.x, dims.x)) * 2;
      int v1 = std::abs(game::pe32TorusSignedDelta(a.y, b.y, dims.y)) * 2;
      int v2 = std::abs(a.z - b.z);
      if (v0 < v1) std::swap(v0, v1);
      if (v1 < v2) std::swap(v1, v2);
      if (v0 < v1) std::swap(v0, v1);
      return (2 * v0 + v1 + v2) / 4;
    };
    const int dClone = octDist(clonePos, dogPos);
    const int dAlly = octDist(allyPos, dogPos);
    require(dClone > 0 && dClone < 6 && dAlly > 0 && dAlly < 6,
            "Suite48: expected both Hero clone and ally within Black Dog blast radius");
    const unsigned expectedCloneDmg = unsigned(50 - dClone * 8);
    const unsigned expectedAllyDmg = unsigned(50 - dAlly * 8);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[3], 500, 0, 0u);
    });
    // Step 1 tick first so initial alignment/health clamping settles before sampling pre-blast HP.
    live.step();
    const unsigned cloneBefore = live.continuation().world.creatures[2].ai.health;
    const unsigned allyBefore = live.continuation().world.creatures[4].ai.health;
    for (int t = 0; t < 60; ++t) {
      live.step();
      if (!live.continuation().world.creatures[3].ai.active)
        break;
    }
    const auto &cAfter = live.continuation();
    require(!cAfter.world.creatures[3].ai.active,
            "0x00520100: Black Dog must explode and deactivate cleanly");
    require(cAfter.world.creatures[2].ai.health == cloneBefore - expectedCloneDmg,
            "0x00514884/0x00520100: Illusion (block7c=1) must take exact defended Black Dog blast damage");
    require(cAfter.world.creatures[4].ai.health == allyBefore - expectedAllyDmg,
            "0x00520100: Black Dog death blast must deal exact octant damage to nearby unit");
    require(cAfter.maintenance[2].status744 == 0u && cAfter.maintenance[4].status744 == 0u,
            "0x00520468: Black Dog death blast must not ignite burn status744");
  }

  // 2. Non-graveyard SPELL_52 Raise Dead aimed on bare ground 2 tiles away from a corpse
  //    must fail immediately and refund 25 mana (0x0048ca26..0x0048cbe0).
  {
    auto prof = makeTestProfile(install, {1u, 11u, 13u, 14u}, {{1u, 1}}, {52u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 4802);
    m::Cell bareGround{};
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {w0.x + 4, w0.y, w0.z});
      bareGround = {std::clamp(w0.x + 2, 2, d.x - 3), w0.y, w0.z};
      for (int x = w0.x + 1; x <= bareGround.x; ++x) {
        for (int z = w0.z; z < d.z; ++z) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(d.y) + std::size_t(w0.y)) * std::size_t(d.x) +
              std::size_t(x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].occupant = 0xffffu;
          }
        }
      }
      c.world.creatures[1].ai.active = false;
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[2], 5000, 0, 0u);
    });
    for (int t = 0; t < 80; ++t) {
      live.step();
      const auto &b = live.continuation().world.creatures[2];
      if (b.ai.active && b.ai.health == 0u && b.ai.action == 3u && b.ai.corpseA > 0u)
        break;
    }
    ensureWizardReady(live, 0);
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource.at(0);
    const unsigned summonsBefore = live.continuation().native.wizards->summons;
    live.command(makeGroundCast(live, 0, 52, bareGround));
    stepUntilCastDeliveriesLand(live);
    require(live.continuation().native.wizards->summons == summonsBefore,
            "0x0048ca26: SPELL_52 on bare non-graveyard ground 2 tiles from corpse must not spawn");
    require(live.continuation().native.wizards->admission.resource.at(0) >= manaBefore,
            "0x0048cbe0: failed SPELL_52 on bare non-graveyard ground must refund mana");
  }

  // 3. SPELL_60 Unsummon under originalRules admits a cast targeting a fallen enemy
  //    corpse (0x0057b710 deducts 2 mana and launches ET 30), then refunds mana cleanly
  //    at ET 30 completion when target->hp == 0 (0x0048c4ea -> 0x0048cd47).
  {
    auto prof = makeTestProfile(install, {1u}, {{1u, 1}}, {60u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 4803);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2, {w0.x + 3, w0.y, w0.z});
      c.world.creatures[1].ai.active = false;
      c.world.creatures[2].block723 = 1u;
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[2], 5000, 0, 0u);
    });
    for (int t = 0; t < 80; ++t) {
      live.step();
      const auto &b = live.continuation().world.creatures[2];
      if (b.ai.active && b.ai.health == 0u && b.ai.action == 3u && b.ai.corpseA > 0u)
        break;
    }
    ensureWizardReady(live, 0);
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->admission.resource.at(0) = 100u * 256u;
    });
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource.at(0);
    live.command(makeActorCast(live, 0, 60, 2));
    const unsigned manaRightAfterCast = live.continuation().native.wizards->admission.resource.at(0);
    require(manaRightAfterCast + 512u == manaBefore,
            "0x0057b710: SPELL_60 on fallen enemy corpse under originalRules must admit and deduct 2 mana");
    for (int t = 0; t < 40; ++t)
      live.step();
    require(live.continuation().native.wizards->admission.resource.at(0) >= manaBefore,
            "0x0048c4ea: SPELL_60 ET 30 completion on dead target must refund 2 mana");
  }

  // 4. Judgement (81) launches live ballistic ET 6 orb (parameters[7] == 1) under originalRules.
  {
    auto prof = makeTestProfile(install, {1u}, {{1u, 1}}, {81u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 4804);
    m::Cell aim{};
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      aim = {std::clamp(w0.x + 4, 2, d.x - 3), w0.y, w0.z};
      for (int x = w0.x + 1; x <= aim.x; ++x) {
        for (int z = w0.z; z < d.z; ++z) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(d.y) + std::size_t(w0.y)) * std::size_t(d.x) +
              std::size_t(x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].occupant = 0xffffu;
          }
        }
      }
      c.world.creatures[1].ai.active = false;
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 81, aim));
    bool sawLiveBallisticJudgement = false;
    for (int t = 0; t < 8; ++t) {
      live.step();
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.spell == 81u && ef.extended &&
            ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
            ef.placement.active && ef.placement.parameters[7] == 1u) {
          sawLiveBallisticJudgement = true;
        }
      }
      if (sawLiveBallisticJudgement)
        break;
    }
    require(sawLiveBallisticJudgement,
            "Judgement (81) must launch authentic live ballistic ET 6 orb (parameters[7] == 1)");
  }

  // 5. Flying summon (Phoenix 6) onto an unsupported mid-air cell sets flag104=1 on probe
  //    and spawns airborne (ai.flying == 1, 0x0048f490 -> 0x00491280 -> 0x005070e0).
  {
    auto prof = makeTestProfile(install, {6u}, {}, {6u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 4805);
    m::Cell airAim{};
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      airAim = {std::clamp(w0.x + 2, 2, d.x - 3), w0.y, std::min(d.z - 2, w0.z + 2)};
      for (int x = w0.x + 1; x <= airAim.x; ++x) {
        for (int z = w0.z; z < d.z; ++z) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(d.y) + std::size_t(airAim.y)) * std::size_t(d.x) +
              std::size_t(x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].occupant = 0xffffu;
          }
        }
      }
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 6, airAim));
    stepUntilCastDeliveriesLand(live);
    bool spawnedFlyingPhoenix = false;
    for (const auto &a : live.continuation().world.creatures) {
      if (a.ai.active && a.ai.health > 0u && a.ai.type == 6u && a.flag104 != 0u) {
        spawnedFlyingPhoenix = true;
        break;
      }
    }
    require(spawnedFlyingPhoenix,
            "0x0048f490: flying summon (Phoenix 6) must preserve flag104=1 and spawn cleanly");
  }

  // 6. Totem of Fear (91) uses SpellDef.Data1 (5) scan batching & cursor += Data1
  //    (0x004908e7 / 0x00490e78) and pushes flying enemy away preserving a.ai.position.z
  //    (0x00490bc4 -> 0x00522970).
  {
    auto prof = makeTestProfile(install, {6u}, {{6u, 1}}, {91u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 4806);
    m::Cell totemAim{};
    int flyingZ = 0;
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      totemAim = {std::clamp(w0.x + 2, 2, d.x - 5), std::clamp(w0.y, 2, d.y - 4), w0.z};
      flyingZ = std::min(d.z - 3, w0.z + 2);
      cs::NativeCreatureGeometry geom(c, prof.native);
      auto &phx = c.world.creatures[2];
      geom.reserve(phx, phx.ai.position, false);
      for (int z = flyingZ; z < d.z; ++z) {
        for (int y = totemAim.y - 1; y <= totemAim.y + 2; ++y) {
          for (int x = totemAim.x; x <= totemAim.x + 3; ++x) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                std::size_t(x);
            if (idx < c.native.cells.size()) {
              c.native.cells[idx].kind = 0u;
              c.native.cells[idx].occupant = 0xffffu;
            }
          }
        }
      }
      phx.ai.flying = 1u;
      phx.flag104 = 1u;
      phx.ai.position = {totemAim.x + 1, totemAim.y, flyingZ};
      phx.ai.home = phx.destination = phx.ai.position;
      geom.snap(phx, phx.ai.position);
      geom.reserve(phx, phx.ai.position, true);
      // Inject an active Totem of Fear (91) directly at totemAim ready to pulse on slot 2.
      cs::NativeWizardEffect eff{};
      eff.active = true;
      eff.generation = 1u;
      eff.spell = 91u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.source = 0u;
      ex.owner = 0u;
      ex.aim = totemAim;
      ex.origin = totemAim;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 200u;
      ex.hopsRemaining = 0u; // rolling scan cursor = 0
      ex.strength = 200;     // guarantee MR fail on Phoenix for deterministic pushFleeMove
      ex.resolved = true;    // post-warmup active ET 0x21 aura phase
      eff.extended = ex;
      c.native.wizards->effects.at(0) = eff;
    });
    live.step();
    const auto &cAfter = live.continuation();
    require(cAfter.native.wizards->effects.at(0).extended->hopsRemaining == 5u,
            "0x00490e78: Totem of Fear (91) must advance scan cursor by SpellDef.Data1 (5)");
    require(cAfter.world.creatures[2].destination.z == flyingZ,
            "0x00490bc4: Totem of Fear pushFleeMove must preserve flying creature z coordinate");
  }
}

// 50. Live-Wine --suite boss-progression-xp PE32 parity regressions.
void testBossProgressionXpPe32Parity(const std::filesystem::path &install) {
  // 1. Chain Lightning (87) hop 2 passes caster (visitedActors.front()), not hop-1 King victim,
  //    to fx.damage so hops never inherit a victim's King/Lord rank booster, and Magic Mist 3D
  //    columns (appliedCount > 0) block hasQuarterSubLos3D / Chain Lightning arcing.
  {
    auto prof = makeTestProfile(install, {1u}, {{1u, 1}, {1u, 1}}, {77u, 87u});
    prof.initial.native.wizards->economy.originalRules = true;
    prof.dynamicSpecies.at(1u).sight.range = 8;
    auto live = encounter::createLive(prof, 5001);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      const int bx = std::clamp(w0.x + 2, 2, d.x - 8);
      const int by = std::clamp(w0.y, 2, d.y - 3);
      placeActorAt(c, prof, 2, {bx, by, w0.z});       // victim 1 (1x1, promoted to King)
      placeActorAt(c, prof, 3, {bx + 4, by, w0.z});   // victim 2 (1x1, Normal rank)
      const auto p2 = c.world.creatures[2].ai.position;
      const auto p3 = c.world.creatures[3].ai.position;
      c.world.creatures[2].ai.visible[0] = 30u;
      c.world.creatures[3].ai.visible[0] = 30u;
      c.world.creatures[2].block723 = 1u;
      c.world.creatures[3].block723 = 1u;
      c.world.creatures[2].ai.maximumHealth = 200u;
      c.world.creatures[2].ai.health = 200u;
      c.world.creatures[3].ai.maximumHealth = 200u;
      c.world.creatures[3].ai.health = 200u;
      // Promote slot 2 to King so any erroneous use of slot 2 as damage source would boost hop-2 damage.
      encounter::grantPe32TrapPromotion(
          c, prof, game::Handle{2u, c.generations[2]}, game::Pe32TrapPromotion::King);
      // Place an active Magic Mist (SPELL_77) persistentZone effect + 3D columns
      // covering all intermediate columns between victim 1 (p2) and victim 2 (p3).
      auto &mistEf = c.native.wizards->effects.at(1);
      mistEf = {};
      mistEf.active = true;
      mistEf.generation = 1u;
      mistEf.spell = 77u;
      cs::NativeExtendedEffect mex{};
      mex.kind = cs::NativeExtendedEffectKind::persistentZone;
      mex.owner = 0u;
      mex.source = 0u;
      mex.target = UINT32_MAX;
      mex.origin = p2;
      mex.aim = p2;
      mex.appliedCount = 1u;
      mex.pulseInterval = 12u;
      mex.pulseCounter = 12u;
      mex.remainingTicks = 200u;
      mistEf.extended = mex;
      const std::uint64_t mistKey = (1ull << 32u) | 1ull;
      const int minX = std::min(p2.x, p3.x);
      const int maxX = std::max(p2.x, p3.x);
      const int minY = std::min(p2.y, p3.y);
      const int maxY = std::max(p2.y, p3.y);
      for (int my = minY; my <= maxY; ++my) {
        for (int mx = minX; mx <= maxX; ++mx) {
          if (mx == p2.x && my == p2.y)
            continue;
          const std::uint32_t colKey =
              (static_cast<std::uint32_t>(my) << 16u) | static_cast<std::uint32_t>(mx);
          c.native.wizards->magicMistColumns[mistKey][colKey] = {0, d.z - 1};
        }
      }

      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 87u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::lightning;
      ex.owner = 0u;
      ex.source = 0u;
      ex.target = 2u;
      ex.origin = w0;
      ex.aim = c.world.creatures[2].ai.position;
      ex.damage = 30;
      ex.strength = 10;
      ex.hopsRemaining = 3u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 20u;
      ef.extended = ex;
    });
    live.step();
    const auto &cMist = live.continuation();
    bool arcedPastMist = false;
    for (const auto &ef : cMist.native.wizards->effects) {
      if (ef.active && ef.spell == 87u && ef.extended &&
          !ef.extended->resolved && ef.extended->target == 3u)
        arcedPastMist = true;
    }
    require(!arcedPastMist,
            "0x00515270: active 3D Magic Mist column must block Chain Lightning hop LOS");

    // Clear the mist and re-trigger Chain Lightning from slot 0 -> King slot 2 -> slot 3:
    // verify hop 2 connects AND deals non-King-boosted damage (<= 30).
    const unsigned hp3Before = cMist.world.creatures[3].ai.health;
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->magicMistColumns.clear();
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
      c.world.creatures[3].ai.health = hp3Before;
      for (auto &ef : c.native.wizards->effects)
        ef.active = false;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 2u;
      ef.spell = 87u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::lightning;
      ex.owner = 0u;
      ex.source = 0u;
      ex.target = 2u;
      ex.origin = c.world.creatures[0].ai.position;
      ex.aim = c.world.creatures[2].ai.position;
      ex.damage = 30;
      ex.strength = 10;
      ex.hopsRemaining = 3u;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 20u;
      ef.extended = ex;
    });
    for (int t = 0; t < 10; ++t)
      live.step();
    const unsigned hp3After = live.continuation().world.creatures[3].ai.health;
    require(hp3After < hp3Before && (hp3Before - hp3After) <= 30u,
            "Chain Lightning hop 2 must hit victim 2 without inheriting victim 1's King rank booster");
  }

  // 2. Earthbind ET 74 (SPELL_44) holds its EffectManager slot while target is alive
  //    and maint.flight110 > 0u (0x0048b8a3 + 0x00499a8c..0x00499ac6), freeing once
  //    flight110 reaches 0.
  {
    auto prof = makeTestProfile(install, {6u}, {{6u, 1}}, {44u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5002);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      placeActorAt(c, prof, 2, {w0.x + 2, w0.y, w0.z});
      c.world.creatures[2].ai.visible[0] = 30u;
      c.world.creatures[2].block723 = 1u;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 44u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::targetedBuff;
      ex.owner = 0u;
      ex.source = 0u;
      ex.target = 2u;
      ex.origin = w0;
      ex.aim = c.world.creatures[2].ai.position;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 2u;
      ef.extended = ex;
    });
    live.step();
    live.step();
    live.step();
    const auto &ebHeld = live.continuation().native.wizards->effects.at(0);
    require(ebHeld.active && ebHeld.extended && ebHeld.extended->resolved &&
                ebHeld.extended->hopsRemaining == 0x4au &&
                live.continuation().maintenance[2].flight110 > 0u,
            "0x00499a8c: ET 74 Earthbind must keep holding its EffectManager slot while flight110 > 0");
    live.mutate([&](cs::Continuation &c) {
      c.maintenance[2].flight110 = 0u;
    });
    live.step();
    require(!live.continuation().native.wizards->effects.at(0).active,
            "0x00499aaa: ET 74 Earthbind must free its EffectManager slot once flight110 == 0");
  }

  // 3. Direct Lightning (72) applies Creature::Shock (0x005227ff..0x00522820) on cast:
  //    sets exec.block855 = 1u and starts response aux animation on bodyAsset seq (facing+8).
  {
    auto prof = makeTestProfile(install, {18u}, {{18u, 1}}, {72u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5003);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      placeActorAt(c, prof, 2, {w0.x + 2, w0.y, w0.z});
      c.world.creatures[2].ai.visible[0] = 30u;
      c.world.creatures[2].block723 = 1u;
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
      c.execution[2].block855 = 0u;
    });
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      mnm::reconstruction::casting::CastEffectDescriptor d{};
      const auto p2 = c.world.creatures[2].ai.position;
      d[3] = unsigned(p2.x * 32 + 16);
      d[4] = unsigned(p2.y * 32 + 16);
      d[5] = unsigned(p2.z * 16 + 8);
      d[6] = 0u; // wizard 0
      d[7] = 2u; // target Minotaur
      d[8] = 72u;
      encounter::createExtendedSpellEffect(c, prof, commands, fx, 0u, 11u, d);
    });
    const auto &cShock = live.continuation();
    const auto &aux = cShock.native.animation[2].auxiliary.at(
        unsigned(m::MaintenanceAnimation::response));
    const unsigned bodyAsset =
        prof.native.types[cShock.world.creatures[2].ai.type].bodyAsset;
    require(cShock.execution[2].block855 == 1u && aux.bound &&
                aux.asset == bodyAsset &&
                aux.sequence == ((cShock.execution[2].animationFacing & 7u) + 8u),
            "0x005227ff: Direct Lightning (72) must apply Creature::Shock (block855=1 + response anim facing+8)");
  }

  // 4. AI self-aim summon (0x004426d0 -> 0x0057b915): hasClearBallisticThrowArc uses
  //    caster.finePosition (NW corner) rather than tile center so AI self-aim summons succeed.
  {
    auto prof = makeTestProfile(install, {7u}, {}, {7u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5004);
    const auto &c = live.continuation();
    require(!c.world.human.at(1u), "expected owner 1 to be AI-controlled");
    require(encounter::hasClearBallisticThrowArc(
                c, prof, 1u, c.world.creatures[1].ai.position, 7u),
            "0x004426d0 -> 0x0057b915: AI self-aim summon must pass ballistic throw-arc check via NW corner");
  }

  // 5. pe32DynamicEffectPoolContiguousPrefix ignores Pe32BlastPoolLeases that have already
  //    started freeing low slots from the front (tick >= startTick + firstExpireDt).
  {
    auto prof = makeTestProfile(install, {1u}, {}, {38u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5005);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.blastPoolLeases.clear();
      cs::NativeWizardState::Pe32BlastPoolLease lease{};
      lease.startTick = 10u;
      lease.admitted = 250u;
      lease.expireHistogram[10] = 50u;
      lease.expireHistogram[20] = 200u;
      ws.blastPoolLeases.push_back(lease);
    });
    const auto &ws = *live.continuation().native.wizards;
    require(encounter::pe32DynamicEffectPoolContiguousPrefix(ws, 15u) >= 250u,
            "Contiguous prefix must include Pe32BlastPoolLease before first ring expires");
    require(encounter::pe32DynamicEffectPoolContiguousPrefix(ws, 25u) < 200u,
            "Contiguous prefix must exclude Pe32BlastPoolLease once front slots start freeing");
  }
}

// 51. Live-Wine --suite boss-progression PE32 parity regressions.
void testBossProgressionPe32Parity(const std::filesystem::path &install) {
  // 1. RBF-17 King-death succession (0x0052ae60 / 0x0051f773):
  //    Default native (strictPe32KingDeathSuccession = false) promotes the living
  //    heir immediately when the current King dies; strictPe32KingDeathSuccession = true
  //    preserves retail Chaos.exe dying-King precedence where a higher-XP dying King
  //    prevents lower-XP heirs from being promoted on that death.
  for (bool strictPe32 : {false, true}) {
    auto prof = makeTestProfile(install, {10u, 1u}, {{10u, 0}, {10u, 0}, {1u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    prof.strictPe32KingDeathSuccession = strictPe32;
    auto live = encounter::createLive(prof, strictPe32 ? 5002 : 5001);
    unsigned baseHeirMaxHp = 0u;
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      c.world.creatures[1].ai.active = false;
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {w0.x + 2, w0.y, w0.z});
      placeActorAt(c, prof, 3u, {w0.x + 3, w0.y, w0.z});
      placeActorAt(c, prof, 4u, {w0.x + 4, w0.y, w0.z});
      // Promote slot 2 to King (xp > kingXp), then promote slot 3 (also xp > kingXp,
      // capped at Lord while slot 2 is King), then award slot 2 extra combat XP so
      // dying King has strictly higher XP than the heir.
      require(encounter::grantPe32TrapPromotion(
                  c, prof, {2u, c.generations[2]}, game::Pe32TrapPromotion::King),
              "RBF-17 setup: slot 2 King promotion");
      require(encounter::grantPe32TrapPromotion(
                  c, prof, {3u, c.generations[3]}, game::Pe32TrapPromotion::King),
              "RBF-17 setup: slot 3 heir XP promotion");
      baseHeirMaxHp = c.world.creatures[3].ai.maximumHealth;
      require(c.execution[2].bonusMode124 == 2u && c.execution[3].bonusMode124 == 1u,
              "RBF-17 setup: expected slot 2 King and slot 3 Lord heir");
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(c.world.creatures[4], 5000, 0, 2u);
      fx.damage(c.world.creatures[2], 5000, 1, 1u);
    });
    const auto &cAfter = live.continuation();
    if (!strictPe32) {
      require(cAfter.execution[3].bonusMode124 == 2u &&
                  cAfter.world.creatures[3].ai.maximumHealth > baseHeirMaxHp,
              "RBF-17 default native: living heir must be promoted to King immediately on King death");
    } else {
      require(cAfter.execution[3].bonusMode124 == 1u,
              "RBF-17 strictPe32KingDeathSuccession: lower-XP heir must not beat higher-XP dying King");
    }
  }

  // 2. Tangle Vine (35) must NOT corrupt cell occupant's block723 or drain phantom -15 HP
  //    on vine head spawn (BP-02a, Chaos.exe 0x0049275d..0x004927f3).
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 1}}, {35u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5003);
    m::Cell enemyPos{};
    unsigned hpBefore = 0u;
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto w0 = c.world.creatures[0].ai.position;
      enemyPos = {w0.x + 2, w0.y, w0.z};
      placeActorAt(c, prof, 2u, enemyPos);
      hpBefore = c.world.creatures[2].ai.health;
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 35, enemyPos));
    for (int t = 0; t < 35; ++t)
      live.step();
    const auto &cAfter = live.continuation();
    require(cAfter.world.creatures[2].block723 == 0u,
            "BP-02a (0x0049275d): Tangle Vine must not set phantom block723 on occupant");
    require(cAfter.world.creatures[2].ai.health == hpBefore,
            "BP-02a: Tangle Vine must not drain phantom -15 HP via corrupted block723");
  }

  // 3. Electric Shock (BP-03d, Chaos.exe 0x005227e0 Creature::Shock):
  //    Chain Lightning (87) must emit SFX 743 and arm block855 on struck creatures.
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 1}}, {87u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5004);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {w0.x + 3, w0.y, w0.z});
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 87, 2));
    bool sawBlock855 = false;
    bool sawShockSfx = false;
    for (int t = 0; t < 25; ++t) {
      live.step();
      const auto &c = live.continuation();
      if (c.execution[2].block855 != 0u)
        sawBlock855 = true;
      for (const auto &cue : encounter::simulationCues(c)) {
        if (cue.kind == encounter::SimulationCueKind::effectCue && cue.spellOrCueId == 743u)
          sawShockSfx = true;
      }
      if (sawBlock855 && sawShockSfx)
        break;
    }
    require(sawBlock855 && sawShockSfx,
            "BP-03d (0x005227e0): Chain Lightning (87) must emit SFX 743 and arm execution.block855");
  }

  // 4. Totem warmup tile write notifies regional navigation repair (BP-04, 0x0048ff9e..0x00490110).
  {
    auto prof = makeTestProfile(install, {1u}, {}, {69u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5005);
    m::Cell totemAim{};
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      totemAim = {std::clamp(w0.x + 2, 2, d.x - 4), std::clamp(w0.y, 2, d.y - 4), w0.z};
      // Clear air column above totemAim so rising pillar slices transition air -> solid.
      for (int dz = 0; dz < 6 && totemAim.z + dz < d.z; ++dz) {
        const std::size_t idx =
            (std::size_t(totemAim.z + dz) * std::size_t(d.y) + std::size_t(totemAim.y)) *
                std::size_t(d.x) +
            std::size_t(totemAim.x);
        c.native.cells[idx].kind = 0u;
        c.native.cells[idx].occupant = 0xffffu;
        c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
        c.native.cells[idx].links |= 0x0080u;
      }
      if (!c.native.regionalMaintenance) {
        c.native.regionalMaintenance.emplace();
        c.native.regionalMaintenance->state.queue.fill({-1, 0, 0});
      }
      c.native.route.useRegions = true;
      if (c.native.regions.empty()) {
        m::NavigationRegion r0;
        r0.position = {totemAim.x - 1, totemAim.y, totemAim.z};
        r0.connections.fill({-1, 0, {}});
        r0.connections[0] = {1, 20, {0, 0, 0, 0}};
        m::NavigationRegion r1;
        r1.position = {totemAim.x + 1, totemAim.y, totemAim.z};
        r1.connections.fill({-1, 0, {}});
        r1.connections[0] = {0, 20, {0, 0, 0, 0}};
        c.native.regions = {r0, r1};
      }
      c.native.regionalMaintenance->state.read = 0u;
      c.native.regionalMaintenance->state.write = 0u;
      // Inject a warming-up Totem of Life (69) ready to rise on the next tick.
      cs::NativeWizardEffect eff{};
      eff.active = true;
      eff.generation = 1u;
      eff.spell = 69u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::totem;
      ex.source = 0u;
      ex.owner = 0u;
      ex.aim = totemAim;
      ex.origin = totemAim;
      ex.appliedCount = 0u;
      ex.pulseCounter = 1u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = 200u;
      eff.extended = ex;
      c.native.wizards->effects.at(0) = eff;
    });
    bool sawRepair = false;
    for (int t = 0; t < 15 && !sawRepair; ++t) {
      live.step();
      const auto &c = live.continuation();
      if (c.native.regionalMaintenance &&
          (c.native.regionalMaintenance->state.write != 0u ||
           m::navigationMaintenancePending(c.native.regionalMaintenance->state))) {
        sawRepair = true;
      }
    }
    require(sawRepair,
            "BP-04 (0x0048ff9e): rising totem pillar tile writes must enqueue regional navigation repair");
  }

  // 5. Falling-corpse ballistic orb interception (BP-08a, 0x00488a08):
  //    Active dead corpse (ai.active && ai.health == 0) in flight path must intercept ET 6 orb.
  {
    auto prof = makeTestProfile(install, {21u}, {{21u, 1}}, {58u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5006);
    m::Cell corpsePos{};
    m::Cell farAim{};
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto d = c.world.dimensions;
      auto cellIdx = [&](int x, int y, int z) {
        return (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
               std::size_t(x);
      };
      // Build a flat clear corridor along y=11..13, x=11..19 at z=2 (solid floor at z=1).
      std::uint16_t solidKind = 1u;
      for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10 &&
            (prof.native.terrain[k].flags_b0 & 0x08u) != 0u) {
          solidKind = k;
          break;
        }
      }
      for (int y = 11; y <= 14 && y < d.y; ++y) {
        for (int x = 11; x <= 19 && x < d.x; ++x) {
          c.native.cells[cellIdx(x, y, 1)].kind = solidKind;
          c.native.cells[cellIdx(x, y, 1)].flags = 0u;
          for (int z = 2; z < d.z; ++z) {
            c.native.cells[cellIdx(x, y, z)].kind = 0u;
            c.native.cells[cellIdx(x, y, z)].flags = 0u;
          }
        }
      }
      placeActorAt(c, prof, 0u, {12, 12, 2});
      corpsePos = {14, 12, 2};
      farAim = {18, 12, 2};
      // Park Troll off-axis during cast admission so 0x004e1db0 admits the throw.
      placeActorAt(c, prof, 2u, {14, 14, 2});
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 58, farAim));
    bool orbLaunched = false;
    if (live.continuation().native.wizards) {
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.spell == 58u)
          orbLaunched = true;
      }
    }
    // Move the Troll directly into the orb's flight path as an active falling corpse
    // (ai.active && hp == 0, still occupying its cell before unreservation).
    live.mutate([&](cs::Continuation &c) {
      placeActorAt(c, prof, 2u, corpsePos);
      corpsePos = c.world.creatures[2].ai.position;
      c.world.creatures[2].ai.health = 0u;
      c.world.creatures[2].ai.action = 3u;
    });
    bool detonatedNearCorpse = false;
    for (int t = 0; t < 25 && !detonatedNearCorpse; ++t) {
      live.step();
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.kind == encounter::SimulationCueKind::effectCue &&
            cue.spellOrCueId == game::kPe32SoundBlastExplode &&
            cue.position.x <= corpsePos.x + 1 &&
            std::abs(cue.position.y - corpsePos.y) <= 1) {
          detonatedNearCorpse = true;
          break;
        }
      }
    }
    require(orbLaunched && detonatedNearCorpse,
            "BP-08a (0x00488a08): ballistic ET 6 orb must intercept active falling corpse along flight path");
  }

  // 6. Thrown-orb Bury (38) delayed holyWaterNodes execution (BP-08c, 0x0048d39b):
  //    Under originalRules, thrown-orb Bury schedules admitted BlastWave cells into
  //    ws.holyWaterNodes and sinks an Undead creature with zero direct HP damage.
  {
    auto prof = makeTestProfile(install, {13u}, {{13u, 1}}, {38u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 5007);
    m::Cell blastCenter{};
    unsigned hpBefore = 0u;
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto d = c.world.dimensions;
      auto cellIdx = [&](int x, int y, int z) {
        return (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
               std::size_t(x);
      };
      std::uint16_t solidKind = 1u;
      for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10 &&
            (prof.native.terrain[k].flags_b0 & 0x08u) != 0u) {
          solidKind = k;
          break;
        }
      }
      for (int y = 11; y <= 14 && y < d.y; ++y) {
        for (int x = 11; x <= 16 && x < d.x; ++x) {
          c.native.cells[cellIdx(x, y, 1)].kind = solidKind;
          c.native.cells[cellIdx(x, y, 1)].flags = 0u;
          for (int z = 2; z < d.z; ++z) {
            c.native.cells[cellIdx(x, y, z)].kind = 0u;
            c.native.cells[cellIdx(x, y, z)].flags = 0u;
          }
        }
      }
      placeActorAt(c, prof, 0u, {12, 12, 2});
      blastCenter = {14, 12, 2};
      // Place Skeleton 1 tile beside blastCenter (clear throw arc to blastCenter, well inside
      // radius-11 Bury BlastWave) and keep it stationary during the 17-tick ET 45 delay.
      placeActorAt(c, prof, 2u, {14, 13, 2});
      c.world.creatures[2].ai.owner = 0;
      c.world.creatures[2].ai.physical = 1u;
      if (c.native.wizards && 38u < c.native.wizards->spellMeta.size())
        c.native.wizards->spellMeta[38u].checkMR = false;
      hpBefore = c.world.creatures[2].ai.health;
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 38, blastCenter));
    bool sawHolyWaterNode = false;
    bool sawBuried = false;
    for (int t = 0; t < 45; ++t) {
      live.step();
      const auto &c = live.continuation();
      if (c.native.wizards && !c.native.wizards->holyWaterNodes.empty())
        sawHolyWaterNode = true;
      if (c.maintenance[2].lifespan > 0 && c.maintenance[2].marker750 == 0u) {
        sawBuried = true;
        break;
      }
    }
    require(sawHolyWaterNode,
            "BP-08c (0x0048d39b): thrown-orb Bury (38) must schedule holyWaterNodes");
    require(sawBuried,
            "BP-08c (0x0048d39b): delayed Bury holyWaterNodes must bury Undead target");
    require(live.continuation().world.creatures[2].ai.health == hpBefore,
            "BP-08c (0x00515f30): Creature::Bury must deal zero direct HP damage");
  }

  // 7. BP-09 exact seedCell placement (0x004f5291..0x004f52c3):
  //    resolvePe32NearestStand must seed 0x004f5230 directly with cell index
  //    (never 0x499602d2 ^ cellIdx), matching Chaos.exe octant selection.
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 1}}, {});
    auto live = encounter::createLive(prof, 5008);
    auto c = live.continuation();
    const auto d = c.world.dimensions;
    const auto anchor = c.world.creatures[0].ai.position;
    // Find a flat open anchor where raw seedCell and 0x499602d2^seedCell pick distinct tiles.
    m::Cell chosenAnchor = anchor;
    game::Pe32IntVec3 expectedExact{};
    game::Pe32IntVec3 expectedXored{};
    bool foundDistinguishingAnchor = false;
    namespace r = mnm::reconstruction;
    cs::NativeCreatureGeometry geometry(c, prof.native);
    auto mh = geometry.movement();
    const auto &a = c.world.creatures[2];
    const auto params = r::creature_movement_parameters(geometry.actor(2u));
    auto isLegal = [&](game::Pe32IntVec3 q) {
      return mh.check(r::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
    };
    auto isBlocked = [&](game::Pe32IntVec3 q) {
      return mh.check(r::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
    };
    auto hasGround = [&](game::Pe32IntVec3 q) { return geometry.ground(a, {q.x, q.y, q.z}); };
    auto isFree = [&](game::Pe32IntVec3 q) { return geometry.cell(a, {q.x, q.y, q.z}); };
    auto lineOk = [&](game::Pe32IntVec3 pa, game::Pe32IntVec3 pb) {
      return geometry.line(a, {pa.x, pa.y, pa.z}, {pb.x, pb.y, pb.z});
    };
    for (int dy = -3; dy <= 3 && !foundDistinguishingAnchor; ++dy) {
      for (int dx = -3; dx <= 3 && !foundDistinguishingAnchor; ++dx) {
        const m::Cell cand{std::clamp(anchor.x + dx, 2, d.x - 3),
                           std::clamp(anchor.y + dy, 2, d.y - 3), anchor.z};
        const std::uint32_t seedCell =
            std::uint32_t((cand.z * d.y + cand.y) * d.x + cand.x);
        auto rngExact = m::seedRandom(seedCell);
        auto rngXored = m::seedRandom(0x499602d2u ^ seedCell);
        game::Pe32NearestPlacementInput pin{};
        pin.anchor = {cand.x, cand.y, cand.z};
        pin.speciesId = int(a.ai.type);
        pin.canFly = a.ai.flying != 0u || a.flag104 != 0u;
        pin.movementKind = int(a.movementKind);
        pin.waterLevel = int(prof.waterLevel);
        pin.mapWidthTiles = d.x;
        pin.mapHeightTiles = d.y;
        pin.mapDepthTiles = d.z;
        pin.wrapToroidal = prof.navigationSeal.empty();
        const auto exactRes = game::pe32FindNearestValidPlacement(
            pin, [&]() { return m::nextRandom(rngExact); },
            isLegal, isBlocked, hasGround, isFree, lineOk);
        const auto xoredRes = game::pe32FindNearestValidPlacement(
            pin, [&]() { return m::nextRandom(rngXored); },
            isLegal, isBlocked, hasGround, isFree, lineOk);
        if (exactRes.found && xoredRes.found && !(exactRes.cell == xoredRes.cell)) {
          chosenAnchor = cand;
          expectedExact = exactRes.cell;
          expectedXored = xoredRes.cell;
          foundDistinguishingAnchor = true;
        }
      }
    }
    require(foundDistinguishingAnchor,
            "BP-09 setup: must find anchor distinguishing seedCell from 0x499602d2^seedCell");
    const auto liveStand =
        encounter::resolvePe32NearestStand(c, prof, 2u, chosenAnchor, true);
    require(liveStand.has_value() &&
                liveStand->x == expectedExact.x &&
                liveStand->y == expectedExact.y &&
                liveStand->z == expectedExact.z,
            "BP-09 (0x004f52c3): resolvePe32NearestStand must match raw seedCell placement");
    require(!(liveStand->x == expectedXored.x &&
              liveStand->y == expectedXored.y &&
              liveStand->z == expectedXored.z),
            "BP-09 negative control: resolvePe32NearestStand must not XOR 0x499602d2");
  }
}

void testFuzzFrontier627To642Parity(const std::filesystem::path &install) {
  // 1. Seed 636 (0x0057b7cc): pe32DynamicEffectPoolUsed counts active ET 5 projectiles
  //    alongside wizard effects when given Continuation*.
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6271);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      const unsigned baseNoProj = encounter::pe32DynamicEffectPoolUsed(ws, c.native.tick, &c);
      cs::NativeCreatureProjectile proj{};
      proj.active = true;
      proj.owner = 0u;
      c.native.projectiles.push_back(proj);
      const unsigned withProj = encounter::pe32DynamicEffectPoolUsed(ws, c.native.tick, &c);
      c.native.projectiles.pop_back();
      require(withProj == baseNoProj + 1u,
              "pe32DynamicEffectPoolUsed must include active ET 5 projectiles");
    });
  }

  // 2. Seed 629 (0x0050344a): Non-inherent flyers with Ornithopter (flag104=1) still
  //    keep raw CreatureType type_d8[24..47]==0 during diagonal ground walk.
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6291);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto &wiz = c.world.creatures[0];
      wiz.flag104 = 1u;
      wiz.animationKind = 3u;
      c.maintenance[0].flight809 = 80u;
      const m::Cell dest{wiz.ai.position.x + 1, wiz.ai.position.y + 1, wiz.ai.position.z};
      commands.move(wiz, dest);
    });
    for (int t = 0; t < 4; ++t)
      (void)live.step();
    const auto &c = live.continuation();
    if (!prof.native.types.at(c.world.creatures[0].ai.type).canFly) {
      require(c.actions.motion[0].samples[24] == 0,
              "non-inherent flyer with Ornithopter must keep raw CreatureType type_d8[24]==0");
    }
  }

  // 3. Seed 637 (0x0048dd6f / 0x00520100): Chain Lightning (spell 87) cast at a dead/inactive
  //    petrified target slot still passes through command/wizard admission under originalRules.
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 1}}, {87u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 6371);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      auto &victim = c.world.creatures[2];
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {w0.x + 2, w0.y, w0.z});
      victim.mode = 1u; // petrified
      victim.ai.active = false;
      victim.ai.health = 0u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 87, 2));
    bool sawChain = false;
    for (int t = 0; t < 12; ++t) {
      live.step();
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.spell == 87u) {
          sawChain = true;
          break;
        }
      }
      if (sawChain)
        break;
    }
    require(sawChain,
            "Chain Lightning (87) must accept dead-slot petrified target handle under originalRules");
  }
}

void testSavContinueFuzzParity(const std::filesystem::path &install) {
  // 1. Levitate (80) ET 11 on a grounded natural flyer (species 12, flag104 != 0):
  //    Under originalRules, Chaos.exe (0x0048bd56 -> 0x00520ceb) does NOT reject
  //    grounded natural flyers; it resets stunned behavior (8 -> 1), emits 716,
  //    and arms the 13-tick platform warmup.
  {
    auto prof = makeTestProfile(install, {12u}, {{12u, 1}}, {80u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7101);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      placeActorAt(c, prof, 0u, {10, 10, 2});
      placeActorAt(c, prof, 2u, {12, 10, 2});
      auto &flyer = c.world.creatures[2];
      flyer.ai.flying = 0u;
      flyer.flag104 = 1u;
      flyer.ai.behavior = 8u;
      flyer.mode = 0u;
      c.maintenance[2].flight110 = 0u;
      c.maintenance[2].status819 = 0u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 80, 2));
    bool sawLevitateSound = false;
    bool sawBehaviorReset = false;
    for (int t = 0; t < 25; ++t) {
      live.step();
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.kind == encounter::SimulationCueKind::effectCue &&
            cue.spellOrCueId == game::kPe32SoundLevitate)
          sawLevitateSound = true;
      }
      if (live.continuation().world.creatures[2].ai.behavior != 8u)
        sawBehaviorReset = true;
    }
    require(sawLevitateSound && sawBehaviorReset,
            "Levitate (80) on grounded natural flyer must reset behavior and emit 716");
  }

  // 2. Disenchant (43) preserves mundane burning status744 under originalRules (0x0048bae0)
  //    while clearing magical buffs (status778 Haste), and restored disenchantNodes drain on fireTick.
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 1}}, {43u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7102);
    m::Cell tgtCell{};
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      placeActorAt(c, prof, 0u, {10, 10, 2});
      placeActorAt(c, prof, 2u, {12, 10, 2});
      auto &tActor = c.world.creatures[2];
      tActor.ai.owner = 0;
      tgtCell = {tActor.ai.position.x, tActor.ai.position.y,
                 tActor.ai.position.z + int(std::max(1u, tActor.height) >> 1)};
      c.execution[2].power84 = 1u;
      c.maintenance[2].status778 = 200u;
      c.maintenance[2].status744 = 80u;
      c.maintenance[2].status748 = 1u;
      c.native.wizards->disenchantNodes.push_back(
          cs::NativeWizardState::Pe32DisenchantNode{c.native.tick + 2u, tgtCell, 10000, 0u});
    });
    for (int t = 0; t < 5; ++t)
      live.step();
    const auto &c = live.continuation();
    require(c.native.wizards->disenchantNodes.empty(),
            "Restored disenchantNodes must drain when tick >= fireTick");
    require(c.maintenance[2].status778 == 0u,
            "Disenchant (43) must strip magical Haste (status778)");
    require(c.maintenance[2].status744 > 0u,
            "Disenchant (43) must preserve mundane on-fire status744 under originalRules");
  }

  // 3. Cure (41) ET 77 silent cancel on mid-swirl target death (0x00499a4a..0x00499a5d):
  //    Under originalRules, killing the target mid-swirl destroys the effect silently
  //    with no kPe32SoundSpellFail (1011) cue and no mana refund.
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 0}, {5u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7103);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      c.world.creatures[3].ai.active = false;
      placeActorAt(c, prof, 0u, {10, 10, 2});
      placeActorAt(c, prof, 2u, {11, 10, 2});
      c.world.creatures[2].ai.health = 10u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 41, 2));
    bool sawCureEffect = false;
    unsigned manaAfterCast = 0u;
    for (int t = 0; t < 15 && !sawCureEffect; ++t) {
      live.step();
      const auto &c = live.continuation();
      for (const auto &ef : c.native.wizards->effects) {
        if (ef.active && !ef.extended && ef.spell == 41u && ef.cure.type == 77u) {
          sawCureEffect = true;
          manaAfterCast = c.native.wizards->admission.resource[0];
          break;
        }
      }
    }
    require(sawCureEffect, "Cure (41) setup must spawn active ET 77 swirl");
    // Kill target mid-swirl.
    live.mutate([](cs::Continuation &c) {
      c.world.creatures[2].ai.health = 0u;
      c.world.creatures[2].ai.active = false;
    });
    bool saw1011 = false;
    for (int t = 0; t < 5; ++t) {
      live.step();
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.kind == encounter::SimulationCueKind::effectCue &&
            cue.spellOrCueId == game::kPe32SoundSpellFail)
          saw1011 = true;
      }
    }
    bool stillActive = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && !ef.extended && ef.spell == 41u && ef.cure.type == 77u)
        stillActive = true;
    }
    require(!stillActive && !saw1011 &&
                live.continuation().native.wizards->admission.resource[0] <= manaAfterCast,
            "Cure ET 77 must silently cancel on mid-swirl target death without 1011 or refund");
  }

  // 4. Gooey Blob (33) ET 25 spread immediately entangles any living occupant on the
  //    sprouted tile (including caster-owned units, 0x004954ce..0x00495503).
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 0}, {5u, 1}}, {33u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7104);
    m::Cell blobCell{};
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      c.world.creatures[3].ai.active = false;
      const auto d = c.world.dimensions;
      auto cellIdx = [&](int x, int y, int z) {
        return (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
               std::size_t(x);
      };
      std::uint16_t solidKind = 1u;
      for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10 &&
            (prof.native.terrain[k].flags_b0 & 0x08u) != 0u) {
          solidKind = k;
          break;
        }
      }
      for (int y = 9; y <= 13 && y < d.y; ++y) {
        for (int x = 9; x <= 15 && x < d.x; ++x) {
          c.native.cells[cellIdx(x, y, 1)].kind = solidKind;
          c.native.cells[cellIdx(x, y, 1)].flags = 0u;
          for (int z = 2; z < d.z; ++z) {
            c.native.cells[cellIdx(x, y, z)].kind = 0u;
            c.native.cells[cellIdx(x, y, z)].flags = 0u;
          }
        }
      }
      // Make {13, 10, 2} the ONLY walkable neighbor of blobCell {12, 10, 2}
      // (leave a clear throw corridor from wizard at {10, 10, 2} over {11, 10, 2} by
      // removing ground under the other 7 neighbors instead of raising walls).
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          if ((dx == 0 && dy == 0) || (dx == 1 && dy == 0))
            continue;
          c.native.cells[cellIdx(12 + dx, 10 + dy, 1)].kind = 0u;
        }
      }
      placeActorAt(c, prof, 0u, {10, 10, 2});
      blobCell = {12, 10, 2};
      // Place caster-owned ally on the sole walkable neighbor {13, 10, 2}.
      placeActorAt(c, prof, 2u, {13, 10, 2});
      c.world.creatures[2].ai.behavior = 1u;
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 33, blobCell));
    bool sawEntangled = false;
    for (int t = 0; t < 120; ++t) {
      live.step();
      if (live.continuation().world.creatures[2].ai.behavior == 6u) {
        sawEntangled = true;
        break;
      }
    }
    require(sawEntangled,
            "Gooey Blob ET 25 spread must immediately entangle living occupant (behavior 6)");
  }
}

void testAiDuelsParityFixes(const std::filesystem::path &install) {
  // 1. EVT Undead flag (ai.physical != 0u) is recognized as Undead by Bury (38)
  //    in selectFullWizardTacticalPlan, and offensive spells charge brainCostUnits.
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 1}}, {38u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 8101);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[2].ai.active = false;
      placeActorAt(c, prof, 0u, {10, 10, 2});
      placeActorAt(c, prof, 1u, {13, 10, 2});
      c.world.creatures[1].ai.visible[0] = 30;
      auto &ctrl0 = c.native.wizards->controllers[0];
      ctrl0.learned.fill(false);
      ctrl0.learned[38u] = true;
      c.native.wizards->admission.resource[0] = 500u * 256u;
      c.world.creatures[1].ai.physical = 0u;
    });
    auto waitOk = [](unsigned, unsigned, unsigned) { return 0; };
    auto clearOk = [](unsigned, unsigned) { return true; };
    {
      const auto &c = live.continuation();
      int costNoUndead = 0;
      const auto plan = encounter::selectFullWizardTacticalPlan(
          c, prof, c.native.wizards->controllers[0], waitOk, clearOk, &costNoUndead);
      require(!plan.has_value() || plan->spell != 38u,
              "Bury (38) must not target a living non-undead wizard (ai.physical == 0)");
      require(costNoUndead >= 2,
              "selectFullWizardTacticalPlan must charge brainCostUnits for offensive spells + mana reserve");
    }
    live.mutate([](cs::Continuation &c) {
      c.world.creatures[1].ai.physical = 1u; // EVT Undead = True (e.g. ChaosOverlord)
    });
    {
      const auto &c = live.continuation();
      int costUndead = 0;
      const auto plan = encounter::selectFullWizardTacticalPlan(
          c, prof, c.native.wizards->controllers[0], waitOk, clearOk, &costUndead);
      require(plan.has_value() && plan->spell == 38u,
              "Bury (38) must target an EVT Undead-flagged wizard (ai.physical == 1)");
    }
  }

  // 2. Summon 726 FOW brightness gate (0x00494f28, R=17, LightRamp=7, AmbientLight=-50):
  //    AI summon >= 7 tiles from all human units suppresses cue 726;
  //    AI summon within brightness radius (< 6 tiles) and human summon both emit 726.
  {
    auto prof = makeTestProfile(install, {1u}, {}, {1u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 8102);
    m::Cell farPos{}, nearPos{};
    live.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, prof.native);
      const auto dims = c.world.dimensions;
      const auto p0 = c.world.creatures[0].ai.position;
      auto &w1 = c.world.creatures[1];
      bool foundFar = false;
      bool foundNear = false;
      for (int z = 1; z < dims.z - 1 && (!foundFar || !foundNear); ++z) {
        for (int y = 2; y < dims.y - 2 && (!foundFar || !foundNear); ++y) {
          for (int x = 2; x < dims.x - 2 && (!foundFar || !foundNear); ++x) {
            const m::Cell cand{x, y, z};
            if (!geom.legal(w1, cand) || !geom.ground(w1, cand))
              continue;
            const int dx = std::abs(game::pe32TorusSignedDelta(p0.x, x, dims.x));
            const int dy = std::abs(game::pe32TorusSignedDelta(p0.y, y, dims.y));
            const int d2 = dx * dx + dy * dy;
            if (!foundFar && d2 >= 64) {
              farPos = cand;
              foundFar = true;
            }
            if (!foundNear && d2 >= 4 && d2 <= 9 && std::abs(z - p0.z) <= 2) {
              nearPos = cand;
              foundNear = true;
            }
          }
        }
      }
      require(foundFar && foundNear, "expected both far (>=8) and near (2..3) walkable cells on CPsec01");
      placeActorAt(c, prof, 1u, farPos);
      c.native.wizards->admission.resource[1] = 1000u * 256u;
      auto &ctrl1 = c.native.wizards->controllers[1];
      ctrl1.learned.fill(false);
      ctrl1.learned[1u] = true;
      ctrl1.spellbook.innateSpells.fill(false);
      ctrl1.spellbook.innateSpells[1u] = true;
      ctrl1.nextThink = 0u;
    });
    const unsigned summonsStart = live.continuation().native.wizards->summons;
    bool sawFar726 = false;
    bool farSummoned = false;
    for (int t = 0; t < 25; ++t) {
      live.step();
      if (live.continuation().native.wizards->summons > summonsStart)
        farSummoned = true;
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.kind == encounter::SimulationCueKind::effectCue &&
            cue.spellOrCueId == 726u)
          sawFar726 = true;
      }
      if (farSummoned)
        break;
    }
    require(farSummoned,
            "AI wizard 1 must complete far summon of Brownie (1) within 25 ticks");
    require(!sawFar726,
            "AI summon outside human FOW brightness radius must suppress 726 (0x00494f28)");

    // Move AI wizard 1 within FOW brightness radius (< 6 tiles) of human wizard 0 -> must emit 726.
    {
      auto liveNear = encounter::createLive(prof, 8103);
      liveNear.mutate([&](cs::Continuation &c) {
        placeActorAt(c, prof, 1u, nearPos);
        c.native.wizards->admission.resource[1] = 1000u * 256u;
        auto &ctrl1 = c.native.wizards->controllers[1];
        ctrl1.learned.fill(false);
        ctrl1.learned[1u] = true;
        ctrl1.spellbook.innateSpells.fill(false);
        ctrl1.spellbook.innateSpells[1u] = true;
        ctrl1.nextThink = 0u;
      });
      const unsigned summonsBeforeNear = liveNear.continuation().native.wizards->summons;
      bool sawNear726 = false;
      bool nearSummoned = false;
      for (int t = 0; t < 25; ++t) {
        liveNear.step();
        if (liveNear.continuation().native.wizards->summons > summonsBeforeNear)
          nearSummoned = true;
        for (const auto &cue : encounter::simulationCues(liveNear.continuation())) {
          if (cue.kind == encounter::SimulationCueKind::effectCue &&
              cue.spellOrCueId == 726u)
            sawNear726 = true;
        }
        if (nearSummoned)
          break;
      }
      require(nearSummoned && sawNear726,
              "AI summon inside human FOW brightness radius (< 6 tiles) must emit 726 (0x00494f28)");
    }

    // Human-owned summon must always emit 726.
    ensureWizardReady(live, 0);
    const auto p0 = live.continuation().world.creatures[0].ai.position;
    live.command(makeGroundCast(live, 0, 1, p0));
    bool sawHuman726 = false;
    for (int t = 0; t < 20; ++t) {
      live.step();
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.kind == encounter::SimulationCueKind::effectCue &&
            cue.spellOrCueId == 726u)
          sawHuman726 = true;
      }
      if (sawHuman726)
        break;
    }
    require(sawHuman726, "Human-owned summon must emit 726 (0x00494f28)");
  }
}

// 55. All-channel audio/effect parity sweep regressions (SPELL_89 straight range cutoff).
void testAudioEffectSuitesParityFixes(const std::filesystem::path &install) {
  auto prof = makeTestProfile(install, {1u}, {}, {89u});
  prof.initial.native.wizards->economy.originalRules = true;
  auto live = encounter::createLive(prof, 8901);
  unsigned enemyHpBefore = 0u;
  live.mutate([&](cs::Continuation &c) {
    const auto dims = c.world.dimensions;
    const auto p0 = c.world.creatures[0].ai.position;
    // Clear an 8-tile open horizontal corridor East of wizard 0 and place wizard 1 at +7 tiles.
    for (int dx = 0; dx <= 8; ++dx) {
      const int tx = (p0.x + dx) % dims.x;
      for (int dz = 0; dz < 3 && p0.z + dz < dims.z; ++dz) {
        const std::size_t idx =
            (std::size_t(p0.z + dz) * std::size_t(dims.y) + std::size_t(p0.y)) *
                std::size_t(dims.x) +
            std::size_t(tx);
        c.native.cells[idx].kind = 0u;
        c.native.cells[idx].flags &= ~0x4000u;
      }
    }
    const m::Cell farEnemy{(p0.x + 7) % dims.x, p0.y, p0.z};
    cs::NativeCreatureGeometry geom(c, prof.native);
    auto &w1 = c.world.creatures[1];
    geom.reserve(w1, w1.ai.position, false);
    w1.ai.position = farEnemy;
    w1.ai.home = w1.destination = farEnemy;
    c.execution.at(1u).roamHome = farEnemy;
    geom.snap(w1, farEnemy);
    geom.reserve(w1, farEnemy, true);
    w1.ai.visible[0] = 30;
    enemyHpBefore = w1.ai.health;
    // Shorten SPELL_89 range to 3 tiles (maxRangeFine = 3*32 + 32 = 128) so the
    // straight-ray delivery must expire mid-flight at 0x00488b3f before hitting +7 tiles.
    c.native.wizards->spells.at(89u).range = 3;
    c.native.wizards->economy.manaRefundedFixed = 0u;
  });
  ensureWizardReady(live, 0);
  live.command(makeActorCast(live, 0, 89, 1));
  bool saw89Active = false;
  int activeTicks = 0;
  for (int t = 0; t < 15; ++t) {
    live.step();
    bool has89 = false;
    for (const auto &fx : live.continuation().native.wizards->effects) {
      if (fx.active && fx.spell == 89u)
        has89 = true;
    }
    if (has89) {
      saw89Active = true;
      ++activeTicks;
    } else if (saw89Active) {
      break;
    }
  }
  const auto &after = live.continuation();
  require(saw89Active && activeTicks <= 6,
          "0x00488b3f: SPELL_89 straight delivery must expire at accDist/2 > range*32+32 before reaching target");
  require(after.world.creatures[1].ai.health == enemyHpBefore,
          "0x00488b3f: out-of-range expired SPELL_89 must not detonate on target");
  require(after.native.wizards->economy.manaRefundedFixed == 0u,
          "0x00488b3f: out-of-range expired SPELL_89 must not refund mana");
}

void testFuzzFrontier643To660Parity(const std::filesystem::path &install) {
  // 1. Disenchant (43) removing Lure (status780) triggers 0x00508b00 peer repair
  //    (clearing lured follower's block784 and ai.target = -1).
  {
    auto prof = makeTestProfile(install, {5u, 17u}, {{5u, 0}, {17u, 1}}, {43u, 50u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 64801);
    live.mutate([&](cs::Continuation &c) {
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      placeActorAt(c, prof, 2u, {w0.x + 2, w0.y, w0.z}); // Elf/Goblin lured by slot 3
      placeActorAt(c, prof, 3u, {w0.x + 3, w0.y, w0.z}); // Giant carrying Lure
      c.maintenance[3].status780 = 80u;
      c.maintenance[3].statusEffect = 50u;
      c.execution[3].power84 = 0u; // guarantee Disenchant MR pass
      c.world.creatures[2].ai.target = 3;
      c.world.creatures[2].block784 = 1u;
      c.world.creatures[2].ai.behavior = 3u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 43, 3));
    bool clearedLureAndPeer = false;
    for (int t = 0; t < 40; ++t) {
      live.step();
      const auto &c = live.continuation();
      if (c.maintenance[3].status780 == 0u && c.world.creatures[2].block784 == 0u &&
          c.world.creatures[2].ai.target != 3) {
        clearedLureAndPeer = true;
        break;
      }
    }
    require(clearedLureAndPeer,
            "Disenchant clearing status780 must invoke 0x00508b00 peer repair on lured followers");
  }

  // 2. Subversion (54) hitting a same-owner creature (0x0051ec88):
  //    cast Subversion as a ground-targeted ET 7 ray directly through friendly Troll slot 2
  //    (matching s644); arrival must play cue 737 on friendly slot 2 and NOT call
  //    resetBehavior when target.ai.owner == caster owner.
  {
    auto prof = makeTestProfile(install, {21u}, {{21u, 0}, {21u, 1}}, {54u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 64401);
    m::Cell rayAim{};
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      const int dirX = (w0.x + 8 < d.x - 2) ? 1 : -1;
      for (int step = 1; step <= 7; ++step) {
        for (int dy = -1; dy <= 1; ++dy) {
          const std::size_t idx =
              (std::size_t(w0.z) * std::size_t(d.y) + std::size_t(w0.y + dy)) * std::size_t(d.x) +
              std::size_t(w0.x + dirX * step);
          if (idx < c.native.cells.size())
            c.native.cells[idx].kind = 0u;
        }
      }
      placeActorAt(c, prof, 2u, {w0.x + dirX * 3, w0.y, w0.z}); // friendly 2x2 Troll
      const auto fPos = c.world.creatures[2].ai.position;
      placeActorAt(c, prof, 3u, {fPos.x + dirX * 2, fPos.y, fPos.z}); // adjacent enemy Troll
      c.execution[2].power84 = 0u;                                    // guarantee Subversion MR pass
      c.world.creatures[2].ai.behavior = 3u;
      c.world.creatures[2].ai.target = 3;
      c.world.creatures[3].ai.visible[0] = 30;
      rayAim = fPos;
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 54, rayAim));
    bool sawSubversionCue = false;
    for (int t = 0; t < 45; ++t) {
      live.step();
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.kind == encounter::SimulationCueKind::effectCue &&
            cue.spellOrCueId == 737u && cue.actorSlot == 2u) {
          sawSubversionCue = true;
        }
      }
      if (sawSubversionCue)
        break;
    }
    const auto &friendly = live.continuation().world.creatures[2];
    require(sawSubversionCue, "Subversion (54) ET 7 ray must emit cue 737 on same-owner target");
    require(friendly.ai.owner == 0 && friendly.ai.behavior == 3u && friendly.ai.target == 3,
            "Subversion hitting same-owner unit must preserve behavior=3 and target (0x0051ec88)");
  }

  // 3. Excalibur (83) binds [ANI_35]/[ANI_36] EFFECTS2.ani overlay (seqs 32 and 40)
  //    on wizard/creature types and immediately starts the overlay channel on equip.
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 0}, {5u, 1}}, {83u});
    prof.initial.native.wizards->economy.originalRules = true;
    require(prof.native.types[0].meleeOverlayAsset != 0u &&
                prof.native.types[0].meleeOverlayOffset == 32u &&
                prof.native.types[0].regularOverlayAsset != 0u &&
                prof.native.types[0].regularOverlayOffset == 40u,
            "Realm battle profile must bind [ANI_35]/[ANI_36] EFFECTS2 Excalibur overlays");
    auto live = encounter::createLive(prof, 64601);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      c.world.creatures[3].ai.active = false;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 83, 0));
    bool equippedOverlay = false;
    for (int t = 0; t < 45; ++t) {
      live.step();
      const auto &c = live.continuation();
      if (c.world.creatures[0].animationKind == 1u && c.native.animation[0].overlay.bound &&
          c.native.animation[0].overlay.asset == prof.native.types[0].regularOverlayAsset) {
        equippedOverlay = true;
        break;
      }
    }
    require(equippedOverlay,
            "Excalibur equip (0x0052008a) must bind and start [ANI_36] overlay channel");
  }

  // 4. Magic Sphere (73) bounce decrements parameters[9] (speed) without double-decrementing
  //    projectile.remaining (+0x1d2), and signed wrap passes state validation.
  {
    auto prof = makeTestProfile(install, {5u}, {{5u, 0}, {5u, 1}}, {73u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 64602);
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      const int bx = std::clamp(w0.x, 4, d.x - 5);
      const int by = std::clamp(w0.y, 4, d.y - 5);
      const int bz = std::clamp(w0.z, 1, d.z - 2);
      std::uint16_t solidKind = 1u;
      for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10) {
          solidKind = k;
          break;
        }
      }
      // Clear open cell at (bx+1, by, bz) and stamp a wall at (bx+2, by, bz).
      for (int dx = 0; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
          const std::size_t openIdx =
              (std::size_t(bz) * std::size_t(d.y) + std::size_t(by + dy)) * std::size_t(d.x) +
              std::size_t(bx + dx);
          c.native.cells[openIdx].kind = 0u;
        }
      }
      for (int dy = -1; dy <= 1; ++dy) {
        const std::size_t wallIdx =
            (std::size_t(bz) * std::size_t(d.y) + std::size_t(by + dy)) * std::size_t(d.x) +
            std::size_t(bx + 2);
        c.native.cells[wallIdx].kind = solidKind;
      }
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 73u;
      ef.animationAsset = c.native.wizards->projectileAsset;
      ef.animationSequence = c.native.wizards->projectileSequence;
      ef.projectile.type = 3u;
      ef.projectile.spell = 73u;
      ef.projectile.source = 0u;
      ef.projectile.attacker = 0u;
      ef.projectile.target = UINT32_MAX;
      ef.projectile.remaining = 0xffffffffu; // signed -1 wrap during continuous bounce
      std::array<std::uint32_t, 63> in{};
      in[0] = unsigned(bx) * 32u + 16u;
      in[1] = unsigned(by) * 32u + 16u;
      in[2] = unsigned(bz) * 16u + 8u;
      in[3] = unsigned(bx + 2) * 32u + 16u;
      in[4] = unsigned(by) * 32u + 16u;
      in[5] = unsigned(bz) * 16u + 8u;
      in[6] = 0u;
      in[7] = UINT32_MAX;
      in[8] = 73u;
      in[9] = 20u;
      encounter::initializeType3Projectile(c, in, ef.placement, ef.movement.movement);
      ef.movement.movement.motion.previousUnits = {
          unsigned(bx + 2) * 32u - 4u, unsigned(by) * 32u + 16u, unsigned(bz) * 16u + 8u};
      ef.placement.units = {
          unsigned(bx + 2) * 32u, unsigned(by) * 32u + 16u, unsigned(bz) * 16u + 8u};
      const unsigned remBefore = ef.projectile.remaining;
      const bool alive = encounter::bounceType3Projectile(c, prof, ef, true);
      require(alive && ef.placement.parameters[9] == 19u &&
                  ef.projectile.remaining == remBefore,
              "ET 3 bounce (0x0048f0f1) must decrement parameters[9] only, leaving remaining intact");
    });
    // Export + validate must accept signed negative remaining during wall bounce.
    (void)live.exportState();
  }

  // 5. Sloth (68) uses SPELL[68].Duration (500 sub-units) as cone range under originalRules,
  //    pulses once, and expires within 8 ticks.
  {
    auto prof = makeTestProfile(install, {21u}, {{21u, 0}, {21u, 1}}, {68u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 64301);
    m::Cell aimCell{};
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      c.world.creatures[2].ai.active = false;
      const int dirX = (w0.x + 14 < d.x - 2) ? 1 : -1;
      std::uint16_t floorKind = 1u;
      for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10) {
          floorKind = k;
          break;
        }
      }
      // Guarantee flat walkable corridor at w0.z (floor at w0.z - 1, open at w0.z..w0.z + 1).
      for (int step = 1; step <= 13; ++step) {
        const int cx = w0.x + dirX * step;
        for (int dy = -1; dy <= 1; ++dy) {
          const int cy = std::clamp(w0.y + dy, 1, d.y - 2);
          if (w0.z > 0) {
            const std::size_t fIdx =
                (std::size_t(w0.z - 1) * std::size_t(d.y) + std::size_t(cy)) * std::size_t(d.x) +
                std::size_t(cx);
            c.native.cells[fIdx].kind = floorKind;
          }
          for (int dz = 0; dz <= 1 && w0.z + dz < d.z; ++dz) {
            const std::size_t oIdx =
                (std::size_t(w0.z + dz) * std::size_t(d.y) + std::size_t(cy)) * std::size_t(d.x) +
                std::size_t(cx);
            c.native.cells[oIdx].kind = 0u;
          }
        }
      }
      // Aim 1 tile ahead; place hostile Troll 11 tiles past aim (352 sub-units: > 300, <= 500).
      placeActorAt(c, prof, 3u, {w0.x + dirX * 12, w0.y, w0.z});
      c.execution[3].power84 = 0u;
      aimCell = {w0.x + dirX * 1, w0.y, w0.z};
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 68, aimCell));
    bool slowedBeyond300 = false;
    bool sawActiveSloth = false;
    unsigned slothActiveTicks = 0u;
    for (int t = 0; t < 60; ++t) {
      live.step();
      const auto &c = live.continuation();
      if (c.maintenance[3].status77c > 0u)
        slowedBeyond300 = true;
      for (const auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.extended && ef.spell == 68u &&
            ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
          sawActiveSloth = true;
          ++slothActiveTicks;
        }
      }
    }
    require(sawActiveSloth, "Sloth (68) persistentZone must activate");
    require(slowedBeyond300,
            "Sloth (68) must hit hostile beyond 300 sub-units using Duration=500 range");
    require(slothActiveTicks <= 45u,
            "Sloth (68) ET 79 must expire after 22-tick warmup + <=21-tick Range*32+32 Speed=25 flight (not 500 ticks)");
  }
}

// 57. All-channel audio/effect parity sweep part 2 regressions:
//     - Shifting Sands (0x00466d70) emits no spurious 731 cue
//     - ET 8 summon puff (0x00489200): Law/Chaos 1x1 = 9 ticks vs Neutral/2x2 = 8 ticks
//     - ET 69 Judgement (ANI_58 = Effects10.ani seq 1): 43-tick lifecycle, single bolt volley at t+20
void testAudioEffectSuitesPart2ParityFixes(const std::filesystem::path &install) {
  // (a) Shifting Sands (object 9 / 0x00466d70): must not emit spurious 731 sound cue.
  {
    auto prof = makeTestProfile(install, {1u}, {}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9601);
    live.mutate([&](cs::Continuation &c) {
      auto &inv = c.world.creatures[0].inventory;
      for (auto &it : inv)
        it = {};
      inv[0].available = 1;
      inv[0].kind = 9u; // Shifting Sands
      inv[0].count = 1u;
      inv[0].magnitude = 0u;
    });
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u),
            "0x00466d70: activateInventoryArtifact failed on Shifting Sands (object 9)");
    bool saw731 = false;
    for (int t = 0; t < 15; ++t) {
      live.step();
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.spellOrCueId == 731u)
          saw731 = true;
      }
    }
    require(!saw731,
            "0x00466d70: Shifting Sands artifact must not emit spurious 731 cue");
  }

  // (b) ET 8 CREATESPELL puff duration (0x00489200 + 0x00494ab0):
  //     Standard Law (spell 1 Brownie, ANI_15 = 8 frames) holds ET 8 for 9 ticks,
  //     while 2x2/special (spell 2, ANI_17..19 = 7 frames) holds ET 8 for 8 ticks.
  auto measureSummonPuffTicks = [&](unsigned summonSpellId) -> int {
    auto prof = makeTestProfile(install, {summonSpellId}, {}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9610 + int(summonSpellId));
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->admission.resource[0] = 500u * 256u;
    });
    ensureWizardReady(live, 0);
    const auto p0 = live.continuation().world.creatures[0].ai.position;
    const m::Cell dst{p0.x + 2, p0.y, p0.z};
    live.command(makeGroundCast(live, 0, summonSpellId, dst));
    int puffTicks = 0;
    bool seenPuff = false;
    for (int t = 0; t < 40; ++t) {
      live.step();
      bool activeEt8 = false;
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.placement.type == 8u) {
          activeEt8 = true;
          break;
        }
      }
      if (activeEt8) {
        seenPuff = true;
        ++puffTicks;
      } else if (seenPuff) {
        break;
      }
    }
    return puffTicks;
  };
  const int browniePuff = measureSummonPuffTicks(1u); // Law 1x1 -> ANI_15 (9t)
  const int specialPuff = measureSummonPuffTicks(2u); // 2x2/special -> ANI_17..19 (8t)
  require(browniePuff == 9 && specialPuff == 8,
          "0x00489200: Law/Chaos 1x1 ET 8 puff (9t) must outlive 2x2/special ET 8 puff (8t) by 1 tick");

  // (c) ET 69 Judgement (ANI_58 = Effects10.ani seq 1): stays active 43 ticks total and
  //     only pulses sky bolts once (at t+20), not repeatedly during the 23 trailing frames.
  {
    auto prof = makeTestProfile(install, {1u}, {}, {81u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9620);
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->admission.resource[0] = 500u * 256u;
    });
    ensureWizardReady(live, 0);
    const auto p0 = live.continuation().world.creatures[0].ai.position;
    live.command(makeGroundCast(live, 0, 81u, {p0.x + 2, p0.y, p0.z}));
    int active81Ticks = 0;
    int boltWaves = 0;
    bool saw81 = false;
    for (int t = 0; t < 80; ++t) {
      live.step();
      bool has81Zone = false;
      bool has81Bolt = false;
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (!ef.active || ef.spell != 81u)
          continue;
        if (ef.placement.type == 0x22u)
          has81Bolt = true;
        else if (ef.extended && ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone)
          has81Zone = true;
      }
      if (has81Bolt)
        ++boltWaves;
      if (has81Zone) {
        saw81 = true;
        ++active81Ticks;
      } else if (saw81) {
        break;
      }
    }
    require(active81Ticks == 43,
            "0x00494ab0 case 0x45: ET 69 Judgement (ANI_58 = 43 recs) must remain active 43 ticks");
    require(boltWaves <= 1,
            "0x004970e0 case 0x45: ET 69 Judgement must emit sky bolts only once (event 2)");
  }
}

// 58. Core motifs all-channel parity sweep regressions:
//     - Courier objectTeleport (ET 39 -> ET 55 ANI_10 7+7t -> descend 16t = +30t after 1022 cue)
//     - SPELL_60 Unsummon dead/missing target emits kPe32SoundSpellFail (1011) + mana refund
//     - Fire BlastWave lower-ordinal ceiling tracking after ord=0 shift prevents phantom 3rd low slot
void testCoreMotifsAllChannelParityFixes(const std::filesystem::path &install) {
  // (a) Courier ArtifactPickupKind::objectTeleport delivers to wizard exactly +30t after 1022 cue
  //     (7t teleportOut + 7t teleportIn = 14t ET 55 ANI_10 + 16t descendingOnWizard).
  {
    auto prof = makeTestProfile(install, {1u}, {{1u, 0}, {1u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9701);
    live.mutate([&](cs::Continuation &c) {
      for (std::size_t i = 1u; i < c.world.creatures.size(); ++i) {
        if (i != 2u)
          c.world.creatures[i].ai.active = false;
      }
      c.world.creatures[0].inventoryCount = 0u;
      for (auto &it : c.world.creatures[0].inventory)
        it = {};
      c.native.worldObjects.clear();
      cs::NativeWorldObject amulet;
      amulet.active = true;
      amulet.id = 1;
      amulet.objectType = 2u; // Amulet of Speed (courier objectTeleport)
      amulet.category = cs::NativeWorldObjectKind::manaArtifact;
      amulet.position = c.world.creatures[2].ai.position;
      c.native.worldObjects.push_back(amulet);
    });
    int teleportCueTick = -1;
    int deliverTick = -1;
    for (int t = 0; t < 80; ++t) {
      live.step();
      const auto &c = live.continuation();
      for (const auto &cue : encounter::simulationCues(c)) {
        if (cue.kind == encounter::SimulationCueKind::artifactAudio &&
            cue.spellOrCueId == 1022u && teleportCueTick < 0) {
          teleportCueTick = int(c.native.tick);
        }
      }
      if (deliverTick < 0 && c.world.creatures[0].inventoryCount > 0u) {
        deliverTick = int(c.native.tick);
        break;
      }
    }
    require(teleportCueTick > 0 && deliverTick > teleportCueTick,
            "Courier objectTeleport must emit 1022 cue and deliver artifact to wizard");
    require(deliverTick - teleportCueTick == 30,
            ("Courier objectTeleport (ET 55 ANI_10 7+7 + 16t descend) must deliver at +30t after 1022, got +" +
             std::to_string(deliverTick - teleportCueTick))
                .c_str());
  }

  // (b) SPELL_60 Unsummon (0x0048c4b1 -> 0x0048cbb0): friendly target dying before delivery lands
  //     must emit 3D spell-fail cue 1011 (0x3f3) and refund mana.
  {
    auto prof = makeTestProfile(install, {1u}, {{1u, 0}, {1u, 1}}, {60u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9702);
    live.mutate([&](cs::Continuation &c) {
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {p0.x + 3, p0.y, p0.z});
      c.world.creatures[2].ai.owner = 0;
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
      c.native.wizards->admission.resource[0] = 500u * 256u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 60u, 2u));
    live.step();
    live.step();
    // Kill friendly target while Unsummon delivery projectile is in flight.
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[2].ai.health = 0u;
      c.world.creatures[2].ai.active = false;
    });
    bool sawFail1011 = false;
    for (int t = 0; t < 40; ++t) {
      live.step();
      for (const auto &cue : encounter::simulationCues(live.continuation())) {
        if (cue.spellOrCueId == 1011u)
          sawFail1011 = true;
      }
      if (sawFail1011)
        break;
    }
    require(sawFail1011,
            "0x0048c4b1 -> 0x0048cbb0: SPELL_60 Unsummon on dead target must emit kPe32SoundSpellFail (1011)");
  }

  // (c) Fire BlastWave cluster lower-ordinal ceiling tracking:
  //     When lowerSlotCapacity == 2 and ord=0 & ord=1 are both occupied (lowerOrdCeiling == 2),
  //     a new spread tile must NOT shift ord=0 again into a phantom 3rd low slot.
  {
    auto prof = makeTestProfile(install, {1u}, {}, {58u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9703);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      s.effects.resize(std::max<std::size_t>(s.effects.size(), 4u));
      // Place a Fire BlastWave cluster at slot 1 (slotCap = 2 -> lowerSlotCapacity = 2)
      // with lowerOrdCeiling = 2 (ex.pulseInterval = 2u) and ord 0 & ord 1 already occupied.
      auto &fe = s.effects[1];
      fe = {};
      fe.active = true;
      fe.generation = 1u;
      fe.spell = 58u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.radius = 1u;          // ex.radius + 1 == 2 == lowerSlotCapacity
      ex.damage = 80;
      ex.strength = 20;
      ex.hopsRemaining = 64u;  // Fire BlastWave cluster sentinel
      ex.appliedCount = 17u;   // BlastWave finished
      ex.pulseInterval = 2u;   // lowerOrdCeiling == 2 after prior ord=0 shift
      ex.pulseCounter = 0u;
      ex.remainingTicks = 200u;
      const auto p0 = c.world.creatures[0].ai.position;
      const int gz = std::max(0, p0.z - 1);
      ex.trailCells = {
          m::Cell{p0.x + 2, p0.y, gz},
          m::Cell{p0.x + 3, p0.y, gz},
          m::Cell{p0.x + 4, p0.y, gz},
      };
      // Pack birthTick=0, burnC4=500, ords = 0, 1, 2
      fe.placement.parameters[0] = (0u & 0x7ffu) | (500u << 11u) | (0u << 22u);
      fe.placement.parameters[1] = (0u & 0x7ffu) | (500u << 11u) | (1u << 22u);
      fe.placement.parameters[2] = (0u & 0x7ffu) | (500u << 11u) | (2u << 22u);
      fe.extended = std::move(ex);
    });
    for (int t = 0; t < 60; ++t)
      live.step();
    const auto &fe = live.continuation().native.wizards->effects.at(1);
    require(fe.active && fe.extended.has_value(), "Fire cluster must stay active");
    require(fe.extended->pulseInterval == 2u,
            ("Fire cluster with 2 occupied lower slots (ord 0 & 1) must not phantom-shift lowerOrdCeiling beyond 2, got " +
             std::to_string(fe.extended->pulseInterval))
                .c_str());
  }
}

// 59. All-23 Summoning Statue ground-pickup & activation parity:
//     - All 23 Summoning Statues (28..49 -> species 1..22, 58 -> species 23) picked up
//       from the ground and activated from wizard inventory summon their exact species.
//     - Exact Chaos.exe 0x0051a8f0 tile-entry pickup under originalRules: dropping a
//       statue onto an already-occupied tile after tick 1 does NOT passively trigger
//       pickup while standing still, and triggers on tile entry.
//     - RBF-20: creature-courier Effect 39 pickup of Weighting=0 stub-ANI statues
//       (47 Dragon, 58 Champion of Chaos) delivers cleanly in native default
//       (strictPe32EmptyCourierPickupAni=false), while strictPe32EmptyCourierPickupAni=true
//       reproduces retail Effects6.ani stub drop (no 1022 cue, no wizard delivery).
void testSummoningStatueGroundPickupParity(const std::filesystem::path &install) {
  // (a) Wizard direct ground pickup + activation across all 23 Summoning Statues (28..49, 58).
  {
    std::vector<unsigned> allStatues;
    for (unsigned oid = 28u; oid <= 49u; ++oid)
      allStatues.push_back(oid);
    allStatues.push_back(58u);
    for (unsigned oid : allStatues) {
      const auto expectedSpecies = game::pe32SummonStatueSpeciesId(oid);
      require(expectedSpecies.has_value(), "expected valid species mapping for summoning statue");
      auto prof = makeTestProfile(install, {*expectedSpecies}, {}, {});
      prof.initial.native.wizards->economy.originalRules = true;
      auto live = encounter::createLive(prof, 9800 + int(oid));
      live.mutate([&](cs::Continuation &c) {
        c.world.creatures[0].inventoryCount = 0u;
        for (auto &it : c.world.creatures[0].inventory)
          it = {};
        c.native.worldObjects.clear();
        cs::NativeWorldObject statue;
        statue.active = true;
        statue.id = int(oid);
        statue.objectType = oid;
        statue.category = cs::NativeWorldObjectKind::manaArtifact;
        statue.position = c.world.creatures[0].ai.position;
        c.native.worldObjects.push_back(statue);
      });
      // Tick 1: initial spawn-tile pickup puts statue into inventory slot 0 (1 charge).
      live.step();
      {
        const auto &wiz = live.continuation().world.creatures[0];
        require(wiz.inventoryCount == 1u && wiz.inventory[0].available &&
                    wiz.inventory[0].kind == oid && wiz.inventory[0].count == 1u,
                ("Wizard ground pickup failed to store Summoning Statue " + std::to_string(oid)).c_str());
      }
      // Activate slot 0 from inventory -> summons exact species and clears slot 0.
      bool activated = false;
      live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
        activated = encounter::activateInventoryArtifact(c, prof, cmds, 0u, 0u);
      });
      require(activated, ("activateInventoryArtifact failed for Summoning Statue " + std::to_string(oid)).c_str());
      bool foundSpecies = false;
      for (std::size_t i = 1u; i < live.continuation().world.creatures.size(); ++i) {
        const auto &cr = live.continuation().world.creatures[i];
        if (cr.ai.active && cr.ai.health > 0u && cr.ai.type == *expectedSpecies) {
          foundSpecies = true;
          break;
        }
      }
      require(foundSpecies,
              ("Summoning Statue " + std::to_string(oid) + " did not summon species " +
               std::to_string(*expectedSpecies))
                  .c_str());
      require(live.continuation().world.creatures[0].inventoryCount == 0u,
              ("Summoning Statue " + std::to_string(oid) + " did not consume its 1 charge").c_str());
    }
  }

  // (b) Exact Chaos.exe 0x0051a8f0 tile-entry gate under originalRules:
  //     Dropping Statue 30 underfoot AFTER tick 1 must NOT trigger passive standing pickup
  //     on tick 2..5; moving out and stepping back onto the tile triggers pickup.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {1u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9850);
    live.mutate([&](cs::Continuation &c) {
      for (std::size_t i = 1u; i < c.world.creatures.size(); ++i) {
        if (i != 2u)
          c.world.creatures[i].ai.active = false;
      }
      c.native.worldObjects.clear();
      c.world.creatures[0].inventoryCount = 0u;
      for (auto &it : c.world.creatures[0].inventory)
        it = {};
    });
    // Tick 1 anchors all active creatures' initial cells.
    live.step();
    const auto courierPos = live.continuation().world.creatures[2].ai.position;
    // Drop Statue 30 directly under the standing courier AFTER tick 1.
    live.mutate([&](cs::Continuation &c) {
      cs::NativeWorldObject st;
      st.active = true;
      st.id = 30;
      st.objectType = 30u;
      st.category = cs::NativeWorldObjectKind::manaArtifact;
      st.position = courierPos;
      c.native.worldObjects.push_back(st);
    });
    for (int t = 0; t < 5; ++t)
      live.step();
    require(!live.continuation().native.worldObjects.empty() &&
                live.continuation().native.worldObjects[0].active,
            "0x0051a8f0: standing creature must NOT passively pick up an object dropped underfoot");
    // Now step off and step back onto courierPos -> triggers pickup.
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[2].ai.position = {courierPos.x + 1, courierPos.y, courierPos.z};
    });
    live.step();
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[2].ai.position = courierPos;
    });
    live.step();
    require(!live.continuation().native.worldObjects[0].active,
            "0x0051a8f0: stepping back onto tile must trigger creature-courier pickup");
  }

  // (c) RBF-20: Creature-courier Effect 39 pickup of OBJECT_58 (Champion of Chaos Statue):
  //     Native default (strictPe32EmptyCourierPickupAni=false) emits 1022 and delivers to wizard;
  //     strictPe32EmptyCourierPickupAni=true reproduces retail Effects6.ani stub drop.
  for (bool strictPe32 : {false, true}) {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {1u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    prof.strictPe32EmptyCourierPickupAni = strictPe32;
    auto live = encounter::createLive(prof, strictPe32 ? 9861 : 9860);
    live.mutate([&](cs::Continuation &c) {
      for (std::size_t i = 1u; i < c.world.creatures.size(); ++i) {
        if (i != 2u)
          c.world.creatures[i].ai.active = false;
      }
      c.world.creatures[0].inventoryCount = 0u;
      for (auto &it : c.world.creatures[0].inventory)
        it = {};
      c.native.worldObjects.clear();
      cs::NativeWorldObject statue58;
      statue58.active = true;
      statue58.id = 58;
      statue58.objectType = 58u;
      statue58.category = cs::NativeWorldObjectKind::manaArtifact;
      statue58.position = c.world.creatures[2].ai.position;
      c.native.worldObjects.push_back(statue58);
    });
    bool saw1022 = false;
    bool delivered58 = false;
    for (int t = 0; t < 70; ++t) {
      live.step();
      const auto &c = live.continuation();
      for (const auto &cue : encounter::simulationCues(c)) {
        if (cue.kind == encounter::SimulationCueKind::artifactAudio &&
            cue.spellOrCueId == 1022u) {
          saw1022 = true;
        }
      }
      if (c.world.creatures[0].inventoryCount > 0u &&
          c.world.creatures[0].inventory[0].kind == 58u) {
        delivered58 = true;
      }
    }
    if (!strictPe32) {
      require(saw1022 && delivered58,
              "RBF-20 native default: courier pickup of Statue 58 must emit 1022 and deliver to wizard");
    } else {
      require(!saw1022 && !delivered58,
              "RBF-20 strictPe32EmptyCourierPickupAni: retail stub ANI_159 must drop without 1022 or delivery");
    }
  }
}

// 60. All-difficulty PE32 AI parity (Novice 0 / Adept 2 / Wizard 3):
//     - Under originalRules=true, synthetic aiAggressionOffset (+10 Adept / +20 Wizard)
//       must NOT inflate offensive spell bias (Fireball 71) over summons (0x0040EE3C).
//     - Under originalRules=true, enemy AI wizard on Adept (2) / Wizard (3) with equal
//       stats selects the exact same opening spell & score as Apprentice (1).
void testAllDifficultyOriginalRulesAiParity(const std::filesystem::path &install) {
  auto runEnemyWizardOpening = [&](game::CampaignDifficulty diff) -> std::pair<unsigned, float> {
    auto prof = makeTestProfile(install, {10u, 16u}, {{10u, 0}, {10u, 1}}, {71u});
    prof.difficulty = diff;
    prof.aiDecisionProfile.difficulty = game::difficultyModifiers(diff);
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9801);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      // Place enemy wizard (slot 1, owner 1) next to a player Redcap (slot 2)
      // with both Summon Basilisk (16) and Fireball (71) learned.
      const auto p1 = c.world.creatures[1].ai.position;
      placeActorAt(c, prof, 2u, {p1.x + 1, p1.y, p1.z});
      c.world.creatures[3].ai.active = false;
      c.world.creatures[2].ai.visible[1] = 30;
      auto &ctrl1 = s.controllers.at(1);
      ctrl1.maximumMana = 150u;
      s.admission.resource.at(ctrl1.actor) = 150u * 256u;
      ctrl1.learned.fill(false);
      ctrl1.learned[16u] = true;
      ctrl1.learned[71u] = true;
      ctrl1.spellbook.enabled = true;
      ctrl1.spellbook.controlLimit = 10u;
      ctrl1.spellbook.aggressiveAttack = 100;
    });
    for (int t = 0; t < 15; ++t) {
      live.step();
      const auto &ctrl1 = live.continuation().native.wizards->controllers.at(1);
      if (ctrl1.active.has_value())
        return {ctrl1.active->spell, ctrl1.active->score};
    }
    return {0u, -2.0f};
  };

  const auto [spApp, scApp] = runEnemyWizardOpening(game::CampaignDifficulty::apprentice);
  const auto [spAdp, scAdp] = runEnemyWizardOpening(game::CampaignDifficulty::adept);
  const auto [spWiz, scWiz] = runEnemyWizardOpening(game::CampaignDifficulty::wizard);
  require(spApp != 0u && spAdp != 0u && spWiz != 0u,
          "Enemy AI wizard must choose an opening spell across Apprentice/Adept/Wizard");
  require(spApp == spAdp && spApp == spWiz &&
              std::abs(scApp - scAdp) < 1e-5f && std::abs(scApp - scWiz) < 1e-5f,
          "originalRules=true must not apply synthetic aiAggressionOffset (+10/+20) to PE32 WZD personality bias");
}

// 61. All-difficulty sav-continue & statue-pickup live-Wine sweep parity fixes:
//     (a) SPELL_54 Subversion on a Petrified (behavior=8) creature preserves behavior=8 (0x005074f0).
//     (b) SPELL_33 Gooey Blob child ET 25 spawned into freeSlot > parentSlot blooms at spawnTick+14.
//     (c) SPELL_72 Lightning fire-ignition roll 0x0048eb40(1, 100) uses [1..100] so rnd%100==0 still ignites.
//     (d) applyOriginalSavedWorld restores Lure statusEffect=50, ET 30 Invisibility (85),
//         ET 5 Super Fireball (62), ET 31 Storm (88) + pre-strike ET 21 Lightning (72),
//         EffectManager slot offset above active projectiles, and mid-search route requestBudget.
void testSavContinueAllDifficultyParity(const std::filesystem::path &install) {
  // (a) Subversion (54) on Petrified (behavior == 8) enemy preserves behavior == 8.
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 1}}, {54u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9811);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {p0.x + 2, p0.y, p0.z});
      auto &tgt = c.world.creatures[2];
      tgt.ai.owner = 1;
      c.execution[2].power84 = 0u; // 100% subversion success
      c.maintenance[2].status8cd = 100;
      cmds.bindOriginal(tgt, 8u);
      tgt.ai.behavior = 8u;
      tgt.ai.action = 14u;
      auto &s = *c.native.wizards;
      s.admission.resource.at(0) = 200u * 256u;
      s.controllers.at(0).learned[54u] = true;
      s.effects.resize(std::max<std::size_t>(s.effects.size(), 4u));
      auto &e = s.effects[0];
      e = {};
      e.active = true;
      e.generation = 1u;
      e.spell = 54u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::targetedDebuff;
      ex.source = 0u;
      ex.target = 2u;
      ex.owner = 0u;
      ex.origin = p0;
      ex.aim = tgt.ai.position;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 2u;
      e.extended = ex;
    });
    live.step();
    const auto &tgt = live.continuation().world.creatures[2];
    require(tgt.ai.owner == 0, "Subversion must transfer enemy creature ownership to caster");
    require(tgt.ai.behavior == 8u,
            "0x0051ec80->0x005074f0: Subversion on Petrified (behavior=8) creature must preserve behavior=8");
  }

  // (b) Gooey Blob child ET 25 (14-tick warmup): initializes pulseCounter=13 unconditionally.
  //     When freeSlot > parentSlot, the outer effects loop ticks freeSlot on the spawn tick
  //     (13 -> 12), blooming at spawnTick + 13; when freeSlot < parentSlot, it skips the
  //     spawn tick (pulseCounter stays 13) and blooms at spawnTick + 14.
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 1}}, {33u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9812);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      for (auto &ef : s.effects) {
        ef.active = false;
        ef.extended.reset();
      }
      const auto p0 = c.world.creatures[0].ai.position;
      const m::Cell parentCell{p0.x + 2, p0.y, p0.z};
      auto &pe = s.effects[0];
      pe.active = true;
      pe.generation = 1u;
      pe.spell = 33u;
      pe.placement.type = 26u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = parentCell;
      ex.aim = parentCell;
      ex.strength = 40;
      ex.appliedCount = 1u;
      ex.hopsRemaining = game::kPe32GooeyBlob2x2SiblingCount;
      ex.pulseInterval = 18u;
      ex.pulseCounter = 0u; // spread immediately on tick 1
      ex.remainingTicks = 200u;
      ex.trailCells.push_back(parentCell);
      pe.extended = ex;
    });
    live.step(); // tick 1: slot 0 spreads child into slot 1 (> 0) and slot 1 ticks once on tick 1
    const auto &c1 = live.continuation();
    require(c1.native.wizards->effects[1].active &&
                c1.native.wizards->effects[1].extended.has_value() &&
                c1.native.wizards->effects[1].extended->appliedCount == 0u,
            "Gooey Blob parent in slot 0 must spawn child ET 25 in slot 1");
    require(c1.native.wizards->effects[1].extended->pulseCounter == 12u,
            "Gooey Blob child spawned into slot > parentSlot must tick 13->12 on spawn tick (14-tick ET 25 warmup)");
  }

  // (c) Lightning (72) 0x0048eb40(1, 100) roll [1..100]: even when nextRandom%100==0, morphs to Fire (58).
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 1}}, {72u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9813);
    live.mutate([&](cs::Continuation &c) {
      // Force nextRandom(c.native.random) to return a multiple of 100 (0x640 = 1600 -> % 100 == 0).
      c.native.random.words.fill(0u);
      c.native.random.left = 0u;
      c.native.random.right = 103u;
      c.native.random.words[0] = 1600u;
      c.native.random.words[103] = 0u;
      auto &s = *c.native.wizards;
      for (auto &ef : s.effects) {
        ef.active = false;
        ef.extended.reset();
      }
      const auto p0 = c.world.creatures[0].ai.position;
      const m::Cell strike{p0.x + 2, p0.y, p0.z};
      // Ensure strike cell is dry & burnable so Fire morph can succeed.
      const auto dims = c.world.dimensions;
      const std::size_t idx =
          (std::size_t(strike.z) * std::size_t(dims.y) + std::size_t(strike.y)) *
              std::size_t(dims.x) +
          std::size_t(strike.x);
      if (idx < c.native.cells.size())
        c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x10u);
      auto &le = s.effects[0];
      le.active = true;
      le.generation = 1u;
      le.spell = 72u;
      le.placement.type = 21u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::lightning;
      ex.source = 0u;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = {strike.x, strike.y, std::max(0, dims.z - 1)};
      ex.aim = strike;
      ex.damage = 40;
      ex.hopsRemaining = 1u;
      ex.pulseCounter = 0u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = 3u;
      le.extended = ex;
    });
    live.step();
    const auto &le = live.continuation().native.wizards->effects[0];
    require(le.active && le.spell == 58u && le.placement.type == 14u,
            "0x0048eb40(1,100): Lightning fire-ignition roll with rnd%100==0 must yield 1 >= Duration(1) and morph to Fire (58)");
  }

  // (d) applyOriginalSavedWorld restores Lure statusEffect=50, ET 30 (85), ET 5 (62),
  //     ET 31 (88) + pre-strike ET 21 (72), and mid-search schedulerRouteBudget.
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 2;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto sess = loaded.start(9814u);
    const auto basePos = sess.continuation().world.creatures[0].ai.position;
    mnm::assets::SavedCampaignProgress scamp{};
    scamp.realmName = "Celtic";
    scamp.activeBattleRegionId = 1u;
    scamp.difficulty = 2u;
    mnm::assets::SavedWorld sw{};
    sw.counter = 34u;
    mnm::assets::SavedWorldStateSlot s0{};
    s0.slot = 0u;
    s0.isHuman = true;
    s0.name = "Cornelius";
    sw.stateSlots.push_back(s0);
    sw.hasCreatureScheduler = true;
    sw.schedulerCursor = 1u;
    sw.schedulerPhase20 = 8u;
    sw.schedulerVisPhase = 4u;
    sw.schedulerPhase90 = 28u;
    sw.schedulerRouteBudget = 157;
    sw.schedulerRouteMode = 0u;
    sw.schedulerRouteOriginX = basePos.x + 1;
    sw.schedulerRouteOriginY = basePos.y;
    sw.schedulerRouteOriginZ = basePos.z;
    sw.schedulerRouteDestX = basePos.x + 3;
    sw.schedulerRouteDestY = basePos.y;
    sw.schedulerRouteDestZ = basePos.z;
    mnm::assets::SavedWorldCreature wiz{};
    wiz.active = true;
    wiz.creatureId = 0u;
    wiz.speciesId = 0u;
    wiz.owner = 0;
    wiz.health = 200;
    wiz.maxHealth = 205;
    wiz.tileX = basePos.x;
    wiz.tileY = basePos.y;
    wiz.tileZ = basePos.z;
    sw.creatures.push_back(wiz);
    mnm::assets::SavedWorldCreature lured{};
    lured.active = true;
    lured.creatureId = 1u;
    lured.speciesId = 10u;
    lured.owner = 0;
    lured.health = 110;
    lured.maxHealth = 110;
    lured.tileX = basePos.x + 1;
    lured.tileY = basePos.y;
    lured.tileZ = basePos.z;
    lured.status780 = 120u;
    lured.behavior = 3u;
    lured.action = 15u;
    lured.routePhase688 = 2u;
    sw.creatures.push_back(lured);
    // ET 30 Invisibility (85)
    mnm::assets::SavedWorldEffect et30{};
    et30.effectId = 125u;
    et30.effectType = 30u;
    et30.spellId = 85;
    et30.owner = 28;
    et30.sourceCreatureId = 0;
    et30.targetCreatureId = 1;
    et30.tileX = basePos.x + 1;
    et30.tileY = basePos.y;
    et30.tileZ = basePos.z;
    et30.remainingTicks = 25;
    sw.effects.push_back(et30);
    // ET 5 Super Fireball (62)
    mnm::assets::SavedWorldEffect et5{};
    et5.effectId = 126u;
    et5.effectType = 5u;
    et5.spellId = 62;
    et5.owner = 28;
    et5.sourceCreatureId = 0;
    et5.targetCreatureId = 1;
    et5.tileX = basePos.x + 1;
    et5.tileY = basePos.y;
    et5.tileZ = basePos.z;
    et5.fineX = (basePos.x + 1) * 32 + 16;
    et5.fineY = basePos.y * 32 + 16;
    et5.fineZ = basePos.z * 16 + 16;
    et5.frame78 = 5;
    sw.effects.push_back(et5);
    // ET 21 Pre-strike Storm Lightning bolt (72)
    mnm::assets::SavedWorldEffect et21{};
    et21.effectId = 127u;
    et21.effectType = 21u;
    et21.spellId = 72;
    et21.owner = -1;
    et21.sourceCreatureId = 0;
    et21.targetCreatureId = -1;
    et21.tileX = basePos.x + 2;
    et21.tileY = basePos.y;
    et21.tileZ = basePos.z;
    et21.remainingTicks = 1;
    et21.aux1da = 2;
    sw.effects.push_back(et21);
    // ET 31 Storm Lightning bombardment cloud (88)
    mnm::assets::SavedWorldEffect et31{};
    et31.effectId = 128u;
    et31.effectType = 31u;
    et31.spellId = 88;
    et31.owner = 28;
    et31.sourceCreatureId = 0;
    et31.targetCreatureId = -1;
    et31.tileX = basePos.x + 2;
    et31.tileY = basePos.y;
    et31.tileZ = basePos.z;
    et31.remainingTicks = 549;
    sw.effects.push_back(et31);

    (void)sess.applyOriginalSavedWorld(sw, scamp);
    const auto &cAfter = sess.continuation();
    unsigned luredSlot = UINT32_MAX;
    for (unsigned i = 1u; i < cAfter.world.creatures.size(); ++i) {
      if (cAfter.world.creatures[i].ai.active && cAfter.world.creatures[i].ai.type == 10u) {
        luredSlot = i;
        break;
      }
    }
    require(luredSlot != UINT32_MAX, "restored lured creature must be active");
    require(cAfter.maintenance[luredSlot].status780 == 120u &&
                cAfter.maintenance[luredSlot].statusEffect == 50u,
            "applyOriginalSavedWorld must set maint.statusEffect = 50u alongside status780 > 0");
    require(cAfter.scheduler.cursor == static_cast<std::int32_t>(luredSlot) &&
                cAfter.scheduler.continuation && cAfter.native.route.active == 1u &&
                cAfter.native.route.requestBudget == 157,
            "applyOriginalSavedWorld must map schedulerCursor via pe32IdToSlot and restore mid-search requestBudget");
    bool saw85 = false, saw62 = false, saw72 = false, saw88 = false;
    for (const auto &ef : cAfter.native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      if (ef.spell == 85u && ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
          ef.extended->pulseInterval == 26u)
        saw85 = true;
      if (ef.spell == 62u && ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
          ef.placement.type == 5u && ef.extended->pulseCounter == 5u)
        saw62 = true;
      if (ef.spell == 72u && ef.extended->kind == cs::NativeExtendedEffectKind::lightning &&
          !ef.extended->resolved && ef.extended->pulseInterval == 5u)
        saw72 = true;
      if (ef.spell == 88u && ef.extended->kind == cs::NativeExtendedEffectKind::bombardment &&
          ef.extended->remainingTicks == 550u)
        saw88 = true;
    }
    require(saw85 && saw62 && saw72 && saw88,
            "applyOriginalSavedWorld must restore ET 30 (85), ET 5 (62), pre-strike ET 21 (72), and ET 31 (88)");
  }

  // (e) applyOriginalSavedWorld restores mid-search schedulerRouteBudget for routePhase == 1u
  //     (normal move/attack searches), maps inactive schedulerCursor via lower_bound, restores
  //     schedulerDisplacementContinuation (+0x248), and preserves raw z == 0 route destinations
  //     on 1:1 stitched maps (preventing false footprint collisions at z == 1..3).
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.stitchFullRegion = true;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto sess = loaded.start(9815u);
    const auto basePos = sess.continuation().world.creatures[0].ai.position;
    mnm::assets::SavedCampaignProgress scamp{};
    scamp.realmName = "Celtic";
    scamp.activeBattleRegionId = 1u;
    scamp.difficulty = 1u;
    mnm::assets::SavedWorld sw{};
    sw.counter = 5525u;
    mnm::assets::SavedWorldStateSlot s0{};
    s0.slot = 0u;
    s0.isHuman = true;
    s0.name = "Cornelius";
    sw.stateSlots.push_back(s0);
    sw.hasCreatureScheduler = true;
    sw.schedulerCursor = 3u; // Inactive slot 3 -> must advance via lower_bound to PE32 id 5
    sw.schedulerPhase20 = 5u;
    sw.schedulerVisPhase = 5u;
    sw.schedulerPhase90 = 25u;
    sw.schedulerRouteBudget = 51;
    sw.schedulerRouteMode = 1u;
    sw.schedulerDisplacementContinuation = 1u;
    sw.schedulerRouteOriginX = basePos.x + 1;
    sw.schedulerRouteOriginY = basePos.y;
    sw.schedulerRouteOriginZ = basePos.z;
    sw.schedulerRouteDestX = 0;
    sw.schedulerRouteDestY = 0;
    sw.schedulerRouteDestZ = 0;
    mnm::assets::SavedWorldCreature wiz{};
    wiz.active = true;
    wiz.creatureId = 0u;
    wiz.speciesId = 0u;
    wiz.owner = 0;
    wiz.health = 200;
    wiz.maxHealth = 205;
    wiz.tileX = basePos.x;
    wiz.tileY = basePos.y;
    wiz.tileZ = basePos.z;
    sw.creatures.push_back(wiz);
    mnm::assets::SavedWorldCreature mover{};
    mover.active = true;
    mover.creatureId = 5u;
    mover.speciesId = 1u;
    mover.owner = 0;
    mover.health = 50;
    mover.maxHealth = 50;
    mover.tileX = basePos.x + 1;
    mover.tileY = basePos.y;
    mover.tileZ = basePos.z;
    mover.behavior = 3u;
    mover.action = 15u;
    mover.routePhase688 = 1u;
    mover.hasRouteSnapshot = true;
    mover.routeSnapshot[0] = 0u; // raw destination (0, 0, 0)
    mover.routeSnapshot[1] = 0u;
    mover.routeSnapshot[2] = 0u;
    mover.routeSnapshot[3] = 0u;
    mover.routeSnapshot[4] = 1u;
    mover.routeSnapshot[5] = static_cast<std::uint32_t>(basePos.x + 1);
    mover.routeSnapshot[6] = static_cast<std::uint32_t>(basePos.y);
    mover.routeSnapshot[7] = static_cast<std::uint32_t>(basePos.z);
    sw.creatures.push_back(mover);

    (void)sess.applyOriginalSavedWorld(sw, scamp);
    const auto &cAfter = sess.continuation();
    unsigned moverSlot = UINT32_MAX;
    for (unsigned i = 1u; i < cAfter.world.creatures.size(); ++i) {
      if (cAfter.world.creatures[i].ai.active && cAfter.world.creatures[i].ai.type == 1u) {
        moverSlot = i;
        break;
      }
    }
    require(moverSlot != UINT32_MAX, "restored routePhase==1 mover must be active");
    require(cAfter.scheduler.cursor == static_cast<std::int32_t>(moverSlot),
            "inactive schedulerCursor must map via pe32IdToSlot.lower_bound to next active PE32 id");
    require(cAfter.scheduler.continuation && cAfter.native.route.active == 1u &&
                cAfter.native.route.mode == 1u &&
                cAfter.native.route.displacementContinuation &&
                cAfter.native.route.requestBudget == 51,
            "applyOriginalSavedWorld must restore mid-search requestBudget & displacementContinuation for routePhase==1");
    require(cAfter.world.creatures[moverSlot].destination == cs::model::Cell{0, 0, 0} &&
                cAfter.native.route.destination == cs::model::Cell{0, 0, 0},
            "applyOriginalSavedWorld must preserve raw z==0 route destination on 1:1 stitched maps");

    // Wave 10: actively dying corpse (health==0, action==19, corpseA==0, corpseB==0) must
    // still reserve map-cell occupancy on .sav restore (Chaos.exe 0x004930d0), while a
    // settled corpse (corpseA!=0) must leave its tile unoccupied.
    mnm::assets::SavedWorld swCorpse = sw;
    swCorpse.schedulerRouteBudget = 0;
    mnm::assets::SavedWorldCreature dyingCorpse{};
    dyingCorpse.active = true;
    dyingCorpse.creatureId = 6u;
    dyingCorpse.speciesId = 1u;
    dyingCorpse.owner = 0;
    dyingCorpse.health = 0;
    dyingCorpse.maxHealth = 50;
    dyingCorpse.tileX = basePos.x + 2;
    dyingCorpse.tileY = basePos.y;
    dyingCorpse.tileZ = basePos.z;
    dyingCorpse.behavior = 5u;
    dyingCorpse.action = 19u;
    dyingCorpse.corpseState = {0u, 0u, 0u};
    swCorpse.creatures.push_back(dyingCorpse);

    mnm::assets::SavedWorldCreature settledCorpse = dyingCorpse;
    settledCorpse.creatureId = 7u;
    settledCorpse.tileX = basePos.x + 3;
    settledCorpse.action = 3u;
    settledCorpse.corpseState = {1u, 0u, 0u};
    swCorpse.creatures.push_back(settledCorpse);

    (void)sess.applyOriginalSavedWorld(swCorpse, scamp);
    const auto &cCorpse = sess.continuation();
    const auto dimsC = cCorpse.world.dimensions;
    auto occAt = [&](int x, int y, int z) -> std::uint16_t {
      const int nx = ((x % dimsC.x) + dimsC.x) % dimsC.x;
      const int ny = ((y % dimsC.y) + dimsC.y) % dimsC.y;
      return cCorpse.native.cells.at(
          static_cast<std::size_t>((z * dimsC.y + ny) * dimsC.x + nx)).occupant;
    };
    require(occAt(basePos.x + 2, basePos.y, basePos.z) != 0xffffu,
            "actively dying corpse (action==19, corpseA==0, corpseB==0) must reserve map occupancy on .sav restore");
    require(occAt(basePos.x + 3, basePos.y, basePos.z) == 0xffffu,
            "settled corpse (corpseA!=0) must NOT reserve map occupancy on .sav restore");
  }

  // (f) Celtic_R9 segmented .sav parity:
  //     1) Per-creature PoP mana pulse restores gateFC (+0xfc) and popNextTick100 (+0x100)
  //        so pulses fire on exact g_gameTick > popNextTick100 (e.g. tick 1019, not global (t-1)%31==0).
  //     2) DIALOGUE event saved in state==1, prePause==0, postPause==0, remainingActions>0
  //        restores as activeDialogue (state==1, not idle and not completed) without re-firing.
  //     3) chosenDestination (+0x650..+0x658) preserves saved (0,0,0) instead of actor stand.
  //     4) TriggerLocation events evaluate in Pass 0 before Pass 1 so lower-indexed Complete1
  //        dependents fire same-tick, while Pass 1 non-TriggerLocation completions wait 1 tick.
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 9;
    opts.difficulty = 0;
    opts.stitchFullRegion = true;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto sess = loaded.start(1u);
    require(loaded.profile.mps && !loaded.profile.mps->powerPoints.empty(),
            "Celtic_R9 must expose at least one Place of Power");
    const auto pop = loaded.profile.mps->powerPoints.front();
    const auto basePos = sess.continuation().world.creatures[0].ai.position;

    mnm::assets::SavedWorld sw{};
    mnm::assets::SavedCampaignProgress scamp{};
    scamp.realmName = "Celtic";
    scamp.activeBattleRegionId = 9u;
    scamp.difficulty = 0u;
    sw.counter = 1002u;
    mnm::assets::SavedWorldStateSlot s0{};
    s0.slot = 0u;
    s0.isHuman = true;
    s0.name = "Cornelius";
    sw.stateSlots.push_back(s0);
    sw.hasCreatureScheduler = true;
    sw.schedulerCursor = 0u;
    sw.schedulerPhase20 = 2u;
    sw.schedulerVisPhase = 2u;
    sw.schedulerPhase90 = 12u;

    mnm::assets::SavedWorldCreature wiz{};
    wiz.creatureId = 0u;
    wiz.active = true;
    wiz.speciesId = 0u;
    wiz.owner = 0;
    wiz.health = 200;
    wiz.maxHealth = 200;
    wiz.manaFp8 = 7936; // 31 mana
    wiz.maxMana = 100;
    wiz.tileX = basePos.x;
    wiz.tileY = basePos.y;
    wiz.tileZ = basePos.z;
    wiz.behavior = 1u;
    wiz.action = 1u;
    sw.creatures.push_back(wiz);

    mnm::assets::SavedWorldCreature popZombie{};
    popZombie.creatureId = 3u;
    popZombie.active = true;
    popZombie.speciesId = 1u;
    popZombie.owner = 0;
    popZombie.health = 50;
    popZombie.maxHealth = 50;
    popZombie.tileX = pop.x;
    popZombie.tileY = pop.y;
    popZombie.tileZ = pop.z;
    popZombie.onPoPFc = 1u;
    popZombie.popNextTick100 = 1018u; // exact pulse on tick 1019 (17 ticks after 1002)
    popZombie.behavior = 1u;
    popZombie.action = 1u;
    popZombie.chosenDestX650 = 0;
    popZombie.chosenDestY654 = 0;
    popZombie.chosenDestZ658 = 0;
    sw.creatures.push_back(popZombie);

    // Event 3 completed, Event 4 (DIALOGUE, PostPause=30) saved in state==1, rem==1, pre==0, post==0.
    mnm::assets::SavedWorldEvent ev3{};
    ev3.eventId = 3u;
    ev3.valid = true;
    ev3.eventType = 2u;
    ev3.state = 2u;
    ev3.remainingActions = 0;
    sw.events.push_back(ev3);
    mnm::assets::SavedWorldEvent ev4{};
    ev4.eventId = 4u;
    ev4.valid = true;
    ev4.eventType = 2u;
    ev4.state = 1u;
    ev4.remainingActions = 1;
    ev4.prePause = 0;
    ev4.postPause = 0;
    sw.events.push_back(ev4);

    (void)sess.applyOriginalSavedWorld(sw, scamp);
    sess.setSimulationTick(1002u);
    const auto &cAfter = sess.continuation();
    unsigned zSlot = UINT32_MAX;
    for (unsigned i = 1u; i < cAfter.world.creatures.size(); ++i) {
      if (cAfter.world.creatures[i].ai.active && cAfter.world.creatures[i].ai.type == 1u) {
        zSlot = i;
        break;
      }
    }
    require(zSlot != UINT32_MAX, "Celtic_R9 restored PoP zombie must be active");
    require(cAfter.world.creatures[zSlot].ai.gateFC != 0u &&
                cAfter.maintenance[zSlot].upkeepDeadline == 1018u,
            "applyOriginalSavedWorld must restore gateFC (+0xfc) and popNextTick100 (+0x100)");
    require(cAfter.world.creatures[zSlot].chosenDestination == cs::model::Cell{0, 0, 0},
            "applyOriginalSavedWorld must restore raw chosenDestination (+0x650..+0x658)");

    const auto snap0 = sess.runner().snapshot();
    require(snap0.slots.size() >= 4u && snap0.slots[3].activeDialogue &&
                !snap0.slots[3].completed,
            "DIALOGUE saved in state==1, pre==0, post==0, rem>0 must restore as activeDialogue");

    // Step 16 ticks (1003..1018): mana must remain 7936 and Event 4 must remain activeDialogue.
    for (int t = 0; t < 16; ++t) {
      (void)sess.step();
    }
    require(sess.continuation().native.wizards->admission.resource.at(0) == 7936u,
            "per-creature PoP pulse must NOT fire before popNextTick100 + 1 (tick 1019)");
    const auto snap16 = sess.runner().snapshot();
    require(snap16.slots[3].activeDialogue && !snap16.slots[3].completed,
            "activeDialogue Event 4 must neither re-fire nor complete");

    // Tick 1019 (17th step): exact PoP pulse (+256 fp8 -> 8192) and deadline advances to 1019 + 30 = 1049.
    (void)sess.step();
    require(sess.continuation().native.wizards->admission.resource.at(0) == 8192u &&
                sess.continuation().maintenance[zSlot].upkeepDeadline == 1049u,
            "per-creature PoP pulse must fire on exact tick popNextTick100 + 1 and re-arm +ManaRecoveryDelay");
  }

  // (g) ScenarioRunner Pass 0 (TriggerLocation) vs Pass 1 (DependentLocation) cascade ordering.
  {
    mnm::assets::ScenarioScript sc;
    // Event 1 (lower index): FLAG gated on Complete1 = 2 (TriggerLocation event).
    mnm::assets::ScenarioEvent e1;
    e1.id = 1u;
    e1.valid = true;
    e1.type = mnm::assets::ScenarioEventType::flag;
    e1.numberOfActions = 1;
    e1.completeIds = {2u};
    e1.flag.setFlag = 10;
    // Event 2 (higher index): TriggerLocation NULL event.
    mnm::assets::ScenarioEvent e2;
    e2.id = 2u;
    e2.valid = true;
    e2.type = mnm::assets::ScenarioEventType::none;
    e2.numberOfActions = 1;
    e2.conditions.triggerLocation = "ZoneA";
    e2.conditions.triggerTarget = "CHARACTER";
    e2.conditions.triggerCharacter = "Hero";
    // Event 3 (lower index): FLAG gated on Complete1 = 4 (non-TriggerLocation event).
    mnm::assets::ScenarioEvent e3;
    e3.id = 3u;
    e3.valid = true;
    e3.type = mnm::assets::ScenarioEventType::flag;
    e3.numberOfActions = 1;
    e3.completeIds = {4u};
    e3.flag.setFlag = 11;
    // Event 4 (higher index): non-TriggerLocation NULL event (DependentLocation only).
    mnm::assets::ScenarioEvent e4;
    e4.id = 4u;
    e4.valid = true;
    e4.type = mnm::assets::ScenarioEventType::none;
    e4.numberOfActions = 1;
    e4.conditions.dependentCharacter = "Hero";
    e4.conditions.dependentCharacterStatus = "ALIVE_IN_BATTLE";
    e4.conditions.dependentLocation = "ZoneA";
    sc.events = {e1, e2, e3, e4};

    game::ScenarioAreaIndex areas;
    areas.addArea("ZoneA", {5, 5, 1}, {7, 7, 2});
    game::ScenarioRunner runner(std::move(sc), std::move(areas));
    game::ScenarioWorldView wv;
    game::ScenarioActorState hero;
    hero.name = "Hero";
    hero.status = game::ScenarioCharacterStatus::aliveInBattle;
    hero.position = {6, 6, 1};
    wv.actors.push_back(hero);

    (void)runner.step(wv);
    require(runner.isCompleted(1u) && !runner.isCompleted(3u),
            "TriggerLocation event must fire in Pass 0 enabling lower-indexed Complete1 same-tick, while Pass 1 non-TriggerLocation completion waits 1 tick");
    (void)runner.step(wv);
    require(runner.isCompleted(3u),
            "Pass 1 lower-indexed dependent must fire on the following tick");
  }
}

void testDim2ThirtySevenRegionParityFixes(const std::filesystem::path &install) {
  // (a) Chaos.exe 0x0057baea: Summon ET 6 aimZ uses dest.z * 16 + 8 (tile midpoint).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9901);
    const auto &c0 = live.continuation();
    const auto wPos = c0.world.creatures[0].ai.position;
    cs::model::Cell dest = {wPos.x + 2, wPos.y, wPos.z};
    game::CreatureIntent intent;
    intent.actor = {0u, c0.generations[0]};
    intent.kind = game::CreatureOrderKind::cast;
    intent.spell = 1u; // Brownie summon
    intent.position = {dest.x, dest.y, dest.z};
    live.command(intent);
    bool sawSummonThrow = false;
    for (int t = 0; t < 15 && !sawSummonThrow; ++t) {
      live.step();
      const auto &c = live.continuation();
      for (const auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.extended &&
            ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
            ef.placement.parameters[7] == 1u) {
          float vz = 0.0f;
          std::memcpy(&vz, &ef.placement.parameters[5], sizeof(vz));
          const game::Pe32IntVec3 bOrigin{
              static_cast<std::int32_t>(ef.placement.parameters[0]),
              static_cast<std::int32_t>(ef.placement.parameters[1]),
              static_cast<std::int32_t>(ef.placement.parameters[2])};
          const int maxFz = std::max(0, c.world.dimensions.z * 16 - 1);
          const game::Pe32IntVec3 aimMid{
              (ef.extended->aim.x * 32 + 16) % (c.world.dimensions.x * 32),
              (ef.extended->aim.y * 32 + 16) % (c.world.dimensions.y * 32),
              std::clamp(ef.extended->aim.z * 16 + 8, 0, maxFz)};
          const auto solMid = game::pe32SolveBallisticThrowVelocity(
              bOrigin, aimMid, 16, c.world.dimensions.x, c.world.dimensions.y,
              c.world.dimensions.z, nullptr, true, game::kPe32BallisticGravity);
          require(std::fabs(vz - solMid.vz) < 1e-3f,
                  "0x0057baea: Summon ET 6 ballistic vz must target dest.z * 16 + 8");
          sawSummonThrow = true;
          break;
        }
      }
    }
    require(sawSummonThrow, "must observe Summon ET 6 ballistic throw targeting dest.z * 16 + 8");
  }

  // (b) Chaos.exe 0x004685da..0x004685eb: Wizard pickup of a ground Mana Sprite (object 19)
  //     under originalRules plays 7-tick [ANI_37] dissipation in-place before despawning.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 9902);
    live.mutate([&](cs::Continuation &c) {
      for (std::size_t i = 1u; i < c.world.creatures.size(); ++i)
        c.world.creatures[i].ai.active = false;
      c.world.creatures[0].inventoryCount = 0u;
      for (auto &it : c.world.creatures[0].inventory)
        it = {};
      c.native.worldObjects.clear();
      cs::NativeWorldObject ms;
      ms.active = true;
      ms.id = 19;
      ms.objectType = 19u;
      ms.category = cs::NativeWorldObjectKind::manaArtifact;
      ms.magnitude = 30u;
      ms.position = c.world.creatures[0].ai.position;
      c.native.worldObjects.push_back(ms);
      c.native.activeManaSpriteCount = 1u;
    });
    live.step(); // tick 1: wizard picks up Mana Sprite -> enters 7-tick dissipation (stays active!)
    {
      const auto &c = live.continuation();
      require(c.world.creatures[0].inventoryCount == 1u &&
                  c.world.creatures[0].inventory[0].kind == 19u,
              "Wizard must receive Mana Sprite into inventory on pickup tick");
      require(c.native.activeManaSpriteCount == 0u,
              "activeManaSpriteCount must decrement immediately on wizard Mana Sprite pickup");
      require(c.native.worldObjects[0].active && c.native.worldObjects[0].maximumHealth == 7u &&
                  c.native.worldObjects[0].health == 7u,
              "0x004685dc: Mana Sprite must stay active for 7-tick [ANI_37] dissipation");
    }
    for (int t = 0; t < 6; ++t) {
      live.step();
      require(live.continuation().native.worldObjects[0].active,
              "Dissipating Mana Sprite must remain active during ticks 1..6 of [ANI_37]");
    }
    live.step(); // 7th tick after pickup: despawns!
    require(!live.continuation().native.worldObjects[0].active,
            "0x004685dc: Dissipating Mana Sprite must despawn on the 7th tick after pickup");
  }

  // (c) Chaos.exe Celtic R1: Hermes (species 27) standing on a PoP does NOT generate
  //     owner mana pulses for Cornelius.
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1u;
    opts.difficulty = 1u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = false;
    opts.stitchFullRegion = true;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    loaded.profile.initial.native.wizards->economy.originalRules = true;
    const auto popPos = !loaded.profile.mps->powerPoints.empty()
                            ? loaded.profile.mps->powerPoints[0]
                            : cs::model::Cell{10, 10, 5};
    auto liveHermes = encounter::createLive(loaded.profile, 9903);
    auto liveNoHermes = encounter::createLive(loaded.profile, 9903);
    auto setup = [&](cs::LiveSession &live, bool placeHermes) {
      live.mutate([&](cs::Continuation &c) {
        cs::NativeCreatureGeometry geom(c, loaded.profile.native);
        c.native.wizards->economy.originalRules = true;
        c.native.wizards->admission.resource[0] = 10u * 256u;
        c.native.wizards->controllers[0].maximumMana = 100u;
        for (std::size_t i = 1u; i < c.world.creatures.size(); ++i) {
          auto &a = c.world.creatures[i];
          if (a.ai.active)
            geom.reserve(a, a.ai.position, false);
          a.ai.active = false;
          a.ai.health = 0u;
        }
        // Keep Cornelius off the PoP so only Hermes overlaps it.
        if (c.world.creatures[0].ai.position == popPos) {
          auto &w0 = c.world.creatures[0];
          geom.reserve(w0, w0.ai.position, false);
          w0.ai.position = {popPos.x + 2, popPos.y, popPos.z};
          w0.ai.home = w0.destination = w0.ai.position;
          geom.snap(w0, w0.ai.position);
          geom.reserve(w0, w0.ai.position, true);
        }
        c.world.creatures[0].ai.gateFC = 0u;
        c.native.worldObjects.clear();
        cs::NativeWorldObject popObj{};
        popObj.active = true;
        popObj.id = 61u;
        popObj.objectType = 61u;
        popObj.category = cs::NativeWorldObjectKind::manaArtifact;
        popObj.position = popPos;
        c.native.worldObjects.push_back(popObj);
        const std::size_t hermesSlot =
            std::max<std::size_t>(2u, c.native.wizards->controllers.size());
        if (placeHermes && c.world.creatures.size() > hermesSlot) {
          const auto &hType = loaded.profile.native.types.at(27u);
          auto &h = c.world.creatures[hermesSlot];
          h.ai.active = true;
          h.ai.type = 27u;
          h.ai.kind = 1u;
          h.width = static_cast<unsigned>(hType.width);
          h.height = static_cast<unsigned>(hType.height);
          h.movementKind = static_cast<unsigned>(hType.movementKind);
          h.ai.owner = 0;
          h.ai.health = h.ai.maximumHealth = 500u;
          h.ai.behavior = 1u;
          h.ai.action = 1u;
          h.ai.position = popPos;
          h.ai.home = h.destination = popPos;
          geom.snap(h, popPos);
          geom.reserve(h, popPos, true);
          h.ai.gateFC = 1u;
          if (hermesSlot < c.native.wizards->usedSummonSlots.size())
            c.native.wizards->usedSummonSlots[hermesSlot] = 1u;
        }
        if (c.native.ownerSources)
          cs::updateNativeWorldPlannerSources(c);
      });
    };
    setup(liveHermes, true);
    setup(liveNoHermes, false);
    for (int t = 0; t < 25; ++t) {
      liveHermes.step();
      liveNoHermes.step();
    }
    const unsigned withHermes =
        liveHermes.continuation().native.wizards->admission.resource[0];
    const unsigned withoutHermes =
        liveNoHermes.continuation().native.wizards->admission.resource[0];
    require(withHermes == withoutHermes,
            "Hermes (species 27) standing on a PoP must not add ownerManaProducers mana pulses");
  }

  // (d) Fresh campaign start populates per-wizard ActorMotionOverride for rival wizards
  //     (e.g. Celtic R6 Percival.ani with distinct diagonal movement samples & bodyAsset).
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 6u;
    opts.difficulty = 1u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = false;
    opts.stitchFullRegion = true;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto mission = loaded.start(9904);
    for (int t = 0; t < 2; ++t)
      mission.step();
    const auto &c = mission.continuation();
    require(!c.native.actorMotionOverrides.empty(),
            "Celtic R6 fresh start must populate ActorMotionOverride for rival wizard Percival.ani");
  }
}

void testFuzzFrontier661To680Parity(const std::filesystem::path &install) {
  // 1. Tornado (SPELL_75) impact on a solid classification_94==0x10 block calls
  //    0x0048e93d -> 0x00489f90 to lift tile Z by +1 before SetType(9) and sound 729.
  {
    auto prof = makeTestProfile(install, {1u}, {}, {75u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 68001);
    m::Cell solidAim{};
    std::uint16_t solidKind = 0u;
    for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 0x10) {
        solidKind = k;
        break;
      }
    }
    require(solidKind != 0u, "expected solid terrain kind for Tornado Z-lift test");
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      const auto w0 = c.world.creatures[0].ai.position;
      c.world.creatures[1].ai.active = false;
      solidAim = {std::clamp(w0.x + 2, 1, d.x - 2), w0.y, std::min(w0.z, d.z - 3)};
      const std::size_t idx =
          (std::size_t(solidAim.z) * std::size_t(d.y) + std::size_t(solidAim.y)) *
              std::size_t(d.x) +
          std::size_t(solidAim.x);
      c.native.cells[idx].kind = solidKind;
      // Clear cells above solidAim so the orb arrives cleanly on solidAim.
      for (int z = solidAim.z + 1; z < d.z; ++z) {
        const std::size_t upIdx =
            (std::size_t(z) * std::size_t(d.y) + std::size_t(solidAim.y)) * std::size_t(d.x) +
            std::size_t(solidAim.x);
        c.native.cells[upIdx].kind = 0u;
      }
      ++c.native.cellEpoch;
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 75, solidAim));
    bool sawLiftedTornado = false;
    bool sawLiftedCue729 = false;
    for (int t = 0; t < 25; ++t) {
      live.step();
      const auto &c = live.continuation();
      for (const auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.extended && ef.spell == 75u &&
            ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
          if (ef.extended->aim.z == solidAim.z + 1)
            sawLiftedTornado = true;
        }
      }
      for (const auto &cue : encounter::simulationCues(c)) {
        if (cue.spellOrCueId == 729u && cue.position.z == solidAim.z + 1)
          sawLiftedCue729 = true;
      }
    }
    require(sawLiftedTornado,
            "Tornado (75) landing on solid block must lift aim.z by +1 (0x0048e93d -> 0x00489f90)");
    require(sawLiftedCue729,
            "Tornado (75) spawn cue 729 must emit at lifted aim.z + 1");
  }

  // 2. Terror (SPELL_76) ET 18 ([ANI_50] Effects8.ani seq 0) holds its EffectManager slot
  //    for the full 89-tick animation (14-tick warmup -> event 2 burst + 74-tick outro + STOP).
  {
    auto prof = makeTestProfile(install, {1u}, {}, {76u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 68002);
    const auto w0 = live.continuation().world.creatures[0].ai.position;
    const m::Cell aim{std::clamp(w0.x + 2, 1, live.continuation().world.dimensions.x - 2), w0.y,
                      w0.z};
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 76, aim));
    unsigned et18Ticks = 0u;
    bool sawCue724 = false;
    for (int t = 0; t < 120; ++t) {
      live.step();
      const auto &c = live.continuation();
      for (const auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.extended && ef.spell == 76u &&
            ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
          ++et18Ticks;
        }
      }
      for (const auto &cue : encounter::simulationCues(c)) {
        if (cue.spellOrCueId == 724u)
          sawCue724 = true;
      }
    }
    require(sawCue724, "Terror (76) ET 18 must emit burst cue 724 at warmup completion");
    require(et18Ticks == 89u,
            "Terror (76) ET 18 must hold its EffectManager slot for 89 ticks (Effects8.ani seq 0)");
  }

  // 3. Totem of Fear (SPELL_91) morphs ET 6 -> ET 32 in-place (0x0048d911..0x0048d925)
  //    preserving its fire-cluster ord, and Raise Dead (SPELL_52) reserves a distinct
  //    fire-cluster ord when launched via launchSpecialSummonDelivery.
  {
    auto prof = makeTestProfile(install, {1u, 11u}, {{1u, 1}}, {58u, 91u, 52u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 68003);
    const m::Cell aim{12, 10, 1};
    const m::Cell corpseAim{10, 12, 1};
    // Clear a flat walkable patch at z=0 (leaving z=1..d.z-1 open for the 6-tile Totem of
    // Fear column), place a dead corpse at corpseAim for Raise Dead (52), and seed an
    // active Fire BlastWave cluster with ord 2 occupied so casts allocate >= 3.
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto d = c.world.dimensions;
      auto cellIdx = [&](int x, int y, int z) {
        return (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
               std::size_t(x);
      };
      std::uint16_t solidKind = 1u;
      for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10 &&
            (prof.native.terrain[k].flags_b0 & 0x08u) != 0u) {
          solidKind = k;
          break;
        }
      }
      cs::NativeCreatureGeometry geom(c, prof.native);
      for (int y = 9; y <= 13 && y < d.y; ++y) {
        for (int x = 9; x <= 15 && x < d.x; ++x) {
          const std::size_t idx0 = cellIdx(x, y, 0);
          c.native.cells[idx0].kind = solidKind;
          c.native.cells[idx0].flags = 0u;
          geom.syncEditedCell(idx0);
          for (int z = 1; z < d.z; ++z) {
            const std::size_t idxZ = cellIdx(x, y, z);
            c.native.cells[idxZ].kind = 0u;
            c.native.cells[idxZ].flags = 0u;
            geom.syncEditedCell(idxZ);
          }
        }
      }
      ++c.native.cellEpoch;
      placeActorAt(c, prof, 0u, {10, 10, 1});
      placeActorAt(c, prof, 2u, corpseAim);
      c.world.creatures[2].ai.health = 0u;
      c.world.creatures[2].ai.corpseA = 200u;
      c.world.creatures[2].ai.corpseB = 1u;
      auto &s = *c.native.wizards;
      if (s.effects.size() < 8u)
        s.effects.resize(8u);
      auto &fe = s.effects[0];
      fe = {};
      fe.active = true;
      fe.generation = 1u;
      fe.spell = 58u;
      cs::NativeExtendedEffect fex{};
      fex.kind = cs::NativeExtendedEffectKind::persistentZone;
      fex.hopsRemaining = 64u;
      fex.damage = 10;
      fex.appliedCount = 20u;
      fex.remainingTicks = 200u;
      fex.trailCells.push_back({14, 12, 1});
      fe.placement.parameters[0] = (1u & 0x7ffu) | (100u << 11u) | (2u << 22u);
      fe.extended = std::move(fex);
    });
    ensureWizardReady(live, 0);
    live.command(makeGroundCast(live, 0, 91, aim));
    unsigned deliveryOrd = 0u;
    unsigned totemOrd = 0u;
    auto scanTotemOrds = [&]() {
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (!ef.active || !ef.extended || ef.spell != 91u)
          continue;
        const unsigned fo = ef.placement.parameters[58];
        if (ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery && deliveryOrd == 0u)
          deliveryOrd = fo;
        if (ef.extended->kind == cs::NativeExtendedEffectKind::totem && totemOrd == 0u)
          totemOrd = fo;
      }
    };
    scanTotemOrds();
    for (int t = 0; t < 20 && totemOrd == 0u; ++t) {
      live.step();
      scanTotemOrds();
    }
    require(deliveryOrd >= 3u && totemOrd == deliveryOrd,
            ("Totem of Fear (91) ET 6 -> ET 32 must preserve its fire-cluster ord in-place (delivery=" +
             std::to_string(deliveryOrd) + ", totem=" + std::to_string(totemOrd) + ")")
                .c_str());
    // Now cast Raise Dead (52) on the corpse (target=2) and verify launchSpecialSummonDelivery reserves a distinct ord.
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 52, 2));
    unsigned raiseOrd = 0u;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.extended && ef.spell == 52u &&
          ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery) {
        raiseOrd = ef.placement.parameters[58];
      }
    }
    require(raiseOrd >= 3u && raiseOrd != totemOrd,
            "Raise Dead (52) launchSpecialSummonDelivery must reserve a distinct fire-cluster ord");
  }

  // 4. Subversion (SPELL_54) ET 80 ([ANI_75] EFFECTS11.ani seq 0) destroys immediately when
  //    arriving on a dead target (0x004999c7), and otherwise holds its slot for 33 ticks.
  {
    auto prof = makeTestProfile(install, {21u}, {{21u, 1}}, {54u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 68004);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto d = c.world.dimensions;
      auto cellIdx = [&](int x, int y, int z) {
        return (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
               std::size_t(x);
      };
      std::uint16_t solidKind = 1u;
      for (std::uint16_t k = 1u; k < prof.native.terrain.size(); ++k) {
        if (prof.native.terrain[k].classification_94 == 0x10 &&
            (prof.native.terrain[k].flags_b0 & 0x08u) != 0u) {
          solidKind = k;
          break;
        }
      }
      cs::NativeCreatureGeometry geom(c, prof.native);
      for (int y = 9; y <= 13 && y < d.y; ++y) {
        for (int x = 9; x <= 15 && x < d.x; ++x) {
          const std::size_t idx0 = cellIdx(x, y, 0);
          c.native.cells[idx0].kind = solidKind;
          c.native.cells[idx0].flags = 0u;
          geom.syncEditedCell(idx0);
          for (int z = 1; z < d.z; ++z) {
            const std::size_t idxZ = cellIdx(x, y, z);
            c.native.cells[idxZ].kind = 0u;
            c.native.cells[idxZ].flags = 0u;
            geom.syncEditedCell(idxZ);
          }
        }
      }
      ++c.native.cellEpoch;
      placeActorAt(c, prof, 0u, {10, 10, 1});
      placeActorAt(c, prof, 2u, {13, 10, 1});
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 54, 2));
    // Kill target mid-flight before ET 6 arrives.
    live.step();
    live.mutate([&](cs::Continuation &c) { c.world.creatures[2].ai.health = 0u; });
    unsigned deadEt80Ticks = 0u;
    for (int t = 0; t < 20; ++t) {
      live.step();
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.extended && ef.spell == 54u &&
            ef.extended->kind == cs::NativeExtendedEffectKind::targetedDebuff) {
          ++deadEt80Ticks;
        }
      }
    }
    require(deadEt80Ticks == 0u,
            "Subversion (54) ET 80 arriving on dead target must destroy immediately (0x004999c7)");
  }
}

void testGreekEarlyAiDriftParityFixes(const std::filesystem::path &install) {
  // 1. Toroidal-seam SPELL_88 (Storm Lightning): exact 0x004e1400 3D Euclidean range
  //    rejects Chebyshev-in-range / Euclidean-out-of-range targets across the seam
  //    (40x40 map: wrapped dx=19, dy=18 -> Chebyshev=19 <= 24, Euclidean=26.2 > 24),
  //    accepts Euclidean-in-range targets across the seam (wrapped dx=10, dy=8 -> 12.8 <= 24),
  //    and evaluates 0x00413330 cluster centroids (1 brain unit per cluster, not per enemy).
  {
    auto prof = makeTestProfile(install, {1u, 14u}, {{14u, 1}, {14u, 1}}, {88u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 68101);
    live.mutate([&](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[88u] = true;
      c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
      const auto d = c.world.dimensions;
      // Place AI wizard 1 at (2, d.y - 4, 2) and enemy across Y seam at (21, d.y - 22, 2):
      // on 40x40: wrapped dx=19, dy=18 => Chebyshev=19 <= 24, Euclidean=26.2 > 24 (out of range).
      const int wy = std::max(2, d.y - 4);
      const int ey = (wy + 18) % d.y;
      const int ex = (2 + 19) % d.x;
      c.world.creatures[1].ai.position = {2, wy, 2};
      c.world.creatures[1].finePosition = {2 * 32, wy * 32, 2 * 16};
      c.world.creatures[0].ai.position = {ex, ey, 2};
      c.world.creatures[0].finePosition = {ex * 32, ey * 32, 2 * 16};
      c.world.creatures[0].ai.visible[1] = 30;
      for (unsigned i = 2; i < c.world.creatures.size(); ++i)
        c.world.creatures[i].ai.visible[1] = 0;
    });
    const auto outOfRangePlan = encounter::selectFullWizardTacticalPlan(
        live.continuation(), prof, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!outOfRangePlan.has_value() || outOfRangePlan->spell != 88u,
            "SPELL_88 must reject wrapped dx=19,dy=18 (Euclidean 26.2 > 24, 0x004e1400)");

    // Move enemy cluster across Y seam to (12, 4, 2): wrapped dx=10, dy=8 => Euclidean=12.8 <= 24.
    // Place 2 enemies in the same cluster and verify 1 cluster eval (low brainCostUnits).
    live.mutate([&](cs::Continuation &c) {
      const auto d = c.world.dimensions;
      c.world.creatures[0].ai.position = {12, 4, 2};
      c.world.creatures[0].finePosition = {12 * 32, 4 * 32, 2 * 16};
      c.world.creatures[0].ai.visible[1] = 30;
      if (c.world.creatures.size() > 2u && c.world.creatures[2].ai.owner == 0) {
        c.world.creatures[2].ai.position = {13, 4, 2};
        c.world.creatures[2].finePosition = {13 * 32, 4 * 32, 2 * 16};
        c.world.creatures[2].ai.visible[1] = 30;
      }
      // Ensure open sky above enemy cells so 0x00522610 admits them.
      if (c.native.cells.size() >= std::size_t(d.x) * std::size_t(d.y) * std::size_t(d.z)) {
        for (int x : {12, 13}) {
          for (int z = 3; z < d.z; ++z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + 4u) * std::size_t(d.x) + std::size_t(x);
            c.native.cells[idx].kind = 0u;
          }
        }
      }
    });
    int costUnits = 0;
    const auto inRangePlan = encounter::selectFullWizardTacticalPlan(
        live.continuation(), prof, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; }, &costUnits);
    require(inRangePlan.has_value() && inRangePlan->spell == 88u,
            "SPELL_88 must accept wrapped dx=10,dy=8 across seam (Euclidean 12.8 <= 24, 0x004e1400)");
    require(costUnits <= 4,
            "Spatial Bombardment (0x004473a0 -> 0x00413330) must evaluate cluster centroids, not every enemy");
  }

  // 2. Blood Lust (SPELL_42, 0x0045cac0..0x0045cb02): admits owned combat allies even
  //    when no hostile enemies are visible (ctx.enemies.empty()), scoring Troll positively.
  {
    auto prof = makeTestProfile(install, {21u}, {{21u, 1}}, {42u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 68102);
    live.mutate([&](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[42u] = true;
      c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
      for (auto &cr : c.world.creatures) {
        if (cr.ai.owner != 1)
          cr.ai.visible[1] = 0;
      }
      // Position AI wizard 1 and an owned Troll adjacent with zero visible enemies.
      for (auto &cr : c.world.creatures) {
        if (cr.ai.owner == 1 && cr.ai.slot != 1u && cr.ai.active && cr.ai.health > 0) {
          cr.ai.position = {c.world.creatures[1].ai.position.x + 1,
                            c.world.creatures[1].ai.position.y,
                            c.world.creatures[1].ai.position.z};
          cr.finePosition = {cr.ai.position.x * 32, cr.ai.position.y * 32, cr.ai.position.z * 16};
          c.maintenance[cr.ai.slot].timer94 = 0u;
        }
      }
    });
    const auto blPlan = encounter::selectFullWizardTacticalPlan(
        live.continuation(), prof, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(blPlan.has_value() && blPlan->spell == 42u,
            "Blood Lust (42) must evaluate friendly combat allies with zero visible enemies (0x0045cac0)");
  }

  // 3. Walking AI wizard casting summon under originalRules does NOT cancel its active walk,
  //    and one-shot pe32Brain1Bootstrap (0x0046a4b9 -> 0x0046b598) clears after 1 tick.
  {
    auto prof = makeTestProfile(install, {1u}, {}, {1u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 68103);
    const auto wPos = live.continuation().world.creatures[1].ai.position;
    const m::Cell walkDest{std::clamp(wPos.x + 4, 2, live.continuation().world.dimensions.x - 3),
                           wPos.y, wPos.z};
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->pe32Brain1Bootstrap = true;
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[1u] = true;
      ctrl.nextThink = 0u;
      c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
      auto &w = c.world.creatures[1];
      w.ai.behavior = 2u;
      w.destination = walkDest;
      w.routePhase = 1u;
    });
    live.step();
    const auto &after = live.continuation();
    require(!after.native.wizards->pe32Brain1Bootstrap,
            "pe32Brain1Bootstrap must clear after its one-shot post-load tick (0x0046b5bc)");
    require(after.world.creatures[1].ai.behavior == 2u &&
                after.world.creatures[1].destination == walkDest,
            "Walking AI wizard casting summon under originalRules must preserve active walk (0x0057baea)");
  }
}

void testCmd1ChaosReloadParity(const std::filesystem::path &install) {
  auto mutateViaCheckpoint = [](const encounter::LoadedCampaignMission &loaded,
                                encounter::CampaignMissionSession &m, auto fn) {
    auto cp = encounter::decodeMissionCheckpoint(m.exportCheckpointBytes());
    auto cont = cs::decode(cp.simulationState.systems);
    fn(cont);
    for (std::size_t i = 0u;
         i < cont.world.creatures.size() && i < cp.simulationState.slots.size(); ++i) {
      if (cp.simulationState.slots[i].entity) {
        cp.simulationState.slots[i].entity->x = cont.world.creatures[i].ai.position.x;
        cp.simulationState.slots[i].entity->y = cont.world.creatures[i].ai.position.y;
        cp.simulationState.slots[i].entity->z = cont.world.creatures[i].ai.position.z;
      }
    }
    cp.simulationState.systems = cs::encode(cont);
    m = loaded.resume(encounter::encodeMissionCheckpoint(cp));
  };

  // 1. nextPickupId must persist in the "PKUP" backend trailer even after
  //    activePickups drains to empty, so a cold checkpoint reload before a
  //    subsequent pickup preserves identical pickup IDs and CMD1 bytes.
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1u;
    opts.difficulty = 1u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto sessRef = loaded.start(9911);
    unsigned foodSlot = UINT32_MAX;
    mutateViaCheckpoint(loaded, sessRef, [&](cs::Continuation &c) {
      auto &w0 = c.world.creatures[0];
      w0.ai.health = std::max(1u, w0.ai.maximumHealth / 2u);
      for (unsigned i = 0u; i < w0.inventory.size(); ++i) {
        if (!w0.inventory[i].available || w0.inventory[i].count == 0u) {
          w0.inventory[i] = {0u, 20u, 3u, 1u};
          ++w0.inventoryCount;
          foodSlot = i;
          break;
        }
      }
    });
    require(foodSlot != UINT32_MAX, "failed to seed test food inventory slot");
    auto sessReload = loaded.resume(sessRef.exportCheckpointBytes());

    // Trigger pickup #1 and step until it finishes (activePickups becomes empty).
    require(sessRef.activateInventoryArtifact(0u, foodSlot) &&
                sessReload.activateInventoryArtifact(0u, foodSlot),
            "first food pickup activation failed");
    require(!encounter::activeArtifactPickups(sessRef.continuation()).empty(),
            "first food pickup should be active immediately after activation");
    for (int t = 0; t < 200 && !encounter::activeArtifactPickups(sessRef.continuation()).empty();
         ++t) {
      sessRef.step();
      sessReload.step();
    }
    require(encounter::activeArtifactPickups(sessRef.continuation()).empty(),
            "first food pickup should have completed within 200 ticks");

    // Cold-reload sessReload while activePickups is empty.
    sessReload = loaded.resume(sessReload.exportCheckpointBytes());

    // Trigger pickup #2 on both and step while pickup #2 is still active in backend.
    require(sessRef.activateInventoryArtifact(0u, foodSlot) &&
                sessReload.activateInventoryArtifact(0u, foodSlot),
            "second food pickup activation failed");
    for (int t = 0; t < 3; ++t) {
      sessRef.step();
      sessReload.step();
    }
    const auto pRef = encounter::activeArtifactPickups(sessRef.continuation());
    const auto pRel = encounter::activeArtifactPickups(sessReload.continuation());
    require(!pRef.empty() && pRef.size() == pRel.size() && pRef[0].id == pRel[0].id &&
                pRef[0].id >= 2u,
            "cold reload after completed pickup must preserve nextPickupId across PKUP trailer");
    require(sessReload.exportCheckpointBytes() == sessRef.exportCheckpointBytes(),
            "post-reload pickup #2 checkpoint must be 100% byte-exact with continuous run");
  }

  // 2. SPELL_86 (Illusion) cloning a rival wizard with ActorMotionOverride must
  //    inherit the target's override/bodyAsset at spawn and preserve it identically
  //    across cold reloads; cloning Cornelius (no override) must not inject one.
  {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 6u;
    opts.difficulty = 1u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = false;
    opts.stitchFullRegion = true;
    opts.extraSpells = {86u};
    auto loaded = encounter::loadInstalledCampaignMission(install, opts);
    auto sessRef = loaded.start(9912);
    for (int t = 0; t < 2; ++t)
      sessRef.step();

    // Find rival wizard slot with an active ActorMotionOverride (Percival.ani).
    unsigned rivalSlot = UINT32_MAX;
    unsigned rivalBodyAsset = 0u;
    {
      const auto &c = sessRef.continuation();
      for (const auto &[slot, ov] : c.native.actorMotionOverrides) {
        if (slot != 0u && slot < c.world.creatures.size() &&
            c.world.creatures[slot].ai.active && c.world.creatures[slot].ai.type == 0u) {
          rivalSlot = slot;
          rivalBodyAsset = ov.bodyAsset;
          break;
        }
      }
    }
    require(rivalSlot != UINT32_MAX && rivalBodyAsset != 0u,
            "Celtic R6 must expose a rival wizard with non-zero ActorMotionOverride bodyAsset");

    mutateViaCheckpoint(loaded, sessRef, [&](cs::Continuation &c) {
      auto &w0 = c.world.creatures[0];
      auto &tgt = c.world.creatures[rivalSlot];
      if (c.native.wizards) {
        c.native.wizards->controllers[0].learned[86u] = true;
        c.native.wizards->controllers[0].maximumMana =
            std::max(c.native.wizards->controllers[0].maximumMana, 900u);
        c.native.wizards->admission.resource[0] =
            c.native.wizards->controllers[0].maximumMana * 256u;
        c.native.wizards->controllers[0].spellbook.controlLimit = 24u;
      }
      const auto d = c.world.dimensions;
      const m::Cell nearPos{(w0.ai.position.x + 2) % d.x, w0.ai.position.y, w0.ai.position.z};
      cs::NativeCreatureGeometry geom(c, loaded.profile.native);
      geom.reserve(tgt, tgt.ai.position, false);
      tgt.ai.position = nearPos;
      geom.snap(tgt, nearPos);
      geom.reserve(tgt, nearPos, true);
      if (tgt.ai.owner >= 0 && tgt.ai.owner < 8) {
        c.world.relation[0][unsigned(tgt.ai.owner)] = 1;
        c.world.relation[unsigned(tgt.ai.owner)][0] = 1;
      }
      for (int o = 0; o < 8; ++o) {
        w0.ai.visible[unsigned(o)] = 30;
        tgt.ai.visible[unsigned(o)] = 30;
      }
    });
    auto sessReload = loaded.resume(sessRef.exportCheckpointBytes());

    auto castIllusion = [](encounter::CampaignMissionSession &m, unsigned targetSlot) {
      const auto &c = m.continuation();
      game::CreatureIntent intent{};
      intent.actor = game::Handle{0u, c.generations.at(0)};
      intent.kind = game::CreatureOrderKind::cast;
      intent.spell = 86u;
      intent.target = game::Handle{targetSlot, c.generations.at(targetSlot)};
      const auto tp = c.world.creatures.at(targetSlot).ai.position;
      intent.position = {tp.x, tp.y, tp.z};
      m.command(intent);
    };

    // Clone rival wizard (Percival) -> reload immediately after spawn -> step -> assert byte-exact!
    castIllusion(sessRef, rivalSlot);
    castIllusion(sessReload, rivalSlot);
    unsigned rivalCloneSlot = UINT32_MAX;
    for (int t = 0; t < 25 && rivalCloneSlot == UINT32_MAX; ++t) {
      sessRef.step();
      sessReload.step();
      const auto &c = sessRef.continuation();
      for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
        if (s != rivalSlot && c.world.creatures[s].ai.active &&
            c.world.creatures[s].ai.type == 0u && c.world.creatures[s].block7c != 0u) {
          rivalCloneSlot = s;
          break;
        }
      }
    }
    require(rivalCloneSlot != UINT32_MAX, "Illusion on rival wizard must spawn a wizard clone");
    {
      const auto &ovMap = sessRef.continuation().native.actorMotionOverrides;
      const auto it = ovMap.find(rivalCloneSlot);
      require(it != ovMap.end() && it->second.bodyAsset == rivalBodyAsset,
              "Rival wizard illusion must inherit target ActorMotionOverride bodyAsset at spawn");
    }
    sessReload = loaded.resume(sessReload.exportCheckpointBytes());
    for (int t = 0; t < 10; ++t) {
      sessRef.step();
      sessReload.step();
    }
    require(sessReload.exportCheckpointBytes() == sessRef.exportCheckpointBytes(),
            "Rival wizard illusion must remain 100% CMD1 byte-exact across cold checkpoint reload");

    // Clone Cornelius (slot 0, no override) -> reload immediately after spawn -> step -> assert byte-exact!
    castIllusion(sessRef, 0u);
    castIllusion(sessReload, 0u);
    unsigned playerCloneSlot = UINT32_MAX;
    for (int t = 0; t < 25 && playerCloneSlot == UINT32_MAX; ++t) {
      sessRef.step();
      sessReload.step();
      const auto &c = sessRef.continuation();
      for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
        if (s != rivalSlot && s != rivalCloneSlot && c.world.creatures[s].ai.active &&
            c.world.creatures[s].ai.type == 0u && c.world.creatures[s].block7c != 0u) {
          playerCloneSlot = s;
          break;
        }
      }
    }
    require(playerCloneSlot != UINT32_MAX, "Illusion on Cornelius must spawn a player-wizard clone");
    require(sessRef.continuation().native.actorMotionOverrides.count(playerCloneSlot) == 0u,
            "Cornelius illusion must not receive a rival ActorMotionOverride");
    sessReload = loaded.resume(sessReload.exportCheckpointBytes());
    require(sessReload.continuation().native.actorMotionOverrides.count(playerCloneSlot) == 0u,
            "Cold reload must not inject a spurious ActorMotionOverride onto Cornelius illusion");
    for (int t = 0; t < 10; ++t) {
      sessRef.step();
      sessReload.step();
    }
    require(sessReload.exportCheckpointBytes() == sessRef.exportCheckpointBytes(),
            "Cornelius illusion must remain 100% CMD1 byte-exact across cold checkpoint reload");
  }
}

void testFuzzFrontier681To700Parity(const std::filesystem::path &install) {
  // 1. PRINTFX_8 damage invulnerability (0x00514870..0x0051487e): creatures with
  //    status8cd < 0 reject defended damage, and Disenchant (43) on a living Illusion
  //    immediately triggers vanish + 3D sound 733 (0x2dd) + death mana refund (0x00514a0f).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 1}}, {43u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 70001);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      c.native.wizards->admission.resource[0] = 50u * 256u;
      c.world.creatures[2].block7c = 1u; // Illusion Troll
      c.maintenance[2].status8cd = -3;   // Active PRINTFX_8 vanish
      c.world.creatures[2].ai.health = 25u;
    });
    const unsigned hpBefore = live.continuation().world.creatures[2].ai.health;
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(cmds);
      fx.damage(c.world.creatures[2], 10, 0, 0u);
    });
    require(live.continuation().world.creatures[2].ai.health == hpBefore,
            "PRINTFX_8 (status8cd < 0) must reject defended damage (0x00514870)");

    // Disenchant (43) vs living Illusion (block7c != 0): kills immediately, emits 3D
    // Disbelieve sound 733 (0x2dd) BEFORE the hyperbolic MR PRNG check, and awards death mana refund.
    live.mutate([&](cs::Continuation &c) {
      c.maintenance[2].status8cd = 0; // living Illusion, not yet vanishing
      c.world.creatures[2].ai.health = 25u;
      if (prof.mps)
        c.native.wizards->strategic.powerPoints.clear();
      c.native.wizards->admission.resource[0] = 50u * 256u;
    });
    const auto prngBefore = live.continuation().native.random;
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource[0];
    bool dispelled = false;
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(cmds);
      dispelled = encounter::spell_detail::applyDisenchantToSlot(
          c, prof, fx, *c.native.wizards, 0u, 2u, 100u);
    });
    const auto &afterDis = live.continuation();
    bool sawCue733 = false;
    for (const auto &cue : encounter::simulationCues(afterDis)) {
      if (cue.spellOrCueId == 0x2ddu && cue.actorSlot == 2u)
        sawCue733 = true;
    }
    require(dispelled, "Disenchant (43) on Illusion must return dispelled=true");
    require(afterDis.native.random.left == prngBefore.left &&
                afterDis.native.random.right == prngBefore.right,
            "Disenchant (43) on Illusion must skip hyperbolic MR PRNG draw (0x0048ba03)");
    require(sawCue733, "Disenchant (43) on Illusion must emit 3D Disbelieve sound 733 (0x0048ba03)");
    require(afterDis.maintenance[2].status8cd < 0,
            "Disenchant (43) on Illusion must immediately trigger PRINTFX_8 vanish");
    require(afterDis.native.wizards->admission.resource[0] > manaBefore,
            "Disenchant (43) Illusion vanish must award death mana refund to killer (0x00514a0f -> 0x0050796e)");
  }

  // 2. SPELL_90 Creature Explode (0x00520100) vanishes friendly creature WITHOUT paying
  //    death mana refund under originalRules, while self-owned Pestilence DOT DOES pay refund.
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 0}, {21u, 0}, {1u, 1}}, {90u});
    prof.initial.native.wizards->economy.originalRules = true;
    if (prof.mps)
      prof.mps->powerPoints.clear();
    prof.initial.native.wizards->strategic.powerPoints.clear();
    auto live = encounter::createLive(prof, 70002);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      c.world.creatures[4].ai.active = false;
      c.native.wizards->admission.resource[0] = 50u * 256u;
      c.world.creatures[2].ai.health = 20u;
      c.world.creatures[3].ai.health = 1u;
    });
    const unsigned manaStart = live.continuation().native.wizards->admission.resource[0];
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(cmds);
      mnm::reconstruction::casting::CastEffectDescriptor d{};
      const auto p2 = c.world.creatures[2].ai.position;
      d[3] = unsigned(p2.x * 32 + 16);
      d[4] = unsigned(p2.y * 32 + 16);
      d[5] = unsigned(p2.z * 16 + 8);
      d[6] = 0u;
      d[7] = 2u;
      d[8] = 90u;
      encounter::createExtendedSpellEffect(c, prof, cmds, fx, 0u, 11u, d);
    });
    live.step();
    require(!live.continuation().world.creatures[2].ai.active,
            "SPELL_90 Creature Explode must vanish sacrificed creature immediately");
    require(live.continuation().native.wizards->admission.resource[0] == manaStart,
            "SPELL_90 Creature Explode must NOT award death mana refund under originalRules (0x00520100)");

    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &cmds) {
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(cmds);
      fx.maintenance.health(c.world.creatures[3], -10, 0, true);
    });
    require(live.continuation().native.wizards->admission.resource[0] > manaStart,
            "Self-owned Pestilence DOT lethal damage must award death mana refund (0x00507cd0 -> 0x0050796e)");
  }

  // 3. Active totems (ET 0x21: 65 Pestilence, 91 Totem of Fear) never expire by duration timer
  //    under originalRules (0x004908a0 / 0x00490ed0).
  {
    auto prof = makeTestProfile(install, {1u}, {}, {65u, 91u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 70003);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      auto &s = *c.native.wizards;
      for (auto &ef : s.effects) {
        ef.active = false;
        ef.extended.reset();
      }
      if (s.effects.size() < 4u)
        s.effects.resize(4u);
      const auto p0 = c.world.creatures[0].ai.position;
      auto &pe = s.effects[0];
      pe.active = true;
      pe.generation = 1u;
      pe.spell = 65u;
      cs::NativeExtendedEffect pex{};
      pex.kind = cs::NativeExtendedEffectKind::persistentZone;
      pex.source = 0u;
      pex.owner = 0u;
      pex.aim = {p0.x + 2, p0.y, p0.z};
      pex.origin = pex.aim;
      pex.pulseInterval = 100u;
      pex.pulseCounter = 10u;
      pex.remainingTicks = 1u;
      pe.extended = pex;

      auto &fe = s.effects[1];
      fe.active = true;
      fe.generation = 1u;
      fe.spell = 91u;
      cs::NativeExtendedEffect fex{};
      fex.kind = cs::NativeExtendedEffectKind::totem;
      fex.source = 0u;
      fex.owner = 0u;
      fex.aim = {p0.x + 3, p0.y, p0.z};
      fex.origin = fex.aim;
      fex.pulseInterval = 100u;
      fex.pulseCounter = 10u;
      fex.remainingTicks = 1u;
      fe.extended = fex;
    });
    for (int t = 0; t < 5; ++t)
      live.step();
    const auto &s = *live.continuation().native.wizards;
    require(s.effects[0].active && s.effects[0].spell == 65u,
            "Active Pestilence totem (65) must not expire by duration timer under originalRules (0x004908a0)");
    require(s.effects[1].active && s.effects[1].spell == 91u,
            "Active Totem of Fear (91) must not expire by duration timer under originalRules (0x00490ed0)");
  }

  // 4. ET 45 Fire BlastWave does not ignite dead corpses (0x0049880e..0x0049885e).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 1}}, {58u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 70004);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {p0.x + 2, p0.y, p0.z});
      c.world.creatures[2].ai.health = 0u;
      c.world.creatures[2].ai.corpseA = 200u;
      c.world.creatures[2].ai.corpseB = 1u;
      c.maintenance[2].status744 = 0u;
      auto &s = *c.native.wizards;
      for (auto &ef : s.effects) {
        ef.active = false;
        ef.extended.reset();
      }
      if (s.effects.size() < 4u)
        s.effects.resize(4u);
      auto &e = s.effects[0];
      e.active = true;
      e.generation = 1u;
      e.spell = 58u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.aim = c.world.creatures[2].ai.position;
      ex.origin = ex.aim;
      ex.radius = 2u;
      ex.damage = 10;
      ex.hopsRemaining = 64u;
      ex.appliedCount = 0u;
      ex.remainingTicks = 20u;
      ex.trailCells.push_back(ex.aim);
      e.extended = ex;
    });
    for (int t = 0; t < 4; ++t)
      live.step();
    require(live.continuation().maintenance[2].status744 == 0u,
            "ET 45 Fire BlastWave must not ignite dead corpse (0x0049880e..0x0049885e)");
  }

  // 5. Sloth (68) ET 79 flies at Speed=25 (0x004883f0) and frees its EffectManager
  //    slot after 12 ticks (clamped to remainingTicks=13 on activation), while the
  //    creature's status77c debuff persists for the full SPELL[68].Duration (500 ticks).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 1}}, {68u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 70005);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto p0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {p0.x + 2, p0.y, p0.z});
      auto &s = *c.native.wizards;
      for (auto &ef : s.effects) {
        ef.active = false;
        ef.extended.reset();
      }
      if (s.effects.size() < 4u)
        s.effects.resize(4u);
      auto &e = s.effects[0];
      e.active = true;
      e.generation = 1u;
      e.spell = 68u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = p0;
      ex.aim = c.world.creatures[2].ai.position;
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 500u;
      e.extended = ex;
    });
    for (int t = 0; t < 15; ++t)
      live.step();
    require(!live.continuation().native.wizards->effects[0].active,
            "Sloth (68) ET 79 must free its EffectManager slot within 13 ticks (0x004883f0)");
    require(live.continuation().maintenance[2].status77c > 400u,
            "Sloth (68) creature debuff status77c must persist after ET 79 slot frees");
  }
}

void testVisualParityTop3AiFixes(const std::filesystem::path &install) {
  // 1. Chaos.exe 0x00423a18 -> 0x00466980 (ArmyManager::HasActiveHostileArmy):
  //    AIRandomness only rolls when there is an active hostile HUMAN army.
  //    Allied AI wizards (e.g. Medieval_R3 Ariadne) stay 100% deterministic
  //    even on Initiate difficulty, whereas hostile AI wizards vs a human army
  //    still roll AIRandomness.
  {
    auto prof = makeTestProfile(install, {7u, 21u}, {{21u, 1}}, {7u, 42u});
    prof.difficulty = game::CampaignDifficulty::initiate;
    prof.pe32DifficultyTable.aiRandomness[0] = 60;
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 69001);
    live.mutate([&](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[7u] = true;  // Unicorn (summon category)
      ctrl.learned[42u] = true; // Blood Lust (support category on owned Troll)
      ctrl.maximumMana = 200u;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      for (auto &cr : c.world.creatures) {
        if (cr.ai.owner == 1 && cr.ai.slot != 1u && cr.ai.active && cr.ai.health > 0) {
          cr.ai.position = {c.world.creatures[1].ai.position.x + 1,
                            c.world.creatures[1].ai.position.y,
                            c.world.creatures[1].ai.position.z};
          cr.finePosition = {cr.ai.position.x * 32, cr.ai.position.y * 32, cr.ai.position.z * 16};
          c.maintenance[cr.ai.slot].timer94 = 0u;
        }
      }
      // Ally AI owner 1 with human owner 0 -> no active hostile human army.
      c.world.relation[0][1] = 1;
      c.world.relation[1][0] = 1;
    });
    std::optional<unsigned> alliedFirstSpell;
    for (std::uint32_t seed = 1u; seed <= 40u; ++seed) {
      live.mutate([&](cs::Continuation &c) { c.seed = seed; });
      const auto plan = encounter::selectFullWizardTacticalPlan(
          live.continuation(), prof, live.continuation().native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(plan.has_value(),
              "Allied AI wizard with Unicorn+Excalibur must select a valid plan");
      if (!alliedFirstSpell)
        alliedFirstSpell = plan->spell;
      else
        require(plan->spell == *alliedFirstSpell,
                "Allied AI wizard with no hostile human army must never flip via AIRandomness (0x00466980)");
    }

    // Break alliance so human owner 0 is hostile -> AIRandomness can flip across seeds.
    live.mutate([&](cs::Continuation &c) {
      c.world.relation[0][1] = 0;
      c.world.relation[1][0] = 0;
    });
    std::set<unsigned> hostileSpells;
    for (std::uint32_t seed = 1u; seed <= 80u; ++seed) {
      live.mutate([&](cs::Continuation &c) { c.seed = seed; });
      const auto plan = encounter::selectFullWizardTacticalPlan(
          live.continuation(), prof, live.continuation().native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      if (plan.has_value())
        hostileSpells.insert(plan->spell);
    }
    require(hostileSpells.size() >= 2u,
            "Hostile AI wizard facing active human army on Initiate must still roll AIRandomness");
  }

  // 2. Chaos.exe 0x00520790 (Creature::GetCurrentOrder behavior 11 -> MoveOrder) +
  //    Kind-54 Group Haste (0x0045db60) {wizard} U squad caster-first + multi-target
  //    10-tick inter-cast continuation without Brain-1 re-thinking.
  {
    auto prof = makeTestProfile(install, {15u}, {{15u, 1}}, {82u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 69002);
    unsigned batSlot = UINT32_MAX;
    const auto dims = live.continuation().world.dimensions;
    auto farDestFor = [&](m::Cell wp) -> m::Cell {
      const int tx = (wp.x + 28 < dims.x - 2) ? (wp.x + 28)
                                              : std::max(2, wp.x - 28);
      return {tx, wp.y, wp.z};
    };
    live.mutate([&](cs::Continuation &c) {
      c.native.wizards->strategic.enabled = false;
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[82u] = true; // Haste (cost 15)
      ctrl.maximumMana = 200u;
      ctrl.nextThink = 0u;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      auto &wiz = c.world.creatures[1];
      const auto wp = wiz.ai.position;
      const m::Cell farDest = farDestFor(wp);
      wiz.ai.behavior = 11u; // PoP MoveOrder (0x0052091b)
      wiz.destination = farDest;
      c.maintenance[1].status778 = 0u;
      for (auto &cr : c.world.creatures) {
        if (cr.ai.owner == 1 && cr.ai.slot != 1u && cr.ai.active && cr.ai.health > 0) {
          batSlot = cr.ai.slot;
          placeActorAt(c, prof, batSlot,
                       {std::clamp(wp.x + 1, 2, dims.x - 3), wp.y, wp.z});
          c.world.creatures[batSlot].ai.behavior = 2u;
          c.world.creatures[batSlot].destination = farDest;
          c.maintenance[batSlot].status778 = 0u;
          break;
        }
      }
      for (auto &cr : c.world.creatures) {
        if (cr.ai.owner != 1)
          cr.ai.visible[1] = 0u;
      }
    });
    require(batSlot != UINT32_MAX, "expected owned Bat ally for owner 1");

    const auto hastePlan = encounter::selectFullWizardTacticalPlan(
        live.continuation(), prof, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(hastePlan.has_value() && hastePlan->spell == 82u && hastePlan->target == 1u,
            "Kind-54 Group Haste must admit behavior==11 wizard and rank caster first (0x00520790 / 0x0045db60)");

    const unsigned manaBefore = live.continuation().native.wizards->admission.resource[1];
    // Step 55 ticks so Group Haste casts on wizard at t=1, continues to moving
    // Bat after +11t cooldown (t=12), and both 35-tick Haste warmups deliver.
    for (int t = 0; t < 55; ++t) {
      live.mutate([&](cs::Continuation &c) {
        auto &wiz = c.world.creatures[1];
        auto &bat = c.world.creatures[batSlot];
        const m::Cell farDest = farDestFor(wiz.ai.position);
        if (wiz.ai.behavior == 1u) {
          wiz.ai.behavior = 11u;
          wiz.destination = farDest;
        }
        if (bat.ai.behavior == 1u) {
          bat.ai.behavior = 2u;
          bat.destination = farDest;
        }
      });
      live.step();
    }
    const auto &after = live.continuation();
    if (!(after.maintenance[1].status778 > 0u &&
          after.maintenance[batSlot].status778 > 0u)) {
      throw std::runtime_error(
          "Kind-54 Group Haste must cast Haste on both moving wizard and moving ally (wH=" +
          std::to_string(after.maintenance[1].status778) + " bH=" +
          std::to_string(after.maintenance[batSlot].status778) + " mana=" +
          std::to_string(after.native.wizards->admission.resource[1] / 256u) + "/" +
          std::to_string(manaBefore / 256u) + " wBeh=" +
          std::to_string(after.world.creatures[1].ai.behavior) + " bBeh=" +
          std::to_string(after.world.creatures[batSlot].ai.behavior) + ")");
    }
    require(after.native.wizards->admission.resource[1] + 30u * 256u <= manaBefore + 256u,
            "Kind-54 Group Haste must spend mana for both caster and ally casts");
  }

  // 3. Chaos.exe Kind 9 CollectItem (owner_campaign_tasks.cpp:30,
  //    owner_campaign_candidates.cpp:71) + mayMove (owner_campaign_tasks.cpp:74):
  //    Mana Sprite (objectType == 19) pickup is wizard-only under originalRules,
  //    evaluated for AI wizards even with an owned squad & ample mana, and can
  //    redirect a mid-step walking wizard (motion != 0) via pending=2.
  {
    auto prof = makeTestProfile(install, {15u}, {{15u, 1}}, {15u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 69003);
    unsigned batSlot = UINT32_MAX;
    m::Cell spriteCell{};
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      const auto dims = c.world.dimensions;
      auto &ws = *c.native.wizards;
      ws.tick = 10u;
      ws.strategic.enabled = true;
      ws.strategic.items.clear();
      ws.strategic.orders.clear();
      ws.admission.resource[1] = ws.controllers[1].maximumMana * 256u;
      auto &wiz = c.world.creatures[1];
      const auto wp = wiz.ai.position;
      cs::NativeCreatureGeometry geom(c, prof.native);
      bool foundSpriteCell = false;
      for (int dist = 3; dist <= 8 && !foundSpriteCell; ++dist) {
        for (int dy = -dist; dy <= dist && !foundSpriteCell; ++dy) {
          for (int dx = -dist; dx <= dist && !foundSpriteCell; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != dist)
              continue;
            const int x = wp.x + dx;
            const int y = wp.y + dy;
            if (x < 2 || x >= dims.x - 2 || y < 2 || y >= dims.y - 2)
              continue;
            for (int dz : {0, 1, -1, 2, -2}) {
              const int z = wp.z + dz;
              if (z < 1 || z >= dims.z - 2)
                continue;
              const m::Cell cand{x, y, z};
              if (geom.legal(wiz, cand) && geom.ground(wiz, cand)) {
                spriteCell = cand;
                foundSpriteCell = true;
                break;
              }
            }
          }
        }
      }
      require(foundSpriteCell, "expected walkable ground cell for Kind 9 Mana Sprite");
      for (auto &cr : c.world.creatures) {
        if (cr.ai.owner == 1 && cr.ai.slot != 1u && cr.ai.active && cr.ai.health > 0) {
          batSlot = cr.ai.slot;
          break;
        }
      }
      // Hide enemies so Kind 10/12 don't overshadow Kind 9.
      for (auto &cr : c.world.creatures) {
        if (cr.ai.owner != 1)
          cr.ai.visible[1] = 0u;
      }
      cs::NativeWorldObject sprite{};
      sprite.active = true;
      sprite.objectType = 19u;
      sprite.category = cs::NativeWorldObjectKind::manaArtifact;
      sprite.position = spriteCell;
      sprite.health = 1u;
      sprite.maximumHealth = 1u;
      sprite.magnitude = 15u;
      encounter::addWorldObject(c, sprite);

      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      const auto svc = encounter::buildNativeStrategicSourceServices(c, prof, commands, fx);
      const auto batCands = svc.evaluateCandidates(1u, {batSlot}, false);
      const bool batGotKind9 = std::any_of(
          batCands.begin(), batCands.end(),
          [](const auto &cand) { return cand.kind == 9u; });
      require(!batGotKind9,
              "Non-wizard creatures must NOT evaluate Kind 9 Mana Sprite (objectType 19) under originalRules");

      const auto wizCand =
          encounter::evaluateBestWizardStrategicDefense(c, prof, 1u, false);
      require(wizCand.has_value() && wizCand->kind == 9u &&
                  wizCand->destination == spriteCell,
              "AI wizard must evaluate Kind 9 Mana Sprite even with owned squad & ample mana");

      // Mid-step walking wizard (behavior=11, motion=1) must be redirectable (mayMove).
      const auto savedBeh = wiz.ai.behavior;
      const auto savedDst = wiz.destination;
      wiz.ai.behavior = 11u;
      wiz.ai.motion = 1u;
      wiz.ai.pending = 0u;
      wiz.destination = {std::clamp(wp.x - 5, 2, dims.x - 3), wp.y, wp.z};
      const bool installed = encounter::installWizardStrategicDefense(
          c, prof, commands, 1u, *wizCand);
      const unsigned gotPending = wiz.ai.pending;
      const m::Cell gotDst = wiz.destination;
      // Restore invariants before LiveSession::mutateWithCommands validates state.
      wiz.ai.motion = 0u;
      wiz.ai.pending = 0u;
      wiz.ai.behavior = savedBeh;
      wiz.destination = savedDst;
      ws.tick = c.native.tick;
      ws.strategic.orders.clear();
      if (!(installed && gotPending == 2u &&
            std::abs(gotDst.x - spriteCell.x) <= 2 &&
            std::abs(gotDst.y - spriteCell.y) <= 2)) {
        throw std::runtime_error(
            "Mid-step walking AI wizard must queue pending=2 toward Kind 9 Mana Sprite (installed=" +
            std::to_string(installed ? 1 : 0) + " pending=" + std::to_string(gotPending) +
            " dst=" + std::to_string(gotDst.x) + "," + std::to_string(gotDst.y) +
            " sprite=" + std::to_string(spriteCell.x) + "," + std::to_string(spriteCell.y) +
            " kind=" + std::to_string(wiz.ai.kind) + " sg=" +
            std::to_string(c.execution[1].strategyGuard) + ")");
      }
    });
  }
}

void testFuzzFrontier701To720Parity(const std::filesystem::path &install) {
  // 1. Exact Chaos.exe 0x0049ce33 (pool-full ET 14 Fire eviction) vs 0x0049d020
  //    (non-evicting BlastWave pool lease) + pe32DynamicEffectPoolUsed projectile counting.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {58u, 77u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7201u);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      const auto wp = c.world.creatures[0].ai.position;
      const m::Cell fireCell{wp.x + 2, wp.y, wp.z};
      // Seed an active SPELL_58 Fire cluster (hopsRemaining == 64).
      auto &ef = s.effects.at(0);
      ef = {};
      ef.generation = 1u;
      ef.active = true;
      ef.spell = 58u;
      ef.placement.type = 14u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = 0u;
      ex.owner = 0u;
      ex.origin = fireCell;
      ex.aim = fireCell;
      ex.hopsRemaining = 64u;
      ex.remainingTicks = 200u;
      ex.pulseInterval = 1u;
      ex.trailCells.push_back(fireCell);
      ef.extended = std::move(ex);

      // Verify pe32DynamicEffectPoolUsed counts active native.projectiles when &c is passed.
      const unsigned usedBefore = encounter::pe32DynamicEffectPoolUsed(s, c.native.tick, &c);
      auto &pr = c.native.projectiles.emplace_back();
      pr.active = true;
      pr.spell = 93u;
      pr.placement.type = 5u;
      const unsigned usedAfter = encounter::pe32DynamicEffectPoolUsed(s, c.native.tick, &c);
      require(usedAfter == usedBefore + 1u,
              "pe32DynamicEffectPoolUsed(&c) must count active native.projectiles");
      c.native.projectiles.pop_back();

      // BlastWave (0x0049d020) saturating the 1875-slot pool must NOT populate fireTileCullTicks.
      auto &filler = s.blastPoolLeases.emplace_back();
      filler.startTick = c.native.tick;
      filler.admitted = 1870u;
      filler.expireHistogram[20] = 1870u;
      game::Pe32BlastWaveGrid wave{};
      wave.center = {fireCell.x, fireCell.y, fireCell.z};
      for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
          for (int dz = -1; dz <= 1; ++dz)
            wave.power[game::Pe32BlastWaveGrid::index(
                game::kPe32BlastGridCenter + dx,
                game::kPe32BlastGridCenter + dy,
                game::kPe32BlastGridCenter + dz)] = 40;
      (void)encounter::spell_detail::registerPe32BlastPoolLease(c, prof, s, wave, 10u);
      require(s.fireTileCullTicks.empty(),
              "0x0049d020: BlastWave saturation must not trigger pool-full Fire eviction");

      // Direct evictPe32EffectsOnPoolFull (0x0049cdb0 -> 0x0049ce33) must stamp fireTileCullTicks.
      encounter::evictPe32EffectsOnPoolFull(c, prof, s);
      require(!s.fireTileCullTicks.empty(),
              "0x0049ce33: pool-full eviction must stamp fireTileCullTicks on active ET 14 Fire tiles");
    });
  }

  // 2. Exact Chaos.exe 0x0049a105..0x0049a14e: ET 23 falling terrain block morphs in-place
  //    into ET 85 (0x55) rubble holder when tileDef.field_f8 != 0 && (flags_b0 & 0x08) != 0,
  //    and frees its EffectManager slot otherwise.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    std::uint16_t rubbleTileKind = 0u;
    std::uint16_t plainTileKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      const auto &tr = prof.native.terrain[k];
      std::uint32_t animF8 = 0u;
      std::memcpy(&animF8, tr.unknown_b1.data() + (0xf8 - 0xb1), sizeof(animF8));
      const bool hasRubble = (animF8 != 0u && (tr.flags_b0 & 0x08u) != 0u);
      if (hasRubble && rubbleTileKind == 0u)
        rubbleTileKind = static_cast<std::uint16_t>(k);
      if (!hasRubble && plainTileKind == 0u)
        plainTileKind = static_cast<std::uint16_t>(k);
    }
    require(rubbleTileKind != 0u && plainTileKind != 0u,
            "Expected both rubble-morphing and non-morphing TileDefs in retail install");

    auto runLanding = [&](std::uint16_t tileKind, bool expectMorph) {
      auto live = encounter::createLive(prof, 7202u);
      live.mutate([&](cs::Continuation &c) {
        auto &s = *c.native.wizards;
        const auto wp = c.world.creatures[0].ai.position;
        const m::Cell landCell{wp.x + 2, wp.y, std::min(c.world.dimensions.z - 1, wp.z + 1)};
        auto &ef = s.effects.at(0);
        ef = {};
        ef.generation = 1u;
        ef.active = true;
        ef.spell = 38u;
        ef.placement.active = true;
        ef.placement.type = 23u;
        ef.placement.position = {unsigned(landCell.x), unsigned(landCell.y), unsigned(landCell.z)};
        ef.placement.units = {unsigned(landCell.x * 32 + 16),
                              unsigned(landCell.y * 32 + 16),
                              unsigned(landCell.z * 16 + 4)};
        ef.placement.parameters[0] = tileKind;
        cs::NativeExtendedEffect ex{};
        ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
        ex.resolved = true;
        ex.source = UINT32_MAX;
        ex.target = UINT32_MAX;
        ex.owner = 0u;
        ex.origin = landCell;
        ex.aim = landCell;
        ex.radius = 0x17u;
        ex.strength = landCell.z * 16 + 4; // fineZ
        ex.appliedCount = 1u;              // gravityArmed
        ex.pulseCounter = 8u;              // fallSpeed
        ex.hopsRemaining = 0u;
        ex.pulseInterval = 1u;
        ex.remainingTicks = 120u;
        ef.extended = std::move(ex);
      });
      for (int t = 0; t < 12; ++t)
        live.step();
      const auto &ef = live.continuation().native.wizards->effects.at(0);
      if (expectMorph) {
        require(ef.active && ef.placement.type == 85u && ef.extended &&
                    ef.extended->hopsRemaining == 85u &&
                    ef.extended->remainingTicks >= 999990u,
                "0x0049a105: ET 23 with field_f8!=0 && flags_b0&8 must morph in-place to ET 85");
      } else {
        require(!ef.active,
                "0x0049a105: ET 23 without rubble animation flags must free slot on landing");
      }
    };
    runLanding(rubbleTileKind, true);
    runLanding(plainTileKind, false);
  }

  // 3. Exact Chaos.exe 0x00467eed / 0x00498f30 / 0x00498dfd / 0x0049276e:
  //    ITEM_60 Tangle Seed spawns ET 56 (hopsRemaining=3, pulseCounter=100) +
  //    ET 40 glow (remainingTicks=100), sprouts after 100 ticks (pre-decrement),
  //    and allocates a real 1200-tick ET 49 (0x31) slot holder.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {35u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7203u);
    require(encounter::giveInventoryItem(live, prof, 0u, 60u, false), "give Tangle Seed 60");
    require(encounter::activateInventoryArtifact(live, prof, 0u, 0u), "activate Tangle Seed 60");
    bool sawEt56 = false;
    bool sawEt40 = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      if (ef.spell == 35u &&
          ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
        require(ef.extended->hopsRemaining == 3u && ef.extended->pulseCounter == 100u,
                "0x00467eed: Tangle Seed ET 56 must start with hopsRemaining=3 and pulseCounter=100");
        sawEt56 = true;
      } else if (ef.placement.type == 0x28u && ef.spell == 35u) {
        require(ef.extended->remainingTicks == 100u,
                "0x00498dfd: Tangle Seed ET 40 glow must live for full 100-tick fuse");
        sawEt40 = true;
      }
    }
    require(sawEt56 && sawEt40, "Tangle Seed must spawn both ET 56 and ET 40");
    for (int t = 0; t < 102; ++t)
      live.step();
    bool sawEt49 = false;
    for (const auto &ef : live.continuation().native.wizards->effects) {
      if (ef.active && ef.placement.type == 49u && ef.extended &&
          ef.extended->hopsRemaining == 49u && ef.extended->remainingTicks >= 1190u) {
        sawEt49 = true;
        break;
      }
    }
    require(sawEt49, "0x0049276e: sprouted Tangle Vine must allocate real 1200-tick ET 49 slot");
  }

  // 4. Exact Chaos.exe 0x00468700 (ET 88 26-tick wizard pickup slot holder) &
  //    0x00499a1a (ET 77 Cure tracks target creature's finePosition each tick).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {10u, 1}}, {41u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7204u);
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      // Place a ground collectible (Fruit 2) directly on wizard 0's tile.
      cs::NativeWorldObject obj{};
      obj.active = true;
      obj.id = 999u;
      obj.objectType = 2u;
      obj.owner = -1;
      obj.position = wp;
      c.native.worldObjects.push_back(obj);
      // Wound ally slot 2 slightly so SPELL_41 Cure spawns ET 77 cleanly.
      c.world.creatures[2].ai.health = std::max(1u, c.world.creatures[2].ai.maximumHealth / 2u);
    });
    live.step();
    const auto &c1 = live.continuation();
    bool sawEt88 = false;
    for (const auto &ef : c1.native.wizards->effects) {
      if (ef.active && ef.placement.type == 0x58u && ef.extended &&
          ef.extended->hopsRemaining == 0x58u &&
          ef.extended->remainingTicks >= 24u && ef.extended->remainingTicks <= 26u) {
        sawEt88 = true;
        break;
      }
    }
    require(sawEt88, "0x00468700: direct wizard pickup must allocate 26-tick ET 88 slot holder");

    live.command(makeActorCast(live, 0u, 41u, 2u));
    bool sawTrackedCure = false;
    int et77Ticks = 0;
    for (int t = 0; t < 30 && !sawTrackedCure; ++t) {
      live.step();
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && !ef.extended && ef.spell == 41u && ef.cure.type == 77u) {
          if (++et77Ticks < 2)
            break;
          const auto &cCur = live.continuation();
          const auto &ally = cCur.world.creatures[2];
          const int maxFz = std::max(0, cCur.world.dimensions.z * 16 - 1);
          const int expZ = std::clamp(
              ally.finePosition.z + int(std::max(1u, ally.height)) * 16, 0, maxFz);
          require(std::abs(ef.cure.position.z - expZ) <= 16 &&
                      (ef.cure.position.x != 0 || ef.cure.position.y != 0),
                  "0x00499a1a: ET 77 Cure must track target creature finePosition");
          sawTrackedCure = true;
          break;
        }
      }
    }
    require(sawTrackedCure, "0x00499a1a: expected active ET 77 Cure tracking target");
  }
}

void testFuzzFrontier721To740Parity(const std::filesystem::path &install) {
  // 1. Disenchant (SPELL_69) under originalRules: clears Ghost invisibility (+0x8c
  //    specialVision) on species 13 (Wraith) while preserving Death Portal status8cd.
  {
    auto prof = makeTestProfile(install, {1u, 13u}, {{13u, 1}}, {69u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7401u);
    live.mutate([&](cs::Continuation &c) {
      const auto wp = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {wp.x + 2, wp.y, wp.z});
      c.world.creatures[2].specialVision = 1u;
      c.maintenance[2].status8cd = 20u;
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0u, 69u, 2u));
    for (int t = 0; t < 18; ++t)
      live.step();
    const auto &c = live.continuation();
    require(c.world.creatures[2].specialVision == 0u,
            "s721-740: Disenchant under originalRules must clear Wraith/Ghost specialVision (+0x8c)");
    require(c.maintenance[2].status8cd > 0,
            "s721-740: Disenchant under originalRules must preserve Death Portal status8cd");
  }

  // 2. ET 3 ricochet fiadd-before-truncation (0x0048f066..0x0048f0b9):
  //    when t * refl.vx is negative and fractional, adding prevOpenSub.x in
  //    floating point before truncation differs by -1 from adding after trunc.
  {
    const auto wallSolid = [](std::int32_t x, std::int32_t, std::int32_t) { return x >= 104; };
    const auto r = game::pe32ComputeRicochetTrajectory(
        /*prevOpenSub=*/{100, 100, 64},
        /*hitSub=*/{104, 101, 64},
        /*segmentOriginSub=*/{90, 97, 64},
        /*segmentTargetSub=*/{119, 107, 64},
        /*mapWidthTiles=*/32, /*mapHeightTiles=*/32, /*mapDepthTiles=*/16,
        wallSolid, /*restitution=*/0.85f);
    require(r.reflected && r.reflectedVx < 0.0f,
            "0x0048f066: expected wall ricochet with negative reflectedVx");
    // Exact fiadd-before-truncation: trunc(100.0 + reflectedVx) differs by -1 from
    // 100 + trunc(reflectedVx) whenever reflectedVx is negative and fractional.
    const std::int32_t fiaddBeforeTrunc =
        static_cast<std::int32_t>(std::trunc(100.0 + double(r.reflectedVx)));
    const std::int32_t postTrunc =
        100 + static_cast<std::int32_t>(std::trunc(double(r.reflectedVx)));
    require(fiaddBeforeTrunc != postTrunc && r.nextTargetSub.x == fiaddBeforeTrunc,
            "0x0048f066: ricochet target must match fiadd-before-truncation");
  }

  // 3. Levitate expiry (status819 1 -> 0): invokes Combat::endLevitate and transitions
  //    an airborne ground creature directly into falling (behavior == 16).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 0}, {10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7403u);
    live.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, prof.native);
      auto &cr = c.world.creatures[2];
      const auto p = cr.ai.position;
      const m::Cell airCell{p.x, p.y, std::min(c.world.dimensions.z - 2, p.z + 3)};
      geom.reserve(cr, cr.ai.position, false);
      cr.ai.position = airCell;
      cr.ai.home = cr.destination = airCell;
      cr.finePosition = {airCell.x * 32, airCell.y * 32, airCell.z * 16};
      cr.flag104 = 1u;
      cr.ai.flying = 1u;
      geom.reserve(cr, airCell, true);
      c.maintenance[2].status819 = 1u;
    });
    live.step();
    const auto &cr = live.continuation().world.creatures[2];
    const std::string levMsg =
        "s721-740: Levitate status819 1->0 expiry must end levitate and start fall (beh=" +
        std::to_string(cr.ai.behavior) + " s819=" +
        std::to_string(live.continuation().maintenance[2].status819) +
        " f104=" + std::to_string(cr.flag104) +
        " fly=" + std::to_string(cr.ai.flying) + ")";
    require(live.continuation().maintenance[2].status819 == 0u &&
                cr.flag104 == 0u && cr.ai.behavior == 16u,
            levMsg.c_str());
  }

  // 4. teardownOwnerTotemEffects skips in-flight castDelivery while tearing down planted totems.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {69u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7404u);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      const auto wp = c.world.creatures[1].ai.position;
      // Slot 0: planted totem belonging to owner 1.
      auto &t = s.effects.at(0);
      t = {};
      t.generation = 1u;
      t.active = true;
      t.spell = 69u;
      cs::NativeExtendedEffect tex{};
      tex.kind = cs::NativeExtendedEffectKind::totem;
      tex.owner = 1u;
      tex.source = 1u;
      tex.aim = {wp.x + 1, wp.y, wp.z};
      tex.remainingTicks = 200u;
      t.extended = std::move(tex);
      // Slot 1: in-flight castDelivery (ET 6) for owner 1.
      auto &d = s.effects.at(1);
      d = {};
      d.generation = 1u;
      d.active = true;
      d.spell = 69u;
      d.placement.active = true;
      d.placement.initialized = true;
      d.placement.position = {unsigned(wp.x), unsigned(wp.y), unsigned(wp.z)};
      d.placement.units = {unsigned(wp.x * 32 + 16), unsigned(wp.y * 32 + 16),
                           unsigned(wp.z * 16 + 8)};
      d.placement.cell =
          (unsigned(wp.z) * unsigned(c.world.dimensions.y) + unsigned(wp.y)) *
              unsigned(c.world.dimensions.x) +
          unsigned(wp.x);
      cs::NativeExtendedEffect dex{};
      dex.kind = cs::NativeExtendedEffectKind::castDelivery;
      dex.owner = 1u;
      dex.source = 1u;
      dex.origin = wp;
      dex.aim = {wp.x + 3, wp.y, wp.z};
      dex.remainingTicks = 40u;
      dex.pulseInterval = 40u;
      d.extended = std::move(dex);
      // Trigger owner 1 totem teardown (0x00490260): must tear down planted totem
      // in slot 0 while leaving in-flight castDelivery (ET 6) in slot 1 untouched.
      const unsigned torn = encounter::teardownOwnerTotemEffects(c, prof, 1u);
      require(torn == 1u,
              "s721-740: teardownOwnerTotemEffects must count only planted totems, not castDelivery");
    });
    const auto &s = *live.continuation().native.wizards;
    require(!s.effects[0].active,
            "s721-740: planted totem must be torn down when owner wizard dies");
    require(s.effects[1].active && s.effects[1].extended &&
                s.effects[1].extended->kind == cs::NativeExtendedEffectKind::castDelivery,
            "s721-740: in-flight castDelivery (ET 6) must survive owner totem teardown");
  }

  // 5. Gooey Blob 1875-slot pool-full eviction (0x0049ce4e + 0x00497e4a):
  //    2x2 root morphs to 13-tick ET 27 shrink, and upon root completion re-morphs
  //    its 2x2 sibling slots into fresh 13-tick ET 27 shrink holders.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {33u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7405u);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      const auto wp = c.world.creatures[0].ai.position;
      const m::Cell c0{wp.x + 2, wp.y, wp.z};
      const m::Cell c1{wp.x + 3, wp.y, wp.z};
      auto &root = s.effects.at(0);
      root = {};
      root.generation = 1u;
      root.active = true;
      root.spell = 33u;
      cs::NativeExtendedEffect rex{};
      rex.kind = cs::NativeExtendedEffectKind::persistentZone;
      rex.owner = 0u;
      rex.source = 0u;
      rex.aim = c0;
      rex.remainingTicks = 1u;
      rex.hopsRemaining = 27u;
      rex.pulseInterval = 10u;
      rex.pulseCounter = 5u;
      rex.trailCells = {c0, c1};
      root.extended = std::move(rex);
      auto &sib = s.effects.at(1);
      sib = {};
      sib.generation = 1u;
      sib.active = true;
      sib.spell = 33u;
      cs::NativeExtendedEffect sex{};
      sex.kind = cs::NativeExtendedEffectKind::persistentZone;
      sex.owner = 0u;
      sex.source = 0u;
      sex.aim = c1;
      sex.remainingTicks = 120u;
      sex.hopsRemaining = 26u;
      sex.pulseInterval = 10u;
      sex.pulseCounter = 5u;
      sex.trailCells = {c1};
      sib.extended = std::move(sex);
    });
    live.step();
    const auto &s = *live.continuation().native.wizards;
    require(!s.effects[0].active, "0x00497e4a: expiring 2x2 ET 27 root must deactivate");
    require(s.effects[1].active && s.effects[1].extended &&
                s.effects[1].extended->hopsRemaining == 27u &&
                s.effects[1].extended->remainingTicks == 12u,
            "0x00497e4a: completed 2x2 ET 27 root must re-morph live sibling into 13-tick ET 27");
  }

  // 6. Fire cluster fireTileMeta overflow (> 63 tiles), ET 88 OBJECT_35 30-tick pickup,
  //    Sloth ET 81 12-tick tail + ET 19 trails, and NativeCreatureGeometry::terrainPassable.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {58u, 68u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7406u);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      // 6a. Verify NativeCreatureGeometry::terrainPassable ignores creature occupancy.
      cs::NativeCreatureGeometry geom(c, prof.native);
      const auto &wiz = c.world.creatures[0];
      require(geom.terrainPassable(wiz, wiz.ai.position),
              "0x00414940: terrainPassable must return true for passable cell occupied by a creature");

      // 6b. Fire cluster > 63 tiles via fireTileMeta overflow without clobbering parameters[63].
      auto &fe = s.effects.at(0);
      fe = {};
      fe.generation = 1u;
      fe.active = true;
      fe.spell = 58u;
      fe.placement.parameters[63] = 0x12345u;
      cs::NativeExtendedEffect fex{};
      fex.kind = cs::NativeExtendedEffectKind::persistentZone;
      fex.hopsRemaining = 64u;
      fex.damage = 50;
      fex.remainingTicks = 600u;
      fex.appliedCount = 16u;
      const auto wp = wiz.ai.position;
      for (unsigned i = 0u; i < 68u; ++i)
        fex.trailCells.push_back({(wp.x + int(i % 16u)) % c.world.dimensions.x, wp.y, wp.z});
      fe.extended = std::move(fex);
      for (unsigned i = 0u; i < 68u; ++i)
        encounter::spell_detail::setFireTileMetaAt(fe, i, ((i + 1u) << 22u) | (200u << 11u) | 1u);
      require(fe.placement.parameters[63] == 0x12345u &&
                  fe.extended->fireTileMeta.size() == 5u &&
                  encounter::spell_detail::fireTileMetaAt(fe, 67u) ==
                      ((68u << 22u) | (200u << 11u) | 1u),
              "s721: fireTileMeta overflow must store tiles >= 63 without touching parameters[63]");
      fe.active = false;
      fe.extended.reset();

      // 6c. OBJECT_35 (30-tick Effects6.ani seq 120) direct wizard pickup allocates 30-tick ET 88.
      cs::NativeWorldObject obj35{};
      obj35.active = true;
      obj35.id = 1035u;
      obj35.objectType = 35u;
      obj35.category = cs::NativeWorldObjectKind::talisman;
      obj35.owner = -1;
      obj35.position = wiz.ai.position;
      c.native.worldObjects.push_back(obj35);

      // 6d. Sloth ET 81 at pulseCounter==0 spawns 12/13-tick ET 81 tail + ET 79 + ET 19 trail.
      auto &sl = s.effects.at(2);
      sl = {};
      sl.generation = 1u;
      sl.active = true;
      sl.spell = 68u;
      sl.placement.parameters[encounter::spell_detail::kPe32FireClusterOrdParam] = 5u;
      cs::NativeExtendedEffect slex{};
      slex.kind = cs::NativeExtendedEffectKind::persistentZone;
      slex.owner = 0u;
      slex.source = 0u;
      slex.origin = wiz.ai.position;
      slex.aim = {wiz.ai.position.x + 2, wiz.ai.position.y, wiz.ai.position.z};
      slex.remainingTicks = 200u;
      slex.pulseCounter = 0u;
      slex.appliedCount = 0u;
      sl.extended = std::move(slex);
    });
    // Tick 1: ET 81 allocates ET 79 into slot 0 and converts slot 2 into 12-tick ET 81 tail.
    // Tick 2: ET 79 takes its first flight step and spawns ET 19 (ANI_89) trail.
    live.step();
    live.step();
    const auto &s = *live.continuation().native.wizards;
    bool sawEt88_30 = false;
    bool sawEt81Tail = false;
    bool sawEt19Trail = false;
    for (const auto &ef : s.effects) {
      if (!ef.active || !ef.extended)
        continue;
      if (ef.placement.type == 0x58u &&
          ef.extended->remainingTicks >= 29u && ef.extended->remainingTicks <= 30u)
        sawEt88_30 = true;
      if (ef.placement.type == 81u && ef.spell == 68u &&
          ef.extended->remainingTicks >= 11u && ef.extended->remainingTicks <= 13u)
        sawEt81Tail = true;
      if (ef.placement.type == 19u && ef.spell == 68u &&
          ef.extended->remainingTicks >= 4u && ef.extended->remainingTicks <= 7u)
        sawEt19Trail = true;
    }
    require(sawEt88_30, "0x00495bf0: OBJECT_35 wizard pickup must allocate 30-tick ET 88");
    require(sawEt81Tail, "0x00499be9: Sloth ET 81 must retain 12-tick tail slot holder");
    require(sawEt19Trail, "0x00499ae0: Sloth ET 79 flight must spawn ET 19 (ANI_89) trail slot");
  }
}

void testFuzzFrontier741To760Parity(const std::filesystem::path &install) {
  // 1. CREATURE_0 (Wizard) and loaded species populate headerWords (+0x00..+0x3b)
  //    for negative-cursor reverse walk samples (realm_battle_mps_terrain.cpp / species.cpp).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {35u, 43u, 58u, 71u});
    require(prof.native.types[0].hasHeaderWords,
            "s741-760: CREATURE_0 wizard type must populate hasHeaderWords");
    require(prof.native.types[10].hasHeaderWords,
            "s741-760: loaded species must populate hasHeaderWords");
  }

  // 2. Pool-full CastSpell eviction commits s.fireTileCullTicks without throwing
  //    (wizards.cpp) and SPELL_38 Holy Water/Bury ET 45 uses exact 12-tick ANI_51 lease.
  {
    auto prof = makeTestProfile(install, {1u, 11u}, {{11u, 1}}, {38u, 58u, 71u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7601u);
    ensureWizardReady(live, 0u);
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      const auto wp = c.world.creatures[0].ai.position;
      // Plant a synthetic 1875-slot pool pressure via a blast lease + active Fire cluster.
      auto &fe = s.effects.at(0);
      fe = {};
      fe.generation = 1u;
      fe.active = true;
      fe.spell = 58u;
      cs::NativeExtendedEffect fex{};
      fex.kind = cs::NativeExtendedEffectKind::persistentZone;
      fex.owner = 0u;
      fex.source = 0u;
      fex.aim = {wp.x + 2, wp.y, wp.z};
      fex.origin = fex.aim;
      fex.hopsRemaining = 64u;
      fex.appliedCount = 17u;
      fex.remainingTicks = 600u;
      fex.trailCells = {fex.aim};
      fe.extended = std::move(fex);
      encounter::spell_detail::setFireTileMetaAt(fe, 0u, (1u << 22u) | (50u << 11u) | 1u);
      cs::NativeWizardState::Pe32BlastPoolLease lease{};
      lease.startTick = c.native.tick;
      lease.admitted = 1875u;
      lease.expireHistogram[31] = 1875u;
      s.blastPoolLeases.push_back(lease);
    });
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource.at(0);
    // CastSpell must NOT throw when 1875-slot pool is full; eviction state must commit.
    live.command(makeGroundCast(live, 0u, 71u, {live.continuation().world.creatures[0].ai.position.x + 2,
                                                live.continuation().world.creatures[0].ai.position.y,
                                                live.continuation().world.creatures[0].ai.position.z}));
    const auto &sAfter = *live.continuation().native.wizards;
    require(sAfter.admission.resource.at(0) == manaBefore,
            "s758: pool-full CastSpell rejection must refund/skip mana deduction");
    require(!sAfter.fireTileCullTicks.empty(),
            "s758: pool-full CastSpell rejection must commit fireTileCullTicks instead of throwing");

    // Holy Water (object 18) schedules 12-tick ET 45 ANI_51 leases (Effects5.ani seq 8 = 12 frames).
    auto liveHw = encounter::createLive(prof, 7602u);
    liveHw.mutate([&](cs::Continuation &c) {
      auto &inv = c.world.creatures[0].inventory[0];
      inv = {};
      inv.available = 1u;
      inv.kind = 18u;
      inv.count = 1u;
      inv.magnitude = 100u;
      c.world.creatures[0].inventoryCount = 1u;
    });
    require(encounter::activateInventoryArtifact(liveHw, prof, 0u, 0u),
            "s758: Holy Water activation must succeed");
    bool sawRing0Lease12 = false;
    for (const auto &l : liveHw.continuation().native.wizards->blastPoolLeases) {
      if (l.expireHistogram[13] > 0u) {
        sawRing0Lease12 = true;
        break;
      }
    }
    require(sawRing0Lease12,
            "s758: SPELL_38 Holy Water ring-0 ET 45 must free at delta +13 (12-tick ANI_51)");
  }

  // 3. Levitate stun-exit reactivation (0x00520c70) & lethal airborne DeactivateLevitate
  //    preserving a.ai.flying (+0x108) while clearing status819/block723/block722/flag104 (0x0051f7c0).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{1u, 0}, {10u, 1}}, {43u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7603u);
    live.mutateWithCommands([&](cs::Continuation &c, m::OwnedCreatureCommands &commands) {
      auto &actor = c.world.creatures.at(2);
      auto &mt = c.maintenance.at(2);
      auto &exec = c.execution.at(2);
      actor.ai.flying = 1u;
      actor.flag104 = 1u;
      actor.block723 = 1u;
      exec.block722 = 1u;
      mt.status819 = 80u;
      auto fx = encounter::consequences(prof)(c);
      fx.bindCommands(commands);
      fx.damage(actor, int(actor.ai.health) + 50, 1, 1u);
    });
    const auto &cDead = live.continuation();
    const auto &dead = cDead.world.creatures.at(2);
    require(dead.ai.health == 0u, "s757: lethal damage must kill levitating creature");
    require(cDead.maintenance.at(2).status819 == 0u && dead.block723 == 0u &&
                cDead.execution.at(2).block722 == 0u && dead.flag104 == 0u,
            "s757: 0x0051f7c0->0x00520e70 must clear status819, block723, block722, and non-flyer flag104");
    require(dead.ai.flying != 0u,
            "s757: 0x00520e70 must preserve a.ai.flying (+0x108) for airborne falling death");
  }

  // 4. Per-actor pendingTeleports (ColorEffect 9) tick inside Creature::Maintain
  //    immediately after maintainCreature (0x0050a3af -> 0x0050a440), so the actor
  //    relocates during Phase 12 rather than Phase 15.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{1u, 0}, {10u, 1}}, {});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7604u);
    m::Cell origPos{};
    m::Cell dst{};
    bool foundDst = false;
    live.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, prof.native);
      const auto &a = c.world.creatures.at(2);
      origPos = a.ai.position;
      for (int dx = 2; dx <= 6 && !foundDst; ++dx) {
        for (int dy = -2; dy <= 2 && !foundDst; ++dy) {
          const m::Cell q{(origPos.x + dx + c.world.dimensions.x) % c.world.dimensions.x,
                          (origPos.y + dy + c.world.dimensions.y) % c.world.dimensions.y,
                          origPos.z};
          if (geom.legal(a, q) && geom.ground(a, q)) {
            dst = q;
            foundDst = true;
          }
        }
      }
      require(foundDst, "s746: expected valid walkable teleport destination");
      cs::NativeWizardState::Pe32PendingTeleport pt{};
      pt.actor = 2u;
      pt.destination = dst;
      pt.remainingTicks = 1u;
      c.native.wizards->pendingTeleports.push_back(pt);
    });
    live.step();
    const auto &cAfter = live.continuation();
    require(cAfter.native.wizards->pendingTeleports.empty(),
            "s746: pendingTeleport must execute on tick remainingTicks reaches 0");
    require(!(cAfter.world.creatures.at(2).ai.position == origPos) &&
                cAfter.world.creatures.at(2).ai.position == dst,
            "s746: actor must relocate to teleport destination during Creature::Maintain");
  }

  // 5. Disenchant (SPELL_43): calls EndLevitate (0x00520e70) when status819 > 0, and
  //    under originalRules tests each ET 45 ring independently with no cross-ring visited skip.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{1u, 1}, {10u, 1}}, {43u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7605u);
    m::Cell disAim{};
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      auto &foe = c.world.creatures.at(2);
      const int midZ = std::min(dims.z - 1, foe.ai.position.z + int(std::max(1u, foe.height) >> 1));
      disAim = {foe.ai.position.x, foe.ai.position.y, midZ};
      // Clear air corridor around disAim so BlastWave propagates cleanly to ring 1 (dx=+2).
      for (int dx = -2; dx <= 3; ++dx) {
        const int cx = (disAim.x + dx + dims.x) % dims.x;
        const std::size_t idx =
            (std::size_t(disAim.z) * std::size_t(dims.y) + std::size_t(disAim.y)) *
                std::size_t(dims.x) +
            std::size_t(cx);
        c.native.cells[idx].kind = 0u;
        c.native.cells[idx].flags &= ~0x4000u;
      }
      foe.ai.flying = 1u;
      foe.flag104 = 1u;
      c.maintenance.at(2).status819 = 80u;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.generation = 1u;
      ef.active = true;
      ef.spell = 43u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.owner = 0u;
      ex.source = 0u;
      ex.origin = wp;
      ex.aim = disAim;
      ex.radius = 9u;
      ex.damage = 250;
      ex.appliedCount = 0u;
      ex.remainingTicks = 12u;
      ef.extended = std::move(ex);
    });
    live.step();
    require(live.continuation().maintenance.at(2).status819 == 0u,
            "s743: SPELL_43 Disenchant (0x0048bc4f) must expire Levitate (status819)");
    // Move foe into ring-1 cell (dx=+1 -> distance_metric(1,0,0)=2 -> ringIdx=1) on
    // the next tick and verify Disenchant strips a fresh buff & rolls 0x0048ba9c again.
    std::uint32_t rngBefore = 0u;
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      auto &foe = c.world.creatures.at(2);
      foe.ai.position.x = (disAim.x + 1) % dims.x;
      foe.ai.position.y = disAim.y;
      foe.ai.position.z = std::max(0, disAim.z - int(std::max(1u, foe.height) >> 1));
      c.maintenance.at(2).status778 = 80u;
      rngBefore = c.native.random.left;
    });
    live.step();
    require(live.continuation().native.random.left != rngBefore &&
                live.continuation().maintenance.at(2).status778 == 0u,
            "s743: moving creature entering later Disenchant ET 45 ring must roll 0x0048ba9c and strip buffs again");
  }

  // 6. SPELL_35 Tangle Vine (0x00492360..0x004923be): normal cast uses caster's LIVE
  //    position at heightStep == 1 rather than stale cast-time origin.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {35u});
    prof.initial.native.wizards->economy.originalRules = true;
    std::uint16_t walkableFullKind = 0u;
    for (std::size_t k = 1u; k < prof.native.terrain.size(); ++k) {
      if (prof.native.terrain[k].classification_94 == 16 &&
          (prof.native.terrain[k].flags_b0 & 8u) != 0u) {
        walkableFullKind = std::uint16_t(k);
        break;
      }
    }
    require(walkableFullKind != 0u, "s743: expected walkable full-height tile");
    auto live = encounter::createLive(prof, 7606u);
    const m::Cell staleOrigin{8, 8, 1};
    const m::Cell liveWiz{9, 9, 1};
    const m::Cell aim{9, 10, 1};
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      // Flat walkable platform at z=0, clear air at z=1..2 around aim=[9,10,1].
      for (int cy = 6; cy <= 14; ++cy) {
        for (int cx = 6; cx <= 14; ++cx) {
          c.native.cells[(std::size_t(0) * std::size_t(dims.y) + std::size_t(cy)) *
                             std::size_t(dims.x) +
                         std::size_t(cx)]
              .kind = walkableFullKind;
          for (int cz = 1; cz <= std::min(dims.z - 1, 2); ++cz) {
            const std::size_t idx =
                (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
                    std::size_t(dims.x) +
                std::size_t(cx);
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].flags &= ~0x4000u;
          }
        }
      }
      // Wizard moved to [9,9,1] (directly North of aim=[9,10,1] -> perpendicular wings
      // must grow West/East along y=10), while stale cast-time origin is [8,8,1] (diagonal).
      c.world.creatures.at(0).ai.position = liveWiz;
      c.world.creatures.at(0).ai.home = liveWiz;
      c.world.creatures.at(0).destination = liveWiz;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.generation = 1u;
      ef.active = true;
      ef.spell = 35u;
      ef.placement.parameters[54] = 0u; // Normal cast (not Tangle Seed flags==4)
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.owner = 0u;
      ex.source = 0u;
      ex.origin = staleOrigin; // Stale cast-time origin (diagonal from aim)
      ex.aim = aim;
      ex.damage = 0; // Root pillar (wingDir = -1)
      ex.strength = 5;
      ex.hopsRemaining = 3u;
      ex.appliedCount = 1u; // Ready for heightStep == 1 split
      ex.pulseInterval = 1u;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 40u;
      ef.extended = std::move(ex);
    });
    live.step();
    const auto &s = *live.continuation().native.wizards;
    bool sawHorizontalWing = false;
    bool sawDiagonalWing = false;
    for (const auto &ef : s.effects) {
      if (!ef.active || ef.spell != 35u || !ef.extended || ef.extended->damage <= 0)
        continue;
      if (ef.extended->aim.y == aim.y && ef.extended->aim.x != aim.x)
        sawHorizontalWing = true;
      if (ef.extended->aim.y != aim.y && ef.extended->aim.x != aim.x)
        sawDiagonalWing = true;
    }
    require(sawHorizontalWing && !sawDiagonalWing,
            "s743: SPELL_35 heightStep==1 split (0x00492360) must use live caster position, not stale origin");
  }

  // 7. SPELL_71 Fireball max-range termination (result == 4, 0x00497655..0x0049766f):
  //    destroys silently without emitting sound 1013 or morphing into ET 13 smoke.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {71u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 7607u);
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      // Clear a horizontal corridor so Fireball flies freely until exceeding max range.
      for (int dx = 0; dx < dims.x; ++dx) {
        const std::size_t idx =
            (std::size_t(wp.z) * std::size_t(dims.y) + std::size_t(wp.y)) *
                std::size_t(dims.x) +
            std::size_t((wp.x + dx) % dims.x);
        c.native.cells[idx].kind = 0u;
        c.native.cells[idx].flags &= ~0x4000u;
      }
      // Move enemy out of the corridor.
      placeActorAt(c, prof, 2u, {wp.x, (wp.y + 10) % dims.y, wp.z});
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.generation = 1u;
      ef.active = true;
      ef.spell = 71u;
      std::array<std::uint32_t, 63> in{};
      in[0] = unsigned(wp.x * 32 + 16);
      in[1] = unsigned(wp.y * 32 + 16);
      in[2] = unsigned(wp.z * 16 + 8);
      in[3] = unsigned(((wp.x + 12) % dims.x) * 32 + 16);
      in[4] = in[1];
      in[5] = in[2];
      in[6] = 0u;
      in[7] = 0xffffffffu;
      in[8] = 71u;
      in[9] = 32u;
      in[20] = 64u; // Short range limit: 64 + 32 = 96 fine -> exceeds within 4 ticks
      encounter::initializeType3Projectile(c, in, ef.placement, ef.movement.movement);
      ef.placement.type = 2u;
      ef.movement.candidate = mnm::reconstruction::NoCreature;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
      ex.owner = 0u;
      ex.source = 0u;
      ex.origin = wp;
      ex.aim = {(wp.x + 12) % dims.x, wp.y, wp.z};
      ex.damage = 30;
      ex.remainingTicks = 60u;
      ef.extended = std::move(ex);
    });
    const std::size_t cuesBefore = encounter::simulationCues(live.continuation()).size();
    for (int t = 0; t < 10; ++t)
      live.step();
    const auto &cAfter = live.continuation();
    bool sawExplodeSound = false;
    const auto &allCues = encounter::simulationCues(cAfter);
    for (std::size_t ci = cuesBefore; ci < allCues.size(); ++ci) {
      const auto &cue = allCues[ci];
      if (cue.kind == encounter::SimulationCueKind::effectCue &&
          cue.spellOrCueId == game::kPe32SoundBlastExplode) {
        sawExplodeSound = true;
        break;
      }
    }
    bool sawEt13 = false;
    for (const auto &ef : cAfter.native.wizards->effects) {
      if (ef.active && ef.placement.type == 13u) {
        sawEt13 = true;
        break;
      }
    }
    require(!sawExplodeSound && !sawEt13,
            "rm_s801: SPELL_71 max-range fizzle (result==4, 0x00497655) must not emit sound 1013 or ET 13 smoke");
  }
}

void testRealMission37RegionParityFixes(const std::filesystem::path &install) {
  // 1. SPELL_71 Fireball single-cell terrain blast damage on terrain impact
  //    (Chaos.exe 0x0048b191 -> 0x0048ecf0 -> 0x004eb040, rm_s802 Celtic R3).
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {71u});
    prof.initial.native.wizards->economy.originalRules = true;
    // Find a destructible solid terrain kind (classification94 == 0x10, low blastResistance).
    unsigned destKind = 0u;
    for (unsigned k = 1u; k < prof.native.terrain.size(); ++k) {
      const auto rec = game::pe32DecodeBlastTerrainRecord(&prof.native.terrain[k]);
      if (rec.classification94 == 0x10 && rec.blastResistance < 20u &&
          rec.destroyedMorphKind != k) {
        destKind = k;
        break;
      }
    }
    require(destKind != 0u,
            "rm_s802: expected a low-resistance destructible solid terrain kind");
    auto live = encounter::createLive(prof, 8021u);
    ensureWizardReady(live, 0u);
    m::Cell blockCell{};
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      const auto wp = c.world.creatures[0].ai.position;
      blockCell = {(wp.x + 2) % dims.x, wp.y, wp.z};
      cs::NativeCreatureGeometry geom(c, prof.native);
      for (int dx = 1; dx <= 4; ++dx) {
        const std::size_t idx =
            (std::size_t(wp.z) * std::size_t(dims.y) + std::size_t(wp.y)) *
                std::size_t(dims.x) +
            std::size_t((wp.x + dx) % dims.x);
        c.native.cells[idx].kind = (dx == 2) ? static_cast<std::uint16_t>(destKind) : 0u;
        c.native.cells[idx].occupant = 0xffffu;
        if (dx == 2)
          c.native.cells[idx].flags |= 0x4000u;
        else
          c.native.cells[idx].flags &= ~0x4000u;
        ++c.native.cellEpoch;
        geom.syncEditedCell(idx);
      }
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.generation = 1u;
      ef.active = true;
      ef.spell = 71u;
      std::array<std::uint32_t, 63> in{};
      in[0] = unsigned(wp.x * 32 + 16);
      in[1] = unsigned(wp.y * 32 + 16);
      in[2] = unsigned(wp.z * 16 + 8);
      in[3] = unsigned(((wp.x + 4) % dims.x) * 32 + 16);
      in[4] = in[1];
      in[5] = in[2];
      in[6] = 0u;
      in[7] = 0xffffffffu;
      in[8] = 71u;
      in[9] = 32u;
      in[20] = 256u;
      encounter::initializeType3Projectile(c, in, ef.placement, ef.movement.movement);
      ef.placement.type = 2u;
      ef.movement.candidate = mnm::reconstruction::NoCreature;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
      ex.owner = 0u;
      ex.source = 0u;
      ex.origin = wp;
      ex.aim = {(wp.x + 4) % dims.x, wp.y, wp.z};
      ex.damage = 30;
      ex.remainingTicks = 60u;
      ef.extended = std::move(ex);
    });
    bool destroyed = false;
    for (int t = 0; t < 15 && !destroyed; ++t) {
      live.step();
      const auto &c = live.continuation();
      const auto dims = c.world.dimensions;
      const std::size_t idx =
          (std::size_t(blockCell.z) * std::size_t(dims.y) + std::size_t(blockCell.y)) *
              std::size_t(dims.x) +
          std::size_t(blockCell.x);
      if (c.native.cells[idx].kind != destKind)
        destroyed = true;
    }
    require(destroyed,
            "rm_s802: SPELL_71 Fireball terrain impact must invoke single-cell 0x004eb040 terrain damage");
  }

  // 2. SPELL_44 Earthbind ET 74 dead-target silent destroy (Chaos.exe 0x00499a4a..0x00499bcf,
  //    rm_s823 Greek R3): if target dies during ET 74 warmup, destroy immediately with zero
  //    mana refund and zero 1011 spell-fail cue.
  {
    auto prof = makeTestProfile(install, {1u, 10u}, {{10u, 1}}, {44u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 8231u);
    ensureWizardReady(live, 0u);
    unsigned manaBefore = 0u;
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      manaBefore = s.admission.resource.at(0);
      auto &ef = s.effects.at(0);
      ef = {};
      ef.generation = 1u;
      ef.active = true;
      ef.spell = 44u;
      ef.placement.active = true;
      ef.placement.type = 74u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::targetedBuff;
      ex.owner = 0u;
      ex.source = 0u;
      ex.target = 1u;
      ex.aim = c.world.creatures.at(1).ai.position;
      ex.origin = c.world.creatures.at(0).ai.position;
      ex.hopsRemaining = 0x4au;
      ex.pulseCounter = 5u;
      ex.remainingTicks = 20u;
      ex.resolved = false;
      ef.extended = std::move(ex);
      // Kill target before ET 74 finishes warmup.
      c.world.creatures.at(1).ai.health = 0u;
    });
    live.step();
    const auto &cAfter = live.continuation();
    require(!cAfter.native.wizards->effects.at(0).active,
            "rm_s823: ET 74 Earthbind must destroy itself on tick target is dead (0x00499a4a)");
    require(cAfter.native.wizards->admission.resource.at(0) == manaBefore,
            "rm_s823: ET 74 Earthbind dead-target abort must not refund mana");
    bool sawFail1011 = false;
    for (const auto &cue : encounter::simulationCues(cAfter)) {
      if (cue.spellOrCueId == game::kPe32SoundSpellFail)
        sawFail1011 = true;
    }
    require(!sawFail1011,
            "rm_s823: ET 74 Earthbind dead-target abort must not emit sound 1011");
  }

  // 3. SPELL_35 Tangle Vine ET 6 impact on 2x2 creature hitbox uses curCell, not hitCell
  //    (Chaos.exe 0x0048e56f..0x0048e5be, rm_s821 Celtic R7).
  {
    auto prof = makeTestProfile(install, {1u, 21u}, {{21u, 1}}, {35u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 8211u);
    ensureWizardReady(live, 0u);
    m::Cell expectedCurCell{};
    m::Cell creatureBaseCell{};
    live.mutate([&](cs::Continuation &c) {
      auto &s = *c.native.wizards;
      const auto &foe = c.world.creatures.at(2);
      require(foe.height >= 2u,
              "rm_s821: expected multi-voxel creature (species 21) at slot 2");
      creatureBaseCell = foe.ai.position;
      // Place ET 6 orb inside the creature's upper (z+1) hitbox voxel moving
      // directly through its hitbox so curCell != creatureBaseCell.
      expectedCurCell = {creatureBaseCell.x, creatureBaseCell.y,
                         std::min(c.world.dimensions.z - 1, creatureBaseCell.z + 1)};
      auto &ef = s.effects.at(0);
      ef = {};
      ef.generation = 1u;
      ef.active = true;
      ef.spell = 35u;
      ef.placement.active = true;
      ef.placement.initialized = true;
      ef.placement.type = 6u;
      ef.placement.position = {unsigned(expectedCurCell.x), unsigned(expectedCurCell.y),
                               unsigned(expectedCurCell.z)};
      ef.placement.units = {unsigned(expectedCurCell.x * 32 + 8),
                            unsigned(expectedCurCell.y * 32 + 16),
                            unsigned(expectedCurCell.z * 16 + 8)};
      ef.placement.cell =
          (unsigned(expectedCurCell.z) * unsigned(c.world.dimensions.y) +
           unsigned(expectedCurCell.y)) *
              unsigned(c.world.dimensions.x) +
          unsigned(expectedCurCell.x);
      ef.placement.parameters[0] = static_cast<std::uint32_t>(ef.placement.units[0]);
      ef.placement.parameters[1] = static_cast<std::uint32_t>(ef.placement.units[1]);
      ef.placement.parameters[2] = static_cast<std::uint32_t>(ef.placement.units[2]);
      ef.placement.parameters[3] = 8u; // vx (+8 sub-units/tick horizontally inside curCell)
      ef.placement.parameters[4] = 0u; // vy
      ef.placement.parameters[5] = 0u; // vz
      ef.placement.parameters[6] = 0u;
      ef.placement.parameters[7] = 1u; // live ballistic orb armed
      ef.placement.parameters[8] = static_cast<std::uint32_t>(expectedCurCell.x);
      ef.placement.parameters[9] = static_cast<std::uint32_t>(expectedCurCell.y);
      ef.placement.parameters[10] = static_cast<std::uint32_t>(expectedCurCell.z);
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::castDelivery;
      ex.owner = 0u;
      ex.source = 0u;
      ex.target = UINT32_MAX;
      ex.origin = c.world.creatures.at(0).ai.position;
      ex.aim = expectedCurCell;
      ex.remainingTicks = 40u;
      ef.extended = std::move(ex);
    });
    live.step();
    const auto &cAfter = live.continuation();
    bool sawVineCueAtCur = false;
    bool sawVineCueAtBase = false;
    for (const auto &cue : encounter::simulationCues(cAfter)) {
      if (cue.spellOrCueId == game::kPe32SoundTangleVine) {
        if (cue.position == expectedCurCell)
          sawVineCueAtCur = true;
        if (cue.position == creatureBaseCell)
          sawVineCueAtBase = true;
      }
    }
    require(sawVineCueAtCur && !sawVineCueAtBase,
            "rm_s821: SPELL_35 ET 6 hitbox impact must land at curCell instead of snapping to creatureBaseCell");
  }
}

void testNativeToWineSavStressParityFixes(const std::filesystem::path &install) {
  // 1. sav_seed_9118 (0x0048cd9b..0x0048cdce): SPELL_86 Illusion copies Blood Lust (+0x94),
  //    Iron Skin (+0x90), Haste (+0x778), and Invisibility (+0x8c) from source target to clone.
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 0}, {10u, 1}}, {86u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 911801);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      c.world.creatures[3].ai.active = false;
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {w0.x + 2, w0.y, w0.z});
      c.world.creatures[2].ai.visible[0] = 30;
      c.maintenance[2].timer94 = 320u;     // Blood Lust (+0x94)
      c.world.creatures[2].ai.bloodLust = true;
      c.execution[2].mitigation90 = 540u;  // Iron Skin (+0x90)
      c.maintenance[2].status778 = 410u;   // Haste (+0x778)
      c.world.creatures[2].specialVision = 260u; // Invisibility (+0x8c)
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 86, 2));
    bool foundIllusionWithBuffs = false;
    for (int t = 0; t < 45; ++t) {
      live.step();
      const auto &c = live.continuation();
      for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
        const auto &a = c.world.creatures[s];
        if (s != 2u && a.ai.active && a.ai.health > 0u && a.block7c == 1u) {
          require(c.maintenance[s].timer94 > 250u && a.ai.bloodLust,
                  "SPELL_86 Illusion must copy Blood Lust (+0x94) from target");
          require(c.execution[s].mitigation90 > 450u,
                  "SPELL_86 Illusion must copy Iron Skin (+0x90) from target");
          require(c.maintenance[s].status778 > 350u,
                  "SPELL_86 Illusion must copy Haste (+0x778) from target");
          require(a.specialVision > 200u,
                  "SPELL_86 Illusion must copy Invisibility (+0x8c) from target");
          foundIllusionWithBuffs = true;
          break;
        }
      }
      if (foundIllusionWithBuffs)
        break;
    }
    require(foundIllusionWithBuffs,
            "sav_seed_9118: SPELL_86 Illusion clone must spawn with copied 4-buff timers");
  }

  // 2. sav_seed_9125 (0x004eacc0): pe32Direction8FromDelta(0, 0) must return North (0),
  //    never South (4) via IEEE-754 atan2(+0.0, -0.0) == +PI, so same-tile Sloth cone
  //    points North and slows creatures north of the caster.
  {
    require(game::pe32Direction8FromDelta(0, 0) == 0u,
            "sav_seed_9125: pe32Direction8FromDelta(0, 0) must return 0 (North)");
    const auto cone = game::pe32ComputeSlothConeSetup(
        {10, 71, 4}, {10, 71, 4}, {64, 128, 16}, true);
    require(cone.direction == 0u && cone.forwardDir.x == 0 && cone.forwardDir.y == -1,
            "sav_seed_9125: same-tile Sloth cone must face North (0, -1)");
    const auto hit = game::pe32EvaluateSlothConeTarget(
        cone.origin, cone.forwardDir, {8, 67, 4}, {64, 128, 16}, 500, 500, true);
    require(hit.affected && hit.newStatus77c == 500u,
            "sav_seed_9125: North-facing Sloth cone must slow targets north of origin");
  }

  // 3. sav_seed_9122 (0x0057b710): SPELL_79 Lucifer's Farewell under originalRules
  //    admits ground-fallback cast when target creature is absent/dead, deducting mana.
  {
    auto prof = makeTestProfile(install, {10u}, {{10u, 1}}, {79u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 912201);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      c.world.creatures[2].ai.active = false;
    });
    ensureWizardReady(live, 0);
    const unsigned manaBefore = live.continuation().native.wizards->admission.resource.at(0);
    const auto w0 = live.continuation().world.creatures[0].ai.position;
    live.command(makeGroundCast(live, 0, 79, {w0.x + 1, w0.y, w0.z}));
    live.step();
    const unsigned manaAfter = live.continuation().native.wizards->admission.resource.at(0);
    require(manaAfter < manaBefore,
            "sav_seed_9122: SPELL_79 ground-fallback cast must be admitted and deduct mana");
  }

  // 4. sav_seed_9119 (0x0049cdb0 + CColorEffect 9): SPELL_55 Teleport in wiz.effects[0]
  //    is a virtual ColorEffect slot (zero PE32 EffectManager occupancy), so a Guardian
  //    Totem in wiz.effects[1] spawns its ET 46 bolt with 1-tick delay (flightTicks=2).
  {
    auto prof = makeTestProfile(install, {4u}, {{4u, 1}}, {55u, 70u});
    prof.initial.native.wizards->economy.originalRules = true;
    auto live = encounter::createLive(prof, 911901);
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[1].ai.active = false;
      const auto w0 = c.world.creatures[0].ai.position;
      placeActorAt(c, prof, 2u, {w0.x + 3, w0.y, w0.z});
      c.world.creatures[2].ai.visible[0] = 30;
      auto &wiz = *c.native.wizards;
      if (wiz.effects.size() < 4u)
        wiz.effects.resize(4u);
      // Slot 0: virtual Teleport ColorEffect placeholder (SPELL_55).
      auto &e0 = wiz.effects[0];
      e0 = {};
      e0.active = true;
      e0.generation = 1u;
      e0.spell = 55u;
      cs::NativeExtendedEffect ex0{};
      ex0.kind = cs::NativeExtendedEffectKind::targetedBuff;
      ex0.source = 0u;
      ex0.owner = 0u;
      ex0.origin = w0;
      ex0.aim = w0;
      ex0.remainingTicks = 10u;
      e0.extended = std::move(ex0);
      // Slot 1: active Guardian Totem (SPELL_70) ready to fire on next tick.
      auto &e1 = wiz.effects[1];
      e1 = {};
      e1.active = true;
      e1.generation = 1u;
      e1.spell = 70u;
      cs::NativeExtendedEffect ex1{};
      ex1.kind = cs::NativeExtendedEffectKind::totem;
      ex1.source = 0u;
      ex1.owner = 0u;
      ex1.origin = w0;
      ex1.aim = {w0.x + 1, w0.y, w0.z};
      ex1.radius = 12u;
      ex1.damage = 24;
      ex1.pulseInterval = 1u;
      ex1.pulseCounter = 0u;
      ex1.remainingTicks = 200u;
      e1.extended = std::move(ex1);
    });
    const unsigned hpBefore = live.continuation().world.creatures[2].ai.health;
    live.step(); // tick 1: totem fires ET 46 into slot 2 with flightTicks=2 (delayed like slot 0 < 1)
    require(live.continuation().world.creatures[2].ai.health == hpBefore,
            "sav_seed_9119: Guardian bolt with SPELL_55 in lower slot must not strike on spawn tick");
    live.step(); // tick 2: bolt impacts on next tick!
    require(live.continuation().world.creatures[2].ai.health < hpBefore,
            "sav_seed_9119: Guardian bolt with SPELL_55 in lower slot must strike on next tick");
  }
}

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: pure-native-spell-artifact-parity-test <install-root>");
  const std::filesystem::path install(argv[1]);
  auto run = [&](const char *name, auto fn) {
    try {
      fn(install);
    } catch (const std::exception &e) {
      throw std::runtime_error(std::string("[") + name + "] " + e.what());
    }
  };
  run("SPELL_90", testSpell90CreatureExplode);
  run("SPELL_79", testSpell79LucifersFarewell);
  run("SPELL_46_vs_65", testSpell46GorgonVsPestilence);
  run("SPELL_78", testSpell78ScythianBow);
  run("SPELL_52", testSpell52RaiseDeadCorpses);
  run("ArtifactBuffs", testArtifactBuffSyncAndImmunities);
  run("MultiCharge", testMultiChargeInventoryAndActivation);
  run("ChestsScrolls", testLockedChestsKeysAndScrolls);
  run("ProviderAndSpellMatrix", testProviderAndSpellMatrix);
  run("CorpseLifecycleParity", testCorpseLifecycleParity);
  run("ArtifactPickupFloatEatTeleport", testArtifactPickupFloatEatTeleport);
  run("PortalSnapAndAiLoadoutParity", testPortalSnapAndAiLoadoutParity);
  run("GroupAEffectSubHandlersParity", testGroupAEffectSubHandlersParity);
  run("SectionCGameplayParity", testSectionCGameplayParity);
  run("Group3CreatureCombatStatusTerrainParity", testGroup3CreatureCombatStatusTerrainParity);
  run("Group2SpellAndHazardParity", testGroup2SpellAndHazardParity);
  run("ArtifactDropAndPedestalParity", testArtifactDropAndPedestalParity);
  run("Group1SpellsAndWorldEffectsParity", testGroup1SpellsAndWorldEffectsParity);
  run("Priority1ForcedMoveAndWaterlineParity", testPriority1ForcedMoveAndWaterlineParity);
  run("Slice1ATotemOfLifePoisonCureParity", testSlice1ATotemOfLifePoisonCureParity);
  run("ZeroHitArtifactDispatchesAndConversion", testZeroHitArtifactDispatchesAndConversion);
  run("ZeroHitTotemsHazardsLureAndScythianArc", testZeroHitTotemsHazardsLureAndScythianArc);
  run("Stage1DeferredLiveEncounterWiring", testStage1DeferredLiveEncounterWiring);
  run("Stage2GuardGaps1k2kParity", testStage2GuardGaps1k2kParity);
  run("BatchACombatAndCleanupParity", testBatchACombatAndCleanupParity);
  run("Stage2GuardGaps1k2kWaveAParity", testStage2GuardGaps1k2kWaveAParity);
  run("Stage3GuardGaps512bStatusArtParity", testStage3GuardGaps512bStatusArtParity);
  run("BatchBSpellsTotemsTerrainParity", testBatchBSpellsTotemsTerrainParity);
  run("Stage2GuardGaps1k2kWaveCParity", testStage2GuardGaps1k2kWaveCParity);
  run("Wave1GuardGaps512bArtifactsSpawnsParity", testWave1GuardGaps512bArtifactsSpawnsParity);
  run("BatchDSpellsArtifactsTerrainParity", testBatchDSpellsArtifactsTerrainParity);
  run("Final26GuardGapsParity", testFinal26GuardGapsParity);
  run("HighValueLiveTailsParity", testHighValueLiveTailsParity);
  run("CastAdmissibilityAndCombatTailsParity", testCastAdmissibilityAndCombatTailsParity);
  run("Batches123LiveParity", testBatches123LiveParity);
  run("CombatAiAndPlacementBatchParity", testCombatAiAndPlacementBatchParity);
  run("ResumableStandSearchAndPlanCommitParity", testResumableStandSearchAndPlanCommitParity);
  run("FinalSimParityTails", testFinalSimParityTails);
  run("FuzzExpansionPe32Parity", testFuzzExpansionPe32Parity);
  run("GameplayFeatureGapsBatch", testGameplayFeatureGapsBatch);
  run("FuzzFrontierPe32Parity", testFuzzFrontierPe32Parity);
  run("FuzzPhase1And2Pe32Parity", testFuzzPhase1And2Pe32Parity);
  run("DiffPickupAllyPe32Parity", testDiffPickupAllyPe32Parity);
  run("AuditHardeningParity", testAuditHardeningParity);
  run("ArtifactUseLiveWineSweepParity", testArtifactUseLiveWineSweepParity);
  run("EvtTrapsDiplomacyPe32Parity", testEvtTrapsDiplomacyPe32Parity);
  run("TerrainWaterFlyingPe32Parity", testTerrainWaterFlyingPe32Parity);
  run("CreatureNavMeleePe32Parity", testCreatureNavMeleePe32Parity);
  run("SpellsTotemsSummonsPe32Parity", testSpellsTotemsSummonsPe32Parity);
  run("BossProgressionXpPe32Parity", testBossProgressionXpPe32Parity);
  run("BossProgressionPe32Parity", testBossProgressionPe32Parity);
  run("FuzzFrontier627To642Parity", testFuzzFrontier627To642Parity);
  run("SavContinueFuzzParity", testSavContinueFuzzParity);
  run("AiDuelsParityFixes", testAiDuelsParityFixes);
  run("AudioEffectSuitesParityFixes", testAudioEffectSuitesParityFixes);
  run("FuzzFrontier643To660Parity", testFuzzFrontier643To660Parity);
  run("AudioEffectSuitesPart2ParityFixes", testAudioEffectSuitesPart2ParityFixes);
  run("CoreMotifsAllChannelParityFixes", testCoreMotifsAllChannelParityFixes);
  run("SummoningStatueGroundPickupParity", testSummoningStatueGroundPickupParity);
  run("AllDifficultyOriginalRulesAiParity", testAllDifficultyOriginalRulesAiParity);
  run("SavContinueAllDifficultyParity", testSavContinueAllDifficultyParity);
  run("Dim2ThirtySevenRegionParityFixes", testDim2ThirtySevenRegionParityFixes);
  run("FuzzFrontier661To680Parity", testFuzzFrontier661To680Parity);
  run("GreekEarlyAiDriftParityFixes", testGreekEarlyAiDriftParityFixes);
  run("Cmd1ChaosReloadParity", testCmd1ChaosReloadParity);
  run("FuzzFrontier681To700Parity", testFuzzFrontier681To700Parity);
  run("VisualParityTop3AiFixes", testVisualParityTop3AiFixes);
  run("FuzzFrontier701To720Parity", testFuzzFrontier701To720Parity);
  run("FuzzFrontier721To740Parity", testFuzzFrontier721To740Parity);
  run("FuzzFrontier741To760Parity", testFuzzFrontier741To760Parity);
  run("RealMission37RegionParityFixes", testRealMission37RegionParityFixes);
  run("NativeToWineSavStressParityFixes", testNativeToWineSavStressParityFixes);
  std::cout << "pure-native-spell-artifact-parity-test: all 72 parity suites passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "pure-native-spell-artifact-parity-test FAIL: " << e.what() << "\n";
  return 1;
}
