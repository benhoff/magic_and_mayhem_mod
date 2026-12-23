#include "campaign_mission_internal.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "species.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::encounter {
using namespace mission_detail;
namespace {

const char *missionIngredientName(std::uint32_t ingredientId) {
  static constexpr const char *kNames[21] = {
      "Ginseng Root",     "Brimstone",       "Mandrake Root",   "Dragon Scale",
      "Phoenix Feather",  "Bat Wing",        "Eye of Newt",     "Unicorn Horn",
      "Basilisk Fang",    "Spider Silk",     "Vampire Blood",   "Wraith Ectoplasm",
      "Manticore Quill",  "Troll Hide",      "Elf Leaf",        "Faun Pipe",
      "Skeleton Bone",    "Meteorite Shard", "Lightning Stone", "Sacred Amber",
      "Chaos Crystal"};
  return ingredientId < 21u ? kNames[ingredientId] : "Ingredient";
}

} // namespace

cs::model::Cell MissionCoordinateTransform::toArena(const game::Point &p, int arenaDepth) const {
  const int maxZ = std::max(1, arenaDepth - 2);
  const int az = std::clamp(p.z, 1, maxZ);
  if (scriptWidth <= 0 || scriptHeight <= 0 || arenaWidth <= 4 || arenaHeight <= 4) {
    return {p.x, p.y, az};
  }
  const int usableW = std::max(1, arenaWidth - 5);
  const int usableH = std::max(1, arenaHeight - 5);
  const int sx = std::clamp(p.x, 0, scriptWidth - 1);
  const int sy = std::clamp(p.y, 0, scriptHeight - 1);
  const int ax = 2 + (sx * usableW) / std::max(1, scriptWidth - 1);
  const int ay = 2 + (sy * usableH) / std::max(1, scriptHeight - 1);
  return {ax, ay, az};
}

game::Point MissionCoordinateTransform::toScript(const cs::model::Cell &c) const {
  if (scriptWidth <= 0 || scriptHeight <= 0 || arenaWidth <= 4 || arenaHeight <= 4) {
    return {c.x, c.y, c.z};
  }
  const int usableW = std::max(1, arenaWidth - 5);
  const int usableH = std::max(1, arenaHeight - 5);
  const int ax = std::clamp(c.x - 2, 0, usableW);
  const int ay = std::clamp(c.y - 2, 0, usableH);
  const int sx = (ax * std::max(1, scriptWidth - 1)) / usableW;
  const int sy = (ay * std::max(1, scriptHeight - 1)) / usableH;
  return {sx, sy, c.z};
}

CampaignMissionSession::CampaignMissionSession(Profile profile,
                                               std::shared_ptr<const cs::Runtime> runtime,
                                               cs::LiveSession session,
                                               game::ScenarioRunner runner,
                                               CampaignMissionConfig config)
    : profile_(std::move(profile)),
      runtime_(std::move(runtime)),
      session_(std::move(session)),
      runner_(std::move(runner)),
      config_(std::move(config)),
      doors_(config_.doorCatalog) {
  initializeBindings();
  syncDiplomacyToSession();
  initializeChangedLocationSnapshots(session_.continuation());
  for (const auto &obj : session_.continuation().native.worldObjects) {
    if (obj.active)
      knownActiveWorldObjects_.insert(obj.id);
  }
}

CampaignMissionSession::CampaignMissionSession(CheckpointRestoreTag,
                                               Profile profile,
                                               std::shared_ptr<const cs::Runtime> runtime,
                                               cs::LiveSession session,
                                               game::ScenarioRunner runner,
                                               CampaignMissionConfig config)
    : profile_(std::move(profile)),
      runtime_(std::move(runtime)),
      session_(std::move(session)),
      runner_(std::move(runner)),
      config_(std::move(config)),
      doors_(config_.doorCatalog) {}

CampaignMissionSession CampaignMissionSession::create(const Profile &profile,
                                                      unsigned seed,
                                                      game::ScenarioRunner runner,
                                                      CampaignMissionConfig config) {
  auto rt = runtime(profile, {}, {}, /*deferOwnerVisibility=*/true);
  cs::LiveSession live(rt, seed);
  return CampaignMissionSession(profile, std::move(rt), std::move(live),
                                std::move(runner), std::move(config));
}

CampaignMissionSession CampaignMissionSession::fromCheckpoint(
    const Profile &profile,
    game::ScenarioRunner runner,
    const CampaignMissionCheckpoint &cp) {
  auto rt = runtime(profile, {}, {}, /*deferOwnerVisibility=*/true);
  auto live = cs::LiveSession::fromState(cp.simulationState, rt);
  runner.importSnapshot(cp.runnerSnapshot);

  CampaignMissionSession session(CheckpointRestoreTag{}, profile, std::move(rt),
                                 std::move(live), std::move(runner), cp.config);
  session.actors_ = cp.actors;
  session.armyOwners_ = cp.armyOwners;
  session.portals_ = cp.portals;
  session.dialogues_ = cp.dialogues;
  session.pendingInteractions_ = cp.pendingInteractions;
  session.gainedItems_ = cp.gainedItems;
  session.awardedIngredients_ = cp.awardedIngredients;
  session.totalExperience_ = cp.totalExperience;
  session.outcome_ = cp.outcome;
  session.stats_ = cp.stats;
  if (!cp.doorsSnapshot.empty())
    session.doors_ = game::decodeDoorSystemState(cp.doorsSnapshot, session.config_.doorCatalog);
  for (const auto &obj : session.session_.continuation().native.worldObjects) {
    if (obj.active)
      session.knownActiveWorldObjects_.insert(obj.id);
  }
  session.syncDiplomacyToSession();
  const auto &curCont = session.session_.continuation();
  const auto &initDims = session.profile_.initial.world.dimensions;
  const auto &curDims = curCont.world.dimensions;
  if (initDims.x == curDims.x && initDims.y == curDims.y && initDims.z == curDims.z &&
      session.profile_.initial.native.cells.size() == curCont.native.cells.size()) {
    session.initializeChangedLocationSnapshots(session.profile_.initial);
  } else {
    session.initializeChangedLocationSnapshots(curCont);
  }
  return session;
}

CampaignMissionSession CampaignMissionSession::fromCheckpointBytes(
    const Profile &profile,
    game::ScenarioRunner runner,
    const game::Bytes &bytes) {
  return fromCheckpoint(profile, std::move(runner), decodeMissionCheckpoint(bytes));
}

int CampaignMissionSession::ensureArmyOwner(std::string_view armyName) {
  const std::string key = asciiLower(trim(armyName));
  if (key.empty())
    return 0;
  if (const auto it = armyOwners_.find(key); it != armyOwners_.end())
    return it->second;
  // Allocate next unused owner slot 0..7.
  bool used[8] = {};
  for (const auto &[k, v] : armyOwners_) {
    (void)k;
    if (v >= 0 && v < 8) used[v] = true;
  }
  for (int owner = 0; owner < 8; ++owner) {
    if (!used[owner]) {
      armyOwners_[key] = owner;
      return owner;
    }
  }
  // Fallback to owner 7 if more than 8 army names appear.
  armyOwners_[key] = 7;
  return 7;
}

int CampaignMissionSession::ownerForArmy(std::string_view armyName) const {
  const std::string key = asciiLower(trim(armyName));
  const auto it = armyOwners_.find(key);
  return it != armyOwners_.end() ? it->second : -1;
}

int CampaignMissionSession::pe32OwnerForNativeOwner(int nativeOwner) const {
  if (!config_.pe32ArmyIndices.empty()) {
    for (const auto &[armyKey, ownerVal] : armyOwners_) {
      if (ownerVal == nativeOwner) {
        if (const auto it = config_.pe32ArmyIndices.find(armyKey);
            it != config_.pe32ArmyIndices.end()) {
          return it->second;
        }
      }
    }
  }
  return nativeOwner;
}

