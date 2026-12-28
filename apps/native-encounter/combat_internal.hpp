#pragma once
#include "encounter_combat_api.hpp"
#include "encounter_profile.hpp"
#include "spell_catalog.hpp"
#include "wizards.hpp"
#include "../../reconstruction/combat/health.hpp"
#include "../../reconstruction/creature-ai/owner_conversion.hpp"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace mnm::encounter::combat_detail {

namespace m = cs::model;
namespace r = reconstruction;

constexpr unsigned healthWords = 31;

enum class DamageKind : unsigned {
  physical = 0,
  magic = 1,
  fire = 2,
  gaze = 3,
  poison = 4,
  fall = 5
};

inline std::size_t cellIndex(const m::Extent &d, m::Cell p) {
  return (std::size_t(p.z) * std::size_t(d.y) + std::size_t(p.y)) *
             std::size_t(d.x) +
         std::size_t(p.x);
}

inline unsigned statsOffset(const cs::Continuation &c) {
  return 8 + unsigned(c.world.creatures.size()) * healthWords * 4;
}

inline void need(bool b, const char *s) {
  if (!b)
    throw std::invalid_argument(s);
}

inline unsigned get(const game::Bytes &b, unsigned at) {
  need(at <= b.size() && b.size() - at >= 4, "encounter backend extent");
  unsigned n = 0;
  for (unsigned i = 0; i < 4; ++i)
    n |= unsigned(b[at + i]) << (8 * i);
  return n;
}

inline void put(game::Bytes &b, unsigned at, unsigned n) {
  need(at <= b.size() && b.size() - at >= 4, "encounter backend extent");
  for (unsigned i = 0; i < 4; ++i)
    b[at + i] = std::uint8_t(n >> (8 * i));
}

inline unsigned xpOffset(const cs::Continuation &c, unsigned slot) {
  return statsOffset(c) + 24 + 8 * slot;
}

inline bool isVeterancyBackend(const cs::Continuation &c) {
  return c.backend.size() >= 8u &&
         std::equal(c.backend.begin(), c.backend.begin() + 8, "MNMECB02");
}

inline unsigned backendBaseSize(const cs::Continuation &c) {
  return xpOffset(c, isVeterancyBackend(c) ? unsigned(c.world.creatures.size()) : 0u);
}

void savePickupsToBackend(cs::Continuation &c,
                          const std::vector<ActiveArtifactPickup> &pickups,
                          std::uint64_t nextPickupId);
bool loadPickupsFromBackend(const cs::Continuation &c,
                            std::vector<ActiveArtifactPickup> &pickups,
                            std::uint64_t &nextPickupId);

void unlinkActionObject(cs::Continuation &c, m::Cell pos, unsigned kind);
void applyPe32CreatureRankPromotion(cs::Continuation &c, const Profile &p,
                                    unsigned slot, unsigned oldRank, unsigned newRank);
void checkBackend(const cs::Continuation &c, bool enabled);
int pe32FineDistance3D(const cs::Continuation &c, const Profile &p,
                       const m::AutonomousCreature &a,
                       const m::AutonomousCreature &b);
bool pe32HasClearDirectRayShot(const cs::Continuation &c, const Profile &p,
                               const m::AutonomousCreature &a,
                               const m::AutonomousCreature &b,
                               unsigned rangeFine);

struct RegisteredCorpse {
  m::Cell position;
  unsigned species = 0;
  unsigned slot = 0;
  unsigned generation = 0;
  unsigned tick = 0;
};

