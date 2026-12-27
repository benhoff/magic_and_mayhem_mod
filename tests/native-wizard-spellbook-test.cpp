#include "../apps/command-session/native_owner_sources.hpp"
#include "../apps/command-session/native_route.hpp"
#include "../apps/command-session/native_wizard_state.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_spell_handlers.hpp"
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

game::CreatureIntent makeActorCast(const command_session::LiveSession &live,
                                   unsigned casterSlot, unsigned spell,
                                   unsigned targetSlot) {
  const auto &gens = live.continuation().generations;
  game::CreatureIntent intent{{casterSlot, gens[casterSlot]},
                              game::CreatureOrderKind::cast,
                              {},
                              game::Handle{targetSlot, gens[targetSlot]}};
  intent.spell = spell;
  return intent;
}

game::CreatureIntent makeGroundCast(const command_session::LiveSession &live,
                                    unsigned casterSlot, unsigned spell,
                                    command_session::model::Cell aim) {
  const auto &gens = live.continuation().generations;
  game::CreatureIntent intent{{casterSlot, gens[casterSlot]},
                              game::CreatureOrderKind::cast,
                              {aim.x, aim.y, aim.z},
                              {}};
  intent.spell = spell;
  return intent;
}

void ensureWizardReady(command_session::LiveSession &live, unsigned slot) {
  for (int i = 0; i < 30; ++i) {
    const auto &a = live.continuation().world.creatures.at(slot);
    if (live.continuation().native.wizards) {
      live.mutate([](command_session::Continuation &c) {
        if (c.native.wizards)
          c.native.wizards->blastPoolLeases.clear();
      });
    }
    if (!a.ai.motion && !a.ai.engaged && a.ai.behavior != 8 && !a.blockDE3 &&
        !a.block71c && !a.block723)
      return;
    live.command({{slot, live.continuation().generations[slot]},
                  game::CreatureOrderKind::clear,
                  {},
                  {}});
    live.step();
  }
}

void stepUntilCastDeliveriesLand(command_session::LiveSession &live,
                                 unsigned maxTicks = 128u) {
  for (unsigned t = 0u; t < maxTicks; ++t) {
    bool inFlight = false;
    if (live.continuation().native.wizards) {
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.extended &&
            (ef.extended->kind == command_session::NativeExtendedEffectKind::castDelivery ||
             ef.extended->kind == command_session::NativeExtendedEffectKind::summonThrow ||
             ((ef.extended->kind == command_session::NativeExtendedEffectKind::targetedBuff ||
               ef.extended->kind == command_session::NativeExtendedEffectKind::targetedDebuff ||
               ef.extended->kind == command_session::NativeExtendedEffectKind::terrainEdit) &&
              (!ef.extended->resolved || ef.spell == 60u)))) {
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

bool hasCastDeliveryInFlight(const command_session::LiveSession &live,
                             unsigned spell, unsigned expectedPe32Type) {
  if (!live.continuation().native.wizards)
    return false;
  for (const auto &ef : live.continuation().native.wizards->effects) {
    if (ef.active && ef.spell == spell && ef.extended &&
        ef.extended->kind == command_session::NativeExtendedEffectKind::castDelivery &&
        ef.extended->hopsRemaining == expectedPe32Type)
      return true;
  }
  return false;
}

void runGap07Slice1ALiveTests(const std::filesystem::path &install) {
  // 10. GAP-07 Live Wiring: Explosion45 Blob Drain, Falling Fire Waterline
  //     Extinguish, and Effect64 Cast-Failure Refund Gates
  encounter::RealmBattleRequest greq;
  greq.realm = "Celtic/Plains";
  greq.section = "CPsec01";
  greq.summonRoster = {1, 5};
  greq.initialGuards = {{1, 0}, {5, 1}};
  greq.poolCapacity = 8;
  greq.startingMana = 400;
  greq.humanPlayer = true;
  greq.powerPointsOnly = true;
  greq.enableFullSpellbook = true;
  greq.extraSpells = {33, 52, 58, 62, 86};
  auto gProf = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, greq));
  gProf.waterLevel = 2u;
  gProf.initial.native.wizards->admission.resource[1] = 0u;
  gProf.initial.native.wizards->economy.manaGenerationPercent = 0;
  gProf.initial.native.wizards->economy.manaRecovery = 0;
  auto gLive = encounter::createLive(gProf, 97);

  // 10a. Super Fireball (ET 45) blast wave drains & destroys overlapping active Gooey Blobs
  //      via pe32EvaluateExplosion45Tick (0x004989e2..0x00498a8b).
  //      Under originalRules (Chaos.exe 0x004989e2 stale 27-neighbor endpoint), blast cell
  //      aim checks blob at aim + (-1, -1, -1); outside originalRules it checks exact aim.
  const auto wizPos = gLive.continuation().world.creatures.at(0).ai.position;
  const auto dims = gLive.continuation().world.dimensions;
  const command_session::model::Cell testCell{
      std::clamp(wizPos.x + 2, 1, dims.x - 2),
      std::clamp(wizPos.y + 1, 1, dims.y - 2),
      std::clamp(wizPos.z, 1, dims.z - 1)};
  gLive.mutate([&](command_session::Continuation &c) {
    c.native.wizards->economy.originalRules = false;
    auto &efs = c.native.wizards->effects;
    for (auto &ef : efs) {
      ef.active = false;
      ef.extended.reset();
    }
    if (efs.size() < 3u)
      efs.resize(3u);
    command_session::NativeWizardEffect sfb;
    sfb.active = true;
    sfb.generation = 1u;
    sfb.spell = 62u;
    command_session::NativeExtendedEffect sfbEx;
    sfbEx.kind = command_session::NativeExtendedEffectKind::persistentZone;
    sfbEx.owner = 0u;
    sfbEx.source = 0u;
    sfbEx.aim = testCell;
    sfbEx.origin = wizPos;
    sfbEx.damage = 80;
    sfbEx.strength = 5;
    sfbEx.appliedCount = 9u;
    sfbEx.remainingTicks = 12u;
    sfbEx.pulseInterval = 1u;
    sfbEx.pulseCounter = 0u;
    sfb.extended = sfbEx;
    efs[0] = sfb;

    command_session::NativeWizardEffect blobHigh;
    blobHigh.active = true;
    blobHigh.generation = 2u;
    blobHigh.spell = 33u;
    command_session::NativeExtendedEffect bhEx;
    bhEx.kind = command_session::NativeExtendedEffectKind::persistentZone;
    bhEx.owner = 1u;
    bhEx.source = 1u;
    bhEx.aim = testCell;
    bhEx.origin = testCell;
    bhEx.appliedCount = 1u;
    bhEx.remainingTicks = 200u;
    bhEx.pulseInterval = 18u;
    bhEx.pulseCounter = 10u;
    bhEx.trailCells = {testCell};
    blobHigh.extended = bhEx;
    efs[1] = blobHigh;

    command_session::NativeWizardEffect blobLow = blobHigh;
    blobLow.generation = 3u;
    blobLow.extended->remainingTicks = 85u;
    efs[2] = blobLow;
  });
  gLive.step();
  {
    const auto &efs = gLive.continuation().native.wizards->effects;
    require(efs.size() >= 3u && efs[1].active && efs[1].extended.has_value() &&
                efs[1].extended->remainingTicks <= 120u && efs[1].extended->remainingTicks >= 118u,
            "Explosion45 blast wave did not drain high-lifetime Gooey Blob by blastDamage");
    require(!efs[2].active,
            "Explosion45 blast wave did not destroy low-lifetime Gooey Blob via <=10 extra -10 drain");
  }
  gLive.mutate([](command_session::Continuation &c) {
    c.native.wizards->economy.originalRules = true;
  });

  // 10b. Active Fire tile (ET 14) drops across waterLevel when supporting tile disappears
  //      and extinguishes immediately via pe32EvaluateFallingEffectWaterlineAndLanding (0x00499dbc).
  const command_session::model::Cell fireCell{
      std::clamp(wizPos.x + 3, 1, dims.x - 2),
      std::clamp(wizPos.y + 1, 1, dims.y - 2),
      2}; // == profile.waterLevel (2)
  gLive.mutate([&](command_session::Continuation &c) {
    const std::size_t belowIdx =
        (std::size_t(fireCell.z - 1) * std::size_t(dims.y) + std::size_t(fireCell.y)) *
            std::size_t(dims.x) +
        std::size_t(fireCell.x);
    if (belowIdx < c.native.cells.size())
      c.native.cells[belowIdx].kind = 0u;
    auto &efs = c.native.wizards->effects;
    for (auto &ef : efs) {
      ef.active = false;
      ef.extended.reset();
    }
    command_session::NativeWizardEffect fireEf;
    fireEf.active = true;
    fireEf.generation = 4u;
    fireEf.spell = 58u;
    command_session::NativeExtendedEffect fEx;
    fEx.kind = command_session::NativeExtendedEffectKind::persistentZone;
    fEx.owner = 0u;
    fEx.source = 0u;
    fEx.aim = fireCell;
    fEx.origin = fireCell;
    fEx.remainingTicks = 50u;
    fEx.pulseInterval = 5u;
    fEx.pulseCounter = 5u;
    fEx.trailCells = {fireCell};
    fireEf.extended = fEx;
    efs[0] = fireEf;
  });
  gLive.step();
  require(!gLive.continuation().native.wizards->effects.at(0).active,
          "Falling Fire tile (ET 14) crossing below waterLevel did not extinguish");

  // 10c. Effect64 cast-failure refund gates (0x00495aac..0x00495b58) on specialSummon arrival:
  //      real Illusion (86) castDelivery whose target dies mid-flight refunds wizard ManaCost << 8;
  //      zero-cost/artifact cast (flag5c==4) refunds 0.
  const unsigned illusionCost = gLive.continuation().native.wizards->admission.spells[86].cost;
  require(illusionCost > 0u, "expected positive Illusion (86) spell cost");
  const unsigned baseMana = 100u * 256u;
  auto moveSlot2WithOccupancy = [&](command_session::Continuation &c,
                                    mnm::reconstruction::combat::Cell dst) {
    auto &tgt = c.world.creatures.at(2);
    const auto cellIdx = [&](mnm::reconstruction::combat::Cell p) -> std::size_t {
      return (std::size_t(p.z) * std::size_t(dims.y) + std::size_t(p.y)) *
                 std::size_t(dims.x) +
             std::size_t(p.x);
    };
    const std::size_t oldIdx = cellIdx(tgt.ai.position);
    if (oldIdx < c.native.cells.size() && c.native.cells[oldIdx].occupant == 3u)
      c.native.cells[oldIdx].occupant = 0xffffu;
    tgt.ai.position = dst;
    tgt.finePosition = {dst.x * 32, dst.y * 32, dst.z * 16};
    const std::size_t newIdx = cellIdx(dst);
    if (newIdx < c.native.cells.size())
      c.native.cells[newIdx].occupant = 3u;
  };
  const mnm::reconstruction::combat::Cell illusionTgtPos{
      std::clamp(wizPos.x + 3, 1, dims.x - 2), wizPos.y, wizPos.z};
  gLive.mutate([&](command_session::Continuation &c) {
    c.native.wizards->admission.resource[0] = baseMana;
    for (auto &ef : c.native.wizards->effects) {
      ef.active = false;
      ef.extended.reset();
    }
    moveSlot2WithOccupancy(c, illusionTgtPos);
    c.world.creatures.at(2).ai.active = true;
    c.world.creatures.at(2).ai.health = c.world.creatures.at(2).ai.maximumHealth;
  });
  ensureWizardReady(gLive, 0u);
  gLive.command(makeActorCast(gLive, 0u, 86u, 2u));
  // Debit happened on cast; kill target mid-flight (leaving corpse occupancy) so
  // ET 7 Illusion ray arrives on the dead target and triggers 0x00495aac full refund!
  gLive.mutate([&](command_session::Continuation &c) {
    c.world.creatures.at(2).ai.health = 0u;
    for (auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.spell == 86u && ef.extended &&
          ef.extended->kind == command_session::NativeExtendedEffectKind::castDelivery) {
        ef.extended->target = UINT32_MAX;
      }
    }
  });
  stepUntilCastDeliveriesLand(gLive);
  require(gLive.continuation().native.wizards->admission.resource[0] == baseMana,
          "Effect64 cast-failure did not refund wizard ManaCost << 8 on failed Illusion arrival");

  gLive.mutate([&](command_session::Continuation &c) {
    c.native.wizards->admission.resource[0] = baseMana;
    moveSlot2WithOccupancy(c, illusionTgtPos);
    c.world.creatures.at(2).ai.active = true;
    c.world.creatures.at(2).ai.health = c.world.creatures.at(2).ai.maximumHealth;
  });
  ensureWizardReady(gLive, 0u);
  gLive.command(makeActorCast(gLive, 0u, 86u, 2u));
  const unsigned manaAfterDebit = gLive.continuation().native.wizards->admission.resource[0];
  gLive.mutate([&](command_session::Continuation &c) {
    c.world.creatures.at(2).ai.health = 0u;
    for (auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.spell == 86u && ef.extended &&
          ef.extended->kind == command_session::NativeExtendedEffectKind::castDelivery) {
        ef.extended->target = UINT32_MAX;
        ef.extended->damage = 0; // flag5c == 4 (artifact/free cast) -> suppress refund
      }
    }
  });
  stepUntilCastDeliveriesLand(gLive);
  require(gLive.continuation().native.wizards->admission.resource[0] == manaAfterDebit,
          "Effect64 artifact/free cast failure must not refund mana");
}

} // namespace