void CampaignMissionSession::initializeBindings() {
  // Bind armies from ScenarioDiplomacyState in deterministic order:
  // playerArmy -> 0; for multi-wizard profiles (>2 controllers), bind each
  // controller's .wzd name directly to its owner slot 1..wizardCount-1 so
  // scripted deployments activate the matching controller; otherwise rivalArmy -> 1;
  // remaining armies -> next unused slots up to 7.
  armyOwners_.clear();
  const std::string playerKey = asciiLower(trim(config_.playerArmy));
  if (!playerKey.empty())
    armyOwners_[playerKey] = 0;
  if (profile_.allWizardNames.size() > 2u) {
    for (std::size_t w = 1; w < profile_.allWizardNames.size() && w < 8u; ++w) {
      const std::string key = asciiLower(trim(profile_.allWizardNames[w]));
      if (!key.empty() && key != playerKey && !armyOwners_.count(key))
        armyOwners_[key] = static_cast<int>(w);
    }
  }
  const std::string rivalKey = asciiLower(trim(config_.rivalArmy));
  if (!rivalKey.empty() && !armyOwners_.count(rivalKey)) {
    bool slot1Taken = false;
    for (const auto &[k, v] : armyOwners_) {
      (void)k;
      if (v == 1)
        slot1Taken = true;
    }
    if (!slot1Taken)
      armyOwners_[rivalKey] = 1;
  }
  for (const auto &army : runner_.diplomacy().armyNames())
    (void)ensureArmyOwner(army);

  const auto &c = session_.continuation();
  if (c.world.creatures.empty())
    return;

  // Bind slot 0 to the player wizard.
  {
    const auto &a0 = c.world.creatures[0];
    MissionActorBinding b;
    b.name = config_.playerName.empty() ? "Player" : config_.playerName;
    b.army = config_.playerArmy.empty() ? b.name : config_.playerArmy;
    b.slot = 0;
    b.generation = c.generations.empty() ? 1u : c.generations[0];
    b.owner = a0.ai.owner;
    b.speciesId = static_cast<std::int32_t>(a0.ai.type);
    b.isWizard = (a0.ai.type == 0);
    b.keyCharacter = true;
    b.discovered = true;
    b.lastArenaPosition = a0.ai.position;
    b.lastScriptPosition = config_.coordTransform.toScript(a0.ai.position);
    actors_.push_back(std::move(b));
  }

  // Exact Chaos.exe pre-tick-1 wizard idle state: the player wizard is spawned during
  // battle initialization (before World::Update tick 1) and enters idle (action 1)
  // before tick 1 begins, so tick 1 does not trigger idleBehavior/idleGesture PRNG draws
  // on slot 0.
  if (c.world.creatures[0].ai.active && c.world.creatures[0].ai.action == 15u &&
      !profile_.native.animation.empty()) {
    session_.mutate([&](cs::Continuation &cont) {
      auto &a0 = cont.world.creatures[0];
      const unsigned asset = profile_.native.types.at(a0.ai.type).bodyAsset;
      if (asset < profile_.native.animation.size() && !cont.native.animation.empty()) {
        const auto &ani = profile_.native.animation[asset];
        const unsigned facing =
            (!cont.execution.empty() ? (cont.execution[0].animationFacing & 7u) : 0u);
        for (unsigned variant = 0u; variant < 6u; ++variant) {
          const unsigned baseOff = 64u + variant * 8u;
          const unsigned seq = baseOff + facing;
          if (seq + 1u >= ani.starts.size())
            continue;
          const unsigned first = ani.starts[seq];
          const unsigned last = ani.starts[seq + 1u];
          if (first >= last || last > ani.records.size())
            continue;
          std::vector<assets::AnimationRecord> recs(ani.records.begin() + first,
                                                    ani.records.begin() + last);
          reconstruction::NoCdAnimationController probe(recs);
          probe.start(false);
          const auto firstTickEvent = probe.tick();
          if (firstTickEvent != 0 && variant + 1u < 6u)
            continue;
          reconstruction::NoCdAnimationController player(recs);
          player.start(false);
          cont.native.animation[0].body = {asset, seq, true, player.state()};
          a0.ai.action = 1u;
          if (!cont.execution.empty()) {
            cont.execution[0].actionCallback = 1u;
            cont.execution[0].animationOffset = baseOff;
          }
          if (!cont.actions.callbacks.empty()) {
            cont.actions.callbacks[0].sequence = seq;
            cont.actions.callbacks[0].animationBreak = false;
          }
          break;
        }
      }
    });
  }

  const std::size_t wizardCount =
      (c.native.wizards && !c.native.wizards->controllers.empty())
          ? std::min(c.native.wizards->controllers.size(), c.world.creatures.size())
          : std::min<std::size_t>(2u, c.world.creatures.size());

  // Optionally put all NPC wizard slots (1..wizardCount-1) dormant until script
  // DEPLOYMENT fires, or bind them immediately.
  if (wizardCount > 1u) {
    if (config_.startEnemyWizardDormant) {
      session_.mutate([&](cs::Continuation &cont) {
        cs::NativeCreatureGeometry geom(cont, profile_.native);
        for (std::size_t w = 1; w < wizardCount; ++w) {
          auto &wiz = cont.world.creatures[w];
          if (wiz.ai.active) {
            geom.reserve(wiz, wiz.ai.position, false);
            wiz.ai.active = false;
            wiz.ai.health = 0;
          }
          if (w < cont.environment.ownerController.size())
            cont.environment.ownerController[w] = -1;
        }
        // Deactivate default skirmish starter guards (e.g. Brownie / Champion of Chaos
        // injected by realm_battle.cpp when initialGuards is empty) so scripted campaign
        // missions only populate creatures deployed by the region script or summoned in play.
        for (std::size_t s = wizardCount; s < cont.world.creatures.size(); ++s) {
          auto &guard = cont.world.creatures[s];
          if (guard.ai.active) {
            geom.reserve(guard, guard.ai.position, false);
            guard.ai.active = false;
            guard.ai.health = 0;
          }
          if (cont.native.wizards && s < cont.native.wizards->usedSummonSlots.size())
            cont.native.wizards->usedSummonSlots[s] = 0u;
          syncMixedSummonSource(cont, static_cast<unsigned>(s));
        }
        if (cont.native.ownerSources)
          cs::updateNativeWorldPlannerSources(cont);
      });
    } else {
      for (std::size_t w = 1; w < wizardCount; ++w) {
        std::string wName;
        std::string wArmy;
        if (w == 1u && profile_.allWizardNames.size() <= 2u) {
          if (config_.rivalName.empty())
            continue;
          wName = config_.rivalName;
          wArmy = config_.rivalArmy.empty() ? config_.rivalName : config_.rivalArmy;
        } else {
          wName = w < profile_.allWizardNames.size() ? profile_.allWizardNames[w] : "";
          if (wName.empty())
            wName = (w == 1u && !config_.rivalName.empty()) ? config_.rivalName
                                                            : ("Wizard_" + std::to_string(w));
          wArmy = wName;
        }
        const auto &aw = c.world.creatures[w];
        MissionActorBinding b;
        b.name = std::move(wName);
        b.army = std::move(wArmy);
        b.slot = static_cast<unsigned>(w);
        b.generation = c.generations.size() > w ? c.generations[w] : 1u;
        b.owner = aw.ai.owner;
        b.speciesId = static_cast<std::int32_t>(aw.ai.type);
        b.isWizard = (aw.ai.type == 0);
        b.keyCharacter = true;
        b.lastArenaPosition = aw.ai.position;
        b.lastScriptPosition = config_.coordTransform.toScript(aw.ai.position);
        actors_.push_back(std::move(b));
      }
    }
  }

  // Populate authentic MPS WorldObjects (Chaos.exe 0x004efc80..0x004efee5 + PoP object 61)
  // and MPS wandering creatures (Chaos.exe 0x004f0320..0x004f06a0) for stitched regions.
  if (profile_.mps && (config_.populateMpsWorldObjects || config_.populateMpsWanderingCreatures)) {
    auto mapRng = cs::model::seedRandom(config_.mpsDeploySeed);
    auto lookupOffset = [](const std::vector<std::pair<std::int32_t, std::int32_t>> &tbl,
                           std::int32_t id) -> int {
      for (const auto &[k, v] : tbl) {
        if (k == id)
          return std::clamp(int(v), -100, 100);
      }
      return 0;
    };

    if (config_.populateMpsWorldObjects) {
      session_.mutate([&](cs::Continuation &cont) {
        // Campaign missions populate authentic MPS WorldObjects directly, so
        // clear any synthetic skirmish strategic.items seeded by arena setup.
        if (cont.native.wizards)
          cont.native.wizards->strategic.items.clear();
        const auto dims = cont.world.dimensions;
        auto inBounds = [&](const cs::model::Cell &p) {
          return p.x >= 0 && p.x < dims.x && p.y >= 0 && p.y < dims.y && p.z >= 0 && p.z < dims.z;
        };
        // 1. Spawn Place of Power WorldObjects (objectId == 61) matching selected powerPoints.
        for (const auto &pt : profile_.mps->powerPoints) {
          if (cont.native.worldObjects.size() >= 128u)
            break;
          if (!inBounds(pt))
            continue;
          cs::NativeWorldObject obj;
          obj.active = true;
          obj.objectType = 61u;
          obj.category = cs::NativeWorldObjectKind::manaArtifact;
          obj.position = pt;
          obj.magnitude = 0u;
          encounter::addWorldObject(cont, obj);
        }
        // 2. Spawn MPS artifact placements using exact Chaos.exe 0x004efc80..0x004efee5 roll:
        //    skip if cell already occupied, break if terrain class == 0x10, then:
        //    roll = ((mapRng.Next() & 0x7fffffff) % 99) + 1;
        //    spawn iff roll - clamp(ArtefactDeployOffset[oid], -100, 100) <= spawnChance.
        for (const auto &art : profile_.mps->artifactSpawns) {
          if (cont.native.worldObjects.size() >= 128u)
            break;
          if (!inBounds(art.position))
            continue;
          const std::size_t cellIdx =
              (std::size_t(art.position.z) * std::size_t(dims.y) + std::size_t(art.position.y)) *
                  std::size_t(dims.x) +
              std::size_t(art.position.x);
          if (cellIdx < cont.native.cells.size()) {
            const auto def = cont.native.cells[cellIdx].kind;
            if (def != 0u && def < profile_.native.terrain.size() &&
                profile_.native.terrain[def].classification_94 == 0x10) {
              break;
            }
          }
          const int roll =
              int((cs::model::nextRandom(mapRng) & 0x7fffffffu) % 99u) + 1;
          const int offset = lookupOffset(config_.artefactDeployOffsets,
                                          static_cast<std::int32_t>(art.objectId));
          if (roll - offset > art.chance)
            continue;
          const auto *spec = profile_.artifactCatalog.find(art.objectId);
          cs::NativeWorldObject obj;
          obj.active = true;
          obj.objectType = art.objectId;
          if (art.objectId <= 6u && art.objectId != 5u) {
            obj.category = cs::NativeWorldObjectKind::food;
            obj.magnitude = spec && spec->healthRestore > 0 ? unsigned(spec->healthRestore) : 40u;
          } else if (art.objectId == 50u) {
            obj.category = cs::NativeWorldObjectKind::chest;
            obj.magnitude = unsigned(std::max(0, art.dataA));
          } else {
            obj.category = cs::NativeWorldObjectKind::manaArtifact;
            if (spec && spec->manaRestore > 0)
              obj.magnitude = unsigned(spec->manaRestore);
            else if (spec && spec->initialCharges > 0u)
              obj.magnitude = spec->initialCharges;
            else
              obj.magnitude = 1u;
          }
          obj.position = art.position;
          encounter::addWorldObject(cont, obj);
        }
      });
    }

    // Advance mainRng across draws consumed between DeployArtefacts (0x004efc80)
    // and DeployCreatures (0x004f0320):
    //   1. DeployPoP optional weighted picks (0x004f06b0..0x004f09a0)
    //   2. GetWizardStartPos optional friendly start pick (0x004f09e0..0x004f0d5a)
    //   3. Player wizard Creature::SetSpeciesAndOwner initial idle draws
    //      (0x00470681 -> 0x00506290 -> 0x00520790: 0x00516870 + 0x0050dbe4 = 2 draws)
    const unsigned preCreatureDraws =
        profile_.mps->popRngDraws + profile_.mps->wizardStartRngDraws + 2u;
    for (unsigned d = 0u; d < preCreatureDraws; ++d)
      (void)cs::model::nextRandom(mapRng);

    if (config_.populateMpsWanderingCreatures && !profile_.mps->creatures.empty() &&
        config_.maxWanderingCreatures > 0) {
      int wanderingOwner = ownerForArmy("Wandering");
      if (wanderingOwner < 0)
        wanderingOwner = ensureArmyOwner("Wandering");
      session_.mutateWithCommands([&](cs::Continuation &cont,
                                      cs::model::OwnedCreatureCommands &commands) {
        const unsigned firstCreatureSlot =
            (cont.native.wizards && !cont.native.wizards->controllers.empty())
                ? unsigned(cont.native.wizards->controllers.size())
                : 2u;
        // Reserve 6 upper slots for scripted deployments / player summons.
        const std::size_t maxWanderingPoolSlot =
            cont.world.creatures.size() > firstCreatureSlot + 6u
                ? cont.world.creatures.size() - 6u
                : firstCreatureSlot;
        auto canUseSlot = [&](unsigned s) {
          if (cont.native.ownerPlanner) {
            const auto &primary = *cont.native.ownerPlanner;
            if (primary.actor == s ||
                std::find(primary.members.begin(), primary.members.end(), s) !=
                    primary.members.end()) {
              return false;
            }
          }
          if (cont.native.worldSummonGenerations &&
              s < cont.native.worldSummonGenerations->size() &&
              (*cont.native.worldSummonGenerations)[s] == 0u) {
            return false;
          }
          return !cont.world.creatures[s].ai.active;
        };
        cs::NativeCreatureGeometry geom(cont, profile_.native);
        int spawned = 0;
        for (const auto &mc : profile_.mps->creatures) {
          if (spawned >= config_.maxWanderingCreatures)
            break;
          const int roll =
              int((cs::model::nextRandom(mapRng) & 0x7fffffffu) % 99u) + 1;
          const int offset = lookupOffset(config_.creatureDeployOffsets,
                                          static_cast<std::int32_t>(mc.type));
          if (roll - offset > int(mc.chance))
            continue;
          const auto spIt = profile_.dynamicSpecies.find(mc.type);
          if (spIt == profile_.dynamicSpecies.end())
            continue;
          unsigned chosenSlot = UINT32_MAX;
          for (unsigned s = firstCreatureSlot; s < maxWanderingPoolSlot; ++s) {
            if (canUseSlot(s)) {
              chosenSlot = s;
              break;
            }
          }
          if (chosenSlot == UINT32_MAX)
            break;
          const auto &sp = spIt->second;
          // Exact Chaos.exe 0x004f055c..0x004f058a: MPS creature record +0x18 (mc.owner)
          // specifies the PE32 Army_N owner index (0..7), not hardcoded "Wandering".
          int spawnOwner = wanderingOwner;
          if (!config_.pe32ArmyIndices.empty() && mc.owner < 8u) {
            for (const auto &[armyKey, idx] : config_.pe32ArmyIndices) {
              if (idx == int(mc.owner)) {
                if (const auto ait = armyOwners_.find(armyKey); ait != armyOwners_.end())
                  spawnOwner = ait->second;
                else
                  spawnOwner = ensureArmyOwner(armyKey);
                break;
              }
            }
          }
          applyLoadedSpeciesToActor(cont, chosenSlot, spawnOwner, sp);
          auto &actor = cont.world.creatures[chosenSlot];
          std::optional<cs::model::Cell> stand;
          if (mc.position.x >= 0 && mc.position.x < cont.world.dimensions.x &&
              mc.position.y >= 0 && mc.position.y < cont.world.dimensions.y &&
              mc.position.z >= 0 && mc.position.z < cont.world.dimensions.z &&
              geom.legal(actor, mc.position)) {
            stand = mc.position;
          } else {
            stand = findLegalStandNear(cont, actor, mc.position, sp.canFly);
          }
          if (!stand) {
            actor.ai.active = false;
            actor.ai.health = 0;
            continue;
          }
          if (cs::isOrdinaryCombatType(mc.type) && chosenSlot < cont.generations.size() &&
              chosenSlot >= firstCreatureSlot) {
            ++cont.generations[chosenSlot];
          }
          const std::uint32_t chosenGen =
              chosenSlot < cont.generations.size() ? cont.generations[chosenSlot] : 1u;
          actor.ai.active = true;
          actor.ai.position = *stand;
          actor.destination = *stand;
          actor.chosenDestination = *stand;
          actor.ai.home = *stand;
          if (!cont.native.regions.empty()) {
            int bestReg = -1;
            int bestDist = INT32_MAX;
            for (std::size_t ri = 0; ri < cont.native.regions.size(); ++ri) {
              const int d = cs::model::creatureDistance(*stand, cont.native.regions[ri].position,
                                                        cont.world.dimensions);
              if (d < bestDist) {
                bestDist = d;
                bestReg = int(ri);
              }
            }
            actor.region = bestReg;
          }
          cont.execution[chosenSlot].roamHome = *stand;
          // Exact Chaos.exe 0x004f05da..0x004f060d: MPS parameters[3..5] populate
          // roamRange (+0xbdb), roamKind (+0xbdf), and flag704 (+0x704);
          // CreatureDef.WanderDist (+0x6a6501) populates roamAnnulus (+0xbe3).
          cont.execution[chosenSlot].roamRange = mc.roamRange;
          cont.execution[chosenSlot].roamKind = mc.roamKind;
          actor.ai.flag704 = mc.flag704 != 0;
          geom.snap(actor, *stand);
          geom.reserve(actor, *stand, true);
          commands.reset(actor);
          if (cont.native.ownerVisibility &&
              chosenSlot < cont.native.ownerVisibility->definitions.size()) {
            cont.native.ownerVisibility->definitions[chosenSlot] = sp.sight;
            const auto &sharing = cont.native.ownerVisibility->sharing;
            const unsigned ao = static_cast<unsigned>(spawnOwner);
            for (unsigned observer = 0; observer < 8u; ++observer) {
              actor.ai.visible[observer] =
                  (observer == ao || (cont.world.relation[ao][observer] && sharing[ao][observer]))
                      ? 30
                      : 0;
            }
          }
          resetCombatSlot(cont, chosenSlot, sp.maximumHealth);
          if (cs::isOrdinaryCombatType(mc.type) && chosenSlot >= firstCreatureSlot) {
            if (cont.native.worldSummonGenerations &&
                chosenSlot < cont.native.worldSummonGenerations->size()) {
              (*cont.native.worldSummonGenerations)[chosenSlot] = chosenGen;
            }
            if (cont.native.wizards && chosenSlot < cont.native.wizards->usedSummonSlots.size())
              cont.native.wizards->usedSummonSlots[chosenSlot] = 1u;
          }
          syncMixedSummonSource(cont, chosenSlot);
          // Exact Chaos.exe 0x004f058a -> 0x00506290 -> 0x00520790: each spawned
          // wandering creature consumes 2 mainRng draws (0x00516870 + 0x0050dbe4).
          (void)cs::model::nextRandom(mapRng);
          (void)cs::model::nextRandom(mapRng);
          ++spawned;
        }
      });
    }
  }

  // Exact Chaos.exe 0x00560d20..0x00560db0 -> 0x00465650(playerArmy, 1):
  // If a DEPLOYMENT event marks KeyCharacter = True for an actor that already exists
  // on mission load, lock its army's alliance against friendly-fire betrayal.
  for (const auto &keyChar : runner_.keyDeploymentCharacters()) {
    if (const auto *existing = findActor(keyChar)) {
      if (!existing->army.empty() && !config_.playerArmy.empty() &&
          !eqIgnoreCase(existing->army, config_.playerArmy)) {
        runner_.lockArmyAlliance(existing->army, config_.playerArmy, true);
      }
    }
  }
}

