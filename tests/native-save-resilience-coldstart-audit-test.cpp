#include "pure_native_campaign.hpp"
#include "pure_native_campaign_state.hpp"
#include "pure_native_music_host.hpp"
#include "../../game/persistence/battle_replay.hpp"
#include "../../game/persistence/campaign.hpp"
#include "../../game/persistence/save_library.hpp"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace game = mnm::game;
namespace shell = mnm::shell;

void require(bool ok, const std::string &msg) {
  if (!ok)
    throw std::runtime_error("RESILIENCE AUDIT FAILED: " + msg);
}

struct Rng {
  std::uint64_t state = 0x9e3779b97f4a7c15ull;
  explicit Rng(std::uint64_t seed) : state(seed ? seed : 1ull) {}
  std::uint64_t next64() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  std::size_t range(std::size_t n) { return n ? static_cast<std::size_t>(next64() % n) : 0u; }
};

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(fs::path p) : dir(std::move(p)) {
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    // Restore write permissions recursively before cleanup so chmod 0555 dirs remove cleanly.
    if (fs::exists(dir, ec)) {
      fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ec);
      for (auto it = fs::recursive_directory_iterator(
               dir, fs::directory_options::skip_permission_denied, ec);
           it != fs::recursive_directory_iterator(); it.increment(ec)) {
        fs::permissions(it->path(), fs::perms::owner_all, fs::perm_options::add, ec);
      }
      fs::remove_all(dir, ec);
    }
  }
};

void writeRawBytes(const fs::path &p, const std::vector<std::uint8_t> &bytes) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  require(bool(out), "cannot write fixture: " + p.string());
  if (!bytes.empty()) {
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
  }
  require(bool(out), "short write on fixture: " + p.string());
}

void writeText(const fs::path &p, const std::string &s) {
  std::vector<std::uint8_t> b(s.begin(), s.end());
  writeRawBytes(p, b);
}