struct EncounterSessionAux {
  std::vector<std::vector<game::ActiveArtifactEffect>> actorArtifacts;
  std::unordered_map<unsigned, int> glassesSavedSightRange;
  std::vector<RegisteredCorpse> corpses;
  std::vector<CollectedScrollEvent> scrollEvents;
  std::vector<ActiveArtifactPickup> activePickups;
  std::uint64_t nextPickupId = 1u;
  std::vector<std::uint32_t> actorColorMasks;
  std::vector<SimulationAudioCue> simulationCues;
  std::uint64_t nextCueSeq = 1u;
  std::vector<EffectImpactEvent> effectImpacts;
  std::uint64_t nextImpactSeq = 1u;
  std::uint32_t lastTick = 0u;
  std::uint64_t lastTouchSeq = 0u;
  m::OwnerConversionState ownerConversion;
  // Exact 0x0050c0e4 / 0x005159c9 (+0x784/+0x788) subverted/lure attribution owner per slot.
  std::unordered_map<unsigned, int> subvertedOwnerBySlot;
  // Exact 0x00490e1f (1-2KB #21 G08): local-player aura spell-journal discovery + 20-cap popup queue.
  game::Pe32SpellJournalState spellJournal;
  // Exact 0x00506e73 (512B-1K #19 G05): local-player wizard inventory snapshot taken on release.
  std::vector<cs::model::InventoryEntry> lastPlayerWizardInventory;
  // Exact 0x0051a8f0 -> 0x00468470 (Creature::TriggerTileWorldObject):
  // under originalRules, world-object pickup triggers on tile entry / spawn / landing / teleport,
  // never passively every tick while standing still after an object drops underfoot.
  struct TilePickupAnchor {
    bool initialized = false;
    bool pendingTrigger = false;
    m::Cell cell{};
  };
  std::vector<TilePickupAnchor> tilePickupAnchors;
};

std::mutex &auxRegistryMutex();
std::shared_ptr<EncounterSessionAux> getOrCreateAux(const cs::Continuation *c);
std::shared_ptr<EncounterSessionAux> findAux(const cs::Continuation *c);

class Combat {
  cs::Continuation &c;
  std::shared_ptr<const Profile> p;
  m::OwnedCreatureCommands *commands = nullptr;
  std::shared_ptr<EncounterSessionAux> aux;
  bool reflecting = false;

