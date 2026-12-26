#pragma once
#include "../../reconstruction/combat/autonomy.hpp"
#include <functional>
namespace mnm::reconstruction::combat {
struct SightDefinition {
  int range = 0, aimXY = 0, aimZ = 0;
  std::array<Cell, 8> offsets{};
};
struct VisibilityActor {
  int slot = 0, owner = 0, type = 0, health = 0;
  bool active = false;
  unsigned hidden = 0, engaged = 0, incoming = 0, readiness = 0;
  int target = -1;
  Cell position, finePosition;
  unsigned direction = 0;
  SightDefinition definition;
  std::array<unsigned, 8> visible{};
  std::array<int, 8> observer{{-1, -1, -1, -1, -1, -1, -1, -1}};
  bool prevLocalVisible = false; // Exact 0x0052b5e0 [edi+0x44] prior-visibility latch
};
struct VisibilityState {
  unsigned capacity = 125, phase = 0;
  int localPlayer = -1; // Exact 0x00644520 local player army slot (-1 = headless/disabled)
};
struct VisibilityNotifyCallbacks {
  std::function<void(int slot)> onEnemySighted; // 0x004d9890(creature, 0)
  std::function<void(int slot)> onEnemyLost;    // 0x004d9ac0(creature)
  // Exact 0x00508da1..0x00508e0a (Creature::SetVisible): when a newly spotted
  // creature transitions visible[owner] 0 -> 30 for localPlayer or shared ally,
  // spotter species {2->75, 21->193, 19->264} plays a 3D sighting callout.
  std::function<void(int spotterSlot, unsigned soundId)> onSpotterVoice;
};
using VisionRelations = std::array<std::array<std::uint8_t, 8>, 8>;
struct SightSample {
  bool occupied = false, blocked = false, attenuating = false;
};
using SightSampler =
    std::function<SightSample(Cell, unsigned, unsigned, unsigned)>;
// 4e14a0 with real trajectory initialization/stepping. Samples use 8x8x4
// terrain bits; attenuation applies only on entering a different map cell.
bool sightRay(Cell from, Cell to, int range, bool special, Extent,
              unsigned attenuation, const SightSampler &);
bool withinSightRange(const VisibilityActor &, Cell, Extent);
bool creatureSight(const VisibilityActor &, const VisibilityActor &, Extent,
                   unsigned attenuation, const SightSampler &);
bool pointSight(const VisibilityActor &, Cell, Extent, unsigned attenuation,
                const SightSampler &);
// 5084f0 ordinary facing projection, including fine-center subtraction and
// original integer-degree sectors. Coincident points retain their direction.
std::optional<unsigned> fineCoordinateFacing(Cell from, int aimXY, Cell target,
                                             Extent);
// 52b540 visibility update: supports localPlayer [0..7] prior-visibility latch
// (+0x44 at 0x0052b5e0) and enemy-sighted/lost callbacks (0x0052b81f -> 0x4d9890/0x4d9ac0).
void updateOwnerVisibility(
    VisibilityState &, std::vector<VisibilityActor> &, const VisionRelations &,
    const VisionRelations &,
    const std::function<bool(const VisibilityActor &, const VisibilityActor &)>
        &,
    const std::function<unsigned(unsigned)> &phaseSlotIndex = {},
    const VisibilityNotifyCallbacks &notify = {});
} // namespace mnm::reconstruction::combat