// ============================================================================
// Arm 1: Hostile & Corrupt Save Directory Storm + Symlink/FIFO/Filename Collision
// ============================================================================
void arm1HostileSaveDirectoryAudit(const fs::path &assetsRoot, const fs::path &scratchRoot) {
  const auto t0 = std::chrono::steady_clock::now();
  const auto regions = shell::discoverCampaignRegions(assetsRoot);

  // Use spaces, parentheses, and non-ASCII UTF-8 in the save directory path!
  const fs::path saveDir = scratchRoot / "My Save Dir (1998) — Café";
  fs::create_directories(saveDir / "autosaves");
  fs::create_directories(saveDir / "checkpoints");
  fs::create_directories(saveDir / "replays");

  // 1A. Create one legitimate campaign save ("my_save__1_") + autosaves + valid replay.
  auto goodState = shell::createNewPureNativeCampaign(regions);
  goodState.wizardName = QStringLiteral("Cornelius Valid");
  goodState.experiencePoints = 420;
  QString savedId, err;
  require(shell::savePureNativeCampaign(saveDir, QStringLiteral("my_save__1_"), goodState, &savedId,
                                        &err) &&
              savedId == QStringLiteral("my_save__1_"),
          "save legitimate campaign failed: " + err.toStdString());
  for (int i = 0; i < 4; ++i) {
    goodState.experiencePoints = 100 + i * 50;
    require(shell::autosavePureNativeCampaign(saveDir, goodState, 3u, &savedId, &err),
            "autosave rotation failed: " + err.toStdString());
  }
  require(fs::is_regular_file(saveDir / "autosaves" / "autosave-1.json") &&
              fs::is_regular_file(saveDir / "autosaves" / "autosave-3.json"),
          "autosave rotation 1..3 present");

  // 1B. Plant hostile/corrupt/adversarial files across every subdirectory!
  // Bug 3 collision trap: "my save (1).json" sanitizes to "my_save__1_"!
  writeText(saveDir / "my save (1).json", "{CORRUPT GARBAGE NOT JSON!!!");
  writeRawBytes(saveDir / "empty.json", {});
  writeText(saveDir / "non_object.json", "[1, 2, 3]");
  writeText(saveDir / "wrong_schema.json", R"({"schema": 999, "wizard_name": "Future"})");
  writeRawBytes(saveDir / "nul_garbage.json", {0x00, 0xff, 0xfe, 0x01, 0x7b, 0x00, 0x7d});
  writeText(saveDir / "truncated.sav", "SAV\0\x14\0\0\0short");
  writeText(saveDir / "bad_sidecar.mnmc", "MNMCAMP\0bad_bytes");
  writeText(saveDir / "checkpoints" / "corrupt_cp.mnm", "MNMMIS01\x0b\0\0\0truncated");
  writeText(saveDir / "replays" / "corrupt_rep.mnr", "MNMREP01\x01\0\0\0truncated");
  writeRawBytes(saveDir / "random_junk.bin", {0xde, 0xad, 0xbe, 0xef});

  // Oversized 3 MiB JSON file (> 2 MiB campaign JSON cap)
  {
    std::string huge = R"({"schema":1,"wizard_name":")";
    huge.append(3u * 1024u * 1024u, 'A');
    huge += "\"}";
    writeText(saveDir / "oversized_3mb.json", huge);
  }

  // Bug 5 test: valid JSON with hostile negative/zero/huge stats and 5000-char wizard_name!
  {
    QJsonObject hostileObj;
    hostileObj[QStringLiteral("schema")] = shell::PureNativeCampaignState::kSchemaVersion;
    hostileObj[QStringLiteral("campaign_id")] = QString(500, QLatin1Char('X'));
    hostileObj[QStringLiteral("wizard_name")] = QString(5000, QLatin1Char('Z'));
    hostileObj[QStringLiteral("active_realm")] = 999;
    hostileObj[QStringLiteral("default_difficulty")] = -42;
    hostileObj[QStringLiteral("experience_points")] = -5000;
    hostileObj[QStringLiteral("stats")] = QJsonArray{-999999, 0, -50, -10, 99999, -1};
    const QByteArray payload = QJsonDocument(hostileObj).toJson();
    writeRawBytes(saveDir / "hostile_stats.json",
                  std::vector<std::uint8_t>(payload.begin(), payload.end()));
  }

  // Symlink traps (valid target + dangling target) + FIFO (named pipe) trap!
  std::error_code ec;
  fs::create_symlink(saveDir / "my_save__1_.json", saveDir / "symlink_valid.json", ec);
  fs::create_symlink(saveDir / "does_not_exist.json", saveDir / "symlink_dangling.json", ec);
  fs::create_symlink(saveDir / "truncated.sav", saveDir / "symlink_legacy.sav", ec);
  const fs::path fifoPath = saveDir / "fifo_trap.json";
  require(::mkfifo(fifoPath.c_str(), 0600) == 0, "mkfifo failed for FIFO trap");

  // 1C. Verify loadPureNativeCampaignFile rejects symlinks, FIFOs, oversized, corrupt files!
  require(!shell::loadPureNativeCampaignFile(saveDir / "symlink_valid.json", &err).has_value(),
          "loadPureNativeCampaignFile must reject symlink");
  require(!shell::loadPureNativeCampaignFile(saveDir / "symlink_dangling.json", &err).has_value(),
          "loadPureNativeCampaignFile must reject dangling symlink");
  require(!shell::loadPureNativeCampaignFile(fifoPath, &err).has_value(),
          "loadPureNativeCampaignFile must reject FIFO without blocking");
  require(!shell::loadPureNativeCampaignFile(saveDir / "oversized_3mb.json", &err).has_value(),
          "loadPureNativeCampaignFile must reject >2MiB JSON");
  require(!shell::loadPureNativeCampaignFile(saveDir / "my save (1).json", &err).has_value(),
          "loadPureNativeCampaignFile must reject corrupt spaced JSON");

  // Verify Bug 4 fix: importOriginalCampaignSaveFile rejects symlinked .sav!
  const auto symImport = shell::importOriginalCampaignSaveFile(saveDir / "symlink_legacy.sav",
                                                               regions, true);
  require(symImport.status == shell::OriginalSaveImportStatus::Error &&
              symImport.error.contains(QStringLiteral("symlink"), Qt::CaseInsensitive),
          "importOriginalCampaignSaveFile must reject symlinked .sav");

  // Verify Bug 5 fix: hostile_stats.json loads safely with all stats clamped into legal bounds!
  const auto clamped = shell::loadPureNativeCampaignFile(saveDir / "hostile_stats.json", &err);
  require(clamped.has_value(), "hostile_stats.json must load cleanly: " + err.toStdString());
  require(clamped->stats[0] >= 1 && clamped->stats[0] <= 1000, "maxMana clamped");
  require(clamped->stats[1] >= 1 && clamped->stats[1] <= 10000, "maxHealth clamped");
  require(clamped->stats[2] >= 1 && clamped->stats[2] <= 40, "controlLimit clamped");
  require(clamped->stats[3] >= 0 && clamped->stats[3] <= 21 && clamped->stats[4] >= 0 &&
              clamped->stats[4] <= 21 && clamped->stats[5] >= 0 && clamped->stats[5] <= 21,
          "talisman counts clamped");
  require(clamped->wizardName.size() <= 128 && clamped->campaignId.size() <= 128,
          "wizardName & campaignId lengths clamped");
  require(clamped->activeRealm >= 0 && clamped->activeRealm <= 2 &&
              clamped->defaultDifficulty >= 0 && clamped->defaultDifficulty <= 3 &&
              clamped->experiencePoints >= 0,
          "realm/difficulty/XP clamped");

  // 1D. Scan the entire hostile directory via listPureNativeCampaignSaves, scanSavedBattleReplays,
  //     and scanUnifiedSaveLibrary — MUST NOT crash, hang, follow symlinks, or alias filenames!
  const auto simpleList = shell::listPureNativeCampaignSaves(saveDir);
  for (const auto &entry : simpleList) {
    require(entry.fileName != QStringLiteral("symlink_valid.json") &&
                entry.fileName != QStringLiteral("fifo_trap.json") &&
                entry.fileName != QStringLiteral("my save (1).json"),
            "listPureNativeCampaignSaves must skip symlinks, FIFOs, and corrupt saves");
  }
  const auto replayList = scanSavedBattleReplays(saveDir / "replays");
  require(replayList.empty(), "corrupt replay must not appear in scanSavedBattleReplays");

  const auto libReport = shell::scanUnifiedSaveLibrary(saveDir);
  require(libReport.skippedSymlinks >= 3u,
          "scanUnifiedSaveLibrary must report skipped symlinks (got " +
              std::to_string(libReport.skippedSymlinks) + ")");
  bool sawCorruptSpaced = false;
  bool sawValidUnderscored = false;
  for (const auto &item : libReport.items) {
    if (item.filename == "my save (1).json") {
      require(!item.valid && item.category == shell::SaveLibraryCategory::Invalid,
              "Bug 3 regression: 'my save (1).json' MUST be Invalid (not aliased to my_save__1_.json!)");
      sawCorruptSpaced = true;
    }
    if (item.filename == "my_save__1_.json") {
      require(item.valid && item.category == shell::SaveLibraryCategory::Campaigns,
              "legitimate 'my_save__1_.json' must be Valid");
      sawValidUnderscored = true;
    }
  }
  require(sawCorruptSpaced && sawValidUnderscored,
          "both 'my save (1).json' (Invalid) and 'my_save__1_.json' (Valid) must appear");

  // 1E. Verify PureNativeCampaignWindow Save Library deletes ONLY 'my save (1).json'
  //     and preserves 'my_save__1_.json' intact (Bug 3 deletion collision test!),
  //     and watchReplay/resumeCheckpoint reject corrupt files fail-closed!
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.smokeTest = true;
  opts.enableCutscenes = false;
  PureNativeCampaignWindow window(opts);
  require(window.loadAssets(&err), "window.loadAssets on hostile saveDir: " + err.toStdString());
  require(window.openSaveLibrary(&err), "openSaveLibrary on hostile saveDir: " + err.toStdString());

  std::optional<std::size_t> corruptSpacedIdx;
  const auto &uiReport = window.saveLibraryReport();
  for (std::size_t i = 0; i < uiReport.items.size(); ++i) {
    if (uiReport.items[i].filename == "my save (1).json") {
      corruptSpacedIdx = i;
      break;
    }
  }
  require(corruptSpacedIdx.has_value(), "UI SaveLibrary must list 'my save (1).json'");
  require(window.deleteSaveLibraryItem(*corruptSpacedIdx, &err),
          "deleteSaveLibraryItem('my save (1).json') failed: " + err.toStdString());
  require(!fs::exists(saveDir / "my save (1).json"), "'my save (1).json' must be deleted");
  require(fs::is_regular_file(saveDir / "my_save__1_.json"),
          "Bug 3 regression: deleting 'my save (1).json' MUST NOT delete 'my_save__1_.json'!");

  require(!window.watchReplay(saveDir / "replays" / "corrupt_rep.mnr", &err) && !err.isEmpty(),
          "watchReplay must fail closed on corrupt .mnr");
  require(!window.resumeCheckpoint(saveDir / "checkpoints" / "corrupt_cp.mnm", &err) &&
              !err.isEmpty(),
          "resumeCheckpoint must fail closed on corrupt .mnm");

  // Clean up FIFO before exiting arm.
  fs::remove(fifoPath, ec);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 1] Hostile saveDir storm (spaces+UTF-8, symlinks, FIFO, >2MiB, corrupt JSON/"
               "SAV/MNM/MNR, clamped stats, collision-safe delete) PASSED (ms="
            << ms << ")\n";
}