void CampaignMissionSession::initializeChangedLocationSnapshots(
    const cs::Continuation &baseline) {
  const auto &baselineCells = baseline.native.cells;
  const auto baselineDims = baseline.world.dimensions;
  changedLocationSnapshots_.clear();
  if (baselineCells.empty() || baselineDims.x <= 0 || baselineDims.y <= 0 || baselineDims.z <= 0)
    return;
  const std::size_t expectedSize =
      std::size_t(baselineDims.x) * std::size_t(baselineDims.y) * std::size_t(baselineDims.z);
  if (baselineCells.size() < expectedSize)
    return;

  auto wrapCoord = [](int v, int dim) {
    while (v < 0)
      v += dim;
    while (v >= dim)
      v -= dim;
    return v;
  };
  const bool identityTransform =
      config_.coordTransform.scriptWidth <= 0 || config_.coordTransform.scriptHeight <= 0 ||
      config_.coordTransform.arenaWidth <= 4 || config_.coordTransform.arenaHeight <= 4;

  // Exact Chaos.exe 0x0056094c..0x00560b30: snapshot up to 100 initial map tile IDs
  // across all ChangedLocation boxes so buildWorldView() detects live terrain edits.
  std::size_t totalCached = 0u;
  for (const auto &locName : runner_.changedLocationNames()) {
    if (totalCached >= game::kPe32MaxChangedLocationTiles)
      break;
    const auto boxes = runner_.areas().findAreas(locName);
    if (boxes.empty())
      continue;
    ChangedLocationSnapshot snap;
    snap.locationName = locName;
    for (const auto &box : boxes) {
      if (totalCached >= game::kPe32MaxChangedLocationTiles)
        break;
      const int zMin = std::clamp(box.minPoint.z, 0, baselineDims.z - 1);
      const int zMax = std::clamp(box.maxPoint.z, 0, baselineDims.z - 1);
      for (int z = zMin; z <= zMax && totalCached < game::kPe32MaxChangedLocationTiles; ++z) {
        for (int y = box.minPoint.y;
             y <= box.maxPoint.y && totalCached < game::kPe32MaxChangedLocationTiles; ++y) {
          for (int x = box.minPoint.x;
               x <= box.maxPoint.x && totalCached < game::kPe32MaxChangedLocationTiles; ++x) {
            int ax = 0;
            int ay = 0;
            int az = z;
            if (identityTransform) {
              ax = wrapCoord(x, baselineDims.x);
              ay = wrapCoord(y, baselineDims.y);
            } else {
              const auto mapped = config_.coordTransform.toArena({x, y, z}, baselineDims.z);
              ax = std::clamp(mapped.x, 0, baselineDims.x - 1);
              ay = std::clamp(mapped.y, 0, baselineDims.y - 1);
              az = std::clamp(mapped.z, 0, baselineDims.z - 1);
            }
            const std::size_t idx =
                (std::size_t(az) * std::size_t(baselineDims.y) + std::size_t(ay)) *
                    std::size_t(baselineDims.x) +
                std::size_t(ax);
            if (idx < baselineCells.size()) {
              snap.baselineTiles.emplace_back(idx, baselineCells[idx].kind);
              ++totalCached;
            }
          }
        }
      }
    }
    if (!snap.baselineTiles.empty())
      changedLocationSnapshots_.push_back(std::move(snap));
  }
}