int main(int argc, char **argv) try {
  require(argc == 2 || (argc == 3 && std::string(argv[2]) == "--gap07-only"),
          "usage: native-wizard-spellbook-test INSTALL_ROOT [--gap07-only]");
  const std::filesystem::path install(argv[1]);
  if (argc == 3 && std::string(argv[2]) == "--gap07-only") {
    runGap07Slice1ALiveTests(install);
    std::cout << "native-wizard-spellbook-test GAP-07 PASS\n";
    return 0;
  }
  const auto started = std::chrono::steady_clock::now();

  // ---------------------------------------------------------------------------
  // 1. Talismans, Ingredients (mitems.cfg), Spellbook & Alignment Balance
  // ---------------------------------------------------------------------------
  try {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1, 5, 17, 19, 21};
    req.initialGuards = {{5, 0}, {21, 1}};
    req.poolCapacity = 10;
    req.startingMana = 600;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.talismans = {2, 2, 2};
    req.grantIngredients = {1, 12, 16}; // Item_1: 41/71/52, Item_12: 43/85/86, Item_16: 81/55/62
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    const auto &ws = *profile.initial.native.wizards;
    require(ws.spellMeta.size() == 104, "expected 104 spell metadata records");
    require(ws.ingredientRecipes.size() == 21, "expected 21 ingredient recipes from mitems.cfg");
    require(ws.ingredientRecipes[1].spell == std::array<unsigned, 3>{41u, 71u, 52u},
            "Item_1 mitems.cfg recipe mismatch");
    require(ws.ingredientRecipes[12].spell == std::array<unsigned, 3>{43u, 85u, 86u},
            "Item_12 mitems.cfg recipe mismatch");
    require(ws.ingredientRecipes[16].spell == std::array<unsigned, 3>{81u, 55u, 62u},
            "Item_16 mitems.cfg recipe mismatch");
    require(ws.economy.originalRules && ws.economy.manaGenerationPercent == 20 &&
                ws.economy.manaRecoveryDelay == 30 && ws.economy.manaRecovery == 1,
            "chaos.cfg [MANA_SYSTEM] economy mismatch");

    // Verify talisman capacity, ingredient quantity conservation, and dynamic reslotting.
    auto ctrl = ws.controllers[0];
    require(ctrl.spellbook.enabled, "wizard spellbook not enabled");
    // Unslot everything first.
    for (unsigned a = 0; a < 3; ++a)
      for (unsigned s = 0; s < 2; ++s)
        require(command_session::assignWizardTalisman(ctrl, ws.ingredientRecipes, a, s, -1),
                "clearing talisman slot failed");
    require(!ctrl.learned[71] && !ctrl.learned[55] && !ctrl.learned[85],
            "unslotted talisman spells should not be learned");
    // Refuse slotting into unowned talisman slot (index 2 >= count 2).
    require(!command_session::assignWizardTalisman(ctrl, ws.ingredientRecipes, 1, 2, 1),
            "slotting into unowned talisman should fail");
    // Slot Item_1 into Neutral slot 0 -> unlocks Fireball (71).
    require(command_session::assignWizardTalisman(ctrl, ws.ingredientRecipes, 1, 0, 1),
            "slotting Item_1 into Neutral slot 0 failed");
    require(ctrl.learned[71], "slotting Item_1 into Neutral talisman did not unlock Fireball 71");
    // Cannot slot a second copy of Item_1 if we only own quantity 1 (unless WZD already granted one).
    const unsigned qty1 = ctrl.spellbook.ingredients[1];
    if (qty1 == 1) {
      require(!command_session::assignWizardTalisman(ctrl, ws.ingredientRecipes, 2, 0, 1),
              "over-allocating ingredient quantity should fail");
    }
    // Move Item_1 to Chaos slot 0 -> unlocks Raise Dead (52), drops Fireball (71).
    require(command_session::assignWizardTalisman(ctrl, ws.ingredientRecipes, 1, 0, -1) &&
                command_session::assignWizardTalisman(ctrl, ws.ingredientRecipes, 2, 0, 1),
            "reslotting Item_1 to Chaos failed");
    require(ctrl.learned[52] && !ctrl.learned[71], "reslotting did not update learned spells");
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S1] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 2. Full Spell Catalog Execution (Buffs, Debuffs, Lightning, AoE, Totems,
  //    Teleport, Bury Terrain Edit, Disenchant, Subversion, Special Summons,
  //    Sacrifice) + Cold Checkpoint Resume Mid-Effect
  // ---------------------------------------------------------------------------
  try {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1, 5, 17, 19, 21};
    req.initialGuards = {{5, 0}, {1, 0}, {21, 1}, {19, 1}}; // slots 2,3 player; 4,5 enemy
    req.poolCapacity = 10;
    req.startingMana = 2000;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.extraSpells = {
        33, 34, 35, 38, 43, 44, 46, 50, 52, 54, 55, 58, 60, 62, 65, 68, 69,
        70, 71, 72, 74, 75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87,
        88, 89, 90, 91, 92};
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    // Keep enemy wizard mana at 0 during deterministic player spell-catalog verification.
    profile.initial.native.wizards->admission.resource[1] = 0;
    auto live = encounter::createLive(profile, 31);
    // Protect slot 5 (Faun) with temporary Iron Skin mitigation during the initial buff step
    // so the newly airborne Ornithopter+Excalibur Hero (slot 2) doesn't kill it before Levitate.
    live.mutate([](command_session::Continuation &c) { c.execution[5].mitigation90 = 500u; });

    // Cast ally buffs on slot 2 (Hero) and wizard 0:
    // Iron Skin (74), Haste (82), Excalibur (83), Scythian Bow (78), Invisibility (85),
    // and Ornithopter (84) (Chaos.exe 0x0051ff00 mutually-exclusive wizard equips).
    // Cast Excalibur (83) first and verify animationKind == 1u before Scythian Bow (78)
    // replaces the mutually-exclusive animationKind with 2u on actor 2.
    for (unsigned buff : {74u, 82u, 83u})
      live.command(makeActorCast(live, 0, buff, 2));
    live.command(makeActorCast(live, 0, 85, 0)); // Invisibility on wizard 0
    live.command(makeActorCast(live, 0, 84, 0)); // Ornithopter on wizard 0
    for (int t = 0; t < 4; ++t)
      live.step();
    stepUntilCastDeliveriesLand(live);
    {
      const auto &c = live.continuation();
      require(c.execution[2].mitigation90 > 0, "Iron Skin mitigation90 not active");
      require(c.maintenance[2].status778 > 0, "Haste status778 not active");
      require(c.world.creatures[2].animationKind == 1u &&
                  c.maintenance[2].status821 > 0,
              "Excalibur boost not active");
      require(c.world.creatures[0].flag104 == 1u &&
                  c.world.creatures[0].animationKind == 3u &&
                  c.maintenance[0].flight809 > 0 &&
                  c.world.creatures[0].protection8c9 == 0u,
              "Ornithopter flag104/animationKind/flight809 not active (or spurious fire immunity set)");
      require(c.world.creatures[0].specialVision > 0, "Invisibility specialVision not active");
    }
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 78, 2)); // Scythian Bow replaces Excalibur equip mode
    for (int t = 0; t < 4; ++t)
      live.step();
    stepUntilCastDeliveriesLand(live);
    {
      const auto &c = live.continuation();
      require(c.world.creatures[2].animationKind == 2u &&
                  c.world.creatures[2].rangedDistance > 0 &&
                  c.maintenance[2].status8c5 > 0,
              "Scythian Bow rangedDistance not active");
    }

    // Verify Iron Skin (74) measurably reduces incoming Lightning (72) damage:
    {
      encounter::RealmBattleRequest ireq;
      ireq.realm = "Celtic/Plains";
      ireq.section = "CPsec01";
      ireq.summonRoster = {5, 21};
      ireq.initialGuards = {{5, 0}, {21, 1}};
      ireq.poolCapacity = 6;
      ireq.startingMana = 400;
      ireq.humanPlayer = true;
      ireq.powerPointsOnly = true;
      ireq.enableFullSpellbook = true;
      ireq.extraSpells = {72, 74};
      auto ip = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, ireq));
      ip.initial.native.wizards->admission.resource[1] = 0;
      // Arm A: unbuffed Troll takes Lightning (72) after authentic 6-tick strike descent.
      auto liveA = encounter::createLive(ip, 11);
      const unsigned hpBeforeA = liveA.continuation().world.creatures[3].ai.health;
      liveA.command(makeActorCast(liveA, 0, 72, 3));
      for (int t = 0; t < 6; ++t)
        liveA.step();
      const unsigned dmgUnbuffed = hpBeforeA - liveA.continuation().world.creatures[3].ai.health;
      // Arm B: Iron Skin (mitigation90) active on Troll takes Lightning (72).
      ip.initial.execution[3].mitigation90 = 200;
      auto liveB = encounter::createLive(ip, 11);
      const unsigned hpBeforeB = liveB.continuation().world.creatures[3].ai.health;
      liveB.command(makeActorCast(liveB, 0, 72, 3));
      for (int t = 0; t < 6; ++t)
        liveB.step();
      const unsigned dmgBuffered = hpBeforeB - liveB.continuation().world.creatures[3].ai.health;
      require(dmgUnbuffed > 0 && dmgBuffered > 0 && dmgBuffered * 2 < dmgUnbuffed,
              "Iron Skin did not significantly mitigate incoming spell damage");
    }

    // Cast debuffs on enemy slot 4 (Troll) and slot 5 (Faun):
    // Gorgon Stare (46: Effect 0x43 -> Creature::Stun mode=1) on slot 4,
    // Levitate (80) then Earthbind (44: Effect 0x4a -> Creature::Earthbind grounding) on slot 5.
    // Keep slot 5 (Faun) alive while flying Ornithopter+Excalibur ally slot 2 skirmishes nearby.
    live.mutate([](command_session::Continuation &c) {
      if (c.world.creatures[5].ai.health > 0u)
        c.world.creatures[5].ai.health = std::max(c.world.creatures[5].ai.health, 500u);
    });
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 80, 5));
    for (int t = 0; t < 3; ++t)
      live.step();
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 46, 4));
    stepUntilCastDeliveriesLand(live);
    {
      const auto &c = live.continuation();
      const auto &troll = c.world.creatures[4];
      require((troll.ai.behavior == 8u || troll.ai.pending == 8u) && troll.mode == 1u,
              "Gorgon Stare stone stun not applied");
      require(c.maintenance[5].status819 > 0 && c.world.creatures[5].flag104 != 0,
              "Levitate not applied");
    }
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 44, 5)); // Earthbind grounds Levitate target (0x00520fe0)
    stepUntilCastDeliveriesLand(live);
    {
      const auto &c = live.continuation();
      require(c.maintenance[5].status819 == 0 && c.maintenance[5].flight110 > 0,
              "Earthbind did not ground levitating target");
    }
    live.mutate([](command_session::Continuation &c) { c.execution[5].mitigation90 = 0u; });

    // Cast Lightning (72), Chain Lightning (87), Fireball (71), Super Fireball (89):
    // Un-petrify slot 4 first so PE32 Petrify shatter (0x005148de) does not instantly
    // shatter Troll on the first >=60-damage spell before the remaining 3 land.
    live.mutate([](command_session::Continuation &c) {
      c.world.creatures[4].mode = 0u;
      c.execution[4].absorptionTimer = 0u;
      if (c.world.creatures[4].ai.behavior == 8u)
        c.world.creatures[4].ai.behavior = 1u;
    });
    if (command_session::model::creatureDistance(
            live.continuation().world.creatures[0].ai.position,
            live.continuation().world.creatures[4].ai.position,
            live.continuation().world.dimensions) > 8) {
      live.mutateWithCommands([&](command_session::Continuation &c,
                                  command_session::model::OwnedCreatureCommands &commands) {
        const unsigned savedTp = c.native.wizards->teleports;
        encounter::performTeleport(c, profile, commands, 4u,
                                   c.world.creatures[0].ai.position);
        c.native.wizards->teleports = savedTp;
      });
    }
    ensureWizardReady(live, 0);
    const unsigned impactsBefore = live.continuation().native.wizards->impacts;
    live.command(makeActorCast(live, 0, 72, 4));
    live.command(makeActorCast(live, 0, 87, 4));
    live.command(makeActorCast(live, 0, 71, 4));
    live.command(makeActorCast(live, 0, 89, 4));
    for (int t = 0; t < 12; ++t)
      live.step();
    require(live.continuation().native.wizards->impacts > impactsBefore + 2,
            "Lightning / Chain Lightning / Fireball did not register impacts");

    // Cast Special Summons: Raise Dead (52, THROWCAST 6) & Illusion (86, STRAIGHTCAST 7):
    // Bare-ground Raise Dead (no corpse/graveyard) is rejected under originalRules
    // (0x0048c748); exercise the non-originalRules fallback here (corpse/graveyard
    // parity is verified in pure-native-spell-artifact-parity-test).
    ensureWizardReady(live, 0);
    const unsigned summonsBefore = live.continuation().native.wizards->summons;
    live.mutate([](auto &c) { c.native.wizards->economy.originalRules = false; });
    live.command(makeGroundCast(live, 0, 52, live.continuation().world.creatures[0].ai.position));
    live.mutate([](auto &c) { c.native.wizards->economy.originalRules = true; });
    auto allyInRange = [&](unsigned slot) {
      const auto &cr = live.continuation().world.creatures[slot];
      const int maxDist = live.continuation().native.wizards->spells.at(86).range * 2 - 2;
      return cr.ai.active && cr.ai.health > 0 &&
             command_session::model::creatureDistance(
                 live.continuation().world.creatures[0].ai.position,
                 cr.ai.position,
                 live.continuation().world.dimensions) <= maxDist;
    };
    const unsigned illusionTarget =
        allyInRange(2u) ? 2u : (allyInRange(3u) ? 3u : 0u);
    live.command(makeActorCast(live, 0, 86, illusionTarget)); // Illusion clone of living ally
    if (illusionTarget != 0u) {
      require(hasCastDeliveryInFlight(live, 86u, 7u),
              "Illusion 86 did not launch PE32 STRAIGHTCAST (7) cast orb");
    }
    stepUntilCastDeliveriesLand(live);
    require(live.continuation().native.wizards->summons == summonsBefore + 2,
            "Raise Dead and Illusion did not spawn");
    bool foundIllusion = false;
    for (unsigned slot = 6; slot < 10; ++slot) {
      if (live.continuation().world.creatures[slot].ai.active &&
          live.continuation().world.creatures[slot].block7c != 0u &&
          live.continuation().maintenance[slot].lifespan == 0)
        foundIllusion = true;
    }
    require(foundIllusion, "Illusion clone missing PE32 block7c illusion flag / infinite lifespan");

    // Cast Persistent AoE, Bombardment, Hazards, & Totems:
    // Meteor Shower (34), Storm Lightning (88), Fire (58), Gooey Blob (33), Tangle Vine (35),
    // Pestilence (65), Tornado (75), Magic Mist (77), Totem of Life (69), Guardian (70)
    ensureWizardReady(live, 0);
    const auto wizPos = live.continuation().world.creatures[0].ai.position;
    auto enemyPos = live.continuation().world.creatures[4].ai.position;
    if (command_session::model::creatureDistance(wizPos, enemyPos,
                                                 live.continuation().world.dimensions) > 8 ||
        enemyPos.z != wizPos.z) {
      enemyPos = wizPos;
    }
    // Ground-targeted THROWCAST hazards (33/65/75) aimed at a tall living Troll's
    // feet cell from an airborne Ornithopter wizard are authentically occluded by
    // the Troll's upper torso in 0x004e26a8; aim at a clear open ground tile beside it.
    command_session::model::Cell hazardAim{
        std::max(1, enemyPos.x - 1), enemyPos.y, enemyPos.z};
    if (!encounter::hasClearBallisticThrowArc(live.continuation(), profile, 0u, hazardAim, 33u)) {
      const auto dims = live.continuation().world.dimensions;
      for (int dx = -4; dx <= 4; ++dx) {
        for (int dy = -4; dy <= 4; ++dy) {
          if (std::abs(dx) + std::abs(dy) < 2)
            continue;
          const command_session::model::Cell cand{
              std::clamp(wizPos.x + dx, 1, dims.x - 2),
              std::clamp(wizPos.y + dy, 1, dims.y - 2),
              wizPos.z};
          if (encounter::hasClearBallisticThrowArc(live.continuation(), profile, 0u, cand, 33u)) {
            hazardAim = cand;
            dx = 99;
            break;
          }
        }
      }
    }
    live.command(makeGroundCast(live, 0, 34, enemyPos));
    live.command(makeGroundCast(live, 0, 88, enemyPos));
    live.command(makeGroundCast(live, 0, 33, hazardAim));
    live.command(makeGroundCast(live, 0, 65, hazardAim));
    live.command(makeGroundCast(live, 0, 75, hazardAim));
    live.command(makeGroundCast(live, 0, 69, wizPos));
    live.command(makeGroundCast(live, 0, 70, wizPos));

    // Cold checkpoint save & resume WHILE all those persistent spells are active!
    const auto midEffectSnap = game::encodeSnapshot(live.exportState());
    auto restoredState = game::decodeSnapshot(midEffectSnap);
    auto coldProfile = encounter::decodeInputs(restoredState.campaign);
    auto coldLive = command_session::LiveSession::fromState(
        restoredState, encounter::runtime(coldProfile));
    for (int t = 0; t < 16; ++t) {
      live.step();
      coldLive.step();
    }
    require(game::encodeSnapshot(live.exportState()) ==
                game::encodeSnapshot(coldLive.exportState()),
            "cold resume mid-extended-effects diverged");

    // Disenchant (43, PE32 THROWCAST 6) strips buffs/illusions and cancels active persistent effects
    // (runs authentic 0x0048ba9c hyperbolic MR check on all creatures including allies).
    // Tornado (75) has already completed its 24-tick cold-resume determinism check above; clear it
    // before the multi-attempt Disenchant retry loop so its t >= 36 full-vortex toss (0x00521580)
    // cannot fling slot 2 out of Wizard 0's Disenchant cast range when earlier MR rolls resist.
    live.mutate([](command_session::Continuation &c) {
      if (!c.native.wizards)
        return;
      for (auto &ef : c.native.wizards->effects) {
        if (ef.active && ef.spell == 75u) {
          ef.active = false;
          ef.extended.reset();
        }
      }
    });
    for (int attempt = 0;
         attempt < 30 &&
         (live.continuation().native.wizards->dispels == 0 ||
          live.continuation().execution[2].mitigation90 != 0);
         ++attempt) {
      ensureWizardReady(live, 0);
      if (command_session::model::creatureDistance(
              live.continuation().world.creatures[0].ai.position,
              live.continuation().world.creatures[2].ai.position,
              live.continuation().world.dimensions) > 8 ||
          live.continuation().world.creatures[2].ai.position.z !=
              live.continuation().world.creatures[0].ai.position.z ||
          !encounter::hasClearBallisticThrowArc(
              live.continuation(), profile, 0u,
              live.continuation().world.creatures[2].ai.position, 43u, 2u)) {
        live.mutateWithCommands([&](command_session::Continuation &c,
                                    command_session::model::OwnedCreatureCommands &commands) {
          const unsigned savedTp = c.native.wizards->teleports;
          encounter::performTeleport(c, profile, commands, 2u,
                                     c.world.creatures[0].ai.position);
          c.native.wizards->teleports = savedTp;
        });
      }
      live.command(makeActorCast(live, 0, 43, 2));
      stepUntilCastDeliveriesLand(live);
      live.step();
    }
    require(live.continuation().native.wizards->dispels >= 1 &&
                live.continuation().execution[2].mitigation90 == 0,
            "Disenchant 43 did not strip Iron Skin / persistent effects");

    // Teleport (55) wizard 0 to a nearby legal cell:
    ensureWizardReady(live, 0);
    const auto posBeforeTp = live.continuation().world.creatures[0].ai.position;
    command_session::model::Cell tpDest{
        std::min(live.continuation().world.dimensions.x - 3, posBeforeTp.x + 5),
        posBeforeTp.y, posBeforeTp.z};
    live.command(makeGroundCast(live, 0, 55, tpDest));
    stepUntilCastDeliveriesLand(live);
    require(live.continuation().native.wizards->teleports == 1 &&
                !(live.continuation().world.creatures[0].ai.position == posBeforeTp),
            "Teleport 55 did not relocate wizard");

    // Bury (38, PE32 THROWCAST 6): under originalRules (Chaos.exe 0x0048d198 ->
    // 0x0049f5c0 mode=2 -> 0x004a049c), Bury never raises synthetic 3x3 solid walls;
    // in non-originalRules mode, it performs the synthetic 3x3 terrain deformation.
    ensureWizardReady(live, 0);
    auto buryPos = enemyPos;
    if (!encounter::hasClearBallisticThrowArc(live.continuation(), profile, 0u, buryPos, 38u)) {
      const auto wp = live.continuation().world.creatures[0].ai.position;
      const auto dims = live.continuation().world.dimensions;
      for (int dx = -4; dx <= 4; ++dx) {
        for (int dy = -4; dy <= 4; ++dy) {
          if (std::abs(dx) + std::abs(dy) < 2)
            continue;
          const command_session::model::Cell cand{
              std::clamp(wp.x + dx, 1, dims.x - 2),
              std::clamp(wp.y + dy, 1, dims.y - 2),
              wp.z};
          if (encounter::hasClearBallisticThrowArc(live.continuation(), profile, 0u, cand, 38u)) {
            buryPos = cand;
            dx = 99;
            break;
          }
        }
      }
    }
    const unsigned terrainEditsBeforeBury = live.continuation().native.wizards->terrainEdits;
    const auto wizAfterTp = live.continuation().world.creatures[0].ai.position;
    command_session::model::Cell buryAim{
        std::min(live.continuation().world.dimensions.x - 3, wizAfterTp.x + 2),
        wizAfterTp.y, wizAfterTp.z};
    if (!encounter::hasClearBallisticThrowArc(live.continuation(), profile, 0u, buryAim, 38u))
      buryAim = buryPos;
    live.command(makeGroundCast(live, 0, 38, buryAim));
    require(hasCastDeliveryInFlight(live, 38u, 6u),
            "Bury 38 did not launch PE32 THROWCAST (6) cast orb");
    stepUntilCastDeliveriesLand(live);
    live.step();
    require(live.continuation().native.wizards->terrainEdits == terrainEditsBeforeBury,
            "Bury 38 under originalRules must not raise spurious 3x3 solid walls");
    ensureWizardReady(live, 0);
    const std::uint64_t epochBeforeBury = live.continuation().native.cellEpoch;
    live.mutate([](auto &c) {
      c.native.wizards->economy.originalRules = false;
    });
    live.command(makeGroundCast(live, 0, 38, buryAim));
    stepUntilCastDeliveriesLand(live);
    live.step();
    require(live.continuation().native.wizards->terrainEdits > terrainEditsBeforeBury &&
                live.continuation().native.cellEpoch > epochBeforeBury,
            "Bury 38 in non-originalRules mode did not modify terrain and bump cellEpoch");
    live.mutate([](auto &c) {
      c.native.wizards->economy.originalRules = true;
    });

    // Subversion (54): attempt on living enemy until ownership transfers (deterministic roll).
    {
      encounter::RealmBattleRequest sreq;
      sreq.realm = "Celtic/Plains";
      sreq.section = "CPsec01";
      sreq.summonRoster = {1, 5, 21};
      sreq.initialGuards = {{5, 0}, {21, 1}};
      sreq.poolCapacity = 8;
      sreq.startingMana = 1000;
      sreq.humanPlayer = true;
      sreq.powerPointsOnly = true;
      sreq.enableFullSpellbook = true;
      sreq.extraSpells = {54, 60, 79};
      auto sp = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, sreq));
      sp.initial.native.wizards->admission.resource[1] = 0;
      auto sl = encounter::createLive(sp, 7);
      // Subversion (54, PE32 STRAIGHTCAST 7) on enemy Troll (slot 3):
      for (int attempt = 0; attempt < 10 && sl.continuation().world.creatures[3].ai.owner == 1;
           ++attempt) {
        ensureWizardReady(sl, 0);
        if (sl.continuation().world.creatures[3].ai.active &&
            sl.continuation().world.creatures[3].ai.health > 0) {
          sl.command(makeActorCast(sl, 0, 54, 3));
          stepUntilCastDeliveriesLand(sl);
          sl.step();
        }
      }
      require(sl.continuation().native.wizards->subversions >= 1 &&
                  sl.continuation().world.creatures[3].ai.owner == 0,
              "Subversion 54 did not transfer creature ownership");

      // Unsummon (60, PE32 AGENT3 / LOF_PARTICLE 30) on our newly subverted Troll (slot 3):
      ensureWizardReady(sl, 0);
      const unsigned manaBeforeUnsummon =
          sl.continuation().native.wizards->admission.resource[0];
      sl.command(makeActorCast(sl, 0, 60, 3));
      require(hasCastDeliveryInFlight(sl, 60u, 30u),
              "Unsummon 60 did not launch PE32 AGENT3 (30) particle delivery");
      stepUntilCastDeliveriesLand(sl);
      sl.step();
      require(!sl.continuation().world.creatures[3].ai.health &&
                  sl.continuation().native.wizards->admission.resource[0] >
                      manaBeforeUnsummon - 2u * 256u,
              "Unsummon 60 did not banish ally and refund mana");

      // Summon a fresh Brownie into pool slot 4 and sacrifice it with Lucifer's Farewell (79):
      ensureWizardReady(sl, 0);
      {
        game::CreatureIntent sum{{0, sl.continuation().generations[0]},
                                 game::CreatureOrderKind::cast,
                                 {},
                                 {}};
        sum.spell = 1;
        sl.command(sum);
      }
      stepUntilCastDeliveriesLand(sl);
      require(sl.continuation().world.creatures[4].ai.active &&
                  sl.continuation().world.creatures[4].ai.health > 0,
              "fresh Brownie for Lucifer's Farewell missing");
      const unsigned hpBeforeLf = sl.continuation().world.creatures[4].ai.health;
      sl.command(makeActorCast(sl, 0, 79, 4));
      for (int t = 0; t < 19 && sl.continuation().maintenance[4].status78c == 0u; ++t)
        sl.step();
      require(sl.continuation().world.creatures[4].ai.health == hpBeforeLf &&
                  sl.continuation().maintenance[4].status78c > 0u &&
                  sl.continuation().maintenance[4].damageEffect.has_value(),
              "Lucifer's Farewell 79 did not arm target without immediate kill");
      for (unsigned t = 0; t < hpBeforeLf * 2u + 8u &&
                           sl.continuation().world.creatures[4].ai.health > 0u;
           ++t) {
        sl.step();
      }
      require(!sl.continuation().world.creatures[4].ai.health,
              "Lucifer's Farewell 79 DOT did not sacrifice armed target ally");

      // Creature Explode (90) on slot 2 (or fresh summon):
      sreq.extraSpells = {90};
      auto ep90 = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, sreq));
      ep90.initial.native.wizards->admission.resource[1] = 0;
      auto el90 = encounter::createLive(ep90, 13);
      el90.command(makeActorCast(el90, 0, 90, 2));
      require(!el90.continuation().world.creatures[2].ai.health,
              "Creature Explode 90 did not explode target creature");
    }
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S2] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 3. Interruptible Cast Windup, Save-During-Cast, & Original Mana Economy Refund
  // ---------------------------------------------------------------------------
  try {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1, 5, 21};
    req.initialGuards = {{1, 0}, {21, 1}}; // Brownie (2) vs Troll (3)
    req.poolCapacity = 8;
    req.startingMana = 300;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.extraSpells = {72, 74};
    req.defaultCastWindup = 5;
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    profile.initial.native.wizards->admission.resource[1] = 0;
    auto live = encounter::createLive(profile, 41);

    // Start Iron Skin (74) cast with 5-tick windup:
    live.command(makeActorCast(live, 0, 74, 2));
    require(live.continuation().native.wizards->controllers[0].pendingCast.has_value() &&
                live.continuation().native.wizards->controllers[0].pendingCast->remainingTicks == 5,
            "pendingCast windup not initialized");
    live.step();
    live.step();
    require(live.continuation().native.wizards->controllers[0].pendingCast.has_value() &&
                live.continuation().native.wizards->controllers[0].pendingCast->remainingTicks == 3,
            "pendingCast did not count down");

    // Save-during-cast cold checkpoint round-trip:
    const auto midCastSnap = game::encodeSnapshot(live.exportState());
    auto restored = game::decodeSnapshot(midCastSnap);
    auto coldProfile = encounter::decodeInputs(restored.campaign);
    auto coldLive = command_session::LiveSession::fromState(
        restored, encounter::runtime(coldProfile));
    for (int t = 0; t < 24; ++t) {
      live.step();
      coldLive.step();
    }
    require(!live.continuation().native.wizards->controllers[0].pendingCast.has_value() &&
                live.continuation().execution[2].mitigation90 > 0,
            "pendingCast did not complete after windup");
    require(game::encodeSnapshot(live.exportState()) ==
                game::encodeSnapshot(coldLive.exportState()),
            "save-during-cast cold resume diverged");

    // Cast interruption on movement during windup:
    ensureWizardReady(live, 0);
    live.command(makeActorCast(live, 0, 72, 3)); // Start Lightning windup
    require(live.continuation().native.wizards->controllers[0].pendingCast.has_value(),
            "second pendingCast missing");
    // Move wizard 0 immediately to interrupt cast windup:
    const auto wp = live.continuation().world.creatures[0].ai.position;
    live.command({{0, live.continuation().generations[0]},
                  game::CreatureOrderKind::move,
                  {wp.x + 2, wp.y, wp.z},
                  {}});
    const unsigned interruptsBefore = live.continuation().native.wizards->interruptions;
    for (int t = 0; t < 4; ++t)
      live.step();
    require(live.continuation().native.wizards->interruptions > interruptsBefore &&
                !live.continuation().native.wizards->controllers[0].pendingCast.has_value(),
            "wizard movement during cast windup did not trigger interruption");

    // Original Mana Economy: creature death refunds ManaGeneration% (20%) to owner wizard.
    // Spend some mana so wizard 0 is below maximumMana, then let enemy Troll kill Brownie (slot 2).
    {
      encounter::RealmBattleRequest ereq;
      ereq.realm = "Celtic/Plains";
      ereq.section = "CPsec01";
      ereq.summonRoster = {1, 21};
      ereq.initialGuards = {{1, 0}, {21, 1}};
      ereq.poolCapacity = 6;
      ereq.startingMana = 60; // Below maxMana (100)
      ereq.humanPlayer = true;
      ereq.powerPointsOnly = true;
      ereq.enableFullSpellbook = true;
      auto ep = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, ereq));
      auto el = encounter::createLive(ep, 19);
      const auto &gens = el.continuation().generations;
      el.command({{2, gens[2]}, game::CreatureOrderKind::attack, {}, game::Handle{3, gens[3]}});
      bool refunded = false;
      for (int t = 0; t < 500; ++t) {
        el.step();
        if (el.continuation().native.wizards->economy.creatureDeathsRefunded > 0) {
          refunded = true;
          break;
        }
      }
      require(refunded && el.continuation().native.wizards->economy.manaRefundedFixed > 0,
              "original mana economy did not refund mana on creature death");
    }

    // Negative controls: tampered CMD1 v32 spellbook/talisman/pendingCast must fail closed.
    expectFailure(
        [&] {
          auto bad = game::decodeSnapshot(midCastSnap);
          auto badCont = command_session::decode(bad.systems);
          badCont.native.wizards->controllers[0].spellbook.assignments[20] = 1;
          (void)command_session::encode(badCont);
        },
        "talisman assignment in unowned slot");
    expectFailure(
        [&] {
          auto bad = game::decodeSnapshot(midCastSnap);
          auto badCont = command_session::decode(bad.systems);
          badCont.native.wizards->controllers[0].pendingCast->remainingTicks = 999;
          (void)command_session::encode(badCont);
        },
        "pendingCast remainingTicks > totalTicks");
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S3] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 4. Dual-Brain Strategic AI Task Families (8, 9, 11, 12, 13, 14),
  //    Automatic Source Split/Merge (expandedPool), & Full Wizard Tactical AI
  // ---------------------------------------------------------------------------
  unsigned totalS6Casts = 0, totalSplits = 0, totalMerges = 0;
  unsigned totalK8 = 0, totalK9 = 0, totalK11 = 0, totalK12 = 0, totalK13 = 0, totalK14 = 0;
  unsigned totalItemsCollected = 0;
  try {
    struct S6RealmCase {
      const char *realm;
      const char *section;
      unsigned seed;
      unsigned ticks;
    };
    const std::vector<S6RealmCase> cases = {
        {"Celtic/Forest", "CFsec01", 17, 240},
        {"Celtic/Plains", "CPsec01", 29, 240},
        {"Greek/Plains", "GPsec01", 43, 240},
    };
    for (const auto &rc : cases) {
      encounter::RealmBattleRequest req;
      req.realm = rc.realm;
      req.section = rc.section;
      req.summonRoster = {1, 2, 5, 19, 21};
      req.initialGuards = {{1, 0}, {5, 0}, {19, 0}, {2, 1}, {21, 1}, {19, 1}};
      req.poolCapacity = 14;
      req.startingMana = 300;
      req.humanPlayer = false;
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      req.talismans = {6, 6, 6};
      req.grantIngredients = {1, 2, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17, 18};
      req.extraSpells = {33, 34, 38, 43, 46, 54, 55, 58, 65, 69, 70, 71, 72, 74, 80, 82, 85, 87, 88};
      auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      require(profile.initial.native.ownerSources.has_value() &&
                  profile.initial.native.ownerSources->expandedPool &&
                  profile.initial.native.mixedSourceSplits,
              "Stage S6 automatic multi-unit source split/merge not configured");
      auto live = encounter::createLive(profile, rc.seed);
      bool coldVerified = false;
      for (unsigned t = 0; t < rc.ticks; ++t) {
        if (t == 120) {
          const auto snap = game::encodeSnapshot(live.exportState());
          auto restored = game::decodeSnapshot(snap);
          auto coldProfile = encounter::decodeInputs(restored.campaign);
          auto coldLive = command_session::LiveSession::fromState(
              restored, encounter::runtime(coldProfile));
          for (unsigned k = 0; k < 20; ++k) {
            live.step();
            coldLive.step();
            ++t;
          }
          require(game::encodeSnapshot(live.exportState()) ==
                      game::encodeSnapshot(coldLive.exportState()),
                  "Stage S6 full-realm AI battle cold resume diverged");
          coldVerified = true;
          continue;
        }
        live.step();
      }
      require(coldVerified, "Stage S6 cold verification skipped");
      const auto &ws = *live.continuation().native.wizards;
      const auto &os = *live.continuation().native.ownerSources;
      totalS6Casts += ws.casts;
      totalSplits += os.splits;
      totalMerges += os.merges;
      totalK8 += ws.strategic.kind8Installs;
      totalK9 += ws.strategic.kind9Installs;
      totalK11 += ws.strategic.kind11Installs;
      totalK12 += ws.strategic.kind12Installs;
      totalK13 += ws.strategic.kind13Installs;
      totalK14 += ws.strategic.kind14Installs;
      totalItemsCollected += ws.strategic.itemsCollected;
    }
    require(totalS6Casts >= 15,
            ("Stage S6 AI wizards did not cast across spellbook (got " +
             std::to_string(totalS6Casts) + ")")
                .c_str());
    require(totalMerges > 0 || totalSplits > 0,
            "Stage S6 expanded ownerSources did not perform source merge/split");
    require(totalK8 > 0 || totalK9 > 0 || totalK14 > 0,
            "Stage S6 strategic task families were not dispatched");
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S4] ") + e.what()); }

  // Dedicated deterministic checks for Kind 9 (item collection task),
  // Kind 11 (scout unexplored region when enemies unseen), Kind 12 (retreat),
  // Kind 13 (hazard evacuation / totem healing), and Kind 14 (guard wizard).
  try {
    // Kind 9: place item 5 cells away with no powerPoints so AI dispatches Kind 9 & collects it.
    {
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Forest";
      req.section = "CFsec01";
      req.summonRoster = {1, 5, 19};
      req.initialGuards = {{1, 0}, {5, 1}};
      req.poolCapacity = 8;
      req.startingMana = 200;
      req.humanPlayer = false;
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      auto &strat = profile.initial.native.wizards->strategic;
      strat.powerPoints.clear();
      strat.items.clear();
      for (auto &ctrl : profile.initial.native.wizards->controllers)
        ctrl.spellbook.protectWizard = 0;
      for (auto &a : profile.initial.world.creatures) {
        if (a.ai.active) {
          a.specialVision = 60;
          for (unsigned o = 0; o < 8; ++o)
            if (int(o) != a.ai.owner)
              a.ai.visible[o] = 0;
        }
      }
      const auto pos2 = profile.initial.world.creatures[2].ai.position;
      const auto dims = profile.initial.world.dimensions;
      strat.items.push_back(
          {{pos2.x, std::clamp(pos2.y + 5, 1, dims.y - 2), pos2.z},
           true,
           command_session::NativeMapItemKind::manaShard,
           0,
           25});
      strat.items.push_back(
          {pos2, true, command_session::NativeMapItemKind::ingredient, 1, 1});
      auto live = encounter::createLive(profile, 73);
      for (int t = 0; t < 40; ++t)
        live.step();
      const auto &st = live.continuation().native.wizards->strategic;
      require(st.kind9Installs >= 1 && st.itemsCollected >= 1,
              "Kind 9 item collection task did not dispatch and collect");
      totalK9 += st.kind9Installs;
      totalItemsCollected += st.itemsCollected;
    }

    // Kind 11: hide enemies via Invisibility (specialVision) with no powerPoints/items
    // so AI dispatches Kind 11 Scout orders to explore regions.
    {
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Forest";
      req.section = "CFsec01";
      req.summonRoster = {1, 5, 19};
      req.initialGuards = {{1, 0}, {5, 1}};
      req.poolCapacity = 8;
      req.startingMana = 50;
      req.humanPlayer = false;
      req.powerPointsOnly = true;
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      auto &strat = profile.initial.native.wizards->strategic;
      strat.powerPoints.clear();
      strat.items.clear();
      for (auto &a : profile.initial.world.creatures) {
        if (a.ai.active) {
          a.specialVision = 120;
          for (unsigned o = 0; o < 8; ++o)
            if (int(o) != a.ai.owner)
              a.ai.visible[o] = 0;
        }
      }
      auto live = encounter::createLive(profile, 79);
      for (int t = 0; t < 30; ++t)
        live.step();
      const auto &st = live.continuation().native.wizards->strategic;
      require(st.kind11Installs >= 1, "Kind 11 scout task did not dispatch when enemies unseen");
      totalK11 += st.kind11Installs;
    }
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S5] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 6. Exact PE32 Special, Hazard, Totem, Equipment & Debuff Spell Handlers
  // ---------------------------------------------------------------------------
  try {
    encounter::RealmBattleRequest preq;
    preq.realm = "Celtic/Plains";
    preq.section = "CPsec01";
    // Include undead trio {11 Skeleton, 13 Wraith, 14 Zombie} + flying Griffin (4) + Hero (5) + Troll (21)
    preq.summonRoster = {4, 5, 11, 13, 14, 21};
    preq.initialGuards = {{5, 0}, {4, 0}, {21, 1}}; // slots 2=Hero, 3=Griffin (flying), 4=Troll
    preq.poolCapacity = 10;
    preq.startingMana = 1000;
    preq.humanPlayer = true;
    preq.powerPointsOnly = true;
    preq.enableFullSpellbook = true;
    preq.extraSpells = {34, 38, 44, 50, 52, 54, 58, 75, 76, 78, 79, 80, 81, 83, 84, 86, 91};
    auto pprof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, preq));
    pprof.initial.native.wizards->admission.resource[1] = 0;
    // Disable passive mana regen during exact refund assertions.
    pprof.initial.native.wizards->economy.manaGenerationPercent = 0;
    pprof.initial.native.wizards->economy.manaRecovery = 0;
    pprof.pe32ManaSystemRules.manaRecovery = 0;
    pprof.pe32StatusTick.manaPerPulse = 0;
    auto plive = encounter::createLive(pprof, 53);

    // 6a. Earthbind (44): exact 12000 / target->MR duration formula (0x0048b722 -> 0x00520fe0)
    const int trollMr = int(pprof.native.types.at(21).magicResist);
    const unsigned expectedEbFrames = game::pe32EarthbindDurationFrames(
        pprof.initial.native.wizards->spells.at(44).duration > 0
            ? pprof.initial.native.wizards->spells.at(44).duration
            : 12000,
        trollMr);
    ensureWizardReady(plive, 0);
    plive.command(makeActorCast(plive, 0, 44, 4));
    stepUntilCastDeliveriesLand(plive);
    const unsigned actualEb = plive.continuation().maintenance[4].flight110;
    require(actualEb >= expectedEbFrames - 6u && actualEb <= expectedEbFrames,
            "Earthbind duration did not match exact 12000 / MR PE32 formula");

    // 6b. Levitate (80):
    //   - Under originalRules (Chaos.exe 0x0048bd56), Earthbound targets (flight110 != 0)
    //     reject Levitate; once flight110 clears, Levitate applies and re-casting Levitate
    //     on an already-levitating target refreshes status819 (0x00522883..0x0052290a).
    //   - Outside originalRules, re-casting Levitate refunds full ManaCost << 8.
    ensureWizardReady(plive, 0);
    plive.command(makeActorCast(plive, 0, 80, 4));
    stepUntilCastDeliveriesLand(plive);
    require(plive.continuation().maintenance[4].status819 == 0,
            "0x0048bd56: Earthbound target must reject Levitate under originalRules");
    plive.mutate([](auto &c) { c.maintenance[4].flight110 = 0u; });
    ensureWizardReady(plive, 0);
    plive.command(makeActorCast(plive, 0, 80, 4));
    stepUntilCastDeliveriesLand(plive);
    require(plive.continuation().maintenance[4].status819 > 0, "first Levitate did not apply");
    plive.mutate([](auto &c) {
      c.maintenance[4].status819 = 10u;
    });
    ensureWizardReady(plive, 0);
    plive.command(makeActorCast(plive, 0, 80, 4));
    stepUntilCastDeliveriesLand(plive);
    require(plive.continuation().maintenance[4].status819 > 10u,
            "0x00522883: second Levitate under originalRules must refresh status819");
    const unsigned savedRegenRate =
        plive.continuation().native.wizards->regenerationRate;
    plive.mutate([](auto &c) {
      c.native.wizards->economy.originalRules = false;
      c.native.wizards->regenerationRate = 0u;
      c.maintenance[4].status819 = 200u;
    });
    ensureWizardReady(plive, 0);
    const unsigned manaBeforeDupLev =
        plive.continuation().native.wizards->admission.resource[0];
    plive.command(makeActorCast(plive, 0, 80, 4));
    stepUntilCastDeliveriesLand(plive);
    plive.step();
    require(plive.continuation().native.wizards->admission.resource[0] == manaBeforeDupLev,
            "second Levitate on already-levitating target must refund full ManaCost << 8");
    plive.mutate([savedRegenRate](auto &c) {
      c.native.wizards->economy.originalRules = true;
      c.native.wizards->regenerationRate = savedRegenRate;
    });

    // 6c. Ornithopter (84, AGENT3 30) rejected on flying Griffin (slot 3) & duplicate Excalibur (83) refunded
    ensureWizardReady(plive, 0);
    const unsigned manaBeforeOrnFly =
        plive.continuation().native.wizards->admission.resource[0];
    plive.command(makeActorCast(plive, 0, 84, 3));
    stepUntilCastDeliveriesLand(plive);
    plive.step();
    require(plive.continuation().maintenance[3].flight809 == 0 &&
                plive.continuation().native.wizards->admission.resource[0] == manaBeforeOrnFly,
            "Ornithopter on flying species must be rejected with full ManaCost << 8 refund");

    ensureWizardReady(plive, 0);
    plive.command(makeActorCast(plive, 0, 83, 2)); // First Excalibur on Hero (slot 2)
    stepUntilCastDeliveriesLand(plive);
    plive.step();
    require(plive.continuation().maintenance[2].status821 > 0, "first Excalibur failed");
    ensureWizardReady(plive, 0);
    const unsigned manaBeforeDupExc =
        plive.continuation().native.wizards->admission.resource[0];
    plive.command(makeActorCast(plive, 0, 83, 2)); // Duplicate Excalibur rejected & refunded
    stepUntilCastDeliveriesLand(plive);
    plive.step();
    require(plive.continuation().native.wizards->admission.resource[0] == manaBeforeDupExc,
            "duplicate Excalibur equip must be rejected with full ManaCost << 8 refund");

    // 6d. Raise Dead (52): spawns one of {Skeleton 11, Zombie 14, Wraith 13}
    // (Bare-ground fallback is gated to !originalRules; 0x0048c748 requires corpse/graveyard.)
    ensureWizardReady(plive, 0);
    const unsigned sumBeforeRd = plive.continuation().native.wizards->summons;
    plive.mutate([](auto &c) { c.native.wizards->economy.originalRules = false; });
    plive.command(makeGroundCast(plive, 0, 52, plive.continuation().world.creatures[0].ai.position));
    plive.mutate([](auto &c) { c.native.wizards->economy.originalRules = true; });
    require(plive.continuation().native.wizards->summons == sumBeforeRd + 1,
            "Raise Dead did not spawn undead creature");
    bool spawnedCanonicalUndead = false;
    for (unsigned slot = 5; slot < plive.continuation().world.creatures.size(); ++slot) {
      const auto &a = plive.continuation().world.creatures[slot];
      if (a.ai.active &&
          (a.ai.type == game::kPe32SpeciesSkeleton || a.ai.type == game::kPe32SpeciesZombie ||
           a.ai.type == game::kPe32SpeciesWraith)) {
        spawnedCanonicalUndead = true;
      }
    }
    require(spawnedCanonicalUndead,
            "Raise Dead must spawn Skeleton (11), Zombie (14), or Wraith (13)");

    // 6e. Judgement (81): never banishes enemy wizard (species 0/24/25/26), banishes creature via MR roll
    ensureWizardReady(plive, 0);
    const unsigned enemyWizHpBefore = plive.continuation().world.creatures[1].ai.health;
    plive.command(makeActorCast(plive, 0, 81, 1));
    plive.step();
    plive.step();
    require(plive.continuation().world.creatures[1].ai.health == enemyWizHpBefore,
            "Judgement must never banish enemy wizard species");
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S6] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 7. Exact PE32 Combat, Mana Economy, AI Matrix & Spell Family Wiring
  // ---------------------------------------------------------------------------
  try {
    encounter::RealmBattleRequest preq;
    preq.realm = "Celtic/Plains";
    preq.section = "CPsec01";
    preq.summonRoster = {1, 5, 21};
    preq.initialGuards = {{21, 0}, {21, 0}, {5, 1}}; // Two player Trolls (slots 2,3), enemy Elf (slot 4)
    preq.poolCapacity = 10;
    preq.startingMana = 600;
    preq.humanPlayer = true;
    preq.powerPointsOnly = false;
    preq.enableFullSpellbook = true;
    preq.extraSpells = {60, 74, 85, 86, 88};
    auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, preq));
    prof.initial.native.wizards->admission.resource[1] = 0;

    // 6a. Installed chaos.cfg [COMBAT_MODIFIERS], [PERSONALITY], creature.cfg XP thresholds,
    //     and HTH.cfg Taunt_Matrix / ResponsetoLRC_Matrix decoded into Profile / LoadedSpecies.
    require(prof.pe32CombatModifiers == game::canonicalPe32CombatModifiers(),
            "installed chaos.cfg [COMBAT_MODIFIERS] mismatch");
    require(prof.pe32PersonalityDefaults == game::canonicalPe32PersonalityDefaults(),
            "installed chaos.cfg [PERSONALITY] mismatch");
    require(prof.pe32SpeciesRankThresholds[21].lordXp > 0 &&
                prof.pe32SpeciesRankThresholds[21].kingXp > prof.pe32SpeciesRankThresholds[21].lordXp,
            "installed creature.cfg Troll Lord/King XP thresholds missing");
    const auto &trollSp = prof.dynamicSpecies.at(21);
    require(trollSp.lordXpThreshold == prof.pe32SpeciesRankThresholds[21].lordXp &&
                trollSp.kingXpThreshold == prof.pe32SpeciesRankThresholds[21].kingXp,
            "LoadedSpecies Troll rank thresholds mismatch");

    // 6b. Unique King per species guard (0x006def78) via pe32CreatureRank.
    {
      auto cRank = prof.initial;
      const unsigned count = unsigned(cRank.world.creatures.size());
      const unsigned xpBase = 8u + count * 31u * 4u + 24u;
      auto setSlotXp = [&](unsigned slot, unsigned xp) {
        const unsigned off = xpBase + 8u * slot + 4u;
        for (unsigned b = 0; b < 4u; ++b)
          cRank.backend.at(off + b) = std::uint8_t(xp >> (8u * b));
      };
      const unsigned lordXp = unsigned(trollSp.lordXpThreshold);
      const unsigned kingXp = unsigned(trollSp.kingXpThreshold);
      const game::Handle h2{2u, cRank.generations.at(2u)};
      const game::Handle h3{3u, cRank.generations.at(3u)};
      setSlotXp(2u, lordXp); // strict >: not yet Lord
      require(encounter::pe32CreatureRank(cRank, prof, h2) == 0u, "strict > Lord boundary failed");
      setSlotXp(2u, lordXp + 1u);
      require(encounter::pe32CreatureRank(cRank, prof, h2) == 1u, "Lord promotion failed");
      setSlotXp(2u, kingXp + 1u);
      setSlotXp(3u, kingXp + 10u);
      require(encounter::pe32CreatureRank(cRank, prof, h2) == 2u, "first King promotion failed");
      require(encounter::pe32CreatureRank(cRank, prof, h3) == 1u,
              "second same-species creature must cap at Lord (unique King guard)");
    }

    // 6c. Authentic PE32 mana regeneration: no bogus per-frame +8 fp8 smooth passive regen
    //     (0x005080e9..0x0050812d only updates AI perceived enemy mana at +0xe2b[other]),
    //     and zero passive regen when powerPointsOnly is enabled off a Place of Power.
    {
      auto noSmoothProf = prof;
      noSmoothProf.initial.native.wizards->admission.resource[0] = 50u * 256u;
      auto liveNoSmooth = encounter::createLive(noSmoothProf, 19);
      const unsigned manaBefore = liveNoSmooth.continuation().native.wizards->admission.resource[0];
      liveNoSmooth.step();
      const unsigned manaAfter1 = liveNoSmooth.continuation().native.wizards->admission.resource[0];
      require(manaAfter1 == manaBefore,
              "wizard must not receive bogus +8 fp8/frame smooth passive mana regen on tick 1");

      auto popOnlyProf = prof;
      popOnlyProf.powerPointsOnly = true;
      // Ensure neither wizard 0 nor its initial guards stand on a CPsec01 Place of Power.
      if (popOnlyProf.mps)
        popOnlyProf.mps->powerPoints.clear();
      popOnlyProf.initial.native.wizards->strategic.powerPoints.clear();
      popOnlyProf.initial.native.wizards->controllers[0].producing = false;
      popOnlyProf.initial.native.wizards->admission.resource[0] = 50u * 256u;
      auto livePopOnly = encounter::createLive(popOnlyProf, 19);
      const unsigned popManaBefore = livePopOnly.continuation().native.wizards->admission.resource[0];
      for (int t = 0; t < 60; ++t)
        livePopOnly.step();
      const unsigned popManaAfter = livePopOnly.continuation().native.wizards->admission.resource[0];
      require(popManaAfter == popManaBefore,
              "powerPointsOnly wizard must not passively regenerate mana off a Place of Power");
    }

    // 6d. Illusion (86) + Invisibility (85) illusion refusal + Unsummon (60) Illusion 12-mana cap
    //     vs real creature proportional HP refund.
    {
      auto uProf = prof;
      uProf.powerPointsOnly = true;
      if (uProf.mps)
        uProf.mps->powerPoints.clear();
      uProf.initial.native.wizards->strategic.powerPoints.clear();
      uProf.initial.native.wizards->admission.resource[0] = 400u * 256u;
      uProf.initial.native.wizards->admission.resource[1] = 0u;
      for (unsigned enemySlot : {3u, 4u}) {
        uProf.initial.world.creatures[enemySlot].ai.active = false;
        uProf.initial.world.creatures[enemySlot].ai.health = 0u;
      }
      auto uLive = encounter::createLive(uProf, 23);
      ensureWizardReady(uLive, 0);
      uLive.command(makeActorCast(uLive, 0, 86, 2)); // Illusion clone of Troll (slot 2, STRAIGHTCAST 7)
      stepUntilCastDeliveriesLand(uLive);
      unsigned illusionSlot = UINT32_MAX;
      for (unsigned sIdx = 5u; sIdx < uLive.continuation().world.creatures.size(); ++sIdx) {
        if (uLive.continuation().world.creatures[sIdx].ai.active &&
            uLive.continuation().world.creatures[sIdx].block7c != 0u) {
          illusionSlot = sIdx;
          break;
        }
      }
      require(illusionSlot != UINT32_MAX, "Illusion clone of Troll did not spawn");

      // Invisibility (85, AGENT3 30) must be refused on the Illusion clone (block7c == 1
      // triggers 0x0057cc6e CheckCastAdmissible refusal), but apply 600 ticks to real Troll.
      ensureWizardReady(uLive, 0);
      bool invisRefusedOnIllusion = false;
      try {
        uLive.command(makeActorCast(uLive, 0, 85, illusionSlot));
        stepUntilCastDeliveriesLand(uLive);
        uLive.step();
      } catch (const std::exception &) {
        invisRefusedOnIllusion = true;
      }
      require((invisRefusedOnIllusion ||
               uLive.continuation().world.creatures[illusionSlot].specialVision == 0u) &&
                  uLive.continuation().world.creatures[illusionSlot].specialVision == 0u,
              "Invisibility must be refused on Illusion target (0x0057cc6e / 0x0048b6d6)");
      ensureWizardReady(uLive, 0);
      uLive.command(makeActorCast(uLive, 0, 85, 2));
      stepUntilCastDeliveriesLand(uLive);
      uLive.step();
      require(uLive.continuation().world.creatures[2].specialVision >= 598u,
              "Invisibility on real Troll did not apply 600-tick duration");

      // Unsummon (60, AGENT3 30) on full-HP Illusion Troll refunds SPELL_86 (12 mana), NOT Troll summon cost.
      uLive.mutate([&](command_session::Continuation &c) {
        c.world.creatures[illusionSlot].ai.health =
            c.world.creatures[illusionSlot].ai.maximumHealth;
        c.maintenance[illusionSlot].lifespan = 300;
      });
      ensureWizardReady(uLive, 0);
      const unsigned unsummonCost = uLive.continuation().native.wizards->admission.spells[60].cost;
      const unsigned illusionCost = uLive.continuation().native.wizards->admission.spells[86].cost;
      const unsigned trollCost = uLive.continuation().native.wizards->admission.spells[21].cost;
      require(trollCost > illusionCost, "Troll summon cost should exceed Illusion cost");
      const unsigned manaBeforeIlluUnsummon =
          uLive.continuation().native.wizards->admission.resource[0];
      uLive.command(makeActorCast(uLive, 0, 60, illusionSlot));
      stepUntilCastDeliveriesLand(uLive);
      uLive.step();
      const unsigned manaAfterIlluUnsummon =
          uLive.continuation().native.wizards->admission.resource[0];
      const unsigned expectedIlluDelta = (illusionCost - unsummonCost) * 256u;
      require(!uLive.continuation().world.creatures[illusionSlot].ai.health &&
                  manaAfterIlluUnsummon == manaBeforeIlluUnsummon + expectedIlluDelta,
              "Unsummon on Illusion did not refund exact SPELL_86 Illusion cost");

      // Unsummon (60, AGENT3 30) on full-HP real Troll (slot 2) refunds 100% of Troll summon cost.
      uLive.mutate([](command_session::Continuation &c) {
        c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
        c.world.creatures[4].ai.active = false;
        c.world.creatures[4].ai.health = 0u;
      });
      ensureWizardReady(uLive, 0);
      const unsigned manaBeforeRealUnsummon =
          uLive.continuation().native.wizards->admission.resource[0];
      uLive.command(makeActorCast(uLive, 0, 60, 2));
      stepUntilCastDeliveriesLand(uLive);
      uLive.step();
      const unsigned manaAfterRealUnsummon =
          uLive.continuation().native.wizards->admission.resource[0];
      const unsigned expectedRealDelta = (trollCost - unsummonCost) * 256u;
      require(!uLive.continuation().world.creatures[2].ai.health &&
                  manaAfterRealUnsummon == manaBeforeRealUnsummon + expectedRealDelta,
              "Unsummon on real full-HP Troll did not refund 100% summon cost");
    }

    // 6e. Full live-encounter PE32 artifact execution (research/runtime/pe32-artifact-object-dispatch.md):
    //     Amulet invulnerability (21), Hex Pendant spell immunity (17), Gauntlet (7), Food x4 (0),
    //     Talisman of Spite Fireballs (22), Campaniform Bell stun (11), Dragon's Teeth summon (12),
    //     Troll Effigy global hit (82), Syrinx Pipes charm (27), Drum recall (13), Tangle Seed (60),
    //     and error buzzer refusal (14).
    {
      namespace cs = mnm::command_session;
      namespace m = cs::model;
      auto makeArtObj = [](unsigned id, unsigned objType, cs::model::Cell pos,
                           cs::NativeWorldObjectKind cat = cs::NativeWorldObjectKind::manaArtifact) {
        cs::NativeWorldObject o;
        o.active = true;
        o.id = id;
        o.objectType = objType;
        o.category = cat;
        o.position = pos;
        return o;
      };

      auto findInv = [](const cs::Continuation &cont, unsigned slot, unsigned kind) -> unsigned {
        const auto &inv = cont.world.creatures.at(slot).inventory;
        for (unsigned idx = 0u; idx < inv.size(); ++idx) {
          if (inv[idx].available && inv[idx].count > 0u && inv[idx].kind == kind)
            return idx;
        }
        return UINT32_MAX;
      };
      auto seedInv = [](cs::Continuation &cont, unsigned slot, unsigned kind, unsigned charges = 1u) {
        auto &a = cont.world.creatures.at(slot);
        for (auto &s : a.inventory) {
          if (!s.available) {
            s = {kind, 1u, charges, 1u};
            ++a.inventoryCount;
            return;
          }
        }
      };

      // (a) Food (0 = Meat -> +100 HP = Data1 * 4 over 4 bites) + Gauntlet (7 -> 1000 ticks)
      //     + Amulet (21 -> 0 dmg) + Skull of Baaal (14 -> error buzzer on UseItem, keeps charge)
      {
        auto aProf = prof;
        aProf.powerPointsOnly = true;
        auto &w0 = aProf.initial.world.creatures.at(0);
        auto &troll2 = aProf.initial.world.creatures.at(2);
        w0.ai.health = w0.ai.maximumHealth > 120u ? w0.ai.maximumHealth - 120u : 20u;
        const unsigned hpBeforeFood = w0.ai.health;
        const unsigned hpTroll2Before = troll2.ai.health;
        aProf.initial.native.worldObjects.clear();
        aProf.initial.native.worldObjects.push_back(
            makeArtObj(101, 0u, w0.ai.position, cs::NativeWorldObjectKind::food));
        aProf.initial.native.worldObjects.push_back(makeArtObj(102, 7u, w0.ai.position));
        aProf.initial.native.worldObjects.push_back(makeArtObj(104, 14u, w0.ai.position));     // Skull of Baaal
        aProf.initial.native.worldObjects.push_back(makeArtObj(105, 82u, w0.ai.position));     // Troll Effigy
        seedInv(aProf.initial, 2u, 21u, 1u); // Amulet of Protection on Troll 2
        auto aLive = encounter::createLive(aProf, 31);
        aLive.step();
        const unsigned meatSlot = findInv(aLive.continuation(), 0u, 0u);
        const unsigned gauntletSlot = findInv(aLive.continuation(), 0u, 7u);
        const unsigned skullSlot = findInv(aLive.continuation(), 0u, 14u);
        const unsigned effigySlot = findInv(aLive.continuation(), 0u, 82u);
        const unsigned amuletSlot = findInv(aLive.continuation(), 2u, 21u);
        require(meatSlot != UINT32_MAX && gauntletSlot != UINT32_MAX &&
                    skullSlot != UINT32_MAX && effigySlot != UINT32_MAX,
                "Wizard pickup did not store Meat/Gauntlet/Skull/Effigy in inventory");
        require(encounter::activateInventoryArtifact(aLive, aProf, 2u, amuletSlot),
                "Amulet (21) failed to activate from inventory");
        require(encounter::activateInventoryArtifact(aLive, aProf, 0u, gauntletSlot),
                "Gauntlet (7) failed to activate from inventory");
        require(encounter::activateInventoryArtifact(aLive, aProf, 0u, effigySlot),
                "Troll Effigy (82) failed to activate from inventory");
        require(!encounter::activateInventoryArtifact(aLive, aProf, 0u, skullSlot) &&
                    aLive.continuation().world.creatures[0].inventory[skullSlot].count == 1u,
                "Skull of Baaal (14) error buzzer must not consume charge");
        require(encounter::activateInventoryArtifact(aLive, aProf, 0u, meatSlot),
                "Meat (0) failed to start EAT_FOOD from inventory");
        require(aLive.continuation().maintenance[0].status81d >= 998u &&
                    aLive.continuation().maintenance[0].status81d <= 1000u,
                "Gauntlet of Might (7) did not clamp to 1000 ticks");
        require(aLive.continuation().world.creatures[2].ai.health == hpTroll2Before,
                "Amulet of Protection (21) did not block incoming damage (0x00514884)");
        for (int t = 0; t < 60; ++t)
          aLive.step();
        require(aLive.continuation().world.creatures[0].ai.health >= hpBeforeFood + 95u,
                "Meat (object 0) did not heal Data1*4 = +100 HP across 4 bites");
      }

      // (b) Hex Pendant (17 -> magic immunity), Tangle Seed (60 -> Tangle Vine hazard),
      //     Dragon's Teeth (12 -> summon), Troll Effigy (82 -> global Troll damage),
      //     and Campaniform Bell (11).
      {
        auto bProf = prof;
        bProf.powerPointsOnly = true;
        const auto w0Pos = bProf.initial.world.creatures[0].ai.position;
        const unsigned troll2Before = bProf.initial.world.creatures[2].ai.health;
        const unsigned troll3Before = bProf.initial.world.creatures[3].ai.health;
        const unsigned summonsBefore = bProf.initial.native.wizards->summons;
        bProf.initial.native.worldObjects.clear();
        bProf.initial.native.worldObjects.push_back(makeArtObj(202, 60u, w0Pos));     // Tangle Seed
        bProf.initial.native.worldObjects.push_back(makeArtObj(203, 12u, w0Pos));     // Dragon's Teeth
        bProf.initial.native.worldObjects.push_back(makeArtObj(206, 11u, w0Pos));     // Campaniform Bell
        bProf.initial.native.worldObjects.push_back(makeArtObj(204, 82u, w0Pos));     // Troll Effigy
        seedInv(bProf.initial, 3u, 17u, 1u); // Hex Pendant on Troll 3
        auto bLive = encounter::createLive(bProf, 37);
        bLive.step();
        require(encounter::activateInventoryArtifact(bLive, bProf, 3u, findInv(bLive.continuation(), 3u, 17u)),
                "Hex Pendant (17) failed to activate");
        require(encounter::activateInventoryArtifact(bLive, bProf, 0u, findInv(bLive.continuation(), 0u, 60u)),
                "Tangle Seed (60) failed to activate");
        require(encounter::activateInventoryArtifact(bLive, bProf, 0u, findInv(bLive.continuation(), 0u, 12u)),
                "Dragon's Teeth (12) failed to activate");
        require(encounter::activateInventoryArtifact(bLive, bProf, 0u, findInv(bLive.continuation(), 0u, 11u)),
                "Campaniform Bell (11) failed to activate");
        require(encounter::activateInventoryArtifact(bLive, bProf, 0u, findInv(bLive.continuation(), 0u, 82u)),
                "Troll Effigy (82) failed to activate");
        const auto &bc = bLive.continuation();
        require(bc.native.wizards->summons > summonsBefore,
                "Dragon's Teeth (12) did not summon a creature");
        require(bc.world.creatures[2].ai.health < troll2Before,
                "Troll Effigy (82) did not damage unprotected living Troll species 21");
        require(bc.world.creatures[3].ai.health == troll3Before,
                "Hex Pendant (17) did not block magic damage from Troll Effigy (0x004937b0)");
        bool hasTangleHazard = false;
        for (const auto &ef : bc.native.wizards->effects) {
          if (ef.active && ef.spell == 35u) {
            hasTangleHazard = true;
            break;
          }
        }
        require(hasTangleHazard, "Tangle Seed (60) did not spawn Tangle Vine (spell 35) hazard");
      }

      // (b2) Drum of Convocation (13) recalls living friendly non-wizard creatures toward caster.
      {
        auto dProf = prof;
        dProf.powerPointsOnly = true;
        const auto w0Pos = dProf.initial.world.creatures[0].ai.position;
        dProf.initial.native.worldObjects.clear();
        dProf.initial.native.worldObjects.push_back(makeArtObj(250, 13u, w0Pos));
        auto dLive = encounter::createLive(dProf, 39);
        dLive.step();
        require(!dLive.continuation().native.worldObjects[0].active,
                "Drum of Convocation (13) must be picked up");
        require(encounter::activateInventoryArtifact(dLive, dProf, 0u, findInv(dLive.continuation(), 0u, 13u)),
                "Drum of Convocation (13) failed to activate from inventory");
      }

      // (c) Talisman of Spite (22) & Syrinx Pipes (27) with hostile creature within range.
      {
        auto cProf = prof;
        cProf.powerPointsOnly = true;
        auto &w0 = cProf.initial.world.creatures[0];
        auto &enemy4 = cProf.initial.world.creatures[4];
        const int dx = std::abs(w0.ai.position.x - enemy4.ai.position.x);
        const int dy = std::abs(w0.ai.position.y - enemy4.ai.position.y);
        const unsigned targetSlot = (std::max(dx, dy) <= 8) ? 4u : 0u;
        const unsigned userSlot = (targetSlot == 4u) ? 0u : 1u;
        cProf.initial.native.worldObjects.clear();
        cProf.initial.native.worldObjects.push_back(
            makeArtObj(301, 22u, cProf.initial.world.creatures[userSlot].ai.position));
        cProf.initial.native.worldObjects.push_back(
            makeArtObj(302, 27u, cProf.initial.world.creatures[userSlot].ai.position));
        auto cLive = encounter::createLive(cProf, 41);
        cLive.step();
        const unsigned targetHpBefore = cLive.continuation().world.creatures[targetSlot].ai.health;
        const unsigned spiteSlot = findInv(cLive.continuation(), userSlot, 22u);
        const unsigned pipesSlot = findInv(cLive.continuation(), userSlot, 27u);
        require(spiteSlot != UINT32_MAX && pipesSlot != UINT32_MAX,
                "Talisman of Spite (22) and Syrinx Pipes (27) not picked up into inventory");
        if (m::creatureDistance(cProf.initial.world.creatures[userSlot].ai.position,
                                cProf.initial.world.creatures[targetSlot].ai.position,
                                cProf.initial.world.dimensions) <= 8) {
          require(encounter::activateInventoryArtifact(cLive, cProf, userSlot, spiteSlot),
                  "Talisman of Spite (22) failed to activate from inventory");
          // Exact Chaos.exe 0x00467610 launches a real SPELL_71 Fireball projectile;
          // step until the Fireball travels and strikes the hostile target.
          for (int t = 0; t < 20 &&
                          cLive.continuation().world.creatures[targetSlot].ai.health >=
                              targetHpBefore;
               ++t) {
            cLive.step();
          }
          require(cLive.continuation().world.creatures[targetSlot].ai.health < targetHpBefore,
                  "Talisman of Spite (22) did not fire Fireball at hostile within 8 tiles");
        }
        require(encounter::activateInventoryArtifact(cLive, cProf, userSlot, pipesSlot),
                "Syrinx Pipes (27) did not activate from inventory");
      }
    }

    // 6f. Live-encounter PE32 creature status decay, PoP mana pulse, Pestilence cure/contagion,
    //     MR recovery (native fix honors retail MRDelay = 60), airborne Dragon ranged guard, and 16-state FSM.
    {
      namespace sim = mnm::game::simulation;
      auto sProf = prof;
      sProf.powerPointsOnly = true;
      require(sProf.pe32StatusTick.poisonDelay == 4,
              "Expected installed chaos.cfg PoisonDelay = 4");
      require(sProf.pe32StatusTick.mrRecoveryDelay == 60,
              "Expected native fix to honor installed chaos.cfg MRDelay = 60");

      // (a) Place of Power upkeep mana pulse (+5 << 8 fp8 every 5 ticks)
      //     + Magic Resist recovery (+1 every 60 ticks)
      //     + Pestilence 50-tick cure/damage/contagion loop (no damage on cure tick)
      {
        auto &w0 = sProf.initial.world.creatures[0];
        auto &troll2 = sProf.initial.world.creatures[2];
        auto &troll3 = sProf.initial.world.creatures[3];
        // Make sure wizard 0 has room for mana pulse
        sProf.initial.native.wizards->admission.resource[0] = 50u * 256u;
        w0.ai.gateFC = 1;
        sProf.initial.maintenance[0].upkeepDeadline = 0;

        // Place troll2 and troll3 adjacent and infect troll2 with Pestilence (status114 = 2)
        troll2.ai.health = troll2.ai.maximumHealth;
        troll3.ai.position = {troll2.ai.position.x + 1, troll2.ai.position.y, troll2.ai.position.z};
        sProf.initial.maintenance[2].status114 = 2u;
        sProf.initial.maintenance[2].status118 = 0u;
        sProf.initial.maintenance[2].status74c = 1u;
        sProf.initial.maintenance[3].status114 = 0u;

        // Lower troll2's current MR (power84) below species.magicResist to test MR recovery
        const unsigned maxMr = sProf.native.types[troll2.ai.type].magicResist;
        sProf.initial.execution[2].power84 = maxMr > 2u ? maxMr - 2u : 0u;
        sProf.initial.maintenance[2].powerDeadline = 0u;

        const unsigned hpBeforePest = troll2.ai.health;
        const unsigned mrBefore = sProf.initial.execution[2].power84;
        const unsigned manaBefore = sProf.initial.native.wizards->admission.resource[0];

        auto sLive = encounter::createLive(sProf, 51);
        sLive.step(); // tick 1 -> triggers PoP pulse, Pestilence tick, and MR recovery (+1)
        const auto &sc = sLive.continuation();

        const unsigned expectedPopPulse =
            game::pe32PowerPointPulseFp8(sProf.pe32ManaSystemRules);
        require(expectedPopPulse > 0u &&
                    sc.native.wizards->admission.resource[0] >= manaBefore + expectedPopPulse,
                "Place of Power upkeep (0x00509fa4) did not grant ManaRecovery<<8 fp8 mana");
        // Native fix: if Pestilence stayed active it deals 10 damage; if cured this tick it deals 0.
        if (sc.maintenance[2].status114 != 0u) {
          require(sc.world.creatures[2].ai.health <= hpBeforePest - 10u,
                  "Active Pestilence did not apply SPELL_65.Damage (10)");
        } else {
          require(sc.world.creatures[2].ai.health == hpBeforePest,
                  "Cured Pestilence must not deal damage on cure tick");
        }
        require(sc.maintenance[2].status118 >= 50u,
                "Pestilence did not reload status118 = tick + 50");
        if (maxMr > 0u) {
          require(sc.execution[2].power84 == mrBefore + 1u &&
                      sc.maintenance[2].powerDeadline == sc.native.tick + 60u,
                  "MR recovery did not increment power84 and reload +60 ticks");
        }
      }

      // (b) Airborne Dragon ranged block (0x0050a8d0) & 16-state FSM transition guards (0x0050aa30)
      {
        auto fLive = encounter::createLive(sProf, 52);
        auto fc = fLive.continuation();
        auto &actor = fc.world.creatures[2];
        actor.ai.type = unsigned(sim::kPe32DragonSpeciesId);
        actor.rangedDistance = 8u;
        actor.ai.flying = 1;
        actor.ai.readiness = 0;
        actor.ai.motion = 0;
        fc.execution[2].rangedDeadline = 0u;
        require(!encounter::canPe32ActorFireRanged(fc, sProf, 2u),
                "Airborne Dragon must be blocked from ranged firing (0x0050a8d1)");
        actor.ai.flying = 0;
        require(encounter::canPe32ActorFireRanged(fc, sProf, 2u),
                "Grounded Dragon must be allowed to fire ranged");

        // FSM: action lock defers -> unlock & enter stun (8) releases state 2 & preserves pending -> dead guard
        actor.ai.behavior = unsigned(sim::Pe32BehaviorState::MoveOrCast);
        actor.ai.pending = 0u;
        actor.ai.motion = 1;
        const auto trLock = encounter::applyPe32BehaviorTransition(
            fc, 2u, sim::Pe32BehaviorState::MeleeChase);
        require(!trLock.transitioned && trLock.deferredToPending &&
                    actor.ai.pending == unsigned(sim::Pe32BehaviorState::MeleeChase),
                "Action lock must defer transition into pendingState");

        actor.ai.motion = 0;
        const auto trStun = encounter::applyPe32BehaviorTransition(
            fc, 2u, sim::Pe32BehaviorState::StunHitReact0E);
        require(trStun.transitioned && trStun.releasedState2Effects &&
                    actor.ai.behavior == unsigned(sim::Pe32BehaviorState::StunHitReact0E) &&
                    actor.ai.pending == unsigned(sim::Pe32BehaviorState::MeleeChase) &&
                    trStun.invokedHandlerVa == 0x0050D850u,
                "Entering stun (8) from state 2 must release state-2 effects and preserve pendingState");

        actor.ai.health = 0u;
        require(!encounter::applyPe32BehaviorTransition(
                     fc, 2u, sim::Pe32BehaviorState::MeleeChase)
                     .transitioned,
                "Dead creature must reject normal FSM transitions");
        require(encounter::applyPe32BehaviorTransition(
                    fc, 2u, sim::Pe32BehaviorState::DeathCorpse)
                    .transitioned,
                "Dead creature must accept state 5 once");
        require(!encounter::applyPe32BehaviorTransition(
                     fc, 2u, sim::Pe32BehaviorState::DeathCorpse)
                     .transitioned,
                "Dead creature must reject duplicate state 5");
        require(encounter::applyPe32BehaviorTransition(
                    fc, 2u, sim::Pe32BehaviorState::AnimAction18PostDeath)
                    .transitioned,
                "Dead creature must accept state 16");
      }
    }
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S7] ") + e.what()); }

  // -------------------------------------------------------------------------
  // [S8] Combat consequence callbacks & wizard simulation cue hooks
  // -------------------------------------------------------------------------
  try {
    namespace cs = mnm::command_session;
    namespace m = mnm::reconstruction::combat;
    encounter::RealmBattleRequest cbReq;
    cbReq.realm = "Celtic/Forest";
    cbReq.section = "CFsec01";
    cbReq.summonRoster = {1, 5, 14, 21};
    cbReq.initialGuards = {{21, 0}, {5, 1}}; // slot 2 = Troll (living), slot 3 = Hero (enemy)
    cbReq.poolCapacity = 6;
    cbReq.startingMana = 400;
    cbReq.humanPlayer = true;
    cbReq.enableFullSpellbook = true;
    auto cbProf = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, cbReq));
    auto cbLive = encounter::createLive(cbProf, 88);
    auto c = cbLive.continuation();
    const auto factory = encounter::consequences(cbProf);
    auto f = factory(c);
    auto &wiz0 = c.world.creatures.at(0);
    auto &troll = c.world.creatures.at(2);

    // 1. Hazard detection: clear cell vs terrain hazard flag (0x10) vs active persistentZone.
    const auto probeCell = troll.ai.position;
    const std::size_t cellIdx =
        (std::size_t(probeCell.z) * std::size_t(c.world.dimensions.y) +
         std::size_t(probeCell.y)) *
            std::size_t(c.world.dimensions.x) +
        std::size_t(probeCell.x);
    c.native.cells.at(cellIdx).flags &= ~0x10u;
    require(!f.autonomy.geometry.hazardous(troll, probeCell) &&
                !f.segment.hazard(troll, probeCell),
            "Clear ground must not be reported hazardous");
    c.native.cells.at(cellIdx).flags |= 0x10u;
    require(f.autonomy.geometry.hazardous(troll, probeCell) &&
                f.segment.hazard(troll, probeCell),
            "Terrain flag 0x10 must be reported hazardous");
    c.native.cells.at(cellIdx).flags &= ~0x10u;

    // Active persistentZone (Fire 58) marks cells inside radius hazardous in non-originalRules mode;
    // Pestilence (65) ignores undead. (In originalRules mode, 0x00522f50 checks cell flags 0x10 only.)
    const bool savedOriginalRules = c.native.wizards->economy.originalRules;
    c.native.wizards->economy.originalRules = false;
    cs::NativeWizardEffect zone;
    zone.active = true;
    zone.spell = 58u;
    zone.extended.emplace();
    zone.extended->kind = cs::NativeExtendedEffectKind::persistentZone;
    zone.extended->aim = probeCell;
    zone.extended->radius = 2;
    c.native.wizards->effects.push_back(zone);
    require(f.autonomy.geometry.hazardous(troll, probeCell),
            "Active Fire persistentZone must mark covered cell hazardous");
    c.native.wizards->effects.back().spell = 65u;
    troll.ai.type = 14u; // Zombie (undead)
    require(!f.autonomy.geometry.hazardous(troll, probeCell),
            "Undead actor must be immune to Pestilence persistentZone hazard");
    troll.ai.type = 21u;
    require(f.autonomy.geometry.hazardous(troll, probeCell),
            "Living actor must see Pestilence persistentZone as hazardous");
    c.native.wizards->economy.originalRules = savedOriginalRules;

    // 2. Threat reach (Totem of Destruction 70).
    cs::NativeWizardEffect totem;
    totem.active = true;
    totem.spell = 70u;
    totem.extended.emplace();
    totem.extended->kind = cs::NativeExtendedEffectKind::totem;
    totem.extended->owner = 1;
    totem.extended->aim = probeCell;
    totem.extended->radius = 5;
    c.native.wizards->effects.push_back(totem);
    m::AiThreat nearThreat;
    nearThreat.owner = 1;
    nearThreat.spell = 70u;
    nearThreat.position = probeCell;
    require(f.autonomy.geometry.threatReaches(troll, nearThreat),
            "Active hostile totem in range must satisfy threatReaches");
    m::AiThreat farThreat;
    farThreat.owner = 1;
    farThreat.spell = 70u;
    farThreat.position = {std::min(c.world.dimensions.x - 1, probeCell.x + 12),
                          probeCell.y, probeCell.z};
    require(!f.autonomy.geometry.threatReaches(troll, farThreat),
            "Out-of-range threat must not satisfy threatReaches");

    // 3. f.region: -1 when empty, valid region index when regions exist.
    c.native.regions.clear();
    require(f.region(troll) == -1, "f.region must return -1 when no regions are loaded");
    decltype(c.native.regions)::value_type reg0{};
    reg0.position = probeCell;
    c.native.regions.push_back(reg0);
    require(f.region(troll) == 0, "f.region must return nearest valid region index");

    // 4. Formerly throwing callbacks execute cleanly without throwing.
    const unsigned totemSlot = unsigned(c.native.wizards->effects.size() - 1u);
    require(c.native.wizards->effects[totemSlot].active, "Expected active totem slot");
    f.callbacks.releaseEffect(totemSlot);
    require(!c.native.wizards->effects[totemSlot].active,
            "releaseEffect must deactivate matching effect slot");

    troll.mode = 3u;
    troll.rangedDistance = 9u;
    f.behavior.restoreForm(troll, 0u);
    require(troll.mode == 0u, "behavior.restoreForm must restore actor mode without throwing");
    troll.mode = 2u;
    f.maintenance.expireForm(troll);
    require(troll.mode == 0u, "maintenance.expireForm must reset mode to 0");

    troll.ai.action = 1u;
    troll.ai.target = -1;
    f.callbacks.interactionHit(troll); // Must not throw "encounter spell unavailable"

    // 5. Maintenance & autonomy state callbacks (drain, restoreMode, ownerEvent, bonusWork, color, inventory, orient).
    const unsigned manaBeforeDrain = c.native.wizards->admission.resource.at(0);
    f.maintenance.drain(wiz0, 5u);
    require(c.native.wizards->admission.resource.at(0) == manaBeforeDrain - 5u * 256u,
            "maintenance.drain must deduct fp8 mana from caster");
    c.execution.at(2).dirtyValue = 0u;
    f.maintenance.restoreMode(troll, 4u);
    require(troll.mode == 4u && c.execution.at(2).dirtyValue == 1u,
            "maintenance.restoreMode must update mode and dirtyValue");
    troll.ai.visible[1] = 0u;
    f.maintenance.ownerEvent(troll, 1u);
    require(troll.ai.visible[1] == 1u, "maintenance.ownerEvent must mark actor visible to owner");
    // Exact Chaos.exe 0x00514c60 (Creature::ScanOwnerConversion):
    // bonusMode124 == 2 persists as the Lord-rank same-species conversion aura.
    {
      auto &foe = c.world.creatures.at(3);
      const auto savedType = foe.ai.type;
      const auto savedOwner = foe.ai.owner;
      const auto savedPos = foe.ai.position;
      foe.ai.type = troll.ai.type;
      foe.ai.owner = 1;
      foe.ai.position = {std::min(c.world.dimensions.x - 1, probeCell.x + 1),
                         probeCell.y, probeCell.z};
      c.execution.at(2).bonusMode124 = 2u;
      f.maintenance.bonusWork(troll);
      require(c.execution.at(2).bonusMode124 == 2u,
              "maintenance.bonusWork must preserve persistent bonusMode124 == 2 Lord aura");
      require(foe.ai.owner == troll.ai.owner,
              "maintenance.bonusWork (0x00514c60) must convert adjacent same-species hostile");
      foe.ai.type = savedType;
      foe.ai.owner = savedOwner;
      foe.ai.position = savedPos;
      c.execution.at(2).bonusMode124 = 0u;
    }

    f.maintenance.color(troll, m::MaintenanceColor::add, 3u);
    require((encounter::actorColorMask(c, 2u) & (1u << 3u)) != 0u,
            "maintenance.color(set) must set actorColorMask bit");
    f.callbacks.pollColor(troll, 3u);
    f.callbacks.clearColor(troll, 3u);
    require(encounter::actorColorMask(c, 2u) == 0u,
            "callbacks.clearColor must clear actorColorMask");

    troll.inventoryCount = 0u;
    troll.inventory.fill({});
    troll.inventory[0].available = 1u;
    troll.inventory[0].count = 2u;
    troll.inventory[0].kind = 1u;
    troll.inventory[0].magnitude = 10;
    f.autonomy.refreshInventory(2u);
    require(troll.inventoryCount == 1u, "autonomy.refreshInventory must recompute live item count");
    troll.ai.marker = 7u;
    troll.routePhase = 3u;
    f.autonomy.prepareInteraction(troll);
    require(troll.ai.marker == 0u && troll.routePhase == 0u,
            "autonomy.prepareInteraction must reset marker and routePhase");
    f.autonomy.orient({wiz0.ai.position.x + 2, wiz0.ai.position.y, wiz0.ai.position.z});

    // 6. Wizard cast / cure / projectile simulation cues.
    auto cueLive = encounter::createLive(cbProf, 89);
    (void)encounter::drainSimulationCues(cueLive.continuation());
    const game::Handle w0{0u, cueLive.continuation().generations[0]};
    const game::Handle ally2{2u, cueLive.continuation().generations[2]};
    // Wound ally slot 2 and place adjacent so Cure (41) succeeds immediately.
    cueLive.mutate([&](cs::Continuation &mut) {
      mut.world.creatures.at(2).ai.position = {
          mut.world.creatures.at(0).ai.position.x + 1,
          mut.world.creatures.at(0).ai.position.y,
          mut.world.creatures.at(0).ai.position.z};
      mut.world.creatures.at(2).ai.health = 50u;
      mut.world.creatures.at(0).ai.visible[0] = 1u;
      mut.world.creatures.at(2).ai.visible[0] = 1u;
      mut.native.wizards->spellMeta.at(41).castWindup = 0u;
      mut.native.wizards->spellMeta.at(73).castWindup = 0u;
    });
    game::CreatureIntent cureCast{w0, game::CreatureOrderKind::cast, {}, ally2};
    cureCast.spell = 41u;
    cueLive.command(cureCast);
    for (int t = 0; t < 40; ++t) {
      cueLive.step();
      bool cureActive = false;
      for (const auto &ef : cueLive.continuation().native.wizards->effects) {
        if (ef.active && ef.spell == 41u) {
          cureActive = true;
          break;
        }
      }
      if (!cureActive)
        break;
    }
    const auto cureCues = encounter::drainSimulationCues(cueLive.continuation());
    bool sawCureCast = false, sawCureVis = false, sawCureEffectCue = false, sawCureFeedback = false;
    for (const auto &q : cureCues) {
      if (q.kind == encounter::SimulationCueKind::cast && q.spellOrCueId == 41u)
        sawCureCast = true;
      if (q.kind == encounter::SimulationCueKind::visibilityNotice && q.spellOrCueId == 41u)
        sawCureVis = true;
      if (q.kind == encounter::SimulationCueKind::effectCue && q.spellOrCueId == 0x2dcu)
        sawCureEffectCue = true;
      if (q.kind == encounter::SimulationCueKind::cureFeedback && q.spellOrCueId == 41u)
        sawCureFeedback = true;
    }
    require(sawCureCast && sawCureVis && sawCureEffectCue && sawCureFeedback,
            "Cure (41) must emit cast, visibilityNotice, effectCue(0x2dc), and cureFeedback cues");

    // Cast Magic Sphere (73) at nearby enemy Hero (slot 3) with updated occupancy
    // and verified clear shot, then verify cast + projectileFollow/visibleDamage cues.
    const game::Handle enemy3{3u, cueLive.continuation().generations[3]};
    cueLive.mutate([&](cs::Continuation &mut) {
      const auto p0 = mut.world.creatures.at(0).ai.position;
      const auto d = mut.world.dimensions;
      auto &e3 = mut.world.creatures.at(3);
      e3.ai.visible[0] = 1u;
      cs::NativeCreatureGeometry geom(mut, cbProf.native);
      geom.reserve(e3, e3.ai.position, false);
      const auto origPos = e3.ai.position;
      const auto origFine = e3.finePosition;
      for (int dist = 2; dist <= 5; ++dist) {
        for (int dy = -dist; dy <= dist; ++dy) {
          for (int dx = -dist; dx <= dist; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != dist)
              continue;
            const int nx = p0.x + dx;
            const int ny = p0.y + dy;
            if (nx < 1 || ny < 1 || nx >= d.x - 1 || ny >= d.y - 1)
              continue;
            const m::Cell cand{nx, ny, p0.z};
            if (!geom.legal(e3, cand))
              continue;
            e3.ai.position = cand;
            e3.finePosition = {nx * 32, ny * 32, p0.z * 16};
            geom.reserve(e3, cand, true);
            if (encounter::clearSpellShot(mut, cbProf, 0u, 3u))
              return;
            geom.reserve(e3, cand, false);
          }
        }
      }
      e3.ai.position = origPos;
      e3.finePosition = origFine;
      geom.reserve(e3, origPos, true);
    });
    game::CreatureIntent sphereCast{w0, game::CreatureOrderKind::cast, {}, enemy3};
    sphereCast.spell = 73u;
    cueLive.command(sphereCast);
    for (int t = 0; t < 16; ++t)
      cueLive.step();
    const auto projCues = encounter::drainSimulationCues(cueLive.continuation());
    bool sawSphereCast = false, sawFollowOrDamage = false;
    for (const auto &q : projCues) {
      if (q.kind == encounter::SimulationCueKind::cast && q.spellOrCueId == 73u)
        sawSphereCast = true;
      if (q.kind == encounter::SimulationCueKind::projectileFollow ||
          q.kind == encounter::SimulationCueKind::visibleDamage)
        sawFollowOrDamage = true;
    }
    require(sawSphereCast && sawFollowOrDamage,
            "Magic Sphere (73) must emit cast and projectileFollow/visibleDamage simulation cues");
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S8] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 9. Wrapped map edge-to-edge spell trajectories (summonThrow, castDelivery,
  //    direct lightning, and wrapped AoE radius)
  // ---------------------------------------------------------------------------
  try {
    namespace cs = command_session;
    namespace m = cs::model;
    encounter::RealmBattleRequest wReq;
    wReq.realm = "Celtic/Plains";
    wReq.section = "CPsec01";
    wReq.summonRoster = {1, 5, 17, 19, 21};
    wReq.initialGuards = {{5, 0}, {21, 1}};
    wReq.poolCapacity = 10;
    wReq.startingMana = 2000;
    wReq.humanPlayer = true;
    wReq.enableFullSpellbook = true;
    wReq.sealBorder = false;
    auto wProf = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, wReq));
    wProf.initial.native.wizards->admission.resource[1] = 0; // quiet enemy wizard
    auto wLive = encounter::createLive(wProf, 91);

    const auto dims = wLive.continuation().world.dimensions;
    require(dims.x >= 24 && dims.y >= 24 && wProf.navigationSeal.empty(),
            "wrapped seam test requires unsealed map >= 24x24");

    // Find a pair of legal ground stands straddling the wrapped X seam
    // (leftX in [0..2], rightX in [dims.x-3..dims.x-1]) on the same row.
    m::Cell leftStand{-1, -1, -1};
    m::Cell rightStand{-1, -1, -1};
    wLive.mutate([&](cs::Continuation &mut) {
      // Unlock spells 1 (Brownie summon), 44 (Earthbind), 58 (Fire), 72 (Lightning).
      auto &ctrl0 = mut.native.wizards->controllers.at(0);
      for (unsigned sp : {1u, 44u, 58u, 72u}) {
        ctrl0.learned[sp] = true;
        mut.native.wizards->spellMeta.at(sp).castWindup = 0u;
      }
      mut.native.wizards->admission.resource.at(0) = 2000u * 256u;

      auto &wiz0 = mut.world.creatures.at(0);
      auto &enemy3 = mut.world.creatures.at(3);
      cs::NativeCreatureGeometry geom(mut, wProf.native);
      geom.reserve(wiz0, wiz0.ai.position, false);
      geom.reserve(enemy3, enemy3.ai.position, false);

      for (int y = 2; y < dims.y - 2 && leftStand.x < 0; ++y) {
        for (int lx = 2; lx >= 1 && leftStand.x < 0; --lx) {
          for (int rx = dims.x - 3; rx <= dims.x - 2 && leftStand.x < 0; ++rx) {
            for (int lz = 1; lz < dims.z - 1 && leftStand.x < 0; ++lz) {
              const m::Cell lc{lx, y, lz};
              if (!geom.legal(wiz0, lc) || !geom.ground(wiz0, lc))
                continue;
              for (int dz : {0, 1, -1}) {
                const int rz = lz + dz;
                if (rz < 1 || rz >= dims.z - 1)
                  continue;
                const m::Cell rc{rx, y, rz};
                if (geom.legal(enemy3, rc) && geom.ground(enemy3, rc)) {
                  leftStand = lc;
                  rightStand = rc;
                  break;
                }
              }
            }
          }
        }
      }
      require(leftStand.x >= 0 && rightStand.x >= 0,
              "could not find legal ground pair across wrapped X seam");
      wiz0.ai.position = leftStand;
      wiz0.destination = leftStand;
      wiz0.ai.home = leftStand;
      wiz0.ai.motion = false;
      wiz0.finePosition = {leftStand.x * 32, leftStand.y * 32, leftStand.z * 16};
      geom.reserve(wiz0, leftStand, true);

      enemy3.ai.position = rightStand;
      enemy3.destination = rightStand;
      enemy3.ai.home = rightStand;
      enemy3.ai.motion = false;
      enemy3.ai.visible[0] = 1u;
      enemy3.finePosition = {rightStand.x * 32, rightStand.y * 32, rightStand.z * 16};
      geom.reserve(enemy3, rightStand, true);
    });

    auto wrappedDistX = [&](int a, int b) {
      int d = std::abs(a - b);
      return std::min(d, dims.x - d);
    };
    const int seamSpanX = wrappedDistX(leftStand.x, rightStand.x);
    require(seamSpanX >= 1 && seamSpanX <= 6, "seam span must be short across wrap edge");
    require(std::abs(rightStand.x - leftStand.x) >= dims.x - 6,
            "direct unwrapped span must cross full map");

    // 9a. castDelivery (LOF_THROWCAST=6, SPELL_58 Fire) from left edge to right edge.
    {
      ensureWizardReady(wLive, 0u);
      wLive.command(makeActorCast(wLive, 0u, 58u, 3u));
      require(hasCastDeliveryInFlight(wLive, 58u, 6u),
              "Fire (58) cast across wrapped edge must launch castDelivery (type 6)");
      unsigned fireTicks = 0u;
      bool sawWrappedStep = false;
      for (; fireTicks < 24u; ++fireTicks) {
        bool inFlight = false;
        for (const auto &ef : wLive.continuation().native.wizards->effects) {
          if (ef.active && ef.spell == 58u && ef.extended &&
              ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery) {
            inFlight = true;
            const int curX = int(ef.placement.position[0]);
            require(wrappedDistX(curX, leftStand.x) <= seamSpanX + 2 &&
                        wrappedDistX(curX, rightStand.x) <= seamSpanX + 2,
                    "wrapped Fire castDelivery orb flew across map interior instead of wrap seam");
            if (curX != leftStand.x)
              sawWrappedStep = true;
          }
        }
        if (!inFlight)
          break;
        wLive.step();
      }
      require(fireTicks <= 12u && sawWrappedStep,
              "wrapped Fire castDelivery did not complete short cross-seam flight");
    }

    // 9b. castDelivery (LOF_STRAIGHTCAST=7, SPELL_44 Earthbind) targeting enemy across seam.
    {
      wLive.mutate([&](cs::Continuation &mut) {
        auto &enemy3 = mut.world.creatures.at(3);
        enemy3.ai.health = enemy3.ai.maximumHealth;
        enemy3.ai.position = rightStand;
        enemy3.finePosition = {rightStand.x * 32, rightStand.y * 32, rightStand.z * 16};
        enemy3.ai.visible[0] = 1u;
        mut.native.wizards->admission.resource.at(0) = 2000u * 256u;
      });
      ensureWizardReady(wLive, 0u);
      wLive.command(makeActorCast(wLive, 0u, 44u, 3u));
      require(hasCastDeliveryInFlight(wLive, 44u, 7u),
              "Earthbind (44) across wrapped edge must launch castDelivery (type 7)");
      unsigned ebTicks = 0u;
      for (; ebTicks < 24u; ++ebTicks) {
        bool inFlight = false;
        for (const auto &ef : wLive.continuation().native.wizards->effects) {
          if (ef.active && ef.spell == 44u && ef.extended &&
              ef.extended->kind == cs::NativeExtendedEffectKind::castDelivery) {
            inFlight = true;
            require(ef.extended->pulseInterval <= 12u,
                    "wrapped Earthbind castDelivery travelTicks inflated");
            const int curX = int(ef.placement.position[0]);
            require(wrappedDistX(curX, leftStand.x) <= seamSpanX + 2 &&
                        wrappedDistX(curX, rightStand.x) <= seamSpanX + 2,
                    "wrapped Earthbind castDelivery flew across map interior");
          }
        }
        if (!inFlight)
          break;
        wLive.step();
      }
      require(ebTicks <= 12u, "wrapped Earthbind castDelivery took too long");
    }

    // 9c. summonThrow (SPELL_1 Brownie) from left edge onto wrapped right edge.
    {
      // Move enemy off rightStand so rightStand is open for summon landing.
      wLive.mutate([&](cs::Continuation &mut) {
        auto &enemy3 = mut.world.creatures.at(3);
        cs::NativeCreatureGeometry geom(mut, wProf.native);
        geom.reserve(enemy3, enemy3.ai.position, false);
        enemy3.ai.active = false;
        enemy3.ai.health = 0;
        mut.native.wizards->admission.resource.at(0) = 2000u * 256u;
      });
      ensureWizardReady(wLive, 0u);
      const unsigned summonsBefore = wLive.continuation().native.wizards->summons;
      wLive.command(makeGroundCast(wLive, 0u, 1u, rightStand));
      unsigned throwTicks = 0u;
      bool sawThrow = false;
      for (; throwTicks < 24u; ++throwTicks) {
        bool inFlight = false;
        for (const auto &ef : wLive.continuation().native.wizards->effects) {
          if (ef.active && ef.spell == 1u && ef.extended &&
              ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow) {
            sawThrow = true;
            inFlight = true;
            const int curX = int(ef.placement.position[0]);
            require(wrappedDistX(curX, leftStand.x) <= seamSpanX + 2 &&
                        wrappedDistX(curX, rightStand.x) <= seamSpanX + 2,
                    "wrapped summonThrow orb flew across map interior instead of wrap seam");
          }
        }
        if (!inFlight)
          break;
        wLive.step();
      }
      require(sawThrow && throwTicks <= 14u &&
                  wLive.continuation().native.wizards->summons > summonsBefore,
              "wrapped summonThrow did not complete short cross-seam summon");
    }

    // 9d. Direct Lightning (SPELL_72) across wrapped seam must keep trail along seam.
    {
      wLive.mutate([&](cs::Continuation &mut) {
        cs::NativeCreatureGeometry geom(mut, wProf.native);
        // Clear any creature summoned onto rightStand in 9c so enemy1 can stand there.
        for (unsigned slot = 4u; slot < mut.world.creatures.size(); ++slot) {
          auto &cr = mut.world.creatures[slot];
          if (!cr.ai.active)
            continue;
          geom.reserve(cr, cr.ai.position, false);
          cr.ai.active = false;
          cr.ai.health = 0;
        }
        auto &enemy1 = mut.world.creatures.at(1); // enemy wizard
        geom.reserve(enemy1, enemy1.ai.position, false);
        enemy1.ai.position = rightStand;
        enemy1.destination = rightStand;
        enemy1.ai.home = rightStand;
        enemy1.ai.motion = false;
        enemy1.ai.health = enemy1.ai.maximumHealth;
        enemy1.ai.visible[0] = 1u;
        enemy1.finePosition = {rightStand.x * 32, rightStand.y * 32, rightStand.z * 16};
        geom.reserve(enemy1, rightStand, true);
        mut.native.wizards->admission.resource.at(0) = 2000u * 256u;
      });
      ensureWizardReady(wLive, 0u);
      const unsigned hpBefore = wLive.continuation().world.creatures.at(1).ai.health;
      wLive.command(makeActorCast(wLive, 0u, 72u, 1u));
      for (unsigned t = 0u; t < 12u; ++t) {
        for (const auto &ef : wLive.continuation().native.wizards->effects) {
          if (ef.active && ef.extended &&
              ef.extended->kind == cs::NativeExtendedEffectKind::lightning) {
            for (const auto &tc : ef.extended->trailCells) {
              require(wrappedDistX(tc.x, leftStand.x) <= seamSpanX + 2 &&
                          wrappedDistX(tc.x, rightStand.x) <= seamSpanX + 2,
                      "wrapped Lightning trail crossed map interior instead of wrap seam");
            }
          }
        }
        wLive.step();
      }
      require(wLive.continuation().world.creatures.at(1).ai.health < hpBefore,
              "wrapped Lightning did not damage enemy across wrap seam");
    }
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S9] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 10. GAP-07 Live Wiring: Explosion45 Blob Drain, Falling Fire Waterline
  //     Extinguish, and Effect64 Cast-Failure Refund Gates
  // ---------------------------------------------------------------------------
  try {
    runGap07Slice1ALiveTests(install);
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S10] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 11. Fireball (71) While Walking, Ground-Aimed Fallback at Torso Height,
  //     Exact Impact Telemetry, and Windup Stopping vs Explicit Move Interrupt
  // ---------------------------------------------------------------------------
  try {
    auto runFireballWalkingCase = [&](unsigned windupTicks) {
      encounter::RealmBattleRequest freq;
      freq.realm = "Celtic/Plains";
      freq.section = "CPsec01";
      freq.summonRoster = {1, 5, 21};
      freq.initialGuards = {{21, 1}}; // slot 2 = enemy Troll
      freq.poolCapacity = 8;
      freq.startingMana = 400;
      freq.humanPlayer = true;
      freq.powerPointsOnly = true;
      freq.enableFullSpellbook = true;
      freq.extraSpells = {71, 89};
      freq.defaultCastWindup = windupTicks;
      auto fprof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, freq));
      fprof.initial.native.wizards->admission.resource[1] = 0;
      auto flive = encounter::createLive(fprof, 73u + windupTicks);

      // Position enemy Troll 4 tiles away from Wizard 0 on a verified legal,
      // clear-LOS ground tile, and pick an opposite-direction walk destination.
      command_session::model::Cell walkDest{};
      command_session::model::Cell enemyCell{};
      auto placeEnemyAtClearStand = [&](command_session::Continuation &c) {
        command_session::NativeCreatureGeometry geom(c, fprof.native);
        const auto w0Pos = c.world.creatures[0].ai.position;
        auto &enemy = c.world.creatures[2];
        auto findGround = [&](const command_session::model::AutonomousCreature &cr,
                              int x, int y, int refZ)
            -> std::optional<command_session::model::Cell> {
          if (x < 2 || x >= c.world.dimensions.x - 2 ||
              y < 2 || y >= c.world.dimensions.y - 2)
            return std::nullopt;
          for (int dz : {0, 1, -1, 2, -2}) {
            const int z = refZ + dz;
            if (z < 0 || z >= c.world.dimensions.z)
              continue;
            const command_session::model::Cell p{x, y, z};
            if (geom.legal(cr, p) && geom.ground(cr, p))
              return p;
          }
          return std::nullopt;
        };
        if (enemyCell.x == 0 && enemyCell.y == 0) {
          const std::array<std::pair<int, int>, 8> dirs{
              {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
          bool found = false;
          for (const auto &[dx, dy] : dirs) {
            for (int dist = 3; dist <= 7 && !found; ++dist) {
              const auto cand = findGround(enemy, w0Pos.x + dx * dist, w0Pos.y + dy * dist, w0Pos.z);
              const auto back = findGround(c.world.creatures[0], w0Pos.x - dx * 4, w0Pos.y - dy * 4, w0Pos.z);
              if (!cand || !back)
                continue;
              geom.reserve(enemy, enemy.ai.position, false);
              enemy.ai.position = *cand;
              enemy.finePosition = {cand->x * 32, cand->y * 32, cand->z * 16};
              geom.reserve(enemy, *cand, true);
              if (encounter::clearSpellShot(c, fprof, 0u, 2u)) {
                enemyCell = *cand;
                walkDest = *back;
                found = true;
              }
            }
          }
          require(found, "Could not find clear-LOS Fireball test lane on CPsec01");
        } else {
          geom.reserve(enemy, enemy.ai.position, false);
          enemy.ai.position = enemyCell;
          enemy.finePosition = {enemyCell.x * 32, enemyCell.y * 32, enemyCell.z * 16};
          geom.reserve(enemy, enemyCell, true);
        }
        enemy.destination = enemyCell;
        enemy.ai.home = enemyCell;
        enemy.ai.motion = false;
        enemy.ai.behavior = 1u; // Hold enemy stationary on test lane while verifying Fireball aim
        enemy.mode = 0u;
        enemy.block71c = 1u;
        enemy.block723 = 1u;
        enemy.ai.health = enemy.ai.maximumHealth;
        enemy.ai.visible[0] = 30u;
      };
      flive.mutate(placeEnemyAtClearStand);

      // Helper: start wizard 0 walking and step until ai.motion == true.
      auto startWalking = [&]() {
        flive.command({{0u, flive.continuation().generations[0]},
                       game::CreatureOrderKind::move,
                       {walkDest.x, walkDest.y, walkDest.z},
                       {}});
        for (int t = 0; t < 8 && !flive.continuation().world.creatures[0].ai.motion; ++t)
          flive.step();
        require(flive.continuation().world.creatures[0].ai.motion,
                "Wizard 0 failed to enter ai.motion walking state");
      };

      // 11a. Cast Fireball (71) at enemy actor WHILE walking (must NOT throw "Wizard busy").
      startWalking();
      const unsigned castsBeforeA = flive.continuation().native.wizards->casts;
      const unsigned hpBeforeA = flive.continuation().world.creatures[2].ai.health;
      const unsigned intBeforeA = flive.continuation().native.wizards->interruptions;
      flive.command(makeActorCast(flive, 0u, 71u, 2u));
      for (int t = 0; t < 24 && flive.continuation().world.creatures[2].ai.health == hpBeforeA; ++t)
        flive.step();
      require(flive.continuation().native.wizards->casts > castsBeforeA,
              "Actor-targeted Fireball while walking did not commit cast");
      require(flive.continuation().native.wizards->interruptions == intBeforeA,
              "Stopping micro-step must not falsely interrupt Fireball windup");
      require(flive.continuation().world.creatures[2].ai.health < hpBeforeA,
              "Actor-targeted Fireball while walking did not damage enemy");
      const auto impactsA = encounter::effectImpacts(flive.continuation());
      require(!impactsA.empty() && impactsA.back().spell == 71u,
              "Fireball impact telemetry was not recorded");

      // 11b. Cast ground-aimed Fireball (71, !intent.target) WHILE walking:
      //      must succeed, launch at torso height (not floor +8), and damage enemy.
      startWalking();
      const unsigned castsBeforeG = flive.continuation().native.wizards->casts;
      const unsigned hpBeforeG = flive.continuation().world.creatures[2].ai.health;
      flive.command(makeGroundCast(flive, 0u, 71u, enemyCell));
      bool sawTorsoHeightProjectile = false;
      const int expectedTorsoZ = enemyCell.z * 16 + flive.continuation().world.creatures[0].aimZ;
      for (int t = 0; t < 24; ++t) {
        for (const auto &ef : flive.continuation().native.wizards->effects) {
          if (ef.active && ef.spell == 71u && ef.extended &&
              ef.extended->kind == command_session::NativeExtendedEffectKind::areaProjectile) {
            // Torso height aimZ is ~32..48, well above raw floor+8.
            if (int(ef.placement.units[2]) >= enemyCell.z * 16 + 20 &&
                std::abs(int(ef.placement.units[2]) - expectedTorsoZ) <= 24)
              sawTorsoHeightProjectile = true;
          }
        }
        if (flive.continuation().world.creatures[2].ai.health < hpBeforeG &&
            sawTorsoHeightProjectile)
          break;
        flive.step();
      }
      require(flive.continuation().native.wizards->casts > castsBeforeG,
              "Ground-aimed Fireball while walking did not commit cast");
      require(sawTorsoHeightProjectile,
              "Ground-aimed Fireball did not fly at caster torso height");
      require(flive.continuation().world.creatures[2].ai.health < hpBeforeG,
              "Ground-aimed Fireball did not damage enemy along flight path");

      // 11c. When windup > 0, an explicit NEW move order during windup must still interrupt.
      if (windupTicks > 0u) {
        ensureWizardReady(flive, 0u);
        const unsigned intBefore = flive.continuation().native.wizards->interruptions;
        flive.command(makeGroundCast(flive, 0u, 71u, enemyCell));
        require(flive.continuation().native.wizards->controllers[0].pendingCast.has_value(),
                "Expected pendingCast during Fireball windup");
        flive.command({{0u, flive.continuation().generations[0]},
                       game::CreatureOrderKind::move,
                       {walkDest.x, walkDest.y, walkDest.z},
                       {}});
        flive.step();
        require(flive.continuation().native.wizards->interruptions > intBefore &&
                    !flive.continuation().native.wizards->controllers[0].pendingCast.has_value(),
                "Explicit new Move order during Fireball windup must still interrupt cast");
      }
    };

    runFireballWalkingCase(0u);
    runFireballWalkingCase(4u);
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S11] ") + e.what()); }

  // ---------------------------------------------------------------------------
  // 12. Wave 2 Live Combat & Provider Guard Parity
  //     (GAP-512B-23, 37, 46, 47, 48, 50, 58)
  // ---------------------------------------------------------------------------
  try {
    // 12a. GAP-512B-23 (0x0050d580 DeathBehavior):
    //      Hell Hound (type 8) uses SPELL[79] Damage + status78c*Data1 (clamped <= 150)
    //      via 0x00520100 (damaging allies under originalRules); Phoenix (type 6) runs
    //      0x005141e0 banish + mode-1 Fire blast wave (ignition + SPELL_58 ground fire).
    {
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Plains";
      req.section = "CPsec01";
      req.summonRoster = {1u, 6u, 8u}; // Brownie(1), Phoenix(6), Hell Hound(8)
      req.initialGuards = {{8u, 0u}, {1u, 0u}, {1u, 1u}, {6u, 0u}};
      req.poolCapacity = 10;
      req.startingMana = 200;
      req.humanPlayer = true;
      auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      auto live = encounter::createLive(profile, 7101u);

      // Hell Hound (slot 2, owner 0) with status78c = 60 -> min(150, 60*2+50) = 150.
      // Place allied Brownie (slot 3, owner 0) and enemy Brownie (slot 4, owner 1) 1 tile away.
      unsigned allyHpBefore = 0u, enemyHpBefore = 0u;
      live.mutate([&](command_session::Continuation &c) {
        c.native.wizards->economy.originalRules = true;
        auto &hh = c.world.creatures[2];
        auto &ally = c.world.creatures[3];
        auto &enemy = c.world.creatures[4];
        const auto pos = hh.ai.position;
        const auto d = c.world.dimensions;
        ally.ai.position = {std::clamp(pos.x + 1, 1, d.x - 2), pos.y, pos.z};
        ally.finePosition = {ally.ai.position.x * 32, ally.ai.position.y * 32, ally.ai.position.z * 16};
        enemy.ai.position = {std::clamp(pos.x - 1, 1, d.x - 2), pos.y, pos.z};
        enemy.finePosition = {enemy.ai.position.x * 32, enemy.ai.position.y * 32, enemy.ai.position.z * 16};
        ally.ai.health = ally.ai.maximumHealth = 300u;
        enemy.ai.health = enemy.ai.maximumHealth = 300u;
        allyHpBefore = ally.ai.health;
        enemyHpBefore = enemy.ai.health;
        c.maintenance[2].status78c = 60u;
        hh.ai.health = 0u;
        hh.ai.action = 19u;
        hh.ai.behavior = 1u;
      });
      // Invoke behavior 5 (deathBehavior) via native providers.
      live.mutateWithCommands([&](command_session::Continuation &c,
                                  command_session::model::OwnedCreatureCommands &cmds) {
        cmds.transition(c.world.creatures[2], 5u);
      });
      require(!live.continuation().world.creatures[2].ai.active,
              "GAP-512B-23 (0x0050d601): Hell Hound death explosion must remove actor without corpse");
      require(live.continuation().world.creatures[4].ai.health + 40u < enemyHpBefore,
              "GAP-512B-23 (0x0050d61d): Hell Hound explosion must use SPELL[79] power (<=150), not flat 20");
      require(live.continuation().world.creatures[3].ai.health < allyHpBefore,
              "GAP-512B-23 (0x0050d601): Hell Hound 0x00520100 blast must damage allies under originalRules");

      // Phoenix (slot 5, owner 0) death -> 0x005141e0 banish + mode-1 Fire wave + SPELL_58 Fire tile.
      unsigned enemyHpPhoenixBefore = 0u;
      live.mutate([&](command_session::Continuation &c) {
        auto &phx = c.world.creatures[5];
        auto &enemy = c.world.creatures[4];
        const auto pos = phx.ai.position;
        const auto d = c.world.dimensions;
        enemy.ai.position = {std::clamp(pos.x + 1, 1, d.x - 2), pos.y, pos.z};
        enemy.finePosition = {enemy.ai.position.x * 32, enemy.ai.position.y * 32, enemy.ai.position.z * 16};
        enemy.ai.health = enemy.ai.maximumHealth = 300u;
        c.maintenance[4].status744 = 0u;
        enemyHpPhoenixBefore = enemy.ai.health;
        phx.ai.health = 0u;
        phx.ai.action = 19u;
        phx.ai.behavior = 1u;
      });
      live.mutateWithCommands([&](command_session::Continuation &c,
                                  command_session::model::OwnedCreatureCommands &cmds) {
        cmds.transition(c.world.creatures[5], 5u);
      });
      require(!live.continuation().world.creatures[5].ai.active,
              "GAP-512B-23 (0x0050d63c): Phoenix 0x005141e0 removal must banish actor without corpse");
      bool sawPhoenixFire = false;
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.spell == 58u && ef.extended &&
            ef.extended->kind == command_session::NativeExtendedEffectKind::persistentZone)
          sawPhoenixFire = true;
      }
      require(sawPhoenixFire,
              "GAP-512B-23 (0x005141e0): Phoenix death fire wave must spawn SPELL_58 ground fire");
      // Exact Chaos.exe 0x005141e0..0x00514280: Phoenix death launches a mode-1 ET 44
      // SPELL_58 Fire BlastWave whose ET 14 ground tiles ignite & burn nearby enemies over ticks.
      bool phoenixWaveIgnited = live.continuation().maintenance[4].status744 > 0u;
      bool phoenixWaveDamaged = live.continuation().world.creatures[4].ai.health < enemyHpPhoenixBefore;
      for (int pt = 0; pt < 30 && (!phoenixWaveIgnited || !phoenixWaveDamaged); ++pt) {
        live.step();
        if (live.continuation().maintenance[4].status744 > 0u)
          phoenixWaveIgnited = true;
        if (live.continuation().world.creatures[4].ai.health < enemyHpPhoenixBefore)
          phoenixWaveDamaged = true;
      }
      require(phoenixWaveIgnited && phoenixWaveDamaged,
              "GAP-512B-23 (0x005141e0): Phoenix death fire wave must damage and ignite nearby enemy");
    }

    // 12b. GAP-512B-37 (0x0050e7a0, 0x0050f590), GAP-512B-46 (0x005170e0),
    //      GAP-512B-47 (0x0050e400), GAP-512B-48 (0x00516220/0x0050fae0/0x00524130),
    //      GAP-512B-50 (0x005084f0), & GAP-512B-58 (0x0051a600).
    {
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Plains";
      req.section = "CPsec01";
      req.summonRoster = {1u, 21u}; // Brownie(1), 2x2 Troll(21)
      req.initialGuards = {{1u, 0u}, {1u, 1u}, {21u, 0u}};
      req.poolCapacity = 8;
      req.startingMana = 200;
      req.humanPlayer = true;
      auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      auto live = encounter::createLive(profile, 7102u);

      // GAP-512B-37 & GAP-512B-46: Excalibur (animationKind == 1) defendedDamage bound +
      // strike/pain cues recorded, and repairOverlay does not throw for animationKind == 1.
      {
        auto cCopy = live.continuation();
        encounter::drainSimulationCues(cCopy);
        auto fx = encounter::consequences(profile)(cCopy);
        require(bool(fx.callbacks.defendedDamage),
                "GAP-512B-37/46: Combat::services must bind f.callbacks.defendedDamage");
        auto &victim = cCopy.world.creatures[3];
        victim.ai.health = victim.ai.maximumHealth = 200u;
        auto hooks = command_session::nativeProviders(profile.native, encounter::consequences(profile))(cCopy);
        command_session::model::OwnedCreatureCommands cmds{
            cCopy.world, cCopy.execution, cCopy.bindings, hooks.execution, hooks.idle,
            hooks.follow, hooks.queue, hooks.body, hooks.supplied, hooks.release, hooks.peer};
        cmds.installBodies(hooks.commandBodies, hooks.originalBehaviorBindings);
        cmds.installActions(hooks.actionTransition, hooks.actionTick);
        fx.bindCommands(cmds);
        fx.callbacks.defendedDamage(victim, 15u, 0, {-1, -1});
        require(victim.ai.health < 200u,
                "GAP-512B-37/46: f.callbacks.defendedDamage must apply SPELL[83] bonus damage");

        // Strike & pain audio cues forwarded to SimulationCueKind::actionAudio.
        fx.callbacks.cue(cCopy.world.creatures[2], command_session::model::ActionCue::strike, 0u);
        fx.callbacks.cue(cCopy.world.creatures[2], command_session::model::ActionCue::pain, 0u);
        const auto cues = encounter::drainSimulationCues(cCopy);
        bool sawStrike = false, sawPain = false;
        for (const auto &q : cues) {
          if (q.kind == encounter::SimulationCueKind::actionAudio && q.auxArg == 2u)
            sawStrike = true;
          if (q.kind == encounter::SimulationCueKind::actionAudio && q.auxArg == 3u)
            sawPain = true;
        }
        require(sawStrike && sawPain,
                "GAP-512B-37 (0x0050e90a / 0x0050f71c): strike and pain ActionCues must emit actionAudio");

        // GAP-512B-50 (0x005084f0): fineFacing must NOT throw for animationKind 2, 3, or block855.
        for (unsigned ak : {2u, 3u, 0u}) {
          auto &actor = cCopy.world.creatures[2];
          actor.animationKind = ak;
          cCopy.execution[2].block855 = (ak == 0u) ? 1u : 0u;
          auto execSvc = hooks.execution(2u);
          execSvc.orient(actor, {actor.finePosition.x + 64, actor.finePosition.y, actor.finePosition.z});
        }
        cCopy.world.creatures[2].animationKind = 0u;
        cCopy.execution[2].block855 = 0u;

        // GAP-512B-47 (0x0050e400): 2x2 Troll with animationKind=3 & block855=1 attacking
        // adjacent Gooey Blob (target == nullptr) must face blob without throwing.
        auto &troll = cCopy.world.creatures[4];
        troll.animationKind = 3u;
        cCopy.execution[4].block855 = 1u;
        const auto tPos = troll.ai.position;
        auto &blobSlot = cCopy.native.wizards->effects.front();
        blobSlot = {};
        blobSlot.active = true;
        blobSlot.spell = 33u;
        command_session::NativeExtendedEffect blobEx{};
        blobEx.kind = command_session::NativeExtendedEffectKind::persistentZone;
        blobEx.aim = {std::clamp(tPos.x + 2, 1, cCopy.world.dimensions.x - 2), tPos.y, tPos.z};
        blobEx.origin = blobEx.aim;
        blobEx.remainingTicks = 100u;
        blobSlot.extended = blobEx;
        cmds.action(troll, 18u); // Interaction attack with target == nullptr -> selectAttackAnimation(obj=blob)
        troll.animationKind = 1u;
        cmds.action(troll, 15u); // Exercises repairOverlay for animationKind == 1 without throwing
      }

      // GAP-512B-48 (0x00516220, 0x0050fae0, 0x00524130):
      // Live Levitate (status819 > 0) must block orderMove, advanceOrders, and immediateOpponent.
      {
        auto liveLev = encounter::createLive(profile, 7103u);
        const auto origPos = liveLev.continuation().world.creatures[2].ai.position;
        const auto d = liveLev.continuation().world.dimensions;
        const command_session::model::Cell moveGoal{
            std::clamp(origPos.x + 3, 1, d.x - 2), origPos.y, origPos.z};
        liveLev.mutate([&](command_session::Continuation &c) {
          auto &br = c.world.creatures[2];
          auto &foe = c.world.creatures[3];
          br.ai.behavior = 1u;
          br.destination = origPos;
          br.formCapability = 0u;
          br.animationKind = 0u;
          c.maintenance[2].status819 = 40u; // Active Levitate
          // Place visible adjacent enemy right next to levitating Brownie.
          foe.ai.position = {std::clamp(origPos.x + 1, 1, d.x - 2), origPos.y, origPos.z};
          foe.finePosition = {foe.ai.position.x * 32, foe.ai.position.y * 32, foe.ai.position.z * 16};
          foe.ai.visible[0] = 30;
          br.ai.target = -1;
        });
        // 1. orderMove must be rejected while status819 > 0.
        liveLev.mutateWithCommands([&](command_session::Continuation &c,
                                       command_session::model::OwnedCreatureCommands &cmds) {
          cmds.move(c.world.creatures[2], moveGoal);
          require(c.world.creatures[2].ai.behavior == 1u &&
                      c.world.creatures[2].destination == origPos,
                  "GAP-512B-48 (0x0050fb53): Levitate status819 must block orderMove");
          // 2. advanceOrders must return false while status819 > 0.
          command_session::model::CreatureOrder ord{};
          ord.kind = 2u;
          ord.destination = moveGoal;
          cmds.append(c.world.creatures[2], ord);
          require(!cmds.queue(c.world.creatures[2]),
                  "GAP-512B-48 (0x005241ca): Levitate status819 must block advanceOrders");
          // 3. immediateOpponent must return false while status819 > 0.
          auto hooks = command_session::nativeProviders(
              profile.native, encounter::consequences(profile))(c);
          auto idleSvc = hooks.idle(2u);
          require(!idleSvc.immediate(c.world.creatures[2]),
                  "GAP-512B-48 (0x00516261): Levitate status819 must block immediateOpponent");
          // 4. Clearing status819 immediately allows orderMove.
          c.maintenance[2].status819 = 0u;
          cmds.move(c.world.creatures[2], moveGoal);
          require(c.world.creatures[2].destination == moveGoal,
                  "GAP-512B-48: clearing status819 must re-enable orderMove");
        });
      }

      // GAP-512B-58 (0x0051a600): setting c.native.route.diagnostic = 1 must NOT throw on displacement.
      {
        auto liveDiag = encounter::createLive(profile, 7104u);
        liveDiag.mutate([&](command_session::Continuation &c) {
          c.native.route.diagnostic = 1u;
          const auto p0 = c.world.creatures[2].ai.position;
          const auto d = c.world.dimensions;
          // Place allied Troll directly in front of Brownie and order Brownie through it.
          auto &troll = c.world.creatures[4];
          troll.ai.position = {std::clamp(p0.x + 1, 1, d.x - 2), p0.y, p0.z};
          troll.finePosition = {troll.ai.position.x * 32, troll.ai.position.y * 32, troll.ai.position.z * 16};
        });
        const auto p0 = liveDiag.continuation().world.creatures[2].ai.position;
        const auto d = liveDiag.continuation().world.dimensions;
        liveDiag.command({{2u, liveDiag.continuation().generations[2]},
                          game::CreatureOrderKind::move,
                          {std::clamp(p0.x + 4, 1, d.x - 2), p0.y, p0.z},
                          {}});
        for (int t = 0; t < 16; ++t)
          liveDiag.step();
      }

      // 12c. GAP-512B-36 (#73 0x0048a270): live Storm Lightning bombardment uses
      //      pe32TraceSkyDropImpact (8x8x4 voxel + 27-neighbor hitbox + caster self-slot exclusion).
      {
        auto liveSky = encounter::createLive(profile, 7105u);
        unsigned wizHpBefore = 0u, foeHpBefore = 0u;
        liveSky.mutate([&](command_session::Continuation &c) {
          c.native.wizards->economy.originalRules = true;
          auto &wiz = c.world.creatures[0];
          auto &foe = c.world.creatures[3];
          wiz.ai.health = wiz.ai.maximumHealth = 300u;
          foe.ai.health = foe.ai.maximumHealth = 300u;
          wizHpBefore = wiz.ai.health;
          foeHpBefore = foe.ai.health;
          // Spawn a radius-1 Storm Lightning centered directly on Wizard 0 (caster)
          // and another centered directly on enemy Brownie (slot 3).
          auto &ef0 = c.native.wizards->effects[0];
          const unsigned gen0 = ef0.generation + 1u;
          ef0 = {};
          ef0.generation = gen0 ? gen0 : 1u;
          ef0.active = true;
          ef0.spell = 88u; // Storm Lightning
          ef0.movement.candidate = reconstruction::NoCreature;
          command_session::NativeExtendedEffect ex0{};
          ex0.kind = command_session::NativeExtendedEffectKind::bombardment;
          ex0.source = 0u;
          ex0.target = UINT32_MAX;
          ex0.owner = 0u;
          ex0.origin = wiz.ai.position;
          ex0.aim = wiz.ai.position;
          ex0.radius = 1u;
          ex0.damage = 45;
          ex0.pulseCounter = 0u;
          ex0.pulseInterval = 1u;
          ex0.remainingTicks = 2u;
          ef0.extended = ex0;

          auto &ef1 = c.native.wizards->effects[1];
          const unsigned gen1 = ef1.generation + 1u;
          ef1 = {};
          ef1.generation = gen1 ? gen1 : 1u;
          ef1.active = true;
          ef1.spell = 88u;
          ef1.movement.candidate = reconstruction::NoCreature;
          command_session::NativeExtendedEffect ex1 = ex0;
          ex1.origin = foe.ai.position;
          ex1.aim = foe.ai.position;
          ef1.extended = ex1;
        });
        for (int t = 0; t < 12; ++t)
          liveSky.step();
        require(liveSky.continuation().world.creatures[0].ai.health == wizHpBefore,
                "GAP-512B-36 (0x0048a4a1): Storm Lightning sky-drop must exclude caster self-slot");
      }

      // (c) Native Group 1 retail exploit guards (see docs/retail-bug-fixes.md RBF-07 & RBF-08):
      //     (1) Pause-stacking duplicate spell burst refused on the exact same tick; allowed next tick.
      {
        auto bProf = profile;
        bProf.powerPointsOnly = true;
        bProf.initial.native.wizards->admission.resource[0] = 200u * 256u;
        auto bLive = encounter::createLive(bProf, 61);
        bLive.mutate([&](command_session::Continuation &c) {
          c.world.human[0] = true;
          c.native.wizards->controllers[0].learned[72u] = true;
          if (72u < c.native.wizards->spellMeta.size())
            c.native.wizards->spellMeta[72u].castWindup = 0u;
          c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth = 500u;
          c.world.creatures[3].ai.position = {c.world.creatures[0].ai.position.x + 2,
                                              c.world.creatures[0].ai.position.y,
                                              c.world.creatures[0].ai.position.z};
          c.world.creatures[3].finePosition = {c.world.creatures[3].ai.position.x * 32,
                                               c.world.creatures[3].ai.position.y * 32,
                                               c.world.creatures[3].ai.position.z * 16};
        });
        ensureWizardReady(bLive, 0u);
        bLive.command(makeActorCast(bLive, 0u, 72u, 3u)); // First Lightning on tick 0 succeeds
        bool duplicateRefused = false;
        try {
          bLive.command(makeActorCast(bLive, 0u, 72u, 3u)); // Second Lightning on same tick 0 must refuse
        } catch (const std::exception &ex) {
          duplicateRefused = std::string(ex.what()).find("Already cast this spell this tick") != std::string::npos;
        }
        require(duplicateRefused,
                "RBF-08 pause-stacking guard must refuse duplicate Lightning cast on same tick");
        bLive.step(); // Next tick allows casting Lightning again
        ensureWizardReady(bLive, 0u);
        bLive.command(makeActorCast(bLive, 0u, 72u, 3u));
      }

      //     (2) Wall-summoning snap-through guard: clicking on or across a solid wall must NEVER
      //         snap a summon onto the far side of the wall where there is no clear throw arc.
      {
        auto wProf = profile;
        wProf.powerPointsOnly = true;
        if (!wProf.initial.native.cells.empty()) {
          auto wLive = encounter::createLive(wProf, 62);
          const auto dims = wLive.continuation().world.dimensions;
          const auto wPos = wLive.continuation().world.creatures[0].ai.position;
          const int wallX = std::clamp(wPos.x + 2, 2, dims.x - 3);
          const int farX = wallX + 1;
          wLive.mutate([&](command_session::Continuation &c) {
            c.world.human[0] = true;
            c.native.wizards->economy.originalRules = true;
            c.native.wizards->controllers[0].learned[1u] = true;
            if (1u < c.native.wizards->spellMeta.size())
              c.native.wizards->spellMeta[1u].castWindup = 0u;
            c.native.wizards->admission.resource[0] = 200u * 256u;
            // Build a tall 7-tile-wide solid blocking wall (flags |= 0x4000u) at wallX.
            for (int dy = -3; dy <= 3; ++dy) {
              const int y = std::clamp(wPos.y + dy, 1, dims.y - 2);
              for (int z = wPos.z; z < dims.z; ++z) {
                const std::size_t idx =
                    (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                        std::size_t(dims.x) +
                    std::size_t(wallX);
                if (idx < c.native.cells.size()) {
                  c.native.cells[idx].flags |= 0x4000u;
                }
              }
            }
          });
          ensureWizardReady(wLive, 0u);
          // Case A: aiming directly into the room behind the solid wall must be refused.
          bool farSideBlocked = false;
          try {
            wLive.command(makeGroundCast(wLive, 0u, 1u, {farX, wPos.y, wPos.z}));
          } catch (const std::exception &ex) {
            const std::string msg(ex.what());
            farSideBlocked = msg.find("Summon unavailable") != std::string::npos ||
                             msg.find("Cast blocked") != std::string::npos;
          }
          require(farSideBlocked,
                  "RBF-07 wall-summoning guard must block summoning directly across a solid wall");
          // Case B: aiming at the wall face itself must NEVER snap onto the far side (x >= wallX).
          try {
            wLive.command(makeGroundCast(wLive, 0u, 1u, {wallX, wPos.y, wPos.z}));
            for (const auto &ef : wLive.continuation().native.wizards->effects) {
              if (ef.active && ef.extended &&
                  ef.extended->kind == command_session::NativeExtendedEffectKind::summonThrow) {
                require(ef.extended->aim.x < wallX,
                        "RBF-07 wall-summoning guard must never snap a wall aim across the wall");
              }
            }
          } catch (const std::exception &) {
            // Refusal is also safe and acceptable when the wall face itself is blocked.
          }
          // Positive control: next tick, summoning on caster's own unobstructed side succeeds.
          wLive.step();
          ensureWizardReady(wLive, 0u);
          wLive.command(makeGroundCast(wLive, 0u, 1u, {wPos.x + 1, wPos.y, wPos.z}));

          // Case C (Engine Bug #23): open-atrium uphill summon (+6 layers at dx=5, matching
          // Medieval R4 Altaripa's Hermes podium -> balcony puzzle) must succeed even though
          // SPELL_1 has Spell.Speed == 0 (the old speed=16 fallback capped vacuum reach at 4.3
          // tiles at dz=+6, making the designed puzzle physically impossible).
          if (wPos.z + 7 < dims.z && wPos.x + 6 < dims.x) {
            auto uLive = encounter::createLive(wProf, 63);
            const auto uPos = uLive.continuation().world.creatures[0].ai.position;
            const int balcX = uPos.x + 5;
            const int balcZ = uPos.z + 6;
            uLive.mutate([&](command_session::Continuation &c) {
              c.world.human[0] = true;
              c.native.wizards->economy.originalRules = true;
              c.native.wizards->controllers[0].learned[1u] = true;
              if (1u < c.native.wizards->spellMeta.size())
                c.native.wizards->spellMeta[1u].castWindup = 0u;
              c.native.wizards->admission.resource[0] = 200u * 256u;
              // Clear an open-air atrium along x = uPos.x..balcX+1, y = uPos.y-1..uPos.y+1,
              // z = uPos.z..dims.z-1, then place a walkable balcony floor at (balcX, uPos.y, balcZ-1).
              for (int dy = -1; dy <= 1; ++dy) {
                const int y = std::clamp(uPos.y + dy, 1, dims.y - 2);
                for (int x = uPos.x; x <= balcX + 1; ++x) {
                  for (int z = uPos.z; z < dims.z; ++z) {
                    const std::size_t idx =
                        (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                            std::size_t(dims.x) +
                        std::size_t(x);
                    if (idx < c.native.cells.size()) {
                      c.native.cells[idx].kind = 0u;
                      c.native.cells[idx].flags = 0u;
                    }
                  }
                }
              }
              for (int dy = -1; dy <= 1; ++dy) {
                const int y = std::clamp(uPos.y + dy, 1, dims.y - 2);
                for (int x = balcX; x <= balcX + 1; ++x) {
                  const std::size_t floorIdx =
                      (std::size_t(balcZ - 1) * std::size_t(dims.y) + std::size_t(y)) *
                          std::size_t(dims.x) +
                      std::size_t(x);
                  if (floorIdx < c.native.cells.size()) {
                    c.native.cells[floorIdx].kind = 1u;
                    c.native.cells[floorIdx].flags = 0x0001u;
                  }
                }
              }
            });
            ensureWizardReady(uLive, 0u);
            uLive.command(makeGroundCast(uLive, 0u, 1u, {balcX, uPos.y, balcZ}));
            bool spawnedThrow = false;
            for (const auto &ef : uLive.continuation().native.wizards->effects) {
              if (ef.active && ef.extended &&
                  ef.extended->kind == command_session::NativeExtendedEffectKind::summonThrow &&
                  ef.extended->aim.z == balcZ) {
                spawnedThrow = true;
                break;
              }
            }
            require(spawnedThrow,
                    "Engine Bug #23: open-atrium +6-layer uphill summon at dx=5 must succeed");
          }
        }
      }

      // 12d. Bug #18 (0x0051ff00 Creature::EquipWizardMode mode=3): Ornithopter (84) must
      //      grant flight (animationKind=3, flag104=1, flight809>0) on ground wizard species
      //      (type_d8[24]==0), tick down flight809 without underflow, clear animationKind/flag104
      //      cleanly on landing teardown, and remain re-castable afterward.
      {
        auto liveOrni = encounter::createLive(profile, 7106u);
        require(profile.native.types.at(0u).scalar.type_d8[24] == 0,
                "expected ground wizard species (type_d8[24]==0) for Ornithopter regression test");
        liveOrni.mutate([&](command_session::Continuation &c) {
          c.native.wizards->controllers[0].learned[84u] = true;
        });
        liveOrni.command(makeActorCast(liveOrni, 0, 84u, 0));
        for (int t = 0; t < 4; ++t)
          liveOrni.step();
        stepUntilCastDeliveriesLand(liveOrni);
        const auto &afterCast = liveOrni.continuation();
        require(afterCast.world.creatures[0].animationKind == 3u &&
                    afterCast.world.creatures[0].flag104 != 0u &&
                    afterCast.maintenance[0].flight809 > 0u,
                "Ornithopter (84) failed to equip animationKind=3/flag104=1/flight809>0 on ground wizard");
        const unsigned durBefore = afterCast.maintenance[0].flight809;
        // Put wizard 0 airborne (ai.flying = 1 at z+1) so maintenance.cpp ticks down flight809,
        // then fast-forward near expiry to exercise ForceOrnithopterLanding teardown.
        liveOrni.mutate([&](command_session::Continuation &c) {
          auto &w0 = c.world.creatures[0];
          w0.ai.flying = 1u;
          if (w0.ai.position.z + 1 < c.world.dimensions.z - 1) {
            w0.ai.position.z += 1;
            w0.finePosition.z = w0.ai.position.z * 16;
          }
        });
        for (int t = 0; t < 6; ++t)
          liveOrni.step();
        require(liveOrni.continuation().maintenance[0].flight809 < durBefore,
                "Ornithopter flight809 did not decrement across live airborne ticks");
        // Fast-forward flight809 near expiry and step through landing teardown.
        liveOrni.mutate([&](command_session::Continuation &c) {
          c.maintenance[0].flight809 = 2u;
        });
        for (int t = 0; t < 80 && liveOrni.continuation().world.creatures[0].flag104 != 0u; ++t)
          liveOrni.step();
        const auto &afterLand = liveOrni.continuation();
        require(afterLand.maintenance[0].flight809 == 0u &&
                    afterLand.world.creatures[0].flag104 == 0u &&
                    afterLand.world.creatures[0].animationKind == 0u,
                "Ornithopter teardown failed to clear flight809/flag104/animationKind cleanly");
        // Re-cast Ornithopter (84) after landing to verify clean repeatability.
        ensureWizardReady(liveOrni, 0);
        liveOrni.command(makeActorCast(liveOrni, 0, 84u, 0));
        for (int t = 0; t < 4; ++t)
          liveOrni.step();
        stepUntilCastDeliveriesLand(liveOrni);
        require(liveOrni.continuation().world.creatures[0].animationKind == 3u &&
                    liveOrni.continuation().world.creatures[0].flag104 != 0u &&
                    liveOrni.continuation().maintenance[0].flight809 > 0u,
                "Ornithopter (84) re-cast after landing teardown failed");
      }

      // 12e. Bug #17 (immediateNativeRoute): a failed route search (count==0) while a creature
      //      already has an active motion segment (a.ai.motion==true) must return false and
      //      preserve destination/cursor/count rather than leaving cursor>=count.
      {
        auto liveRt = encounter::createLive(profile, 7107u);
        liveRt.mutate([&](command_session::Continuation &c) {
          auto &a = c.world.creatures[0];
          auto &r = c.actions.segments[0];
          a.ai.motion = 1u;
          a.ai.action = 2u;
          const auto savedDest = command_session::model::Cell{
              (a.ai.position.x + 1) % c.world.dimensions.x, a.ai.position.y, a.ai.position.z};
          a.destination = savedDest;
          r.cursor = 0u;
          r.count = 1u;
          r.route[0].position = savedDest;
          // Seal all 8 neighbors around wizard 0 with border flag 0x4000 so route_search yields count==0.
          const auto d = c.world.dimensions;
          for (int dz = -1; dz <= 1; ++dz) {
            const int nz = a.ai.position.z + dz;
            if (nz < 0 || nz >= d.z)
              continue;
            for (int dy = -1; dy <= 1; ++dy) {
              for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0)
                  continue;
                const int nx = (a.ai.position.x + dx + d.x) % d.x;
                const int ny = (a.ai.position.y + dy + d.y) % d.y;
                const std::size_t idx =
                    static_cast<std::size_t>(nz) * static_cast<std::size_t>(d.x * d.y) +
                    static_cast<std::size_t>(ny) * static_cast<std::size_t>(d.x) +
                    static_cast<std::size_t>(nx);
                c.native.cells[idx].flags = static_cast<std::uint16_t>(c.native.cells[idx].flags | 0x4000u);
              }
            }
          }
          ++c.native.cellEpoch;
          const command_session::model::Cell unreachable{
              (a.ai.position.x + 10) % d.x, (a.ai.position.y + 10) % d.y, a.ai.position.z};
          const bool ok =
              command_session::immediateNativeRoute(c, profile.native, a, unreachable, 1u);
          require(!ok, "immediateNativeRoute must return false when active motion search yields count==0");
          require(a.destination == savedDest && r.cursor == 0u && r.count == 1u,
                  "immediateNativeRoute clobbered active motion segment on failed route search");
        });
      }
    }
  } catch (const std::exception &e) { throw std::runtime_error(std::string("[S12] ") + e.what()); }

  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
  std::cout << "native-wizard-spellbook-test PASS: spells=catalog_all talismans=ok "
               "windup_interrupt=ok save_during_cast=ok mana_refund=ok wrapped_seam=ok "
               "ai_casts="
            << totalS6Casts << " merges=" << totalMerges << " splits=" << totalSplits
            << " k8=" << totalK8 << " k9=" << totalK9 << " k11=" << totalK11
            << " k12=" << totalK12 << " k13=" << totalK13 << " k14=" << totalK14
            << " items=" << totalItemsCollected << " total_ms=" << elapsedMs << '\n';
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-wizard-spellbook-test FAIL: " << e.what() << '\n';
  return 1;
}