// ============================================================================
// Arm 2: Dirty, Oversized, Out-of-Range & Symlinked preferences.json Audit
// ============================================================================
void arm2DirtyPreferencesAudit(const fs::path &assetsRoot, const fs::path &scratchRoot) {
  const auto t0 = std::chrono::steady_clock::now();
  const fs::path prefsDir = scratchRoot / "dirty-prefs";
  fs::create_directories(prefsDir);

  auto bootWindowCheck = [&](const std::string &caseName) {
    PureNativeCampaignOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.saveDir = prefsDir;
    opts.enableAudio = false;
    opts.silentAudio = true;
    opts.smokeTest = true;
    opts.enableCutscenes = false;
    PureNativeCampaignWindow window(opts);
    QString err;
    require(window.loadAssets(&err),
            "PureNativeCampaignWindow::loadAssets failed on " + caseName + ": " + err.toStdString());
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
            "window must reach MainMenu cleanly on " + caseName);
  };

  // Case 1: Missing preferences.json
  QString err;
  require(!shell::loadPureNativeCampaignPreferences(prefsDir, &err).has_value(),
          "missing prefs returns nullopt");
  bootWindowCheck("missing preferences.json");

  // Case 2: Corrupt truncated JSON
  writeText(prefsDir / "preferences.json", "{ \"schema\": 1, \"musicLevel\": ");
  require(!shell::loadPureNativeCampaignPreferences(prefsDir, &err).has_value(),
          "corrupt prefs returns nullopt");
  bootWindowCheck("corrupt preferences.json");

  // Case 3: Out-of-range values
  writeText(prefsDir / "preferences.json",
            R"({"schema":1,"musicLevel":-999999,"soundLevel":500,"music_level":-999999,
                "sound_level":500,"scaling":99,"difficulty":-7,"frameRateLimit":777})");
  const auto parsedPrefs = shell::loadPureNativeCampaignPreferences(prefsDir, &err);
  require(parsedPrefs.has_value() && parsedPrefs->musicLevel == -5000 &&
              parsedPrefs->soundLevel == 0 && parsedPrefs->scaling == 2 &&
              parsedPrefs->difficulty == 0,
          "out-of-range prefs clamped cleanly");
  bootWindowCheck("out-of-range preferences.json");

  // Case 4: Oversized 1 MiB preferences.json (>256 KiB cap)
  writeText(prefsDir / "preferences.json", std::string(1024u * 1024u, ' '));
  require(!shell::loadPureNativeCampaignPreferences(prefsDir, &err).has_value(),
          "oversized preferences.json rejected");
  bootWindowCheck("oversized 1MiB preferences.json");

  // Case 5: Symlinked preferences.json (must NOT read target, must NOT overwrite target!)
  const fs::path sentinelTarget = scratchRoot / "do_not_overwrite_sentinel.txt";
  writeText(sentinelTarget, "SENTINEL_UNTOUCHED");
  fs::remove(prefsDir / "preferences.json");
  fs::create_symlink(sentinelTarget, prefsDir / "preferences.json");
  require(!shell::loadPureNativeCampaignPreferences(prefsDir, &err).has_value(),
          "symlinked preferences.json refused on load");
  shell::PureNativeCampaignPreferences dummyPrefs;
  require(!shell::savePureNativeCampaignPreferences(prefsDir, dummyPrefs, &err),
          "savePureNativeCampaignPreferences must refuse writing through symlink");
  bootWindowCheck("symlinked preferences.json");
  {
    std::ifstream in(sentinelTarget);
    std::string content;
    std::getline(in, content);
    require(content == "SENTINEL_UNTOUCHED", "symlink target was mutated!");
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 2] Dirty preferences.json (missing/corrupt/OOB/1MiB/symlink) PASSED (ms="
            << ms << ")\n";
}

