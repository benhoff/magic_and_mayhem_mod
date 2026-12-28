#include "pure_native_battle_replay.hpp"
#include "../../game/persistence/save_library.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace mnm::shell {
namespace {

constexpr std::array<std::uint8_t, 4> kCommandMagic{'R', 'C', 'M', 'D'};
constexpr std::size_t kMaxCommandMembers = 256u;

void appendU8(game::Bytes &out, std::uint8_t v) { out.push_back(v); }

void appendU32(game::Bytes &out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v & 0xffu));
  out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
  out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
  out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
}

void appendI32(game::Bytes &out, std::int32_t v) {
  appendU32(out, static_cast<std::uint32_t>(v));
}

void appendIdentity(game::Bytes &out, const scene::SceneIdentity &id) {
  appendU8(out, static_cast<std::uint8_t>(id.family));
  appendU32(out, id.slot);
  appendU32(out, id.generation);
}

void appendString(game::Bytes &out, const std::string &s) {
  if (s.size() > 512u)
    throw std::invalid_argument("Replay command string exceeds limit");
  appendU32(out, static_cast<std::uint32_t>(s.size()));
  out.insert(out.end(), s.begin(), s.end());
}

struct Reader {
  const game::Bytes &bytes;
  std::size_t pos = 0;

  std::uint8_t readU8() {
    if (pos >= bytes.size())
      throw std::invalid_argument("Truncated replay command payload");
    return bytes[pos++];
  }

  std::uint32_t readU32() {
    if (pos + 4u > bytes.size())
      throw std::invalid_argument("Truncated replay command uint32");
    const std::uint32_t v = static_cast<std::uint32_t>(bytes[pos]) |
                            (static_cast<std::uint32_t>(bytes[pos + 1]) << 8) |
                            (static_cast<std::uint32_t>(bytes[pos + 2]) << 16) |
                            (static_cast<std::uint32_t>(bytes[pos + 3]) << 24);
    pos += 4u;
    return v;
  }

  std::int32_t readI32() { return static_cast<std::int32_t>(readU32()); }

  scene::SceneIdentity readIdentity() {
    const std::uint8_t fam = readU8();
    if (fam > static_cast<std::uint8_t>(game::Family::mapLinked))
      throw std::invalid_argument("Invalid replay command actor family");
    scene::SceneIdentity id;
    id.family = static_cast<game::Family>(fam);
    id.slot = readU32();
    id.generation = readU32();
    return id;
  }

  std::string readString() {
    const std::uint32_t len = readU32();
    if (len > 512u || pos + len > bytes.size())
      throw std::invalid_argument("Invalid or truncated replay command string");
    std::string out(reinterpret_cast<const char *>(bytes.data() + pos), len);
    pos += len;
    return out;
  }
};

} // namespace