bool CampaignMissionSession::isActorScriptControlled(std::string_view actorName) const {
  return runner_.hasPendingCommandForCharacter(actorName);
}

void CampaignMissionSession::syncDiplomacyToSession() {
  const auto &dip = runner_.diplomacy();
  const auto &names = dip.armyNames();
  if (names.empty())
    return;
  for (const auto &n : names)
    (void)ensureArmyOwner(n);

  session_.mutate([&](cs::Continuation &c) {
    for (unsigned i = 0; i < 8; ++i)
      c.world.relation[i][i] = 1;
    if (c.native.ownerVisibility) {
      for (auto &row : c.native.ownerVisibility->sharing)
        row.fill(0u);
    }
    if (c.native.regionalDanger) {
      for (unsigned i = 0; i < 8; ++i) {
        c.native.regionalDanger->inputs.shared[i].fill(0u);
        c.native.regionalDanger->inputs.shared[i][i] = 1u;
      }
    }
    for (std::size_t i = 0; i < names.size(); ++i) {
      const int ownerA = ownerForArmy(names[i]);
      if (ownerA < 0 || ownerA >= 8)
        continue;
      for (std::size_t j = 0; j < names.size(); ++j) {
        const int ownerB = ownerForArmy(names[j]);
        if (ownerB < 0 || ownerB >= 8 || ownerA == ownerB)
          continue;
        const bool friendly = dip.areFriendly(names[i], names[j]);
        // Exact Chaos.exe (0x460b30 / 0x4616f4 / 0x460c90 / 0x55378f):
        // Army_N F/E relations set +0x18 only; vision sharing (+0x20) defaults
        // to 0 and is enabled only by explicit DIPLOMACY ViewArmy/CanView events.
        // sharing[sourceOwner][viewerOwner] means viewerOwner sees through
        // sourceOwner's eyes, matching dip.canView(viewer=names[j], viewed=names[i]).
        const bool shareVision = dip.canView(names[j], names[i]);
        c.world.relation[static_cast<std::size_t>(ownerA)][static_cast<std::size_t>(ownerB)] =
            friendly ? 1u : 0u;
        if (c.native.ownerVisibility) {
          c.native.ownerVisibility->sharing[static_cast<std::size_t>(ownerA)]
                                           [static_cast<std::size_t>(ownerB)] =
              shareVision ? 1u : 0u;
        }
        if (c.native.regionalDanger) {
          c.native.regionalDanger->inputs.shared[static_cast<std::size_t>(ownerA)]
                                                [static_cast<std::size_t>(ownerB)] =
              shareVision ? 1u : 0u;
        }
      }
    }
    if (c.native.ownerVisibility) {
      const auto &sharing = c.native.ownerVisibility->sharing;
      for (auto &actor : c.world.creatures) {
        if (!actor.ai.active || actor.ai.owner < 0 || actor.ai.owner >= 8)
          continue;
        const auto ao = static_cast<std::size_t>(actor.ai.owner);
        for (std::size_t obs = 0; obs < 8u; ++obs) {
          if (obs == ao || (c.world.relation[ao][obs] && sharing[ao][obs]))
            actor.ai.visible[obs] = 30;
          else if (c.native.tick == 0u)
            actor.ai.visible[obs] = 0;
        }
      }
    }
  });
}

const MissionActorBinding *CampaignMissionSession::findActor(std::string_view name) const {
  for (const auto &a : actors_) {
    if (eqIgnoreCase(a.name, name))
      return &a;
  }
  return nullptr;
}

MissionActorBinding *CampaignMissionSession::findActorMutable(std::string_view name) {
  for (auto &a : actors_) {
    if (eqIgnoreCase(a.name, name))
      return &a;
  }
  return nullptr;
}

