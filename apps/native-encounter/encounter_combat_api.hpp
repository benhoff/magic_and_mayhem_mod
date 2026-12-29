#pragma once
#include "encounter_cues.hpp"
#include "encounter_types.hpp"
#include "../../game/simulation/pe32_creature_status_fsm.hpp"
#include "../command-session/native_providers.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace mnm::game {
enum class Pe32TrapPromotion : std::uint8_t;
} // namespace mnm::game

namespace mnm::encounter {
namespace cs = command_session;
struct Profile;

// Exact PE32 creature rank (0=normal, 1=Lord, 2=King) from creature.cfg thresholds
// with the unique-King-per-species guard (0x00514e40..0x00515087).
unsigned pe32CreatureRank(const cs::Continuation &, const Profile &, game::Handle);
bool grantPe32TrapPromotion(cs::Continuation &, const Profile &, game::Handle,
                            game::Pe32TrapPromotion);
// Exact Chaos.exe 0x0052ae60 (CreatureManager::PromoteNextKingOnKingDeath):
// When a King-ranked creature dies or is removed, promotes the highest-XP living
// creature of the same species exceeding kingXp from Lord -> King.
std::optional<unsigned> promoteNextKingForSpecies(cs::Continuation &, const Profile &,
                                                  unsigned species,
                                                  unsigned excludedSlot = UINT32_MAX);
// Exact Chaos.exe 0x0049e170 -> 0x00490260 (EffectManager::TeardownOwnerTotems):
// Collapses all active totem pillars (65/69/70/91/92) owned by `owner`, clearing
// their terrain tiles and deactivating the effects.
unsigned teardownOwnerTotemEffects(cs::Continuation &, const Profile &, unsigned owner);
// Exact PE32 ranged firing guard (0x0050a8d0..0x0050a92b) and 16-state AI FSM
// transition guard (0x0050aa30..0x0050ab02) wired from mnm-pe32-creature-status-fsm.
bool canPe32ActorFireRanged(const cs::Continuation &, const Profile &, unsigned slot);
game::simulation::Pe32BehaviorTransitionResult applyPe32BehaviorTransition(
    cs::Continuation &, unsigned slot, game::simulation::Pe32BehaviorState requested);
// Deterministic per-tick, per-actor PRNG word used for PE32 AIRandomness rolls
// (0x00423a21..0x00423a5c).
std::uint32_t deterministicAiRollSeed(std::uint32_t worldSeed,
                                      std::uint64_t tick,
                                      unsigned actorSlot);
ManaSite manaSite(const cs::Continuation &);
std::vector<RealmPowerSite> realmPowerSites(const cs::Continuation &, const Profile &);
BattleOutcome evaluateBattleOutcome(const cs::Continuation &, int localOwner = 0);
unsigned addWorldObject(cs::Continuation &, cs::NativeWorldObject object);
bool damageWorldObject(cs::Continuation &, unsigned objectId, unsigned amount);
// Exact Chaos.exe 0x004694e0 ArtifactManager::FindDropCell:
// 25-entry 5x5 spiral x 5 Z levels (z+2..z-2) toroidal drop-cell search
// requiring non-void cell with no object (or 0x3d PoP) and standable terrain.
// Optional excludedCell prevents dropping onto a reserved cell (e.g. an open portal).
std::optional<cs::model::Cell> findArtifactDropCell(
    const cs::Continuation &, const Profile &, cs::model::Cell origin,
    std::optional<cs::model::Cell> excludedCell = std::nullopt);
// Exact Chaos.exe 0x005137d0 -> 0x00469000 Creature::DropAllInventoryOnDeath:
// Pass 1 drops campaign relics/ingredients (kind > 96); Pass 2 drops remaining
// inventory items (skipping Mana Sprite 19 in multiplayer when skipManaSpriteInMp).
unsigned dropActorInventoryOnDeath(cs::Continuation &, const Profile &,
                                   cs::model::AutonomousCreature &,
                                   bool skipManaSpriteInMp = false);
struct SpawnOrPedestalResult {
  bool triggeredPedestal = false;
  bool spawned = false;
  unsigned objectId = 0;
  std::uint32_t doorsAniSequence = 0;
  std::uint32_t spawnData76 = 0; // Forced to 1 for object types 0x35..0x38
  std::optional<cs::model::Cell> modifiedUpperCell;
};
// Exact Chaos.exe 0x00469170 ArtifactManager::SpawnWorldObjectOrTriggerPedestal:
// When checkPedestalFlag is true and object.position holds an active WorldObject
// of type 0x32 (pedestal), scans cardinal neighbors for TerrainDef+0xb0 & 0x10,
// computes doors.ani sequence (dir + 4 + (upper in 0xd9..0xdc ? 8 : 0)), marks/swaps
// the upper cell, and records itemType on the pedestal without allocating a new object.
// Otherwise spawns a new WorldObject (forcing +0x76 = 1 for object types 0x35..0x38).
SpawnOrPedestalResult spawnWorldObjectOrTriggerPedestal(
    cs::Continuation &, const Profile &, cs::NativeWorldObject object,
    bool checkPedestalFlag, unsigned charges = 0u,
    const std::function<std::optional<std::uint16_t>(std::uint32_t seq)>
        &resolveDoorsAniTile = {});
bool activateInventoryArtifact(cs::Continuation &, const Profile &,
                               cs::model::OwnedCreatureCommands &,
                               unsigned actorSlot, unsigned invIndex);
bool activateInventoryArtifact(cs::LiveSession &, const Profile &,
                               unsigned actorSlot, unsigned invIndex);
bool giveInventoryItem(cs::Continuation &, const Profile &,
                       unsigned actorSlot, unsigned objectId,
                       bool notifyUi = true);
bool giveInventoryItem(cs::LiveSession &, const Profile &,
                       unsigned actorSlot, unsigned objectId,
                       bool notifyUi = true);
void addObservationPoint(cs::Continuation &, const cs::NativeObservationPoint &point);
bool cellObservedByOwner(const cs::Continuation &, const Profile &, int owner,
                         cs::model::Cell cell);
void initializeVeterancy(cs::Continuation &);
void resetVeterancy(cs::Continuation &, unsigned slot);
void resetCombatSlot(cs::Continuation &, unsigned slot, unsigned maxHealth);
void refreshPe32CreatureValuation(cs::Continuation &, const Profile &, unsigned slot);
std::optional<Veterancy> veterancy(const cs::Continuation &, game::Handle);

void editTerrain(game::CreatureRuleSession &, const Profile &,
                 const std::vector<cs::NativeTerrainEdit> &);
unsigned addWorldObject(game::CreatureRuleSession &, const Profile &,
                        cs::NativeWorldObject object);
bool damageWorldObject(game::CreatureRuleSession &, const Profile &,
                       unsigned objectId, unsigned amount);
cs::NativeConsequenceFactory consequences(const Profile &);
using WizardVerifier = std::function<void(const cs::Continuation &)>;
std::shared_ptr<const cs::Runtime> runtime(const Profile &,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {}, bool deferOwnerVisibility = false);
game::CreatureRuleSession create(const Profile &, unsigned seed,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {});
cs::LiveSession createLive(const Profile &, unsigned seed,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {});
Statistics statistics(const cs::Continuation &);

} // namespace mnm::encounter