game::Bytes encodeReplayCommand(const BattleReplayCommand &cmd) {
  if (cmd.members.size() > kMaxCommandMembers)
    throw std::invalid_argument("Replay command member list exceeds limit");
  game::Bytes out;
  out.reserve(64);
  out.insert(out.end(), kCommandMagic.begin(), kCommandMagic.end());
  appendU8(out, kBattleReplayCommandVersion);
  appendU8(out, static_cast<std::uint8_t>(cmd.kind));

  switch (cmd.kind) {
  case BattleReplayCommandKind::castSpell:
    appendIdentity(out, cmd.wizard);
    appendU32(out, cmd.spellId);
    appendU8(out, cmd.target.has_value() ? 1u : 0u);
    if (cmd.target)
      appendIdentity(out, *cmd.target);
    break;
  case BattleReplayCommandKind::castAtCell:
    appendIdentity(out, cmd.wizard);
    appendU32(out, cmd.spellId);
    appendI32(out, cmd.cell.x);
    appendI32(out, cmd.cell.y);
    appendI32(out, cmd.cell.z);
    break;
  case BattleReplayCommandKind::moveGroup: {
    appendU32(out, static_cast<std::uint32_t>(cmd.members.size()));
    for (const auto &m : cmd.members)
      appendIdentity(out, m);
    appendI32(out, cmd.cell.x);
    appendI32(out, cmd.cell.y);
    appendI32(out, cmd.cell.z);
    appendU8(out, static_cast<std::uint8_t>(cmd.formation));
    std::uint8_t flags = 0;
    if (cmd.queued)
      flags |= 1u;
    if (cmd.patrol)
      flags |= 2u;
    appendU8(out, flags);
    break;
  }
  case BattleReplayCommandKind::targetGroup: {
    appendU32(out, static_cast<std::uint32_t>(cmd.members.size()));
    for (const auto &m : cmd.members)
      appendIdentity(out, m);
    if (!cmd.target)
      throw std::invalid_argument("targetGroup replay command missing target");
    appendIdentity(out, *cmd.target);
    std::uint8_t flags = 0;
    if (cmd.queued)
      flags |= 1u;
    if (cmd.guard)
      flags |= 2u;
    appendU8(out, flags);
    break;
  }
  case BattleReplayCommandKind::stopGroup:
    appendU32(out, static_cast<std::uint32_t>(cmd.members.size()));
    for (const auto &m : cmd.members)
      appendIdentity(out, m);
    break;
  case BattleReplayCommandKind::ackDialogue:
    appendU32(out, cmd.dialogueEventId);
    if (cmd.skipDialogueChain)
      appendU8(out, 1u);
    break;
  case BattleReplayCommandKind::missionInterface: {
    std::uint8_t flags = 0u;
    if (cmd.updateSelection)
      flags |= 1u;
    if (cmd.selectedCreatureType.has_value())
      flags |= 2u;
    if (cmd.tutorialSpellId.has_value())
      flags |= 4u;
    appendU8(out, flags);
    if (cmd.updateSelection)
      appendString(out, cmd.selectedActorName);
    if (cmd.selectedCreatureType)
      appendI32(out, *cmd.selectedCreatureType);
    if (cmd.tutorialSpellId)
      appendI32(out, *cmd.tutorialSpellId);
    appendString(out, cmd.interfaceCommand);
    break;
  }
  case BattleReplayCommandKind::activateArtifact:
    appendIdentity(out, cmd.wizard);
    appendU32(out, cmd.spellId);
    break;
  case BattleReplayCommandKind::interactDoor: {
    appendU32(out, static_cast<std::uint32_t>(cmd.members.size()));
    for (const auto &m : cmd.members)
      appendIdentity(out, m);
    appendU32(out, cmd.doorId);
    appendU8(out, static_cast<std::uint8_t>(cmd.formation));
    appendU8(out, cmd.queued ? 1u : 0u);
    break;
  }
  case BattleReplayCommandKind::attackWorldObject: {
    appendU32(out, static_cast<std::uint32_t>(cmd.members.size()));
    for (const auto &m : cmd.members)
      appendIdentity(out, m);
    appendU32(out, cmd.worldObjectId);
    appendU8(out, static_cast<std::uint8_t>(cmd.formation));
    appendU8(out, cmd.queued ? 1u : 0u);
    break;
  }
  case BattleReplayCommandKind::setWizardAiControl:
    appendU8(out, cmd.aiOwner);
    appendU8(out, cmd.aiControlled ? 1u : 0u);
    break;
  default:
    throw std::invalid_argument("Unknown replay command kind");
  }
  return out;
}

