#pragma once
#include "../../game/simulation/pe32_spell_types.hpp"
#include "../command-session/runtime.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace mnm::encounter {
namespace cs = command_session;

struct CollectedScrollEvent {
  unsigned scrollId = 0; // 1..4 matching objects.cfg 53..56 (objectId - 52)
  unsigned actorSlot = 0;
  int owner = -1;
  unsigned tick = 0;
};
enum class ArtifactPickupKind : std::uint8_t {
  eatFood = 38,        // Chaos.exe Effect 38 (0x26): EAT_FOOD (floats above head, 4 bites)
  objectTeleport = 39, // Chaos.exe Effect 39 (0x27) + 55 (0x37): floats above creature -> teleports -> appears over wizard -> delivers
  wizardPickup = 88    // Chaos.exe Effect 88 (0x58): floats above wizard's head on direct pickup
};
enum class ArtifactPickupPhase : std::uint8_t {
  risingOnCarrier = 0,
  teleportOut = 1,
  teleportIn = 2,
  descendingOnWizard = 3,
  eating = 4
};
struct ActiveArtifactPickup {
  std::uint64_t id = 0;
  ArtifactPickupKind kind = ArtifactPickupKind::wizardPickup;
  ArtifactPickupPhase phase = ArtifactPickupPhase::risingOnCarrier;
  unsigned objectType = 0;
  unsigned magnitude = 0;
  unsigned spellGrant = 0;
  unsigned charges = 1;
  unsigned carrierSlot = 0;
  unsigned wizardSlot = 0;
  int owner = 0;
  unsigned phaseTick = 0;
  unsigned totalTick = 0;
  unsigned bitesApplied = 0;
};
std::vector<ActiveArtifactPickup> activeArtifactPickups(const cs::Continuation &);
std::vector<CollectedScrollEvent> collectedScrollEvents(const cs::Continuation &);
game::Pe32SpellJournalState spellJournalState(const cs::Continuation &);
bool recordAuraSpellJournalDiscovery(const cs::Continuation &, unsigned spellId,
                                     bool isLocalPlayerTarget,
                                     unsigned targetSlot = UINT32_MAX,
                                     cs::model::Cell pos = {});
std::vector<cs::model::InventoryEntry>
lastRemovedPlayerWizardInventory(const cs::Continuation &);
std::optional<unsigned> lastCollectedScrollId(const cs::Continuation &);
std::vector<cs::model::Cell> registeredCorpseCells(const cs::Continuation &);
enum class SimulationCueKind : unsigned {
  cast = 0,
  effectCue = 1,
  cureFeedback = 2,
  visibleDamage = 3,
  projectileFollow = 4,
  visibilityNotice = 5,
  artifactAudio = 6,
  // Direct creature action/melee/taunt SFX from 0x0050e7a0, 0x005170e0, 0x0050f090, 0x00570a90.
  // auxArg == 0: spellOrCueId is a direct Sounds.ini sound ID (419, 279, 1, 125, 252, 198, 54, 192, 515).
  // auxArg == 1: spellOrCueId is a creature species ID for 0x00570a90 taunt lookup.
  // auxArg == 2: spellOrCueId is a creature species ID for 0x0050e90a / 0x005170e0 strike vocalization.
  // auxArg == 3: spellOrCueId is a creature species ID for 0x0050f71c pain/flinch vocalization.
  // auxArg == 4: spellOrCueId is a creature species ID for 0x0050f090 action 1 -> 0x005705e0 idle sound.
  // auxArg == 5: spellOrCueId is a creature species ID for 0x0050f090 action 19 -> 0x00570bd0 remove/death sound.
  actionAudio = 7
};
struct SimulationAudioCue {
  std::uint64_t seq = 0;
  std::uint32_t tick = 0;
  SimulationCueKind kind = SimulationCueKind::cast;
  unsigned spellOrCueId = 0;
  unsigned actorSlot = 0;
  unsigned auxArg = 0;
  cs::model::Cell position{};
};
struct EffectImpactEvent {
  std::uint64_t seq = 0;
  std::uint32_t tick = 0;
  unsigned spell = 0;
  unsigned effectSlot = 0;
  unsigned effectGeneration = 0;
  cs::model::Cell fine{};
  cs::model::Cell cell{};
  bool largeExplosion = false;
};
void recordEffectImpact(const cs::Continuation &, EffectImpactEvent);
std::vector<EffectImpactEvent> effectImpacts(const cs::Continuation &);
void recordSimulationCue(const cs::Continuation &, SimulationAudioCue);
void cancelPendingDeathCue(const cs::Continuation &, unsigned actorSlot);
std::vector<SimulationAudioCue> simulationCues(const cs::Continuation &);
std::vector<SimulationAudioCue> drainSimulationCues(const cs::Continuation &);
std::uint32_t actorColorMask(const cs::Continuation &, unsigned slot);
void pushActorColorBit(const cs::Continuation &, unsigned slot, unsigned key);
void recordCreaturePickupAnchor(const cs::Continuation &, unsigned slot,
                                cs::model::Cell pos, bool triggerIfObjectPresent);
} // namespace mnm::encounter