std::optional<cs::model::Cell> CampaignMissionSession::findLegalStandNear(
    const cs::Continuation &c,
    const cs::model::AutonomousCreature &probe,
    cs::model::Cell target,
    bool allowAir) const {
  cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c), profile_.native);
  const auto dims = c.world.dimensions;
  const int maxX = std::max(0, dims.x - int(probe.width));
  const int maxY = std::max(0, dims.y - int(probe.width));
  const int cx = std::clamp(target.x, 0, maxX);
  const int cy = std::clamp(target.y, 0, maxY);
  const int cz = std::clamp(target.z, 1, std::max(1, dims.z - 2));

  auto tryCell = [&](int x, int y, bool allowFarZ) -> std::optional<cs::model::Cell> {
    if (x < 0 || x > maxX || y < 0 || y > maxY)
      return std::nullopt;
    // Try preferred Z first, then nearby ground layers (|dz| <= 3).
    for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
      const int z = cz + dz;
      if (z < 1 || z >= dims.z - 1)
        continue;
      const cs::model::Cell q{x, y, z};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return q;
    }
    if (allowFarZ) {
      for (int z = dims.z - 2; z >= 1; --z) {
        const cs::model::Cell q{x, y, z};
        if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
          return q;
      }
    }
    return std::nullopt;
  };

  // Search same-floor stands (|dz| <= 3) at r=0..maxRadius BEFORE falling back to
  // arbitrary far-Z layers (prevents snapping spawns/portals onto temple roofs or
  // tree canopies when a ground-level stand exists 1 tile away).
  const int maxRadius = std::min(16, std::max(dims.x, dims.y));
  for (bool allowFarZ : {false, true}) {
    if (auto exact = tryCell(cx, cy, allowFarZ))
      return exact;
    for (int r = 1; r <= maxRadius; ++r) {
      // Match Chaos.exe EVT deploy search (0x568a8c): clockwise cardinals (+x, +y, -x, -y)
      // before diagonals (matches Redcap on hard 1=[24,57,5], Redcap on hard 2=[23,58,5]).
      const int cardinals[4][2] = {{r, 0}, {0, r}, {-r, 0}, {0, -r}};
      for (const auto &o : cardinals) {
        if (auto found = tryCell(cx + o[0], cy + o[1], allowFarZ))
          return found;
      }
      for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue;
          if (dx == 0 || dy == 0)
            continue;
          if (auto found = tryCell(cx + dx, cy + dy, allowFarZ))
            return found;
        }
      }
    }
  }
  return std::nullopt;
}

game::ScenarioWorldView CampaignMissionSession::buildWorldView() const {
  game::ScenarioWorldView view;
  const auto &c = session_.continuation();
  view.completedRegions = config_.completedRegions;
  view.observedInterfaceCommands = observedInterfaceCommands_;
  view.observedTutorialCommands = observedTutorialCommands_;
  view.selectedTutorialSpell = selectedTutorialSpell_;
  view.selectedCreatureType = selectedCreatureType_;
  view.gainedItems = gainedItems_;

  // Player alignment from slot 0 spellbook if present.
  if (c.native.wizards && !c.native.wizards->controllers.empty()) {
    const int bal = c.native.wizards->controllers[0].spellbook.alignmentBalance;
    if (bal > 0) view.playerAlignment = "LAW";
    else if (bal < 0) view.playerAlignment = "CHAOS";
    else view.playerAlignment = "NEUTRAL";
  } else {
    view.playerAlignment = "NEUTRAL";
  }

  for (const auto &b : actors_) {
    game::ScenarioActorState st;
    st.name = b.name;
    st.army = b.army;
    st.speciesId = b.speciesId;
    st.isWizard = b.isWizard;
    st.artefacts = b.artefacts;
    st.discovered = b.discovered;
    st.selected = (!selectedActorLower_.empty() && asciiLower(b.name) == selectedActorLower_);

    if (b.exited) {
      st.status = game::ScenarioCharacterStatus::exitedFromBattle;
      st.position = b.lastScriptPosition;
      st.health = 0;
      st.maxHealth = 100;
    } else if (b.slot < c.world.creatures.size() &&
               (b.slot >= c.generations.size() || c.generations[b.slot] == b.generation)) {
      const auto &a = c.world.creatures[b.slot];
      st.position = (a.ai.position == b.lastArenaPosition)
                        ? b.lastScriptPosition
                        : config_.coordTransform.toScript(a.ai.position);
      st.health = static_cast<std::int32_t>(a.ai.health);
      st.maxHealth = static_cast<std::int32_t>(std::max(1u, a.ai.maximumHealth));
      st.status = isLiving(a) ? game::ScenarioCharacterStatus::aliveInBattle
                              : game::ScenarioCharacterStatus::deadInBattle;
      if (b.isWizard && c.native.wizards) {
        if (b.slot < c.native.wizards->admission.resource.size())
          st.mana = static_cast<std::int32_t>(c.native.wizards->admission.resource[b.slot] / 256u);
        for (const auto &ctrl : c.native.wizards->controllers) {
          if (ctrl.actor == b.slot) {
            st.maxMana = static_cast<std::int32_t>(std::max(1u, ctrl.maximumMana));
            break;
          }
        }
      }
      // Project visibility into visibleTargets and discovered flag.
      if (isLiving(a)) {
        if (a.ai.visible[0] != 0)
          st.discovered = true;
        for (const auto &[armyKey, ownerIdx] : armyOwners_) {
          if (ownerIdx >= 0 && ownerIdx < 8 && a.ai.visible[static_cast<std::size_t>(ownerIdx)] != 0) {
            view.visibleTargets.insert(armyKey + ":" + asciiLower(b.name));
          }
        }
      }
    } else {
      st.status = game::ScenarioCharacterStatus::deadInBattle;
      st.position = b.lastScriptPosition;
      st.health = 0;
    }

    view.actors.push_back(std::move(st));
  }

  // Project living unbound creatures (player/AI summons and MPS wandering creatures)
  // so spatial EVT triggers (TriggerTarget = CREATURE_TYPE + TriggerArmy + TriggerLocation,
  // e.g. CelticScript1 EVENT_18 Bridge Collapse, EVENT_39 Tutorial PoP, EVENT_52) match
  // summoned creatures just like Chaos.exe.
  std::set<unsigned> boundSlots;
  for (const auto &b : actors_) {
    if (!b.exited)
      boundSlots.insert(b.slot);
  }
  auto armyNameForOwner = [&](int owner) -> std::string {
    for (const auto &name : runner_.diplomacy().armyNames()) {
      if (ownerForArmy(name) == owner)
        return name;
    }
    for (const auto &[k, v] : armyOwners_) {
      if (v == owner)
        return k;
    }
    return owner == 0 ? (config_.playerArmy.empty() ? std::string("Player") : config_.playerArmy)
                      : std::string{};
  };
  for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
    if (boundSlots.count(slot) != 0u)
      continue;
    const auto &a = c.world.creatures[slot];
    if (!isLiving(a))
      continue;
    game::ScenarioActorState st;
    st.name = "__slot_" + std::to_string(slot);
    st.army = armyNameForOwner(a.ai.owner);
    st.speciesId = static_cast<std::int32_t>(a.ai.type);
    st.isWizard = cs::model::isWizardKind(a.ai.kind);
    st.position = config_.coordTransform.toScript(a.ai.position);
    st.health = static_cast<std::int32_t>(a.ai.health);
    st.maxHealth = static_cast<std::int32_t>(std::max(1u, a.ai.maximumHealth));
    st.status = game::ScenarioCharacterStatus::aliveInBattle;
    st.discovered = (a.ai.visible[0] != 0);
    view.actors.push_back(std::move(st));
  }

  // Project active world objects and collectible map items as ground artefacts.
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active) {
      view.groundArtefacts.emplace_back(static_cast<std::int32_t>(obj.objectType),
                                        config_.coordTransform.toScript(obj.position));
    }
  }
  if (c.native.wizards) {
    for (const auto &item : c.native.wizards->strategic.items) {
      if (item.active && item.kind == cs::NativeMapItemKind::ingredient) {
        // Ingredient IDs 0..20 correspond to artefact IDs 97..117 in scripts.
        view.groundArtefacts.emplace_back(static_cast<std::int32_t>(97u + item.itemId),
                                          config_.coordTransform.toScript(item.position));
      }
    }
  }

  // Exact Chaos.exe 0x0056094c..0x00560b30 ChangedLocation detection:
  // report any snapshotted area whose live tile kind differs from its baseline tile ID.
  for (const auto &snap : changedLocationSnapshots_) {
    for (const auto &[idx, initialKind] : snap.baselineTiles) {
      if (idx < c.native.cells.size() && c.native.cells[idx].kind != initialKind) {
        view.changedLocations.insert(snap.locationName);
        break;
      }
    }
  }

  return view;
}

bool CampaignMissionSession::pausedForDialogue() const {
  return config_.pauseSimulationOnDialogue && runner_.pendingDialogueEventId().has_value();
}

std::optional<MissionDialogueRecord> CampaignMissionSession::pendingDialogue() const {
  const auto id = runner_.pendingDialogueEventId();
  if (!id)
    return std::nullopt;
  for (auto it = dialogues_.rbegin(); it != dialogues_.rend(); ++it) {
    if (it->eventId == *id && !it->acknowledged)
      return *it;
  }
  return std::nullopt;
}

bool CampaignMissionSession::acknowledgeDialogue(std::uint32_t eventId) {
  if (!runner_.acknowledgeDialogue(eventId))
    return false;
  for (auto it = dialogues_.rbegin(); it != dialogues_.rend(); ++it) {
    if (it->eventId == eventId && !it->acknowledged) {
      it->acknowledged = true;
      dispatchHermesDeparture(it->action);
      break;
    }
  }
  return true;
}

void CampaignMissionSession::command(const game::CreatureIntent &intent) {
  session_.command(intent);
}

bool CampaignMissionSession::activateInventoryArtifact(unsigned actorSlot, unsigned invIndex) {
  return encounter::activateInventoryArtifact(session_, profile_, actorSlot, invIndex);
}