BattleReplayCommand decodeReplayCommand(const game::Bytes &bytes) {
  if (bytes.size() < 6u)
    throw std::invalid_argument("Replay command payload too short");
  if (!std::equal(kCommandMagic.begin(), kCommandMagic.end(), bytes.begin()))
    throw std::invalid_argument("Invalid replay command magic");
  Reader r{bytes, 4u};
  const std::uint8_t ver = r.readU8();
  if (ver != kBattleReplayCommandVersion)
    throw std::invalid_argument("Unsupported replay command version");
  const std::uint8_t rawKind = r.readU8();
  if (rawKind < static_cast<std::uint8_t>(BattleReplayCommandKind::castSpell) ||
      rawKind > static_cast<std::uint8_t>(BattleReplayCommandKind::setWizardAiControl)) {
    throw std::invalid_argument("Invalid replay command kind");
  }

  BattleReplayCommand cmd;
  cmd.kind = static_cast<BattleReplayCommandKind>(rawKind);
  switch (cmd.kind) {
  case BattleReplayCommandKind::castSpell:
    cmd.wizard = r.readIdentity();
    cmd.spellId = r.readU32();
    if (const std::uint8_t hasTarget = r.readU8(); hasTarget == 1u)
      cmd.target = r.readIdentity();
    else if (hasTarget != 0u)
      throw std::invalid_argument("Invalid castSpell target flag");
    break;
  case BattleReplayCommandKind::castAtCell:
    cmd.wizard = r.readIdentity();
    cmd.spellId = r.readU32();
    cmd.cell.x = r.readI32();
    cmd.cell.y = r.readI32();
    cmd.cell.z = r.readI32();
    break;
  case BattleReplayCommandKind::moveGroup: {
    const std::uint32_t count = r.readU32();
    if (count > kMaxCommandMembers)
      throw std::invalid_argument("moveGroup member count exceeds limit");
    cmd.members.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
      cmd.members.push_back(r.readIdentity());
    cmd.cell.x = r.readI32();
    cmd.cell.y = r.readI32();
    cmd.cell.z = r.readI32();
    const std::uint8_t rawForm = r.readU8();
    if (rawForm > static_cast<std::uint8_t>(encounter::Formation::column))
      throw std::invalid_argument("Invalid replay formation enum");
    cmd.formation = static_cast<encounter::Formation>(rawForm);
    const std::uint8_t flags = r.readU8();
    if ((flags & ~3u) != 0u)
      throw std::invalid_argument("Unknown moveGroup flags");
    cmd.queued = (flags & 1u) != 0u;
    cmd.patrol = (flags & 2u) != 0u;
    break;
  }
  case BattleReplayCommandKind::targetGroup: {
    const std::uint32_t count = r.readU32();
    if (count > kMaxCommandMembers)
      throw std::invalid_argument("targetGroup member count exceeds limit");
    cmd.members.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
      cmd.members.push_back(r.readIdentity());
    cmd.target = r.readIdentity();
    const std::uint8_t flags = r.readU8();
    if ((flags & ~3u) != 0u)
      throw std::invalid_argument("Unknown targetGroup flags");
    cmd.queued = (flags & 1u) != 0u;
    cmd.guard = (flags & 2u) != 0u;
    break;
  }
  case BattleReplayCommandKind::stopGroup: {
    const std::uint32_t count = r.readU32();
    if (count > kMaxCommandMembers)
      throw std::invalid_argument("stopGroup member count exceeds limit");
    cmd.members.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
      cmd.members.push_back(r.readIdentity());
    break;
  }
  case BattleReplayCommandKind::ackDialogue:
    cmd.dialogueEventId = r.readU32();
    if (r.pos < bytes.size()) {
      const std::uint8_t skip = r.readU8();
      if (skip != 1u)
        throw std::invalid_argument("Invalid ackDialogue skip flag");
      cmd.skipDialogueChain = true;
    }
    break;
  case BattleReplayCommandKind::missionInterface: {
    const std::uint8_t flags = r.readU8();
    if ((flags & ~7u) != 0u)
      throw std::invalid_argument("Unknown missionInterface flags");
    cmd.updateSelection = (flags & 1u) != 0u;
    if (cmd.updateSelection)
      cmd.selectedActorName = r.readString();
    if (flags & 2u)
      cmd.selectedCreatureType = r.readI32();
    if (flags & 4u)
      cmd.tutorialSpellId = r.readI32();
    cmd.interfaceCommand = r.readString();
    break;
  }
  case BattleReplayCommandKind::activateArtifact:
    cmd.wizard = r.readIdentity();
    cmd.spellId = r.readU32();
    break;
  case BattleReplayCommandKind::interactDoor: {
    const std::uint32_t count = r.readU32();
    if (count > kMaxCommandMembers)
      throw std::invalid_argument("interactDoor member count exceeds limit");
    cmd.members.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
      cmd.members.push_back(r.readIdentity());
    cmd.doorId = r.readU32();
    const std::uint8_t rawForm = r.readU8();
    if (rawForm > static_cast<std::uint8_t>(encounter::Formation::column))
      throw std::invalid_argument("Invalid replay formation enum");
    cmd.formation = static_cast<encounter::Formation>(rawForm);
    const std::uint8_t flags = r.readU8();
    if ((flags & ~1u) != 0u)
      throw std::invalid_argument("Unknown interactDoor flags");
    cmd.queued = (flags & 1u) != 0u;
    break;
  }
  case BattleReplayCommandKind::attackWorldObject: {
    const std::uint32_t count = r.readU32();
    if (count > kMaxCommandMembers)
      throw std::invalid_argument("attackWorldObject member count exceeds limit");
    cmd.members.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
      cmd.members.push_back(r.readIdentity());
    cmd.worldObjectId = r.readU32();
    const std::uint8_t rawForm = r.readU8();
    if (rawForm > static_cast<std::uint8_t>(encounter::Formation::column))
      throw std::invalid_argument("Invalid replay formation enum");
    cmd.formation = static_cast<encounter::Formation>(rawForm);
    const std::uint8_t flags = r.readU8();
    if ((flags & ~1u) != 0u)
      throw std::invalid_argument("Unknown attackWorldObject flags");
    cmd.queued = (flags & 1u) != 0u;
    break;
  }
  case BattleReplayCommandKind::setWizardAiControl: {
    cmd.aiOwner = r.readU8();
    if (cmd.aiOwner >= 8u)
      throw std::invalid_argument("Invalid setWizardAiControl owner index");
    const std::uint8_t flag = r.readU8();
    if (flag > 1u)
      throw std::invalid_argument("Invalid setWizardAiControl flag");
    cmd.aiControlled = (flag == 1u);
    break;
  }
  }
  if (r.pos != bytes.size())
    throw std::invalid_argument("Trailing bytes in replay command payload");
  return cmd;
}