  void ensureArtifactSlots();
  void restoreGlassesSightIfNeeded(unsigned slot);
  void syncSlotArtifactsFromMaintenance(unsigned slot);
  game::EffectiveUnitModifiers unitArtifactMods(unsigned slot);
  void recordCorpse(const m::AutonomousCreature &a);
  void unregisterCorpse(const m::AutonomousCreature &a);
  bool adjustDuplicateFlightAltitude(m::Cell &cell) const;
  void checkStepTileFireAndCrush(m::AutonomousCreature &a);
  bool hasAdjacentHostileForRenewal(const m::AutonomousCreature &a);
  m::Cell resolveSpiralDuplicateCell(const m::AutonomousCreature &a, m::Cell adjusted);
  bool tryAdjacentObstacleFallback(m::AutonomousCreature &a);
  void runOwnerConversionAura(m::AutonomousCreature &a);
  void pulseLureAura(m::AutonomousCreature &a);
  void forceOrnithopterLanding(m::AutonomousCreature &a);
  void releaseUpkeepContribution(const m::AutonomousCreature &a);
  void recordActionCue(const m::AutonomousCreature &a, m::ActionCue cueKind);
  void handleHellHoundDeathBlast(m::AutonomousCreature &a, int power, unsigned dropoff);
  void handlePhoenixDeathFireWave(m::AutonomousCreature &a);
  void prepareAutonomyInteraction(m::AutonomousCreature &a);
  void useAutonomyInventoryItem(m::AutonomousCreature &a, m::InventoryEntry &entry);
  void refreshAutonomyInventory(unsigned slot);
  static void bindActionCallbacks(const std::shared_ptr<Combat> &self,
                                  cs::NativeConsequences &f);
  static void bindRangedAndFlightServices(const std::shared_ptr<Combat> &self,
                                          cs::NativeConsequences &f);
  static void bindMovementAndSegmentServices(const std::shared_ptr<Combat> &self,
                                             cs::NativeConsequences &f);
  static void bindMaintenanceServices(const std::shared_ptr<Combat> &self,
                                      cs::NativeConsequences &f);
  static void bindDeathServices(const std::shared_ptr<Combat> &self,
                                cs::NativeConsequences &f);
  static void bindAutonomyServices(const std::shared_ptr<Combat> &self,
                                   cs::NativeConsequences &f);
  bool isEnemyOwner(int owner) const;
  int effectiveAttackerOwner(const m::AutonomousCreature &atk) const;
  unsigned actorIntelligence(const m::AutonomousCreature &a) const;
  bool tryRangedIllusionDispel(m::AutonomousCreature &attacker,
                               m::AutonomousCreature &target);
  unsigned computeRangedAttackerRank(unsigned attackerSlot) const;
  void resolveInstantBeamProjectile(cs::NativeCreatureProjectile &pr);
  bool tickScythianBowDraw(cs::NativeCreatureProjectile &pr);
  bool tryHitDestructibleObject(cs::NativeCreatureProjectile &pr);
  void awardRangedVeterancyXp(unsigned attackerSlot,
                              const m::AutonomousCreature &target,
                              int dealtDamage);
  void triggerRangedLrcResponse(m::AutonomousCreature &target,
                                unsigned attackerSlot);
  void resolveCreatureProjectileHit(unsigned slotIdx,
                                    cs::NativeCreatureProjectile &pr);
  void recordDragonFireImpact(unsigned slotIdx,
                              const cs::NativeCreatureProjectile &pr,
                              m::Cell fine, m::Cell cell);
  void count(unsigned i, unsigned n = 1);
  m::State healthState(const m::AutonomousCreature &a);
  m::Inputs buildHealthInputs(const m::AutonomousCreature &a, int source,
                              bool notify, unsigned &savedStatus78c) const;
  std::optional<int> resolveEffectiveDamageAmount(
      const m::AutonomousCreature &a, m::Entry entry, int amount, int source,
      int sourceSlot, bool rankAlreadyApplied);
  void applyCreatureDeathManaEconomy(const m::AutonomousCreature &a, int source,
                                     int sourceSlot,
                                     bool allowSelfWithoutSlot = false);
  void triggerLucifersFarewellExplosion(m::AutonomousCreature &a,
                                        unsigned luciferSrc,
                                        unsigned luciferOwner,
                                        m::Cell deathPos,
                                        unsigned savedStatus78c);
  void handleLethalCreatureCleanup(m::AutonomousCreature &a, int source,
                                   int sourceSlot, unsigned savedStatus78c,
                                   bool wasKingBeforeDeath);
  void processHealthEvents(m::AutonomousCreature &a, m::Entry entry, int amount,
                           int sourceSlot, unsigned before,
                           const std::vector<m::Event> &events);
  void store(m::AutonomousCreature &a, const m::State &s);
  void remove(m::AutonomousCreature &a);
  void repairPeers(unsigned removed);
  m::StunState controlState(const m::AutonomousCreature &a);
  void applyControl(m::AutonomousCreature &a, const m::StunResult &r);
  bool knockback(m::AutonomousCreature &a,
               const m::AutonomousCreature &source);

public:
  enum class ArtifactUseOutcome { notTriggered, triggered, errorBuzzer };
  void setCommands(m::OwnedCreatureCommands *cmd) { commands = cmd; }