bool CampaignMissionSession::movePlayerGroup(std::vector<game::Handle> group, game::Point anchor,
                                             Formation formation, bool queued, bool patrol) {
  if (outcome_ != MissionOutcome::inProgress || pausedForDialogue())
    return false;
  return moveGroup(session_, runtime_, profile_.native, std::move(group), anchor, formation, queued,
                   patrol, true);
}

bool CampaignMissionSession::targetPlayerGroup(const std::vector<game::Handle> &group,
                                               game::Handle target, bool queued, bool guard) {
  if (outcome_ != MissionOutcome::inProgress || pausedForDialogue())
    return false;
  return targetGroup(session_, runtime_, group, target, queued, guard, true);
}

bool CampaignMissionSession::stopPlayerGroup(const std::vector<game::Handle> &group) {
  if (group.empty() || outcome_ != MissionOutcome::inProgress || pausedForDialogue())
    return false;
  const auto &c = session_.continuation();
  const auto &slots = session_.slots();
  for (auto h : group) {
    if (h.slot >= slots.size() || !slots[h.slot].entity ||
        slots[h.slot].generation != h.generation ||
        slots[h.slot].entity->family != game::Family::creature ||
        h.slot >= c.world.creatures.size())
      return false;
    const auto &a = c.world.creatures[h.slot].ai;
    if (!a.active || !a.health || a.owner != 0)
      return false;
  }
  auto candidate = cs::LiveSession::fromState(session_.exportState(), runtime_);
  for (auto h : group)
    candidate.command({h, game::CreatureOrderKind::clear, {}, {}});
  session_ = std::move(candidate);
  return true;
}

void CampaignMissionSession::reseedSimulationRandom(std::uint32_t seed) {
  session_.mutate([seed](cs::Continuation &c) {
    c.native.random = cs::model::seedRandom(seed);
    if (c.native.wizards)
      c.native.wizards->random = cs::model::seedRandom(seed);
  });
}

game::ScenarioInterfaceCommandResult CampaignMissionSession::dispatchInterfaceCommand(
    std::string_view commandName,
    std::optional<std::int32_t> spellId,
    std::optional<std::int32_t> creatureType) {
  if (spellId.has_value())
    selectedTutorialSpell_ = spellId;
  if (creatureType.has_value())
    selectedCreatureType_ = creatureType;
  const auto worldView = buildWorldView();
  auto res = runner_.handleInterfaceCommand(
      commandName, selectedTutorialSpell_, selectedCreatureType_, worldView);
  if (res.dismissedDialogueEventId) {
    for (auto it = dialogues_.rbegin(); it != dialogues_.rend(); ++it) {
      if (it->eventId == *res.dismissedDialogueEventId && !it->acknowledged) {
        it->acknowledged = true;
        dispatchHermesDeparture(it->action);
        break;
      }
    }
  }
  if (!res.triggeredActions.empty()) {
    session_.batchMutate([&]() {
      for (const auto &act : res.triggeredActions)
        applyAction(act);
    });
    syncItemsAndPortals();
    updateMissionOutcome();
  }
  return res;
}

void CampaignMissionSession::recordInterfaceCommand(std::string commandName) {
  (void)dispatchInterfaceCommand(commandName, selectedTutorialSpell_, selectedCreatureType_);
}

void CampaignMissionSession::recordTutorialCommand(std::string commandName) {
  observedTutorialCommands_.insert(std::move(commandName));
}

void CampaignMissionSession::setSelectedActor(std::string_view actorName) {
  selectedActorLower_ = asciiLower(trim(actorName));
}

void CampaignMissionSession::setSelectedTutorialSpell(std::optional<std::int32_t> spellId) {
  selectedTutorialSpell_ = spellId;
}

void CampaignMissionSession::setSelectedCreatureType(std::optional<std::int32_t> creatureType) {
  selectedCreatureType_ = creatureType;
}

void CampaignMissionSession::awardIngredient(std::uint32_t ingredientId) {
  need(ingredientId < 21u, "ingredient ID out of range (0..20)");
  const bool newlyAwarded = awardedIngredients_.insert(ingredientId).second;
  gainedItems_.insert(static_cast<std::int32_t>(ingredientId));
  if (newlyAwarded) {
    rewardHistory_.push_back(
        {runner_.elapsedTicks(), MissionRewardKind::ingredient,
         static_cast<std::int64_t>(ingredientId),
         std::string("Ingredient acquired: ") + missionIngredientName(ingredientId)});
  }
  session_.mutate([&](cs::Continuation &c) {
    if (c.native.wizards && !c.native.wizards->controllers.empty()) {
      auto &ctrl = c.native.wizards->controllers[0];
      ctrl.spellbook.ingredients[ingredientId] += 1u;
      if (ctrl.spellbook.enabled)
        cs::recomputeWizardSpellbook(ctrl, c.native.wizards->ingredientRecipes);
    }
  });
}

bool CampaignMissionSession::relocateActor(std::string_view actorName,
                                           const game::Point &scriptPosition) {
  auto *binding = findActorMutable(actorName);
  if (!binding || binding->exited)
    return false;
  bool moved = false;
  session_.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
    if (binding->slot >= c.world.creatures.size())
      return;
    auto &a = c.world.creatures[binding->slot];
    if (!isLiving(a))
      return;
    const auto arenaTarget = config_.coordTransform.toArena(scriptPosition, c.world.dimensions.z);
    cs::NativeCreatureGeometry geom(c, profile_.native);
    geom.reserve(a, a.ai.position, false);
    const auto stand = findLegalStandNear(c, a, arenaTarget, a.ai.flying != 0);
    if (!stand) {
      geom.reserve(a, a.ai.position, true);
      return;
    }
    a.ai.position = *stand;
    a.destination = *stand;
    a.chosenDestination = *stand;
    geom.snap(a, *stand);
    geom.reserve(a, *stand, true);
    if (binding->slot < c.actions.motion.size()) {
      const unsigned dir = c.actions.motion[binding->slot].direction;
      c.actions.motion[binding->slot] = {};
      c.actions.motion[binding->slot].direction = dir;
    }
    commands.reset(a);
    moved = true;
  });
  if (moved) {
    binding->lastArenaPosition = session_.continuation().world.creatures[binding->slot].ai.position;
    binding->lastScriptPosition = scriptPosition;
  }
  return moved;
}

bool CampaignMissionSession::defeatActor(std::string_view actorName) {
  auto *binding = findActorMutable(actorName);
  if (!binding || binding->exited)
    return false;
  bool defeated = false;
  session_.mutate([&](cs::Continuation &c) {
    if (binding->slot >= c.world.creatures.size())
      return;
    auto &a = c.world.creatures[binding->slot];
    if (!isLiving(a))
      return;
    cs::NativeCreatureGeometry geom(c, profile_.native);
    geom.reserve(a, a.ai.position, false);
    a.ai.health = 0;
    a.ai.active = false;
    syncMixedSummonSource(c, binding->slot);
    defeated = true;
  });
  if (defeated)
    updateMissionOutcome();
  return defeated;
}

bool CampaignMissionSession::exitActorThroughPortal(std::string_view actorName) {
  auto *binding = findActorMutable(actorName);
  if (!binding || binding->exited)
    return false;
  binding->exited = true;
  session_.mutate([&](cs::Continuation &c) {
    if (binding->slot >= c.world.creatures.size())
      return;
    auto &a = c.world.creatures[binding->slot];
    if (a.ai.active) {
      cs::NativeCreatureGeometry geom(c, profile_.native);
      geom.reserve(a, a.ai.position, false);
      a.ai.active = false;
      syncMixedSummonSource(c, binding->slot);
    }
  });
  if (eqIgnoreCase(binding->name, config_.playerName)) {
    // Exact Chaos.exe 0x004934f1 -> 0x0056c7a0 ScriptManager::CheckCorneliusExit():
    // evaluate idle exit-gate DIALOGUE events (DependentCharacter == playerName,
    // EXITED_FROM_BATTLE, SpeakingCharacter == playerName) BEFORE granting victory.
    const auto gate = runner_.evaluatePlayerExitGate(buildWorldView(), config_.playerName);
    if (!gate.canExit) {
      outcome_ = MissionOutcome::defeat;
      defeatReason_ = trim(gate.defeatReason);
    } else {
      outcome_ = MissionOutcome::victory;
      rewardHistory_.push_back(
          {runner_.elapsedTicks(), MissionRewardKind::portalExited, 0,
           binding->name + " exited through the mission portal"});
    }
  }
  return true;
}

unsigned CampaignMissionSession::addWorldObject(cs::NativeWorldObject object) {
  const bool wasActive = object.active;
  unsigned id = 0;
  session_.mutate([&](cs::Continuation &c) {
    id = encounter::addWorldObject(c, std::move(object));
  });
  if (wasActive)
    knownActiveWorldObjects_.insert(id);
  return id;
}

bool CampaignMissionSession::damageWorldObject(unsigned objectId, unsigned amount) {
  bool destroyed = false;
  session_.mutate([&](cs::Continuation &c) {
    destroyed = encounter::damageWorldObject(c, objectId, amount);
  });
  return destroyed;
}

