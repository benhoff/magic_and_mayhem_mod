#include "../apps/command-session/runtime.hpp"
#include "native_source.hpp"
#include "resource-fixtures.hpp"
#include "source_snapshot.hpp"
#include <iostream>
using namespace mnm;
using namespace resource_test;
int main() try {
  game::World world(4);
  game::Entity actor;
  actor.type = 3;
  actor.x = 5;
  actor.y = 7;
  actor.z = 1;
  actor.motion = game::CreatureMotion{};
  auto &motion = *actor.motion;
  motion.fine = game::FineMotion{};
  motion.fine->fine = {167, 225, 19};
  motion.fine->animation = game::AnimationCursor{9, 2, 1, true, 4, 3, 2, 1};
  auto motionCopy = actor.motion;
  actor.motion.reset();
  auto h = world.spawn(actor);
  auto state = world.state();
  state.slots[h.slot].entity->motion = motionCopy;
  state.tick = 42;
  state.navigation = game::NavigationBinding{{32, 32, 3}, 123};
  game::CombatState combat;
  game::Fighter fighter;
  fighter.actor = h;
  fighter.health = 7;
  combat.fighters.push_back(fighter);
  scene::SceneTypeProfile profile;
  profile.type = 3;
  profile.directional = true;
  scene::SceneLayerSource body;
  body.animation.resource = {assets::ResourceKind::creature, "body"};
  profile.layers = {body};
  auto snapshot = scene::worldSceneSnapshot(state, combat, {profile}, 9, 10);
  const auto &source = snapshot.entities.at(0);
  require(source.identity.generation == h.generation && source.health == 7 &&
              source.fine == game::Point{167, 225, 19} &&
              source.layers[0].animation.continuation->forward.elapsed == 3 &&
              source.layers[0].animation.pose->displayed == 1 &&
              source.creatureView->state.mainSequenceBase == 8,
          "World actual cursor, pose, health and fine coordinates");
  require(state.slots[h.slot].entity->motion->fine->animation->elapsed == 3,
          "Source adapter advanced source clock");
  auto stale = combat;
  stale.fighters[0].actor.generation++;
  rejected([&] { scene::worldSceneSnapshot(state, stale, {profile}, 1, 1); });
  rejected([&] {
    scene::worldSceneSnapshot(state, game::CombatState{}, {profile}, 1, 1);
  });
  rejected([&] { scene::worldSceneSnapshot(state, combat, {}, 1, 1); });
  auto owned = state;
  owned.slots[h.slot].entity->motion->fine.reset();
  owned.slots[h.slot].entity->motion->terrainMotion = true;
  rejected([&] { scene::worldSceneSnapshot(owned, combat, {profile}, 1, 1); });
  auto explicitPosition = scene::worldSceneSnapshot(
      owned, combat, {profile}, 1, 1,
      [](const auto &) { return game::Point{44, 55, 66}; });
  require(explicitPosition.entities[0].fine == game::Point{44, 55, 66},
          "Identified fine provider");
  game::CreatureEncounter encounter;
  game::CreatureActor typed;
  typed.handle = h;
  typed.health = 11;
  encounter.actors.push_back(typed);
  require(scene::worldSceneSnapshot(state, encounter, {profile}, 1, 1)
                  .entities[0]
                  .health == 11,
          "Encounter typed living health");
  command_session::Continuation native;
  native.native.present = true;
  native.native.profileStamp = {1, 2};
  native.world.dimensions = {32, 32, 3};
  native.world.creatures.resize(1);
  native.generations = {4};
  native.execution.resize(1);
  native.actions.motion.resize(1);
  native.native.animation.resize(1);
  native.native.cells.resize(32 * 32 * 3);
  auto &creature = native.world.creatures[0];
  creature.ai.slot = 0;
  creature.ai.type = 3;
  creature.ai.active = true;
  creature.ai.health = 19;
  creature.ai.position = {5, 7, 1};
  creature.ai.visible.fill(1);
  creature.finePosition = {168, 225, 19};
  creature.width = 2;
  native.native.animation[0].body.bound = true;
  native.native.animation[0].body.sequence = 9;
  native.native.animation[0].body.state.forward = {2, 1, true, 4, 3, 2, 1};
  scene::NativeSceneSourceBindings binding;
  binding.profileStamp = {1, 2};
  binding.animations = {body.animation.resource};
  binding.fallbackBases.fill(288);
  auto projected = scene::nativeSceneSnapshot(native, binding, 2, 3);
  require(projected.terrain->cells.size() == 3072 &&
              projected.entities[0].health == 19 &&
              projected.entities[0].fine == game::Point{168, 225, 19} &&
              projected.entities[0]
                      .layers[0]
                      .animation.continuation->forward.elapsed == 3,
          "Native provider current controller and geometry projection");
  binding.profileStamp[0]++;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  binding.profileStamp[0]--;
  creature.animationKind = 3;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  binding.specialCatalog = {body.animation.resource};
  binding.special[3] = reconstruction::CreatureSpecialView{8, 0};
  auto special = scene::nativeSceneSnapshot(native, binding, 2, 3);
  require(special.entities[0].layers.back().channel == 1,
          "Explicit special producer role");
  creature.animationKind = 0;
  native.execution[0].block855 = 1;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  binding.secondaryAuxiliary[3] = 2;
  native.native.animation[0].auxiliary[2] = native.native.animation[0].body;
  require(scene::nativeSceneSnapshot(native, binding, 2, 3)
                  .entities[0]
                  .layers.back()
                  .channel == 2,
          "Explicit secondary producer role");
  native.execution[0].block855 = 0;
  native.native.wizards = command_session::NativeWizardState{};
  auto &effects = native.native.wizards->effects;
  effects.resize(1);
  effects[0].active = true;
  effects[0].generation = 5;
  effects[0].placement.type = 2;
  effects[0].placement.position = {4, 5, 1};
  effects[0].placement.units = {128, 160, 16};
  effects[0].placement.initialized = true;
  effects[0].placement.sentinels[6] = 3;
  effects[0].placement.sentinels[7] = 6;
  auto withEffect = scene::nativeSceneSnapshot(native, binding, 2, 3);
  require(withEffect.entities.back().layers[0].channel == 3 &&
              withEffect.entities.back().fine == game::Point{128, 160, 16} &&
              withEffect.entities.back().lightAdmission ==
                  std::optional<game::Point>{{3, 6, 1}},
          "Effect draw and separate admission producer");
  effects[0].placement.sentinels[7] = 99;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  effects[0].placement.sentinels[7] = 6;
  effects[0].placement.type = 20;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  scene::SceneIdentity effectId{game::Family::missileEffect, 0, 5};
  scene::SceneEffectView camera;
  camera.identity = effectId.token();
  camera.active = true;
  camera.state.type = 20;
  camera.state.orientationIndex = 12;
  binding.effectCamera[effectId] = camera;
  require(scene::nativeSceneSnapshot(native, binding, 2, 3)
                  .entities.back()
                  .effectView->state.orientationIndex == 12,
          "Identified effect camera producer");
  binding.effectCamera[effectId].identity++;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  binding.effectCamera.clear();
  effects.clear();
  creature.animationKind = 2;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  binding.linkedEffects[{game::Family::creature, 0, 4}] = std::nullopt;
  require(scene::nativeSceneSnapshot(native, binding, 2, 3)
              .entities[0]
              .creatureView.has_value(),
          "Identified absence of linked effect");
  creature.animationKind = 0;
  native.actions.objects.objects.resize(1);
  native.actions.objects.heads.resize(3072, 0xffff);
  native.actions.objects.heads[5] = 0;
  native.actions.objects.objects[0].kind = 8;
  native.actions.objects.objects[0].next = 0xffff;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  binding.objectGenerations = {7};
  profile.family = game::Family::mapLinked;
  profile.type = 8;
  binding.objectProfiles = {profile};
  auto objects = scene::nativeSceneSnapshot(native, binding, 2, 3);
  require(objects.entities.back().identity.generation == 7 &&
              objects.entities.back().cell == game::Point{5, 0, 0},
          "Identified object generation and anchored source cell");
  native.actions.objects.objects[0].next = 0;
  rejected([&] { scene::nativeSceneSnapshot(native, binding, 2, 3); });
  native.actions.objects.objects[0].next = 0xffff;

  // Exact Chaos.exe 0x00522880 + 0x00520540 + 0x004fb4ef..0x004fb602 (SP.080.platform-artwork):
  // Levitate floating platform underlay for living non-flying creatures (1x1 seq 2, 2x2 seq 3).
  native.maintenance.resize(1);
  scene::NativeSceneSourceBindings::LevitatePlatformVisual plat1x1;
  plat1x1.resource = {assets::ResourceKind::effect, "effects11"};
  plat1x1.sequence = 2u;
  plat1x1.printer = 31u;
  plat1x1.windup = {{82u, 0, 0, 16}, {83u, 0, 0, 16}, {95u, 0, 0, 16}};
  plat1x1.sustain = {{96u, 0, 0, 16}, {99u, 0, 0, 16}};
  scene::NativeSceneSourceBindings::LevitatePlatformVisual plat2x2;
  plat2x2.resource = {assets::ResourceKind::effect, "effects11"};
  plat2x2.sequence = 3u;
  plat2x2.printer = 31u;
  plat2x2.windup = {{108u, 0, 9, 20}};
  plat2x2.sustain = {{122u, 0, 9, 20}, {125u, 0, 9, 20}};
  binding.levitatePlatformVisuals = {plat1x1, plat2x2};
  binding.visualElevationAndShadows = true;
  auto findPlatLayer = [](const scene::SceneEntitySource &ent) -> const scene::SceneLayerSource * {
    for (const auto &l : ent.layers) {
      if (l.channel == 5u)
        return &l;
    }
    return nullptr;
  };
  // 1) Inactive (status819 == 0, no warmup) -> no platform layer.
  creature.ai.type = 12; // Zombie: 0x005e586c[12] = {0, 7}
  creature.width = 1;
  creature.ai.flying = 0;
  native.maintenance[0].status819 = 0;
  require(findPlatLayer(scene::nativeSceneSnapshot(native, binding, 2, 3).entities[0]) == nullptr,
          "Inactive creature must not emit Levitate platform");
  // 2) Active 1x1 Levitate -> channel 5, priority 5, NORMAL printer 31, seq 2, offset {0, 7+16}.
  native.maintenance[0].status819 = 40;
  native.native.tick = 1;
  {
    const auto snap = scene::nativeSceneSnapshot(native, binding, 2, 3);
    const auto *pl = findPlatLayer(snap.entities[0]);
    require(pl != nullptr && pl->priority == 5 && pl->kind == 31 && pl->lit && pl->livingOnly &&
                pl->emitGroundShadow && pl->animation.resource == plat1x1.resource &&
                pl->animation.sequence == 2u && pl->animation.fixedFrame == std::optional<std::uint32_t>{99u} &&
                pl->animation.fixedFrameOffset.has_value() &&
                pl->animation.fixedFrameOffset->x == 0 && pl->animation.fixedFrameOffset->y == 23,
            "Active 1x1 Levitate platform layer (seq 2, priority 5, species offset + halfHeight)");
  }
  // 3) Active 2x2 Levitate -> selects seq 3 (base+1) with dy=9 and halfHeight=20.
  creature.width = 2;
  native.native.tick = 0;
  {
    const auto snap = scene::nativeSceneSnapshot(native, binding, 2, 3);
    const auto *pl = findPlatLayer(snap.entities[0]);
    require(pl != nullptr && pl->animation.sequence == 3u &&
                pl->animation.fixedFrame == std::optional<std::uint32_t>{122u} &&
                pl->animation.fixedFrameOffset.has_value() &&
                pl->animation.fixedFrameOffset->x == 0 && pl->animation.fixedFrameOffset->y == 36,
            "Active 2x2 Levitate platform layer (seq 3, base+1)");
  }
  // 4) Natural flyer excluded (0x0052288d: +0xa0 != 0 or naturalFlyers[type]).
  creature.width = 1;
  creature.ai.flying = 1;
  require(findPlatLayer(scene::nativeSceneSnapshot(native, binding, 2, 3).entities[0]) == nullptr,
          "Naturally flying creature (+0xa0) must not emit Levitate platform");
  creature.ai.flying = 0;
  binding.naturalFlyers[12] = true;
  require(findPlatLayer(scene::nativeSceneSnapshot(native, binding, 2, 3).entities[0]) == nullptr,
          "Species with canFly=true must not emit Levitate platform");
  binding.naturalFlyers[12] = false;
  // 5) Dead creature excluded (0x004fb4f3: +0xe4 == 0).
  creature.ai.health = 0;
  require(findPlatLayer(scene::nativeSceneSnapshot(native, binding, 2, 3).entities[0]) == nullptr,
          "Dead creature must not emit Levitate platform");
  creature.ai.health = 19;
  // 6) Levitate 14-tick warmup (spell 80 unresolved targeted effect) emits windup frames.
  native.maintenance[0].status819 = 0;
  command_session::NativeWizardEffect levEf;
  levEf.active = true;
  levEf.generation = 9;
  levEf.spell = 80u;
  command_session::NativeExtendedEffect levEx;
  levEx.kind = command_session::NativeExtendedEffectKind::targetedBuff;
  levEx.target = 0u;
  levEx.resolved = false;
  levEx.pulseCounter = 13u; // elapsed = 14 - 13 = 1 -> windup[1] = frame 83
  levEf.extended = levEx;
  effects.push_back(levEf);
  {
    const auto snap = scene::nativeSceneSnapshot(native, binding, 2, 3);
    const auto *pl = findPlatLayer(snap.entities[0]);
    require(pl != nullptr && pl->animation.fixedFrame == std::optional<std::uint32_t>{83u},
            "Levitate warmup must emit windup platform frame");
  }

  // Regression: multi-thousand-cell Bury/Disenchant transient waves with monotonic
  // high-watermark slotId (> 65535) alongside wizard death effects and multi-cell
  // zones must keep every Family::missileEffect slot strictly inside 0..65535 with
  // unique SceneIdentity::token() values (fixes Greek_R2 t>2541 crash).
  {
    effects.clear();
    binding.wizardDeathVisuals.clear();
    binding.transientEffectVisuals.clear();

    reconstruction::AnimationControllerState animState{};
    animState.forward.active = true;
    animState.forward.pc = 1;
    animState.forward.displayedRecord = 0;

    for (unsigned i = 0; i < 4u; ++i) {
      scene::NativeSceneSourceBindings::WizardDeathSpriteVisual dv;
      dv.slotId = 50000u + i;
      dv.generation = 1u;
      dv.effectType = 22u;
      dv.fine = {160 + int(i) * 32, 160, 16};
      dv.resource = body.animation.resource;
      dv.sequence = 0u;
      dv.continuation = animState;
      binding.wizardDeathVisuals.push_back(dv);
    }

    for (unsigned i = 0; i < 2500u; ++i) {
      scene::NativeSceneSourceBindings::TransientEffectSpriteVisual tv;
      tv.slotId = 120000u + i; // Exceeds 16-bit slot range after many waves
      tv.generation = 1u;
      tv.effectType = 45u;
      tv.fine = {int(i % 32u) * 32 + 16, int((i / 32u) % 32u) * 32 + 16, 16};
      tv.resource = body.animation.resource;
      tv.sequence = 0u;
      tv.printer = 2u;
      tv.lit = false;
      tv.continuation = animState;
      binding.transientEffectVisuals.push_back(tv);
    }

    const auto snap = scene::nativeSceneSnapshot(native, binding, 2, 3);
    std::set<std::uint64_t> tokens;
    std::size_t missileCount = 0u;
    for (const auto &ent : snap.entities) {
      require(ent.identity.slot <= 65535u && ent.identity.generation > 0u,
              "Every scene entity identity must fit within 16-bit slot and non-zero generation");
      require(tokens.insert(ent.identity.token()).second,
              "Every scene entity identity token must be unique");
      if (ent.identity.family == game::Family::missileEffect)
        ++missileCount;
    }
    require(missileCount == 2504u,
            "All 4 wizard-death and 2500 high-watermark transient effects must emit without collision");
    binding.wizardDeathVisuals.clear();
    binding.transientEffectVisuals.clear();
  }

  // Regression: >3072 simultaneous fixedFrame transient BlastWave sparkles
  // (e.g. Greek_R10 4,000-cell Bury wave) must emit fixedFrame + fixedFrameOffset
  // with NO continuation so SceneSession::prepare() consumes 0 animation receivers
  // and never trips SceneAnimationLimits::receivers (3072).
  {
    effects.clear();
    binding.transientEffectVisuals.clear();
    for (unsigned i = 0; i < 4000u; ++i) {
      scene::NativeSceneSourceBindings::TransientEffectSpriteVisual tv;
      tv.slotId = 200000u + i;
      tv.generation = 1u;
      tv.effectType = 45u;
      tv.fine = {int(i % 64u) * 32 + 16, int((i / 64u) % 64u) * 32 + 16, 16};
      tv.resource = body.animation.resource;
      tv.sequence = 0u;
      tv.printer = 2u;
      tv.lit = false;
      tv.fixedFrame = 218u;
      tv.fixedFrameOffset = reconstruction::AnimationOffset{1, -2};
      binding.transientEffectVisuals.push_back(tv);
    }
    const auto snap = scene::nativeSceneSnapshot(native, binding, 2, 3);
    std::size_t fixedCount = 0u;
    for (const auto &ent : snap.entities) {
      if (ent.identity.family == game::Family::missileEffect) {
        require(ent.layers.size() == 1u &&
                    ent.layers[0].animation.fixedFrame == std::optional<std::uint32_t>{218u} &&
                    ent.layers[0].animation.fixedFrameOffset.has_value() &&
                    ent.layers[0].animation.fixedFrameOffset->x == 1 &&
                    ent.layers[0].animation.fixedFrameOffset->y == -2 &&
                    !ent.layers[0].animation.continuation.has_value(),
                "fixedFrame transient sparkle must omit continuation so it consumes 0 animation receivers");
        ++fixedCount;
      }
    }
    require(fixedCount == 4000u,
            "All 4000 fixedFrame transient BlastWave sparkles must emit cleanly");
    binding.transientEffectVisuals.clear();
  }

  std::cout
      << "{\"success\":true,\"world_and_native_projection\":true,\"clock_and_"
         "identity_controls\":true,\"classified_producer_roles\":true,"
         "\"levitate_platform_artwork\":true,\"transient_slot_disjointness\":true}\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