// ============================================================================
// Arm 3: Read-Only SaveDir + Missing/Corrupt CD Music Fallback Audit
// ============================================================================
void arm3ReadOnlyAndMusicFallbackAudit(const fs::path &assetsRoot, const fs::path &scratchRoot) {
  const auto t0 = std::chrono::steady_clock::now();

  // 3A. Read-only save directory (chmod 0555): startup must succeed cleanly,
  //     and writes must fail closed with errors (zero crashes).
  const fs::path roSaveDir = scratchRoot / "readonly-saves";
  fs::create_directories(roSaveDir);
  const auto regions = shell::discoverCampaignRegions(assetsRoot);
  auto starter = shell::createNewPureNativeCampaign(regions);
  QString savedId, err;
  require(shell::savePureNativeCampaign(roSaveDir, QStringLiteral("existing_slot"), starter,
                                        &savedId, &err),
          "seed read-only save dir");
  fs::permissions(roSaveDir, fs::perms::owner_read | fs::perms::owner_exec |
                                 fs::perms::group_read | fs::perms::group_exec |
                                 fs::perms::others_read | fs::perms::others_exec,
                  fs::perm_options::replace);

  // Only assert write failure when not running as root (geteuid() != 0).
  if (::geteuid() != 0) {
    require(!shell::savePureNativeCampaign(roSaveDir, QStringLiteral("cannot_write"), starter,
                                           &savedId, &err) &&
                !err.isEmpty(),
            "save into read-only dir must fail cleanly with error");
    shell::PureNativeCampaignPreferences prefs;
    require(!shell::savePureNativeCampaignPreferences(roSaveDir, prefs, &err) && !err.isEmpty(),
            "save prefs into read-only dir must fail cleanly with error");
  }
  // Cold-start window against read-only saveDir must succeed!
  {
    PureNativeCampaignOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.saveDir = roSaveDir;
    opts.enableAudio = false;
    opts.silentAudio = true;
    opts.smokeTest = true;
    opts.enableCutscenes = false;
    PureNativeCampaignWindow window(opts);
    require(window.loadAssets(&err), "cold-start on read-only saveDir failed: " + err.toStdString());
    require(window.openSaveLibrary(&err), "openSaveLibrary on read-only saveDir failed");
    require(window.saveLibraryReport().validCount >= 1u,
            "existing save visible in read-only saveDir");
  }
  fs::permissions(roSaveDir, fs::perms::owner_all, fs::perm_options::add);

  // 3B. PureNativeMusicHost graceful silent fallback when CD music dir is missing or corrupt!
  const fs::path badMusicDir = scratchRoot / "corrupt-cd-music";
  fs::create_directories(badMusicDir);
  writeText(badMusicDir / "manifest.json", "{BROKEN JSON");
  {
    shell::PureNativeMusicHost host;
    require(host.start(assetsRoot, scratchRoot / "does-not-exist-music", /*preferSilent=*/true),
            "music host missing dir fallback");
    require(host.enterMainMenu(0) && host.enterBattleForLabel("Celtic:REGION1", 0),
            "music host transitions on silent fallback");
    host.stop();
  }
  {
    shell::PureNativeMusicHost host;
    require(host.start(assetsRoot, badMusicDir, /*preferSilent=*/true),
            "music host corrupt manifest fallback");
    require(!host.hasPreparedTracks(), "corrupt manifest must fall back to silent transport");
    require(host.enterRealmMap(0) && host.enterVictory(0),
            "music host transitions after corrupt manifest fallback");
    host.stop();
  }

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 3] Read-only saveDir + corrupt/missing CD music fallback PASSED (ms=" << ms
            << ")\n";
}