void CampaignMissionSession::addPortal(MissionPortal portal) {
  ++stats_.portalsOpened;
  portals_.push_back(std::move(portal));
}

std::optional<MissionRewardNotice> CampaignMissionSession::latestReward() const {
  if (rewardHistory_.empty())
    return std::nullopt;
  return rewardHistory_.back();
}

bool CampaignMissionSession::playerExitedViaPortal() const {
  const auto *player = findActor(config_.playerName);
  return player != nullptr && player->exited;
}

const MissionPortal *CampaignMissionSession::findOpenPortalNear(cs::model::Cell arenaCell,
                                                                int maxChebyshevXY,
                                                                int maxDeltaZ) const {
  const auto dims = continuation().world.dimensions;
  auto wrappedAbs = [](int a, int b, int span) {
    int delta = std::abs(a - b);
    if (span > 0)
      delta = std::min(delta, span - delta);
    return delta;
  };
  for (const auto &portal : portals_) {
    if (!portal.open)
      continue;
    const int dxy = std::max(wrappedAbs(arenaCell.x, portal.arenaPosition.x, dims.x),
                             wrappedAbs(arenaCell.y, portal.arenaPosition.y, dims.y));
    const int dz = std::abs(arenaCell.z - portal.arenaPosition.z);
    if (dxy <= maxChebyshevXY && dz <= maxDeltaZ)
      return &portal;
  }
  return nullptr;
}

void CampaignMissionSession::grantItem(std::int32_t objectId) {
  if (objectId <= 0)
    return;
  gainedItems_.insert(objectId);
  if (auto *player = findActorMutable(config_.playerName)) {
    if (std::find(player->artefacts.begin(), player->artefacts.end(), objectId) ==
        player->artefacts.end()) {
      player->artefacts.push_back(objectId);
    }
  }
}

std::optional<cs::model::Cell>
CampaignMissionSession::resolvePortalEntryStand(const MissionPortal &portal) const {
  const auto &c = session_.continuation();
  if (c.world.creatures.empty())
    return std::nullopt;
  unsigned probeSlot = 0u;
  if (const auto *player = findActor(config_.playerName);
      player && player->slot < c.world.creatures.size()) {
    probeSlot = player->slot;
  }
  const auto &probe = c.world.creatures[probeSlot];
  return findLegalStandNear(c, probe, portal.arenaPosition, probe.ai.flying != 0);
}

void CampaignMissionSession::syncItemsAndPortals() {
  const auto &c = session_.continuation();
  // Mirror collected player wizard ingredients into ScenarioRunner gainedItems.
  if (c.native.wizards && !c.native.wizards->controllers.empty()) {
    const auto &inv = c.native.wizards->controllers[0].spellbook.ingredients;
    for (std::uint32_t id = 0; id < 21u; ++id) {
      if (inv[id] > 0u) {
        if (awardedIngredients_.insert(id).second) {
          rewardHistory_.push_back(
              {runner_.elapsedTicks(), MissionRewardKind::ingredient,
               static_cast<std::int64_t>(id),
               std::string("Ingredient acquired: ") + missionIngredientName(id)});
        }
        gainedItems_.insert(static_cast<std::int32_t>(id));
      }
    }
  }

  // Mirror collected player world objects (e.g. keys, quest artefacts) into gainedItems_.
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active) {
      knownActiveWorldObjects_.insert(obj.id);
    } else if (knownActiveWorldObjects_.erase(obj.id) > 0u && obj.objectType > 0u &&
               obj.category != cs::NativeWorldObjectKind::destructible) {
      gainedItems_.insert(static_cast<std::int32_t>(obj.objectType));
      if (auto *player = findActorMutable(config_.playerName)) {
        const auto keyId = static_cast<std::int32_t>(obj.objectType);
        if (std::find(player->artefacts.begin(), player->artefacts.end(), keyId) ==
            player->artefacts.end()) {
          player->artefacts.push_back(keyId);
        }
      }
    }
  }

  // Update cached script positions and check wizard portal entry.
  for (auto &b : actors_) {
    if (b.exited || b.slot >= c.world.creatures.size())
      continue;
    const auto &a = c.world.creatures[b.slot];
    if (isLiving(a)) {
      if (!(a.ai.position == b.lastArenaPosition)) {
        b.lastArenaPosition = a.ai.position;
        b.lastScriptPosition = config_.coordTransform.toScript(a.ai.position);
      }
      if (a.ai.visible[0] != 0)
        b.discovered = true;
    }
  }

  // Authentic Chaos.exe 0x004933d0..0x00493529: when the living player wizard steps
  // onto an open exit portal pedestal, capture and freeze them upright (Stun(-1, mode=3))
  // to run the 50-tick 4-quadrant golden PORTAL_RING + Unsummon (PRINTFX_8) sequence
  // instead of instantaneously popping victory 1 tile away.
  if (outcome_ == MissionOutcome::inProgress && !portals_.empty()) {
    const auto *player = findActor(config_.playerName);
    const bool alreadyEntering = std::any_of(
        portals_.begin(), portals_.end(), [&](const MissionPortal &p) {
          return p.entryStarted && eqIgnoreCase(p.exitCharacter, config_.playerName);
        });
    if (player && !player->exited && !alreadyEntering &&
        player->slot < c.world.creatures.size()) {
      const auto &a = c.world.creatures[player->slot];
      if (isLiving(a)) {
        const auto dims = c.world.dimensions;
        auto wrappedAbs = [](int u, int v, int span) {
          int delta = std::abs(u - v);
          if (span > 0)
            delta = std::min(delta, span - delta);
          return delta;
        };
        auto cellOccupiedByOther = [&](cs::model::Cell cell) -> bool {
          for (unsigned s = 0; s < c.world.creatures.size(); ++s) {
            if (s == player->slot)
              continue;
            const auto &other = c.world.creatures[s];
            if (!isLiving(other))
              continue;
            if (other.ai.position.x == cell.x && other.ai.position.y == cell.y &&
                std::abs(other.ai.position.z - cell.z) <= 1) {
              return true;
            }
          }
          return false;
        };
        MissionPortal *captured = nullptr;
        for (auto &portal : portals_) {
          if (!portal.open || portal.entryStarted || !portal.exitCharacter.empty())
            continue;
          const int dxy = std::max(wrappedAbs(a.ai.position.x, portal.arenaPosition.x, dims.x),
                                   wrappedAbs(a.ai.position.y, portal.arenaPosition.y, dims.y));
          const int dz = std::abs(a.ai.position.z - portal.arenaPosition.z);
          const bool onCenter = (dxy == 0 && dz <= 1);
          const auto entryStand = resolvePortalEntryStand(portal);
          const bool centerUnstandable =
              !entryStand.has_value() ||
              entryStand->x != portal.arenaPosition.x ||
              entryStand->y != portal.arenaPosition.y;
          const bool aimedAtPortal =
              (a.destination.x == a.ai.position.x && a.destination.y == a.ai.position.y) ||
              (a.destination.x == portal.arenaPosition.x && a.destination.y == portal.arenaPosition.y);
          const bool stoppedBesideBlockedCenter =
              (dxy == 1 && dz <= 2 && !a.ai.motion && aimedAtPortal &&
               (cellOccupiedByOther(portal.arenaPosition) || centerUnstandable));
          if (onCenter || stoppedBesideBlockedCenter) {
            captured = &portal;
            break;
          }
        }
        if (captured) {
          captured->entryStarted = true;
          captured->entryElapsedTicks = 0;
          captured->exitCharacter = player->name;
          captured->exitingSlot = player->slot;
          captured->exitDelayTicks = 50;
          const cs::model::Cell portalCell = captured->arenaPosition;
          const unsigned slot = player->slot;
          const bool hasPedestal = 0x16eu < profile_.native.terrain.size();
          session_.mutateWithCommands(
              [&](cs::Continuation &mut, cs::model::OwnedCreatureCommands &commands) {
                if (slot >= mut.world.creatures.size())
                  return;
                auto &wiz = mut.world.creatures[slot];
                if (!isLiving(wiz))
                  return;
                cs::NativeCreatureGeometry geom(mut, profile_.native);
                geom.reserve(wiz, wiz.ai.position, false);
                wiz.ai.position = portalCell;
                wiz.destination = portalCell;
                wiz.chosenDestination = portalCell;
                geom.snap(wiz, portalCell);
                if (hasPedestal)
                  wiz.finePosition.z = portalCell.z * 16 + 8;
                geom.reserve(wiz, portalCell, true);
                if (slot < mut.actions.motion.size()) {
                  const unsigned dir = mut.actions.motion[slot].direction;
                  mut.actions.motion[slot] = {};
                  mut.actions.motion[slot].direction = dir;
                }
                wiz.ai.motion = 0;
                wiz.ai.behavior = 8; // Chaos.exe 0x0050d060 Stun(-1, mode=3)
                wiz.mode = 3;
                commands.reset(wiz);
              });
        }
      }
    }
  }
}