  Combat(cs::Continuation &state, std::shared_ptr<const Profile> profile);
  void health(m::AutonomousCreature &a, m::Entry entry, int amount,
            int source = -1, int sourceSlot = -1, bool notify = true,
            bool rankAlreadyApplied = false);
  void typedDamage(m::AutonomousCreature &target, int amount, DamageKind kind,
                 int sourceOwner = -1, int sourceSlot = -1,
                 bool notify = true, bool igniteOnFire = true,
                 bool rankAlreadyApplied = false);
  void stun(m::AutonomousCreature &a, unsigned duration, unsigned mode,
            bool forced = false);
  void hit(m::AutonomousCreature &a);
  unsigned effectiveRangedSpell(const m::AutonomousCreature &a) const;
  int bestRangedOpponentSlot(const m::AutonomousCreature &a,
                             unsigned spell);
  bool findRangedOpponent(m::AutonomousCreature &a);
  bool rangedInRange(const m::AutonomousCreature &a,
                   const m::AutonomousCreature &target, unsigned rangeFine);
  bool tryRangedKiteStep(m::AutonomousCreature &a);
  bool tryKiteStep(m::AutonomousCreature &a, m::Cell threat);
  void fireCreatureProjectile(m::AutonomousCreature &a,
                            std::optional<unsigned> overrideTarget = std::nullopt);
  void advanceScythianBow();
  void advanceCreatureProjectilesAtEffectSlot(unsigned effSlot);
  void advanceCreatureProjectiles();
  void grantOwnerMana(int owner, unsigned manaAmount, unsigned spellGrant);
  std::optional<unsigned> findOwnerWizardSlot(int owner) const;
  bool addToInventory(m::AutonomousCreature &a, unsigned kind,
                    unsigned magnitude, unsigned charges = 1u,
                    bool notifyUi = true);
  bool consumeLockedChestKey(m::AutonomousCreature &a);
  void grantWeightedChestLoot(m::AutonomousCreature &a);
  void spawnArtifactPickupEffect(ArtifactPickupKind kind, unsigned objectType,
                                 unsigned magnitude, unsigned spellGrant,
                                 unsigned charges, unsigned carrierSlot,
                                 unsigned wizardSlot, int owner);
  bool deliverItemToWizard(m::AutonomousCreature &wiz, unsigned objectType,
                           unsigned magnitude, unsigned spellGrant,
                           unsigned charges, bool spawnVisual);
  void advanceActivePickups();
  void spawnTalismanFireballVisual(const m::AutonomousCreature &caster,
                                 const m::AutonomousCreature &target);
  ArtifactUseOutcome executeArtifactEffect(m::AutonomousCreature &a,
                                         const game::ArtifactRuleSpec &artSpec,
                                         unsigned objMagnitude,
                                         unsigned objSpellGrant,
                                         bool fromInventory);

private:
  void applyTimedArtifactBuff(m::AutonomousCreature &a,
                              const game::ArtifactRuleSpec &artSpec);
  ArtifactUseOutcome executeThorsHammerArtifact(
      m::AutonomousCreature &a, const game::ArtifactRuleSpec &artSpec,
      const game::ArtifactActivationResult &act, bool fromInventory);
  ArtifactUseOutcome executeTalismanOfSpiteArtifact(
      m::AutonomousCreature &a, const game::ArtifactActivationResult &act);
  ArtifactUseOutcome executeSyrinxPipesArtifact(
      m::AutonomousCreature &a, const game::ArtifactActivationResult &act);
  ArtifactUseOutcome executeShiftingSandsArtifact(
      m::AutonomousCreature &a, const game::ArtifactActivationResult &act);
  ArtifactUseOutcome executeKeyUnlockArtifact(m::AutonomousCreature &a);

public:
  bool activateInventorySlot(unsigned actorSlot, unsigned invIndex);
  void advanceWorldObjects();
  void advancePreCreatureSystems();
  void advanceCreatureDrowning();
  void advanceCreatureMrRecovery();
  void advanceActiveArtifactTimers();
  void advancePostCreatureSystems(bool skipActivePickups = false);
  void advanceWorldSystems();
  void aoeDeathBurst(m::AutonomousCreature &a, int power, DamageKind kind);
  void releaseEffectToken(unsigned token);
  void updateActorColor(unsigned slot, m::MaintenanceColor op, unsigned key);
  void restoreCreatureForm(m::AutonomousCreature &a, unsigned mode);
  void endLevitate(m::AutonomousCreature &a);
  void drainActorMana(m::AutonomousCreature &a, unsigned quantity);
  bool isCellHazardous(const m::AutonomousCreature &a, m::Cell pt) const;
  bool threatReachesActor(const m::AutonomousCreature &a,
                        const m::AiThreat &threat) const;
  std::int32_t resolveActorRegion(const m::AutonomousCreature &a) const;
  void orientActorToward(m::AutonomousCreature &a, m::Cell target);
  void handleInteractionHit(m::AutonomousCreature &a);
  bool prepareRangedKiteResponse(m::AutonomousCreature &a);
  void renewMovementOrder(m::AutonomousCreature &a,
                          const std::array<unsigned, 8> &order);
  void applyLevitateWindDrift(m::AutonomousCreature &a, unsigned spell80Strength);
  void reactivateLevitate(m::AutonomousCreature &a);
  void expireCreatureStatus(m::AutonomousCreature &a);
  void handleMaintenanceOwnerEvent(m::AutonomousCreature &a, unsigned owner);
  void runStrategicCreatureWork(m::AutonomousCreature &a);
  cs::NativeConsequences services(const std::shared_ptr<Combat> &self);
};

} // namespace mnm::encounter::combat_detail
