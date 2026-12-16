#pragma once
#include "battle_replay.hpp"
#include "campaign.hpp"
#include "snapshot.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::game {

enum class SaveFormatKind : std::uint8_t {
    unknown = 0,
    campaignState = 1,            // MNMCAMP\0 (standalone CampaignState v1..v6)
    campaignCheckpoint = 2,       // MNMNWLD\0 wrapping MNMCAMP\0 payload
    realmBattleSnapshot = 3,      // MNMNWLD\0 wrapping MNMBAT01 payload
    skirmishSnapshot = 4,         // MNMNWLD\0 wrapping MNMMAP01 payload
    wizardEncounterSnapshot = 5,  // MNMNWLD\0 wrapping MNMWIZ01 payload
    worldSnapshot = 6,            // MNMNWLD\0 plain native world snapshot
    missionCheckpoint = 7,        // MNMMIS01 mid-mission scripted campaign checkpoint
    battleReplay = 8,             // MNMREP01 CRC32-sealed deterministic battle replay
    doorCheckpoint = 9,           // MNMDR01\0 native door/gate state checkpoint
    legacyOriginalSave = 10,      // Unpacked 1998 SAV\0 v20 campaign save (import candidate)
};

std::string_view saveFormatName(SaveFormatKind format);
std::string_view saveFormatExtension(SaveFormatKind format);

struct SaveLibraryLimits {
    std::size_t maxFileBytes = 32u * 1024u * 1024u;
    std::size_t maxFilesPerScan = 2048u;
    std::size_t maxFilenameBytes = 255u;
    std::size_t maxMetadataStringBytes = 512u;
    Limits worldLimits{};
    CampaignLimits campaignLimits{};
    ReplayLimits replayLimits{};
};

struct SaveEntryMetadata {
    std::filesystem::path path;
    std::string filename;
    SaveFormatKind format = SaveFormatKind::unknown;
    std::uint32_t formatVersion = 0;
    bool valid = false;
    std::string errorDetail;
    std::uint64_t sizeBytes = 0;
    std::int64_t modifiedEpochSeconds = 0;
    std::uint64_t digestFnv1a64 = 0;
    bool isLegacyImportCandidate = false;

    // Domain-level summary fields populated when valid and applicable.
    std::string player;
    std::string rival;
    std::string realm;
    std::string region;
    std::uint32_t completedRegionCount = 0;
    std::int32_t difficulty = 0;
    std::int64_t experience = 0;
    std::uint64_t tick = 0;
    std::uint32_t playerCount = 0;
    std::uint32_t actorCount = 0;
    std::uint32_t outcome = 0;
    std::string scenarioId;
    std::string mode;
    std::string recordedUtc;
    std::uint32_t inputCount = 0;
    std::uint32_t checkpointCount = 0;
    std::uint32_t doorCount = 0;
};

enum class SaveSortOrder : std::uint8_t {
    modifiedDescending = 0,
    modifiedAscending = 1,
    filenameAscending = 2,
    filenameDescending = 3,
    formatThenModifiedDescending = 4,
};

struct SaveScanOptions {
    std::vector<SaveFormatKind> formatFilter;
    bool validOnly = false;
    bool includeUnknownFiles = true;
    bool includeHiddenFiles = false;
    SaveSortOrder sortOrder = SaveSortOrder::modifiedDescending;
};

struct SaveLibraryIndex {
    std::filesystem::path directory;
    std::vector<SaveEntryMetadata> entries;
    std::size_t scannedFileCount = 0;
    std::size_t skippedSymlinkCount = 0;
    std::size_t skippedHiddenOrNonRegularCount = 0;
    bool truncatedByFileLimit = false;
};

// Fast 64-bit FNV-1a content digest for deduplication and change tracking.
std::uint64_t fnv1a64(const Bytes& bytes);

// Header-only format sniff (returns worldSnapshot for MNMNWLD\0; use inspectSaveBytes
// for full deep validation and embedded-payload classification).
SaveFormatKind sniffSaveFormat(const Bytes& bytes);

// Validate and summarize an in-memory save, checkpoint, or replay buffer.
SaveEntryMetadata inspectSaveBytes(const Bytes& bytes,
                                   std::string_view filenameHint = {},
                                   const SaveLibraryLimits& limits = {});

// Read and inspect a single save file from disk without following symlinks.
SaveEntryMetadata inspectSaveFile(const std::filesystem::path& path,
                                  const SaveLibraryLimits& limits = {});

// Scan a single save directory (non-recursive), refusing symlinked roots and
// skipping symlinked entries safely, with filtering and deterministic sorting.
SaveLibraryIndex scanSaveDirectory(const std::filesystem::path& directory,
                                   const SaveScanOptions& options = {},
                                   const SaveLibraryLimits& limits = {});

// Strict single-component save filename validation (no '/', '\\', NUL, '.', '..',
// leading '.', or ASCII control characters).
bool isValidSaveFilename(std::string_view filename, std::size_t maxFilenameBytes = 255u);
void validateSaveFilename(std::string_view filename, std::size_t maxFilenameBytes = 255u);

// Safe atomic POSIX file operations refusing symlinks, path traversal, and
// unintended overwrites.
CommitResult atomicWriteSaveBytes(const std::filesystem::path& path,
                                  const Bytes& bytes,
                                  bool overwrite = false,
                                  const SaveLibraryLimits& limits = {});

CommitResult renameSaveEntry(const std::filesystem::path& directory,
                             std::string_view oldFilename,
                             std::string_view newFilename,
                             bool overwrite = false,
                             const SaveLibraryLimits& limits = {});

CommitResult deleteSaveEntry(const std::filesystem::path& directory,
                             std::string_view filename,
                             const SaveLibraryLimits& limits = {});

CommitResult exportSaveEntry(const std::filesystem::path& sourcePath,
                             const std::filesystem::path& destPath,
                             bool overwrite = false,
                             const SaveLibraryLimits& limits = {});

} // namespace mnm::game