bool applyReplayCommand(scene::EncounterScene &scene, const BattleReplayCommand &cmd) {
  try {
    switch (cmd.kind) {
    case BattleReplayCommandKind::castSpell:
      scene.castForWizard(cmd.wizard, cmd.spellId, cmd.target);
      return true;
    case BattleReplayCommandKind::castAtCell:
      scene.castAtCellForWizard(cmd.wizard, cmd.spellId, cmd.cell);
      return true;
    case BattleReplayCommandKind::moveGroup: {
      const auto dir = cmd.patrol ? encounter::Directive::patrol : encounter::Directive::automatic;
      return scene
          .requestGroupAtCell(cmd.members, cmd.cell, cmd.formation, dir, cmd.queued,
                              /*exactCell=*/true)
          .has_value();
    }
    case BattleReplayCommandKind::targetGroup:
      if (!cmd.target)
        return false;
      return scene.requestGroupTarget(cmd.members, *cmd.target, cmd.queued, cmd.guard);
    case BattleReplayCommandKind::stopGroup: {
      if (!cmd.members.empty()) {
        const auto &creatures = scene.committed().world.creatures;
        const unsigned firstSlot = cmd.members.front().slot;
        if (firstSlot < creatures.size()) {
          return scene.stopGroupForOwner(cmd.members, creatures[firstSlot].ai.owner);
        }
      }
      return scene.stopGroup(cmd.members);
    }
    case BattleReplayCommandKind::ackDialogue:
      return scene.acknowledgeMissionDialogueAndChain(cmd.dialogueEventId, cmd.skipDialogueChain)
          .has_value();
    case BattleReplayCommandKind::missionInterface: {
      auto *ms = scene.missionSession();
      if (!ms)
        return false;
      if (cmd.updateSelection) {
        ms->setSelectedActor(cmd.selectedActorName);
        ms->setSelectedCreatureType(cmd.selectedCreatureType);
      } else if (cmd.selectedCreatureType.has_value()) {
        ms->setSelectedCreatureType(cmd.selectedCreatureType);
      }
      if (cmd.tutorialSpellId.has_value())
        ms->setSelectedTutorialSpell(*cmd.tutorialSpellId);
      if (!cmd.interfaceCommand.empty()) {
        ms->recordTutorialCommand(cmd.interfaceCommand);
        (void)ms->dispatchInterfaceCommand(cmd.interfaceCommand, cmd.tutorialSpellId,
                                           ms->selectedCreatureType());
      }
      return true;
    }
    case BattleReplayCommandKind::activateArtifact:
      return scene.activateInventoryArtifactForWizard(cmd.wizard, cmd.spellId);
    case BattleReplayCommandKind::interactDoor:
      return scene
          .requestGroupInteractDoor(cmd.members, cmd.doorId, cmd.formation, cmd.queued)
          .has_value();
    case BattleReplayCommandKind::attackWorldObject:
      return scene
          .requestGroupAttackWorldObject(cmd.members, cmd.worldObjectId, cmd.formation, cmd.queued)
          .has_value();
    case BattleReplayCommandKind::setWizardAiControl:
      return scene.setWizardAiControlled(cmd.aiOwner, cmd.aiControlled);
    }
  } catch (const std::invalid_argument &) {
    return false;
  }
  return false;
}

