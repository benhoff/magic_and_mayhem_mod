#pragma once
#include "../../assets/persistence.hpp"
#include "../../assets/wizard.hpp"
#include "../../reconstruction/casting/admission.hpp"
#include "encounter.hpp"
#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace mnm::encounter {

// Parse full CFG/Encrypted/spells.cfg, chaos.cfg, and mitems.cfg into NativeWizardState.
void loadSpellCatalogMetadata(const assets::Config &spellsCfg,
                              const assets::Config &chaosCfg,
                              const assets::Config &mitemsCfg,
                              cs::NativeWizardState &state);

// Initialize a wizard's talisman/ingredient spellbook from WizardDefinition + recipes.
void initializeWizardSpellbook(
    cs::NativeWizardController &controller,
    const assets::WizardDefinition &wzd,
    const std::vector<cs::NativeIngredientRecipe> &recipes,
    const std::vector<unsigned> &innateSpells,
    const std::vector<unsigned> &grantIngredients = {},
    const std::optional<std::array<unsigned, 3>> &overrideTalismans = std::nullopt,
    bool includeWzdStartSpells = false);

// Update a wizard's alignment balance on cast and drift toward neutral per tick.
void applySpellAlignmentBalance(cs::NativeWizardState &state, unsigned actor,
                                unsigned spell);

// Adjust a Teleport destination cell to a legal ground stand near aim.
bool adjustTeleportDestination(const cs::Continuation &c, const Profile &profile,
                               unsigned actor, cs::model::Cell &destination);

// Execute Teleport (spell 55) relocation with occupancy/route/region cleanup.
bool performTeleport(cs::Continuation &c, const Profile &profile,
                     cs::model::OwnedCreatureCommands &commands, unsigned actor,
                     cs::model::Cell destination);

// Execute Creature Explode (spell 90) / Lucifer's Farewell (spell 79) AoE blast.
void performCreatureExplosion(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx, unsigned source,
                              unsigned victim, int damage, unsigned radius);

// Apply a spell AoE blast around center (shared by Creature Explode & Lucifer's Farewell).
void triggerSpellAreaBlast(
    cs::Continuation &c,
    const std::function<void(cs::model::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    unsigned source, unsigned owner, cs::model::Cell center, unsigned radius,
    int damage, bool affectAllies, bool affectWizards, bool applyBurn);

// Per-continuation in-memory auxiliary queries shared between combat.cpp and spell_catalog.cpp
// (no CMD1 checkpoint codec change).
bool hasActiveArtifactEffect(const cs::Continuation &c, unsigned actorSlot,
                             unsigned objectId);
void clearActorArtifactEffects(const cs::Continuation &c, unsigned actorSlot);
std::optional<cs::model::Cell> findNearestRegisteredCorpse(const cs::Continuation &c,
                                                           cs::model::Cell aim,
                                                           unsigned maxRadius);
bool consumeRegisteredCorpse(const cs::Continuation &c, cs::model::Cell pos);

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

// Advance all active extended effects and secondary status expirations by 1 tick.
void advanceExtendedWizardEffects(cs::Continuation &c, const Profile &profile,
                                  cs::model::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx);

// Advance interruptible pending cast windups; invokes commitCast on completion.
void advancePendingWizardCasts(
    cs::Continuation &c, const Profile &profile,
    const std::function<void(unsigned actor, unsigned spell, unsigned target,
                             cs::model::Cell aim)> &commitCast);

// Check whether a spell requires an enemy actor, friendly actor, or ground aim.
bool spellIsHostileActorTarget(unsigned spell);
bool spellIsFriendlyActorTarget(unsigned spell);
bool isActorInsideHostileHazard(const cs::Continuation &c, unsigned actor,
                                cs::model::Cell pos);

} // namespace mnm::encounter
