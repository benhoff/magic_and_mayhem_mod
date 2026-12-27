#pragma once
#include "../../assets/persistence.hpp"
#include "../../assets/wizard.hpp"
#include "../../reconstruction/casting/admission.hpp"
#include "encounter_combat_api.hpp"
#include "encounter_profile.hpp"
#include "encounter_projectiles.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace mnm::game {
struct Pe32AiLoadoutCatalog;
struct Pe32BlastWaveGrid;
} // namespace mnm::game

namespace mnm::encounter {

// PE32 Chaos.exe master spell effect handler kind (0x0048b0f0 jump table
// 0x0048ea2c / 0x0048ead0, 41 unique handler VAs across spell IDs 0..102,
// plus direct 0x0057b710 cast-admission handlers and unused slot 103).
enum class Pe32SpellHandlerKind : unsigned {
  unusedNoop = 0,     // 0x0048ea10 (28 unused slots + 103 out-of-table)
  summon,             // 0x0048b4ee (0..26: 1..23 playable, 0/24..26 unused)
  fireball,           // 0x0048b191 (71)
  fireAttack,         // 0x0048b1f0 (99)
  superFireball,      // 0x0048b306 (62, 89)
  creatureMissile,    // 0x0048b38d (93..96: Arrow/Stone/Spear/Quill)
  unusedSpell102,     // 0x0048b3ee (102: area tail or 0x00515f70)
  magicArrow,         // 0x0048b449 (98)
  magicSphere,        // 0x0048ea10 / cast 0x0057b710 (73)
  cure,               // 0x0048b532 (41)
  invisibility,       // 0x0048b697 (85)
  earthbind,          // 0x0048b722 (44)
  disenchant,         // 0x0048b8c6 (43)
  levitate,           // 0x0048bcd6 (80)
  subversion,         // 0x0048be83 (54)
  bloodLust,          // 0x0048c3f3 (42)
  gorgonStare,        // 0x0048c49a (46)
  unsummon,           // 0x0048c4b1 (60)
  haste,              // 0x0048c5ea (82)
  raiseDead,          // 0x0048c67f (52)
  illusion,           // 0x0048cba9 (86)
  lure,               // 0x0048d033 (50)
  bury,               // 0x0048d198 (38)
  judgement,          // 0x0048d49e (81)
  magicMist,          // 0x0048d679 (77)
  ironSkin,           // 0x0048d767 (74)
  pestilence,         // 0x0048d85b (65, shared totem/aura -> 0x004908a0)
  totemOfLife,        // 0x0048d85b (69, shared totem/aura -> 0x004912d0)
  guardian,           // 0x0048d85b (70, shared totem/aura -> 0x00490ed0)
  totemOfFear,        // 0x0048d85b (91, shared totem/aura -> 0x004908a0)
  lorelei,            // 0x0048d85b (92, shared totem/aura -> 0x004908a0)
  gooeyBlob,          // 0x0048d92f (33)
  fireTile,           // 0x0048db4c (58)
  lightning,          // 0x0048dc89 (72)
  chainLightning,     // 0x0048dd6f (87)
  stormLightning,     // 0x0048dde1 (88)
  meteorShower,       // 0x0048e014 (34)
  excalibur,          // 0x0048e25f (83)
  lucifersFarewell,   // 0x0048e2f3 (79)
  ornithopter,        // 0x0048e37d (84)
  scythianBow,        // 0x0048e3e9 (78)
  tangleVine,         // 0x0048e49b (35)
  hypnoticGaze,       // 0x0048e5ca (97, 101)
  terror,             // 0x0048e5ff (76)
  tornado,            // 0x0048e8f3 (75)
  sloth,              // 0x0048e986 (68)
  teleport,           // 0x0048ea10 / cast 0x0057b710 (55)
  creatureExplode,    // 0x0048ea10 / cast 0x0057b710 (90)
  boltLightning,      // 0x0048ea10 / cast 0x0057b710 (100)
  count
};

struct Pe32SpellDescriptor {
  unsigned spellId = 0u;
  std::uint32_t pe32EffectHandlerVa = 0x0048ea10u;
  Pe32SpellHandlerKind kind = Pe32SpellHandlerKind::unusedNoop;
  cs::NativeSpellCategory category = cs::NativeSpellCategory::none;
  bool tracksTargetActor = false;
  bool isFireDamage = false;
  bool ignitesTarget = false;
  bool isSplashProjectile = false;
  bool isStickyHazard = false;
  bool immuneBlockedDebuff = false;
  bool spreadsTrail = false;
  bool damagesOnFirstPulse = true;
  unsigned durationScale = 1u;
  unsigned minDuration = 1u;
  unsigned maxDuration = 600u;
  unsigned defaultDuration = 120u;
  unsigned pulseInterval = 1u;
  unsigned warmupTicks = 0u;
  int defaultDamage = 0;
  int defaultStrength = 0;
  int defaultData1 = 0;
  unsigned defaultRadius = 3u;
};

// Complete 104-entry static PE32 spell table (SPELL_0..SPELL_103).
const std::array<Pe32SpellDescriptor, 104> &pe32SpellDescriptorTable();
const Pe32SpellDescriptor &pe32SpellDescriptor(unsigned spellId);

// Exact Chaos.exe 0x0057a9f3..0x0057aac7 (jump table 0x0057b608):
// clamps raw AllowedTargets to [1, 44] and translates 1..14 into PE32's
// SpellDef+0x154 target bitmask (values > 14 leave bitmask 0).
unsigned pe32DecodeAllowedTargetsMask(int rawAllowedTargets) noexcept;

// Populate transient Profile::spellCfg (Data1, LOFType, AI_Adjustment) from decoded spells.cfg.
void loadProfileSpellCfg(const assets::Config &spellsCfg, Profile &profile);

// Parse full CFG/Encrypted/spells.cfg, chaos.cfg, and mitems.cfg into NativeWizardState.
void loadSpellCatalogMetadata(const assets::Config &spellsCfg,
                              const assets::Config &chaosCfg,
                              const assets::Config &mitemsCfg,
                              cs::NativeWizardState &state);

// Optional PE32 0x00579D30 / 0x00579F70 AI wizard talisman/ingredient loadout
// optimization config. Uses an isolated pre-match R250 stream (0x006574C8),
// never consuming battle-simulation R250 draws.
struct Pe32AiLoadoutOptimizeOptions {
  bool enabled = false;
  std::uint32_t maxMana = 100u;
  std::uint32_t trials = 32u;
  std::uint32_t seed = 0x579d30u;
  const game::Pe32AiLoadoutCatalog *catalog = nullptr;
};

// Build a Pe32AiLoadoutCatalog from decoded Profile + NativeWizardState metadata.
game::Pe32AiLoadoutCatalog buildPe32AiLoadoutCatalog(
    const Profile &profile, const cs::NativeWizardState &state);

// Initialize a wizard's talisman/ingredient spellbook from WizardDefinition + recipes.
void initializeWizardSpellbook(
    cs::NativeWizardController &controller,
    const assets::WizardDefinition &wzd,
    const std::vector<cs::NativeIngredientRecipe> &recipes,
    const std::vector<unsigned> &innateSpells,
    const std::vector<unsigned> &grantIngredients = {},
    const std::optional<std::array<unsigned, 3>> &overrideTalismans = std::nullopt,
    bool includeWzdStartSpells = false,
    const Pe32AiLoadoutOptimizeOptions *aiLoadoutOpt = nullptr,
    bool includeWzdStartMagicItems = true);

// Update a wizard's alignment balance on cast and drift toward neutral per tick.
void applySpellAlignmentBalance(cs::NativeWizardState &state, unsigned actor,
                                unsigned spell);

// Adjust a Teleport destination cell to a legal ground stand near aim.
bool adjustTeleportDestination(const cs::Continuation &c, const Profile &profile,
                               unsigned actor, cs::model::Cell &destination);

// Exact Chaos.exe 0x0049cdb0 (EffectManager::Alloc, 1875 dynamic slots [125..1999]):
// live dynamic slot occupancy (including active BlastWave ET 44/45 leases) and
// pool-full eviction (0x0049ce4e morphing ET 26 Gooey Blobs to ET 27).
unsigned pe32DynamicEffectPoolUsed(cs::NativeWizardState &s, unsigned tick,
                                   const cs::Continuation *c = nullptr);
unsigned pe32DynamicEffectPoolContiguousPrefix(const cs::NativeWizardState &s,
                                               unsigned tick);
void evictPe32EffectsOnPoolFull(cs::Continuation &c, const Profile &profile,
                                cs::NativeWizardState &s);

// Exact Chaos.exe 0x0048b21c..0x0048b29b -> 0x0048dd54..0x0048dd6a:
// Dragon Fire Attack (SPELL_99, ET 2) solid-terrain impact runs 0x0048ecf0 -> 0x004eb040
// single-cell terrain blast, draws 1 SIM PRNG roll in [1..99], and on non-air non-water
// cells with roll >= SPELL[99].Duration morphs into ET 14 Fire (SPELL_58).
void resolvePe32DragonFireTerrainImpact(cs::Continuation &c, const Profile &profile,
                                        cs::NativeWizardState &s, unsigned source,
                                        unsigned owner, cs::model::Cell impactCell,
                                        int damage, unsigned preferredEffSlot);

// Execute Teleport (spell 55) relocation with exact Chaos.exe 0x0051e890 Event 9
// occupancy/route/hazard/stun/form/region cleanup and +0x718 airborne-drop
// falling-behavior-16 fallback.
bool performTeleport(cs::Continuation &c, const Profile &profile,
                     cs::model::OwnedCreatureCommands &commands, unsigned actor,
                     cs::model::Cell destination, bool airborneDrop = false);

// Exact Chaos.exe 0x0051aa30 -> 0x0051ab75..0x0051acca -> 0x004eb820:
// morph destructible/trampled terrain tiles (+0xc8 morphKind) under a creature's
// footprint on initial placement (Creature::Init 0x005065c9), deployment, or summon.
void morphTerrainUnderCreatureFootprint(cs::Continuation &c, const Profile &profile,
                                        const cs::model::AutonomousCreature &a);

// Exact Chaos.exe 0x0049F6E0 / 0x0049F7E0 3D terrain-attenuated blast wave
// propagation over Continuation cells and Profile terrain voxel masks + TTD +0x9C
// blastResistance.
game::Pe32BlastWaveGrid propagateNativeBlastWave(const cs::Continuation &c,
                                                 const Profile &profile,
                                                 cs::model::Cell center,
                                                 int initialPower,
                                                 int falloffPerTile,
                                                 bool ignoreResistance = false);

// Exact Chaos.exe 0x004A02E0 -> 0x004EB040 / 0x004EB490 / 0x004EB710
// destructible terrain blast morphing & 10-neighbor chain destruction over
// Continuation cells, synchronizing NativeOccupancyCache (cellEpoch) and
// enqueuing regional navigation repairs. Returns number of terrain morph edits.
std::size_t applyNativeBlastWaveGridTerrainDamage(
    cs::Continuation &c,
    const Profile &profile,
    const game::Pe32BlastWaveGrid &wave,
    cs::model::OwnedCreatureCommands *commands = nullptr);

std::size_t applyNativeBlastTerrainDamage(cs::Continuation &c,
                                          const Profile &profile,
                                          cs::model::Cell center,
                                          int initialPower,
                                          int falloffPerTile,
                                          bool ignoreResistance = false);

// Execute Creature Explode (spell 90) / Lucifer's Farewell (spell 79) AoE blast.
void performCreatureExplosion(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx, unsigned source,
                              unsigned victim, int damage, unsigned radius,
                              int falloff = 0);

// Apply a spell AoE blast around center (shared by Creature Explode & Lucifer's Farewell).
// When profile is non-null, applies exact Chaos.exe 0x0049F6E0/0x0049F7E0 3D voxel-wall
// blast wave attenuation.
void triggerSpellAreaBlast(
    cs::Continuation &c,
    const std::function<void(cs::model::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    unsigned source, unsigned owner, cs::model::Cell center, unsigned radius,
    int damage, bool affectAllies, bool affectWizards, bool applyBurn,
    const Profile *profile = nullptr);

// Per-continuation in-memory auxiliary queries shared between combat.cpp and spell_catalog.cpp
// (no CMD1 checkpoint codec change).
bool hasActiveArtifactEffect(const cs::Continuation &c, unsigned actorSlot,
                             unsigned objectId);
void clearActorArtifactEffects(const cs::Continuation &c, unsigned actorSlot);
std::optional<cs::model::Cell> findNearestRegisteredCorpse(const cs::Continuation &c,
                                                           cs::model::Cell aim,
                                                           unsigned maxRadius);
bool consumeRegisteredCorpse(cs::Continuation &c, cs::model::Cell pos,
                             cs::model::OwnedCreatureCommands *commands = nullptr);

// Execute Raise Dead (spell 52) or Illusion (spell 86) into dynamic summon pool.
bool performSpecialSummon(cs::Continuation &c, const Profile &profile,
                          cs::model::OwnedCreatureCommands &commands,
                          unsigned actor, unsigned spell, unsigned target,
                          cs::model::Cell aim);

// Launch PE32 THROWCAST (6) / STRAIGHTCAST (7) cast-orb delivery for Raise Dead (52)
// or Illusion (86), falling back to immediate performSpecialSummon on self/point-blank cast.
bool launchSpecialSummonDelivery(cs::Continuation &c, const Profile &profile,
                                 cs::model::OwnedCreatureCommands &commands,
                                 unsigned slot, unsigned actor, unsigned spell,
                                 unsigned target, cs::model::Cell aim,
                                 unsigned refundCost);

// Spawn a specific creature species (1..23) from Dragon's Teeth (12 -> species 11)
// or Summoning Statues (28..49 -> 1..22, 58 -> 23) into the dynamic summon pool.
bool performArtifactSummon(cs::Continuation &c, const Profile &profile,
                           cs::model::OwnedCreatureCommands &commands,
                           unsigned actor, unsigned speciesId,
                           cs::model::Cell aim);

// Spawn a Tangle Seed (60, Chaos.exe 0x00467ce0) Tangle Vine hazard 1 tile behind actor.
bool spawnTangleSeedTrap(cs::Continuation &c, const Profile &profile,
                         unsigned actor, unsigned durationTicks);

// Spawn a real SPELL_71 Fireball ET 2 projectile from Talisman of Spite (22, 0x00467610).
bool spawnTalismanFireballProjectile(cs::Continuation &c, const Profile &profile,
                                     unsigned casterSlot, unsigned targetSlot);

// Spawn a Holy Water (18, 0x00468e48 -> 0x0048d417) expanding Banish/Bury BlastWave (mode=2).
bool spawnHolyWaterBlastWave(cs::Continuation &c, const Profile &profile,
                             unsigned casterSlot);

// Schedule a Creature::BeginTeleportFade (0x0051e850, 9-tick color effect 9) teleport.
void scheduleDelayedTeleport(cs::Continuation &c, unsigned actorSlot,
                             cs::model::Cell destination,
                             unsigned delayTicks = 9u,
                             bool airborneDrop = false);

// Exact Chaos.exe 0x004f5230 (Map::FindLegalStandNear, cell-seeded local R250).
std::optional<cs::model::Cell> resolvePe32NearestStand(
    cs::Continuation &c, const Profile &profile, unsigned actorSlot,
    cs::model::Cell anchor, bool allowOccupiedFallback = false);

// Create an extended spell effect record in slot from cast::admitCast secondary.
void createExtendedSpellEffect(cs::Continuation &c, const Profile &profile,
                               cs::model::OwnedCreatureCommands &commands,
                               const cs::NativeConsequences &fx, unsigned slot,
                               unsigned deliveryType,
                               const reconstruction::casting::CastEffectDescriptor &d);

// Launch a scripted EVT EventType=TRAP spell (summon THROWCAST, Cure/Blood Lust,
// Lightning, Bury, Gooey Blob, Totem, Subversion, etc.) from srcCell -> targetCell
// without consuming wizard mana. Returns true if handled via wizard effect pool.
bool launchScriptedTrapSpell(cs::Continuation &c, const Profile &profile,
                             unsigned spell, cs::model::Cell srcCell,
                             cs::model::Cell targetCell,
                             std::optional<unsigned> targetActorSlot,
                             unsigned trapAttacker, int trapOwner);

// Unified PE32 EffectManager virtual slot tracking stored in projectile
// placement.parameters[54] (1-based Fire cluster ord + 1 when interleaved inside
// an active SPELL_58 Fire cluster), parameters[55] (1-based slot + 1), and
// parameters[56] (last stepped tick).
inline constexpr std::size_t kPe32ProjectileFireClusterOrdParam = 54u;
inline constexpr std::size_t kPe32ProjectileEffSlotParam = 55u;
inline constexpr std::size_t kPe32ProjectileSteppedTickParam = 56u;

inline bool hasActivePe32BlastCloud(const cs::NativeWizardState &s) {
  for (const auto &ef : s.effects) {
    if (ef.active && ef.extended &&
        ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
        ((ef.spell == 62u && ef.extended->appliedCount <= 8u) ||
         (ef.spell == 89u && ef.extended->appliedCount < 5u))) {
      return true;
    }
  }
  return false;
}

inline bool isPe32EffectSlotBusy(const cs::Continuation &c, unsigned slot) {
  if (c.native.wizards && slot < c.native.wizards->effects.size() &&
      c.native.wizards->effects[slot].active) {
    return true;
  }
  for (const auto &pr : c.native.projectiles) {
    if (pr.active &&
        pr.placement.parameters[kPe32ProjectileEffSlotParam] == slot + 1u) {
      return true;
    }
  }
  if (c.native.wizards && c.native.wizards->economy.originalRules) {
    const auto &effs = c.native.wizards->effects;
    for (unsigned fi = slot + 1u; fi < effs.size(); ++fi) {
      const auto &fef = effs[fi];
      if (fef.active && fef.extended && fef.spell == 58u &&
          fef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
          fef.extended->hopsRemaining == 64u && fef.extended->damage > 0 &&
          !fef.extended->trailCells.empty() && fef.placement.units[0] > 0u) {
        if (fef.cure.attribution != 0u) {
          if (slot < 32u && (fef.cure.attribution & (1u << slot)) != 0u)
            return true;
          break;
        }
        unsigned activeLower = 0u;
        for (unsigned k = 0u; k < fi; ++k) {
          if (effs[k].active) {
            ++activeLower;
          } else {
            for (const auto &pr : c.native.projectiles) {
              if (pr.active &&
                  pr.placement.parameters[kPe32ProjectileEffSlotParam] == k + 1u) {
                ++activeLower;
                break;
              }
            }
          }
        }
        if (activeLower + fef.placement.units[0] >= fi)
          return true;
        break;
      }
    }
  }
  return false;
}

// Release only occupancy footprints actually owned by `a` (checked via base-cell
// occupant == a.ai.slot + 1) so unreserving a moving or already-vacated 2x2
// creature never clobbers another actor's y == 1 cells (Chaos.exe 0x0050951b).
// Returns the first footprint cell that was actually released (segPos first,
// else a.ai.position), or std::nullopt if `a` owned neither cell.
std::optional<cs::model::Cell> unreserveOwnedActorOccupancy(
    cs::Continuation &c, const cs::NativeCreatureProfile &nativeProfile,
    const cs::model::AutonomousCreature &a);
std::optional<cs::model::Cell> unreserveOwnedActorOccupancy(
    cs::Continuation &c, const Profile &profile,
    const cs::model::AutonomousCreature &a);

// Deactivate any active targeted wizard spell effects (`ef.spell == spellId`)
// attached to `targetSlot` so torn-down equip effects (e.g. ET 52 Scythian Bow
// 78, ET 30 Ornithopter 84) do not leak EffectManager slots until expiry.
inline void clearActiveTargetedSpellEffects(cs::Continuation &c,
                                            unsigned targetSlot,
                                            unsigned spellId) {
  if (!c.native.wizards)
    return;
  for (auto &ef : c.native.wizards->effects) {
    if (ef.active && ef.spell == spellId && ef.extended &&
        ef.extended->target == targetSlot) {
      ef.active = false;
      ef.extended.reset();
    }
  }
}

// Advance all active extended effects and secondary status expirations by 1 tick.
void advanceExtendedWizardEffects(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands,
    const cs::NativeConsequences &fx,
    const std::function<void(unsigned)> &stepProjectilesAtSlot = {},
    const std::function<void(unsigned)> &stepSummonThrowAtSlot = {},
    const std::function<void(unsigned)> &stepWizardProjectileAtSlot = {});
void advancePreCreatureWizardEffects(cs::Continuation &c, const Profile &profile,
                                     cs::model::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx);

// Advance interruptible pending cast windups; invokes commitCast on completion.
void advancePendingWizardCasts(
    cs::Continuation &c, const Profile &profile,
    const std::function<void(unsigned actor, unsigned spell, unsigned target,
                             cs::model::Cell aim)> &commitCast);

// Exact Chaos.exe 0x0046f3c0 (CollapseManager::TriggerCellCollapse):
// Push a cleared terrain cell onto c.native.collapseDeque if not already queued.
bool enqueueCellCollapse(cs::Continuation &c, cs::model::Cell cell);

// Exact Chaos.exe 0x004ec8b0 (MapCell::TriggerUnsupportedDropsAndFalls):
// Selects layer z+1 iff oldTile.classification_94 == 0x10 && z+1 < mapZ else z,
// converts unsupported WorldObjects to EffectType 0x3d, checks single and 2x2
// overlapping creatures calling StartFall (behavior 16), and arms gravity (+0x222)
// on attached effects of types {14, 15, 25, 26, 85} via pe32SetEffectGravityArmed222.
void triggerUnsupportedDropsAndFalls(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands *commands,
    const std::vector<std::pair<cs::model::Cell, std::uint16_t>> &clearedWithOldKind);

// Exact Chaos.exe 0x0046f800: drain c.native.collapseDeque across ticks,
// collapsing floating islands (pe32FindFloatingTerrainCollapse), spawning
// EffectType 0x17 falling blocks, and invoking triggerUnsupportedDropsAndFalls.
std::size_t drainPendingTerrainCollapses(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands *commands);

// Check whether a spell requires an enemy actor, friendly actor, or ground aim.
bool spellIsHostileActorTarget(unsigned spell);
bool spellIsFriendlyActorTarget(unsigned spell);
bool isActorInsideHostileHazard(const cs::Continuation &c, unsigned actor,
                                cs::model::Cell pos);

// Exact Chaos.exe 0x0051e890 (Creature::OnEffectCallback):
// Dispatches effect lifecycle events 5..14 on a creature:
//   - outside 5..14 -> false (0)
//   - 5 / 14        -> if block7c != 0 && owner == localOwner, push color cue
//                      12 (species 13) or 7 (others) via pushActorColorBit
//   - 8             -> forced removal/death (0x51f5e0 + 0x506d30)
//   - 9             -> teleport landing (performTeleport)
bool dispatchCreatureEffectCallback(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands,
    unsigned actor, unsigned event,
    cs::model::Cell destination = {}, bool airborneDrop = false,
    int localOwner = 0);

} // namespace mnm::encounter
