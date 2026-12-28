#pragma once
#include "../command-session/native_providers.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace mnm::encounter {
namespace cs = command_session;
struct Profile;

bool clearSpellShot(const cs::Continuation &, const Profile &, unsigned source,
                    unsigned target);
bool hasClearProjectileShot(const cs::Continuation &, const Profile &,
                            unsigned source, unsigned target, unsigned spell);
bool hasClearProjectileShotFrom(const cs::Continuation &, const Profile &,
                                unsigned source, unsigned target,
                                unsigned spell,
                                std::array<std::int32_t, 3> originSub,
                                bool ballisticMode,
                                std::optional<bool> fineCheckOverride = std::nullopt);
// Exact Chaos.exe 0x00515350 coordinate-targeted ranged / ballistic fire-check
// wrapper (called by Status 4 0x0050CCD0).
bool hasClearProjectileShotToPoint(const cs::Continuation &, const Profile &,
                                   unsigned source,
                                   std::array<std::int32_t, 3> targetFine,
                                   unsigned spell, unsigned rangeFine,
                                   std::optional<unsigned> ignoreTarget = std::nullopt);
// Exact Chaos.exe 0x004e1740 Map::TraceStraightCastRay used by 0x0057c730
// (CheckCastAdmissible) LOFType 1 (LOF_STRAIGHTCAST):
//   0 = clear (reached target cell), 1 = out of range, 2 = out of Z bounds,
//   3 = solid terrain voxel, 4 = intervening allied creature, 5 = intervening hostile creature.
int tracePe32StraightCastRay(
    const cs::Continuation &, const Profile &, unsigned source,
    std::array<std::int32_t, 3> targetFine, int rangeFine,
    unsigned ignoreTarget = UINT32_MAX,
    std::optional<cs::model::Cell> standOverride = std::nullopt,
    std::optional<std::array<std::int32_t, 3>> originOverride = std::nullopt);
// Exact Chaos.exe 0x0057c730 CastManager::CheckCastAdmissible (G01..G08):
//   0 = admissible, 1 = ground-redirect, 2 = ally blocks LOF1, 3 = hostile blocks LOF1,
//   4 = invalid target / blocked ally / missing flags_b0 & 8, 5 = out of range / unseen,
//   6 = terrain blocks LOF1, 7 = throw-arc obstructed.
int checkPe32CastAdmissible(const cs::Continuation &, const Profile &,
                            unsigned caster, unsigned spell,
                            std::optional<unsigned> target,
                            cs::model::Cell aim,
                            std::optional<cs::model::Cell> standOverride = std::nullopt);
// Exact Chaos.exe 0x004e1db0 parabolic throw-arc voxel clearance probe used by
// 0x0057b710 (CAST.admission) and 0x0057c730 (CheckCastAdmissible) for LOF_THROWCAST.
bool hasClearBallisticThrowArc(const cs::Continuation &, const Profile &,
                               unsigned source, cs::model::Cell aimCell,
                               unsigned spell,
                               std::optional<unsigned> targetSlot = std::nullopt,
                               int minSpeed = 0,
                               std::optional<cs::model::Cell> aimFineOverride = std::nullopt,
                               std::optional<cs::model::Cell> standOverride = std::nullopt);
void initializeType3Projectile(
    const cs::Continuation &, const std::array<std::uint32_t, 63> &input,
    reconstruction::EffectPlacementRecord &placement,
    reconstruction::EffectTransitionState &movement);
bool initializeCreatureProjectile(
    const cs::Continuation &, const Profile &, unsigned spell,
    unsigned rangeTiles, const std::array<std::uint32_t, 63> &input,
    reconstruction::EffectPlacementRecord &placement,
    reconstruction::EffectTransitionState &movement);
bool bounceType3Projectile(const cs::Continuation &, const Profile &,
                           cs::NativeWizardEffect &effect,
                           bool releaseOnExpire = true,
                           const std::function<void(unsigned)> &onUnlinkCell = {});
class SparseType3ProjectilePool {
public:
  SparseType3ProjectilePool(const cs::Continuation &c, unsigned capacity);
  void addSlot(unsigned slot,
               const reconstruction::EffectPlacementRecord &saved,
               const cs::Continuation &c);
  unsigned step(unsigned slot,
                reconstruction::EffectCreatureTransitionState &state,
                const cs::Continuation &c, const Profile &profile);
  const std::vector<reconstruction::EffectPlacementRecord> &records() const {
    return records_;
  }

private:
  struct CellHead {
    unsigned cell = 0;
    std::uint16_t head = reconstruction::NoEffect;
  };
  unsigned width_ = 0, height_ = 0, layers_ = 0;
  std::vector<reconstruction::EffectPlacementRecord> records_;
  std::vector<CellHead> cellHeads_;
  std::vector<reconstruction::EffectCollisionCreature> creatures_;
};
} // namespace mnm::encounter