// ============================================================================
// Arm 4: Binary Save/Replay/Campaign Mutation Fuzzer (1000 Iterations)
// ============================================================================
void arm4BinarySaveMutationFuzzer(std::uint64_t seed) {
  const auto t0 = std::chrono::steady_clock::now();
  Rng rng(seed);

  std::vector<game::Bytes> seeds;
  // Seed 1: Real encoded MNMCAMP campaign state
  {
    auto prog = game::CampaignProgression::startNew();
    seeds.push_back(prog.exportBytes());
  }
  // Seed 2: Real encoded MNMREP01 replay
  {
    game::BattleReplay rep;
    rep.header.scenarioId = "Celtic/Forest/CFsec01";
    rep.header.mode = "campaign";
    rep.header.seed = 42u;
    rep.footer.finalTick = 10u;
    seeds.push_back(game::encodeBattleReplay(rep));
  }
  // Seed 3: Synthetic MNMMIS01 v11 header prefix
  seeds.push_back({'M', 'N', 'M', 'M', 'I', 'S', '0', '1', 11, 0, 0, 0, 0, 0, 0, 0});
  // Seed 4: Synthetic SAV0 v20 header prefix
  {
    game::Bytes sav(0x220u, 0u);
    sav[0] = 'S';
    sav[1] = 'A';
    sav[2] = 'V';
    sav[3] = 0;
    sav[4] = 20;
    seeds.push_back(std::move(sav));
  }

  std::size_t validCount = 0;
  std::size_t invalidCount = 0;
  for (int iter = 0; iter < 1000; ++iter) {
    game::Bytes buf = seeds[rng.range(seeds.size())];
    const int ops = 1 + static_cast<int>(rng.range(4u));
    for (int op = 0; op < ops; ++op) {
      const std::size_t kind = rng.range(5u);
      if (kind == 0u && !buf.empty()) {
        buf[rng.range(buf.size())] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
      } else if (kind == 1u && !buf.empty()) {
        buf[rng.range(buf.size())] = static_cast<std::uint8_t>(rng.next64());
      } else if (kind == 2u && !buf.empty()) {
        buf.resize(rng.range(buf.size()));
      } else if (kind == 3u && buf.size() < 4096u) {
        const std::size_t extra = 1u + rng.range(32u);
        for (std::size_t k = 0; k < extra; ++k)
          buf.push_back(static_cast<std::uint8_t>(rng.next64()));
      } else if (kind == 4u && buf.size() >= 4u) {
        const std::size_t pos = rng.range(buf.size() - 3u);
        constexpr std::uint32_t kBound[] = {0u, 1u, 11u, 12u, 20u, 0x7fffffffu, 0xffffffffu};
        const std::uint32_t v = kBound[rng.range(std::size(kBound))];
        buf[pos + 0] = static_cast<std::uint8_t>(v & 0xffu);
        buf[pos + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
        buf[pos + 2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
        buf[pos + 3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
      }
    }
    const auto meta = game::inspectSaveBytes(buf, "fuzz.bin");
    if (meta.valid)
      ++validCount;
    else
      ++invalidCount;
  }
  require(invalidCount > 500u && (validCount + invalidCount) == 1000u,
          "binary save mutation fuzzer sanity");

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "[Arm 4] Binary save/replay/checkpoint mutation fuzzer (1000 iters, valid="
            << validCount << ", rejected=" << invalidCount << ") PASSED (ms=" << ms << ")\n";
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;
  QApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: native-save-resilience-coldstart-audit-test INSTALL_ROOT [--seed N]\n";
    return 2;
  }
  const fs::path assetsRoot(argv[1]);
  std::uint64_t seed = 20261226ull;
  for (int i = 2; i < argc; ++i) {
    if (std::string(argv[i]) == "--seed" && i + 1 < argc)
      seed = std::stoull(argv[++i]);
  }

  TempDirGuard scratch(fs::temp_directory_path() /
                       ("mnm-save-resilience-audit-" + std::to_string(::getpid())));
  const auto tStart = std::chrono::steady_clock::now();
  arm1HostileSaveDirectoryAudit(assetsRoot, scratch.dir);
  arm2DirtyPreferencesAudit(assetsRoot, scratch.dir);
  arm3ReadOnlyAndMusicFallbackAudit(assetsRoot, scratch.dir);
  arm4BinarySaveMutationFuzzer(seed);

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - tStart)
                           .count();
  std::cout << "native-save-resilience-coldstart-audit-test: ALL 4 ARMS PASSED (seed=" << seed
            << ", total_ms=" << totalMs << ")\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "native-save-resilience-coldstart-audit-test FAILED: " << e.what() << "\n";
  return 1;
}
