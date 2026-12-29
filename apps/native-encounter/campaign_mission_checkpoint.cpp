#include "campaign_mission_internal.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "../../game/persistence/mission_checkpoint_format.hpp"
#include "../../game/persistence/snapshot.hpp"
#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace mnm::encounter {
using namespace mission_detail;
namespace {

// Binary codec for MNMMIS01 CampaignMissionCheckpoint.
constexpr auto kMissionMagic = game::kMissionCheckpointMagic;
constexpr std::uint32_t kMissionVersion = game::kMissionCheckpointCurrentVersion;
constexpr std::size_t kMaxMissionBytes = game::kMissionCheckpointMaxBytes;
constexpr std::uint32_t kMaxString = game::kMissionCheckpointMaxString;
constexpr std::uint32_t kMaxList = game::kMissionCheckpointMaxList;

struct MisWriter {
  game::Bytes out;
  void u8(std::uint8_t v) {
    need(out.size() < kMaxMissionBytes, "mission checkpoint byte limit");
    out.push_back(v);
  }
  void u32(std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
      u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
  }
  void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
  void u64(std::uint64_t v) {
    for (unsigned i = 0; i < 8; ++i)
      u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
  }
  void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
  void blob(const game::Bytes &b) {
    u32(static_cast<std::uint32_t>(b.size()));
    need(b.size() <= kMaxMissionBytes - out.size(), "mission checkpoint byte limit");
    out.insert(out.end(), b.begin(), b.end());
  }
  void str(const std::string &s) {
    need(s.size() <= kMaxString, "mission checkpoint string limit");
    u32(static_cast<std::uint32_t>(s.size()));
    need(s.size() <= kMaxMissionBytes - out.size(), "mission checkpoint byte limit");
    out.insert(out.end(), s.begin(), s.end());
  }
};

struct MisReader {
  const game::Bytes &in;
  std::size_t pos = 0;
  void require(std::size_t n) const { need(n <= in.size() - pos, "truncated mission checkpoint"); }
  std::uint8_t u8() { require(1); return in[pos++]; }
  bool flag() { const auto v = u8(); need(v <= 1, "invalid mission checkpoint flag"); return v != 0; }
  std::uint32_t u32() {
    require(4);
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
      v |= std::uint32_t(in[pos++]) << (8 * i);
    return v;
  }
  std::int32_t i32() {
    const auto raw = u32();
    return raw <= 0x7fffffffu ? static_cast<std::int32_t>(raw)
                              : static_cast<std::int32_t>(static_cast<std::int64_t>(raw) - 0x100000000LL);
  }
  std::uint64_t u64() {
    require(8);
    std::uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i)
      v |= std::uint64_t(in[pos++]) << (8 * i);
    return v;
  }
  std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
  game::Bytes blob() {
    const auto n = u32();
    require(n);
    game::Bytes b(in.begin() + static_cast<std::ptrdiff_t>(pos),
                  in.begin() + static_cast<std::ptrdiff_t>(pos + n));
    pos += n;
    return b;
  }
  std::string str() {
    const auto n = u32();
    need(n <= kMaxString, "mission checkpoint string limit");
    require(n);
    std::string s(in.begin() + static_cast<std::ptrdiff_t>(pos),
                  in.begin() + static_cast<std::ptrdiff_t>(pos + n));
    pos += n;
    return s;
  }
};

} // namespace


