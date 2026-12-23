#include "native_owner_visibility.hpp"
#include <stdexcept>
namespace mnm::command_session {
namespace {
model::VisibilityActor projection(const Continuation &c, unsigned i) {
  const auto &a = c.world.creatures.at(i);
  model::VisibilityActor out;
  out.slot = int(a.ai.slot);
  out.owner = a.ai.owner;
  out.type = int(a.ai.type);
  out.active = a.ai.active;
  out.health = int(a.ai.health);
  out.position = a.ai.position;
  out.finePosition = a.finePosition;
  out.hidden = a.specialVision;
  out.engaged = a.ai.engaged;
  out.incoming = a.ai.incoming;
  out.readiness = a.ai.readiness;
  out.target = a.ai.target;
  out.direction = c.actions.motion.at(i).direction;
  out.definition = c.native.ownerVisibility->definitions.at(i);
  out.observer = c.native.ownerVisibility->observers.at(i);
  out.visible = a.ai.visible;
  return out;
}
model::SightSampler sampler(const Continuation &c,
                            const NativeCreatureProfile &profile) {
  return [&c, &profile](model::Cell p, unsigned x, unsigned y, unsigned z) {
    const auto d = c.world.dimensions;
    if (p.x < 0 || p.x >= d.x || p.y < 0 || p.y >= d.y || p.z < 0 || p.z >= d.z)
      throw std::invalid_argument("native sight sample outside admitted map");
    const auto &cell =
        c.native.cells.at((std::size_t(p.z) * d.y + p.y) * d.x + p.x);
    const auto &terrain = profile.terrain.at(cell.kind);
    const auto *bits = reinterpret_cast<const unsigned char *>(&terrain);
    return model::SightSample{cell.kind != 0 || cell.occupant != 65535,
                              (bits[z * 8 + y] & (128u >> x)) != 0, false};
  };
}
} // namespace
void prepareNativeOwnerVisibility(
    Continuation &c, std::vector<model::SightDefinition> definitions,
    model::VisionRelations sharing) {
  if (!c.native.ownerKnowledge || !c.native.regionalDanger ||
      c.native.ownerVisibility || c.native.tick ||
      !c.native.ownerKnowledge->reset ||
      !c.native.regionalDanger->state.resetDanger ||
      !c.native.regionalDanger->state.resetDeduction ||
      definitions.size() != c.world.creatures.size())
    throw std::invalid_argument(
        "native visibility requires fresh knowledge and complete definitions");
  auto staged = c;
  staged.native.ownerVisibility.emplace();
  auto &v = *staged.native.ownerVisibility;
  v.definitions = std::move(definitions);
  v.sharing = sharing;
  v.observers.resize(staged.world.creatures.size());
  for (unsigned i = 0; i < v.observers.size(); ++i) {
    v.observers[i].fill(-1);
    auto &a = staged.world.creatures[i];
    for (unsigned o = 0; o < 8; ++o)
      a.ai.visible[o] = (a.ai.owner == int(o) ||
                         (staged.world.relation.at(unsigned(a.ai.owner))[o] &&
                          sharing.at(unsigned(a.ai.owner))[o]))
                            ? 30
                            : 0;
  }
  validate(staged);
  c = std::move(staged);
}
bool nativePointSight(const Continuation &c,
                      const NativeCreatureProfile &profile, unsigned observer,
                      model::Cell target) {
  return model::pointSight(projection(c, observer), target, c.world.dimensions,
                           0, sampler(c, profile));
}
bool nativeCellObservedByOwner(const Continuation &c,
                               const NativeCreatureProfile &profile, int owner,
                               model::Cell target) {
  if (owner < 0 || owner >= 8)
    return false;
  const auto d = c.world.dimensions;
  if (target.x < 0 || target.x >= d.x || target.y < 0 || target.y >= d.y ||
      target.z < 0 || target.z >= d.z)
    return false;
  const model::Cell targetFine{target.x * 32 + 16, target.y * 32 + 16,
                               target.z * 16 + 8};
  const auto sample = sampler(c, profile);
  // 1. Check active observation points belonging to owner (or allied sharing).
  for (const auto &op : c.native.observationPoints) {
    const bool belongs =
        op.owner == owner ||
        (c.native.ownerVisibility &&
         c.world.relation.at(unsigned(op.owner)).at(unsigned(owner)) &&
         c.native.ownerVisibility->sharing.at(unsigned(op.owner))
             .at(unsigned(owner)));
    if (!belongs || (!op.permanent && op.remaining == 0))
      continue;
    const int dx = std::abs(op.position.x - target.x);
    const int dy = std::abs(op.position.y - target.y);
    if (dx > op.range || dy > op.range)
      continue;
    const model::Cell fromFine{op.position.x * 32 + 16, op.position.y * 32 + 16,
                               op.position.z * 16 + 8};
    if (model::sightRay(fromFine, targetFine, op.range, op.trueSight, d, 0,
                        sample))
      return true;
  }
  // 2. Check living creatures belonging to owner (or allied sharing).
  if (c.native.ownerVisibility) {
    for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
      const auto &a = c.world.creatures[i];
      if (!a.ai.active || !a.ai.health)
        continue;
      const bool belongs =
          a.ai.owner == owner ||
          (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(owner)) &&
           c.native.ownerVisibility->sharing.at(unsigned(a.ai.owner))
               .at(unsigned(owner)));
      if (!belongs)
        continue;
      if (nativePointSight(c, profile, i, targetFine))
        return true;
    }
  }
  return false;
}
std::function<unsigned(unsigned)> nativePhaseSlotIndex(const Continuation &c) {
  if (!c.native.wizards || !c.native.worldSummonGenerations)
    return {};
  const auto &gens = *c.native.worldSummonGenerations;
  unsigned firstDynamic = unsigned(c.world.creatures.size());
  for (unsigned s = 1u; s < c.world.creatures.size() && s < gens.size(); ++s) {
    if (gens[s] != 0u) {
      firstDynamic = s;
      break;
    }
  }
  unsigned dormantReservedPrefix = 0u;
  for (unsigned s = 1u; s < firstDynamic && s < c.world.creatures.size(); ++s) {
    const auto &r = c.world.creatures[s].ai;
    if (!r.active && r.health == 0 && !r.corpseA && !r.corpseB &&
        !r.history && !r.recent &&
        s < c.execution.size() && c.execution[s].nextOrderSerial <= 1u) {
      ++dormantReservedPrefix;
    }
  }
  if (dormantReservedPrefix == 0u)
    return {};
  return [firstDynamic, dormantReservedPrefix](unsigned slot) {
    return (slot >= firstDynamic && slot >= dormantReservedPrefix)
               ? (slot - dormantReservedPrefix)
               : slot;
  };
}
void updateNativeOwnerVisibility(Continuation &c,
                                 const NativeCreatureProfile &profile) {
  // Advance timed observation points regardless of whether full ownerVisibility
  // is active, then apply observation-point reveal beyond creature sight.
  auto &obsPoints = c.native.observationPoints;
  for (auto it = obsPoints.begin(); it != obsPoints.end();) {
    if (!it->permanent) {
      if (it->remaining == 0) {
        it = obsPoints.erase(it);
        continue;
      }
      --it->remaining;
      if (it->remaining == 0) {
        it = obsPoints.erase(it);
        continue;
      }
    }
    ++it;
  }
  if (!c.native.ownerVisibility) {
    if (!obsPoints.empty()) {
      const auto d = c.world.dimensions;
      const auto sample = sampler(c, profile);
      for (const auto &op : obsPoints) {
        if (op.owner < 0 || op.owner >= 8)
          continue;
        const model::Cell fromFine{op.position.x * 32 + 16,
                                   op.position.y * 32 + 16,
                                   op.position.z * 16 + 8};
        for (auto &b : c.world.creatures) {
          if (!b.ai.active || b.ai.owner == op.owner || b.ai.type == 27)
            continue;
          if (b.specialVision && !b.ai.engaged && !b.ai.incoming &&
              !b.ai.readiness && !op.trueSight)
            continue;
          if (std::abs(op.position.x - b.ai.position.x) > op.range ||
              std::abs(op.position.y - b.ai.position.y) > op.range)
            continue;
          const model::Cell toFine{b.finePosition.x + b.aimXY,
                                   b.finePosition.y + b.aimXY,
                                   b.finePosition.z + b.aimZ};
          if (model::sightRay(fromFine, toFine, op.range, op.trueSight, d, 0,
                              sample))
            b.ai.visible[unsigned(op.owner)] = 30;
        }
      }
    }
    return;
  }
  std::vector<model::VisibilityActor> actors;
  for (unsigned i = 0; i < c.world.creatures.size(); ++i)
    actors.push_back(projection(c, i));
  auto &v = *c.native.ownerVisibility;
  const auto sample = sampler(c, profile);
  model::updateOwnerVisibility(v.scan, actors, c.world.relation, v.sharing,
                               [&](const auto &a, const auto &b) {
                                 return model::creatureSight(
                                     a, b, c.world.dimensions, 0, sample);
                               },
                               nativePhaseSlotIndex(c));
  for (unsigned i = 0; i < actors.size(); ++i) {
    c.world.creatures[i].ai.visible = actors[i].visible;
    v.observers[i] = actors[i].observer;
  }
  // Apply observation-point fog-of-war reveals beyond creature sight.
  if (!obsPoints.empty()) {
    const auto d = c.world.dimensions;
    for (const auto &op : obsPoints) {
      if (op.owner < 0 || op.owner >= 8)
        continue;
      const unsigned opOwner = unsigned(op.owner);
      const model::Cell fromFine{op.position.x * 32 + 16,
                                 op.position.y * 32 + 16,
                                 op.position.z * 16 + 8};
      for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
        auto &b = c.world.creatures[i];
        if (!b.ai.active || b.ai.owner == op.owner || b.ai.type == 27 ||
            int(b.ai.visible[opOwner]) > 15)
          continue;
        if (b.specialVision && !b.ai.engaged && !b.ai.incoming &&
            !b.ai.readiness && !op.trueSight)
          continue;
        if (std::abs(op.position.x - b.ai.position.x) > op.range ||
            std::abs(op.position.y - b.ai.position.y) > op.range)
          continue;
        const model::Cell toFine{b.finePosition.x + b.aimXY,
                                 b.finePosition.y + b.aimXY,
                                 b.finePosition.z + b.aimZ};
        if (!model::sightRay(fromFine, toFine, op.range, op.trueSight, d, 0,
                             sample))
          continue;
        b.ai.visible[opOwner] = 30;
        v.observers[i][opOwner] = -1;
        for (unsigned sharedOwner = 0; sharedOwner < 8; ++sharedOwner) {
          if (c.world.relation[opOwner][sharedOwner] &&
              v.sharing[opOwner][sharedOwner]) {
            b.ai.visible[sharedOwner] = 30;
            v.observers[i][sharedOwner] = -1;
          }
        }
      }
    }
  }
  // Exact Chaos.exe 0x004F3900 + 0x0052B8A0 map observation-point (Place of
  // Power) round-robin proximity ownership & age pass.
  {
    game::pe32AgeObservationPointIntel(c.native.mapObservationIntel);
    std::vector<game::Pe32IntVec3> mapPoints;
    if (c.native.wizards && !c.native.wizards->strategic.powerPoints.empty()) {
      mapPoints.reserve(c.native.wizards->strategic.powerPoints.size());
      for (const auto &pt : c.native.wizards->strategic.powerPoints)
        mapPoints.push_back({pt.x, pt.y, pt.z});
    } else if (c.native.regionalDanger &&
               !c.native.regionalDanger->inputs.observationPoints.empty()) {
      mapPoints.reserve(c.native.regionalDanger->inputs.observationPoints.size());
      for (const auto &pt : c.native.regionalDanger->inputs.observationPoints)
        mapPoints.push_back({pt.x, pt.y, pt.z});
    }
    if (!mapPoints.empty()) {
      const auto d = c.world.dimensions;
      std::vector<game::Pe32ObservationPointActor> obsActors;
      obsActors.reserve(c.world.creatures.size());
      for (const auto &a : c.world.creatures) {
        const bool isLiving = a.ai.active && a.ai.health > 0 && a.ai.type != 27u;
        bool onPop = false;
        if (isLiving) {
          for (const auto &pt : mapPoints) {
            if (std::max(std::abs(a.ai.position.x - pt.x),
                         std::abs(a.ai.position.y - pt.y)) <= 1 &&
                std::abs(a.ai.position.z - pt.z) <= 1) {
              onPop = true;
              break;
            }
          }
        }
        obsActors.push_back({{a.ai.position.x, a.ai.position.y, a.ai.position.z},
                             a.ai.owner, isLiving, onPop});
      }
      game::pe32StepMapObservationPointVisibility(
          c.native.mapObservationIntel, mapPoints.data(), mapPoints.size(),
          obsActors.data(), obsActors.size(), d.x, d.y);
    }
  }
}
std::optional<int> nativeObservedPowerPointHolder(const Continuation &c,
                                                  std::size_t pointIndex,
                                                  int observerOwner) {
  const auto res = game::pe32ObservedPointHolder(
      c.native.mapObservationIntel, pointIndex, observerOwner);
  if (!res)
    return std::nullopt;
  return int(*res);
}
void refreshNativeOwnerVisibilitySight(Continuation &c,
                                       const NativeCreatureProfile &profile) {
  const auto d = c.world.dimensions;
  const auto sample = sampler(c, profile);
  if (c.native.ownerVisibility) {
    auto &v = *c.native.ownerVisibility;
    std::vector<model::VisibilityActor> actors;
    actors.reserve(c.world.creatures.size());
    for (unsigned i = 0; i < c.world.creatures.size(); ++i)
      actors.push_back(projection(c, i));
    for (unsigned i = 0; i < actors.size(); ++i) {
      const auto &a = actors[i];
      if (!a.active || !a.health || a.owner < 0 || a.owner >= 8)
        continue;
      const unsigned aOwner = unsigned(a.owner);
      for (unsigned j = 0; j < actors.size(); ++j) {
        auto &b = c.world.creatures[j];
        if (!b.ai.active || b.ai.owner == a.owner || b.ai.type == 27 ||
            b.ai.visible[aOwner] > 15u)
          continue;
        if (b.specialVision && !b.ai.engaged && !b.ai.incoming &&
            !b.ai.readiness && a.type != 22)
          continue;
        const bool locked =
            (a.engaged || a.incoming || a.readiness) && a.target == int(j);
        if (!locked && !model::creatureSight(a, actors[j], d, 0, sample))
          continue;
        b.ai.visible[aOwner] = 30;
        v.observers[j][aOwner] = int(a.slot);
        for (unsigned sharedOwner = 0; sharedOwner < 8; ++sharedOwner) {
          if (c.world.relation[aOwner][sharedOwner] &&
              v.sharing[aOwner][sharedOwner]) {
            b.ai.visible[sharedOwner] = 30;
            v.observers[j][sharedOwner] = -1;
          }
        }
      }
    }
  }
  const auto &obsPoints = c.native.observationPoints;
  if (!obsPoints.empty()) {
    for (const auto &op : obsPoints) {
      if (op.owner < 0 || op.owner >= 8 || (!op.permanent && op.remaining == 0))
        continue;
      const unsigned opOwner = unsigned(op.owner);
      const model::Cell fromFine{op.position.x * 32 + 16,
                                 op.position.y * 32 + 16,
                                 op.position.z * 16 + 8};
      for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
        auto &b = c.world.creatures[i];
        if (!b.ai.active || b.ai.owner == op.owner || b.ai.type == 27 ||
            b.ai.visible[opOwner] > 15u)
          continue;
        if (b.specialVision && !b.ai.engaged && !b.ai.incoming &&
            !b.ai.readiness && !op.trueSight)
          continue;
        if (std::abs(op.position.x - b.ai.position.x) > op.range ||
            std::abs(op.position.y - b.ai.position.y) > op.range)
          continue;
        const model::Cell toFine{b.finePosition.x + b.aimXY,
                                 b.finePosition.y + b.aimXY,
                                 b.finePosition.z + b.aimZ};
        if (!model::sightRay(fromFine, toFine, op.range, op.trueSight, d, 0,
                             sample))
          continue;
        b.ai.visible[opOwner] = 30;
        if (c.native.ownerVisibility) {
          auto &v = *c.native.ownerVisibility;
          v.observers[i][opOwner] = -1;
          for (unsigned sharedOwner = 0; sharedOwner < 8; ++sharedOwner) {
            if (c.world.relation[opOwner][sharedOwner] &&
                v.sharing[opOwner][sharedOwner]) {
              b.ai.visible[sharedOwner] = 30;
              v.observers[i][sharedOwner] = -1;
            }
          }
        }
      }
    }
  }
}
} // namespace mnm::command_session