void CampaignMissionSession::updateMissionOutcome() {
  if (outcome_ != MissionOutcome::inProgress)
    return;
  const auto *player = findActor(config_.playerName);
  if (player && player->exited) {
    outcome_ = MissionOutcome::victory;
    return;
  }
  const bool playerExitingViaPortal = std::any_of(
      portals_.begin(), portals_.end(), [&](const MissionPortal &p) {
        return p.entryStarted && eqIgnoreCase(p.exitCharacter, config_.playerName);
      });
  const auto &c = session_.continuation();
  // Exact Chaos.exe 0x0056c290 ScriptManager::OnActorDeath(actor):
  // Any roster character with KeyCharacter=True (including the player wizard and
  // non-player allies like Lucan, Ariadne, Percival, Twigkindle, Lancelot, Theseus)
  // triggers mission defeat (0x006dbc27=1) upon death unless species 27 (Hermes) or
  // already EXITED_FROM_BATTLE (4).
  for (const auto &actor : actors_) {
    const bool isPlayer = eqIgnoreCase(actor.name, config_.playerName);
    if (!isPlayer && !actor.keyCharacter)
      continue;
    if (isPlayer && playerExitingViaPortal)
      continue;
    if (actor.slot >= c.world.creatures.size())
      continue;
    if (actor.exited)
      continue;
    if (isLiving(c.world.creatures[actor.slot]))
      continue;
    const auto deathOutcome = game::simulation::pe32EvtEvaluateActorDeath(
        actor.speciesId,
        actor.exited ? game::simulation::Pe32EvtDependentCharStatus::ExitedFromBattle
                     : game::simulation::Pe32EvtDependentCharStatus::AliveInBattle,
        isPlayer || actor.keyCharacter);
    if (deathOutcome.triggerMissionDefeat) {
      outcome_ = MissionOutcome::defeat;
      defeatReason_ = isPlayer ? std::string("You were killed.")
                               : ("You let " + actor.name + " die.");
      return;
    }
  }
}

MissionStepReport CampaignMissionSession::step(game::TickInput input) {
  MissionStepReport report;
  if (pausedForDialogue()) {
    report.simulationTick = session_.tick();
    report.scenarioTick = runner_.elapsedTicks();
    report.pausedForDialogue = true;
    report.pendingDialogueEventId = runner_.pendingDialogueEventId();
    report.outcome = outcome_;
    return report;
  }

  const std::int64_t expBefore = totalExperience_;
  const std::set<std::uint32_t> ingBefore = awardedIngredients_;
  const std::size_t portalsBefore = portals_.size();
  const bool exitedBefore = playerExitedViaPortal();
  const std::size_t rewardsBefore = rewardHistory_.size();
  const std::size_t doorEventsBefore = doorEventHistory_.size();

  // Advance active portal countdown timers and Chaos.exe 0x004933d0..0x00493529
  // portal-entry animations (both non-player PortalCharacter +25t EXITED_FROM_BATTLE
  // and player wizard 50-tick golden rings + Unsummon PRINTFX_8 vanish sequence).
  for (auto &portal : portals_) {
    if (portal.open && !portal.entryStarted && portal.countdown && *portal.countdown > 0) {
      --(*portal.countdown);
      if (*portal.countdown == 0)
        portal.open = false;
    }
    if (portal.entryStarted) {
      ++portal.entryElapsedTicks;
      const bool isPlayerPortal =
          !portal.exitCharacter.empty() &&
          eqIgnoreCase(portal.exitCharacter, config_.playerName);
      if (isPlayerPortal && portal.exitingSlot) {
        const unsigned slot = *portal.exitingSlot;
        const cs::model::Cell portalCell = portal.arenaPosition;
        const bool hasPedestal = 0x16eu < profile_.native.terrain.size();
        if (portal.entryElapsedTicks < 34u) {
          // Hold wizard upright and centered on the stone portal pedestal while
          // the 4 golden PORTAL_RING quadrants rise and PRINTFX_8 dissolves them.
          session_.mutate([&](cs::Continuation &c) {
            if (slot >= c.world.creatures.size())
              return;
            auto &wiz = c.world.creatures[slot];
            if (!wiz.ai.active)
              return;
            wiz.ai.position = portalCell;
            wiz.destination = portalCell;
            wiz.chosenDestination = portalCell;
            wiz.finePosition = {portalCell.x * 32, portalCell.y * 32,
                                portalCell.z * 16 + (hasPedestal ? 8 : 0)};
            wiz.ai.motion = 0;
            wiz.ai.behavior = 8;
            wiz.mode = 3;
            if (portal.entryElapsedTicks == 25u && slot < c.maintenance.size()) {
              // Exact Chaos.exe 0x0049345a -> 0x0051e820 Creature::Unsummon:
              // sets status8cd = -1 and triggers PRINTFX_8 water-ripple fade-out.
              c.maintenance[slot].status8cd = -1;
            }
          });
        } else if (portal.entryElapsedTicks == 34u) {
          // 9-tick PRINTFX_8 fade-out complete -> dematerialize wizard cleanly
          // (health stays > 0 so EncounterScene does not spawn WIZARD_DIE).
          session_.mutate([&](cs::Continuation &c) {
            if (slot >= c.world.creatures.size())
              return;
            auto &wiz = c.world.creatures[slot];
            if (!wiz.ai.active)
              return;
            cs::NativeCreatureGeometry geom(c, profile_.native);
            geom.reserve(wiz, wiz.ai.position, false);
            wiz.ai.active = false;
            syncMixedSummonSource(c, slot);
          });
        }
      }
      if (portal.exitDelayTicks && *portal.exitDelayTicks > 0) {
        --(*portal.exitDelayTicks);
        if (*portal.exitDelayTicks == 0 && !portal.exitCharacter.empty()) {
          const bool wasPlayer = eqIgnoreCase(portal.exitCharacter, config_.playerName);
          (void)exitActorThroughPortal(portal.exitCharacter);
          portal.exitDelayTicks.reset();
          if (!wasPlayer) {
            // Non-player PortalCharacter finished exiting; release the portal lock
            // so the open portal remains enterable by the player wizard.
            portal.entryStarted = false;
            portal.entryElapsedTicks = 0;
            portal.exitCharacter.clear();
            portal.exitingSlot.reset();
          }
        }
      } else if (!isPlayerPortal && !portal.exitDelayTicks) {
        portal.entryStarted = false;
        portal.entryElapsedTicks = 0;
        portal.exitCharacter.clear();
        portal.exitingSlot.reset();
      }
    }
  }

  // 1. Advance live native simulation (Phases 1..19 & Phase 23 post-creature/spell FOW).
  report.simulationEvents = session_.step(input);
  syncItemsAndPortals();
  advancePendingInteractions();

  // 2. Phase 19 world-object doors & pre-script victory/defeat evaluation (0x0046b86d..0x0046b87f),
  //    strictly before Phase 24 EVT Script VM so same-tick state is visible to ScenarioRunner.
  if (!doors_.doors().empty()) {
    const auto doorStep = doors_.step(buildDoorActorProbes());
    applyDoorStepResult(doorStep);
  }
  updateMissionOutcome();

  // 3. Phase 24 EVT Script VM (0x0046b90b..0x0046b915): runs LAST in simulation core,
  //    immediately after creatures, spells, world objects/doors, victory check, and FOW.
  const auto worldView = buildWorldView();
  report.scenarioActions = runner_.step(worldView);
  if (!report.scenarioActions.empty()) {
    session_.batchMutate([&]() {
      for (const auto &act : report.scenarioActions)
        applyAction(act);
    });
  }

  // 4. Chaos.exe 0x0046bb89 -> CreatureManager::UpdateVisibility (0x0052b540):
  //    12-phase staggered visibility scan runs once per tick after creatures,
  //    spells, and Phase 24 EVT Script VM.
  session_.mutate([&](cs::Continuation &cont) {
    cs::updateNativeOwnerVisibility(cont, profile_.native);
  });

  syncItemsAndPortals();
  updateMissionOutcome();

  report.simulationTick = session_.tick();
  report.scenarioTick = runner_.elapsedTicks();
  report.pausedForDialogue = pausedForDialogue();
  report.pendingDialogueEventId = runner_.pendingDialogueEventId();
  report.experienceGained = totalExperience_ - expBefore;
  for (std::uint32_t id : awardedIngredients_) {
    if (ingBefore.count(id) == 0)
      report.newlyAwardedIngredients.push_back(id);
  }
  for (std::size_t i = portalsBefore; i < portals_.size(); ++i)
    report.newlyOpenedPortals.push_back(portals_[i].eventId);
  report.playerExitedPortal = !exitedBefore && playerExitedViaPortal();
  for (std::size_t i = rewardsBefore; i < rewardHistory_.size(); ++i)
    report.rewards.push_back(rewardHistory_[i]);
  for (std::size_t i = doorEventsBefore; i < doorEventHistory_.size(); ++i)
    report.doorEvents.push_back(doorEventHistory_[i]);
  report.outcome = outcome_;
  return report;
}

} // namespace mnm::encounter