bool isMissionReplay(const game::BattleReplay &replay) {
  if (replay.header.mode == "mission")
    return true;
  const auto &snap = replay.header.initialSnapshot;
  return snap.size() >= 8u && std::memcmp(snap.data(), "MNMMIS01", 8) == 0;
}

std::string currentReplayUtcTimestamp() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
  gmtime_r(&t, &utc);
  std::ostringstream oss;
  oss << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
  return oss.str();
}

std::pair<game::Bytes, std::uint64_t> captureReplaySnapshotAndHash(const scene::EncounterScene &scene) {
  game::Bytes snap = scene.encodeReplaySnapshot();
  const std::uint64_t hash = game::computeReplayDigest(snap);
  return {std::move(snap), hash};
}

} // namespace mnm::shell

std::vector<SavedReplaySummary> scanSavedBattleReplays(const std::filesystem::path &replaysDir) {
  std::vector<SavedReplaySummary> out;
  std::error_code ec;
  if (!std::filesystem::exists(replaysDir, ec) || !std::filesystem::is_directory(replaysDir, ec))
    return out;

  mnm::game::SaveScanOptions scanOpts;
  scanOpts.formatFilter = {mnm::game::SaveFormatKind::battleReplay};
  scanOpts.validOnly = true;
  scanOpts.includeUnknownFiles = false;
  scanOpts.sortOrder = mnm::game::SaveSortOrder::modifiedDescending;

  mnm::game::SaveLibraryIndex index;
  try {
    index = mnm::game::scanSaveDirectory(replaysDir, scanOpts);
  } catch (const std::exception &) {
    return out;
  }

  for (const auto &entry : index.entries) {
    if (!entry.valid || entry.format != mnm::game::SaveFormatKind::battleReplay)
      continue;
    SavedReplaySummary s;
    s.path = entry.path;
    s.filename = entry.filename;
    s.scenarioId = entry.scenarioId;
    s.mode = entry.mode;
    s.playerCount = static_cast<std::uint8_t>(std::clamp<std::uint32_t>(entry.playerCount, 1u, 8u));
    s.finalTick = static_cast<std::uint32_t>(entry.tick);
    s.inputCount = entry.inputCount;
    s.checkpointCount = entry.checkpointCount;
    s.outcome = entry.outcome;
    s.recordedUtc = entry.recordedUtc;
    try {
      const auto replay = mnm::game::loadBattleReplay(entry.path);
      s.seed = replay.header.seed;
      s.tickRateHz = replay.header.tickRateHz;
      if (const auto pit = replay.header.metadata.find("players");
          pit != replay.header.metadata.end()) {
        s.playersSummary = pit->second;
      }
      std::error_code szEc;
      const auto sz = std::filesystem::file_size(entry.path, szEc);
      if (!szEc)
        s.fileSizeBytes = static_cast<std::uint64_t>(sz);
    } catch (const std::exception &) {
      continue;
    }
    out.push_back(std::move(s));
  }
  std::sort(out.begin(), out.end(), [](const SavedReplaySummary &a, const SavedReplaySummary &b) {
    if (a.recordedUtc != b.recordedUtc)
      return a.recordedUtc > b.recordedUtc;
    return a.filename > b.filename;
  });
  return out;
}