game::Bytes encodeMissionCheckpoint(const CampaignMissionCheckpoint &cp) {
  MisWriter w;
  for (auto b : kMissionMagic) w.u8(b);
  w.u32(kMissionVersion);

  game::Limits worldLimits;
  worldLimits.bytes = 16u * 1024u * 1024u;
  w.blob(game::encodeSnapshot(cp.simulationState, worldLimits));
  w.blob(cp.runnerSnapshot);

  w.str(cp.config.playerName);
  w.str(cp.config.playerArmy);
  w.str(cp.config.rivalName);
  w.str(cp.config.rivalArmy);
  w.u8(cp.config.startEnemyWizardDormant ? 1 : 0);
  w.u8(cp.config.pauseSimulationOnDialogue ? 1 : 0);
  w.i32(cp.config.coordTransform.scriptWidth);
  w.i32(cp.config.coordTransform.scriptHeight);
  w.i32(cp.config.coordTransform.arenaWidth);
  w.i32(cp.config.coordTransform.arenaHeight);
  w.u32(static_cast<std::uint32_t>(cp.config.completedRegions.size()));
  for (auto r : cp.config.completedRegions) w.i32(r);

  need(cp.actors.size() <= kMaxList, "mission actors exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.actors.size()));
  for (const auto &a : cp.actors) {
    w.str(a.name);
    w.str(a.army);
    w.u32(a.slot);
    w.u32(a.generation);
    w.i32(a.owner);
    w.i32(a.speciesId);
    w.u8(a.isWizard ? 1 : 0);
    w.u8(a.keyCharacter ? 1 : 0);
    w.u8(a.guard ? 1 : 0);
    w.u8(a.exited ? 1 : 0);
    w.u8(a.discovered ? 1 : 0);
    w.u32(static_cast<std::uint32_t>(a.artefacts.size()));
    for (auto art : a.artefacts) w.i32(art);
    w.i32(a.lastScriptPosition.x);
    w.i32(a.lastScriptPosition.y);
    w.i32(a.lastScriptPosition.z);
    w.i32(a.lastArenaPosition.x);
    w.i32(a.lastArenaPosition.y);
    w.i32(a.lastArenaPosition.z);
  }

  need(cp.armyOwners.size() <= 64, "mission armyOwners exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.armyOwners.size()));
  for (const auto &[army, owner] : cp.armyOwners) {
    w.str(army);
    w.i32(owner);
  }

  need(cp.portals.size() <= kMaxList, "mission portals exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.portals.size()));
  for (const auto &p : cp.portals) {
    w.u32(p.eventId);
    w.str(p.locationName);
    w.i32(p.scriptPosition.x);
    w.i32(p.scriptPosition.y);
    w.i32(p.scriptPosition.z);
    w.i32(p.arenaPosition.x);
    w.i32(p.arenaPosition.y);
    w.i32(p.arenaPosition.z);
    w.u8(p.countdown.has_value() ? 1 : 0);
    if (p.countdown) w.i32(*p.countdown);
    w.u8(p.open ? 1 : 0);
  }

  need(cp.dialogues.size() <= kMaxList, "mission dialogues exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.dialogues.size()));
  for (const auto &d : cp.dialogues) {
    w.u32(d.eventId);
    w.u64(d.tick);
    w.str(d.action.speakingCharacter);
    w.str(d.action.speakerName);
    w.str(d.action.speech);
    w.str(d.action.portrait);
    w.u8(d.acknowledged ? 1 : 0);
  }

  w.u32(static_cast<std::uint32_t>(cp.gainedItems.size()));
  for (auto item : cp.gainedItems) w.i32(item);
  w.u32(static_cast<std::uint32_t>(cp.awardedIngredients.size()));
  for (auto ing : cp.awardedIngredients) w.u32(ing);
  w.i64(cp.totalExperience);
  w.u32(static_cast<std::uint32_t>(cp.outcome));

  w.u32(cp.stats.deploymentsExecuted);
  w.u32(cp.stats.trapsExecuted);
  w.u32(cp.stats.terrainEditsExecuted);
  w.u32(cp.stats.commandsIssued);
  w.u32(cp.stats.diplomacyUpdates);
  w.u32(cp.stats.experienceAwards);
  w.u32(cp.stats.portalsOpened);
  w.u32(cp.stats.dialoguesEmitted);
  w.u32(cp.stats.flagsSet);
  w.u32(cp.stats.doorsTriggered);
  w.blob(cp.doorsSnapshot);
  need(cp.pendingInteractions.size() <= kMaxList, "mission pendingInteractions exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.pendingInteractions.size()));
  for (const auto &pi : cp.pendingInteractions) {
    w.str(pi.actorName);
    w.str(pi.targetActorName);
    w.u8(static_cast<std::uint8_t>(pi.actionKind));
    w.i32(pi.artefactId);
    w.u32(pi.worldObjectId);
    w.i32(pi.destination.x);
    w.i32(pi.destination.y);
    w.i32(pi.destination.z);
    w.u8(pi.hasDestination ? 1 : 0);
    w.i32(pi.arrivalRange);
    w.i32(pi.remainingTicks);
    w.i32(pi.ticksElapsed);
  }
  // MNMMIS01 v4: mission config & EVT world-view fidelity fields.
  w.u8(cp.config.suppressDialogues ? 1 : 0);
  need(cp.config.pe32ArmyIndices.size() <= 64, "mission pe32ArmyIndices exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.config.pe32ArmyIndices.size()));
  for (const auto &[army, idx] : cp.config.pe32ArmyIndices) {
    w.str(army);
    w.i32(idx);
  }
  need(cp.usedArtefacts.size() <= kMaxList, "mission usedArtefacts exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.usedArtefacts.size()));
  for (auto id : cp.usedArtefacts) w.i32(id);
  need(cp.pickedUpArtefacts.size() <= kMaxList, "mission pickedUpArtefacts exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.pickedUpArtefacts.size()));
  for (auto id : cp.pickedUpArtefacts) w.i32(id);
  w.str(cp.defeatReason);
  w.str(cp.selectedActorLower);
  need(cp.observedInterfaceCommands.size() <= kMaxList,
       "mission observedInterfaceCommands exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.observedInterfaceCommands.size()));
  for (const auto &s : cp.observedInterfaceCommands) w.str(s);
  need(cp.observedTutorialCommands.size() <= kMaxList,
       "mission observedTutorialCommands exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.observedTutorialCommands.size()));
  for (const auto &s : cp.observedTutorialCommands) w.str(s);
  w.u8(cp.selectedTutorialSpell.has_value() ? 1 : 0);
  if (cp.selectedTutorialSpell) w.i32(*cp.selectedTutorialSpell);
  w.u8(cp.selectedCreatureType.has_value() ? 1 : 0);
  if (cp.selectedCreatureType) w.i32(*cp.selectedCreatureType);
  // MNMMIS01 v5: multi-use key durability & highlighted tutorial spell state.
  need(cp.keyUsesRemaining.size() <= 64u, "mission keyUsesRemaining exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.keyUsesRemaining.size()));
  for (const auto &[keyId, usesLeft] : cp.keyUsesRemaining) {
    w.i32(keyId);
    w.i32(usesLeft);
  }
  w.u8(cp.highlightedTutorialSpell.has_value() ? 1 : 0);
  if (cp.highlightedTutorialSpell) w.i32(*cp.highlightedTutorialSpell);
  // MNMMIS01 v6: config flags, full MissionPortal runtime/death-portal fields,
  // and full MissionDialogueRecord tutorial/Hermes/layout fields.
  w.u8(cp.config.multiplayer ? 1 : 0);
  w.u8(cp.config.strictPe32PortalScatter ? 1 : 0);
  w.u8(cp.config.strictPe32BossDeathPortal ? 1 : 0);
  for (const auto &p : cp.portals) {
    w.str(p.exitCharacter);
    w.u8(p.exitDelayTicks.has_value() ? 1 : 0);
    if (p.exitDelayTicks) w.i32(*p.exitDelayTicks);
    w.u8(p.entryStarted ? 1 : 0);
    w.u8(p.forcedAirbornePortal ? 1 : 0);
    w.u32(p.entryElapsedTicks);
    w.u8(p.exitingSlot.has_value() ? 1 : 0);
    if (p.exitingSlot) w.u32(*p.exitingSlot);
    w.u32(p.openedTick);
    w.u32(p.effectType);
  }
  for (const auto &d : cp.dialogues) {
    const auto &a = d.action;
    w.u8(a.scrollType.has_value() ? 1 : 0);
    if (a.scrollType) w.i32(*a.scrollType);
    w.u8(a.illuminate ? 1 : 0);
    w.u8(a.dontScrollBack ? 1 : 0);
    w.u8(a.disembodied ? 1 : 0);
    w.str(a.sound);
    w.str(a.locationName);
    w.u8(a.resolvedLocation.has_value() ? 1 : 0);
    if (a.resolvedLocation) {
      w.i32(a.resolvedLocation->x);
      w.i32(a.resolvedLocation->y);
      w.i32(a.resolvedLocation->z);
    }
    w.u8(a.hermesAtCharacter ? 1 : 0);
    w.u8(a.hermesWait ? 1 : 0);
    w.u8(a.interrupt ? 1 : 0);
    w.str(a.speechArtefact);
    w.str(a.tutorialCommand);
    w.u8(a.tutorialSpell.has_value() ? 1 : 0);
    if (a.tutorialSpell) w.i32(*a.tutorialSpell);
    w.u8(a.tutorialSelected.has_value() ? 1 : 0);
    if (a.tutorialSelected) w.i32(*a.tutorialSelected);
  }
  // MNMMIS01 v7: persist MissionPendingInteraction::eventId (needed by TaskKind5
  // arrival/re-issue/completion rules) and MissionActorBinding::prevHealth (needed
  // by damage-triggered EVT predicates across cold reloads).
  for (const auto &pi : cp.pendingInteractions)
    w.u32(pi.eventId);
  for (const auto &a : cp.actors)
    w.u32(a.prevHealth);
  // MNMMIS01 v8: persist exact PE32 Map+0x7dc 3D explored FOW shroud grid.
  {
    game::Bytes shroudBytes(cp.mapShroudGrid.size());
    for (std::size_t i = 0u; i < cp.mapShroudGrid.size(); ++i)
      shroudBytes[i] = static_cast<std::uint8_t>(cp.mapShroudGrid[i]);
    w.blob(shroudBytes);
  }
  // MNMMIS01 v9: persist saved Chaos.exe 0x6c4830 world tick counter.
  w.u32(cp.savedWorldCounter);
  // MNMMIS01 v10: persist cross-mission deadCampaignCharacters, initialCampaignFlags,
  // and per-binding temporary deployment flags.
  need(cp.config.deadCampaignCharacters.size() <= kMaxList,
       "mission deadCampaignCharacters exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.config.deadCampaignCharacters.size()));
  for (const auto &name : cp.config.deadCampaignCharacters)
    w.str(name);
  need(cp.config.initialCampaignFlags.size() <= kMaxList,
       "mission initialCampaignFlags exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.config.initialCampaignFlags.size()));
  for (auto f : cp.config.initialCampaignFlags)
    w.i32(f);
  for (const auto &a : cp.actors)
    w.u8(a.temporary ? 1 : 0);
  // MNMMIS01 v11: persist exact PE32 Map+0x66b2 (map-list-72) EventAreas when restored from .sav.
  need(cp.eventAreas.size() <= kMaxList, "mission eventAreas exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.eventAreas.size()));
  for (const auto &ea : cp.eventAreas) {
    w.str(ea.name);
    w.i32(ea.minPoint.x);
    w.i32(ea.minPoint.y);
    w.i32(ea.minPoint.z);
    w.i32(ea.maxPoint.x);
    w.i32(ea.maxPoint.y);
    w.i32(ea.maxPoint.z);
    w.i32(ea.sectionRotation);
  }
  // MNMMIS01 v12: persist exact Chaos.exe faction marker pin colors (DAT_00643a80+0x150)
  // and <Realm>.cfg Army_N marker color map across save/resume and .sav re-anchors.
  w.u8(cp.hasOwnerMarkerColors ? 1 : 0);
  for (std::uint32_t color : cp.ownerMarkerColors)
    w.u32(color);
  need(cp.config.pe32ArmyMarkerColors.size() <= 64,
       "mission pe32ArmyMarkerColors exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.config.pe32ArmyMarkerColors.size()));
  for (const auto &[army, color] : cp.config.pe32ArmyMarkerColors) {
    w.str(army);
    w.u32(color);
  }
  // MNMMIS01 v13: persist exact Chaos.exe 0x004e0fd0 (records-40) 3D fractal
  // lightning pool segments across save/resume and .sav visual re-anchors.
  need(cp.savedLightningSegments.size() <= 1024u,
       "mission savedLightningSegments exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.savedLightningSegments.size()));
  for (const auto &seg : cp.savedLightningSegments) {
    w.i32(seg.x0);
    w.i32(seg.y0);
    w.i32(seg.z0);
    w.i32(seg.x1);
    w.i32(seg.y1);
    w.i32(seg.z1);
    w.i32(seg.remainingTicks);
    w.i32(seg.style);
    w.i32(seg.param20);
    w.i32(seg.param24);
  }
  // MNMMIS01 v14: persist per-slot CColorEffect PrintFX / ColorLUT state restored from .sav
  // so invisibility, illusion, summon/unsummon fade, and LUT effects survive re-anchors.
  need(cp.savedCreaturePrintFx.size() <= kMaxList,
       "mission savedCreaturePrintFx exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.savedCreaturePrintFx.size()));
  for (const auto &[slot, pfx] : cp.savedCreaturePrintFx) {
    w.u32(static_cast<std::uint32_t>(slot));
    w.u32(pfx.programId);
    w.u32(pfx.stepIndex);
    w.u32(pfx.stepTick);
    w.u32(pfx.colorLutPalette);
  }
  // MNMMIS01 v15: persist saved in-flight Bury ET 44/45 [ANI_51] sparkle cells.
  need(cp.savedBlastSparkles.size() <= kMaxList, "mission savedBlastSparkles exceed limit");
  w.u32(static_cast<std::uint32_t>(cp.savedBlastSparkles.size()));
  for (const auto &sp : cp.savedBlastSparkles) {
    w.i32(sp.cell.x);
    w.i32(sp.cell.y);
    w.i32(sp.cell.z);
    w.i32(sp.fine.x);
    w.i32(sp.fine.y);
    w.i32(sp.fine.z);
    w.u32(sp.delayTicks);
    w.u32(sp.startFrame);
  }
  // MNMMIS01 v16: persist opt-in Pe32DualOwnerBrain (MNMDOB01) state across mid-tick checkpoints.
  w.blob(cp.dualOwnerBrainSnapshot);
  return w.out;
}

CampaignMissionCheckpoint decodeMissionCheckpoint(const game::Bytes &bytes) {
  need(bytes.size() <= kMaxMissionBytes, "mission checkpoint exceeds limit");
  MisReader r{bytes};
  for (auto b : kMissionMagic) need(r.u8() == b, "invalid mission checkpoint signature");
  const auto version = r.u32();
  need(version >= 1u && version <= kMissionVersion, "unsupported mission checkpoint version");

  CampaignMissionCheckpoint cp;
  game::Limits worldLimits;
  worldLimits.bytes = 16u * 1024u * 1024u;
  cp.simulationState = game::decodeSnapshot(r.blob(), worldLimits);
  cp.runnerSnapshot = r.blob();
  // Validate runner snapshot eagerly.
  (void)game::decodeScenarioRunnerSnapshot(cp.runnerSnapshot);

  cp.config.playerName = r.str();
  cp.config.playerArmy = r.str();
  cp.config.rivalName = r.str();
  cp.config.rivalArmy = r.str();
  cp.config.startEnemyWizardDormant = r.flag();
  cp.config.pauseSimulationOnDialogue = r.flag();
  cp.config.coordTransform.scriptWidth = r.i32();
  cp.config.coordTransform.scriptHeight = r.i32();
  cp.config.coordTransform.arenaWidth = r.i32();
  cp.config.coordTransform.arenaHeight = r.i32();
  const auto regCount = r.u32();
  need(regCount <= kMaxList, "mission completedRegions count exceeds limit");
  for (std::uint32_t i = 0; i < regCount; ++i)
    cp.config.completedRegions.insert(r.i32());

  const auto actorCount = r.u32();
  need(actorCount <= kMaxList, "mission actors count exceeds limit");
  cp.actors.reserve(actorCount);
  for (std::uint32_t i = 0; i < actorCount; ++i) {
    MissionActorBinding a;
    a.name = r.str();
    a.army = r.str();
    a.slot = r.u32();
    a.generation = r.u32();
    a.owner = r.i32();
    need(a.owner >= 0 && a.owner < 8, "mission actor owner out of range");
    a.speciesId = r.i32();
    a.isWizard = r.flag();
    a.keyCharacter = r.flag();
    a.guard = r.flag();
    a.exited = r.flag();
    a.discovered = r.flag();
    const auto artCount = r.u32();
    need(artCount <= 64, "mission actor artefact count exceeds limit");
    a.artefacts.reserve(artCount);
    for (std::uint32_t j = 0; j < artCount; ++j)
      a.artefacts.push_back(r.i32());
    a.lastScriptPosition = {r.i32(), r.i32(), r.i32()};
    a.lastArenaPosition = {r.i32(), r.i32(), r.i32()};
    cp.actors.push_back(std::move(a));
  }

  const auto armyCount = r.u32();
  need(armyCount <= 64, "mission armyOwners count exceeds limit");
  for (std::uint32_t i = 0; i < armyCount; ++i) {
    auto name = r.str();
    const auto owner = r.i32();
    need(owner >= 0 && owner < 8, "mission army owner out of range");
    cp.armyOwners[std::move(name)] = owner;
  }

  const auto portalCount = r.u32();
  need(portalCount <= kMaxList, "mission portals count exceeds limit");
  cp.portals.reserve(portalCount);
  for (std::uint32_t i = 0; i < portalCount; ++i) {
    MissionPortal p;
    p.eventId = r.u32();
    p.locationName = r.str();
    p.scriptPosition = {r.i32(), r.i32(), r.i32()};
    p.arenaPosition = {r.i32(), r.i32(), r.i32()};
    if (r.flag()) p.countdown = r.i32();
    p.open = r.flag();
    cp.portals.push_back(std::move(p));
  }

  const auto dlgCount = r.u32();
  need(dlgCount <= kMaxList, "mission dialogues count exceeds limit");
  cp.dialogues.reserve(dlgCount);
  for (std::uint32_t i = 0; i < dlgCount; ++i) {
    MissionDialogueRecord d;
    d.eventId = r.u32();
    d.tick = r.u64();
    d.action.speakingCharacter = r.str();
    d.action.speakerName = r.str();
    d.action.speech = r.str();
    d.action.portrait = r.str();
    d.acknowledged = r.flag();
    cp.dialogues.push_back(std::move(d));
  }

  const auto itemCount = r.u32();
  need(itemCount <= kMaxList, "mission gainedItems count exceeds limit");
  for (std::uint32_t i = 0; i < itemCount; ++i) cp.gainedItems.insert(r.i32());
  const auto ingCount = r.u32();
  need(ingCount <= 64, "mission awardedIngredients count exceeds limit");
  for (std::uint32_t i = 0; i < ingCount; ++i) cp.awardedIngredients.insert(r.u32());

  cp.totalExperience = r.i64();
  const auto outcomeRaw = r.u32();
  need(outcomeRaw <= static_cast<std::uint32_t>(MissionOutcome::defeat),
       "invalid mission outcome in checkpoint");
  cp.outcome = static_cast<MissionOutcome>(outcomeRaw);

  cp.stats.deploymentsExecuted = r.u32();
  cp.stats.trapsExecuted = r.u32();
  cp.stats.terrainEditsExecuted = r.u32();
  cp.stats.commandsIssued = r.u32();
  cp.stats.diplomacyUpdates = r.u32();
  cp.stats.experienceAwards = r.u32();
  cp.stats.portalsOpened = r.u32();
  cp.stats.dialoguesEmitted = r.u32();
  cp.stats.flagsSet = r.u32();
  if (version >= 2u) {
    cp.stats.doorsTriggered = r.u32();
    cp.doorsSnapshot = r.blob();
    if (!cp.doorsSnapshot.empty())
      (void)game::decodeDoorSystemState(cp.doorsSnapshot);
  }
  if (version >= 3u) {
    const auto piCount = r.u32();
    need(piCount <= kMaxList, "mission pendingInteractions count exceeds limit");
    cp.pendingInteractions.reserve(piCount);
    for (std::uint32_t i = 0; i < piCount; ++i) {
      MissionPendingInteraction pi;
      pi.actorName = r.str();
      pi.targetActorName = r.str();
      const auto kindRaw = r.u8();
      need(kindRaw <= static_cast<std::uint8_t>(MissionInteractionActionKind::pickupArtefact),
           "invalid mission interaction action kind");
      pi.actionKind = static_cast<MissionInteractionActionKind>(kindRaw);
      pi.artefactId = r.i32();
      pi.worldObjectId = r.u32();
      pi.destination = {r.i32(), r.i32(), r.i32()};
      pi.hasDestination = r.flag();
      pi.arrivalRange = r.i32();
      pi.remainingTicks = r.i32();
      pi.ticksElapsed = r.i32();
      cp.pendingInteractions.push_back(std::move(pi));
    }
  }
  if (version >= 4u) {
    cp.config.suppressDialogues = r.flag();
    const auto pe32ArmyCount = r.u32();
    need(pe32ArmyCount <= 64u, "mission pe32ArmyIndices count exceeds limit");
    for (std::uint32_t i = 0; i < pe32ArmyCount; ++i) {
      auto army = r.str();
      const auto idx = r.i32();
      cp.config.pe32ArmyIndices[std::move(army)] = idx;
    }
    const auto usedCount = r.u32();
    need(usedCount <= kMaxList, "mission usedArtefacts count exceeds limit");
    for (std::uint32_t i = 0; i < usedCount; ++i)
      cp.usedArtefacts.insert(r.i32());
    const auto pickedCount = r.u32();
    need(pickedCount <= kMaxList, "mission pickedUpArtefacts count exceeds limit");
    for (std::uint32_t i = 0; i < pickedCount; ++i)
      cp.pickedUpArtefacts.insert(r.i32());
    cp.defeatReason = r.str();
    cp.selectedActorLower = r.str();
    const auto ifaceCount = r.u32();
    need(ifaceCount <= kMaxList, "mission observedInterfaceCommands count exceeds limit");
    for (std::uint32_t i = 0; i < ifaceCount; ++i)
      cp.observedInterfaceCommands.insert(r.str());
    const auto tutCount = r.u32();
    need(tutCount <= kMaxList, "mission observedTutorialCommands count exceeds limit");
    for (std::uint32_t i = 0; i < tutCount; ++i)
      cp.observedTutorialCommands.insert(r.str());
    if (r.flag()) cp.selectedTutorialSpell = r.i32();
    if (r.flag()) cp.selectedCreatureType = r.i32();
  }
  if (version >= 5u) {
    const auto keyCount = r.u32();
    need(keyCount <= 64u, "mission keyUsesRemaining count exceeds limit");
    for (std::uint32_t i = 0; i < keyCount; ++i) {
      const auto keyId = r.i32();
      const auto usesLeft = r.i32();
      cp.keyUsesRemaining[keyId] = usesLeft;
    }
    if (r.flag()) cp.highlightedTutorialSpell = r.i32();
  }
  if (version >= 6u) {
    cp.config.multiplayer = r.flag();
    cp.config.strictPe32PortalScatter = r.flag();
    cp.config.strictPe32BossDeathPortal = r.flag();
    for (auto &p : cp.portals) {
      p.exitCharacter = r.str();
      if (r.flag()) p.exitDelayTicks = r.i32();
      p.entryStarted = r.flag();
      p.forcedAirbornePortal = r.flag();
      p.entryElapsedTicks = r.u32();
      if (r.flag()) p.exitingSlot = r.u32();
      p.openedTick = r.u32();
      p.effectType = r.u32();
    }
    for (auto &d : cp.dialogues) {
      auto &a = d.action;
      if (r.flag()) a.scrollType = r.i32();
      a.illuminate = r.flag();
      a.dontScrollBack = r.flag();
      a.disembodied = r.flag();
      a.sound = r.str();
      a.locationName = r.str();
      if (r.flag()) {
        const auto x = r.i32(), y = r.i32(), z = r.i32();
        a.resolvedLocation = game::Point{x, y, z};
      }
      a.hermesAtCharacter = r.flag();
      a.hermesWait = r.flag();
      a.interrupt = r.flag();
      a.speechArtefact = r.str();
      a.tutorialCommand = r.str();
      if (r.flag()) a.tutorialSpell = r.i32();
      if (r.flag()) a.tutorialSelected = r.i32();
    }
  }
  if (version >= 7u) {
    for (auto &pi : cp.pendingInteractions)
      pi.eventId = r.u32();
    for (auto &a : cp.actors)
      a.prevHealth = r.u32();
  }
  if (version >= 8u) {
    const auto shroudBytes = r.blob();
    cp.mapShroudGrid.resize(shroudBytes.size());
    for (std::size_t i = 0u; i < shroudBytes.size(); ++i)
      cp.mapShroudGrid[i] = static_cast<std::int8_t>(shroudBytes[i]);
  }
  if (version >= 9u) {
    cp.savedWorldCounter = r.u32();
  }
  if (version >= 10u) {
    const auto deadCount = r.u32();
    need(deadCount <= kMaxList, "mission deadCampaignCharacters count exceeds limit");
    for (std::uint32_t i = 0; i < deadCount; ++i)
      cp.config.deadCampaignCharacters.insert(r.str());
    const auto flagCount = r.u32();
    need(flagCount <= kMaxList, "mission initialCampaignFlags count exceeds limit");
    for (std::uint32_t i = 0; i < flagCount; ++i)
      cp.config.initialCampaignFlags.insert(r.i32());
    for (auto &a : cp.actors)
      a.temporary = r.flag();
  }
  if (version >= 11u) {
    const auto eaCount = r.u32();
    need(eaCount <= kMaxList, "mission eventAreas count exceeds limit");
    cp.eventAreas.reserve(eaCount);
    for (std::uint32_t i = 0u; i < eaCount; ++i) {
      game::ScenarioAreaBox box;
      box.name = r.str();
      box.minPoint.x = r.i32();
      box.minPoint.y = r.i32();
      box.minPoint.z = r.i32();
      box.maxPoint.x = r.i32();
      box.maxPoint.y = r.i32();
      box.maxPoint.z = r.i32();
      box.sectionRotation = r.i32();
      cp.eventAreas.push_back(std::move(box));
    }
  }
  if (version >= 12u) {
    cp.hasOwnerMarkerColors = r.flag();
    for (auto &color : cp.ownerMarkerColors)
      color = r.u32();
    const auto mcCount = r.u32();
    need(mcCount <= 64u, "mission pe32ArmyMarkerColors count exceeds limit");
    for (std::uint32_t i = 0u; i < mcCount; ++i) {
      auto army = r.str();
      const auto color = r.u32();
      cp.config.pe32ArmyMarkerColors[std::move(army)] = color;
    }
  }
  if (version >= 13u) {
    const auto lsCount = r.u32();
    need(lsCount <= 1024u, "mission savedLightningSegments count exceeds limit");
    cp.savedLightningSegments.reserve(lsCount);
    for (std::uint32_t i = 0u; i < lsCount; ++i) {
      CampaignMissionCheckpoint::SavedLightningSegment seg;
      seg.x0 = r.i32();
      seg.y0 = r.i32();
      seg.z0 = r.i32();
      seg.x1 = r.i32();
      seg.y1 = r.i32();
      seg.z1 = r.i32();
      seg.remainingTicks = r.i32();
      seg.style = r.i32();
      seg.param20 = r.i32();
      seg.param24 = r.i32();
      cp.savedLightningSegments.push_back(seg);
    }
  }
  if (version >= 14u) {
    const auto pfxCount = r.u32();
    need(pfxCount <= kMaxList, "mission savedCreaturePrintFx count exceeds limit");
    for (std::uint32_t i = 0u; i < pfxCount; ++i) {
      const unsigned slot = r.u32();
      CampaignMissionCheckpoint::SavedCreaturePrintFx pfx;
      pfx.programId = r.u32();
      pfx.stepIndex = r.u32();
      pfx.stepTick = r.u32();
      pfx.colorLutPalette = r.u32();
      cp.savedCreaturePrintFx[slot] = pfx;
    }
  }
  if (version >= 15u) {
    const auto spCount = r.u32();
    need(spCount <= kMaxList, "mission savedBlastSparkles count exceeds limit");
    cp.savedBlastSparkles.reserve(spCount);
    for (std::uint32_t i = 0u; i < spCount; ++i) {
      CampaignMissionCheckpoint::SavedBlastSparkle sp;
      sp.cell.x = r.i32();
      sp.cell.y = r.i32();
      sp.cell.z = r.i32();
      sp.fine.x = r.i32();
      sp.fine.y = r.i32();
      sp.fine.z = r.i32();
      sp.delayTicks = r.u32();
      sp.startFrame = r.u32();
      cp.savedBlastSparkles.push_back(sp);
    }
  }
  if (version >= 16u) {
    cp.dualOwnerBrainSnapshot = r.blob();
    if (!cp.dualOwnerBrainSnapshot.empty()) {
      Pe32DualOwnerBrain validated;
      decodePe32DualOwnerBrain(cp.dualOwnerBrainSnapshot, validated);
    }
  }

  need(r.pos == bytes.size(), "unexpected trailing bytes in mission checkpoint");
  return cp;
}

CampaignMissionCheckpoint CampaignMissionSession::exportCheckpoint() const {
  CampaignMissionCheckpoint cp;
  cp.simulationState = session_.exportState();
  cp.runnerSnapshot = runner_.exportSnapshot();
  cp.doorsSnapshot = game::encodeDoorSystemState(doors_);
  cp.config = config_;
  cp.actors = actors_;
  cp.armyOwners = armyOwners_;
  cp.portals = portals_;
  cp.dialogues = dialogues_;
  cp.pendingInteractions = pendingInteractions_;
  cp.gainedItems = gainedItems_;
  cp.keyUsesRemaining = keyUsesRemaining_;
  cp.usedArtefacts = usedArtefacts_;
  cp.pickedUpArtefacts = pickedUpArtefacts_;
  cp.awardedIngredients = awardedIngredients_;
  cp.totalExperience = totalExperience_;
  cp.outcome = outcome_;
  cp.defeatReason = defeatReason_;
  cp.stats = stats_;
  cp.selectedActorLower = selectedActorLower_;
  cp.observedInterfaceCommands = observedInterfaceCommands_;
  cp.observedTutorialCommands = observedTutorialCommands_;
  cp.selectedTutorialSpell = selectedTutorialSpell_;
  cp.highlightedTutorialSpell = highlightedTutorialSpell_;
  cp.selectedCreatureType = selectedCreatureType_;
  cp.mapShroudGrid = savedFowShroudGrid_;
  cp.savedWorldCounter = savedWorldCounter_;
  cp.ownerMarkerColors = ownerMarkerColors_;
  cp.hasOwnerMarkerColors = hasOwnerMarkerColors_;
  cp.savedLightningSegments = savedLightningSegments_;
  cp.savedCreaturePrintFx = savedCreaturePrintFx_;
  if (hasCustomEventAreas_)
    cp.eventAreas = runner_.areas().allAreas();
  cp.savedBlastSparkles = savedBlastSparkles_;
  if (profile_.pe32DualOwnerBrain)
    cp.dualOwnerBrainSnapshot = encodePe32DualOwnerBrain(*profile_.pe32DualOwnerBrain);
  return cp;
}

game::Bytes CampaignMissionSession::exportCheckpointBytes() const {
  return encodeMissionCheckpoint(exportCheckpoint());
}

bool isMissionCheckpointFile(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  char magic[8]{};
  in.read(magic, 8);
  return in.gcount() == 8 && std::string_view(magic, 8) == "MNMMIS01";
}

game::CommitResult writeMissionCheckpointFile(const std::filesystem::path &path,
                                              const game::Bytes &bytes) {
  need(bytes.size() >= 8 && std::string_view(reinterpret_cast<const char *>(bytes.data()), 8) == "MNMMIS01",
       "mission checkpoint payload missing MNMMIS01 header");
  if (const auto parent = path.parent_path(); !parent.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
  }
  const auto tmp = path.parent_path() / (path.filename().string() + ".tmp");
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
      throw std::runtime_error("Failed to open mission checkpoint temp file for writing");
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out)
      throw std::runtime_error("Failed to write mission checkpoint payload");
  }
  std::error_code ec;
  std::filesystem::rename(tmp, path, ec);
  if (ec) {
    std::filesystem::remove(tmp, ec);
    throw std::runtime_error("Failed to commit mission checkpoint file");
  }
  game::CommitResult result;
  result.durable = true;
  return result;
}

game::Bytes readMissionCheckpointFile(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  need(bool(in), "failed to open mission checkpoint file");
  in.seekg(0, std::ios::end);
  const auto size = in.tellg();
  need(size >= 8 && size <= 32 * 1024 * 1024, "mission checkpoint file size out of range");
  in.seekg(0, std::ios::beg);
  game::Bytes bytes(static_cast<std::size_t>(size));
  in.read(reinterpret_cast<char *>(bytes.data()), size);
  need(bool(in), "failed to read mission checkpoint file");
  return bytes;
}

} // namespace mnm::encounter