namespace mnm::shell {

void BattleReplayController::reset() {
  mode_ = Mode::inactive;
  recorder_ = game::BattleReplayRecorder{};
  lastRecordedCheckpointTick_ = 0;
  recordedSnapshotBytes_ = 0;
  recordingAutoSaved_ = false;
  player_.reset();
  sourcePath_.clear();
  playbackTick_ = 0;
  verifiedCheckpoints_ = 0;
  finalHashVerified_ = false;
  lastDesync_.reset();
}

void BattleReplayController::beginRecording(const scene::EncounterScene &scene,
                                            std::string scenarioId,
                                            std::string modeName,
                                            std::uint32_t seed,
                                            std::uint8_t playerCount,
                                            std::map<std::string, std::string> metadata) {
  reset();
  auto [snap0, hash0] = captureReplaySnapshotAndHash(scene);
  (void)hash0;

  game::ReplayHeader hdr;
  hdr.scenarioId = scenarioId.empty() ? std::string("Celtic/Plains") : std::move(scenarioId);
  hdr.mode = modeName.empty() ? std::string("realm") : std::move(modeName);
  hdr.seed = seed;
  hdr.playerCount = std::clamp<std::uint8_t>(playerCount, 1u, 8u);
  hdr.tickRateHz = 20u;
  hdr.recordedUtc = currentReplayUtcTimestamp();
  hdr.initialSnapshot = std::move(snap0);
  recordedSnapshotBytes_ = hdr.initialSnapshot.size();
  hdr.metadata = std::move(metadata);
  hdr.metadata["cmd_format"] = "RCMD1";

  recorder_.begin(std::move(hdr));
  lastRecordedCheckpointTick_ = scene.tick();
  mode_ = Mode::recording;
}

void BattleReplayController::recordCommand(std::uint32_t tick,
                                           const BattleReplayCommand &cmd,
                                           std::uint8_t playerSlot) {
  if (mode_ != Mode::recording || !recorder_.recording())
    return;
  recorder_.recordInput(tick, playerSlot, encodeReplayCommand(cmd));
}

void BattleReplayController::onRecordedTickAdvanced(const scene::EncounterScene &scene) {
  if (mode_ != Mode::recording || !recorder_.recording())
    return;
  const std::uint32_t tick = scene.tick();
  if (tick <= lastRecordedCheckpointTick_)
    return;
  if ((tick - lastRecordedCheckpointTick_) < keyframeIntervalTicks_)
    return;
  auto [snap, hash] = captureReplaySnapshotAndHash(scene);
  // Enforce ReplayLimits byte budget so long campaign battles degrade gracefully
  // from full keyframe snapshots to hash-only verification checkpoints instead of
  // failing saveRecordingTo() with "Encoded replay exceeds maxTotalBytes".
  const game::ReplayLimits limits{};
  constexpr std::size_t kInputAndHeaderReserve = 4u * 1024u * 1024u;
  const std::size_t snapshotBudget =
      limits.maxTotalBytes > kInputAndHeaderReserve
          ? (limits.maxTotalBytes - kInputAndHeaderReserve)
          : (limits.maxTotalBytes / 2u);
  if (snap.size() <= limits.maxSnapshotBytes &&
      recordedSnapshotBytes_ <= snapshotBudget &&
      snap.size() <= snapshotBudget - recordedSnapshotBytes_) {
    recordedSnapshotBytes_ += snap.size();
    recorder_.recordCheckpoint(tick, hash, std::move(snap));
  } else {
    recorder_.recordCheckpoint(tick, hash, {});
  }
  lastRecordedCheckpointTick_ = tick;
}

game::BattleReplay BattleReplayController::buildRecordingSnapshot(
    const scene::EncounterScene &scene, game::ReplayOutcome outcome) const {
  if (mode_ != Mode::recording || !recorder_.recording())
    throw std::runtime_error("No active battle recording");
  auto copy = recorder_;
  auto [snap, hash] = captureReplaySnapshotAndHash(scene);
  (void)snap;
  return copy.finish(scene.tick(), hash, outcome);
}

game::CommitResult BattleReplayController::saveRecordingTo(const std::filesystem::path &path,
                                                           const scene::EncounterScene &scene,
                                                           game::ReplayOutcome outcome,
                                                           bool overwrite) const {
  const auto replay = buildRecordingSnapshot(scene, outcome);
  return game::saveBattleReplay(path, replay, overwrite);
}

void BattleReplayController::loadPlaybackFile(const std::filesystem::path &path) {
  auto loaded = game::loadBattleReplay(path);
  setPlayback(std::move(loaded), path);
}

void BattleReplayController::setPlayback(game::BattleReplay replay,
                                         std::filesystem::path sourcePath) {
  reset();
  if (replay.header.initialSnapshot.empty())
    throw std::invalid_argument("Battle replay is missing its tick-0 initialSnapshot");
  player_ = std::make_unique<game::BattleReplayPlayer>(std::move(replay));
  sourcePath_ = std::move(sourcePath);
  playbackTick_ = 0;
  mode_ = Mode::playback;
}

std::size_t BattleReplayController::applyScheduledInputs(scene::EncounterScene &scene,
                                                         std::uint32_t tick) {
  if (mode_ != Mode::playback || !player_)
    return 0;
  const auto frames = player_->inputsForTick(tick);
  std::size_t applied = 0;
  for (const auto &frame : frames) {
    const auto cmd = decodeReplayCommand(frame.commandBytes);
    if (applyReplayCommand(scene, cmd))
      ++applied;
  }
  return applied;
}

void BattleReplayController::verifyPlaybackState(const scene::EncounterScene &scene) {
  if (mode_ != Mode::playback || !player_)
    return;
  const std::uint32_t tick = scene.tick();
  playbackTick_ = tick;
  const bool hasCk = player_->checkpointAt(tick).has_value();
  const bool isFinal = (tick == player_->footer().finalTick);
  if (!hasCk && !isFinal)
    return;
  auto [snap, hash] = captureReplaySnapshotAndHash(scene);
  (void)snap;
  if (const auto desync = player_->verifyStateHash(tick, hash)) {
    lastDesync_ = *desync;
  } else {
    if (hasCk)
      ++verifiedCheckpoints_;
    if (isFinal)
      finalHashVerified_ = true;
  }
}

void BattleReplayController::completeAndVerifyPlaybackTick(scene::EncounterScene &scene) {
  if (mode_ != Mode::playback || !player_)
    return;
  const std::uint32_t tick = scene.tick();
  playbackTick_ = tick;
  const auto ck = player_->checkpointAt(tick);
  const bool isFinal = (tick == player_->footer().finalTick);

  if (ck.has_value()) {
    auto [snap, hash] = captureReplaySnapshotAndHash(scene);
    (void)snap;
    if (ck->stateHash != hash) {
      lastDesync_ = game::ReplayDesync{tick, ck->stateHash, hash, false};
      return;
    }
    ++verifiedCheckpoints_;
  }

  if (isFinal) {
    // Commands issued while paused at finalTick (before Save Replay) were already
    // applied when finalStateHash was computed during recording.
    (void)applyScheduledInputs(scene, tick);
    auto [snap, hash] = captureReplaySnapshotAndHash(scene);
    (void)snap;
    if (player_->footer().finalStateHash != hash) {
      lastDesync_ = game::ReplayDesync{tick, player_->footer().finalStateHash, hash, true};
    } else {
      finalHashVerified_ = true;
    }
  }
}

std::unique_ptr<scene::EncounterScene> BattleReplayController::seekToTick(
    std::uint32_t targetTick,
    scene::EncounterScene *currentScene,
    const RestoreSceneFn &restoreScene) {
  if (mode_ != Mode::playback || !player_)
    throw std::runtime_error("BattleReplayController is not in playback mode");
  const std::uint32_t clamped = std::min(targetTick, player_->footer().finalTick);
  const auto plan = player_->planSeek(clamped);

  std::unique_ptr<scene::EncounterScene> restored;
  scene::EncounterScene *active = currentScene;

  const bool canAdvanceInPlace =
      currentScene != nullptr && currentScene->tick() <= clamped &&
      (!plan.useKeyframeCheckpoint || plan.startTick <= currentScene->tick());

  if (!canAdvanceInPlace) {
    const game::Bytes &snap =
        plan.useKeyframeCheckpoint
            ? player_->replay().checkpoints.at(plan.checkpointIndex).worldSnapshot
            : player_->header().initialSnapshot;
    restored = restoreScene(snap);
    active = restored.get();
    lastDesync_.reset();
    finalHashVerified_ = false;
    verifiedCheckpoints_ = 0;
    playbackTick_ = active->tick();
    completeAndVerifyPlaybackTick(*active);
  }

  while (active && active->tick() < clamped) {
    applyScheduledInputs(*active, active->tick());
    active->step();
    completeAndVerifyPlaybackTick(*active);
  }
  if (active)
    playbackTick_ = active->tick();
  return restored;
}

} // namespace mnm::shell
