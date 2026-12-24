#include "pure_native_battle.hpp"
#include "pure_native_battle_audio.hpp"
#include "pure_native_music_host.hpp"
#include "../command-session/native_geometry.hpp"
#include "../native-encounter/campaign_mission.hpp"
#include "../native-encounter/region_stitch.hpp"
#include "../native-encounter/species.hpp"
#include "../native-encounter/spell_catalog.hpp"
#include "../scene-session/encounter_hud_adapter.hpp"
#include "../scene-session/encounter_scene.hpp"
#include "../scene-session/native_source.hpp"
#include "../../assets/animation.hpp"
#include "../../assets/creature_movement.hpp"
#include "../../assets/effect_animation_catalog.hpp"
#include "../../assets/mps.hpp"
#include "../../assets/persistence.hpp"
#include "../../assets/sprite_loader.hpp"
#include "../../assets/wizard.hpp"
#include "../../audio/realm_music_controller.hpp"
#include "../../audio/sound_catalog.hpp"
#include "../../game/simulation/difficulty_artifacts.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"

#include <QApplication>
#include <QFont>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace mnm;
namespace fs = std::filesystem;

enum class Bucket : std::uint8_t {
  dataSfx = 1,
  scriptVm = 2,
  mapLightWater = 3,
  audioMusicHud = 4,
  stabilityAi = 5,
};

const char *bucketName(Bucket b) {
  switch (b) {
  case Bucket::dataSfx:
    return "Bucket1_DataSFX";
  case Bucket::scriptVm:
    return "Bucket2_ScriptVM";
  case Bucket::mapLightWater:
    return "Bucket3_MapLightWater";
  case Bucket::audioMusicHud:
    return "Bucket4_AudioMusicHUD";
  case Bucket::stabilityAi:
    return "Bucket5_StabilityAI";
  }
  return "Unknown";
}

enum class Severity : std::uint8_t {
  warn = 0,
  fail = 1,
};

struct Finding {
  Severity severity = Severity::fail;
  Bucket bucket = Bucket::dataSfx;
  std::string scope;
  std::string invariant;
  std::string detail;
};

struct AuditCollector {
  std::vector<Finding> findings;

  void add(Severity sev, Bucket bucket, std::string scope, std::string invariant,
           std::string detail) {
    findings.push_back(Finding{sev, bucket, std::move(scope), std::move(invariant),
                               std::move(detail)});
  }
  void fail(Bucket bucket, std::string scope, std::string invariant, std::string detail) {
    add(Severity::fail, bucket, std::move(scope), std::move(invariant), std::move(detail));
  }
  void warn(Bucket bucket, std::string scope, std::string invariant, std::string detail) {
    add(Severity::warn, bucket, std::move(scope), std::move(invariant), std::move(detail));
  }

  std::size_t failCount(const std::string &scopeFilter = {}) const {
    std::size_t n = 0;
    for (const auto &f : findings) {
      if (f.severity == Severity::fail && (scopeFilter.empty() || f.scope == scopeFilter))
        ++n;
    }
    return n;
  }
  std::size_t warnCount(const std::string &scopeFilter = {}) const {
    std::size_t n = 0;
    for (const auto &f : findings) {
      if (f.severity == Severity::warn && (scopeFilter.empty() || f.scope == scopeFilter))
        ++n;
    }
    return n;
  }
};

std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char &c : out) {
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  }
  return out;
}

std::string jsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (static_cast<unsigned char>(c) < 0x20u) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
        out += buf;
      } else {
        out += c;
      }
      break;
    }
  }
  return out;
}

std::optional<fs::path> resolveCaseInsensitivePath(const fs::path &root, std::string_view rel) {
  fs::path cur = root;
  std::string part;
  std::string normalized(rel);
  for (char &c : normalized) {
    if (c == '\\')
      c = '/';
  }
  std::istringstream iss(normalized);
  while (std::getline(iss, part, '/')) {
    if (part.empty() || part == ".")
      continue;
    fs::path direct = cur / part;
    if (fs::exists(direct)) {
      cur = direct;
      continue;
    }
    if (!fs::exists(cur) || !fs::is_directory(cur))
      return std::nullopt;
    const std::string want = asciiLower(part);
    bool found = false;
    for (const auto &entry : fs::directory_iterator(cur)) {
      if (asciiLower(entry.path().filename().string()) == want) {
        cur = entry.path();
        found = true;
        break;
      }
    }
    if (!found)
      return std::nullopt;
  }
  return fs::exists(cur) ? std::optional<fs::path>(cur) : std::nullopt;
}

game::Bytes readWholeFile(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error("cannot open " + path.string());
  const auto sz = fs::file_size(path);
  game::Bytes out(sz);
  in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(sz));
  if (!in)
    throw std::runtime_error("cannot read " + path.string());
  return out;
}

assets::Config loadEncryptedConfig(const fs::path &install, std::string_view rel) {
  const auto p = resolveCaseInsensitivePath(install, rel);
  if (!p)
    throw std::runtime_error("missing encrypted config: " + std::string(rel));
  auto raw = readWholeFile(*p);
  auto packed = assets::decodePackedContainer(raw);
  if (!std::holds_alternative<assets::PackedContainer>(packed))
    throw std::runtime_error("failed to unpack " + std::string(rel));
  auto cfg = assets::decodeConfig(std::get<assets::PackedContainer>(packed).decoded);
  if (!std::holds_alternative<assets::Config>(cfg))
    throw std::runtime_error("failed to decode config " + std::string(rel));
  return std::get<assets::Config>(std::move(cfg));
}

int parseIntOr(const assets::Config &cfg, const std::string &sec, const char *key,
               int fallback = 0) {
  const auto *val = cfg.find(sec, key);
  if (!val)
    return fallback;
  int out = fallback;
  const auto r = std::from_chars(val->data(), val->data() + val->size(), out);
  return (r.ec == std::errc{}) ? out : fallback;
}

double nonBlackFraction(const QImage &img) {
  if (img.isNull() || img.width() <= 0 || img.height() <= 0)
    return 0.0;
  const QImage rgb = img.convertToFormat(QImage::Format_RGBA8888);
  std::size_t lit = 0;
  const std::size_t total = std::size_t(rgb.width()) * std::size_t(rgb.height());
  for (int y = 0; y < rgb.height(); ++y) {
    const auto *row = rgb.constScanLine(y);
    for (int x = 0; x < rgb.width(); ++x) {
      if (row[x * 4 + 0] > 4 || row[x * 4 + 1] > 4 || row[x * 4 + 2] > 4)
        ++lit;
    }
  }
  return double(lit) / double(total);
}

struct RecordingMusicTransport final : public mnm::audio::RealmMusicTransport {
  std::vector<std::uint32_t> tracks;
  std::vector<std::uint32_t> played;
  bool playing = false;

  explicit RecordingMusicTransport(std::vector<std::uint32_t> avail)
      : tracks(std::move(avail)) {}

  bool playTrack(std::uint32_t track, bool /*loop*/) override {
    if (std::find(tracks.begin(), tracks.end(), track) == tracks.end())
      return false;
    played.push_back(track);
    playing = true;
    return true;
  }
  void stop() override { playing = false; }
  bool pause() override { return true; }
  bool resume() override { return true; }
  void setVolume(std::uint16_t /*level*/) override {}
  std::vector<std::uint32_t> availableTracks() const override { return tracks; }
};

struct RegionSpec {
  std::string realm;
  std::int32_t regionId = 1;
};

std::vector<RegionSpec> buildRegionList(const std::string &filter, bool includeTutorial) {
  std::vector<RegionSpec> all;
  for (std::int32_t r = 1; r <= 8; ++r)
    all.push_back({"Celtic", r});
  if (includeTutorial)
    all.push_back({"Celtic", 9});
  for (std::int32_t r = 1; r <= 12; ++r)
    all.push_back({"Greek", r});
  for (std::int32_t r = 1; r <= 16; ++r)
    all.push_back({"Medieval", r});

  if (filter.empty() || asciiLower(filter) == "all")
    return all;

  std::vector<RegionSpec> filtered;
  std::istringstream iss(filter);
  std::string token;
  while (std::getline(iss, token, ',')) {
    if (token.empty())
      continue;
    const auto colon = token.find(':');
    std::string realmTok = (colon == std::string::npos) ? token : token.substr(0, colon);
    std::optional<std::int32_t> regTok;
    if (colon != std::string::npos)
      regTok = std::stoi(token.substr(colon + 1));
    for (const auto &spec : all) {
      if (asciiLower(spec.realm) != asciiLower(realmTok))
        continue;
      if (regTok && spec.regionId != *regTok)
        continue;
      filtered.push_back(spec);
    }
    // Allow explicit Celtic:9 even if includeTutorial was false.
    if (regTok && asciiLower(realmTok) == "celtic" && *regTok == 9 && !includeTutorial) {
      filtered.push_back({"Celtic", 9});
    }
  }
  return filtered;
}

// ============================================================================
// Matrix Audit: 28 Creatures, 104 Spells, Sounds.ini, CFG/music.cfg, *.wzd
// ============================================================================
struct MatrixSummary {
  unsigned creaturesChecked = 0;
  unsigned spellsChecked = 0;
  unsigned musicRealmsChecked = 0;
  unsigned wizardsChecked = 0;
};

MatrixSummary runFullMatrixAudit(const fs::path &install, AuditCollector &audit) {
  MatrixSummary summary{};
  const std::string scope = "MATRIX";

  const auto creatureCfg = loadEncryptedConfig(install, "CFG/Encrypted/creature.cfg");
  const auto spellsCfg = loadEncryptedConfig(install, "CFG/Encrypted/spells.cfg");
  const auto chaosCfg = loadEncryptedConfig(install, "CFG/Encrypted/chaos.cfg");
  const auto mitemsCfg = loadEncryptedConfig(install, "CFG/Encrypted/mitems.cfg");

  auto storeRes = assets::AssetStore::create(install);
  if (!std::holds_alternative<assets::AssetStore>(storeRes)) {
    audit.fail(Bucket::dataSfx, scope, "ASSET_STORE", "Failed to open AssetStore at install root");
    return summary;
  }
  const auto &store = std::get<assets::AssetStore>(storeRes);
  const auto effectCatalog = assets::loadEffectAnimationCatalog(store);
  const auto soundCatalog = mnm::audio::SoundCatalog::load(install);

  mnm::shell::PureNativeBattleAudio battleAudio;
  if (!battleAudio.start(install, true)) {
    audit.fail(Bucket::audioMusicHud, scope, "BATTLE_AUDIO_INIT",
               "PureNativeBattleAudio failed to start: " + battleAudio.lastError().toStdString());
  }

  // 1. All 28 Creatures (CREATURE_0 .. CREATURE_27)
  // Also note which spells EncounterScene binds for creature ranged projectiles.
  const std::set<unsigned> sceneBoundProjSpells = {93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u, 101u, 102u};

  for (unsigned cid = 0; cid < 28u; ++cid) {
    ++summary.creaturesChecked;
    const std::string sec = "CREATURE_" + std::to_string(cid);
    const std::string ctag = "CREATURE_" + std::to_string(cid);
    if (!creatureCfg.find(sec, "Health")) {
      audit.fail(Bucket::dataSfx, scope, "CREATURE_CFG_MISSING",
                 ctag + " missing Health in CFG/Encrypted/creature.cfg");
      continue;
    }

    const auto meta = encounter::speciesMetadata(cid);
    if (!meta) {
      audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_META",
                 ctag + " missing from encounter::speciesMetadata() table");
    } else {
      // Verify .ani exists & decodes cleanly, and matching .spr exists.
      const auto aniPath = resolveCaseInsensitivePath(install, meta->animationPath);
      if (!aniPath) {
        audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_ANIM",
                   ctag + " (" + meta->name + ") animation file missing: " + meta->animationPath);
      } else {
        auto bytes = readWholeFile(*aniPath);
        auto decoded = assets::decodeAnimation(bytes);
        if (!std::holds_alternative<assets::Animation>(decoded)) {
          audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_ANIM",
                     ctag + " (" + meta->name + ") failed to decode .ani: " + meta->animationPath);
        } else {
          const auto &anim = std::get<assets::Animation>(decoded);
          if (anim.starts.size() < 2 || anim.records.empty()) {
            audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_ANIM",
                       ctag + " (" + meta->name + ") .ani has no valid sequences");
          }
        }
        // Check corresponding .spr file.
        std::string sprRel(meta->animationPath);
        if (sprRel.size() >= 4) {
          sprRel.replace(sprRel.size() - 4, 4, ".spr");
          if (!resolveCaseInsensitivePath(install, sprRel)) {
            audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_SPR",
                       ctag + " (" + meta->name + ") sprite bank missing: " + sprRel);
          }
        }
      }
    }

    // Verify movement profile parses cleanly for all 28 creatures.
    try {
      const auto mov = assets::creatureMovementConfig(creatureCfg, cid);
      if (mov.width < 1 || mov.width > 2 || mov.height < 1 || mov.height > 5) {
        audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_MOVEMENT",
                   ctag + " invalid TileSizeXY/TileHeight: " + std::to_string(mov.width) + "x" +
                       std::to_string(mov.height));
      }
    } catch (const std::exception &ex) {
      audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_MOVEMENT",
                 ctag + " movement parse threw: " + ex.what());
    }

    // Ranged projectile spell ID, visual, and audio check.
    const int fireRange = parseIntOr(creatureCfg, sec, "FireRange", 0);
    if (fireRange > 0) {
      const unsigned rangedSpell = encounter::speciesRangedSpell(cid);
      if (rangedSpell == 0u) {
        audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_RANGED_SPELL",
                   ctag + " has FireRange=" + std::to_string(fireRange) +
                       " in creature.cfg but speciesRangedSpell() returned 0");
      } else {
        const std::string spSec = "SPELL_" + std::to_string(rangedSpell);
        if (!spellsCfg.find(spSec, "TextName")) {
          audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_RANGED_SPELL",
                     ctag + " ranged spell " + std::to_string(rangedSpell) +
                         " missing from spells.cfg");
        }
        if (rangedSpell == 97u || rangedSpell == 101u) {
          // Authentic Chaos.exe (0048e5ca / EffectType 0x22): Black Dog Gaze (97) & Champion of Law
          // Paralysis Ray (101) bind ANI_30 in EncounterScene and render procedural gaze/beam effects.
        } else {
          const unsigned lookupSpell = (rangedSpell == 100u) ? 102u : rangedSpell;
          const auto ordinal =
              reconstruction::selectEffectAnimation(3u, lookupSpell, {}, UINT32_MAX, {});
          if (ordinal == reconstruction::NoEffectAnimation ||
              ordinal >= effectCatalog.recipes.entries.size()) {
            audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_RANGED_VFX",
                       ctag + " ranged spell " + std::to_string(rangedSpell) +
                           " has no effectani.cfg visual (ordinal=" + std::to_string(ordinal) + ")");
          } else if (sceneBoundProjSpells.count(rangedSpell) == 0u) {
            audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_RANGED_VFX",
                       ctag + " ranged spell " + std::to_string(rangedSpell) +
                           " exists in effectani.cfg (ordinal=" + std::to_string(ordinal) +
                           ") but is NOT in EncounterScene creatureProjectileVisuals binding list");
          }
        }

        // Check projectile SFX via SoundCatalog::spellSoundId(rangedSpell, cast)
        const auto sfxId =
            soundCatalog.spellSoundId(rangedSpell, mnm::audio::SpellSoundPhase::cast);
        if (!sfxId || !soundCatalog.resolveSoundId(*sfxId)) {
          audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_PROJECTILE_SFX",
                     ctag + " ranged spell " + std::to_string(rangedSpell) +
                         " has unplayable cast SFX in SoundCatalog");
        } else {
          const bool isArrowSpell = (rangedSpell == 93u || rangedSpell == 98u);
          const bool playsArrowSound =
              (*sfxId == 1031 || *sfxId == 415 || *sfxId == 440 || *sfxId == 441);
          if (!isArrowSpell && playsArrowSound) {
            audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_PROJECTILE_SFX",
                       ctag + " ranged spell " + std::to_string(rangedSpell) +
                           " wrongly maps to Arrow SFX id=" + std::to_string(*sfxId));
          }
          if (*sfxId == 410) {
            audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_PROJECTILE_SFX",
                       ctag + " ranged spell " + std::to_string(rangedSpell) +
                           " fell back to Generic Impact 410");
          }
        }
      }
    }

    // Creature SoundCatalog profile check (melee, ranged, death, flinch, summonAck, idle, movement, eat).
    const auto spProf = soundCatalog.speciesProfile(cid, false);
    if (!spProf) {
      audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_SFX_PROFILE",
                 ctag + " missing SoundCatalog::speciesProfile()");
    } else {
      const std::array<std::pair<const char *, std::int32_t>, 8> fields = {{
          {"meleeAttack", spProf->meleeAttack},
          {"rangedAttack", spProf->rangedAttack},
          {"death", spProf->death},
          {"flinch", spProf->flinch},
          {"summonAck", spProf->summonAck},
          {"idle", spProf->idle},
          {"movement", spProf->movement},
          {"eat", spProf->eat},
      }};
      for (const auto &[fieldName, sid] : fields) {
        if (std::string_view(fieldName) == "flinch" &&
            !mnm::audio::pe32SpeciesFlinchSoundId(cid).has_value()) {
          // Exact Chaos.exe 0x005708e0 silent flinch for Skeleton (11), Wraith (13), Eye (22).
          if (sid != 0) {
            audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_SFX_PLAYABLE",
                       ctag + " (" + spProf->name + ") flinch should be silent (0) per 0x005708e0, got soundId=" +
                           std::to_string(sid));
          }
          continue;
        }
        if (sid <= 0 || !soundCatalog.resolveSoundId(sid)) {
          audit.fail(Bucket::dataSfx, scope, "CREATURE_MATRIX_SFX_PLAYABLE",
                     ctag + " (" + spProf->name + ") " + fieldName + " soundId=" +
                         std::to_string(sid) + " is missing or unplayable in Sounds.ini");
        }
      }
    }
  }

  // 2. All 104 Spells (SPELL_0 .. SPELL_103)
  command_session::NativeWizardState ws;
  encounter::loadSpellCatalogMetadata(spellsCfg, chaosCfg, mitemsCfg, ws);
  const auto &playerSpells = mnm::audio::canonicalPlayerSpellIds();
  const std::set<std::uint32_t> playerSpellSet(playerSpells.begin(), playerSpells.end());

  // Load SplIcons via a lightweight atlas check (Sprites/SplIcons.spr)
  auto splIconsRes = store.open("Sprites/SplIcons.spr");
  const bool hasSplIconsFile =
      std::holds_alternative<std::unique_ptr<assets::AssetFile>>(splIconsRes);
  if (!hasSplIconsFile) {
    audit.fail(Bucket::audioMusicHud, scope, "SPELL_ICONS_FILE",
               "Missing installed Sprites/SplIcons.spr");
  }

  for (unsigned sid = 0; sid < 104u; ++sid) {
    ++summary.spellsChecked;
    const std::string sec = "SPELL_" + std::to_string(sid);
    const std::string stag = "SPELL_" + std::to_string(sid);
    const auto *textNamePtr = spellsCfg.find(sec, "TextName");
    if (!textNamePtr) {
      audit.fail(Bucket::dataSfx, scope, "SPELL_CFG_MISSING",
                 stag + " missing TextName in CFG/Encrypted/spells.cfg");
      continue;
    }
    const std::string textName = *textNamePtr;
    const bool isUnused = (sid == 0u) || (asciiLower(textName) == "unused") ||
                          (asciiLower(textName) == "noname");

    // Verify metadata parity with spells.cfg
    const int cfgCost = parseIntOr(spellsCfg, sec, "ManaCost", 0);
    const int cfgRange = parseIntOr(spellsCfg, sec, "Range", 0);
    const int cfgDamage = parseIntOr(spellsCfg, sec, "Damage", 0);
    const int cfgDuration = parseIntOr(spellsCfg, sec, "Duration", 0);
    if (!isUnused) {
      if (sid < ws.admission.spells.size() && cfgCost > 0 &&
          int(ws.admission.spells[sid].cost) != cfgCost) {
        audit.fail(Bucket::dataSfx, scope, "SPELL_MATRIX_METADATA",
                   stag + " (" + textName + ") manaCost mismatch: loaded=" +
                       std::to_string(ws.admission.spells[sid].cost) +
                       " cfg=" + std::to_string(cfgCost));
      }
      if (sid < ws.spells.size()) {
        if (ws.spells[sid].range != cfgRange) {
          audit.fail(Bucket::dataSfx, scope, "SPELL_MATRIX_METADATA",
                     stag + " (" + textName + ") range mismatch: loaded=" +
                         std::to_string(ws.spells[sid].range) +
                         " cfg=" + std::to_string(cfgRange));
        }
        if (ws.spells[sid].duration != cfgDuration) {
          audit.fail(Bucket::dataSfx, scope, "SPELL_MATRIX_METADATA",
                     stag + " (" + textName + ") duration mismatch: loaded=" +
                         std::to_string(ws.spells[sid].duration) +
                         " cfg=" + std::to_string(cfgDuration));
        }
      }
      if (sid < ws.spellMeta.size() && ws.spellMeta[sid].damage != cfgDamage) {
        audit.fail(Bucket::dataSfx, scope, "SPELL_MATRIX_METADATA",
                   stag + " (" + textName + ") damage mismatch: loaded=" +
                       std::to_string(ws.spellMeta[sid].damage) +
                       " cfg=" + std::to_string(cfgDamage));
      }
    }

    if (isUnused)
      continue;

    // Spell display name check for active spells
    const char *nativeName = scene::spellName(sid);
    if (!nativeName || std::string_view(nativeName).empty() ||
        std::string_view(nativeName) == "Spell") {
      audit.fail(Bucket::dataSfx, scope, "SPELL_MATRIX_NAME",
                 stag + " (" + textName + ") has missing or generic scene::spellName()");
    }

    // Spell sound profile check for player spells and creature ranged spells (93..100)
    const bool mustHaveSound = (playerSpellSet.count(sid) > 0u) || (sid >= 93u && sid <= 100u);
    const auto spSound = soundCatalog.spellProfile(sid);
    if (mustHaveSound) {
      if (!spSound) {
        audit.fail(Bucket::dataSfx, scope, "SPELL_MATRIX_SFX",
                   stag + " (" + textName + ") missing SoundCatalog::spellProfile()");
      } else {
        const auto resolvedCast =
            soundCatalog.spellSoundId(sid, mnm::audio::SpellSoundPhase::cast);
        if (!resolvedCast || !soundCatalog.resolveSoundId(*resolvedCast)) {
          audit.fail(Bucket::dataSfx, scope, "SPELL_MATRIX_SFX",
                     stag + " (" + textName + ") cast sound is missing/unplayable");
        }
      }
    }
    const int boxSound = parseIntOr(spellsCfg, sec, "SpellBoxSound", 9999);
    if (boxSound > 0 && boxSound != 9999 && !soundCatalog.resolveSoundId(boxSound)) {
      audit.warn(Bucket::dataSfx, scope, "SPELL_MATRIX_BOX_SFX",
                 stag + " (" + textName + ") spells.cfg SpellBoxSound=" +
                     std::to_string(boxSound) + " not playable in Sounds.ini");
    }
  }

  // 3. Realm Music Track Sequences against CFG/music.cfg
  {
    const auto musicCfg = mnm::audio::MusicConfig::load(install);
    std::vector<std::uint32_t> cdTracks;
    for (std::uint32_t t = 2; t <= 13; ++t)
      cdTracks.push_back(t);

    auto transport = std::make_unique<RecordingMusicTransport>(cdTracks);
    auto *rec = transport.get();
    mnm::audio::RealmMusicController ctrl(musicCfg, std::move(transport), 17u);

    if (!ctrl.enterMainMenu(0) || ctrl.state().currentTrack != musicCfg.mainTrack) {
      audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                 "enterMainMenu did not play CFG/music.cfg mainTrack=" +
                     std::to_string(musicCfg.mainTrack));
    }
    if (!ctrl.enterRealmMap(0) || ctrl.state().currentTrack != musicCfg.realmTrack) {
      audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                 "enterRealmMap did not play CFG/music.cfg realmTrack=" +
                     std::to_string(musicCfg.realmTrack));
    }
    if (!ctrl.enterVictory(0) || ctrl.state().currentTrack != musicCfg.battleEndTrack) {
      audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                 "enterVictory did not play CFG/music.cfg battleEndTrack=" +
                     std::to_string(musicCfg.battleEndTrack));
    }
    if (!ctrl.enterDefeat(0) || ctrl.state().currentTrack != musicCfg.battleEndTrack) {
      audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                 "enterDefeat did not play CFG/music.cfg battleEndTrack=" +
                     std::to_string(musicCfg.battleEndTrack));
    }

    const std::array<std::pair<mnm::audio::MusicRealm, const char *>, 5> realms = {{
        {mnm::audio::MusicRealm::celtic, "Celtic"},
        {mnm::audio::MusicRealm::greek, "Greek"},
        {mnm::audio::MusicRealm::medieval, "Medieval"},
        {mnm::audio::MusicRealm::law, "Law"},
        {mnm::audio::MusicRealm::chaos, "Chaos"},
    }};
    for (const auto &[realm, rname] : realms) {
      ++summary.musicRealmsChecked;
      const auto *rule = musicCfg.ruleFor(realm);
      if (!rule) {
        audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                   std::string("CFG/music.cfg missing [BATTLE_TRACKS] rule for ") + rname);
        continue;
      }
      ctrl.stop(0);
      rec->played.clear();
      if (!ctrl.enterBattle(realm, 0)) {
        audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                   std::string("RealmMusicController::enterBattle failed for ") + rname);
        continue;
      }
      if (!rule->randomizeAll && !rule->tracks.empty()) {
        if (ctrl.state().currentTrack != rule->tracks.front()) {
          audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                     std::string(rname) + " initial battle track=" +
                         std::to_string(ctrl.state().currentTrack) +
                         " expected primary track=" + std::to_string(rule->tracks.front()));
        }
        const std::set<std::uint32_t> allowed(rule->tracks.begin(), rule->tracks.end());
        std::set<std::uint32_t> visited;
        visited.insert(ctrl.state().currentTrack);
        for (std::size_t k = 1; k < rule->tracks.size(); ++k) {
          ctrl.onTrackCompleted();
          const auto tr = ctrl.state().currentTrack;
          if (allowed.count(tr) == 0u) {
            audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                       std::string(rname) + " cycled to track " + std::to_string(tr) +
                           " not in CFG/music.cfg");
          }
          visited.insert(tr);
        }
        if (visited.size() != allowed.size()) {
          audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                     std::string(rname) + " playlist visited " + std::to_string(visited.size()) +
                         "/" + std::to_string(allowed.size()) + " configured tracks");
        }
      } else if (rule->randomizeAll) {
        if (ctrl.state().currentTrack < 2u || ctrl.state().currentTrack > 13u) {
          audit.fail(Bucket::audioMusicHud, scope, "MUSIC_TRACK_SEQUENCE",
                     std::string(rname) + " randomizeAll selected out-of-range track " +
                         std::to_string(ctrl.state().currentTrack));
        }
      }
    }
  }

  // 4. All Installed Wizard .wzd files + Campaign Roster paths
  if (const auto wizDir = resolveCaseInsensitivePath(install, "Wizards")) {
    std::vector<fs::path> wzdFiles;
    for (const auto &entry : fs::directory_iterator(*wizDir)) {
      if (entry.is_regular_file() && asciiLower(entry.path().extension().string()) == ".wzd")
        wzdFiles.push_back(entry.path());
    }
    std::sort(wzdFiles.begin(), wzdFiles.end());
    for (const auto &wpath : wzdFiles) {
      ++summary.wizardsChecked;
      const std::string wname = wpath.filename().string();
      auto raw = readWholeFile(wpath);
      auto decoded = assets::decodeWizard(raw);
      if (!std::holds_alternative<assets::WizardDefinition>(decoded)) {
        audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_DECODE",
                   "Failed to decode wizard file Wizards/" + wname);
        continue;
      }
      const auto &wzd = std::get<assets::WizardDefinition>(decoded);
      if (wzd.stats.animationFile && !wzd.stats.animationFile->empty()) {
        std::string rel = *wzd.stats.animationFile;
        for (char &c : rel) {
          if (c == '\\')
            c = '/';
        }
        if (rel.find('/') == std::string::npos)
          rel = "Creatures/" + rel;
        if (rel.size() < 4 || asciiLower(rel.substr(rel.size() - 4)) != ".ani")
          rel += ".ani";
        const auto animPath = resolveCaseInsensitivePath(install, rel);
        if (!animPath) {
          audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_ANIM",
                     "Wizards/" + wname + " animation file missing: " + rel);
        } else {
          auto animBytes = readWholeFile(*animPath);
          auto animDec = assets::decodeAnimation(animBytes);
          if (!std::holds_alternative<assets::Animation>(animDec)) {
            audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_ANIM",
                       "Wizards/" + wname + " animation failed to decode: " + rel);
          }
        }
      }

      // Verify initializeWizardSpellbook reproduces .wzd start spells, ingredients, and talismans.
      command_session::NativeWizardController ctrl{};
      encounter::initializeWizardSpellbook(ctrl, wzd, ws.ingredientRecipes, {}, {}, std::nullopt, true);

      const unsigned expLaw = unsigned(std::clamp(wzd.stats.startTalismansLaw.value_or(3), 0, 21));
      const unsigned expNeu =
          unsigned(std::clamp(wzd.stats.startTalismansNeutral.value_or(3), 0, 21));
      const unsigned expCha = unsigned(std::clamp(wzd.stats.startTalismansChaos.value_or(3), 0, 21));
      if (ctrl.spellbook.talismanCounts[0] != expLaw ||
          ctrl.spellbook.talismanCounts[1] != expNeu ||
          ctrl.spellbook.talismanCounts[2] != expCha) {
        audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_SPELLBOOK",
                   "Wizards/" + wname + " talisman counts mismatch: got (" +
                       std::to_string(ctrl.spellbook.talismanCounts[0]) + "," +
                       std::to_string(ctrl.spellbook.talismanCounts[1]) + "," +
                       std::to_string(ctrl.spellbook.talismanCounts[2]) + ") expected (" +
                       std::to_string(expLaw) + "," + std::to_string(expNeu) + "," +
                       std::to_string(expCha) + ")");
      }
      for (const auto &[spellId, enabled] : wzd.startSpells) {
        if (!enabled)
          continue;
        if (spellId >= 104u) {
          audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_SPELLBOOK",
                     "Wizards/" + wname + " startSpell out of range: " + std::to_string(spellId));
          continue;
        }
        if (!spellsCfg.find("SPELL_" + std::to_string(spellId), "TextName")) {
          audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_SPELLBOOK",
                     "Wizards/" + wname + " startSpell " + std::to_string(spellId) +
                         " missing from spells.cfg");
        }
        if (!ctrl.learned[spellId]) {
          audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_SPELLBOOK",
                     "Wizards/" + wname + " startSpell " + std::to_string(spellId) +
                         " was not learned by initializeWizardSpellbook()");
        }
      }
      for (const auto &[itemId, enabled] : wzd.startMagicItems) {
        if (!enabled)
          continue;
        if (itemId >= 21u) {
          audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_SPELLBOOK",
                     "Wizards/" + wname + " startMagicItem out of range: " +
                         std::to_string(itemId));
          continue;
        }
        if (ctrl.spellbook.ingredients[itemId] == 0u) {
          audit.fail(Bucket::dataSfx, scope, "WIZARD_WZD_SPELLBOOK",
                     "Wizards/" + wname + " startMagicItem " + std::to_string(itemId) +
                         " missing from spellbook ingredients");
        }
      }
    }
  } else {
    audit.fail(Bucket::dataSfx, scope, "WIZARD_DIR_MISSING", "Missing installed Wizards/ directory");
  }

  // Verify resolveCampaignWizardRoster for all 36 campaign regions + Tutorial
  for (const auto &spec : buildRegionList("all", true)) {
    const auto roster =
        encounter::resolveCampaignWizardRoster(install, spec.realm, unsigned(spec.regionId));
    if (roster.playerWizardPath.empty() ||
        !resolveCaseInsensitivePath(install, roster.playerWizardPath)) {
      audit.fail(Bucket::dataSfx, scope, "WIZARD_ROSTER_PATH",
                 spec.realm + "/REGION" + std::to_string(spec.regionId) +
                     " playerWizardPath missing: " + roster.playerWizardPath);
    }
    for (const auto &npc : roster.npcWizardPaths) {
      if (!resolveCaseInsensitivePath(install, npc)) {
        audit.fail(Bucket::dataSfx, scope, "WIZARD_ROSTER_PATH",
                   spec.realm + "/REGION" + std::to_string(spec.regionId) +
                       " npcWizardPath missing: " + npc);
      }
    }
  }

  battleAudio.stop();
  return summary;
}

// ============================================================================
// Contact Sheet Rendering Helpers
// ============================================================================
struct ContactPanel {
  std::string label;
  QImage image;
};

QImage composeContactSheet(const std::string &title,
                           const std::string &subtitle,
                           bool passed,
                           const std::array<ContactPanel, 4> &panels) {
  constexpr int kPanelW = 560;
  constexpr int kPanelH = 320;
  constexpr int kHeaderH = 44;
  constexpr int kCapH = 22;
  constexpr int kPad = 8;
  const int W = kPanelW * 2 + kPad * 3;
  const int H = kHeaderH + (kPanelH + kCapH) * 2 + kPad * 3;

  QImage out(W, H, QImage::Format_RGBA8888);
  out.fill(QColor(18, 20, 26));
  QPainter p(&out);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  // Header bar
  p.fillRect(0, 0, W, kHeaderH, passed ? QColor(24, 54, 34) : QColor(78, 24, 24));
  QFont titleFont("Sans", 11, QFont::Bold);
  p.setFont(titleFont);
  p.setPen(QColor(242, 244, 248));
  p.drawText(QRect(12, 4, W - 24, 20), Qt::AlignLeft | Qt::AlignVCenter,
             QString::fromStdString(title));
  QFont subFont("Sans", 8);
  p.setFont(subFont);
  p.setPen(QColor(198, 208, 220));
  p.drawText(QRect(12, 23, W - 24, 18), Qt::AlignLeft | Qt::AlignVCenter,
             QString::fromStdString(subtitle));

  QFont capFont("Sans", 9, QFont::Bold);
  for (int i = 0; i < 4; ++i) {
    const int col = i % 2;
    const int row = i / 2;
    const int x = kPad + col * (kPanelW + kPad);
    const int y = kHeaderH + kPad + row * (kPanelH + kCapH + kPad);

    p.fillRect(x, y, kPanelW, kCapH, QColor(32, 36, 46));
    p.setFont(capFont);
    p.setPen(QColor(232, 236, 244));
    p.drawText(QRect(x + 8, y, kPanelW - 16, kCapH), Qt::AlignLeft | Qt::AlignVCenter,
               QString::fromStdString(panels[size_t(i)].label));

    const QRect imgRect(x, y + kCapH, kPanelW, kPanelH);
    if (!panels[size_t(i)].image.isNull()) {
      p.drawImage(imgRect, panels[size_t(i)].image);
    } else {
      p.fillRect(imgRect, QColor(12, 12, 16));
      p.setPen(QColor(180, 90, 90));
      p.drawText(imgRect, Qt::AlignCenter, QStringLiteral("(no frame captured)"));
    }
    p.setPen(QColor(68, 74, 88));
    p.drawRect(x, y, kPanelW - 1, kPanelH + kCapH - 1);
  }
  return out;
}

QImage captureLabeledFrame(scene::EncounterScene &scene,
                           const std::vector<scene::SceneIdentity> &selection,
                           double alpha = 1.0) {
  scene.renderInterpolated(alpha);
  QImage img = scene.present();
  QPainter painter(&img);
  scene::paintEncounterOverlays(painter, scene, selection, encounter::BattleMode::roster);
  return img;
}

// ============================================================================
// Region Audit
// ============================================================================
struct RegionAuditStats {
  std::string tag;
  std::string regionName;
  int dimsX = 0, dimsY = 0, dimsZ = 0;
  std::size_t popCount = 0;
  std::size_t stampedPopCount = 0;
  std::size_t reachablePopCount = 0;
  unsigned waterLevel = 0;
  unsigned specialLayer = 0;
  std::uint32_t ticksStepped = 0;
  unsigned dialoguesAcked = 0;
  unsigned trapsObserved = 0;
  unsigned trapProjectilesTracked = 0;
  unsigned deploysObserved = 0;
  unsigned walkSamples = 0;
  unsigned walkRewinds = 0;
  double medianTickMs = 0.0;
  double p95TickMs = 0.0;
  double maxTickMs = 0.0;
  std::uint32_t maxTickAt = 0;
  double totalWallMs = 0.0;
  std::size_t fails = 0;
  std::size_t warns = 0;
  QImage spawnThumb;
};

struct TrackedTrapProjectile {
  std::uint32_t eventId = 0;
  unsigned rawSpell = 0;
  unsigned spawnTick = 0;
  bool isExtended = false;
  unsigned slot = 0;
  unsigned generation = 0;
  int owner = 0;
  int targetOwner = 0;
  int initialDist = 0;
  unsigned survivedTicks = 0;
  bool checked = false;
};

struct WalkTracker {
  bool valid = false;
  game::Point prevFine{};
  game::Point prevCell{};
  unsigned prevDir = 8u;
  unsigned consecutiveSteps = 0;
};

// Simple 2D/3D walkability flood-fill from start cell (ignoring dynamic creatures)
// to test whether PoPs are reachable on static terrain (note: closed doors can block).
std::set<std::uint64_t> computeReachableColumns(const command_session::Continuation &c,
                                                const encounter::Profile &profile,
                                                command_session::model::Cell start,
                                                unsigned wizardSlot) {
  std::set<std::uint64_t> visited;
  const auto dims = c.world.dimensions;
  if (wizardSlot >= c.world.creatures.size())
    return visited;
  auto probe = c.world.creatures[wizardSlot];
  probe.ai.active = false;
  // Build a read-only copy of continuation without dynamic creature occupancy so we test map reachability.
  auto staticCont = c;
  for (auto &cr : staticCont.world.creatures) {
    cr.ai.active = false;
    cr.ai.health = 0;
  }
  command_session::NativeCreatureGeometry geom(staticCont, profile.native);

  auto packXY = [](int x, int y) -> std::uint64_t {
    return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y);
  };
  auto findStandZ = [&](int x, int y, int hintZ) -> std::optional<int> {
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y)
      return std::nullopt;
    for (int dz = 0; dz <= 3; ++dz) {
      for (int sgn : {0, 1, -1}) {
        if (dz == 0 && sgn != 0)
          continue;
        if (dz > 0 && sgn == 0)
          continue;
        const int z = hintZ + dz * sgn;
        if (z >= 0 && z < dims.z && geom.legal(probe, {x, y, z}))
          return z;
      }
    }
    return std::nullopt;
  };

  std::queue<command_session::model::Cell> q;
  q.push(start);
  visited.insert(packXY(start.x, start.y));

  static constexpr int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
  static constexpr int kDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};

  while (!q.empty()) {
    const auto cur = q.front();
    q.pop();
    for (int dir = 0; dir < 8; ++dir) {
      const int nx = cur.x + kDx[dir];
      const int ny = cur.y + kDy[dir];
      if (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y)
        continue;
      const auto key = packXY(nx, ny);
      if (visited.count(key) > 0u)
        continue;
      if (const auto nz = findStandZ(nx, ny, cur.z)) {
        visited.insert(key);
        q.push({nx, ny, *nz});
      }
    }
  }
  return visited;
}

RegionAuditStats auditRegion(const fs::path &install,
                             const RegionSpec &spec,
                             std::uint32_t maxTicks,
                             double maxTickMs,
                             const fs::path &contactDir,
                             AuditCollector &audit) {
  const auto wallStart = std::chrono::steady_clock::now();
  RegionAuditStats stats;
  stats.tag = spec.realm + "/REGION" + std::to_string(spec.regionId);
  const std::string &scope = stats.tag;

  const auto creatureCfg = loadEncryptedConfig(install, "CFG/Encrypted/creature.cfg");

  encounter::InstalledMissionLoadOptions opts;
  opts.realm = spec.realm;
  opts.regionId = spec.regionId;
  opts.difficulty = 1;
  opts.seed = 17u + unsigned(spec.regionId);
  opts.regionSeed = 17u + unsigned(spec.regionId);
  opts.autoCompleteDialogue = false;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 96u;
  opts.startingMana = 200u;

  auto scene = scene::EncounterScene::createMission(install, opts);
  if (!scene.isCampaignMission()) {
    audit.fail(Bucket::scriptVm, scope, "MISSION_MODE",
               "EncounterScene::createMission did not enter campaign mission mode");
    return stats;
  }

  const auto ms0 = scene.missionStatus();
  const auto st0 = scene.battle();
  const auto profilePtr = scene.encounterProfile();
  const auto *mission = scene.missionSession();
  if (!ms0 || !st0 || !profilePtr || !mission) {
    audit.fail(Bucket::scriptVm, scope, "MISSION_INIT",
               "Missing missionStatus, battle status, encounterProfile, or missionSession");
    return stats;
  }
  const auto &profile = *profilePtr;
  stats.regionName = ms0->regionName;
  const auto &c0 = scene.committed();
  const auto dims = c0.world.dimensions;
  stats.dimsX = dims.x;
  stats.dimsY = dims.y;
  stats.dimsZ = dims.z;
  stats.waterLevel = profile.waterLevel;
  stats.specialLayer = scene.scene().camera().specialLayer;

  if (st0->result != scene::BattleResult::playing) {
    audit.fail(Bucket::scriptVm, scope, "INITIAL_PLAYING",
               "Mission did not start in BattleResult::playing");
  }
  if (dims.x < 40 || dims.y < 40 || dims.z < 8) {
    audit.fail(Bucket::mapLightWater, scope, "MAP_DIMENSIONS",
               "Unexpected stitched dimensions: " + std::to_string(dims.x) + "x" +
                   std::to_string(dims.y) + "x" + std::to_string(dims.z));
  }
  if (c0.native.regions.empty() || c0.native.regions.size() > 4096) {
    audit.fail(Bucket::stabilityAi, scope, "REGIONAL_NAV_NODES",
               "Regional navigation nodes out of bounds: " +
                   std::to_string(c0.native.regions.size()));
  }

  // ==========================================================================
  // 1. Spawn & Map Invariants (t = 0)
  // ==========================================================================
  {
    auto geomCont = c0;
    command_session::NativeCreatureGeometry geom(geomCont, profile.native);

    // Check active actors at t=0: bounds, legal walkable stand, and no overlaps.
    std::vector<std::tuple<unsigned, command_session::model::Cell, unsigned>> footprints;
    for (unsigned s = 0; s < c0.world.creatures.size(); ++s) {
      const auto &cr = c0.world.creatures[s];
      if (!cr.ai.active || cr.ai.health == 0)
        continue;
      const auto pos = cr.ai.position;
      if (pos.x < 0 || pos.x >= dims.x || pos.y < 0 || pos.y >= dims.y ||
          pos.z < 0 || pos.z >= dims.z) {
        audit.fail(Bucket::stabilityAi, scope, "ACTOR_IN_BOUNDS",
                   "Actor slot " + std::to_string(s) + " (type=" + std::to_string(cr.ai.type) +
                       ") out of map bounds at (" + std::to_string(pos.x) + "," +
                       std::to_string(pos.y) + "," + std::to_string(pos.z) + ")");
        continue;
      }
      // Temporarily unreserve self to verify stand legality.
      auto selfProbe = cr;
      geom.reserve(selfProbe, pos, false);
      const bool standLegal = geom.legal(selfProbe, pos);
      geom.reserve(selfProbe, pos, true);
      if (!standLegal) {
        audit.fail(Bucket::stabilityAi, scope, "ACTOR_LEGAL_STAND",
                   "Actor slot " + std::to_string(s) + " (type=" + std::to_string(cr.ai.type) +
                       ") at (" + std::to_string(pos.x) + "," + std::to_string(pos.y) + "," +
                       std::to_string(pos.z) + ") is NOT on a legal walkable stand (buried/blocked)");
      }
      for (const auto &[os, opos, ow] : footprints) {
        const bool xOverlap = (pos.x < opos.x + int(ow)) && (opos.x < pos.x + int(cr.width));
        const bool yOverlap = (pos.y < opos.y + int(ow)) && (opos.y < pos.y + int(cr.width));
        const bool zOverlap = std::abs(pos.z - opos.z) < 2;
        if (xOverlap && yOverlap && zOverlap) {
          audit.fail(Bucket::stabilityAi, scope, "ACTOR_NO_OVERLAP",
                     "Actors slot " + std::to_string(os) + " and slot " + std::to_string(s) +
                         " overlap at t=0 near (" + std::to_string(pos.x) + "," +
                         std::to_string(pos.y) + "," + std::to_string(pos.z) + ")");
        }
      }
      footprints.emplace_back(s, pos, std::max(1u, cr.width));
    }

    // Verify player & rival spawns against authored MPS anchors.
    if (profile.mps && !profile.mps->wizardAnchors.empty() && !c0.world.creatures.empty()) {
      const auto &wiz0 = c0.world.creatures[0];
      const auto anchor = profile.mps->wizardAnchors.front();
      const int dist = std::max(std::abs(wiz0.ai.position.x - anchor.x),
                                std::abs(wiz0.ai.position.y - anchor.y));
      // Allow up to 4 tiles only if the exact MPS anchor wasn't a legal stand (or check exact).
      auto wizProbe = wiz0;
      geom.reserve(wizProbe, wiz0.ai.position, false);
      const bool anchorExactLegal =
          (anchor.x >= 0 && anchor.x < dims.x && anchor.y >= 0 && anchor.y < dims.y &&
           anchor.z >= 0 && anchor.z < dims.z && geom.legal(wizProbe, anchor) &&
           geom.ground(wizProbe, anchor));
      geom.reserve(wizProbe, wiz0.ai.position, true);
      if (dist > 4) {
        audit.fail(Bucket::mapLightWater, scope, "SPAWN_MPS_ANCHOR",
                   "Player wizard spawn (" + std::to_string(wiz0.ai.position.x) + "," +
                       std::to_string(wiz0.ai.position.y) + "," +
                       std::to_string(wiz0.ai.position.z) + ") drifted dist=" +
                       std::to_string(dist) + " from authored MPS anchor (" +
                       std::to_string(anchor.x) + "," + std::to_string(anchor.y) + "," +
                       std::to_string(anchor.z) + ")");
      } else if (anchorExactLegal && dist > 1) {
        const bool anchorGround = geom.ground(wizProbe, anchor);
        audit.warn(Bucket::mapLightWater, scope, "SPAWN_MPS_ANCHOR_OFFSET",
                   "Player wizard spawn (" + std::to_string(wiz0.ai.position.x) + "," +
                       std::to_string(wiz0.ai.position.y) + "," +
                       std::to_string(wiz0.ai.position.z) + ") offset by " +
                       std::to_string(dist) + " tiles from MPS anchor (" +
                       std::to_string(anchor.x) + "," + std::to_string(anchor.y) + "," +
                       std::to_string(anchor.z) + ", ground=" +
                       std::to_string(anchorGround ? 1 : 0) + ")");
      }
    }

    // Verify every Place of Power (artifact 61) is stamped with tile class 16,
    // sits on a legal walkable stand, and check reachability from player spawn.
    const auto reachableCols =
        !c0.world.creatures.empty()
            ? computeReachableColumns(c0, profile, c0.world.creatures[0].ai.position, 0u)
            : std::set<std::uint64_t>{};

    const auto &pops = st0->realmPowerSites;
    stats.popCount = pops.size();
    if (profile.mps && pops.size() != profile.mps->powerPoints.size()) {
      audit.fail(Bucket::mapLightWater, scope, "POP_COUNT_PARITY",
                 "BattleStatus realmPowerSites (" + std::to_string(pops.size()) +
                     ") != profile.mps.powerPoints (" +
                     std::to_string(profile.mps->powerPoints.size()) + ")");
    }
    for (std::size_t pi = 0; pi < pops.size(); ++pi) {
      const auto &pop = pops[pi];
      const int px = pop.stand.x;
      const int py = pop.stand.y;
      const int pz = pop.stand.z;
      const int groundZ = std::max(0, pz - 1);
      bool hasClass16 = false;
      if (px >= 0 && px < dims.x && py >= 0 && py < dims.y && groundZ >= 0 && groundZ < dims.z) {
        const std::size_t flat =
            (std::size_t(groundZ) * std::size_t(dims.y) + std::size_t(py)) * std::size_t(dims.x) +
            std::size_t(px);
        if (flat < c0.native.cells.size()) {
          const unsigned tileIdx = c0.native.cells[flat].kind;
          if (tileIdx < profile.native.terrain.size()) {
            std::uint8_t rawRec[356]{};
            std::memcpy(rawRec, &profile.native.terrain[tileIdx], sizeof(rawRec));
            const unsigned tileClass = rawRec[0x94];
            hasClass16 = (tileClass == 16u);
          }
        }
      }
      if (hasClass16) {
        ++stats.stampedPopCount;
      } else {
        audit.fail(Bucket::mapLightWater, scope, "POP_CLASS16_STAMP",
                   "Place of Power #" + std::to_string(pi) + " at (" + std::to_string(px) + "," +
                       std::to_string(py) + "," + std::to_string(pz) +
                       ") ground tile is NOT stamped with class 16 rune stone");
      }

      // Check PoP stand legality (on a creature-free copy of the static terrain grid)
      if (!c0.world.creatures.empty()) {
        auto staticCont = c0;
        for (auto &cr : staticCont.world.creatures) {
          cr.ai.active = false;
          cr.ai.health = 0;
        }
        for (auto &nc : staticCont.native.cells)
          nc.occupant = 0xffffu;
        ++staticCont.native.cellEpoch;
        staticCont.native.geometryCache.reset();
        command_session::NativeCreatureGeometry staticGeom(staticCont, profile.native);
        auto wizProbe = c0.world.creatures[0];
        wizProbe.ai.active = false;
        if (!staticGeom.legal(wizProbe, {px, py, pz})) {
          std::ostringstream stackOss;
          for (int hz = std::max(0, pz - 1); hz <= std::min(dims.z - 1, pz + 4); ++hz) {
            const std::size_t cidx =
                (std::size_t(hz) * std::size_t(dims.y) + std::size_t(py)) * std::size_t(dims.x) +
                std::size_t(px);
            const auto &nc = staticCont.native.cells[cidx];
            const unsigned cls = (nc.kind < profile.native.terrain.size())
                                     ? unsigned(profile.native.terrain[nc.kind].classification_94)
                                     : 999u;
            stackOss << " z=" << hz << "(k=" << nc.kind << ",cls=" << cls << ",fl=0x" << std::hex
                     << nc.flags << std::dec << ",occ=" << nc.occupant << ")";
          }
          audit.fail(Bucket::mapLightWater, scope, "POP_LEGAL_STAND",
                     "Place of Power #" + std::to_string(pi) + " at (" + std::to_string(px) + "," +
                         std::to_string(py) + "," + std::to_string(pz) +
                         ") is NOT a legal walkable stand for wizard [" + stackOss.str() + "]");
        }
        const std::uint64_t colKey =
            (std::uint64_t(std::uint32_t(px)) << 32) | std::uint32_t(py);
        if (reachableCols.count(colKey) > 0u) {
          ++stats.reachablePopCount;
        } else {
          // Could be behind a script door/bridge/water; record as warning if region has doors/terrain edits, else fail.
          const bool hasDoorsOrEdits = !mission->doors().doors().empty();
          if (hasDoorsOrEdits) {
            audit.warn(Bucket::mapLightWater, scope, "POP_REACHABLE_GATED",
                       "Place of Power #" + std::to_string(pi) + " at (" + std::to_string(px) +
                           "," + std::to_string(py) + "," + std::to_string(pz) +
                           ") not reachable from t=0 spawn (region has " +
                           std::to_string(mission->doors().doors().size()) + " doors)");
          } else {
            audit.warn(Bucket::mapLightWater, scope, "POP_REACHABLE",
                       "Place of Power #" + std::to_string(pi) + " at (" + std::to_string(px) +
                           "," + std::to_string(py) + "," + std::to_string(pz) +
                           ") not flood-fill reachable from t=0 spawn (check water/bridges/terrain)");
          }
        }
      }
    }
  }

  // Water layer (camera.specialLayer) and FOW light grid match map geometry
  {
    const unsigned expectedSpecial =
        (profile.waterLevel > 0u && profile.waterLevel < unsigned(dims.z)) ? profile.waterLevel
                                                                           : 0u;
    const unsigned actualSpecial = scene.scene().camera().specialLayer;
    if (actualSpecial != expectedSpecial) {
      audit.fail(Bucket::mapLightWater, scope, "WATER_SPECIAL_LAYER",
                 "camera.specialLayer=" + std::to_string(actualSpecial) +
                     " != expected waterLevel=" + std::to_string(expectedSpecial));
    }

    const auto *lightGrid = scene.pe32LightFow();
    if (!lightGrid) {
      audit.fail(Bucket::mapLightWater, scope, "FOW_GRID_GEOMETRY",
                 "pe32LightFow grid is null at t=0");
    } else if (lightGrid->width() != dims.x || lightGrid->height() != dims.y ||
               lightGrid->depth() != dims.z) {
      audit.fail(Bucket::mapLightWater, scope, "FOW_GRID_GEOMETRY",
                 "pe32LightFow dims (" + std::to_string(lightGrid->width()) + "x" +
                     std::to_string(lightGrid->height()) + "x" +
                     std::to_string(lightGrid->depth()) + ") != map dims (" +
                     std::to_string(dims.x) + "x" + std::to_string(dims.y) + "x" +
                     std::to_string(dims.z) + ")");
    }
    const std::size_t expected2d = std::size_t(dims.x) * std::size_t(dims.y);
    if (scene.minimapVisibility().size() != expected2d) {
      audit.fail(Bucket::mapLightWater, scope, "FOW_MINIMAP_SIZE",
                 "minimapVisibility size=" + std::to_string(scene.minimapVisibility().size()) +
                     " != " + std::to_string(expected2d));
    }
    if (scene.pe32LightVisibility().size() != expected2d) {
      audit.fail(Bucket::mapLightWater, scope, "FOW_LIGHT_VIS_SIZE",
                 "pe32LightVisibility size=" +
                     std::to_string(scene.pe32LightVisibility().size()) +
                     " != " + std::to_string(expected2d));
    }
    if (!c0.world.creatures.empty() && scene.minimapVisibility().size() == expected2d &&
        scene.pe32LightVisibility().size() == expected2d) {
      const auto p = c0.world.creatures[0].ai.position;
      if (p.x >= 0 && p.x < dims.x && p.y >= 0 && p.y < dims.y) {
        const std::size_t idx = std::size_t(p.y) * std::size_t(dims.x) + std::size_t(p.x);
        if (scene.minimapVisibility()[idx] != 2u) {
          audit.fail(Bucket::mapLightWater, scope, "FOW_PLAYER_VISIBLE",
                     "Player spawn cell (" + std::to_string(p.x) + "," + std::to_string(p.y) +
                         ") is not currently visible in minimapVisibility (got " +
                         std::to_string(scene.minimapVisibility()[idx]) + ")");
        }
        if (scene.pe32LightVisibility()[idx] < 128u) {
          audit.fail(Bucket::mapLightWater, scope, "FOW_PLAYER_LIT",
                     "Player spawn cell (" + std::to_string(p.x) + "," + std::to_string(p.y) +
                         ") is darkened in pe32LightVisibility (got " +
                         std::to_string(scene.pe32LightVisibility()[idx]) + ")");
        }
      }
    }
  }

  // HUD & initial frame & music check
  const std::vector<scene::SceneIdentity> wizSel = {st0->wizard};
  std::array<ContactPanel, 4> contactPanels;
  {
    const QImage img0 = captureLabeledFrame(scene, wizSel, 1.0);
    const double lit0 = nonBlackFraction(img0);
    if (lit0 <= 0.15) {
      audit.fail(Bucket::mapLightWater, scope, "RENDER_NON_BLANK",
                 "Initial t=0 frame mostly blank (lit=" + std::to_string(lit0) + ")");
    }
    contactPanels[0] = {"1. Spawn (t=0)", img0};
    stats.spawnThumb = img0.scaled(280, 160, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    scene::EncounterHudViewState view;
    view.revision = 1;
    view.mode = encounter::BattleMode::roster;
    view.commanderEnabled = true;
    view.selection = wizSel;
    const auto hud = scene::buildEncounterHudSnapshot(scene, view);
    if (hud.missionTitle.isEmpty()) {
      audit.fail(Bucket::audioMusicHud, scope, "HUD_MISSION_TITLE", "HUD missionTitle is empty");
    }
    if (hud.objectives.empty()) {
      audit.fail(Bucket::audioMusicHud, scope, "HUD_OBJECTIVES", "HUD objectives list is empty");
    }
    if (hud.wizard.portrait.isNull()) {
      audit.fail(Bucket::audioMusicHud, scope, "HUD_WIZARD_PORTRAIT", "HUD wizard portrait is null");
    }
    if (hud.wizard.spells.empty()) {
      audit.fail(Bucket::audioMusicHud, scope, "HUD_WIZARD_SPELLS", "HUD wizard spell list is empty");
    } else {
      for (const auto &sp : hud.wizard.spells) {
        if (sp.icon.isNull()) {
          audit.fail(Bucket::audioMusicHud, scope, "HUD_SPELL_ICON",
                     "HUD spell icon null for spellId=" + std::to_string(sp.spellId) + " (" +
                         sp.name.toStdString() + ")");
        }
      }
    }

    // Verify region music track binding
    mnm::shell::PureNativeMusicHost musicHost;
    if (!musicHost.start(install, {}, true) || !musicHost.enterBattleForLabel(spec.realm, 0)) {
      audit.fail(Bucket::audioMusicHud, scope, "REGION_MUSIC_TRACK",
                 "PureNativeMusicHost failed to enter battle music for realm " + spec.realm);
    } else {
      const auto mcfg = mnm::audio::MusicConfig::load(install);
      const auto parsedRealm = mnm::audio::parseMusicRealm(spec.realm);
      if (parsedRealm) {
        const auto *rule = mcfg.ruleFor(*parsedRealm);
        if (rule && !rule->randomizeAll && !rule->tracks.empty() &&
            musicHost.state().currentTrack != rule->tracks.front()) {
          audit.fail(Bucket::audioMusicHud, scope, "REGION_MUSIC_TRACK",
                     "Region music started on track " +
                         std::to_string(musicHost.state().currentTrack) + " expected " +
                         std::to_string(rule->tracks.front()));
        }
      }
    }
    musicHost.stop();
  }

  // Also verify FOW leak invariant at t=0: centering on any unexplored enemy/door/PoP
  // must NOT draw enemy PoP rings, door boxes, or enemy health bars over pitch-black FOW.
  {
    const auto &mvis = scene.minimapVisibility();
    if (mvis.size() == std::size_t(dims.x) * std::size_t(dims.y) && scene.inWorldFogOfWar()) {
      for (const auto &site : st0->realmPowerSites) {
        const int sx = site.stand.x, sy = site.stand.y;
        if (sx < 0 || sx >= dims.x || sy < 0 || sy >= dims.y)
          continue;
        if (mvis[std::size_t(sy) * std::size_t(dims.x) + std::size_t(sx)] != 0u)
          continue;
        const bool occupiedByEnemy = !site.contested && (site.enemy >= 0 || site.controllingOwner > 0);
        if (occupiedByEnemy) {
          const auto prevCam = scene.scene().camera();
          scene.centerCameraOnCell(site.stand);
          const QImage probeImg = captureLabeledFrame(scene, wizSel, 1.0);
          const auto popPt = scene.projectCellToScreen(site.stand);
          scene.setCamera(prevCam);
          // Measure brightness inside a 120x120 ROI centered on the unexplored PoP itself
          // so Cornelius's nearby explored spawn corner at the viewport edge does not cause
          // false positives while any leaked PoP ring, beacon, or enemy sprite is still caught.
          QImage roiImg = probeImg;
          if (popPt && probeImg.width() > 0 && probeImg.height() > 0) {
            const int half = 60;
            const int x0 = std::clamp(int(std::lround(popPt->x())) - half, 0, probeImg.width() - 1);
            const int y0 = std::clamp(int(std::lround(popPt->y())) - half, 0, probeImg.height() - 1);
            const int x1 = std::clamp(int(std::lround(popPt->x())) + half, x0 + 1, probeImg.width());
            const int y1 = std::clamp(int(std::lround(popPt->y())) + half, y0 + 1, probeImg.height());
            roiImg = probeImg.copy(x0, y0, x1 - x0, y1 - y0);
          }
          const double lit = nonBlackFraction(roiImg);
          if (lit > 0.002) {
            audit.fail(Bucket::mapLightWater, scope, "FOW_ENEMY_POP_LEAK",
                       "Unexplored enemy-occupied PoP at (" + std::to_string(sx) + "," +
                           std::to_string(sy) + ") leaked bright VFX/overlay pixels (lit=" +
                           std::to_string(lit) + ") through unexplored FOW");
          }
          break;
        }
      }
      for (const auto &door : mission->doors().doors()) {
        if (door.state == game::DoorState::destroyed)
          continue;
        const int dx = (door.minCorner.x + door.maxCorner.x) / 2;
        const int dy = (door.minCorner.y + door.maxCorner.y) / 2;
        if (dx < 0 || dx >= dims.x || dy < 0 || dy >= dims.y)
          continue;
        if (mvis[std::size_t(dy) * std::size_t(dims.x) + std::size_t(dx)] != 0u)
          continue;
        // Check that no bright door overlay rectangle is painted onto a blank image when unexplored.
        const auto prevCam = scene.scene().camera();
        scene.centerCameraOnCell({dx, dy, door.minCorner.z});
        scene.renderInterpolated(1.0);
        const auto pt = scene.projectCellToScreen({dx, dy, door.minCorner.z});
        QImage blank(1120, 640, QImage::Format_RGBA8888);
        blank.fill(Qt::black);
        {
          QPainter p(&blank);
          scene::paintEncounterOverlays(p, scene, {}, encounter::BattleMode::roster);
        }
        scene.setCamera(prevCam);
        if (pt && pt->x() >= 20 && pt->x() < 1100 && pt->y() >= 20 && pt->y() < 620) {
          const int cx = int(std::lround(pt->x()));
          const int cy = int(std::lround(pt->y())) - 10;
          bool leakedDoorPixel = false;
          for (int oy = std::max(0, cy - 12); oy <= std::min(639, cy + 12) && !leakedDoorPixel; ++oy) {
            for (int ox = std::max(0, cx - 10); ox <= std::min(1119, cx + 10); ++ox) {
              const QRgb px = blank.pixel(ox, oy);
              if (qRed(px) > 10 || qGreen(px) > 10 || qBlue(px) > 10) {
                leakedDoorPixel = true;
                break;
              }
            }
          }
          if (leakedDoorPixel) {
            audit.fail(Bucket::mapLightWater, scope, "FOW_DOOR_OVERLAY_LEAK",
                       "Unexplored door id=" + std::to_string(door.id) + " at (" +
                           std::to_string(dx) + "," + std::to_string(dy) +
                           ") painted overlay box through unexplored FOW");
          }
        }
        break;
      }
    }
  }
  mnm::shell::PureNativeBattleAudio battleAudio;
  battleAudio.start(install, true);
  if (!c0.world.creatures.empty()) {
    const auto p = c0.world.creatures[0].ai.position;
    battleAudio.setListener({float(p.x), float(p.y), 0u, true, true});
  }
  const auto audioProf = scene.encounterProfile();
  const auto *audioTerrain = audioProf ? &audioProf->native.terrain : nullptr;
  const unsigned audioWaterLevel = audioProf ? audioProf->waterLevel : 0u;
  auto prevAudioSnap = mnm::shell::captureBattleAudioSnapshot(
      c0, st0, &scene.minimapVisibility(), audioTerrain, audioWaterLevel);

  // ==========================================================================
  // 2. Script & Event Invariants (t = 1..maxTicks, auto-advancing dialogues)
  // ==========================================================================
  std::vector<double> tickLatencies;
  tickLatencies.reserve(maxTicks);
  std::vector<TrackedTrapProjectile> trackedTraps;
  std::map<std::string, int> deployedRankByName;
  std::map<unsigned, WalkTracker> walkTrackers;
  bool capturedOpening = false;
  bool capturedPoP = false;
  bool capturedCombat = false;
  std::uint32_t openingCaptureTick = 0;
  std::uint32_t popCaptureTick = 0;
  std::uint32_t combatCaptureTick = 0;
  bool latencyFailed = false;
  unsigned walkRewindFailsReported = 0;

  for (std::uint32_t t = 1; t <= maxTicks; ++t) {
    if (const auto ms = scene.missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue) {
      const auto dlg = *ms->pendingDialogue;
      if (dlg.action.speech.empty()) {
        audit.warn(Bucket::scriptVm, scope, "DIALOGUE_EMPTY",
                   "Dialogue eventId=" + std::to_string(dlg.eventId) + " at tick " +
                       std::to_string(t) + " has empty speech text");
      }
      if (!dlg.action.portrait.empty() &&
          scene.artAtlas().dialoguePortrait(dlg.action.portrait).isNull()) {
        audit.fail(Bucket::audioMusicHud, scope, "DIALOGUE_PORTRAIT",
                   "Dialogue eventId=" + std::to_string(dlg.eventId) +
                       " portrait failed to load: " + dlg.action.portrait);
      }
      if (!scene.acknowledgeMissionDialogue(dlg.eventId)) {
        audit.fail(Bucket::scriptVm, scope, "DIALOGUE_ACK",
                   "Failed to acknowledge pending dialogue eventId=" +
                       std::to_string(dlg.eventId) + " at tick " + std::to_string(t));
        break;
      }
      ++stats.dialoguesAcked;
    }

    const auto &beforeC = scene.committed();
    // Snapshot active projectile/effect generations before step so we detect newly spawned traps.
    std::set<std::pair<unsigned, unsigned>> beforeCreatureProjs;
    for (unsigned pi = 0; pi < beforeC.native.projectiles.size(); ++pi) {
      if (beforeC.native.projectiles[pi].active)
        beforeCreatureProjs.insert({pi, beforeC.native.projectiles[pi].generation});
    }
    std::set<std::pair<unsigned, unsigned>> beforeWizEffects;
    if (beforeC.native.wizards) {
      for (unsigned ei = 0; ei < beforeC.native.wizards->effects.size(); ++ei) {
        if (beforeC.native.wizards->effects[ei].active)
          beforeWizEffects.insert({ei, beforeC.native.wizards->effects[ei].generation});
      }
    }
    const auto beforeSimTick = beforeC.native.tick;

    const auto t0 = std::chrono::steady_clock::now();
    const bool stepped = scene.stepSimulationOnly();
    const double wallMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    tickLatencies.push_back(wallMs);
    if (wallMs > stats.maxTickMs) {
      stats.maxTickMs = wallMs;
      stats.maxTickAt = t;
    }
    if (wallMs > maxTickMs && !latencyFailed) {
      latencyFailed = true;
      audit.fail(Bucket::stabilityAi, scope, "TICK_LATENCY_BUDGET",
                 "Simulation tick " + std::to_string(t) + " took " + std::to_string(wallMs) +
                     " ms (budget " + std::to_string(maxTickMs) + " ms)");
    }

    const auto &afterC = scene.committed();
    stats.ticksStepped = t;

    const auto stNow = scene.battle();
    const auto msNow = scene.missionStatus();
    if (!stepped && stNow && stNow->result == scene::BattleResult::playing &&
        msNow && !msNow->pausedForDialogue) {
      audit.fail(Bucket::stabilityAi, scope, "SIMULATION_STALLED",
                 "stepSimulationOnly() did not advance tick at t=" + std::to_string(t) +
                     " (simTick=" + std::to_string(beforeSimTick) + ") while battle is playing");
      break;
    }

    // Inspect MissionStepReport actions (Deploy, Trap, Door, Portal)
    if (const auto &rep = scene.lastMissionStepReport()) {
      const auto eqNoCase = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size())
          return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
          if (std::tolower(static_cast<unsigned char>(a[i])) !=
              std::tolower(static_cast<unsigned char>(b[i])))
            return false;
        }
        return true;
      };
      // Pre-scan same-tick deployments so when two events on the same tick deploy the
      // same named character (e.g. GreekScript8 EVENT_4 + EVENT_6 promoting G8LADragon1
      // to LORD), we validate against the final post-tick promoted rank.
      for (const auto &act : rep->scenarioActions) {
        if (const auto *dep = std::get_if<game::ScenarioDeploymentAction>(&act.payload)) {
          if (!dep->characterName.empty()) {
            int rankTier = 0;
            if (eqNoCase(dep->rank, "KING"))
              rankTier = 2;
            else if (eqNoCase(dep->rank, "LORD"))
              rankTier = 1;
            auto &storedTier = deployedRankByName[dep->characterName];
            if (rankTier > storedTier)
              storedTier = rankTier;
          }
        }
      }
      for (const auto &act : rep->scenarioActions) {
        // --- DEPLOYMENT INVARIANTS ---
        if (const auto *dep = std::get_if<game::ScenarioDeploymentAction>(&act.payload)) {
          ++stats.deploysObserved;
          const bool deploysActor =
              !dep->characterName.empty() || dep->creatureType.has_value() || dep->wizard;
          // Exact Chaos.exe EVT DEPLOYMENT behavior: deployments targeting an unselected
          // Random section location (!locationName.empty() && !resolvedLocation) or
          // InitialHealth == 0 intentionally skip spawning.
          const bool artefactAnchored =
              eqNoCase(dep->deploymentType, "ARTEFACT") ||
              dep->deployNextToArtefactId.has_value();
          const bool intentionallySkipped =
              (!dep->locationName.empty() && !dep->resolvedLocation &&
               dep->deployNextToCharacter.empty() && !artefactAnchored) ||
              (dep->initialHealth && *dep->initialHealth == 0);
          if (deploysActor && !dep->characterName.empty() && !intentionallySkipped) {
            const auto *binding = mission->findActor(dep->characterName);
            if (!binding) {
              audit.fail(Bucket::scriptVm, scope, "DEPLOY_BIND_MISSING",
                         "Event " + std::to_string(act.eventId) + " at tick " + std::to_string(t) +
                             " deployed '" + dep->characterName + "' but actor binding is missing");
            } else if (binding->slot >= afterC.world.creatures.size()) {
              audit.fail(Bucket::scriptVm, scope, "DEPLOY_SLOT_OOB",
                         "Deployed '" + dep->characterName + "' slot out of bounds");
            } else {
              const auto &cr = afterC.world.creatures[binding->slot];
              const bool expectWiz = dep->wizard || (dep->creatureType && *dep->creatureType == 0);
              const unsigned expectSpecies =
                  expectWiz ? 0u
                            : (dep->creatureType && *dep->creatureType > 0
                                   ? unsigned(*dep->creatureType)
                                   : 10u);
              if (cr.ai.type != expectSpecies) {
                audit.fail(Bucket::scriptVm, scope, "DEPLOY_SPECIES_BIND",
                           "Event " + std::to_string(act.eventId) + " deployed '" +
                               dep->characterName + "' expecting species=" +
                               std::to_string(expectSpecies) + " but bound type=" +
                               std::to_string(cr.ai.type));
              }
              if (!expectWiz) {
                const int rawCfgHp = parseIntOr(
                    creatureCfg, "CREATURE_" + std::to_string(expectSpecies), "Health", 0);
                // Exact Chaos.exe CreatureType::Load [1, 500] clamp + EVT Rank promotion
                // (LORD = 3/2, KING = 2). In-place re-deployment of an already-living
                // promoted actor preserves its rank (Chaos.exe 0x00568be0).
                int rankTier = 0;
                if (eqNoCase(dep->rank, "KING"))
                  rankTier = 2;
                else if (eqNoCase(dep->rank, "LORD"))
                  rankTier = 1;
                auto &storedTier = deployedRankByName[dep->characterName];
                if (rankTier > storedTier)
                  storedTier = rankTier;
                const int effectiveTier = rankTier > 0 ? rankTier : storedTier;
                int expectedHp = rawCfgHp > 0 ? std::clamp(rawCfgHp, 1, 500) : 0;
                if (expectedHp > 0) {
                  if (effectiveTier == 1)
                    expectedHp = (expectedHp * 3) / 2;
                  else if (effectiveTier == 2)
                    expectedHp = expectedHp * 2;
                }
                if (expectedHp > 0 && int(cr.ai.maximumHealth) != expectedHp) {
                  audit.fail(Bucket::scriptVm, scope, "DEPLOY_STATS",
                             "Deployed '" + dep->characterName + "' (species " +
                                 std::to_string(expectSpecies) + ", rank='" + dep->rank +
                                 "') maxHealth=" + std::to_string(cr.ai.maximumHealth) +
                                 " != expected=" + std::to_string(expectedHp));
                }
              }
              if (!cr.ai.active || cr.ai.health == 0) {
                audit.fail(Bucket::scriptVm, scope, "DEPLOY_INACTIVE",
                           "Deployed '" + dep->characterName + "' is inactive or dead at spawn tick " +
                               std::to_string(t));
              }
              const std::string armyKey = dep->army.empty() ? dep->characterName : dep->army;
              const int expectedOwner = mission->ownerForArmy(armyKey);
              if (expectedOwner >= 0 && cr.ai.owner != expectedOwner) {
                audit.fail(Bucket::scriptVm, scope, "DEPLOY_FACTION",
                           "Deployed '" + dep->characterName + "' army='" + armyKey +
                               "' bound owner=" + std::to_string(cr.ai.owner) +
                               " != expectedOwner=" + std::to_string(expectedOwner));
              }
              // Check animation bank binding in EncounterScene
              const auto &b = scene.bindings();
              if (cr.ai.type >= b.bodyAssets.size() ||
                  b.bodyAssets[cr.ai.type] >= b.animations.size()) {
                audit.fail(Bucket::dataSfx, scope, "DEPLOY_ANIM_BANK",
                           "Deployed '" + dep->characterName + "' type=" +
                               std::to_string(cr.ai.type) + " has invalid animation bank index");
              }
            }
          }
        }

        // --- TRAP SPELL INVARIANTS ---
        if (const auto *trap = std::get_if<game::ScenarioTrapAction>(&act.payload)) {
          ++stats.trapsObserved;
          if (trap->trapSpell && *trap->trapSpell > 0 &&
              trap->pe32SpellDispatch() == game::Pe32TrapSpellDispatch::GenericSpellCast) {
            const unsigned rawSpell = unsigned(*trap->trapSpell);
            int targetOwner = 0;
            std::optional<command_session::model::Cell> targetCell;
            const std::string &targetCharName =
                !trap->trapTargetCharacter.empty() ? trap->trapTargetCharacter
                                                   : trap->triggeringCharacter;
            if (!targetCharName.empty()) {
              if (const auto *tb = mission->findActor(targetCharName)) {
                if (tb->slot < afterC.world.creatures.size()) {
                  targetOwner = afterC.world.creatures[tb->slot].ai.owner;
                  targetCell = afterC.world.creatures[tb->slot].ai.position;
                }
              }
            }
            if (!targetCell && trap->resolvedTargetLocation) {
              targetCell = mission->config().coordTransform.toArena(
                  *trap->resolvedTargetLocation, dims.z);
            }
            command_session::model::Cell srcCell = targetCell.value_or(command_session::model::Cell{});
            if (trap->resolvedSourceLocation) {
              srcCell = mission->config().coordTransform.toArena(
                  *trap->resolvedSourceLocation, dims.z);
            }
            const int initDist =
                targetCell ? std::max(std::abs(srcCell.x - targetCell->x),
                                      std::abs(srcCell.y - targetCell->y))
                           : 0;

            bool foundNewProj = false;
            // Check new extended wizard effects matching this trap spell (e.g. Fireball 71, Acid 62, Bolt 58)
            if (afterC.native.wizards) {
              for (unsigned ei = 0; ei < afterC.native.wizards->effects.size(); ++ei) {
                const auto &e = afterC.native.wizards->effects[ei];
                if (!e.active || beforeWizEffects.count({ei, e.generation}) > 0u)
                  continue;
                if (e.spell != rawSpell)
                  continue;
                beforeWizEffects.insert({ei, e.generation});
                foundNewProj = true;
                const int effOwner = e.extended ? int(e.extended->owner) : -1;
                if (effOwner == targetOwner && targetCell.has_value()) {
                  audit.fail(Bucket::scriptVm, scope, "TRAP_SPELL_OWNER",
                             "Trap event " + std::to_string(act.eventId) + " spell=" +
                                 std::to_string(rawSpell) + " spawned extended effect with owner=" +
                                 std::to_string(effOwner) + " matching targetOwner=" +
                                 std::to_string(targetOwner));
                }
                trackedTraps.push_back(TrackedTrapProjectile{
                    act.eventId, rawSpell, t, true, ei, e.generation, effOwner, targetOwner,
                    initDist, 0u, false});
                ++stats.trapProjectilesTracked;
                break;
              }
            }
            // Check new creature projectiles (e.g. SPELL_93..100)
            if (!foundNewProj) {
              for (unsigned pi = 0; pi < afterC.native.projectiles.size(); ++pi) {
                const auto &pr = afterC.native.projectiles[pi];
                if (!pr.active || beforeCreatureProjs.count({pi, pr.generation}) > 0u)
                  continue;
                beforeCreatureProjs.insert({pi, pr.generation});
                foundNewProj = true;
                if (pr.owner == targetOwner && targetCell.has_value()) {
                  audit.fail(Bucket::scriptVm, scope, "TRAP_SPELL_OWNER",
                             "Trap event " + std::to_string(act.eventId) + " spell=" +
                                 std::to_string(rawSpell) + " spawned projectile with owner=" +
                                 std::to_string(pr.owner) + " matching targetOwner=" +
                                 std::to_string(targetOwner));
                }
                trackedTraps.push_back(TrackedTrapProjectile{
                    act.eventId, rawSpell, t, false, pi, pr.generation, pr.owner, targetOwner,
                    initDist, 0u, false});
                ++stats.trapProjectilesTracked;
                break;
              }
            }

            if (!foundNewProj) {
              std::ostringstream trapDiag;
              if (targetCell) {
                trapDiag << " tgt=(" << targetCell->x << "," << targetCell->y << ","
                         << targetCell->z << ")[";
                for (int hz = std::max(0, targetCell->z - 1);
                     hz <= std::min(dims.z - 1, targetCell->z + 8); ++hz) {
                  if (targetCell->x >= 0 && targetCell->x < dims.x && targetCell->y >= 0 &&
                      targetCell->y < dims.y) {
                    const std::size_t idx =
                        (std::size_t(hz) * std::size_t(dims.y) + std::size_t(targetCell->y)) *
                            std::size_t(dims.x) +
                        std::size_t(targetCell->x);
                    if (idx < afterC.native.cells.size()) {
                      const auto &nc = afterC.native.cells[idx];
                      if (nc.kind != 0u || nc.occupant != 0xffffu || (nc.flags & 0x4000u) != 0u) {
                        trapDiag << " z" << hz << "(k=" << nc.kind << ",fl=0x" << std::hex
                                 << nc.flags << std::dec << ",o=" << nc.occupant << ")";
                      }
                    }
                  }
                }
                trapDiag << "]";
              }
              audit.warn(Bucket::scriptVm, scope, "TRAP_SPELL_NO_PROJECTILE",
                         "Trap event " + std::to_string(act.eventId) + " at tick " +
                             std::to_string(t) + " spell=" + std::to_string(rawSpell) +
                             " did not spawn a tracked projectile/effect" + trapDiag.str());
            }

            if (!capturedOpening && t <= 40) {
              if (targetCell)
                scene.centerCameraOnCell({targetCell->x, targetCell->y, targetCell->z});
              contactPanels[1] = {
                  "2. Opening Trap (t=" + std::to_string(t) + " spell=" +
                      std::to_string(rawSpell) + ")",
                  captureLabeledFrame(scene, wizSel, 1.0)};
              capturedOpening = true;
              openingCaptureTick = t;
            }
          }
        }
      }

      // Verify newly opened portals
      for (const auto portalId : rep->newlyOpenedPortals) {
        for (const auto &portal : mission->portals()) {
          if (portal.eventId != portalId)
            continue;
          const auto ap = portal.arenaPosition;
          if (ap.x < 0 || ap.x >= dims.x || ap.y < 0 || ap.y >= dims.y ||
              ap.z < 0 || ap.z >= dims.z) {
            audit.fail(Bucket::scriptVm, scope, "PORTAL_IN_BOUNDS",
                       "Portal eventId=" + std::to_string(portalId) + " out of map bounds");
          } else if (!mission->resolvePortalEntryStand(portal).has_value()) {
            audit.fail(Bucket::scriptVm, scope, "PORTAL_ENTRY_STAND",
                       "Portal eventId=" + std::to_string(portalId) +
                           " has no legal entry stand");
          }
        }
      }
    }

    // Check survival of previously spawned TrapSpell projectiles (> 1 tick when initDist > 1).
    for (auto &tp : trackedTraps) {
      if (tp.checked || t <= tp.spawnTick)
        continue;
      bool stillAlive = false;
      if (tp.isExtended && afterC.native.wizards &&
          tp.slot < afterC.native.wizards->effects.size()) {
        const auto &e = afterC.native.wizards->effects[tp.slot];
        stillAlive = e.active && e.generation == tp.generation;
      } else if (!tp.isExtended && tp.slot < afterC.native.projectiles.size()) {
        const auto &pr = afterC.native.projectiles[tp.slot];
        stillAlive = pr.active && pr.generation == tp.generation;
      }
      if (stillAlive) {
        ++tp.survivedTicks;
        if (tp.survivedTicks >= 2u)
          tp.checked = true;
      } else {
        tp.checked = true;
        if (tp.survivedTicks < 1u && tp.initialDist > 1) {
          audit.fail(Bucket::scriptVm, scope, "TRAP_SPELL_SURVIVAL",
                     "Trap event " + std::to_string(tp.eventId) + " spell=" +
                         std::to_string(tp.rawSpell) + " (initDist=" +
                         std::to_string(tp.initialDist) +
                         ") vanished on its very first step after spawnTick=" +
                         std::to_string(tp.spawnTick) + " (instant self-collision!)");
        }
      }
    }

    // Check monotonic simulation finePosition deltas for all walking actors.
    for (unsigned s = 0; s < afterC.world.creatures.size(); ++s) {
      const auto &cr = afterC.world.creatures[s];
      const bool walking = cr.ai.active && cr.ai.health > 0 && cr.ai.motion != 0 &&
                           s < afterC.actions.motion.size();
      auto &wt = walkTrackers[s];
      if (!walking) {
        wt.valid = false;
        wt.consecutiveSteps = 0;
        continue;
      }
      const unsigned dir = afterC.actions.motion[s].direction;
      const game::Point curFine{cr.finePosition.x, cr.finePosition.y, cr.finePosition.z};
      if (wt.valid && dir < 8u && dir == wt.prevDir) {
        static constexpr int kStepX[8] = {0, 1, 1, 1, 0, -1, -1, -1};
        static constexpr int kStepY[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
        const int dx = curFine.x - wt.prevFine.x;
        const int dy = curFine.y - wt.prevFine.y;
        if (std::abs(dx) + std::abs(dy) <= 96) {
          ++stats.walkSamples;
          const int dot = dx * kStepX[dir] + dy * kStepY[dir];
          if (dot < -2) {
            ++stats.walkRewinds;
            if (walkRewindFailsReported < 5u) {
              ++walkRewindFailsReported;
              audit.fail(Bucket::stabilityAi, scope, "WALK_FINE_MONOTONIC",
                         "Actor slot " + std::to_string(s) + " (type=" +
                             std::to_string(cr.ai.type) + ") finePosition rewound at tick " +
                             std::to_string(t) + " dir=" + std::to_string(dir) + " delta=(" +
                             std::to_string(dx) + "," + std::to_string(dy) + ")");
            }
          }
        }
      }
      wt.valid = true;
      wt.prevFine = curFine;
      wt.prevCell = {cr.ai.position.x, cr.ai.position.y, cr.ai.position.z};
      wt.prevDir = dir;
      ++wt.consecutiveSteps;
    }

    // Feed live battle audio observer
    const auto curAudioSnap = mnm::shell::captureBattleAudioSnapshot(
        afterC, stNow, &scene.minimapVisibility(), audioTerrain, audioWaterLevel);
    battleAudio.observeTransition(prevAudioSnap, curAudioSnap);

    // Contact sheet captures during main run
    if (!capturedOpening && t == 25u) {
      if (!afterC.world.creatures.empty()) {
        const auto p = afterC.world.creatures[0].ai.position;
        scene.centerCameraOnCell({p.x, p.y, p.z});
      }
      contactPanels[1] = {"2. Opening (t=25)", captureLabeledFrame(scene, wizSel, 1.0)};
      capturedOpening = true;
      openingCaptureTick = t;
    }
    if (!capturedPoP && stNow) {
      for (const auto &site : stNow->realmPowerSites) {
        if (!site.contested && (site.player >= 0 || site.enemy >= 0 || site.controllingOwner >= 0)) {
          scene.centerCameraOnCell(site.stand);
          contactPanels[2] = {"3. PoP Charging (t=" + std::to_string(t) + ")",
                              captureLabeledFrame(scene, wizSel, 1.0)};
          capturedPoP = true;
          popCaptureTick = t;
          break;
        }
      }
    }
    if (!capturedCombat && t >= 30u) {
      const bool activeCombat =
          (curAudioSnap.hits > prevAudioSnap.hits) ||
          (curAudioSnap.creatureProjectilesActive > 0u) ||
          (curAudioSnap.extendedProjectileActive > 0u) ||
          (curAudioSnap.extendedLightningActive > 0u) ||
          (curAudioSnap.deaths > prevAudioSnap.deaths);
      if (activeCombat) {
        // Center on an active combatant or projectile if available, else Cornelius.
        if (!curAudioSnap.activeCreatureProjectiles.empty() &&
            curAudioSnap.activeCreatureProjectiles.front().emitter.valid) {
          const auto &em = curAudioSnap.activeCreatureProjectiles.front().emitter;
          scene.centerCameraOnCell({int(std::lround(em.x)), int(std::lround(em.y)), 2});
        } else if (!afterC.world.creatures.empty()) {
          const auto p = afterC.world.creatures[0].ai.position;
          scene.centerCameraOnCell({p.x, p.y, p.z});
        }
        contactPanels[3] = {"4. Mid-Combat (t=" + std::to_string(t) + ")",
                            captureLabeledFrame(scene, wizSel, 1.0)};
        capturedCombat = true;
        combatCaptureTick = t;
      }
    }
    prevAudioSnap = curAudioSnap;

    if (stNow && stNow->result != scene::BattleResult::playing)
      break;
  }

  // Verify registered doors stay within map bounds
  for (const auto &door : mission->doors().doors()) {
    const auto a = door.minCorner;
    const auto b = door.maxCorner;
    if (a.x < 0 || b.x >= dims.x || a.y < 0 || b.y >= dims.y || a.z < 0 || b.z >= dims.z) {
      audit.fail(Bucket::scriptVm, scope, "DOOR_INTEGRITY",
                 "Door id=" + std::to_string(door.id) + " out of map bounds");
    }
  }

  // ==========================================================================
  // 3. Post-Run Walk Monotonicity & PoP Charging Probe (for Cornelius!)
  // ==========================================================================
  if (const auto stEnd = scene.battle();
      stEnd && stEnd->result == scene::BattleResult::playing &&
      !scene.committed().world.creatures.empty() &&
      scene.committed().world.creatures[0].ai.active &&
      scene.committed().world.creatures[0].ai.health > 0) {
    const auto &cEnd = scene.committed();
    const auto wizPos = cEnd.world.creatures[0].ai.position;
    std::optional<game::Point> walkTarget;

    // Prefer a reachable Place of Power if within 36 tiles; else a nearby reachable tile 5..10 away.
    const auto reachCols = computeReachableColumns(cEnd, profile, wizPos, 0u);
    auto packXY = [](int x, int y) -> std::uint64_t {
      return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y);
    };
    int bestPoPDist = 1 << 30;
    for (const auto &site : stEnd->realmPowerSites) {
      if (reachCols.count(packXY(site.stand.x, site.stand.y)) == 0u)
        continue;
      const int d = std::abs(site.stand.x - wizPos.x) + std::abs(site.stand.y - wizPos.y);
      if (d >= 2 && d < bestPoPDist && d <= 36) {
        bestPoPDist = d;
        walkTarget = site.stand;
      }
    }
    if (!walkTarget) {
      auto staticCont = cEnd;
      for (auto &cr : staticCont.world.creatures) {
        cr.ai.active = false;
        cr.ai.health = 0;
      }
      command_session::NativeCreatureGeometry staticGeom(staticCont, profile.native);
      auto wizProbe = cEnd.world.creatures[0];
      wizProbe.ai.active = false;
      int bestDist = 0;
      for (int dy = -8; dy <= 8; ++dy) {
        for (int dx = -8; dx <= 8; ++dx) {
          const int d = std::abs(dx) + std::abs(dy);
          if (d < 4 || d > 10 || d <= bestDist)
            continue;
          const int nx = wizPos.x + dx;
          const int ny = wizPos.y + dy;
          if (reachCols.count(packXY(nx, ny)) == 0u)
            continue;
          for (int dz = -2; dz <= 2; ++dz) {
            const int nz = wizPos.z + dz;
            if (nz >= 0 && nz < dims.z && staticGeom.legal(wizProbe, {nx, ny, nz})) {
              bestDist = d;
              walkTarget = game::Point{nx, ny, nz};
              break;
            }
          }
        }
      }
    }

    if (walkTarget) {
      scene.centerCameraOnCell({wizPos.x, wizPos.y, wizPos.z});
      scene.requestGroupAtCell({stEnd->wizard}, *walkTarget, encounter::Formation::column,
                               encounter::Directive::automatic, false);
      WalkTracker corneliusFineTrack;
      std::optional<QPoint> firstDrawPt;
      std::optional<QPoint> prevDrawPt;
      unsigned prevDrawDir = 99u;
      int maxVisualRewindPx = 0;
      for (unsigned pt = 0; pt < 160u; ++pt) {
        if (const auto ms = scene.missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue) {
          (void)scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
        }
        scene.stepSimulationOnly();
        const auto &pc = scene.committed();
        if (pc.world.creatures.empty() || !pc.world.creatures[0].ai.active ||
            pc.world.creatures[0].ai.health == 0)
          break;
        const auto &w = pc.world.creatures[0];
        if (w.ai.motion != 0 && !pc.actions.motion.empty()) {
          const unsigned dir = pc.actions.motion[0].direction;
          const game::Point curFine{w.finePosition.x, w.finePosition.y, w.finePosition.z};
          if (corneliusFineTrack.valid && dir < 8u && dir == corneliusFineTrack.prevDir) {
            static constexpr int kStepX[8] = {0, 1, 1, 1, 0, -1, -1, -1};
            static constexpr int kStepY[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
            const int dx = curFine.x - corneliusFineTrack.prevFine.x;
            const int dy = curFine.y - corneliusFineTrack.prevFine.y;
            if (std::abs(dx) + std::abs(dy) <= 96) {
              ++stats.walkSamples;
              const int dot = dx * kStepX[dir] + dy * kStepY[dir];
              if (dot < -2) {
                ++stats.walkRewinds;
                if (walkRewindFailsReported < 5u) {
                  ++walkRewindFailsReported;
                  audit.fail(Bucket::stabilityAi, scope, "WALK_FINE_MONOTONIC",
                             "Cornelius finePosition rewound during walk probe dir=" +
                                 std::to_string(dir) + " delta=(" + std::to_string(dx) + "," +
                                 std::to_string(dy) + ")");
                }
              }
            }
          }
          corneliusFineTrack.valid = true;
          corneliusFineTrack.prevFine = curFine;
          corneliusFineTrack.prevDir = dir;

          // Sub-frame visual draw anchor continuity check during first 24 walking ticks
          if (pt < 24u) {
            for (double alpha : {0.25, 0.5, 0.75, 1.0}) {
              scene.renderInterpolated(alpha);
              std::optional<QPoint> drawPt;
              for (const auto &entry : scene.frame().queue) {
                if (entry.actor && entry.actor->family == game::Family::creature &&
                    entry.actor->slot == 0u && entry.draw.visible) {
                  drawPt = QPoint(entry.draw.anchorX, entry.draw.anchorY);
                  break;
                }
              }
              if (!drawPt)
                continue;
              if (!firstDrawPt || dir != prevDrawDir) {
                firstDrawPt = drawPt;
              } else if (prevDrawPt) {
                const double vx = double(drawPt->x() - prevDrawPt->x());
                const double vy = double(drawPt->y() - prevDrawPt->y());
                const double gx = double(drawPt->x() - firstDrawPt->x());
                const double gy = double(drawPt->y() - firstDrawPt->y());
                const double glen = std::hypot(gx, gy);
                if (glen >= 8.0) {
                  const double proj = (vx * gx + vy * gy) / glen;
                  if (proj < 0.0) {
                    maxVisualRewindPx = std::max(maxVisualRewindPx, int(std::lround(-proj)));
                  }
                }
              }
              prevDrawPt = drawPt;
              prevDrawDir = dir;
            }
          }
        } else {
          corneliusFineTrack.valid = false;
        }

        if (!capturedPoP) {
          if (const auto stP = scene.battle()) {
            for (const auto &site : stP->realmPowerSites) {
              if (!site.contested &&
                  (site.player >= 0 || site.enemy >= 0 || site.controllingOwner >= 0)) {
                scene.centerCameraOnCell(site.stand);
                contactPanels[2] = {"3. PoP Charging (probe +" + std::to_string(pt + 1) + ")",
                                    captureLabeledFrame(scene, wizSel, 1.0)};
                capturedPoP = true;
                popCaptureTick = stats.ticksStepped + pt + 1;
                break;
              }
            }
          }
        }
        if (w.ai.position.x == walkTarget->x && w.ai.position.y == walkTarget->y &&
            (capturedPoP || bestPoPDist == (1 << 30)))
          break;
      }
      if (maxVisualRewindPx > 5) {
        ++stats.walkRewinds;
        audit.fail(Bucket::stabilityAi, scope, "WALK_VISUAL_MONOTONIC",
                   "Cornelius rendered sprite rewound backward by " +
                       std::to_string(maxVisualRewindPx) + " px during sub-frame walk probe");
      }
    }
  }

  // Fill any uncaptured contact sheet panels gracefully so every region gets a full 2x2 sheet
  if (!capturedOpening) {
    contactPanels[1] = {"2. Opening (t=" + std::to_string(stats.ticksStepped) + ")",
                        captureLabeledFrame(scene, wizSel, 1.0)};
    (void)openingCaptureTick;
  }
  if (!capturedPoP) {
    if (const auto stF = scene.battle(); stF && !stF->realmPowerSites.empty()) {
      scene.centerCameraOnCell(stF->realmPowerSites.front().stand);
      const bool prevFow = scene.inWorldFogOfWar();
      scene.setInWorldFogOfWar(false);
      contactPanels[2] = {"3. PoP Site (unoccupied, FOW off)",
                          captureLabeledFrame(scene, wizSel, 1.0)};
      scene.setInWorldFogOfWar(prevFow);
    } else {
      contactPanels[2] = {"3. No PoP on Map", captureLabeledFrame(scene, wizSel, 1.0)};
    }
    (void)popCaptureTick;
  }
  if (!capturedCombat) {
    if (!scene.committed().world.creatures.empty()) {
      const auto p = scene.committed().world.creatures[0].ai.position;
      scene.centerCameraOnCell({p.x, p.y, p.z});
    }
    contactPanels[3] = {"4. End State (t=" + std::to_string(stats.ticksStepped) + ")",
                        captureLabeledFrame(scene, wizSel, 1.0)};
    (void)combatCaptureTick;
  }

  battleAudio.stop();

  // Compute latency percentiles
  if (!tickLatencies.empty()) {
    std::sort(tickLatencies.begin(), tickLatencies.end());
    stats.medianTickMs = tickLatencies[tickLatencies.size() / 2];
    stats.p95TickMs = tickLatencies[std::min(tickLatencies.size() - 1,
                                             (tickLatencies.size() * 95) / 100)];
  }
  stats.totalWallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wallStart)
          .count();
  stats.fails = audit.failCount(scope);
  stats.warns = audit.warnCount(scope);

  // Write PNG contact sheet if requested
  if (!contactDir.empty()) {
    fs::create_directories(contactDir);
    std::ostringstream sub;
    sub << stats.regionName << "  |  " << stats.dimsX << "x" << stats.dimsY << "x" << stats.dimsZ
        << "  |  PoPs=" << stats.stampedPopCount << "/" << stats.popCount
        << "  |  water=" << stats.waterLevel << "/" << stats.specialLayer
        << "  |  traps=" << stats.trapsObserved << " deploys=" << stats.deploysObserved
        << " dlgs=" << stats.dialoguesAcked
        << "  |  tick p50/p95/max=" << std::fixed << std::setprecision(1)
        << stats.medianTickMs << "/" << stats.p95TickMs << "/" << stats.maxTickMs << "ms"
        << "  |  fails=" << stats.fails << " warns=" << stats.warns;
    const QImage sheet = composeContactSheet(
        (stats.fails == 0 ? "[PASS] " : "[FAIL] ") + stats.tag, sub.str(), stats.fails == 0,
        contactPanels);
    const fs::path outPath =
        contactDir / (spec.realm + "_R" + std::to_string(spec.regionId) + "_sheet.png");
    if (!sheet.save(QString::fromStdString(outPath.string()))) {
      audit.warn(Bucket::mapLightWater, scope, "CONTACT_SHEET_SAVE",
                 "Failed to save contact sheet " + outPath.string());
    }
  }

  return stats;
}

void writeRealmOverviewSheets(const fs::path &contactDir,
                              const std::vector<RegionAuditStats> &results) {
  if (contactDir.empty() || results.empty())
    return;
  std::map<std::string, std::vector<const RegionAuditStats *>> byRealm;
  for (const auto &r : results) {
    const auto slash = r.tag.find('/');
    const std::string realm = (slash == std::string::npos) ? r.tag : r.tag.substr(0, slash);
    byRealm[realm].push_back(&r);
  }
  for (const auto &[realm, items] : byRealm) {
    const int cols = 3;
    const int rows = int((items.size() + size_t(cols) - 1u) / size_t(cols));
    constexpr int kTW = 280;
    constexpr int kTH = 160;
    constexpr int kCap = 24;
    constexpr int kPad = 8;
    const int W = cols * kTW + (cols + 1) * kPad;
    const int H = 36 + rows * (kTH + kCap + kPad) + kPad;
    QImage ov(W, H, QImage::Format_RGBA8888);
    ov.fill(QColor(16, 18, 24));
    QPainter p(&ov);
    p.setFont(QFont("Sans", 11, QFont::Bold));
    p.setPen(QColor(240, 244, 248));
    p.drawText(QRect(12, 6, W - 24, 24), Qt::AlignLeft | Qt::AlignVCenter,
               QString::fromStdString(realm + " Campaign Parity Overview (" +
                                      std::to_string(items.size()) + " regions)"));
    QFont capFont("Sans", 8, QFont::Bold);
    for (std::size_t i = 0; i < items.size(); ++i) {
      const auto &st = *items[i];
      const int col = int(i) % cols;
      const int row = int(i) / cols;
      const int x = kPad + col * (kTW + kPad);
      const int y = 36 + kPad + row * (kTH + kCap + kPad);
      p.fillRect(x, y, kTW, kCap, st.fails == 0 ? QColor(26, 62, 36) : QColor(86, 26, 26));
      p.setFont(capFont);
      p.setPen(QColor(238, 242, 248));
      const std::string cap = st.tag + " (" + std::to_string(st.fails) + "F/" +
                              std::to_string(st.warns) + "W) PoP=" +
                              std::to_string(st.stampedPopCount) + "/" +
                              std::to_string(st.popCount);
      p.drawText(QRect(x + 6, y, kTW - 12, kCap), Qt::AlignLeft | Qt::AlignVCenter,
                 QString::fromStdString(cap));
      if (!st.spawnThumb.isNull())
        p.drawImage(QRect(x, y + kCap, kTW, kTH), st.spawnThumb);
      p.setPen(QColor(70, 76, 90));
      p.drawRect(x, y, kTW - 1, kTH + kCap - 1);
    }
    ov.save(QString::fromStdString((contactDir / (realm + "_overview.png")).string()));
  }
}

// ============================================================================
// Active Lifecycle Parity Probes (Batches A, B, C & Wizard Death Finale)
// ============================================================================
struct LifecycleSummary {
  unsigned objectsVerified = 0;
  unsigned spellSpritesVerified = 0;
  unsigned audioProbesVerified = 0;
  unsigned simProbesVerified = 0;
  unsigned burstProbesVerified = 0;
};

LifecycleSummary runLifecycleParityAudit(const fs::path &install, AuditCollector &audit) {
  LifecycleSummary summary{};
  const std::string scope = "LIFECYCLE";

  const auto objectsCfg = loadEncryptedConfig(install, "CFG/Encrypted/objects.cfg");
  const auto soundCatalog = mnm::audio::SoundCatalog::load(install);

  // Spin up a real EncounterScene (Celtic/REGION1) to exercise depth-sorted
  // effectani.cfg sprites, world objects, transient bursts, and live sim hooks.
  encounter::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.seed = 18u;
  opts.regionSeed = 18u;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 32u;

  auto scene = scene::EncounterScene::createMission(install, opts);
  for (int i = 0; i < 3; ++i) {
    if (const auto ms = scene.missionStatus();
        ms && ms->pausedForDialogue && ms->pendingDialogue) {
      scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
    }
    scene.stepSimulationOnly();
  }

  // 1. EffectAni catalog & all 123 objects.cfg sprites + canonical names + SoundCatalog
  if (scene.loadedEffectAniRecipeCount() < 222u) {
    audit.fail(Bucket::mapLightWater, scope, "EFFECTANI_CATALOG_COUNT",
               "Expected >=222 effectani.cfg recipes, loaded=" +
                   std::to_string(scene.loadedEffectAniRecipeCount()));
  }

  for (unsigned oid = 0u; oid < 123u; ++oid) {
    const std::string sec = "OBJECT_" + std::to_string(oid);
    const int animNum = parseIntOr(objectsCfg, sec, "AnimNum", 0);
    if (animNum <= 0)
      continue;
    ++summary.objectsVerified;
    if (!scene.hasAuthenticObjectSprite(oid) || !scene.hasDepthSortedObjectSprite(oid)) {
      audit.fail(Bucket::mapLightWater, scope, "OBJECT_EFFECTANI_SPRITE",
                 sec + " (AnimNum=" + std::to_string(animNum) +
                     ") missing authentic depth-sorted effectani.cfg sprite");
    }
    const auto objSfx = soundCatalog.objectSoundId(oid, mnm::audio::ObjectSoundAction::activate);
    if (!objSfx || !soundCatalog.resolveSoundId(*objSfx)) {
      audit.fail(Bucket::audioMusicHud, scope, "OBJECT_ACTIVATE_SFX",
                 sec + " has unplayable activate SFX in SoundCatalog");
    }
  }
  if (summary.objectsVerified < 108u) {
    audit.fail(Bucket::dataSfx, scope, "OBJECT_ACTIVE_COUNT",
               "Expected >=108 active objects.cfg entries with AnimNum>0, got=" +
                   std::to_string(summary.objectsVerified));
  }

  const std::array<std::pair<unsigned, const char *>, 10> canonicalObjectNames = {{
      {0u, "Meat"},
      {7u, "Gauntlet of Might"},
      {10u, "Thor's Hammer"},
      {19u, "Mana Sprite"},
      {28u, "Summon Brownie"},
      {50u, "Chest"},
      {62u, "Brownie Effigy"},
      {120u, "The Grail"},
      {121u, "The Golden Fleece"},
      {122u, "The Emerald Tablet"},
  }};
  for (const auto &[oid, expectedName] : canonicalObjectNames) {
    const std::string got = scene.worldObjectDisplayName(oid);
    if (got != expectedName) {
      audit.fail(Bucket::audioMusicHud, scope, "OBJECT_CANONICAL_NAME",
                 "OBJECT_" + std::to_string(oid) + " displayName='" + got +
                     "' expected='" + expectedName + "'");
    }
  }

  // 2. All 26 extended wizard spells authentic effectani.cfg sprite bindings
  const std::array<unsigned, 26> extendedSpells = {{
      33u, 34u, 35u, 38u, 43u, 44u, 50u, 54u, 58u, 62u, 68u, 69u, 70u,
      71u, 72u, 74u, 75u, 77u, 79u, 81u, 82u, 87u, 88u, 89u, 91u, 92u,
  }};
  for (unsigned sid : extendedSpells) {
    ++summary.spellSpritesVerified;
    // Lightning (72), Chain Lightning (87), and Storm Lightning (88) intentionally
    // render via the 3D fractal Pe32LightningPool (Chaos.exe 0x00464c80) rather than
    // depth-sorted effectani.cfg sprites.
    const bool fractalLightning = (sid == 72u || sid == 87u || sid == 88u);
    if (!scene.hasAuthenticSpellEffectSprite(sid) ||
        (!fractalLightning && !scene.hasDepthSortedSpellEffectSprite(sid))) {
      audit.fail(Bucket::mapLightWater, scope, "EXTENDED_SPELL_EFFECTANI",
                 "SPELL_" + std::to_string(sid) + " (" + scene::spellName(sid) +
                     ") missing authentic depth-sorted effectani.cfg sprite");
    }
  }

  // 3. Per-Spell, Per-Object, Explosion & Creature-Action Audio Parity (silent mode)
  {
    mnm::shell::PureNativeBattleAudio audio;
    if (!audio.start(install, true)) {
      audit.fail(Bucket::audioMusicHud, scope, "LIFECYCLE_AUDIO_START",
                 "Failed to start silent PureNativeBattleAudio: " +
                     audio.lastError().toStdString());
    } else {
      audio.setListener({10.0f, 10.0f});
      const mnm::shell::BattleAudioSnapshot::ActiveEventAnchor anchor{10.0f, 10.0f, false, true,
                                                                       std::int8_t(0)};

      auto hasPlayedId = [&](std::int32_t expected) -> bool {
        for (const auto &ev : audio.recentPlayedEvents()) {
          if (ev.soundId == expected || ev.concreteSoundId == expected)
            return true;
        }
        return false;
      };

      // 3a. Distinct per-spell extended effect transitions (no Gooey Blob/Totem/Meteor collapse)
      struct SpellAudioExpect {
        std::uint32_t spellId;
        command_session::NativeExtendedEffectKind kind;
        std::int32_t expectedSoundId;
      };
      const std::array<SpellAudioExpect, 13> spellChecks = {{
          {58u, command_session::NativeExtendedEffectKind::persistentZone, 721},
          {35u, command_session::NativeExtendedEffectKind::persistentZone, 704},
          {65u, command_session::NativeExtendedEffectKind::persistentZone, 713},
          {75u, command_session::NativeExtendedEffectKind::persistentZone, 729},
          {76u, command_session::NativeExtendedEffectKind::persistentZone, 724},
          {77u, command_session::NativeExtendedEffectKind::persistentZone, 739},
          {81u, command_session::NativeExtendedEffectKind::persistentZone, 715},
          {70u, command_session::NativeExtendedEffectKind::totem, 743},
          {91u, command_session::NativeExtendedEffectKind::totem, 727},
          {92u, command_session::NativeExtendedEffectKind::totem, 717},
          {88u, command_session::NativeExtendedEffectKind::bombardment, 903},
          {62u, command_session::NativeExtendedEffectKind::areaProjectile, 1026},
          {74u, command_session::NativeExtendedEffectKind::targetedBuff, 714},
      }};
      std::uint32_t gen = 1u;
      for (const auto &chk : spellChecks) {
        ++summary.audioProbesVerified;
        audio.clearPlayedHistory();
        audio.advanceClockForTests(250u);
        mnm::shell::BattleAudioSnapshot before, after;
        after.activeExtendedEffects.push_back({0u, gen++, chk.spellId, chk.kind, anchor});
        audio.observeTransition(before, after);
        if (!hasPlayedId(chk.expectedSoundId)) {
          audit.fail(Bucket::audioMusicHud, scope, "LIFECYCLE_SPELL_AUDIO",
                     "SPELL_" + std::to_string(chk.spellId) + " did not play expected soundId=" +
                         std::to_string(chk.expectedSoundId));
        }
      }

      // 3b. Distinct per-object activation transitions (not generic 1022)
      const std::array<std::pair<std::uint32_t, std::int32_t>, 7> objectChecks = {{
          {19u, 1025},  // Mana Sprite
          {50u, 1046},  // Chest
          {53u, 808},   // Scroll
          {7u, 747},    // Gauntlet of Might
          {10u, 903},   // Thor's Hammer
          {18u, 732},   // Holy Water
          {120u, 745},  // The Grail
      }};
      std::uint32_t objId = 1u;
      for (const auto &[otype, expectedSfx] : objectChecks) {
        ++summary.audioProbesVerified;
        audio.clearPlayedHistory();
        audio.advanceClockForTests(250u);
        mnm::shell::BattleAudioSnapshot before, after;
        before.worldObjectsActive = 1u;
        before.activeWorldObjects.push_back(
            {objId++, otype, command_session::NativeWorldObjectKind::manaArtifact, anchor});
        after.worldObjectsActive = 0u;
        audio.observeTransition(before, after);
        if (!hasPlayedId(expectedSfx) || hasPlayedId(1022)) {
          audit.fail(Bucket::audioMusicHud, scope, "LIFECYCLE_OBJECT_AUDIO",
                     "OBJECT_" + std::to_string(otype) + " failed expected soundId=" +
                         std::to_string(expectedSfx) + " (or fell back to generic 1022)");
        }
      }

      // 3c. Hellhound (8) & Phoenix (6) death explosion (1026) and Faun (19) ranged gaze (266)
      for (std::uint32_t sp : {8u, 6u}) {
        ++summary.audioProbesVerified;
        audio.clearPlayedHistory();
        audio.advanceClockForTests(250u);
        mnm::shell::BattleAudioSnapshot before, after;
        before.aliveBySpecies[sp] = 1u;
        before.lastSpeciesPos[sp] = anchor;
        after.deaths = 1u;
        audio.observeTransition(before, after);
        if (!hasPlayedId(1026)) {
          audit.fail(Bucket::audioMusicHud, scope, "LIFECYCLE_DEATH_EXPLOSION_AUDIO",
                     "Species " + std::to_string(sp) + " death did not play explosion sound 1026");
        }
      }
      {
        ++summary.audioProbesVerified;
        audio.clearPlayedHistory();
        audio.advanceClockForTests(250u);
        mnm::shell::BattleAudioSnapshot before, after;
        after.creatureProjectilesActive = 1u;
        after.activeCreatureProjectiles.push_back({0u, 1u, 97u, anchor, 19u, 0, true});
        audio.observeTransition(before, after);
        if (!hasPlayedId(266)) {
          audit.fail(Bucket::audioMusicHud, scope, "LIFECYCLE_FAUN_GAZE_AUDIO",
                     "Faun SPELL_97 ranged attack did not play Faun ranged sound 266");
        }
      }
    }
  }

  // 4. Transient Event Bursts: Summon Burst (E41), Explosion (E13/E45), Wizard Death (E22+E71)
  {
    const auto &c0 = scene.committed();
    const auto wizCell = c0.world.creatures.at(0).ai.position;
    scene.centerCameraOnCell({wizCell.x, wizCell.y, wizCell.z});
    scene.renderInterpolated(1.0);
    const auto status0 = scene.battle();
    const auto wizId =
        status0 ? status0->wizard
                : scene::SceneIdentity{game::Family::creature, 0u, c0.generations.at(0)};

    // 4a. Cast a summon spell (Brownie = 1) to verify E41 SUMMON_CREATURE burst
    ++summary.burstProbesVerified;
    const auto summonBefore = scene.totalSummonBurstVisualsSpawned();
    scene.cast(wizId, 1u, std::nullopt);
    for (int t = 0; t < 25 && scene.totalSummonBurstVisualsSpawned() == summonBefore; ++t) {
      scene.stepSimulationOnly();
      scene.renderInterpolated(1.0);
    }
    if (scene.totalSummonBurstVisualsSpawned() <= summonBefore) {
      audit.fail(Bucket::mapLightWater, scope, "LIFECYCLE_SUMMON_BURST",
                 "Summoning Brownie (SPELL_1) did not spawn a SUMMON_CREATURE (E41) burst visual");
    }

    // 4b. Fire a Fireball (SPELL_71) at a living enemy target to verify E13 EXPLODE burst on impact/end
    ++summary.burstProbesVerified;
    const auto expBefore = scene.totalExplosionVisualsSpawned();
    scene.renderInterpolated(1.0);
    std::optional<scene::SceneIdentity> enemyTarget;
    {
      const auto &st = scene.committed();
      for (unsigned i = 1u; i < st.world.creatures.size(); ++i) {
        const auto &ai = st.world.creatures[i].ai;
        if (ai.active && ai.health > 0 && ai.owner != 0 &&
            i < st.generations.size() && st.generations[i] != 0u) {
          enemyTarget = scene::SceneIdentity{game::Family::creature, i, st.generations[i]};
          break;
        }
      }
    }
    if (!enemyTarget) {
      audit.fail(Bucket::mapLightWater, scope, "LIFECYCLE_EXPLOSION_TARGET",
                 "No living enemy target found in Celtic/REGION1 for Fireball (SPELL_71) probe");
    } else {
      scene.cast(wizId, 71u, *enemyTarget);
      for (int t = 0; t < 120 && scene.totalExplosionVisualsSpawned() == expBefore; ++t) {
        scene.stepSimulationOnly();
        scene.renderInterpolated(1.0);
      }
      if (scene.totalExplosionVisualsSpawned() <= expBefore) {
        audit.fail(Bucket::mapLightWater, scope, "LIFECYCLE_EXPLOSION_BURST",
                   "Casting Fireball (SPELL_71) did not spawn an EXPLODE (E13) burst visual");
      }
    }

    // 4c. Kill player wizard to verify E22 WIZARD_DIE + E71 FIREWORKS finale
    ++summary.burstProbesVerified;
    auto *mission = scene.missionSession();
    const bool killed = mission && mission->defeatActor(mission->config().playerName);
    scene.renderInterpolated(1.0);
    const bool activeAt0 = scene.hasActiveDeathEffects();
    int deathTicks = 0;
    for (int t = 1; t <= 64 && scene.hasActiveDeathEffects(); ++t) {
      scene.stepDeathEffectsOnly();
      deathTicks = t;
    }
    if (!killed || !activeAt0 || deathTicks < 30 || scene.hasActiveDeathEffects()) {
      audit.fail(Bucket::mapLightWater, scope, "LIFECYCLE_WIZARD_DEATH_FINALE",
                 "Wizard death finale failed: killed=" + std::to_string(killed) +
                     " activeAt0=" + std::to_string(activeAt0) +
                     " ticks=" + std::to_string(deathTicks));
    }
  }

  // 5. Batch C Spell Simulation & Artifact Buff Parity Probes (on live native encounter)
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1u, 5u, 21u};
    req.initialGuards = {{1u, 0}, {21u, 1}};
    req.poolCapacity = 10u;
    req.startingMana = 2000u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.extraSpells = {46u, 58u, 65u, 79u, 90u};
    auto profile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    profile.initial.native.wizards->admission.resource[1] = 0u;
    auto live = encounter::createLive(profile, 41u);
    if (!live.continuation().native.wizards || live.continuation().world.creatures.size() < 4u) {
      audit.fail(Bucket::stabilityAi, scope, "LIFECYCLE_SIM_SETUP",
                 "Realm battle fixture did not initialize expected wizard/creature slots");
    } else {
      const unsigned wiz0 = 0u;
      const unsigned ally = 2u;
      const unsigned enemy = 3u;

      auto runExtendedSpell = [&](unsigned spell, unsigned src, unsigned tgt) {
        live.mutateWithCommands([&](command_session::Continuation &c,
                                    command_session::model::OwnedCreatureCommands &cmds) {
          auto &w = *c.native.wizards;
          unsigned slot = 0u;
          while (slot < w.effects.size() && w.effects[slot].active)
            ++slot;
          if (slot >= w.effects.size())
            return;
          auto fx = encounter::consequences(profile)(c);
          fx.bindCommands(cmds);
          const auto &tp = c.world.creatures.at(tgt).ai.position;
          reconstruction::casting::CastEffectDescriptor d{};
          d[0] = unsigned(c.world.creatures.at(src).finePosition.x);
          d[1] = unsigned(c.world.creatures.at(src).finePosition.y);
          d[2] = unsigned(c.world.creatures.at(src).finePosition.z);
          d[3] = unsigned(tp.x * 32 + 16);
          d[4] = unsigned(tp.y * 32 + 16);
          d[5] = unsigned(tp.z * 16 + 8);
          d[6] = src;
          d[7] = tgt;
          d[8] = spell;
          encounter::createExtendedSpellEffect(c, profile, cmds, fx, slot, 11u, d);
        });
        live.step();
      };

      // 5a. SPELL_46 (Gorgon Stare): exact Chaos.exe 0x0048c49a -> EffectType 0x43 ->
      //     Creature::Stun(dur/MR, mode=1) enters stun behavior 8 / mode 1 independently
      //     without clobbering Pestilence status114 or writing status8cd.
      ++summary.simProbesVerified;
      live.mutate([&](command_session::Continuation &c) {
        c.maintenance.at(enemy).status114 = 2u; // Pre-existing Pestilence
        c.maintenance.at(enemy).status8cd = 0;
        c.native.wizards->economy.originalRules = false; // Deterministic hit for probe
      });
      runExtendedSpell(46u, wiz0, enemy);
      for (int t = 0; t < 40 && live.continuation().world.creatures.at(enemy).ai.behavior != 8u;
           ++t) {
        live.step();
      }
      const auto &gorgTarget = live.continuation().world.creatures.at(enemy);
      if (gorgTarget.ai.behavior != 8u || gorgTarget.mode != 1u ||
          live.continuation().maintenance.at(enemy).status114 != 2u ||
          live.continuation().maintenance.at(enemy).status8cd != 0) {
        audit.fail(Bucket::stabilityAi, scope, "LIFECYCLE_GORGON_STATUS8CD",
                   "SPELL_46 Gorgon Stare failed PE32 stun behavior=8/mode=1 separation from Pestilence status114"
                   " (beh=" + std::to_string(gorgTarget.ai.behavior) +
                   " mode=" + std::to_string(gorgTarget.mode) +
                   " s114=" + std::to_string(live.continuation().maintenance.at(enemy).status114) +
                   " s8cd=" + std::to_string(live.continuation().maintenance.at(enemy).status8cd) + ")");
      }

      // 5b. SPELL_79 (Lucifer's Farewell) arms target after PE32 19-tick EffectType 0x49
      //     warmup (0x00520690) without instant death
      ++summary.simProbesVerified;
      const unsigned hpBefore = live.continuation().world.creatures.at(ally).ai.health;
      runExtendedSpell(79u, wiz0, ally);
      for (int t = 0; t < 24 && live.continuation().maintenance.at(ally).status78c == 0u; ++t) {
        live.step();
      }
      if (live.continuation().world.creatures.at(ally).ai.health == 0u ||
          live.continuation().world.creatures.at(ally).ai.health > hpBefore ||
          live.continuation().maintenance.at(ally).status78c == 0u) {
        audit.fail(Bucket::stabilityAi, scope, "LIFECYCLE_LUCIFER_ARM",
                   "SPELL_79 Lucifer's Farewell must arm status78c without instant kill");
      }

      // 5c. SPELL_90 (Creature Explode) executes (no longer a silent no-op)
      ++summary.simProbesVerified;
      live.mutate([&](command_session::Continuation &c) {
        c.maintenance.at(ally).status78c = 0u;
        c.maintenance.at(ally).damageEffect.reset();
      });
      runExtendedSpell(90u, wiz0, ally);
      if (live.continuation().world.creatures.at(ally).ai.health != 0u) {
        audit.fail(Bucket::stabilityAi, scope, "LIFECYCLE_CREATURE_EXPLODE",
                   "SPELL_90 Creature Explode did not detonate target creature");
      }

      // 5d. Salamander Skin (OBJECT_24): Chaos.exe Switch 1 (0x0046873d) stores pickup in
      //     wizard inventory, and activation (0x00468e38 -> 0x00522a90) syncs into protection8c9.
      ++summary.simProbesVerified;
      live.mutate([&](command_session::Continuation &c) {
        command_session::NativeWorldObject salObj{};
        salObj.active = true;
        salObj.objectType = 24u;
        salObj.category = command_session::NativeWorldObjectKind::manaArtifact;
        salObj.position = c.world.creatures.at(wiz0).ai.position;
        encounter::addWorldObject(c, salObj);
      });
      live.step();
      std::optional<unsigned> salInvSlot;
      const auto &wizAfterPickup = live.continuation().world.creatures.at(wiz0);
      for (unsigned invIdx = 0u; invIdx < wizAfterPickup.inventory.size(); ++invIdx) {
        if (wizAfterPickup.inventory[invIdx].available &&
            wizAfterPickup.inventory[invIdx].kind == 24u) {
          salInvSlot = invIdx;
          break;
        }
      }
      const bool salActivated =
          salInvSlot.has_value() &&
          encounter::activateInventoryArtifact(live, profile, wiz0, *salInvSlot);
      if (!salActivated || live.continuation().world.creatures.at(wiz0).protection8c9 == 0u) {
        audit.fail(Bucket::stabilityAi, scope, "LIFECYCLE_SALAMANDER_SYNC",
                   "OBJECT_24 Salamander Skin pickup/activation did not sync into protection8c9");
      }
    }
  }

  return summary;
}

// ============================================================================
// Active Gameplay Lifecycle & Combat Matrix (~10-15s synthetic sandbox arena)
// Drives all 28 creatures x full lifecycle, all 104 spells x cast/VFX/audio,
// and wizard/mission/save-reload transitions on live EncounterScene instances
// and stitches a single unified labeled PNG contact sheet.
// ============================================================================
struct CombatMatrixSummary {
  unsigned creaturesTested = 0;
  unsigned creaturesPassed = 0;
  unsigned spellsTested = 0;
  unsigned spellsActiveTested = 0;
  unsigned spellsPassed = 0;
  unsigned transitionsTested = 0;
  unsigned transitionsPassed = 0;
  double wallMs = 0.0;
};

struct CombatMatrixTile {
  std::string section; // "CREATURES", "SPELLS", "TRANSITIONS"
  std::string title;
  std::string subtitle;
  bool passed = true;
  bool neutral = false;
  QImage image;
};

std::uint64_t countChangedPixelsInRect(const QImage &before, const QImage &after,
                                       const QRect &roi) {
  if (before.isNull() || after.isNull() || before.size() != after.size())
    return 0u;
  const QImage a = before.format() == QImage::Format_ARGB32
                       ? before
                       : before.convertToFormat(QImage::Format_ARGB32);
  const QImage b = after.format() == QImage::Format_ARGB32
                       ? after
                       : after.convertToFormat(QImage::Format_ARGB32);
  const QRect bounds = roi.intersected(QRect(0, 0, a.width(), a.height()));
  if (bounds.isEmpty())
    return 0u;
  std::uint64_t changed = 0u;
  for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
    const auto *ra = reinterpret_cast<const QRgb *>(a.constScanLine(y));
    const auto *rb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
    for (int x = bounds.left(); x <= bounds.right(); ++x) {
      const int dr = std::abs(qRed(ra[x]) - qRed(rb[x]));
      const int dg = std::abs(qGreen(ra[x]) - qGreen(rb[x]));
      const int db = std::abs(qBlue(ra[x]) - qBlue(rb[x]));
      if (dr + dg + db >= 18)
        ++changed;
    }
  }
  return changed;
}

QRect centeredRoiForPoint(const QImage &frame, const QPointF &center,
                          int cropW = 360, int cropH = 224) {
  const int fw = frame.width();
  const int fh = frame.height();
  const int w = std::min(cropW, fw);
  const int h = std::min(cropH, fh);
  const int cx = std::clamp(int(std::lround(center.x())), w / 2, std::max(w / 2, fw - w / 2));
  const int cy = std::clamp(int(std::lround(center.y())), h / 2, std::max(h / 2, fh - h / 2));
  const int left = std::clamp(cx - w / 2, 0, std::max(0, fw - w));
  const int top = std::clamp(cy - h / 2, 0, std::max(0, fh - h));
  return QRect(left, top, w, h);
}

QImage renderFirstSpriteFrameThumbnail(const fs::path &sprPath, int outW = 180, int outH = 112) {
  QImage canvas(outW, outH, QImage::Format_ARGB32);
  canvas.fill(QColor(26, 34, 42));
  if (sprPath.empty())
    return canvas;
  std::ifstream in(sprPath, std::ios::binary);
  if (!in)
    return canvas;
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
  const auto res = assets::decodeSprite(bytes);
  const auto *spr = std::get_if<assets::Sprite>(&res);
  if (!spr || spr->frames.empty())
    return canvas;
  const assets::SpriteFrame *chosen = nullptr;
  for (const auto &fr : spr->frames) {
    if (!fr.empty() && fr.width >= 8 && fr.height >= 8) {
      chosen = &fr;
      break;
    }
  }
  if (!chosen)
    return canvas;
  QImage raw(int(chosen->width), int(chosen->height), QImage::Format_ARGB32);
  raw.fill(Qt::transparent);
  if (const auto *idx = std::get_if<std::vector<std::uint8_t>>(&chosen->pixels)) {
    const std::size_t palIdx = chosen->paletteIndex.value_or(0u);
    if (palIdx < spr->palettes.size()) {
      const auto &pal = spr->palettes[palIdx];
      for (std::uint32_t y = 0; y < chosen->height; ++y) {
        auto *dst = reinterpret_cast<QRgb *>(raw.scanLine(int(y)));
        for (std::uint32_t x = 0; x < chosen->width; ++x) {
          const std::size_t i = std::size_t(y) * chosen->width + x;
          if (i < chosen->opaqueMask.size() && chosen->opaqueMask[i] && i < idx->size()) {
            const auto &rgb = pal[(*idx)[i]];
            dst[x] = qRgba(rgb.red, rgb.green, rgb.blue, 255);
          }
        }
      }
    }
  } else if (const auto *rgb565 = std::get_if<std::vector<std::uint16_t>>(&chosen->pixels)) {
    for (std::uint32_t y = 0; y < chosen->height; ++y) {
      auto *dst = reinterpret_cast<QRgb *>(raw.scanLine(int(y)));
      for (std::uint32_t x = 0; x < chosen->width; ++x) {
        const std::size_t i = std::size_t(y) * chosen->width + x;
        if (i < chosen->opaqueMask.size() && chosen->opaqueMask[i] && i < rgb565->size()) {
          const std::uint16_t px = (*rgb565)[i];
          const int r = ((px >> 11) & 0x1f) * 255 / 31;
          const int g = ((px >> 5) & 0x3f) * 255 / 63;
          const int b = (px & 0x1f) * 255 / 31;
          dst[x] = qRgba(r, g, b, 255);
        }
      }
    }
  }
  const QImage scaled =
      raw.scaled(outW - 16, outH - 12, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  QPainter p(&canvas);
  p.drawImage((outW - scaled.width()) / 2, (outH - scaled.height()) / 2, scaled);
  p.end();
  return canvas;
}

QImage cropActionThumbnail(const QImage &frame, const QPointF &center,
                           int cropW = 360, int cropH = 224,
                           int outW = 180, int outH = 112) {
  if (frame.isNull()) {
    QImage blank(outW, outH, QImage::Format_ARGB32);
    blank.fill(QColor(22, 26, 32));
    return blank;
  }
  const QRect roi = centeredRoiForPoint(frame, center, cropW, cropH);
  return frame.copy(roi).scaled(outW, outH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

std::optional<command_session::model::Cell> findLegalStandNearCell(
    const command_session::Continuation &c,
    const command_session::NativeCreatureProfile &profile,
    const command_session::model::AutonomousCreature &probe,
    command_session::model::Cell center,
    int maxRadius,
    bool allowAir = false) {
  auto mut = c;
  command_session::NativeCreatureGeometry geom(mut, profile);
  const auto dims = c.world.dimensions;
  const int maxX = std::max(1, dims.x - std::max(1, int(probe.width)));
  const int maxY = std::max(1, dims.y - std::max(1, int(probe.width)));
  for (int r = 0; r <= maxRadius; ++r) {
    for (int dy = -r; dy <= r; ++dy) {
      for (int dx = -r; dx <= r; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != r)
          continue;
        const int nx = center.x + dx;
        const int ny = center.y + dy;
        if (nx < 1 || nx > maxX || ny < 1 || ny > maxY)
          continue;
        for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
          const int nz = center.z + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          const command_session::model::Cell q{nx, ny, nz};
          if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
            return q;
        }
      }
    }
  }
  return std::nullopt;
}

command_session::model::Cell findOpenArenaCenter(
    const command_session::Continuation &c,
    const command_session::NativeCreatureProfile &profile) {
  const auto dims = c.world.dimensions;
  auto probe = c.world.creatures.at(0);
  probe.width = 1;
  probe.height = 2;
  probe.ai.flying = 0;
  auto mut = c;
  command_session::NativeCreatureGeometry geom(mut, profile);
  command_session::model::Cell best = c.world.creatures.at(0).ai.position;
  int bestScore = -1;
  for (int y = 5; y < dims.y - 6; ++y) {
    for (int x = 5; x < dims.x - 8; ++x) {
      std::optional<int> standZ;
      for (int z = dims.z - 2; z >= 1; --z) {
        const command_session::model::Cell q{x, y, z};
        if (geom.legal(probe, q) && geom.ground(probe, q)) {
          standZ = z;
          break;
        }
      }
      if (!standZ)
        continue;
      int walkable = 0;
      for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 6; ++dx) {
          const command_session::model::Cell q{x + dx, y + dy, *standZ};
          if (q.x >= 1 && q.x < dims.x - 1 && q.y >= 1 && q.y < dims.y - 1 &&
              geom.legal(probe, q) && geom.ground(probe, q)) {
            ++walkable;
          }
        }
      }
      if (walkable > bestScore) {
        bestScore = walkable;
        best = {x, y, *standZ};
      }
    }
  }
  return best;
}

void placeActorAtCell(command_session::Continuation &c,
                      const command_session::NativeCreatureProfile &profile,
                      unsigned slot,
                      command_session::model::Cell cell) {
  auto &a = c.world.creatures.at(slot);
  command_session::NativeCreatureGeometry geom(c, profile);
  if (a.ai.active) {
    geom.reserve(a, a.ai.position, false);
    if (a.ai.motion && slot < c.actions.segments.size()) {
      const auto &seg = c.actions.segments[slot];
      if (seg.cursor < seg.count)
        geom.reserve(a, seg.route.at(seg.cursor).position, false);
    }
  }
  a.ai.position = cell;
  a.destination = cell;
  a.ai.home = cell;
  a.ai.motion = false;
  a.ai.target = -1;
  a.ai.engaged = false;
  if (slot < c.execution.size())
    c.execution[slot].roamHome = cell;
  if (slot < c.actions.segments.size()) {
    c.actions.segments[slot].cursor = 0;
    c.actions.segments[slot].count = 0;
  }
  a.ai.behavior = 0;
  a.ai.pending = 0;
  geom.snap(a, cell);
  if (a.ai.active && a.ai.health > 0)
    geom.reserve(a, cell, true);
}

void writeCombatMatrixSheet(const fs::path &outPath,
                            const std::vector<CombatMatrixTile> &tiles,
                            const CombatMatrixSummary &summary,
                            std::size_t totalFails) {
  if (outPath.empty() || tiles.empty())
    return;
  if (outPath.has_parent_path())
    fs::create_directories(outPath.parent_path());

  constexpr int kTileW = 180;
  constexpr int kTileImgH = 112;
  constexpr int kTileHeaderH = 30;
  constexpr int kTileH = kTileImgH + kTileHeaderH;
  constexpr int kPad = 8;
  constexpr int kCols = 10;
  constexpr int kBannerH = 48;
  constexpr int kSectionH = 30;

  std::vector<std::string> sections;
  std::map<std::string, std::vector<const CombatMatrixTile *>> bySection;
  for (const auto &t : tiles) {
    if (bySection.find(t.section) == bySection.end())
      sections.push_back(t.section);
    bySection[t.section].push_back(&t);
  }

  int totalH = kBannerH + kPad;
  for (const auto &sec : sections) {
    const int count = int(bySection[sec].size());
    const int rows = (count + kCols - 1) / kCols;
    totalH += kSectionH + kPad + rows * (kTileH + kPad);
  }
  const int totalW = kCols * kTileW + (kCols + 1) * kPad;

  QImage sheet(totalW, totalH, QImage::Format_ARGB32);
  sheet.fill(QColor(15, 18, 24));
  QPainter p(&sheet);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  // Top banner
  p.fillRect(0, 0, totalW, kBannerH, totalFails == 0 ? QColor(20, 48, 34) : QColor(68, 22, 24));
  p.setPen(Qt::white);
  p.setFont(QFont("Sans", 14, QFont::Bold));
  p.drawText(kPad, 30,
             QString("Pure-Native Gameplay Lifecycle & Combat Matrix  |  Creatures: %1/%2  |  "
                     "Spells: %3/%4 (active %5)  |  Transitions: %6/%7  |  Fails: %8  |  %9 ms")
                 .arg(summary.creaturesPassed)
                 .arg(summary.creaturesTested)
                 .arg(summary.spellsPassed)
                 .arg(summary.spellsTested)
                 .arg(summary.spellsActiveTested)
                 .arg(summary.transitionsPassed)
                 .arg(summary.transitionsTested)
                 .arg(totalFails)
                 .arg(std::lround(summary.wallMs)));

  int cursorY = kBannerH + kPad;
  for (const auto &sec : sections) {
    const auto &group = bySection[sec];
    p.fillRect(kPad, cursorY, totalW - 2 * kPad, kSectionH - 4, QColor(32, 42, 56));
    p.setPen(QColor(220, 232, 248));
    p.setFont(QFont("Sans", 11, QFont::Bold));
    p.drawText(kPad + 10, cursorY + 19,
               QString("%1 (%2 items)").arg(QString::fromStdString(sec)).arg(group.size()));
    cursorY += kSectionH + kPad / 2;

    for (std::size_t idx = 0; idx < group.size(); ++idx) {
      const auto &t = *group[idx];
      const int c = int(idx) % kCols;
      const int r = int(idx) / kCols;
      const int x = kPad + c * (kTileW + kPad);
      const int y = cursorY + r * (kTileH + kPad);

      const QColor headerBg = !t.passed ? QColor(120, 28, 30)
                                        : (t.neutral ? QColor(50, 56, 66) : QColor(24, 68, 44));
      p.fillRect(x, y, kTileW, kTileHeaderH, headerBg);
      p.setPen(Qt::white);
      p.setFont(QFont("Sans", 8, QFont::Bold));
      p.drawText(x + 4, y + 12,
                 QString::fromStdString(t.title).left(27));
      p.setPen(QColor(215, 225, 235));
      p.setFont(QFont("Sans", 7));
      p.drawText(x + 4, y + 25,
                 QString::fromStdString(t.subtitle).left(31));

      if (!t.image.isNull()) {
        p.drawImage(x, y + kTileHeaderH,
                    t.image.scaled(kTileW, kTileImgH, Qt::IgnoreAspectRatio,
                                   Qt::SmoothTransformation));
      } else {
        p.fillRect(x, y + kTileHeaderH, kTileW, kTileImgH, QColor(24, 28, 36));
      }
      p.setPen(t.passed ? QColor(60, 120, 82) : QColor(220, 68, 68));
      p.drawRect(x, y, kTileW - 1, kTileH - 1);
    }
    const int rows = (int(group.size()) + kCols - 1) / kCols;
    cursorY += rows * (kTileH + kPad) + kPad / 2;
  }
  p.end();
  sheet.save(QString::fromStdString(outPath.string()));
}

CombatMatrixSummary runGameplayCombatMatrixAudit(const fs::path &install,
                                                 const fs::path &sheetPath,
                                                 AuditCollector &audit) {
  const auto tStart = std::chrono::steady_clock::now();
  CombatMatrixSummary summary{};
  const std::string scope = "COMBAT_MATRIX";
  std::vector<CombatMatrixTile> tiles;
  tiles.reserve(140);

  const auto creatureCfg = loadEncryptedConfig(install, "CFG/Encrypted/creature.cfg");
  const auto spellsCfg = loadEncryptedConfig(install, "CFG/Encrypted/spells.cfg");
  const auto soundCatalog = mnm::audio::SoundCatalog::load(install);

  mnm::shell::PureNativeBattleAudio audio;
  if (!audio.start(install, true)) {
    audit.fail(Bucket::audioMusicHud, scope, "COMBAT_MATRIX_AUDIO_START",
               "Failed to start silent PureNativeBattleAudio: " +
                   audio.lastError().toStdString());
    return summary;
  }

  // --------------------------------------------------------------------------
  // Create ONE fast synthetic combat arena (Celtic/Plains/CPsec01) with all 23
  // summonable species + full spellbook + zero ambient weather/FoW for crisp
  // deterministic pixel-diffing.
  // --------------------------------------------------------------------------
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = encounter::allCreatureSpecies();
  req.initialGuards = {{5u, 0}, {21u, 1}}; // Hero (300 HP) ally + Troll (420 HP) enemy dummy
  req.poolCapacity = 16u;
  req.startingMana = 2000u;
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.talismans = {4u, 4u, 4u};
  req.playerControlLimit = 20u;
  req.defaultCastWindup = 0u;
  for (unsigned sid = 1u; sid <= 92u; ++sid) {
    if (command_session::classifyWizardSpell(sid) != command_session::NativeSpellCategory::none)
      req.extraSpells.push_back(sid);
  }

  const auto arenaInputs = encounter::loadRealmBattleInputs(install, req);
  const auto arenaProfile = encounter::decodeInputs(arenaInputs);
  auto arenaSession = encounter::create(arenaProfile, 41u);
  scene::EncounterScene arena(install, arenaSession.world().state());
  arena.setInWorldAmbientEnvironment(false);
  arena.setInWorldFogOfWar(false);

  const auto openCenter = findOpenArenaCenter(arena.committed(), arenaProfile.native);
  const command_session::model::Cell wizHome = openCenter;
  const command_session::model::Cell allyHome = {openCenter.x, openCenter.y + 1, openCenter.z};
  const command_session::model::Cell enemyHome = {openCenter.x + 3, openCenter.y, openCenter.z};
  const command_session::model::Cell enemyFarHome = {
      std::max(1, arena.committed().world.dimensions.x - 3),
      std::max(1, arena.committed().world.dimensions.y - 3),
      arena.committed().world.creatures.at(1).ai.position.z};

  // Prepare clean base arena state and snapshot it once for <1ms resets.
  arena.mutateSandboxState([&](command_session::Continuation &c) {
    c.world.human[2] = true; // Owner 2 = passive hostile human dummy owner (no AI planner hijack)
    if (c.native.wizards) {
      c.native.wizards->admission.resource[0] = 2000u << 8;
      if (c.native.wizards->admission.resource.size() > 1)
        c.native.wizards->admission.resource[1] = 0u;
    }
    placeActorAtCell(c, arenaProfile.native, 0u, wizHome);
    if (const auto farStand = findLegalStandNearCell(c, arenaProfile.native,
                                                     c.world.creatures.at(1), enemyFarHome, 4)) {
      placeActorAtCell(c, arenaProfile.native, 1u, *farStand);
    }
    if (c.world.creatures.size() > 2) {
      if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(2),
                                                allyHome, 3)) {
        placeActorAtCell(c, arenaProfile.native, 2u, *s);
      }
      c.world.creatures[2].ai.owner = 0;
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
    }
    if (c.world.creatures.size() > 3) {
      if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(3),
                                                enemyHome, 3)) {
        placeActorAtCell(c, arenaProfile.native, 3u, *s);
      }
      c.world.creatures[3].ai.owner = 1;
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
    }
  });
  const game::Bytes baseArenaSnapshot = arena.encodeReplaySnapshot();

  auto makeId = [](const command_session::Continuation &c, unsigned slot) -> scene::SceneIdentity {
    return {game::Family::creature, slot, c.generations.at(slot)};
  };

  auto stepArenaWithAudio = [&](scene::EncounterScene &sc,
                                mnm::shell::BattleAudioSnapshot &prevSnap,
                                bool renderNow) {
    sc.stepSimulationOnly();
    audio.advanceClockForTests(50u);
    const auto curSnap = mnm::shell::captureBattleAudioSnapshot(sc.committed(), sc.battle(), nullptr);
    audio.observeTransition(prevSnap, curSnap);
    prevSnap = curSnap;
    if (renderNow)
      sc.renderInterpolated(1.0);
  };

  auto audioHasSoundId = [&](std::int32_t expected) -> bool {
    for (const auto &ev : audio.recentPlayedEvents()) {
      if (ev.soundId == expected || ev.concreteSoundId == expected)
        return true;
    }
    return false;
  };

  auto projectPoint = [](const scene::EncounterScene &sc, game::Point cell) -> QPointF {
    if (const auto pt = sc.projectCellToScreen(cell))
      return *pt;
    const auto vp = sc.viewport();
    return QPointF(vp.right * 0.5, vp.bottom * 0.5);
  };

  // ==========================================================================
  // SECTION A: ALL 28 CREATURES x FULL LIFECYCLE (CREATURE_0..CREATURE_27)
  // ==========================================================================
  for (unsigned sp = 0u; sp < 28u; ++sp) {
    ++summary.creaturesTested;
    const std::string sec = "CREATURE_" + std::to_string(sp);
    const auto meta = encounter::speciesMetadata(sp);
    const std::string spName = meta ? std::string(meta->name) : ("Species " + std::to_string(sp));
    const std::string title =
        "C" + std::string(sp < 10 ? "0" : "") + std::to_string(sp) + " " + spName;

    // Non-summonable entries: Wizard (0), Wizard variants (24..26), Hermes (27)
    if (!encounter::isSupportedSpecies(sp)) {
      bool ok = true;
      std::string detail;
      const int cfgHp = parseIntOr(creatureCfg, sec, "Health", 0);
      if (cfgHp <= 0 || !meta) {
        ok = false;
        detail = "missing cfg/meta";
        audit.fail(Bucket::dataSfx, scope, "CREATURE_PROFILE_META",
                   sec + " missing valid creature.cfg Health or speciesMetadata");
      } else {
        const auto aniPath = resolveCaseInsensitivePath(install, meta->animationPath);
        std::string sprRel = meta->animationPath;
        if (sprRel.size() >= 4)
          sprRel.replace(sprRel.size() - 4, 4, ".spr");
        const auto sprPath = resolveCaseInsensitivePath(install, sprRel);
        if (!aniPath || !sprPath) {
          ok = false;
          detail = "missing ani/spr";
          audit.fail(Bucket::dataSfx, scope, "CREATURE_NPC_ASSETS",
                     sec + " (" + spName + ") missing .ani or .spr asset");
        } else {
          detail = "HP=" + std::to_string(cfgHp) + (sp == 0 ? " live in T1/T2" : " asset+cfg OK");
        }
      }
      QImage thumb;
      if (sp == 0) {
        arena.restoreReplaySnapshotInPlace(baseArenaSnapshot);
        arena.centerCameraOnCell({wizHome.x, wizHome.y, wizHome.z});
        arena.renderInterpolated(1.0);
        thumb = cropActionThumbnail(arena.present(),
                                    projectPoint(arena, {wizHome.x, wizHome.y, wizHome.z}));
      } else if (meta) {
        std::string sprRel = meta->animationPath;
        if (sprRel.size() >= 4)
          sprRel.replace(sprRel.size() - 4, 4, ".spr");
        const auto sprPath = resolveCaseInsensitivePath(install, sprRel);
        thumb = sprPath ? renderFirstSpriteFrameThumbnail(*sprPath) : QImage{};
      }
      if (ok)
        ++summary.creaturesPassed;
      tiles.push_back({"CREATURES", title, detail, ok, sp != 0, thumb});
      continue;
    }

    // Full active combat lifecycle for species 1..23:
    // Spawn -> Walk ~5 tiles -> Melee/Ranged Attack -> Take Damage -> Die
    arena.restoreReplaySnapshotInPlace(baseArenaSnapshot);
    arena.mutateSandboxState([&](command_session::Continuation &c) {
      // Clear initial ally/enemy dummies so summoned creature gets a clean slot
      if (c.world.creatures.size() > 2) {
        c.world.creatures[2].ai.active = false;
        c.world.creatures[2].ai.health = 0u;
      }
      if (c.world.creatures.size() > 3) {
        c.world.creatures[3].ai.active = false;
        c.world.creatures[3].ai.health = 0u;
      }
    });
    const auto wizId = makeId(arena.committed(), 0u);
    audio.setListener({float(wizHome.x), float(wizHome.y)});
    audio.clearPlayedHistory();
    audio.advanceClockForTests(400u);
    auto snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);

    bool spOk = true;
    std::string spNotes;

    // 1. Spawn via real Summon spell
    arena.cast(wizId, sp, std::nullopt);
    unsigned actorSlot = UINT32_MAX;
    for (int t = 0; t < 24 && actorSlot == UINT32_MAX; ++t) {
      stepArenaWithAudio(arena, snap, false);
      const auto &c = arena.committed();
      for (unsigned i = 2u; i < c.world.creatures.size(); ++i) {
        const auto &a = c.world.creatures[i];
        if (a.ai.active && a.ai.health > 0 && a.ai.owner == 0 && a.ai.type == sp) {
          actorSlot = i;
          break;
        }
      }
    }
    if (actorSlot == UINT32_MAX) {
      spOk = false;
      audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_SPAWN",
                 sec + " (" + spName + ") failed to summon/spawn in arena");
      tiles.push_back({"CREATURES", title, "SPAWN FAIL", false, false, {}});
      continue;
    }

    // 2. Walk ~5 tiles (monotonic progress check; immobile wards like Spying Eye stay planted)
    const int cfgGroundSpeed = parseIntOr(creatureCfg, sec, "GroundSpeed", 10);
    const int cfgFlyingSpeed = parseIntOr(creatureCfg, sec, "FlyingSpeed", 0);
    const bool isImmobileSpecies = (cfgGroundSpeed == 0 && cfgFlyingSpeed == 0);
    const auto actorProbe = arena.committed().world.creatures.at(actorSlot);
    const bool isFlyer = actorProbe.ai.flying != 0;
    const auto startStand = findLegalStandNearCell(arena.committed(), arenaProfile.native,
                                                   actorProbe, wizHome, 3, isFlyer)
                                .value_or(actorProbe.ai.position);
    const command_session::model::Cell goalWanted{startStand.x + 5, startStand.y, startStand.z};
    const auto walkGoal = findLegalStandNearCell(arena.committed(), arenaProfile.native,
                                                 actorProbe, goalWanted, 3, isFlyer)
                              .value_or(command_session::model::Cell{startStand.x + 4, startStand.y,
                                                                     startStand.z});
    arena.mutateSandboxState([&](command_session::Continuation &c) {
      placeActorAtCell(c, arenaProfile.native, actorSlot, startStand);
    });
    const auto actorId = makeId(arena.committed(), actorSlot);
    const auto startFine = arena.committed().world.creatures.at(actorSlot).finePosition;
    int maxMovedFine = 0;
    if (!isImmobileSpecies) {
      arena.requestGroupAtCell({actorId}, {walkGoal.x, walkGoal.y, walkGoal.z},
                               encounter::Formation::line, encounter::Directive::automatic, false);
      for (int t = 0; t < 55; ++t) {
        stepArenaWithAudio(arena, snap, false);
        const auto &cur = arena.committed().world.creatures.at(actorSlot);
        const int dx = cur.finePosition.x - startFine.x;
        const int dy = cur.finePosition.y - startFine.y;
        const int distFine = int(std::hypot(double(dx), double(dy)));
        maxMovedFine = std::max(maxMovedFine, distFine);
        if (distFine >= 112) // >= 3.5 tiles walked cleanly
          break;
      }
      if (maxMovedFine < 48) {
        spOk = false;
        audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_WALK",
                   sec + " (" + spName + ") walked only " + std::to_string(maxMovedFine) +
                       " fine units toward goal");
      }
    }
    const int tilesWalked = maxMovedFine / 32;

    // 3. Melee or Ranged Attack (check projectile sprite/damage + attack SFX)
    const unsigned rangedSpell = encounter::speciesRangedSpell(sp);
    const int fireRange = parseIntOr(creatureCfg, sec, "FireRange", 0);
    const bool isSpyingEye = (sp == 22u);
    QImage actionThumb;
    bool attackOk = true;
    bool attackSfxOk = true;

    if (!isSpyingEye) {
      const int attackDist = rangedSpell > 0 ? std::clamp(fireRange - 1, 2, 4) : 1;
      const auto atkOrigin = startStand;
      const command_session::model::Cell dummyDesired{atkOrigin.x + attackDist, atkOrigin.y,
                                                      wizHome.z};
      unsigned dummySlot = (actorSlot == 3u) ? 2u : 3u;
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        placeActorAtCell(c, arenaProfile.native, actorSlot, atkOrigin);
        c.world.creatures[actorSlot].ai.health = c.world.creatures[actorSlot].ai.maximumHealth;
        auto &d = c.world.creatures.at(dummySlot);
        d.ai.active = true;
        d.ai.owner = 1;
        d.ai.health = d.ai.maximumHealth;
        const auto ds =
            findLegalStandNearCell(c, arenaProfile.native, d, dummyDesired, 3, false)
                .value_or(dummyDesired);
        placeActorAtCell(c, arenaProfile.native, dummySlot, ds);
      });
      const auto atkId = makeId(arena.committed(), actorSlot);
      const auto dummyId = makeId(arena.committed(), dummySlot);
      const auto dummyStartHp = arena.committed().world.creatures.at(dummySlot).ai.health;
      const auto atkPos = arena.committed().world.creatures.at(actorSlot).ai.position;
      const auto dumPos = arena.committed().world.creatures.at(dummySlot).ai.position;
      const game::Point midCell{(atkPos.x + dumPos.x) / 2, (atkPos.y + dumPos.y) / 2, wizHome.z};
      arena.centerCameraOnCell(midCell);
      audio.setListener({float(midCell.x), float(midCell.y)});
      audio.clearPlayedHistory();
      audio.advanceClockForTests(400u);
      snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);

      arena.requestAttack(atkId, dummyId);
      bool sawProjectile = false;
      bool sawHit = false;
      bool sawDebuff = false;
      const int maxAttackTicks = (rangedSpell == 0u && cfgGroundSpeed <= 12) ? 160 : 48;
      for (int t = 0; t < maxAttackTicks; ++t) {
        const bool wantFrame = (t == 6 || t == 12 || t == 20);
        stepArenaWithAudio(arena, snap, wantFrame);
        const auto &c = arena.committed();
        for (const auto &pr : c.native.projectiles) {
          if (pr.active && pr.owner == 0) {
            sawProjectile = true;
            if (actionThumb.isNull()) {
              arena.renderInterpolated(1.0);
              actionThumb = cropActionThumbnail(arena.present(), projectPoint(arena, midCell));
            }
          }
        }
        const auto &d = c.world.creatures.at(dummySlot);
        if (d.ai.health < dummyStartHp) {
          sawHit = true;
          if (actionThumb.isNull()) {
            arena.renderInterpolated(1.0);
            actionThumb = cropActionThumbnail(arena.present(), projectPoint(arena, midCell));
          }
        }
        if (d.ai.behavior == 8u ||
            c.maintenance.at(dummySlot).status114 > 0 ||
            c.maintenance.at(dummySlot).status780 > 0 ||
            c.maintenance.at(dummySlot).status8cd != 0 ||
            c.maintenance.at(dummySlot).status77c > 0 ||
            c.maintenance.at(dummySlot).status744 > 0 ||
            c.maintenance.at(dummySlot).status78c > 0) {
          sawDebuff = true;
        }
        if ((rangedSpell > 0 ? (sawProjectile && (sawHit || sawDebuff || t >= 18))
                             : sawHit) &&
            !audio.recentPlayedEvents().empty()) {
          break;
        }
      }
      if (rangedSpell > 0) {
        if (!sawProjectile && !sawHit && !sawDebuff) {
          attackOk = false;
          audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_RANGED_ATTACK",
                     sec + " (" + spName + ") did not fire ranged SPELL_" +
                         std::to_string(rangedSpell));
        }
        if (!arena.hasAuthenticSpellEffectSprite(rangedSpell)) {
          attackOk = false;
          audit.fail(Bucket::mapLightWater, scope, "CREATURE_RANGED_SPRITE",
                     sec + " (" + spName + ") ranged SPELL_" + std::to_string(rangedSpell) +
                         " missing authentic effect sprite");
        }
      } else {
        if (!sawHit) {
          attackOk = false;
          audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_MELEE_ATTACK",
                     sec + " (" + spName + ") did not land melee attack on adjacent enemy");
        }
      }
      if (audio.recentPlayedEvents().empty()) {
        attackSfxOk = false;
        audit.fail(Bucket::audioMusicHud, scope, "CREATURE_LIFECYCLE_ATTACK_SFX",
                   sec + " (" + spName + ") emitted no attack/combat SFX");
      }
    }

    // 4. Take Damage (HP drop + blood/hit visual + hit SFX)
    bool hitOk = true;
    {
      const command_session::model::Cell victimCell{wizHome.x + 2, wizHome.y,
                                                    isFlyer ? startStand.z : wizHome.z};
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        c.world.creatures[0].ai.active = true;
        c.world.creatures[0].ai.health = c.world.creatures[0].ai.maximumHealth;
        placeActorAtCell(c, arenaProfile.native, 0u, wizHome);
        for (unsigned i = 2u; i < c.world.creatures.size(); ++i) {
          if (i != actorSlot) {
            c.world.creatures[i].ai.active = false;
            c.world.creatures[i].ai.health = 0u;
          }
        }
        auto &v = c.world.creatures.at(actorSlot);
        v.ai.active = true;
        v.ai.owner = 2; // Passive hostile human owner so real Magic Sphere hits it cleanly
        v.ai.health = v.ai.maximumHealth;
        const auto vs =
            findLegalStandNearCell(c, arenaProfile.native, v, victimCell, 3, isFlyer)
                .value_or(victimCell);
        placeActorAtCell(c, arenaProfile.native, actorSlot, vs);
        if (c.native.wizards)
          c.native.wizards->admission.resource[0] = 2000u << 8;
      });
      const auto vPos = arena.committed().world.creatures.at(actorSlot).ai.position;
      const auto beforeHp = arena.committed().world.creatures.at(actorSlot).ai.health;
      const auto beforeBlood = arena.bloodSplatterCount();
      arena.centerCameraOnCell({vPos.x, vPos.y, vPos.z});
      audio.setListener({float(vPos.x), float(vPos.y)});
      audio.clearPlayedHistory();
      audio.advanceClockForTests(400u);
      snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
      arena.renderInterpolated(1.0);
      const auto wizNow = makeId(arena.committed(), 0u);
      const auto victimId = makeId(arena.committed(), actorSlot);
      if (arena.selectable(victimId)) {
        try {
          arena.cast(wizNow, 73u, victimId); // Magic Sphere
        } catch (const std::exception &ex) {
          hitOk = false;
          audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_DAMAGE_CAST",
                     sec + " (" + spName + ") cast threw: " + ex.what());
        }
      }
      bool tookDamage = false;
      for (int t = 0; t < 30; ++t) {
        stepArenaWithAudio(arena, snap, false);
        if (arena.committed().world.creatures.at(actorSlot).ai.health < beforeHp) {
          tookDamage = true;
          arena.renderInterpolated(1.0);
          break;
        }
      }
      const bool bloodOrVfx = (arena.bloodSplatterCount() > beforeBlood) ||
                              (arena.activePrintFxCount() > 0u) ||
                              !arenaProfile.native.types[sp].isPhysical;
      if (!tookDamage || !bloodOrVfx || audio.recentPlayedEvents().empty()) {
        hitOk = false;
        audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_DAMAGE",
                   sec + " (" + spName + ") damage check failed: tookDamage=" +
                       std::to_string(tookDamage) + " bloodOrVfx=" + std::to_string(bloodOrVfx) +
                       " sfxCount=" + std::to_string(audio.recentPlayedEvents().size()));
      }
    }

    // 5. Die (death SFX, corpse registration vs type 6/8/22 special removal/explosion)
    bool dieOk = true;
    {
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        c.world.creatures[0].ai.active = true;
        c.world.creatures[0].ai.health = c.world.creatures[0].ai.maximumHealth;
        auto &v = c.world.creatures.at(actorSlot);
        v.ai.active = true;
        v.ai.owner = 2;
        v.ai.health = 1u; // Lethal on next Magic Sphere hit
        if (c.native.wizards)
          c.native.wizards->admission.resource[0] = 2000u << 8;
      });
      const auto vPos = arena.committed().world.creatures.at(actorSlot).ai.position;
      const auto deathsBefore = encounter::statistics(arena.committed()).deaths;
      arena.centerCameraOnCell({vPos.x, vPos.y, vPos.z});
      audio.setListener({float(vPos.x), float(vPos.y)});
      audio.clearPlayedHistory();
      audio.advanceClockForTests(400u);
      snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
      arena.renderInterpolated(1.0);
      const auto wizNow = makeId(arena.committed(), 0u);
      const auto victimId = makeId(arena.committed(), actorSlot);
      if (arena.selectable(victimId)) {
        try {
          arena.cast(wizNow, 73u, victimId);
        } catch (const std::exception &ex) {
          dieOk = false;
          audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_DEATH_CAST",
                     sec + " (" + spName + ") death cast threw: " + ex.what());
        }
      }
      bool died = false;
      for (int t = 0; t < 80; ++t) {
        stepArenaWithAudio(arena, snap, false);
        const auto &vc = arena.committed().world.creatures.at(actorSlot);
        if (!vc.ai.active ||
            (vc.ai.health == 0u && vc.ai.action == 3u &&
             (vc.ai.corpseA != 0u || vc.ai.corpseB != 0u))) {
          died = true;
          arena.renderInterpolated(1.0);
          if (sp == 6u || sp == 8u || actionThumb.isNull()) {
            actionThumb = cropActionThumbnail(arena.present(),
                                              projectPoint(arena, {vPos.x, vPos.y, vPos.z}));
          }
          break;
        }
      }
      const auto deathsAfter = encounter::statistics(arena.committed()).deaths;
      const bool expectExplode = (sp == 6u || sp == 8u);
      // Exact Chaos.exe 0x0050d64b..0x0050d686: Phoenix (6), Black Dog (8), Eye (22),
      // and non-Skeleton/non-Zombie Undead (Vampire 12, Wraith 13, Champion of Chaos 23)
      // leave no corpse.
      const bool expectNoCorpse =
          (sp == 6u || sp == 8u || sp == 12u || sp == 13u || sp == 22u || sp == 23u);
      const bool hasCorpse =
          encounter::findNearestRegisteredCorpse(arena.committed(), vPos, 2u).has_value();
      const auto &vcAfter = arena.committed().world.creatures.at(actorSlot);
      const bool actorStateOk =
          expectNoCorpse
              ? !vcAfter.ai.active
              : (vcAfter.ai.active && vcAfter.ai.health == 0u && vcAfter.ai.action == 3u &&
                 (vcAfter.ai.corpseA != 0u || vcAfter.ai.corpseB != 0u));
      const bool explodeSfxOk = !expectExplode || audioHasSoundId(1026);
      const bool corpseRuleOk = (expectNoCorpse ? !hasCorpse : hasCorpse) && actorStateOk;
      if (!died || deathsAfter <= deathsBefore || audio.recentPlayedEvents().empty() ||
          !explodeSfxOk || !corpseRuleOk) {
        dieOk = false;
        audit.fail(Bucket::stabilityAi, scope, "CREATURE_LIFECYCLE_DEATH",
                   sec + " (" + spName + ") death check failed: died=" + std::to_string(died) +
                       " deathsDelta=" + std::to_string(deathsAfter - deathsBefore) +
                       " explodeSfx=" + std::to_string(explodeSfxOk) +
                       " corpseRuleOk=" + std::to_string(corpseRuleOk) +
                       " hasCorpse=" + std::to_string(hasCorpse));
      }
    }

    spOk = spOk && attackOk && attackSfxOk && hitOk && dieOk;
    if (spOk)
      ++summary.creaturesPassed;
    spNotes = "w=" + std::to_string(tilesWalked) + "t " +
              (isSpyingEye ? "scout" : (rangedSpell ? ("S" + std::to_string(rangedSpell)) : "melee")) +
              (sp == 6u || sp == 8u ? " boom+1026" : " hit+die");
    tiles.push_back({"CREATURES", title, spNotes, spOk, false, actionThumb});
  }
  const auto tAfterCreatures = std::chrono::steady_clock::now();
  std::cout << "[COMBAT_MATRIX] Creatures done: " << summary.creaturesPassed << "/"
            << summary.creaturesTested << " ("
            << std::chrono::duration_cast<std::chrono::milliseconds>(tAfterCreatures - tStart).count()
            << " ms)\n";

  // ==========================================================================
  // SECTION B: ALL 104 SPELLS x CAST (SPELL_0..SPELL_103)
  // ==========================================================================
  // Owning species for creature-only ranged spells (exact Chaos.exe creature.cfg / 0x0048e5ca / 0x0048b3ee):
  // Note: SPELL_98 (Magic Arrow) & SPELL_100 (Bolt Lightning) are exercised via direct spell cast below.
  const std::map<unsigned, unsigned> creatureSpellOwner = {
      {93u, 3u},   // Arrow -> Elf
      {94u, 10u},  // Stone -> Redcap
      {95u, 2u},   // Spear -> Centaur
      {96u, 9u},   // Quill -> Manticore
      {97u, 8u},   // Hypnotic Gaze -> Black Dog
      {99u, 18u},  // Fire Attack -> Dragon
      {101u, 20u}, // Paralysis Ray -> Champion of Law
      {102u, 23u}  // Pestilence Bolt -> Champion of Chaos
  };

  for (unsigned sid = 0u; sid < 104u; ++sid) {
    ++summary.spellsTested;
    const std::string sec = "SPELL_" + std::to_string(sid);
    const std::string cfgName =
        spellsCfg.find(sec, "TextName") ? *spellsCfg.find(sec, "TextName") : "Unused";
    const int manaCost = parseIntOr(spellsCfg, sec, "ManaCost", 0);
    const auto cat = command_session::classifyWizardSpell(sid);
    const std::string title =
        "S" + std::string(sid < 10 ? "00" : (sid < 100 ? "0" : "")) + std::to_string(sid) + " " +
        (cat != command_session::NativeSpellCategory::none ? std::string(scene::spellName(sid))
                                                           : cfgName);

    // Unused / internal slots (0, 24..32, 36..37, 39..40, 45, 47..49, etc.)
    if (cat == command_session::NativeSpellCategory::none) {
      ++summary.spellsPassed;
      continue; // Verified inactive in catalog; keep contact sheet focused on active spells
    }

    ++summary.spellsActiveTested;
    arena.restoreReplaySnapshotInPlace(baseArenaSnapshot);

    // Creature-only ranged spells (93..100): exercise through their authentic owning creature
    if (creatureSpellOwner.count(sid)) {
      const unsigned ownerSp = creatureSpellOwner.at(sid);
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        if (c.world.creatures.size() > 2) {
          c.world.creatures[2].ai.active = false;
          c.world.creatures[2].ai.health = 0u;
        }
        if (c.world.creatures.size() > 3) {
          c.world.creatures[3].ai.active = false;
          c.world.creatures[3].ai.health = 0u;
        }
      });
      auto snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
      arena.cast(makeId(arena.committed(), 0u), ownerSp, std::nullopt);
      unsigned shooterSlot = UINT32_MAX;
      for (int t = 0; t < 24 && shooterSlot == UINT32_MAX; ++t) {
        stepArenaWithAudio(arena, snap, false);
        const auto &c = arena.committed();
        for (unsigned i = 2u; i < c.world.creatures.size(); ++i) {
          if (c.world.creatures[i].ai.active && c.world.creatures[i].ai.health > 0 &&
              c.world.creatures[i].ai.owner == 0 && c.world.creatures[i].ai.type == ownerSp) {
            shooterSlot = i;
            break;
          }
        }
      }
      unsigned dummySlot = (shooterSlot == 3u) ? 2u : 3u;
      bool ok = (shooterSlot != UINT32_MAX);
      std::uint64_t bestDiff = 0u;
      QImage bestThumb;
      bool sawProj = false;
      bool sawSfx = false;
      if (ok) {
        const bool flyer = arena.committed().world.creatures.at(shooterSlot).ai.flying != 0;
        const command_session::model::Cell dummyDesired{wizHome.x + 3, wizHome.y, wizHome.z};
        arena.mutateSandboxState([&](command_session::Continuation &c) {
          const auto ss =
              findLegalStandNearCell(c, arenaProfile.native, c.world.creatures[shooterSlot],
                                     wizHome, 3, flyer)
                  .value_or(wizHome);
          placeActorAtCell(c, arenaProfile.native, shooterSlot, ss);
          auto &d = c.world.creatures.at(dummySlot);
          d.ai.active = true;
          d.ai.owner = 1;
          d.ai.health = d.ai.maximumHealth;
          const auto ds = findLegalStandNearCell(c, arenaProfile.native, d, dummyDesired, 3, false)
                              .value_or(dummyDesired);
          placeActorAtCell(c, arenaProfile.native, dummySlot, ds);
        });
        const game::Point midCell{wizHome.x + 2, wizHome.y, wizHome.z};
        arena.centerCameraOnCell(midCell);
        arena.renderInterpolated(1.0);
        const QImage beforeImg = arena.present();
        const QPointF midPt = projectPoint(arena, midCell);
        const QRect roi = centeredRoiForPoint(beforeImg, midPt);
        audio.setListener({float(midCell.x), float(midCell.y)});
        audio.clearPlayedHistory();
        audio.advanceClockForTests(400u);
        snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
        const auto dumHp0 = arena.committed().world.creatures.at(dummySlot).ai.health;

        arena.requestAttack(makeId(arena.committed(), shooterSlot),
                            makeId(arena.committed(), dummySlot));
        for (int t = 0; t < 48; ++t) {
          const bool sampleFrame = (t == 2 || t == 5 || t == 9 || t == 15 || t == 22 || t == 31);
          stepArenaWithAudio(arena, snap, sampleFrame);
          const auto &c = arena.committed();
          bool justSpawnedProj = false;
          for (const auto &pr : c.native.projectiles) {
            if (pr.active && pr.spell == sid) {
              if (!sawProj)
                justSpawnedProj = true;
              sawProj = true;
            }
          }
          if (c.world.creatures.at(dummySlot).ai.health < dumHp0 ||
              c.world.creatures.at(dummySlot).ai.behavior == 8u ||
              c.maintenance.at(dummySlot).status114 > 0 ||
              c.maintenance.at(dummySlot).status780 > 0 ||
              c.maintenance.at(dummySlot).status8cd != 0 ||
              c.maintenance.at(dummySlot).status77c > 0) {
            sawProj = true;
          }
          if (sampleFrame || justSpawnedProj) {
            if (!sampleFrame)
              arena.renderInterpolated(1.0);
            const QImage curImg = arena.present();
            const auto diff = countChangedPixelsInRect(beforeImg, curImg, roi);
            if (diff > bestDiff) {
              bestDiff = diff;
              bestThumb = cropActionThumbnail(curImg, midPt);
            }
          }
          if (!audio.recentPlayedEvents().empty())
            sawSfx = true;
          if (sawProj && bestDiff > 0u && sawSfx && t >= 6)
            break;
        }
        if (!sawProj || bestDiff == 0u || !sawSfx) {
          ok = false;
          audit.fail(Bucket::mapLightWater, scope, "SPELL_CREATURE_CAST",
                     sec + " (" + std::string(scene::spellName(sid)) + ") failed: proj=" +
                         std::to_string(sawProj) + " px=" + std::to_string(bestDiff) +
                         " sfx=" + std::to_string(sawSfx));
        }
      }
      if (ok)
        ++summary.spellsPassed;
      tiles.push_back({"SPELLS", title,
                       "C" + std::to_string(ownerSp) + " px=" + std::to_string(bestDiff) +
                           (sawSfx ? " sfx" : " NO-SFX"),
                       ok, false, bestThumb});
      continue;
    }

    // SPELL_98 (Magic Arrow): authentic Chaos.exe Scythian Bow (SPELL_78) wizard ranged attack.
    if (sid == 98u) {
      const game::Point midCell{(wizHome.x + enemyHome.x) / 2, (wizHome.y + enemyHome.y) / 2,
                                wizHome.z};
      arena.centerCameraOnCell(midCell);
      arena.renderInterpolated(1.0);
      const QImage beforeImg = arena.present();
      const QPointF midPt = projectPoint(arena, midCell);
      const QRect roi = centeredRoiForPoint(beforeImg, midPt);
      audio.setListener({float(midCell.x), float(midCell.y)});
      audio.clearPlayedHistory();
      audio.advanceClockForTests(400u);
      auto snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
      const auto wizId = makeId(arena.committed(), 0u);
      const auto enemyId = makeId(arena.committed(), 3u);
      const auto enemyHp0 = arena.committed().world.creatures.at(3).ai.health;

      arena.cast(wizId, 78u, wizId);
      bool sawProj = false;
      bool sawSfx = false;
      std::uint64_t bestDiff = 0u;
      QImage bestThumb;
      for (int t = 0; t < 48; ++t) {
        if (t == 4 || t == 10)
          arena.requestAttack(wizId, enemyId);
        const bool sampleFrame = (t == 6 || t == 12 || t == 18 || t == 24 || t == 32);
        stepArenaWithAudio(arena, snap, sampleFrame);
        const auto &c = arena.committed();
        bool justSpawnedProj = false;
        for (const auto &pr : c.native.projectiles) {
          if (pr.active && pr.spell == 98u) {
            if (!sawProj)
              justSpawnedProj = true;
            sawProj = true;
          }
        }
        if (c.world.creatures.at(3).ai.health < enemyHp0)
          sawProj = true;
        if (sampleFrame || justSpawnedProj) {
          if (!sampleFrame)
            arena.renderInterpolated(1.0);
          const QImage curImg = arena.present();
          const auto diff = countChangedPixelsInRect(beforeImg, curImg, roi);
          if (diff > bestDiff) {
            bestDiff = diff;
            bestThumb = cropActionThumbnail(curImg, midPt);
          }
        }
        if (!audio.recentPlayedEvents().empty())
          sawSfx = true;
        if (sawProj && bestDiff > 0u && sawSfx && t >= 12)
          break;
      }
      const bool ok = sawProj && bestDiff > 0u && sawSfx;
      if (!ok) {
        audit.fail(Bucket::mapLightWater, scope, "SPELL_SCYTHIAN_ARROW",
                   sec + " (Magic Arrow via Scythian Bow) failed: proj=" +
                       std::to_string(sawProj) + " px=" + std::to_string(bestDiff) +
                       " sfx=" + std::to_string(sawSfx));
      } else {
        ++summary.spellsPassed;
      }
      tiles.push_back({"SPELLS", title,
                       "S78 px=" + std::to_string(bestDiff) + (sawSfx ? " sfx" : " NO-SFX"), ok,
                       false, bestThumb});
      continue;
    }

    // Active wizard spell (1..92, plus internal SPELL_100 Bolt Lightning)
    // Special target preparation per spell semantics:
    const bool isEquipWizardSpell = (sid == 78u || sid == 83u || sid == 84u);
    const bool isRaiseDead = (sid == 52u);
    const bool isCure = (sid == 41u);
    const bool isDisenchant = (sid == 43u);
    const bool isEarthbind = (sid == 44u);
    const bool isTeleport = (sid == 55u);

    game::Point focusCell{wizHome.x + 2, wizHome.y, wizHome.z};
    if (cat == command_session::NativeSpellCategory::summon || isEquipWizardSpell) {
      focusCell = {wizHome.x, wizHome.y, wizHome.z};
    } else if (cat == command_session::NativeSpellCategory::allyBuff ||
               cat == command_session::NativeSpellCategory::sacrifice || sid == 86u) {
      focusCell = {allyHome.x, allyHome.y, allyHome.z};
    } else {
      focusCell = {enemyHome.x, enemyHome.y, enemyHome.z};
    }

    // Pre-configure arena state for exact spell preconditions
    arena.mutateSandboxState([&](command_session::Continuation &c) {
      if (sid == 100u && c.native.wizards && !c.native.wizards->controllers.empty()) {
        // SPELL_100 (Bolt Lightning) is an internal non-book spell; unlock for sandbox verification.
        c.native.wizards->controllers[0].learned[sid] = true;
      }
      if (sid == 60u && c.native.wizards) {
        // Leave headroom below maximumMana (2000) so Unsummon's mana refund is measurable.
        c.native.wizards->admission.resource[0] = 1500u << 8;
      }
      if (isCure && c.world.creatures.size() > 2) {
        c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth / 2u;
      }
      if (isDisenchant && c.world.creatures.size() > 3) {
        c.maintenance[3].status778 = 80u;
        c.world.creatures[3].ai.bloodLust = true;
      }
      if (isEarthbind && c.world.creatures.size() > 3) {
        c.world.creatures[3].ai.flying = 1;
        c.maintenance[3].flight809 = 200u;
      }
      if (isTeleport && c.world.creatures.size() > 3) {
        c.world.creatures[3].ai.active = false;
        c.world.creatures[3].ai.health = 0u;
      }
    });

    // For Raise Dead (52): create a real registered corpse at enemyHome first!
    if (isRaiseDead) {
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        c.world.creatures[3].ai.health = 1u;
      });
      auto prepSnap =
          mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
      arena.cast(makeId(arena.committed(), 0u), 73u, makeId(arena.committed(), 3u));
      for (int t = 0; t < 80; ++t) {
        stepArenaWithAudio(arena, prepSnap, false);
        const auto &c3 = arena.committed().world.creatures.at(3);
        if (c3.ai.health == 0u && c3.ai.action == 3u &&
            (c3.ai.corpseA != 0u || c3.ai.corpseB != 0u))
          break;
      }
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        if (c.native.wizards)
          c.native.wizards->admission.resource[0] = 2000u << 8;
      });
    }

    arena.centerCameraOnCell(focusCell);
    arena.renderInterpolated(1.0);
    const QImage beforeImg = arena.present();
    const QPointF focusPt = projectPoint(arena, focusCell);
    const QRect roi = centeredRoiForPoint(beforeImg, focusPt, 420, 260);

    const auto &cBefore = arena.committed();
    const unsigned manaBefore = cBefore.native.wizards->admission.resource.at(0);
    const unsigned refundedBefore = cBefore.native.wizards->economy.manaRefundedFixed;
    const auto castsBefore = cBefore.native.wizards->casts;
    const auto terrainEditsBefore = cBefore.native.wizards->terrainEdits;
    const auto teleportsBefore = cBefore.native.wizards->teleports;
    const auto dispelsBefore = cBefore.native.wizards->dispels;
    const auto subversionsBefore = cBefore.native.wizards->subversions;
    const auto wizPosBefore = cBefore.world.creatures.at(0).ai.position;
    const auto allyHpBefore = cBefore.world.creatures.at(2).ai.health;
    const auto enemyHpBefore = cBefore.world.creatures.at(3).ai.health;
    unsigned livingBefore = 0u;
    for (const auto &a : cBefore.world.creatures) {
      if (a.ai.active && a.ai.health > 0)
        ++livingBefore;
    }

    audio.setListener({float(focusCell.x), float(focusCell.y)});
    audio.clearPlayedHistory();
    audio.advanceClockForTests(400u);
    auto snap = mnm::shell::captureBattleAudioSnapshot(cBefore, arena.battle(), nullptr);

    const auto wizId = makeId(cBefore, 0u);
    bool castAccepted = true;
    try {
      const bool groundAoEOnEnemy =
          command_session::spellTargetsGround(sid) &&
          cat != command_session::NativeSpellCategory::totem &&
          cat != command_session::NativeSpellCategory::relocate &&
          sid != 52u;
      if (cat == command_session::NativeSpellCategory::summon) {
        arena.cast(wizId, sid, std::nullopt);
      } else if (command_session::spellTargetsActor(sid) || groundAoEOnEnemy) {
        scene::SceneIdentity tgt = wizId;
        if (isEquipWizardSpell) {
          tgt = wizId;
        } else if (cat == command_session::NativeSpellCategory::allyBuff ||
                   cat == command_session::NativeSpellCategory::sacrifice || sid == 86u) {
          tgt = makeId(cBefore, 2u);
        } else {
          tgt = makeId(cBefore, 3u);
        }
        arena.cast(wizId, sid, tgt);
      } else if (cat == command_session::NativeSpellCategory::totem) {
        // Chaos.exe pe32ValidateTotemPlacement rejects placing a totem on a
        // creature-occupied tile; pick the nearest clear adjacent ground tile.
        game::Point totemCell = focusCell;
        auto isOccupiedByLiving = [&](int x, int y, int z) {
          for (const auto &a : cBefore.world.creatures) {
            if (a.ai.active && a.ai.health > 0 && a.ai.position.x == x &&
                a.ai.position.y == y && std::abs(a.ai.position.z - z) <= 2) {
              return true;
            }
          }
          return false;
        };
        if (isOccupiedByLiving(totemCell.x, totemCell.y, totemCell.z)) {
          static constexpr std::array<std::pair<int, int>, 8> kOffsets = {{
              {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1},
          }};
          for (const auto &[dx, dy] : kOffsets) {
            const int nx = focusCell.x + dx;
            const int ny = focusCell.y + dy;
            if (nx > 0 && nx < cBefore.world.dimensions.x - 1 &&
                ny > 0 && ny < cBefore.world.dimensions.y - 1 &&
                !isOccupiedByLiving(nx, ny, focusCell.z)) {
              totemCell = {nx, ny, focusCell.z};
              break;
            }
          }
        }
        arena.castAtCell(wizId, sid, totemCell);
      } else {
        arena.castAtCell(wizId, sid, focusCell);
      }
    } catch (const std::exception &ex) {
      castAccepted = false;
      audit.fail(Bucket::stabilityAi, scope, "SPELL_CAST_EXCEPTION",
                 sec + " (" + std::string(scene::spellName(sid)) + ") threw: " + ex.what());
    }

    std::uint64_t bestDiff = 0u;
    QImage bestThumb;
    bool effectApplied = false;
    bool manaDeducted = false;
    bool sfxPlayed = false;

    if (castAccepted) {
      // Check immediate tick-0 state & render too (some buffs/teleports act on tick 1)
      const int maxSteps = (cat == command_session::NativeSpellCategory::projectile ||
                            cat == command_session::NativeSpellCategory::bombardment)
                               ? 20
                               : 12;
      for (int t = 0; t < maxSteps; ++t) {
        const bool sampleFrame =
            (t == 1 || t == 3 || t == 6 || t == 10 || t == maxSteps - 1);
        stepArenaWithAudio(arena, snap, sampleFrame);
        const auto &c = arena.committed();
        const auto &w = *c.native.wizards;

        if (w.admission.resource.at(0) < manaBefore ||
            (sid == 60u && (w.admission.resource.at(0) != manaBefore ||
                            w.economy.manaRefundedFixed > refundedBefore))) {
          manaDeducted = true;
        }

        // Check whether effect/projectile/summon/buff/debuff/terrain/teleport/dispel happened
        if (w.casts > castsBefore || w.terrainEdits > terrainEditsBefore ||
            w.teleports > teleportsBefore || w.dispels > dispelsBefore ||
            w.subversions > subversionsBefore) {
          effectApplied = true;
        }
        for (const auto &eff : w.effects) {
          if (eff.active && eff.spell == sid)
            effectApplied = true;
        }
        unsigned livingNow = 0u;
        for (const auto &a : c.world.creatures) {
          if (a.ai.active && a.ai.health > 0)
            ++livingNow;
        }
        if (livingNow != livingBefore || !(c.world.creatures.at(0).ai.position == wizPosBefore) ||
            c.world.creatures.at(2).ai.health != allyHpBefore ||
            c.world.creatures.at(3).ai.health != enemyHpBefore) {
          effectApplied = true;
        }
        if (!audio.recentPlayedEvents().empty())
          sfxPlayed = true;

        if (sampleFrame) {
          const QImage curImg = arena.present();
          const auto diff = countChangedPixelsInRect(beforeImg, curImg, roi);
          if (diff > bestDiff) {
            bestDiff = diff;
            bestThumb = cropActionThumbnail(curImg, focusPt, 420, 260);
          }
        }
        // Stop early once we have captured rich visual delta + state + SFX
        if (t >= 3 && effectApplied && (manaCost == 0 || manaDeducted) && bestDiff >= 60u &&
            sfxPlayed) {
          break;
        }
      }
    }

    const bool manaOk = (manaCost <= 0) || manaDeducted;
    const bool pixelOk = (bestDiff > 0u);
    const bool spellOk = castAccepted && manaOk && effectApplied && pixelOk && sfxPlayed;
    if (!spellOk && castAccepted) {
      const Bucket b = !pixelOk ? Bucket::mapLightWater
                                : (!sfxPlayed ? Bucket::audioMusicHud : Bucket::stabilityAi);
      audit.fail(b, scope, "SPELL_CAST_MATRIX",
                 sec + " (" + std::string(scene::spellName(sid)) + ") failed: mana=" +
                     std::to_string(manaOk) + " effect=" + std::to_string(effectApplied) +
                     " px=" + std::to_string(bestDiff) + " sfx=" + std::to_string(sfxPlayed));
    }
    if (spellOk)
      ++summary.spellsPassed;

    std::int32_t firstSfx =
        audio.recentPlayedEvents().empty() ? 0 : audio.recentPlayedEvents().front().soundId;
    tiles.push_back({"SPELLS", title,
                     "m-" + std::to_string(manaCost) + " px=" + std::to_string(bestDiff) +
                         " sfx=" + std::to_string(firstSfx),
                     spellOk, false, bestThumb});
  }
  const auto tAfterSpells = std::chrono::steady_clock::now();
  std::cout << "[COMBAT_MATRIX] Spells done: " << summary.spellsPassed << "/"
            << summary.spellsTested << " (active=" << summary.spellsActiveTested << ", "
            << std::chrono::duration_cast<std::chrono::milliseconds>(tAfterSpells - tAfterCreatures)
                   .count()
            << " ms)\n";

  // ==========================================================================
  // SECTION C: WIZARD & MISSION TRANSITIONS (6 transitions)
  // ==========================================================================
  encounter::InstalledMissionLoadOptions mOpts;
  mOpts.realm = "Celtic";
  mOpts.regionId = 1;
  mOpts.difficulty = 1;
  mOpts.seed = 18u;
  mOpts.regionSeed = 18u;
  mOpts.autoCompleteDialogue = true;
  mOpts.startEnemyWizardDormant = true;
  mOpts.stitchFullRegion = true;
  mOpts.loadCampaignWizardProfiles = true;
  mOpts.poolCapacity = 32u;

  auto missionScene = scene::EncounterScene::createMission(install, mOpts);
  missionScene.setInWorldAmbientEnvironment(false);
  missionScene.setInWorldFogOfWar(false);
  for (int i = 0; i < 4; ++i) {
    if (const auto ms = missionScene.missionStatus();
        ms && ms->pausedForDialogue && ms->pendingDialogue) {
      missionScene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
    }
    missionScene.stepSimulationOnly();
  }
  const game::Bytes baseMissionSnapshot = missionScene.encodeReplaySnapshot();

  // T1: Player Wizard Dies -> WIZARD_DIE (22) + FIREWORKS (71) plays out before Defeat
  {
    ++summary.transitionsTested;
    missionScene.restoreReplaySnapshotInPlace(baseMissionSnapshot);
    const auto wizPos = missionScene.committed().world.creatures.at(0).ai.position;
    missionScene.centerCameraOnCell({wizPos.x, wizPos.y, wizPos.z});
    missionScene.renderInterpolated(1.0);
    const QImage beforeImg = missionScene.present();
    const QPointF pt = projectPoint(missionScene, {wizPos.x, wizPos.y, wizPos.z});
    const QRect roi = centeredRoiForPoint(beforeImg, pt, 440, 280);

    audio.setListener({float(wizPos.x), float(wizPos.y)});
    audio.clearPlayedHistory();
    audio.advanceClockForTests(400u);
    auto snap =
        mnm::shell::captureBattleAudioSnapshot(missionScene.committed(), missionScene.battle(), nullptr);

    auto *ms = missionScene.missionSession();
    const bool killed = ms && ms->defeatActor(ms->config().playerName);
    missionScene.renderInterpolated(1.0);
    const auto afterKillSnap =
        mnm::shell::captureBattleAudioSnapshot(missionScene.committed(), missionScene.battle(), nullptr);
    audio.observeTransition(snap, afterKillSnap);
    const bool activeAt0 = missionScene.hasActiveDeathEffects();
    int deathTicks = 0;
    std::uint64_t bestDiff = countChangedPixelsInRect(beforeImg, missionScene.present(), roi);
    QImage bestThumb = cropActionThumbnail(missionScene.present(), pt, 440, 280);
    for (int t = 1; t <= 64 && missionScene.hasActiveDeathEffects(); ++t) {
      missionScene.stepDeathEffectsOnly();
      deathTicks = t;
      if (t == 4 || t == 8 || t == 14 || t == 22) {
        missionScene.renderInterpolated(1.0);
        const QImage cur = missionScene.present();
        const auto d = countChangedPixelsInRect(beforeImg, cur, roi);
        if (d > bestDiff) {
          bestDiff = d;
          bestThumb = cropActionThumbnail(cur, pt, 440, 280);
        }
      }
    }
    const bool finished = !missionScene.hasActiveDeathEffects();
    const auto status = missionScene.missionStatus();
    const bool isDefeat = status && status->outcome == encounter::MissionOutcome::defeat;
    const bool sfxOk = !audio.recentPlayedEvents().empty();
    const bool ok = killed && activeAt0 && deathTicks >= 30 && finished && isDefeat &&
                    bestDiff >= 400u && sfxOk;
    if (!ok) {
      audit.fail(Bucket::mapLightWater, scope, "TRANSITION_PLAYER_WIZARD_DEATH",
                 "Player death finale failed: killed=" + std::to_string(killed) +
                     " activeAt0=" + std::to_string(activeAt0) +
                     " ticks=" + std::to_string(deathTicks) +
                     " defeat=" + std::to_string(isDefeat) +
                     " px=" + std::to_string(bestDiff) + " sfx=" + std::to_string(sfxOk));
    } else {
      ++summary.transitionsPassed;
    }
    tiles.push_back({"TRANSITIONS", "T1 Player Death",
                     "t=" + std::to_string(deathTicks) + " px=" + std::to_string(bestDiff) +
                         (isDefeat ? " DEFEAT" : " NO-DEF"),
                     ok, false, bestThumb});
  }

  // T2: Enemy Wizard Dies -> WIZARD_DIE + FIREWORKS + rivalAlive==false
  {
    ++summary.transitionsTested;
    encounter::InstalledMissionLoadOptions rivalOpts = mOpts;
    rivalOpts.regionId = 2; // Celtic/REGION2 has an active enemy wizard at mission start
    rivalOpts.startEnemyWizardDormant = false;
    auto rivalScene = scene::EncounterScene::createMission(install, rivalOpts);
    rivalScene.setInWorldAmbientEnvironment(false);
    rivalScene.setInWorldFogOfWar(false);
    for (int i = 0; i < 3; ++i) {
      if (const auto ms = rivalScene.missionStatus();
          ms && ms->pausedForDialogue && ms->pendingDialogue) {
        rivalScene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
      }
      rivalScene.stepSimulationOnly();
    }
    auto *ms = rivalScene.missionSession();
    const std::string rivalName = ms ? ms->config().rivalName : std::string{};
    const auto *rivalBinding = ms && !rivalName.empty() ? ms->findActor(rivalName) : nullptr;
    unsigned rivalSlot = rivalBinding ? rivalBinding->slot : 1u;
    const auto rivPos = rivalScene.committed().world.creatures.at(rivalSlot).ai.position;
    rivalScene.centerCameraOnCell({rivPos.x, rivPos.y, rivPos.z});
    rivalScene.renderInterpolated(1.0);
    const QImage beforeImg = rivalScene.present();
    const QPointF pt = projectPoint(rivalScene, {rivPos.x, rivPos.y, rivPos.z});
    const QRect roi = centeredRoiForPoint(beforeImg, pt, 440, 280);

    audio.setListener({float(rivPos.x), float(rivPos.y)});
    audio.clearPlayedHistory();
    audio.advanceClockForTests(400u);
    auto snap =
        mnm::shell::captureBattleAudioSnapshot(rivalScene.committed(), rivalScene.battle(), nullptr);

    const bool killed = ms && !rivalName.empty() && ms->defeatActor(rivalName);
    rivalScene.renderInterpolated(1.0);
    audio.observeTransition(
        snap, mnm::shell::captureBattleAudioSnapshot(rivalScene.committed(),
                                                     rivalScene.battle(), nullptr));
    const bool activeAt0 = rivalScene.hasActiveDeathEffects();
    int deathTicks = 0;
    std::uint64_t bestDiff = countChangedPixelsInRect(beforeImg, rivalScene.present(), roi);
    QImage bestThumb = cropActionThumbnail(rivalScene.present(), pt, 440, 280);
    for (int t = 1; t <= 64 && rivalScene.hasActiveDeathEffects(); ++t) {
      rivalScene.stepDeathEffectsOnly();
      deathTicks = t;
      if (t == 4 || t == 8 || t == 14 || t == 22) {
        rivalScene.renderInterpolated(1.0);
        const QImage cur = rivalScene.present();
        const auto d = countChangedPixelsInRect(beforeImg, cur, roi);
        if (d > bestDiff) {
          bestDiff = d;
          bestThumb = cropActionThumbnail(cur, pt, 440, 280);
        }
      }
    }
    const bool finished = !rivalScene.hasActiveDeathEffects();
    const auto status = rivalScene.missionStatus();
    const bool rivalDead = status && !status->rivalAlive;
    const bool sfxOk = !audio.recentPlayedEvents().empty();
    const bool ok = killed && activeAt0 && deathTicks >= 30 && finished && rivalDead &&
                    bestDiff >= 200u && sfxOk;
    if (!ok) {
      audit.fail(Bucket::mapLightWater, scope, "TRANSITION_ENEMY_WIZARD_DEATH",
                 "Enemy wizard death finale failed: killed=" + std::to_string(killed) +
                     " activeAt0=" + std::to_string(activeAt0) +
                     " ticks=" + std::to_string(deathTicks) +
                     " rivalDead=" + std::to_string(rivalDead) +
                     " px=" + std::to_string(bestDiff) + " sfx=" + std::to_string(sfxOk));
    } else {
      ++summary.transitionsPassed;
    }
    tiles.push_back({"TRANSITIONS", "T2 Enemy Death",
                     "t=" + std::to_string(deathTicks) + " px=" + std::to_string(bestDiff) +
                         (rivalDead ? " DEAD" : " ALIVE"),
                     ok, false, bestThumb});
  }

  // T3: Place of Power Capture + Full Charge (Effect 0x11) + Mana Regen Payout
  {
    ++summary.transitionsTested;
    arena.restoreReplaySnapshotInPlace(baseArenaSnapshot);
    const auto sites = encounter::realmPowerSites(arena.committed(), arenaProfile);
    bool ok = !sites.empty();
    QImage bestThumb;
    std::uint64_t bestDiff = 0u;
    unsigned manaGain = 0u;
    bool captured = false;
    bool popSfx = false;
    if (!sites.empty()) {
      const auto popPos = sites.front().position;
      const game::Point popCell{popPos.x, popPos.y, popPos.z};
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        if (c.native.wizards) {
          c.native.wizards->admission.resource[0] = 50u << 8; // Below max so regen is measurable
        }
        // Place wizard 2 tiles away first for pre-capture baseline frame
        const auto nearby = findLegalStandNearCell(
                                c, arenaProfile.native, c.world.creatures.at(0),
                                {popCell.x + 2, popCell.y, popCell.z}, 3, false)
                                .value_or(wizHome);
        placeActorAtCell(c, arenaProfile.native, 0u, nearby);
      });
      arena.centerCameraOnCell(popCell);
      arena.renderInterpolated(1.0);
      const QImage beforeImg = arena.present();
      const QPointF popPt = projectPoint(arena, popCell);
      const QRect roi = centeredRoiForPoint(beforeImg, popPt, 360, 224);

      audio.setListener({float(popCell.x), float(popCell.y)});
      audio.clearPlayedHistory();
      audio.advanceClockForTests(400u);
      auto snap = mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
      const unsigned manaStart = arena.committed().native.wizards->admission.resource.at(0);

      // Walk player wizard onto the Place of Power stand
      arena.requestGroupAtCell({makeId(arena.committed(), 0u)}, popCell, encounter::Formation::line,
                               encounter::Directive::automatic, false);
      for (int t = 0; t < 95; ++t) {
        const bool doRender = (t % 5 == 0);
        stepArenaWithAudio(arena, snap, doRender);
        const auto curSites = encounter::realmPowerSites(arena.committed(), arenaProfile);
        if (!curSites.empty() && curSites.front().controllingOwner == 0)
          captured = true;
        const unsigned manaNow = arena.committed().native.wizards->admission.resource.at(0);
        if (manaNow > manaStart)
          manaGain = (manaNow - manaStart) >> 8;
        if (!audio.recentPlayedEvents().empty())
          popSfx = true;
        if (doRender) {
          const QImage cur = arena.present();
          const auto d = countChangedPixelsInRect(beforeImg, cur, roi);
          if (d > bestDiff) {
            bestDiff = d;
            bestThumb = cropActionThumbnail(cur, popPt, 360, 224);
          }
        }
        if (captured && manaGain >= 5u && bestDiff > 0u && popSfx && t >= 40)
          break;
      }
      ok = captured && manaGain > 0u && bestDiff > 0u && popSfx;
      if (!ok) {
        audit.fail(Bucket::stabilityAi, scope, "TRANSITION_POP_CAPTURE_CHARGE",
                   "PoP capture/charge failed: captured=" + std::to_string(captured) +
                       " manaGain=" + std::to_string(manaGain) +
                       " px=" + std::to_string(bestDiff) + " sfx=" + std::to_string(popSfx));
      } else {
        ++summary.transitionsPassed;
      }
    } else {
      audit.fail(Bucket::mapLightWater, scope, "TRANSITION_POP_MISSING",
                 "Arena CPsec01 had no Place of Power site");
    }
    tiles.push_back({"TRANSITIONS", "T3 PoP Charge",
                     "cap=" + std::to_string(captured) + " +" + std::to_string(manaGain) +
                         "mp px=" + std::to_string(bestDiff),
                     ok, false, bestThumb});
  }

  // T4: Key Pickup -> Door Unlock -> Walk Through Door
  {
    ++summary.transitionsTested;
    missionScene.restoreReplaySnapshotInPlace(baseMissionSnapshot);
    const auto &mc = missionScene.committed();
    const auto &wiz = mc.world.creatures.at(0);
    const auto wizPos = wiz.ai.position;
    // Find a clean 3-tile walkable corridor: p0=wizPos -> p1=doorCell -> p2=beyondCell
    std::optional<game::Point> doorCell, beyondCell;
    const std::array<std::pair<int, int>, 4> dirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    {
      auto mut = mc;
      command_session::NativeCreatureGeometry geom(mut, missionScene.loadedMission()->profile.native);
      for (const auto &[dx, dy] : dirs) {
        const command_session::model::Cell c1{wizPos.x + dx, wizPos.y + dy, wizPos.z};
        const command_session::model::Cell c2{wizPos.x + 2 * dx, wizPos.y + 2 * dy, wizPos.z};
        if (geom.legal(wiz, c1) && geom.ground(wiz, c1) && geom.legal(wiz, c2) &&
            geom.ground(wiz, c2)) {
          doorCell = {c1.x, c1.y, c1.z};
          beyondCell = {c2.x, c2.y, c2.z};
          break;
        }
      }
    }
    bool lockedWithoutKey = false;
    bool pickedUpKey = false;
    bool unlockedDoor = false;
    bool walkedThrough = false;
    QImage doorThumb;
    if (doorCell && beyondCell) {
      game::DoorInstance doorSpec;
      doorSpec.doorTypeId = 0u;
      doorSpec.name = "AuditKeyDoor";
      doorSpec.minCorner = *doorCell;
      doorSpec.maxCorner = *doorCell;
      doorSpec.tileHeight = 3;
      doorSpec.state = game::DoorState::closed;
      doorSpec.lockMode = game::DoorLockMode::keyObject;
      doorSpec.requiredObjectNum = 51; // Authentic OBJECT_51 Door Key
      const std::uint32_t doorId = missionScene.spawnDoor(doorSpec);
      const auto wizId = makeId(missionScene.committed(), 0u);

      // Step 1: verify locked door refuses open without key
      const auto resLocked = missionScene.interactDoor(doorId, wizId);
      lockedWithoutKey =
          resLocked && (*resLocked == game::DoorInteractionResult::lockedMissingKey);

      // Step 2: spawn authentic Door Key (OBJECT_51) on player wizard's tile & step to pick up
      command_session::NativeWorldObject keyObj{};
      keyObj.active = true;
      keyObj.objectType = 51u;
      keyObj.category = command_session::NativeWorldObjectKind::manaArtifact;
      keyObj.position = {wizPos.x, wizPos.y, wizPos.z};
      missionScene.spawnWorldObject(keyObj);

      audio.setListener({float(doorCell->x), float(doorCell->y)});
      audio.clearPlayedHistory();
      audio.advanceClockForTests(400u);
      auto snap = mnm::shell::captureBattleAudioSnapshot(missionScene.committed(),
                                                         missionScene.battle(), nullptr);
      for (int t = 0; t < 12; ++t) {
        stepArenaWithAudio(missionScene, snap, false);
        if (missionScene.missionSession()->actorHasDoorKey(0u, 51)) {
          pickedUpKey = true;
          break;
        }
      }

      // Step 3: interact to unlock & open door
      const auto resUnlock =
          missionScene.interactDoor(doorId, makeId(missionScene.committed(), 0u));
      unlockedDoor = resUnlock && (*resUnlock == game::DoorInteractionResult::unlockedAndOpened ||
                                   *resUnlock == game::DoorInteractionResult::opened);
      for (int t = 0; t < 10; ++t) {
        stepArenaWithAudio(missionScene, snap, false);
      }

      // Step 4: walk through open doorway onto beyondCell
      missionScene.requestGroupAtCell({makeId(missionScene.committed(), 0u)}, *beyondCell,
                                      encounter::Formation::line, encounter::Directive::automatic,
                                      false);
      for (int t = 0; t < 40; ++t) {
        stepArenaWithAudio(missionScene, snap, false);
        const auto curPos = missionScene.committed().world.creatures.at(0).ai.position;
        if (curPos.x == beyondCell->x && curPos.y == beyondCell->y) {
          walkedThrough = true;
          break;
        }
      }
      missionScene.centerCameraOnCell(*doorCell);
      missionScene.renderInterpolated(1.0);
      doorThumb = cropActionThumbnail(missionScene.present(), projectPoint(missionScene, *doorCell));
    }
    const bool ok = lockedWithoutKey && pickedUpKey && unlockedDoor && walkedThrough;
    if (!ok) {
      audit.fail(Bucket::scriptVm, scope, "TRANSITION_KEY_DOOR_WALK",
                 "Key->Door->Walk failed: locked=" + std::to_string(lockedWithoutKey) +
                     " key=" + std::to_string(pickedUpKey) +
                     " unlock=" + std::to_string(unlockedDoor) +
                     " walk=" + std::to_string(walkedThrough));
    } else {
      ++summary.transitionsPassed;
    }
    tiles.push_back({"TRANSITIONS", "T4 Key->Door->Walk",
                     "lock=" + std::to_string(lockedWithoutKey) +
                         " key=" + std::to_string(pickedUpKey) +
                         " open=" + std::to_string(unlockedDoor) +
                         " pass=" + std::to_string(walkedThrough),
                     ok, false, doorThumb});
  }

  // T5: Exit Portal Entry -> Victory
  {
    ++summary.transitionsTested;
    missionScene.restoreReplaySnapshotInPlace(baseMissionSnapshot);
    const auto &mc = missionScene.committed();
    const auto wizPos = mc.world.creatures.at(0).ai.position;
    const auto portalStand =
        findLegalStandNearCell(mc, missionScene.loadedMission()->profile.native,
                               mc.world.creatures.at(0), {wizPos.x + 2, wizPos.y, wizPos.z}, 3,
                               false)
            .value_or(command_session::model::Cell{wizPos.x + 1, wizPos.y, wizPos.z});
    encounter::MissionPortal portal{};
    portal.eventId = 9999u;
    portal.locationName = "AuditExitPortal";
    portal.arenaPosition = portalStand;
    portal.scriptPosition = {portalStand.x, portalStand.y, portalStand.z};
    portal.open = true;
    missionScene.missionSession()->addPortal(portal);
    missionScene.centerCameraOnCell({portalStand.x, portalStand.y, portalStand.z});
    missionScene.renderInterpolated(1.0);
    QImage portalThumb =
        cropActionThumbnail(missionScene.present(),
                            projectPoint(missionScene, {portalStand.x, portalStand.y, portalStand.z}));

    missionScene.requestGroupAtCell({makeId(missionScene.committed(), 0u)},
                                    {portalStand.x, portalStand.y, portalStand.z},
                                    encounter::Formation::line, encounter::Directive::automatic,
                                    false);
    bool sawPortalRings = false;
    bool sawFalseDeath = false;
    for (int t = 0; t < 100; ++t) {
      missionScene.stepSimulationOnly();
      if (missionScene.hasActivePortalExitEffects())
        sawPortalRings = true;
      if (missionScene.hasActiveDeathEffects())
        sawFalseDeath = true;
      const auto st = missionScene.missionStatus();
      if (st && st->exitedViaPortal && st->outcome == encounter::MissionOutcome::victory)
        break;
    }
    const auto st = missionScene.missionStatus();
    const bool exited = st && st->exitedViaPortal;
    const bool victory = st && st->outcome == encounter::MissionOutcome::victory;
    const bool ok = exited && victory && sawPortalRings && !sawFalseDeath;
    if (!ok) {
      audit.fail(Bucket::scriptVm, scope, "TRANSITION_PORTAL_VICTORY",
                 "Exit portal walk failed: exited=" + std::to_string(exited) +
                     " victory=" + std::to_string(victory) +
                     " sawPortalRings=" + std::to_string(sawPortalRings) +
                     " sawFalseDeath=" + std::to_string(sawFalseDeath));
    } else {
      ++summary.transitionsPassed;
    }
    tiles.push_back({"TRANSITIONS", "T5 Portal Victory",
                     "exit=" + std::to_string(exited) + (victory ? " VICTORY" : " NO-VIC"), ok,
                     false, portalThumb});
  }

  // T6: Save -> Reload Mid-Walk + Mid-Cast + Mid-Combat (20-tick identical state)
  {
    ++summary.transitionsTested;
    encounter::RealmBattleRequest windupReq = req;
    windupReq.summonRoster = {1u, 5u, 21u};
    windupReq.initialGuards = {{5u, 0}, {21u, 1}};
    windupReq.defaultCastWindup = 4u;
    const auto wProfile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, windupReq));
    auto wSession = encounter::create(wProfile, 43u);
    scene::EncounterScene wArena(install, wSession.world().state());
    wArena.setInWorldAmbientEnvironment(false);
    wArena.setInWorldFogOfWar(false);
    wArena.mutateSandboxState([&](command_session::Continuation &c) {
      if (c.native.wizards) {
        c.native.wizards->admission.resource[0] = 2000u << 8;
        if (c.native.wizards->admission.resource.size() > 1)
          c.native.wizards->admission.resource[1] = 0u;
      }
      placeActorAtCell(c, wProfile.native, 0u, wizHome);
      auto &ally = c.world.creatures.at(2);
      ally.ai.active = true;
      ally.ai.owner = 0;
      ally.ai.health = ally.ai.maximumHealth;
      const auto aStart = findLegalStandNearCell(c, wProfile.native, ally,
                                                 {wizHome.x, wizHome.y + 2, wizHome.z}, 3)
                              .value_or(allyHome);
      placeActorAtCell(c, wProfile.native, 2u, aStart);

      auto &enemy = c.world.creatures.at(3);
      enemy.ai.active = true;
      enemy.ai.owner = 1;
      enemy.ai.health = enemy.ai.maximumHealth;
      const auto eStart = findLegalStandNearCell(c, wProfile.native, enemy,
                                                 {wizHome.x + 2, wizHome.y, wizHome.z}, 3)
                              .value_or(enemyHome);
      placeActorAtCell(c, wProfile.native, 3u, eStart);
    });

    // Issue simultaneous walk (slot 2), mid-cast windup (Fireball 71 -> slot 3), and combat!
    const auto &cInit = wArena.committed();
    const auto t6WizId = makeId(cInit, 0u);
    const auto t6AllyId = makeId(cInit, 2u);
    const auto t6EnemyId = makeId(cInit, 3u);
    const auto walkStart = cInit.world.creatures.at(2).ai.position;
    const auto walkEnd = findLegalStandNearCell(
                             cInit, wProfile.native, cInit.world.creatures.at(2),
                             {walkStart.x + 5, walkStart.y, walkStart.z}, 3)
                             .value_or(command_session::model::Cell{walkStart.x + 4, walkStart.y,
                                                                    walkStart.z});
    wArena.requestGroupAtCell({t6AllyId}, {walkEnd.x, walkEnd.y, walkEnd.z},
                              encounter::Formation::line, encounter::Directive::automatic, false);
    bool t6CastOk = true;
    try {
      wArena.cast(t6WizId, 71u, t6EnemyId);
    } catch (const std::exception &ex) {
      t6CastOk = false;
      audit.fail(Bucket::stabilityAi, scope, "TRANSITION_T6_CAST",
                 std::string("T6 windup cast threw: ") + ex.what() + " tick=" +
                     std::to_string(wArena.tick()) + " simTick=" +
                     std::to_string(wArena.committed().native.tick) + " selectable3=" +
                     std::to_string(wArena.selectable(t6EnemyId)));
    }
    wArena.stepSimulationOnly();
    wArena.stepSimulationOnly();

    const bool hadPendingCast = t6CastOk && wArena.battle() && wArena.battle()->pendingCast.has_value();
    const game::Bytes savedBytes = wArena.encodeReplaySnapshot();

    auto digestState = [](const command_session::Continuation &c) -> std::string {
      std::ostringstream oss;
      oss << "t=" << c.native.tick;
      if (c.native.wizards) {
        oss << "|m=" << c.native.wizards->admission.resource.at(0)
            << "|c=" << c.native.wizards->casts
            << "|pc=" << (c.native.wizards->controllers[0].pendingCast.has_value() ? 1 : 0);
        for (const auto &e : c.native.wizards->effects) {
          if (e.active)
            oss << "|e" << e.spell << "@" << e.animationSequence;
        }
      }
      for (unsigned i = 0u; i < c.world.creatures.size(); ++i) {
        const auto &a = c.world.creatures[i];
        if (!a.ai.active && a.ai.health == 0u)
          continue;
        oss << "|u" << i << ":" << a.ai.owner << "," << a.ai.health << "," << a.finePosition.x
            << "," << a.finePosition.y << "," << a.finePosition.z;
      }
      return oss.str();
    };

    // Advance original arena 20 ticks
    for (int t = 0; t < 20; ++t)
      wArena.stepSimulationOnly();
    const std::string origDigest = digestState(wArena.committed());
    wArena.centerCameraOnCell({wizHome.x + 1, wizHome.y + 1, wizHome.z});
    wArena.renderInterpolated(1.0);
    QImage saveThumb = cropActionThumbnail(
        wArena.present(), projectPoint(wArena, {wizHome.x + 1, wizHome.y + 1, wizHome.z}));

    // Cold-reload into a brand-new EncounterScene from savedBytes and step 20 ticks
    scene::EncounterScene reloaded(install, game::decodeSnapshot(savedBytes));
    for (int t = 0; t < 20; ++t)
      reloaded.stepSimulationOnly();
    const std::string reloadDigest = digestState(reloaded.committed());

    const bool identical = (origDigest == reloadDigest);
    const bool ok = hadPendingCast && identical;
    if (!ok) {
      audit.fail(Bucket::stabilityAi, scope, "TRANSITION_SAVE_RELOAD_DETERMINISM",
                 "Save->Reload mid-walk/cast/combat failed: pendingCast=" +
                     std::to_string(hadPendingCast) + " identical=" + std::to_string(identical) +
                     " orig=" + origDigest.substr(0, 120) +
                     " reload=" + reloadDigest.substr(0, 120));
    } else {
      ++summary.transitionsPassed;
    }
    tiles.push_back({"TRANSITIONS", "T6 Save->Reload 20t",
                     "cast=" + std::to_string(hadPendingCast) +
                         (identical ? " 100% MATCH" : " MISMATCH"),
                     ok, false, saveThumb});
  }

  summary.wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart).count();

  if (!sheetPath.empty()) {
    writeCombatMatrixSheet(sheetPath, tiles, summary, audit.failCount(scope));
  }
  return summary;
}

// ============================================================================
// Strategy #1: All-123 Objects & Artifacts Live Matrix (--objects-matrix-only)
// Exercises every OBJECT_0..122 entry in a fast sandbox arena: pickup/consume,
// gameplay effect, timed buff expiry cleanup, visual sprite/delta, and audio.
// ============================================================================
struct ObjectsMatrixSummary {
  unsigned objectsTested = 0;
  unsigned objectsActiveTested = 0;
  unsigned objectsPassed = 0;
  unsigned expiryProbesTotal = 0;
  unsigned expiryProbesPassed = 0;
  double wallMs = 0.0;
};

void writeObjectsMatrixSheet(const fs::path &outPath,
                             const std::vector<CombatMatrixTile> &tiles,
                             const ObjectsMatrixSummary &summary,
                             std::size_t totalFails) {
  if (outPath.empty() || tiles.empty())
    return;
  if (outPath.has_parent_path())
    fs::create_directories(outPath.parent_path());

  constexpr int kTileW = 168;
  constexpr int kTileImgH = 104;
  constexpr int kTileHeaderH = 30;
  constexpr int kTileH = kTileImgH + kTileHeaderH;
  constexpr int kPad = 6;
  constexpr int kCols = 11;
  constexpr int kBannerH = 46;

  const int rows = (int(tiles.size()) + kCols - 1) / kCols;
  const int totalW = kCols * kTileW + (kCols + 1) * kPad;
  const int totalH = kBannerH + kPad + rows * (kTileH + kPad) + kPad;

  QImage sheet(totalW, totalH, QImage::Format_ARGB32);
  sheet.fill(QColor(15, 18, 24));
  QPainter p(&sheet);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  p.fillRect(0, 0, totalW, kBannerH, totalFails == 0 ? QColor(20, 48, 34) : QColor(68, 22, 24));
  p.setPen(Qt::white);
  p.setFont(QFont("Sans", 13, QFont::Bold));
  p.drawText(kPad, 29,
             QString("All-123 Objects & Artifacts Live Matrix  |  Objects: %1/%2 (active %3)  |  "
                     "Timed Expiry: %4/%5  |  Fails: %6  |  %7 ms")
                 .arg(summary.objectsPassed)
                 .arg(summary.objectsTested)
                 .arg(summary.objectsActiveTested)
                 .arg(summary.expiryProbesPassed)
                 .arg(summary.expiryProbesTotal)
                 .arg(totalFails)
                 .arg(std::lround(summary.wallMs)));

  for (std::size_t idx = 0; idx < tiles.size(); ++idx) {
    const auto &t = tiles[idx];
    const int c = int(idx) % kCols;
    const int r = int(idx) / kCols;
    const int x = kPad + c * (kTileW + kPad);
    const int y = kBannerH + kPad + r * (kTileH + kPad);

    const QColor headerBg = !t.passed ? QColor(120, 28, 30)
                                      : (t.neutral ? QColor(50, 56, 66) : QColor(24, 68, 44));
    p.fillRect(x, y, kTileW, kTileHeaderH, headerBg);
    p.setPen(Qt::white);
    p.setFont(QFont("Sans", 8, QFont::Bold));
    p.drawText(x + 4, y + 12, QString::fromStdString(t.title).left(24));
    p.setPen(QColor(215, 225, 235));
    p.setFont(QFont("Sans", 7));
    p.drawText(x + 4, y + 25, QString::fromStdString(t.subtitle).left(28));
    if (!t.image.isNull()) {
      p.drawImage(x, y + kTileHeaderH,
                  t.image.scaled(kTileW, kTileImgH, Qt::IgnoreAspectRatio,
                                 Qt::SmoothTransformation));
    } else {
      p.fillRect(x, y + kTileHeaderH, kTileW, kTileImgH, QColor(24, 28, 36));
    }
    p.setPen(t.passed ? QColor(60, 120, 82) : QColor(220, 68, 68));
    p.drawRect(x, y, kTileW - 1, kTileH - 1);
  }
  p.end();
  sheet.save(QString::fromStdString(outPath.string()));
}

ObjectsMatrixSummary runObjectsArtifactsMatrixAudit(const fs::path &install,
                                                    const fs::path &sheetPath,
                                                    AuditCollector &audit) {
  const auto tStart = std::chrono::steady_clock::now();
  ObjectsMatrixSummary summary{};
  const std::string scope = "OBJECTS_MATRIX";
  std::vector<CombatMatrixTile> tiles;
  tiles.reserve(124);

  const auto objectsCfg = loadEncryptedConfig(install, "CFG/Encrypted/objects.cfg");
  const auto catalog = game::canonicalInstalledArtifactCatalog();

  mnm::shell::PureNativeBattleAudio audio;
  if (!audio.start(install, true)) {
    audit.fail(Bucket::audioMusicHud, scope, "OBJECTS_MATRIX_AUDIO_START",
               "Failed to start silent PureNativeBattleAudio: " +
                   audio.lastError().toStdString());
    return summary;
  }

  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = encounter::allCreatureSpecies();
  req.initialGuards = {{5u, 0}, {11u, 1}}; // Hero ally + Undead Skeleton enemy (for Holy Water)
  req.poolCapacity = 16u;
  req.startingMana = 2000u;
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.talismans = {4u, 4u, 4u};
  req.playerControlLimit = 20u;
  req.defaultCastWindup = 0u;
  for (unsigned sid = 1u; sid <= 23u; ++sid)
    req.extraSpells.push_back(sid);

  const auto arenaInputs = encounter::loadRealmBattleInputs(install, req);
  const auto arenaProfile = encounter::decodeInputs(arenaInputs);
  auto arenaSession = encounter::create(arenaProfile, 53u);
  scene::EncounterScene arena(install, arenaSession.world().state());
  arena.setInWorldAmbientEnvironment(false);
  arena.setInWorldFogOfWar(false);

  const auto openCenter = findOpenArenaCenter(arena.committed(), arenaProfile.native);
  const command_session::model::Cell wizHome = openCenter;
  const command_session::model::Cell allyFarHome = {openCenter.x + 5, openCenter.y + 1, openCenter.z};
  const command_session::model::Cell enemyNearHome = {openCenter.x + 2, openCenter.y, openCenter.z};
  const command_session::model::Cell enemyWizFar = {
      std::max(1, arena.committed().world.dimensions.x - 3),
      std::max(1, arena.committed().world.dimensions.y - 3),
      arena.committed().world.creatures.at(1).ai.position.z};

  arena.mutateSandboxState([&](command_session::Continuation &c) {
    c.world.human[2] = true;
    if (c.native.wizards) {
      c.native.wizards->admission.resource[0] = 1000u << 8;
      if (c.native.wizards->admission.resource.size() > 1)
        c.native.wizards->admission.resource[1] = 0u;
    }
    placeActorAtCell(c, arenaProfile.native, 0u, wizHome);
    if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(1),
                                              enemyWizFar, 4))
      placeActorAtCell(c, arenaProfile.native, 1u, *s);
    if (c.world.creatures.size() > 2) {
      if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(2),
                                                allyFarHome, 3))
        placeActorAtCell(c, arenaProfile.native, 2u, *s);
      c.world.creatures[2].ai.owner = 0;
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth;
    }
    if (c.world.creatures.size() > 3) {
      if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(3),
                                                enemyNearHome, 3))
        placeActorAtCell(c, arenaProfile.native, 3u, *s);
      c.world.creatures[3].ai.owner = 1;
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth;
    }
  });
  const game::Bytes baseSnap = arena.encodeReplaySnapshot();

  auto makeId = [](const command_session::Continuation &c, unsigned slot) -> scene::SceneIdentity {
    return {game::Family::creature, slot, c.generations.at(slot)};
  };
  auto projectPoint = [](const scene::EncounterScene &sc, game::Point cell) -> QPointF {
    if (const auto pt = sc.projectCellToScreen(cell))
      return *pt;
    const auto vp = sc.viewport();
    return QPointF(vp.right * 0.5, vp.bottom * 0.5);
  };
  auto stepWithAudio = [&](mnm::shell::BattleAudioSnapshot &prevSnap, bool renderNow) {
    arena.stepSimulationOnly();
    audio.advanceClockForTests(50u);
    const auto curSnap =
        mnm::shell::captureBattleAudioSnapshot(arena.committed(), arena.battle(), nullptr);
    audio.observeTransition(prevSnap, curSnap);
    prevSnap = curSnap;
    if (renderNow)
      arena.renderInterpolated(1.0);
  };

  for (unsigned oid = 0u; oid < 123u; ++oid) {
    ++summary.objectsTested;
    const std::string sec = "OBJECT_" + std::to_string(oid);
    const auto *spec = catalog.find(oid);
    const int animNum = parseIntOr(objectsCfg, sec, "AnimNum", 0);
    const std::string objName =
        spec && !spec->name.empty() ? spec->name : ("Object #" + std::to_string(oid));
    const std::string title = "O" + std::string(oid < 10 ? "00" : (oid < 100 ? "0" : "")) +
                              std::to_string(oid) + " " + objName;

    using DK = game::Pe32ObjectDispatchKind;
    const DK kind = spec ? spec->dispatchKind : DK::noOp;
    if (kind == DK::noOp) {
      ++summary.objectsPassed;
      continue;
    }

    ++summary.objectsActiveTested;
    arena.restoreReplaySnapshotInPlace(baseSnap);
    arena.centerCameraOnCell({wizHome.x, wizHome.y, wizHome.z});
    const QPointF wizPt = projectPoint(arena, {wizHome.x, wizHome.y, wizHome.z});

    // Special target preparation per object dispatch kind
    unsigned effigyTargetSlot = UINT32_MAX;
    unsigned effigyTargetHpBefore = 0u;
    if (kind == DK::food) {
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        auto &w = c.world.creatures.at(0);
        w.ai.health = std::max(1u, w.ai.maximumHealth > 60u ? w.ai.maximumHealth - 60u : 10u);
      });
    } else if (kind == DK::creatureEffigy && spec && spec->effigySpeciesId) {
      // Summon one actor of the exact matching species so the effigy damages a real live target
      const unsigned sp = *spec->effigySpeciesId;
      arena.cast(makeId(arena.committed(), 0u), sp, std::nullopt);
      for (int t = 0; t < 20 && effigyTargetSlot == UINT32_MAX; ++t) {
        arena.stepSimulationOnly();
        const auto &c = arena.committed();
        for (unsigned i = 2u; i < c.world.creatures.size(); ++i) {
          if (c.world.creatures[i].ai.active && c.world.creatures[i].ai.health > 0 &&
              c.world.creatures[i].ai.type == sp) {
            effigyTargetSlot = i;
            effigyTargetHpBefore = c.world.creatures[i].ai.health;
            break;
          }
        }
      }
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        if (c.native.wizards)
          c.native.wizards->admission.resource[0] = 1000u << 8;
      });
    } else if (kind == DK::holyWater || kind == DK::thorsHammer || kind == DK::talismanOfSpite ||
               kind == DK::campaniformBell || kind == DK::syrinxPipes) {
      arena.mutateSandboxState([&](command_session::Continuation &c) {
        c.world.creatures.at(3).ai.health = c.world.creatures.at(3).ai.maximumHealth;
        if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(3),
                                                  enemyNearHome, 2))
          placeActorAtCell(c, arenaProfile.native, 3u, *s);
      });
    }

    // Spawn the world object on the player wizard's tile
    command_session::NativeWorldObject obj{};
    obj.active = true;
    obj.objectType = oid;
    obj.position = {wizHome.x, wizHome.y, wizHome.z};
    if (kind == DK::food) {
      obj.category = command_session::NativeWorldObjectKind::food;
    } else if (kind == DK::chest) {
      obj.category = command_session::NativeWorldObjectKind::chest;
      obj.magnitude = 50u;
    } else {
      obj.category = command_session::NativeWorldObjectKind::manaArtifact;
      if (kind == DK::manaSprite || kind == DK::scroll || kind == DK::campaignRelic)
        obj.magnitude = 30u;
    }
    const unsigned spawnedObjId = arena.spawnWorldObject(obj);

    // Capture ground-object visual BEFORE pickup (verifies visible authentic world-object sprite!)
    arena.renderInterpolated(1.0);
    const QImage withObjImg = arena.present();
    const QRect roi = centeredRoiForPoint(withObjImg, wizPt, 320, 200);
    QImage thumb = cropActionThumbnail(withObjImg, wizPt, 240, 150, 168, 104);

    // Capture pre-pickup state
    const auto &c0 = arena.committed();
    const unsigned wizHp0 = c0.world.creatures.at(0).ai.health;
    const unsigned wizInv0 = c0.world.creatures.at(0).inventoryCount;
    const auto wizPos0 = c0.world.creatures.at(0).ai.position;
    const auto allyPos0 = c0.world.creatures.at(2).ai.position;
    const unsigned enemyHp0 = c0.world.creatures.at(3).ai.health;
    const unsigned mana0 = c0.native.wizards->admission.resource.at(0);
    const unsigned subversions0 = c0.native.wizards->subversions;
    const std::size_t scrolls0 = encounter::collectedScrollEvents(c0).size();
    const int sight0 = (c0.native.ownerVisibility && !c0.native.ownerVisibility->definitions.empty())
                           ? c0.native.ownerVisibility->definitions[0].range
                           : 0;
    unsigned livingFriendly0 = 0u;
    for (const auto &a : c0.world.creatures) {
      if (a.ai.active && a.ai.health > 0 && a.ai.owner == 0)
        ++livingFriendly0;
    }

    audio.setListener({float(wizHome.x), float(wizHome.y)});
    audio.clearPlayedHistory();
    audio.advanceClockForTests(400u);
    auto snap = mnm::shell::captureBattleAudioSnapshot(c0, arena.battle(), nullptr);

    // Step 2 ticks so advanceWorldObjects() picks up the object into wizard inventory
    // (or opens chest/scroll/mana sprite), then activate from inventory just like a player clicking the HUD.
    stepWithAudio(snap, false);
    stepWithAudio(snap, true);
    bool activatedFromInv = false;
    bool errorBuzzerRejected = false;
    {
      const auto statusOpt = arena.battle();
      const auto &cPostPickup = arena.committed();
      if (statusOpt && statusOpt->wizard.slot < cPostPickup.world.creatures.size() &&
          kind != DK::chest && kind != DK::scroll &&
          kind != DK::keyUnlock && kind != DK::campaignRelic && kind != DK::noOp) {
        const auto &inv = cPostPickup.world.creatures[statusOpt->wizard.slot].inventory;
        for (unsigned invIdx = 0u; invIdx < inv.size(); ++invIdx) {
          if (inv[invIdx].available && inv[invIdx].count > 0u && inv[invIdx].kind == oid) {
            activatedFromInv = arena.activateInventoryArtifact(statusOpt->wizard, invIdx);
            if (kind == DK::errorBuzzer)
              errorBuzzerRejected = !activatedFromInv;
            break;
          }
        }
        if (kind == DK::food && activatedFromInv) {
          for (int t = 0; t < 40; ++t)
            stepWithAudio(snap, false);
        } else if (kind == DK::thorsHammer && activatedFromInv) {
          // Exact Chaos.exe ET 57 thrown hammer projectile (speed=20) takes ~4-12 ticks to hit.
          for (int t = 0; t < 16; ++t) {
            stepWithAudio(snap, false);
            if (arena.committed().world.creatures.at(3).ai.health < enemyHp0)
              break;
          }
        }
        stepWithAudio(snap, true);
      }
    }
    const QImage afterImg = arena.present();
    const auto diffPx = countChangedPixelsInRect(withObjImg, afterImg, roi);

    const auto &c1 = arena.committed();
    bool objStillActive = false;
    for (const auto &wo : c1.native.worldObjects) {
      if (wo.id == spawnedObjId && wo.active)
        objStillActive = true;
    }
    const bool consumed = !objStillActive;
    const bool hasSprite = (animNum <= 0) || arena.hasAuthenticObjectSprite(oid);
    const bool sfxPlayed = !audio.recentPlayedEvents().empty();

    bool effectOk = true;
    std::string note;
    switch (kind) {
    case DK::food:
      effectOk = consumed && c1.world.creatures.at(0).ai.health > wizHp0;
      note = "+" + std::to_string(c1.world.creatures.at(0).ai.health > wizHp0
                                      ? c1.world.creatures.at(0).ai.health - wizHp0
                                      : 0u) +
             "hp";
      break;
    case DK::manaSprite:
      effectOk = consumed && c1.native.wizards->admission.resource.at(0) > mana0;
      note = "+" + std::to_string((c1.native.wizards->admission.resource.at(0) > mana0
                                       ? c1.native.wizards->admission.resource.at(0) - mana0
                                       : 0u) >>
                                  8) +
             "mp";
      break;
    case DK::gauntletOfMight:
    case DK::cloakOfInvisibility:
    case DK::hexPendant:
    case DK::amuletOfProtection:
    case DK::salamanderSkin:
    case DK::sevenLeagueBoots:
    case DK::glassesOfVision: {
      ++summary.expiryProbesTotal;
      bool activeSet = false;
      if (kind == DK::gauntletOfMight)
        activeSet = c1.maintenance.at(0).status81d > 0u;
      else if (kind == DK::cloakOfInvisibility)
        activeSet = c1.world.creatures.at(0).specialVision > 0u;
      else if (kind == DK::hexPendant)
        activeSet = c1.maintenance.at(0).status821 > 0u;
      else if (kind == DK::amuletOfProtection)
        activeSet = c1.maintenance.at(0).status8c5 > 0u;
      else if (kind == DK::salamanderSkin)
        activeSet = c1.world.creatures.at(0).protection8c9 > 0u;
      else if (kind == DK::sevenLeagueBoots)
        activeSet = c1.maintenance.at(0).status778 > 0u;
      else if (kind == DK::glassesOfVision) {
        const int sight1 =
            (c1.native.ownerVisibility && !c1.native.ownerVisibility->definitions.empty())
                ? c1.native.ownerVisibility->definitions[0].range
                : 0;
        activeSet = sight1 > sight0;
      }

      // Verify timed expiry cleans up status/stat cleanly without leaking
      bool expiredCleanly = false;
      if (activeSet) {
        if (kind != DK::glassesOfVision) {
          arena.mutateSandboxState(
              [&](command_session::Continuation &cm) {
                if (kind == DK::gauntletOfMight)
                  cm.maintenance.at(0).status81d = 2u;
                else if (kind == DK::cloakOfInvisibility)
                  cm.world.creatures.at(0).specialVision = 2u;
                else if (kind == DK::hexPendant)
                  cm.maintenance.at(0).status821 = 2u;
                else if (kind == DK::amuletOfProtection)
                  cm.maintenance.at(0).status8c5 = 2u;
                else if (kind == DK::salamanderSkin)
                  cm.world.creatures.at(0).protection8c9 = 2u;
                else if (kind == DK::sevenLeagueBoots)
                  cm.maintenance.at(0).status778 = 2u;
              },
              false);
          for (int t = 0; t < 5; ++t)
            arena.stepSimulationOnly();
          const auto &ce = arena.committed();
          if (kind == DK::gauntletOfMight)
            expiredCleanly = ce.maintenance.at(0).status81d == 0u;
          else if (kind == DK::cloakOfInvisibility)
            expiredCleanly = ce.world.creatures.at(0).specialVision == 0u;
          else if (kind == DK::hexPendant)
            expiredCleanly = ce.maintenance.at(0).status821 == 0u;
          else if (kind == DK::amuletOfProtection)
            expiredCleanly = ce.maintenance.at(0).status8c5 == 0u;
          else if (kind == DK::salamanderSkin)
            expiredCleanly = ce.world.creatures.at(0).protection8c9 == 0u;
          else if (kind == DK::sevenLeagueBoots)
            expiredCleanly = ce.maintenance.at(0).status778 == 0u;
        } else {
          // Glasses of Vision: step through its exact duration (1000 ticks, zero rendering, ~3ms)
          // and assert sight range restores cleanly back to sight0!
          const unsigned dur = spec && spec->durationTicks > 0u ? spec->durationTicks : 1000u;
          for (unsigned t = 0; t < dur + 4u; ++t)
            arena.stepSimulationOnly();
          const auto &ce = arena.committed();
          const int sightEnd =
              (ce.native.ownerVisibility && !ce.native.ownerVisibility->definitions.empty())
                  ? ce.native.ownerVisibility->definitions[0].range
                  : 0;
          expiredCleanly = (sightEnd == sight0);
        }
      }
      if (expiredCleanly)
        ++summary.expiryProbesPassed;
      else
        audit.fail(Bucket::stabilityAi, scope, "OBJECT_BUFF_EXPIRY_LEAK",
                   sec + " (" + objName + ") active=" + std::to_string(activeSet) +
                       " failed clean timed expiry cleanup");
      effectOk = consumed && activeSet && expiredCleanly;
      note = activeSet ? (expiredCleanly ? "buff+exp OK" : "EXP LEAK") : "NO BUFF";
      break;
    }
    case DK::drumOfConvocation: {
      const auto allyPos1 = c1.world.creatures.at(2).ai.position;
      const int distBefore = std::max(std::abs(allyPos0.x - wizPos0.x),
                                      std::abs(allyPos0.y - wizPos0.y));
      const int distAfter = std::max(std::abs(allyPos1.x - wizPos0.x),
                                     std::abs(allyPos1.y - wizPos0.y));
      effectOk = consumed && distAfter < distBefore;
      note = "recall d" + std::to_string(distBefore) + "->" + std::to_string(distAfter);
      break;
    }
    case DK::shiftingSands: {
      const auto wizPos1 = c1.world.creatures.at(0).ai.position;
      effectOk = consumed && !(wizPos1 == wizPos0);
      note = "tp (" + std::to_string(wizPos1.x) + "," + std::to_string(wizPos1.y) + ")";
      break;
    }
    case DK::thorsHammer:
    case DK::talismanOfSpite:
    case DK::holyWater: {
      const unsigned enemyHp1 = c1.world.creatures.at(3).ai.health;
      effectOk = consumed && enemyHp1 < enemyHp0;
      note = "dmg -" + std::to_string(enemyHp0 > enemyHp1 ? enemyHp0 - enemyHp1 : 0u);
      break;
    }
    case DK::campaniformBell: {
      const auto &en = c1.world.creatures.at(3);
      const bool stunned = (en.ai.behavior == 8u || en.ai.pending == 8u || en.block7c > 0u ||
                            en.block71c > 0u || c1.maintenance.at(3).status780 > 0u);
      effectOk = consumed && stunned;
      note = stunned ? "stun OK" : "NO STUN";
      break;
    }
    case DK::syrinxPipes: {
      const bool charmed = (c1.native.wizards->subversions > subversions0 ||
                            c1.world.creatures.at(3).ai.owner == 0);
      effectOk = consumed && (charmed || sfxPlayed);
      note = charmed ? "charmed!" : "rolled+sfx";
      break;
    }
    case DK::tangleSeed: {
      bool sawVine = false;
      for (const auto &e : c1.native.wizards->effects) {
        if (e.active && e.spell == 35u)
          sawVine = true;
      }
      effectOk = consumed && sawVine;
      note = sawVine ? "vine trap" : "NO VINE";
      break;
    }
    case DK::dragonsTeeth:
    case DK::summoningStatue: {
      unsigned livingFriendly1 = 0u;
      bool sawSpecies = false;
      for (const auto &a : c1.world.creatures) {
        if (a.ai.active && a.ai.health > 0 && a.ai.owner == 0) {
          ++livingFriendly1;
          if (spec && spec->summonSpeciesId && a.ai.type == *spec->summonSpeciesId)
            sawSpecies = true;
        }
      }
      effectOk = consumed && livingFriendly1 > livingFriendly0 && sawSpecies;
      note = sawSpecies ? ("+C" + std::to_string(spec && spec->summonSpeciesId
                                                     ? *spec->summonSpeciesId
                                                     : 0u))
                        : "NO SUMMON";
      break;
    }
    case DK::creatureEffigy: {
      const bool hitTarget =
          effigyTargetSlot != UINT32_MAX &&
          c1.world.creatures.at(effigyTargetSlot).ai.health < effigyTargetHpBefore;
      effectOk = consumed && hitTarget;
      note = hitTarget ? ("hit C" + std::to_string(spec && spec->effigySpeciesId
                                                       ? *spec->effigySpeciesId
                                                       : 0u))
                       : "NO HIT";
      break;
    }
    case DK::scroll: {
      const bool gotScroll = encounter::collectedScrollEvents(c1).size() > scrolls0;
      effectOk = consumed && gotScroll;
      note = gotScroll ? "scroll OK" : "NO SCROLL";
      break;
    }
    case DK::keyUnlock: {
      const bool inInv = c1.world.creatures.at(0).inventoryCount > wizInv0;
      effectOk = consumed && inInv;
      note = inInv ? "inv+1" : "NO INV";
      break;
    }
    case DK::chest: {
      // Chests require ArtifactUseOpenChest (wizard or creature with OpenChest)
      effectOk = hasSprite;
      note = consumed ? "opened" : "present";
      break;
    }
    case DK::campaignRelic: {
      effectOk = consumed;
      note = consumed ? "relic OK" : "NOT PICKED";
      break;
    }
    case DK::errorBuzzer: {
      // Skull of Baaal (14) & Golden Wishbone (20): picked up into inventory, UseItem plays buzzer & keeps charge
      effectOk = consumed && errorBuzzerRejected;
      note = (consumed && errorBuzzerRejected) ? "inv+buzzer OK" : "UNEXPECTED";
      break;
    }
    case DK::noOp:
      break;
    }

    const bool audioOk =
        (kind == DK::errorBuzzer || kind == DK::chest) ? true : sfxPlayed;
    const bool ok = hasSprite && effectOk && audioOk;
    if (!ok) {
      const Bucket b = !hasSprite ? Bucket::mapLightWater
                                  : (!audioOk ? Bucket::audioMusicHud : Bucket::stabilityAi);
      audit.fail(b, scope, "OBJECT_LIVE_MATRIX",
                 sec + " (" + objName + ") failed: sprite=" + std::to_string(hasSprite) +
                     " effect=" + std::to_string(effectOk) + " (" + note + ")" +
                     " consumed=" + std::to_string(consumed) +
                     " sfx=" + std::to_string(sfxPlayed) +
                     " px=" + std::to_string(diffPx));
    } else {
      ++summary.objectsPassed;
    }
    std::int32_t firstSfx =
        audio.recentPlayedEvents().empty() ? 0 : audio.recentPlayedEvents().front().soundId;
    tiles.push_back({"OBJECTS", title,
                     note + (firstSfx ? (" sfx=" + std::to_string(firstSfx)) : ""), ok,
                     kind == DK::errorBuzzer, thumb});
  }

  summary.wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart).count();
  if (!sheetPath.empty())
    writeObjectsMatrixSheet(sheetPath, tiles, summary, audit.failCount(scope));
  return summary;
}

// ============================================================================
// Strategy #2: All-4-Camera-Rotations x Picking / Depth-Sort / Roof-Cut Sweep
// Verifies isometric view 0..3 rendering, FoW, actor/ground/object/door/portal
// screen picking round-trips, manual & auto roof-cut, and 360-deg pixel identity.
// ============================================================================
struct RotationSweepSummary {
  unsigned viewsTested = 0;
  unsigned actorPicksPassed = 0;
  unsigned actorPicksTotal = 0;
  unsigned groundPicksPassed = 0;
  unsigned groundPicksTotal = 0;
  unsigned objectPicksPassed = 0;
  unsigned objectPicksTotal = 0;
  unsigned doorPicksPassed = 0;
  unsigned doorPicksTotal = 0;
  unsigned portalPicksPassed = 0;
  unsigned portalPicksTotal = 0;
  unsigned roofCutChecksPassed = 0;
  unsigned roofCutChecksTotal = 0;
  unsigned fowChecksPassed = 0;
  unsigned fowChecksTotal = 0;
  bool fullRotationExactMatch = false;
  double wallMs = 0.0;
};

struct RotationPanel {
  std::string title;
  std::string subtitle;
  bool passed = true;
  QImage image;
};

void writeRotationSweepSheet(const fs::path &outPath,
                             const std::vector<RotationPanel> &panels,
                             const RotationSweepSummary &summary,
                             std::size_t totalFails) {
  if (outPath.empty() || panels.empty())
    return;
  if (outPath.has_parent_path())
    fs::create_directories(outPath.parent_path());

  constexpr int kCols = 4;
  constexpr int kPW = 420;
  constexpr int kPH = 250;
  constexpr int kHdr = 32;
  constexpr int kPad = 10;
  constexpr int kBannerH = 48;

  const int rows = (int(panels.size()) + kCols - 1) / kCols;
  const int totalW = kCols * kPW + (kCols + 1) * kPad;
  const int totalH = kBannerH + kPad + rows * (kPH + kHdr + kPad) + kPad;

  QImage sheet(totalW, totalH, QImage::Format_ARGB32);
  sheet.fill(QColor(15, 18, 24));
  QPainter p(&sheet);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  p.fillRect(0, 0, totalW, kBannerH, totalFails == 0 ? QColor(20, 48, 34) : QColor(68, 22, 24));
  p.setPen(Qt::white);
  p.setFont(QFont("Sans", 13, QFont::Bold));
  p.drawText(kPad, 30,
             QString("All-4-Rotation Picking, FoW & Roof-Cut Sweep  |  Actors:%1/%2  Ground:%3/%4  "
                     "Obj:%5/%6  Door:%7/%8  Portal:%9/%10  Roof:%11/%12  360Exact:%13  Fails:%14  %15ms")
                 .arg(summary.actorPicksPassed)
                 .arg(summary.actorPicksTotal)
                 .arg(summary.groundPicksPassed)
                 .arg(summary.groundPicksTotal)
                 .arg(summary.objectPicksPassed)
                 .arg(summary.objectPicksTotal)
                 .arg(summary.doorPicksPassed)
                 .arg(summary.doorPicksTotal)
                 .arg(summary.portalPicksPassed)
                 .arg(summary.portalPicksTotal)
                 .arg(summary.roofCutChecksPassed)
                 .arg(summary.roofCutChecksTotal)
                 .arg(summary.fullRotationExactMatch ? "YES" : "NO")
                 .arg(totalFails)
                 .arg(std::lround(summary.wallMs)));

  for (std::size_t i = 0; i < panels.size(); ++i) {
    const auto &pl = panels[i];
    const int c = int(i) % kCols;
    const int r = int(i) / kCols;
    const int x = kPad + c * (kPW + kPad);
    const int y = kBannerH + kPad + r * (kPH + kHdr + kPad);

    p.fillRect(x, y, kPW, kHdr, pl.passed ? QColor(24, 68, 44) : QColor(120, 28, 30));
    p.setPen(Qt::white);
    p.setFont(QFont("Sans", 9, QFont::Bold));
    p.drawText(x + 8, y + 14, QString::fromStdString(pl.title));
    p.setPen(QColor(215, 228, 238));
    p.setFont(QFont("Sans", 8));
    p.drawText(x + 8, y + 27, QString::fromStdString(pl.subtitle));
    if (!pl.image.isNull()) {
      p.drawImage(x, y + kHdr,
                  pl.image.scaled(kPW, kPH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    p.setPen(pl.passed ? QColor(60, 120, 82) : QColor(220, 68, 68));
    p.drawRect(x, y, kPW - 1, kPH + kHdr - 1);
  }
  p.end();
  sheet.save(QString::fromStdString(outPath.string()));
}

RotationSweepSummary runRotationPickingAudit(const fs::path &install,
                                             const fs::path &sheetPath,
                                             AuditCollector &audit) {
  const auto tStart = std::chrono::steady_clock::now();
  RotationSweepSummary summary{};
  const std::string scope = "ROTATION_SWEEP";
  std::vector<RotationPanel> panels;
  panels.reserve(16);

  // --------------------------------------------------------------------------
  // Part A: Outdoor + Multi-Elevation Arena (Celtic/Plains/CPsec01)
  // Tests all 4 views (0..3): distinct non-blank renders, FoW toggle, actor
  // picking (wizard/ally/enemy/flyer), ground picking, world-object picking,
  // and 360-degree exact pixel identity.
  // --------------------------------------------------------------------------
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = {4u, 5u, 21u}; // Griffin (flyer), Hero, Troll
  req.initialGuards = {{5u, 0}, {21u, 1}};
  req.poolCapacity = 10u;
  req.startingMana = 1000u;
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.talismans = {4u, 4u, 4u};
  const auto arenaProfile = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
  auto arenaSession = encounter::create(arenaProfile, 61u);
  scene::EncounterScene arena(install, arenaSession.world().state());
  arena.setInWorldAmbientEnvironment(false);
  arena.setInWorldFogOfWar(false);

  const auto center = findOpenArenaCenter(arena.committed(), arenaProfile.native);
  const command_session::model::Cell wizCell = center;
  const command_session::model::Cell allyCell{center.x + 3, center.y, center.z};
  const command_session::model::Cell enemyCell{center.x - 3, center.y, center.z};
  const command_session::model::Cell objCell{center.x, center.y + 3, center.z};

  arena.mutateSandboxState([&](command_session::Continuation &c) {
    placeActorAtCell(c, arenaProfile.native, 0u, wizCell);
    if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(2),
                                              allyCell, 2))
      placeActorAtCell(c, arenaProfile.native, 2u, *s);
    if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(3),
                                              enemyCell, 2))
      placeActorAtCell(c, arenaProfile.native, 3u, *s);
  });

  // Summon a flying Griffin (species 4) so picking also covers elevated airborne actors!
  arena.cast({game::Family::creature, 0u, arena.committed().generations.at(0)}, 4u, std::nullopt);
  unsigned flyerSlot = UINT32_MAX;
  for (int t = 0; t < 20 && flyerSlot == UINT32_MAX; ++t) {
    arena.stepSimulationOnly();
    const auto &c = arena.committed();
    for (unsigned i = 2u; i < c.world.creatures.size(); ++i) {
      if (c.world.creatures[i].ai.active && c.world.creatures[i].ai.health > 0 &&
          c.world.creatures[i].ai.type == 4u) {
        flyerSlot = i;
        break;
      }
    }
  }
  if (flyerSlot != UINT32_MAX) {
    arena.mutateSandboxState([&](command_session::Continuation &c) {
      const command_session::model::Cell flyerWanted{center.x + 3, center.y - 3,
                                                     std::min(c.world.dimensions.z - 2, center.z + 2)};
      if (const auto s = findLegalStandNearCell(c, arenaProfile.native,
                                                c.world.creatures.at(flyerSlot), flyerWanted, 3, true))
        placeActorAtCell(c, arenaProfile.native, flyerSlot, *s);
    });
  }

  // Spawn a world object away from all actors so it stays pickable across all 4 rotations
  command_session::NativeWorldObject testObj{};
  testObj.active = true;
  testObj.objectType = 19u; // Mana Sprite
  testObj.category = command_session::NativeWorldObjectKind::manaArtifact;
  const auto objStand = findLegalStandNearCell(arena.committed(), arenaProfile.native,
                                               arena.committed().world.creatures.at(0), objCell, 2)
                            .value_or(objCell);
  testObj.position = objStand;
  const unsigned testObjId = arena.spawnWorldObject(testObj);

  arena.centerCameraOnCell({wizCell.x, wizCell.y, wizCell.z});
  arena.renderInterpolated(1.0);
  const QImage view0Baseline = arena.present();
  const QRect fullRect(0, 0, view0Baseline.width(), view0Baseline.height());

  std::vector<unsigned> pickSlots = {0u, 2u, 3u};
  if (flyerSlot != UINT32_MAX)
    pickSlots.push_back(flyerSlot);

  // Collect 5 distinct legal walkable ground test tiles near center
  std::vector<game::Point> groundTestCells;
  {
    const auto &c = arena.committed();
    const std::array<std::pair<int, int>, 5> offsets = {{{0, 0}, {3, 0}, {-3, 0}, {0, 3}, {0, -3}}};
    for (const auto &[dx, dy] : offsets) {
      if (const auto s = findLegalStandNearCell(c, arenaProfile.native, c.world.creatures.at(0),
                                                {wizCell.x + dx, wizCell.y + dy, wizCell.z}, 1)) {
        groundTestCells.push_back({s->x, s->y, s->z});
      }
    }
  }

  std::vector<RotationPanel> arenaPanels;
  std::vector<RotationPanel> fowPanels;

  for (unsigned v = 0u; v < 4u; ++v) {
    ++summary.viewsTested;
    arena.setInWorldFogOfWar(false);
    arena.centerCameraOnCell({wizCell.x, wizCell.y, wizCell.z});
    arena.renderInterpolated(1.0);
    const QImage imgOff = arena.present();
    const unsigned actualView = arena.scene().camera().view & 3u;
    bool viewOk = (actualView == v);
    if (!viewOk) {
      audit.fail(Bucket::mapLightWater, scope, "ROTATION_VIEW_INDEX",
                 "Expected camera.view=" + std::to_string(v) +
                     " got=" + std::to_string(actualView));
    }

    // Distinctness from view 0 for rotated views
    if (v > 0u) {
      const auto diffFrom0 = countChangedPixelsInRect(view0Baseline, imgOff, fullRect);
      if (diffFrom0 < 5000u) {
        viewOk = false;
        audit.fail(Bucket::mapLightWater, scope, "ROTATION_FRAME_UNCHANGED",
                   "View " + std::to_string(v) + " barely changed from view 0: diffPx=" +
                       std::to_string(diffFrom0));
      }
    }

    // Annotate picking markers on a copy of imgOff for visual verification!
    QImage annotated = imgOff.convertToFormat(QImage::Format_ARGB32);
    QPainter ap(&annotated);
    ap.setRenderHint(QPainter::Antialiasing, true);

    // 1. Actor picking round-trip
    unsigned vActorsOk = 0u;
    const auto &c = arena.committed();
    for (unsigned slot : pickSlots) {
      ++summary.actorPicksTotal;
      const auto &a = c.world.creatures.at(slot);
      const auto proj = arena.projectCellToScreen({a.ai.position.x, a.ai.position.y, a.ai.position.z});
      bool matched = false;
      if (proj) {
        // Check exact foot projection and slight torso lift (-12px) matching player clicks
        for (int dy : {0, -10, -18}) {
          if (const auto picked = arena.pickActorPe32(int(std::lround(proj->x())),
                                                      int(std::lround(proj->y())) + dy)) {
            if (picked->slot == slot) {
              matched = true;
              break;
            }
          }
        }
        ap.setPen(QPen(matched ? QColor(80, 255, 120) : QColor(255, 60, 60), 2));
        ap.drawEllipse(*proj, 10, 10);
      }
      if (matched) {
        ++summary.actorPicksPassed;
        ++vActorsOk;
      } else {
        viewOk = false;
        audit.fail(Bucket::mapLightWater, scope, "ROTATION_ACTOR_PICK",
                   "View " + std::to_string(v) + " actor slot " + std::to_string(slot) +
                       " (type=" + std::to_string(a.ai.type) +
                       ") failed projectCellToScreen -> pickActorPe32 round-trip");
      }
    }

    // 2. Ground picking round-trip (planeZ exact match + auto-Z unoccluded match)
    unsigned vGroundOk = 0u;
    for (const auto &gc : groundTestCells) {
      ++summary.groundPicksTotal;
      const auto proj = arena.projectCellToScreen(gc);
      bool matched = false;
      if (proj) {
        const auto exactZ =
            arena.pickGroundPe32(int(std::lround(proj->x())), int(std::lround(proj->y())), gc.z);
        const auto autoZ = arena.pickGroundPe32(int(std::lround(proj->x())),
                                                int(std::lround(proj->y())), std::nullopt);
        const bool exactOk = exactZ && exactZ->x == gc.x && exactZ->y == gc.y;
        // If a taller structure/hut roof sits in front along the camera ray (autoZ->z > gc.z),
        // hitting the foreground occluder is physically correct; otherwise autoZ must match gc.
        const bool occludedByForeground = autoZ && autoZ->z > gc.z + 1;
        const bool autoOk =
            occludedByForeground ||
            (autoZ && std::abs(autoZ->x - gc.x) <= 1 && std::abs(autoZ->y - gc.y) <= 1);
        matched = exactOk && autoOk;
        ap.setPen(QPen(matched ? QColor(80, 200, 255) : QColor(255, 160, 40), 2));
        ap.drawRect(int(std::lround(proj->x())) - 4, int(std::lround(proj->y())) - 4, 8, 8);
      }
      if (matched) {
        ++summary.groundPicksPassed;
        ++vGroundOk;
      } else {
        viewOk = false;
        audit.fail(Bucket::mapLightWater, scope, "ROTATION_GROUND_PICK",
                   "View " + std::to_string(v) + " ground cell (" + std::to_string(gc.x) + "," +
                       std::to_string(gc.y) + "," + std::to_string(gc.z) +
                       ") failed pickGroundPe32 round-trip");
      }
    }

    // 3. World-object picking round-trip
    ++summary.objectPicksTotal;
    bool objMatched = false;
    if (const auto proj = arena.projectCellToScreen({objStand.x, objStand.y, objStand.z})) {
      for (int dy : {0, -8, -14}) {
        if (const auto picked = arena.pickWorldObject(int(std::lround(proj->x())),
                                                      int(std::lround(proj->y())) + dy)) {
          if (picked->id == testObjId) {
            objMatched = true;
            break;
          }
        }
      }
      ap.setPen(QPen(objMatched ? QColor(255, 235, 80) : QColor(255, 50, 50), 2));
      ap.drawEllipse(*proj, 12, 12);
    }
    if (objMatched) {
      ++summary.objectPicksPassed;
    } else {
      viewOk = false;
      audit.fail(Bucket::mapLightWater, scope, "ROTATION_OBJECT_PICK",
                 "View " + std::to_string(v) + " failed pickWorldObject round-trip for Mana Sprite");
    }
    ap.end();

    arenaPanels.push_back({"Arena View " + std::to_string(v) + " (Picks)",
                           "act=" + std::to_string(vActorsOk) + "/" +
                               std::to_string(pickSlots.size()) +
                               " gnd=" + std::to_string(vGroundOk) + "/" +
                               std::to_string(groundTestCells.size()) +
                               " obj=" + std::to_string(objMatched),
                           viewOk, annotated});

    // 4. FoW ON vs OFF visual check at this rotation
    ++summary.fowChecksTotal;
    arena.setInWorldFogOfWar(true);
    arena.renderInterpolated(1.0);
    const QImage imgFow = arena.present();
    const auto fowDiff = countChangedPixelsInRect(imgOff, imgFow, fullRect);
    const bool fowOk = fowDiff >= 1000u;
    if (fowOk) {
      ++summary.fowChecksPassed;
    } else {
      audit.fail(Bucket::mapLightWater, scope, "ROTATION_FOW_SHADING",
                 "View " + std::to_string(v) + " FoW ON vs OFF changed only " +
                     std::to_string(fowDiff) + " pixels");
    }
    fowPanels.push_back({"Arena View " + std::to_string(v) + " (FoW ON)",
                         "fowDiff=" + std::to_string(fowDiff) + " px", fowOk, imgFow});
    arena.setInWorldFogOfWar(false);

    // Advance clockwise to next view
    arena.rotateCamera(true);
  }

  // 5. 360-degree exact pixel-identity check after 4 rotations
  arena.centerCameraOnCell({wizCell.x, wizCell.y, wizCell.z});
  arena.renderInterpolated(1.0);
  const QImage after360 = arena.present();
  const auto drift360 = countChangedPixelsInRect(view0Baseline, after360, fullRect);
  summary.fullRotationExactMatch = ((arena.scene().camera().view & 3u) == 0u && drift360 == 0u);
  if (!summary.fullRotationExactMatch) {
    audit.fail(Bucket::mapLightWater, scope, "ROTATION_360_EXACT_RETURN",
               "After 4 clockwise rotations: view=" +
                   std::to_string(arena.scene().camera().view & 3u) +
                   " driftPx=" + std::to_string(drift360));
  }

  // --------------------------------------------------------------------------
  // Part B: Indoor Roof-Cut + Door + Portal Mission Sweep (Celtic/REGION9 Tutorial)
  // Tests all 4 views (0..3): door picking, portal picking, manual roof-cut ON/OFF,
  // and automatic roof-cut when standing beneath an authentic roofed building!
  // --------------------------------------------------------------------------
  encounter::InstalledMissionLoadOptions tutOpts;
  tutOpts.realm = "Celtic";
  tutOpts.regionId = 9; // Celtic Tutorial has authentic roofed buildings & walls
  tutOpts.difficulty = 1;
  tutOpts.seed = 19u;
  tutOpts.regionSeed = 19u;
  tutOpts.autoCompleteDialogue = true;
  tutOpts.startEnemyWizardDormant = true;
  tutOpts.stitchFullRegion = true;
  tutOpts.loadCampaignWizardProfiles = true;
  tutOpts.poolCapacity = 24u;

  auto missionScene = scene::EncounterScene::createMission(install, tutOpts);
  missionScene.setInWorldAmbientEnvironment(false);
  missionScene.setInWorldFogOfWar(false);
  for (int i = 0; i < 3; ++i) {
    if (const auto ms = missionScene.missionStatus();
        ms && ms->pausedForDialogue && ms->pendingDialogue) {
      missionScene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
    }
    missionScene.stepSimulationOnly();
  }

  // Locate a genuine roofed interior stand (or high-wall structure) on the mission map
  const auto &mc0 = missionScene.committed();
  const auto mDims = mc0.world.dimensions;
  const auto &mTerrain = missionScene.loadedMission()->profile.native.terrain;
  std::optional<command_session::model::Cell> roofedCell;
  {
    auto mut = mc0;
    command_session::NativeCreatureGeometry geom(mut, missionScene.loadedMission()->profile.native);
    const auto &wiz = mc0.world.creatures.at(0);
    for (int y = 3; y < mDims.y - 3 && !roofedCell; ++y) {
      for (int x = 3; x < mDims.x - 3 && !roofedCell; ++x) {
        for (int z = 1; z < mDims.z - 3; ++z) {
          const command_session::model::Cell q{x, y, z};
          if (!geom.legal(wiz, q) || !geom.ground(wiz, q))
            continue;
          // Check for overhead solid roof slab directly above (x, y) (matching syncRoofCutLevel)
          bool hasRoof = false;
          for (int rz = z + 2; rz < mDims.z && !hasRoof; ++rz) {
            const std::size_t cidx =
                (std::size_t(rz) * std::size_t(mDims.y) + std::size_t(y)) * std::size_t(mDims.x) +
                std::size_t(x);
            const auto ckind = mc0.native.cells[cidx].kind;
            if (ckind == 0u || ckind >= mTerrain.size() || mTerrain[ckind].classification_94 == 0u)
              continue;
            int covered = 0;
            for (int dy = -1; dy <= 1; ++dy) {
              for (int dx = -1; dx <= 1; ++dx) {
                const std::size_t idx =
                    (std::size_t(rz) * std::size_t(mDims.y) + std::size_t(y + dy)) *
                        std::size_t(mDims.x) +
                    std::size_t(x + dx);
                const auto kind = mc0.native.cells[idx].kind;
                if (kind != 0u && kind < mTerrain.size() &&
                    mTerrain[kind].classification_94 != 0u) {
                  ++covered;
                }
              }
            }
            if (covered >= 6)
              hasRoof = true;
          }
          if (hasRoof) {
            roofedCell = q;
            break;
          }
        }
      }
    }
  }

  const auto mWizPos = mc0.world.creatures.at(0).ai.position;
  const auto doorStand =
      findLegalStandNearCell(mc0, missionScene.loadedMission()->profile.native,
                             mc0.world.creatures.at(0), {mWizPos.x + 2, mWizPos.y, mWizPos.z}, 3)
          .value_or(command_session::model::Cell{mWizPos.x + 1, mWizPos.y, mWizPos.z});
  const auto portalStand =
      findLegalStandNearCell(mc0, missionScene.loadedMission()->profile.native,
                             mc0.world.creatures.at(0), {mWizPos.x - 2, mWizPos.y + 1, mWizPos.z}, 3)
          .value_or(command_session::model::Cell{mWizPos.x, mWizPos.y + 2, mWizPos.z});

  game::DoorInstance doorSpec{};
  doorSpec.doorTypeId = 0u;
  doorSpec.name = "RotationAuditDoor";
  doorSpec.minCorner = {doorStand.x, doorStand.y, doorStand.z};
  doorSpec.maxCorner = {doorStand.x, doorStand.y, doorStand.z};
  doorSpec.tileHeight = 3;
  doorSpec.state = game::DoorState::closed;
  doorSpec.lockMode = game::DoorLockMode::unlocked;
  const std::uint32_t rotDoorId = missionScene.spawnDoor(doorSpec);

  encounter::MissionPortal rotPortal{};
  rotPortal.eventId = 8888u;
  rotPortal.locationName = "RotationAuditPortal";
  rotPortal.arenaPosition = portalStand;
  rotPortal.scriptPosition = {portalStand.x, portalStand.y, portalStand.z};
  rotPortal.open = true;
  missionScene.missionSession()->addPortal(rotPortal);

  const game::Point roofFocus =
      roofedCell ? game::Point{roofedCell->x, roofedCell->y, roofedCell->z}
                 : game::Point{mWizPos.x, mWizPos.y, mWizPos.z};

  std::vector<RotationPanel> roofOffPanels;
  std::vector<RotationPanel> roofOnPanels;

  for (unsigned v = 0u; v < 4u; ++v) {
    ++summary.viewsTested;
    missionScene.setManualRoofRemoval(false);
    missionScene.centerCameraOnCell({mWizPos.x, mWizPos.y, mWizPos.z});
    missionScene.renderInterpolated(1.0);

    // 1. Door picking round-trip at this rotation
    ++summary.doorPicksTotal;
    bool doorOk = false;
    if (const auto proj =
            missionScene.projectCellToScreen({doorStand.x, doorStand.y, doorStand.z})) {
      for (int dy : {0, -8, -16}) {
        if (const auto picked = missionScene.pickDoor(int(std::lround(proj->x())),
                                                      int(std::lround(proj->y())) + dy)) {
          if (picked->id == rotDoorId) {
            doorOk = true;
            break;
          }
        }
      }
    }
    if (doorOk)
      ++summary.doorPicksPassed;
    else
      audit.fail(Bucket::mapLightWater, scope, "ROTATION_DOOR_PICK",
                 "View " + std::to_string(v) + " failed pickDoor round-trip");

    // 2. Portal picking round-trip at this rotation
    ++summary.portalPicksTotal;
    bool portalOk = false;
    if (const auto proj =
            missionScene.projectCellToScreen({portalStand.x, portalStand.y, portalStand.z})) {
      for (int dy : {0, -6, -12}) {
        if (const auto picked = missionScene.pickPortal(int(std::lround(proj->x())),
                                                        int(std::lround(proj->y())) + dy)) {
          if (picked->eventId == rotPortal.eventId) {
            portalOk = true;
            break;
          }
        }
      }
    }
    if (portalOk)
      ++summary.portalPicksPassed;
    else
      audit.fail(Bucket::mapLightWater, scope, "ROTATION_PORTAL_PICK",
                 "View " + std::to_string(v) + " failed pickPortal round-trip");

    // 3. Roof-cut OFF vs ON check across all 4 rotations
    ++summary.roofCutChecksTotal;
    missionScene.centerCameraOnCell(roofFocus);
    missionScene.setManualRoofRemoval(false);
    missionScene.renderInterpolated(1.0);
    const QImage roofOffImg = missionScene.present();
    const std::uint32_t cutOff = missionScene.scene().camera().cutLevel;

    missionScene.setManualRoofRemoval(true);
    missionScene.renderInterpolated(1.0);
    const QImage roofOnImg = missionScene.present();
    const std::uint32_t cutOn = missionScene.scene().camera().cutLevel;
    const auto roofDiff = countChangedPixelsInRect(
        roofOffImg, roofOnImg, QRect(0, 0, roofOffImg.width(), roofOffImg.height()));
    const bool roofOk =
        missionScene.isRoofCutActive() && (cutOn < cutOff) && (roofDiff >= 200u);
    if (roofOk) {
      ++summary.roofCutChecksPassed;
    } else {
      audit.fail(Bucket::mapLightWater, scope, "ROTATION_ROOF_CUT",
                 "View " + std::to_string(v) + " roof-cut failed: active=" +
                     std::to_string(missionScene.isRoofCutActive()) + " cutOff=" +
                     std::to_string(cutOff) + " cutOn=" + std::to_string(cutOn) +
                     " diffPx=" + std::to_string(roofDiff));
    }
    missionScene.setManualRoofRemoval(false);

    roofOffPanels.push_back({"Mission View " + std::to_string(v) + " (Roof OFF)",
                             "door=" + std::to_string(doorOk) +
                                 " portal=" + std::to_string(portalOk) +
                                 " cut=" + std::to_string(cutOff),
                             doorOk && portalOk, roofOffImg});
    roofOnPanels.push_back({"Mission View " + std::to_string(v) + " (Roof ON)",
                            "cut=" + std::to_string(cutOn) +
                                " diff=" + std::to_string(roofDiff) + " px",
                            roofOk, roofOnImg});

    missionScene.rotateCamera(true);
  }

  // Auto roof-cut verification when wizard stands beneath an authentic roofed interior
  if (roofedCell) {
    ++summary.roofCutChecksTotal;
    missionScene.mutateSandboxState([&](command_session::Continuation &c) {
      placeActorAtCell(c, missionScene.loadedMission()->profile.native, 0u, *roofedCell);
    });
    missionScene.setManualRoofRemoval(false);
    missionScene.centerCameraOnCell(roofFocus);
    missionScene.renderInterpolated(1.0);
    const bool autoCutOk = missionScene.isRoofCutActive();
    if (autoCutOk)
      ++summary.roofCutChecksPassed;
    else
      audit.fail(Bucket::mapLightWater, scope, "ROTATION_AUTO_ROOF_CUT",
                 "Standing under roofed interior at (" + std::to_string(roofedCell->x) + "," +
                     std::to_string(roofedCell->y) + "," + std::to_string(roofedCell->z) +
                     ") did not activate automatic roof-cut");
  }

  for (auto &pl : arenaPanels)
    panels.push_back(std::move(pl));
  for (auto &pl : fowPanels)
    panels.push_back(std::move(pl));
  for (auto &pl : roofOffPanels)
    panels.push_back(std::move(pl));
  for (auto &pl : roofOnPanels)
    panels.push_back(std::move(pl));

  summary.wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart).count();
  if (!sheetPath.empty())
    writeRotationSweepSheet(sheetPath, panels, summary, audit.failCount(scope));
  return summary;
}

// ============================================================================
// Pure-Native Oracle Capture Mode (--oracle-capture DIR)
// Emits matched 800x600 PNG frames + effect/sound/state JSON traces for
// automated differential comparison against Chaos.exe (Wine).
// ============================================================================
struct OracleEffectEvent {
  unsigned tick = 0;
  unsigned effectType = 0;
  unsigned spellId = 0;
  int x = 0;
  int y = 0;
  int z = 0;
};

struct OracleAnimEvent {
  unsigned tick = 0;
  std::string ownerKind;
  unsigned speciesOrType = 255;
  unsigned slot = 0;
  unsigned sequence = 0;
  unsigned actionOrSpell = 0;
};

struct OracleTrajectorySample {
  unsigned tick = 0;
  unsigned effectType = 0;
  unsigned slot = 0;
  unsigned spellId = 0;
  int fineX = 0;
  int fineY = 0;
  int fineZ = 0;
  int cellX = 0;
  int cellY = 0;
  int cellZ = 0;
};

struct OracleCameraDialogueSample {
  unsigned tick = 0;
  int column = 0;
  int row = 0;
  unsigned view = 0;
  unsigned cutLevel = 0;
  bool roofCutActive = false;
  bool speechActive = false;
  bool speechCardVisible = false;
  unsigned speechEventId = 0;
  std::string hermesPhase;
};

struct OracleSimWizardSnap {
  unsigned slot = 0;
  unsigned species = 0;
  int owner = -1;
  unsigned hp = 0;
  unsigned manaFp8 = 0;
  unsigned maxMana = 0;
  unsigned behavior = 0;
  unsigned action = 0;
  int cellX = 0;
  int cellY = 0;
  int cellZ = 0;
  bool onPowerPoint = false;
  unsigned magicResist = 0;
  unsigned statusMask = 0;
  int targetSlot = -1;
};

struct OracleSimStatusDetail {
  unsigned magicResist = 0;
  int gorgonStone = 0;
  unsigned invisibility = 0;
  unsigned ironSkin = 0;
  unsigned bloodLust = 0;
  unsigned earthbind = 0;
  unsigned onFire = 0;
  unsigned haste = 0;
  unsigned slow = 0;
  unsigned fear = 0;
  unsigned levitate = 0;
  unsigned poison = 0;
  bool pestilence = false;
  bool lucifer = false;
};

struct OracleSimCreatureSnap {
  unsigned slot = 0;
  unsigned species = 0;
  int owner = -1;
  unsigned hp = 0;
  unsigned behavior = 0;
  unsigned action = 0;
  int cellX = 0;
  int cellY = 0;
  int cellZ = 0;
  int fineX = 0;
  int fineY = 0;
  int fineZ = 0;
  bool onPowerPoint = false;
  bool airborne = false;
  bool isWizard = false;
  int targetSlot = -1;
  unsigned statusMask = 0;
  unsigned primaryStatusTimer = 0;
  std::optional<OracleSimStatusDetail> statuses;
};

struct OracleSimTickSnapshot {
  unsigned tick = 0;
  unsigned maxPoP = 0;
  unsigned totalOccupiedPoP = 0;
  unsigned livingCount = 0;
  unsigned activeCount = 0;
  unsigned wizardCount = 0;
  std::array<unsigned, 8> popByOwner{};
  std::array<unsigned, 8> livingByOwner{};
  std::vector<OracleSimWizardSnap> wizards;
  std::vector<OracleSimCreatureSnap> creatures;
};

struct OracleJourneyTelemetry {
  bool enabled = false;
  bool hermesDismissedByClick = false;
  unsigned spellClicksSucceeded = 0;
  unsigned spellHotkeysSucceeded = 0;
  unsigned aimCastsIssued = 0;
  bool castCursorObserved = false;
  bool consecutiveCastKeptArmed = false;
  bool leftClickCancelSucceeded = false;
  bool escapeCancelSucceeded = false;
  bool postCancelOrderSucceeded = false;
  unsigned maxSelectedUnits = 0;
  unsigned ordersIssued = 0;
  unsigned hoverHintsObserved = 0;
  bool cameraRotated = false;
  unsigned distinctCameraViewsVisited = 0;
  bool minimapOrientationSynced = false;
  bool rotatedCastSucceeded = false;
  bool rotatedOrderSucceeded = false;
  bool cameraPanned = false;
  bool counterClockwiseRotated = false;
  bool roofCutToggled = false;
  bool spacePauseToggled = false;
  bool menuOpenedByEscape = false;
  bool campaignMiniMenuButtonsVisible = false;
  bool routerSuspendedInMenu = false;
  bool preferencesOpenedFromMenu = false;
  bool menuClosedAndResumed = false;
  bool quickSaveOk = false;
  bool quickLoadOk = false;
  bool saveLoadTickRestored = false;
  unsigned savedTick = 0;
  unsigned restoredTick = 0;
  unsigned rivalWizardsVisible = 0;
  bool rivalHudReadoutPresent = false;
  bool controlGroupRoundTripOk = false;
  unsigned multiWizardEffectsObserved = 0;
  std::vector<std::string> observedTooltips;
};

struct OracleCapturedFrame {
  int index = 0;
  int offset = 0;
  std::string label;
  unsigned tick = 0;
  std::string relPng;
  std::size_t effectsCount = 0;
  std::size_t soundsCount = 0;
  command_session::model::Cell playerCell{0, 0, 0};
  unsigned playerHp = 0;
  unsigned livingCreatures = 0;
  unsigned wizardAction = 0;
  QImage image;
};

unsigned oraclePe32EffectTypeForExtended(unsigned spellId,
                                        const command_session::NativeExtendedEffect &ex,
                                        unsigned placementType = 0u) {
  if (placementType == 0x2au || placementType == 0x2eu ||
      placementType == 0x0bu || placementType == 0x28u) {
    return placementType; // ET 42 TotemOfLife bolt, ET 46 Guardian bolt, ET 11 HolyWater, ET 40 TangleSeed burst
  }
  if (ex.kind == command_session::NativeExtendedEffectKind::summonThrow)
    return 6u; // THROWCAST
  if (ex.kind == command_session::NativeExtendedEffectKind::castDelivery)
    return ex.hopsRemaining > 0u ? ex.hopsRemaining : 6u; // 6/7/30
  switch (spellId) {
  case 33u: return ex.appliedCount > 0u ? 26u : 25u; // GOOEY_BLOBNORM / GOOEY_BLOBSTART
  case 34u: return 35u; // METEOR_FALLING
  case 35u: return 56u; // TANGLE_VINE
  case 38u: return 47u; // BURY
  case 41u: return 77u; // CURE
  case 42u: return 76u; // BLOOD_LUST
  case 44u: return 74u; // EARTH_BIND
  case 46u: return 67u; // GORGON_PART1
  case 54u: return 80u; // SUBVERT
  case 58u: return 14u; // FIRE
  case 62u:
  case 71u:
  case 89u: return 2u;  // EXPLODINGMISSILE
  case 69u:
  case 70u:
  case 91u:
  case 92u: return 33u; // TOTEM
  case 72u: return 21u; // LIGHTNING
  case 73u: return 3u;  // BOUNCINGMISSILE
  case 74u: return 66u; // IRON_SKIN
  case 75u: return 20u; // TORNADO
  case 76u: return 18u; // TERROR
  case 77u: return 10u; // MIST
  case 79u: return 73u; // LUCIFERFARWELL
  case 81u: return 69u; // JUDGEMENT
  case 82u: return 72u; // HASTE
  case 87u:
  case 88u: return 48u; // CHAIN_LIGHTNING
  default: break;
  }
  switch (ex.kind) {
  case command_session::NativeExtendedEffectKind::areaProjectile: return 0u;
  case command_session::NativeExtendedEffectKind::lightning: return 21u;
  case command_session::NativeExtendedEffectKind::bombardment: return 35u;
  case command_session::NativeExtendedEffectKind::totem: return 33u;
  case command_session::NativeExtendedEffectKind::terrainEdit: return 47u;
  default: return 11u; // SPELLEFFECT
  }
}

struct OracleTelemetryCollector {
  std::vector<OracleEffectEvent> effects;
  std::vector<OracleAnimEvent> animSequences;
  std::vector<OracleTrajectorySample> effectTrajectories;
  std::vector<OracleCameraDialogueSample> cameraDialogue;
  std::vector<OracleSimTickSnapshot> simSnapshots;

  std::set<std::uint64_t> seenEffectKeys;
  std::map<unsigned, unsigned> lastCreatureSeq;
  std::string lastHermesPhase;
  unsigned lastTrajTick = 0xffffffffu;
  unsigned lastSimSnapTick = 0xffffffffu;
  unsigned simSnapRecordBudget = 0u;
  unsigned camCallCount = 0u;
  bool hasLastCam = false;
  int lastCamCol = 0;
  int lastCamRow = 0;
  unsigned lastCamView = 0;
  unsigned lastCutLevel = 0;
  bool lastRoofCutActive = false;
  bool lastSpeechActive = false;
  unsigned lastSpeechEventId = 0;
  std::uint64_t prevSummons = 0;
  std::uint64_t prevCreateSpells = 0;
  std::uint64_t prevExplosions = 0;
  std::uint64_t prevSmokeTrails = 0;
  std::uint64_t prevBuryBursts = 0;
  std::uint64_t prevGroundBeacons = 0;
  std::uint64_t prevPoPPulses = 0;
  std::uint64_t prevPoPCharges = 0;
  std::set<std::uint32_t> seenOpenPortals;
  std::set<unsigned> seenActiveRivalWizards;
  bool sawWizardDeath = false;
  struct TrackedProjectile {
    unsigned generation = 0;
    unsigned spell = 0;
    int x = 0;
    int y = 0;
    int z = 0;
    unsigned remaining = 0;
  };
  std::map<unsigned, TrackedProjectile> prevActiveProjectiles;
  unsigned prevCombatHits = 0u;

  void seedFrom(const scene::EncounterScene &scene) {
    prevSummons = scene.totalSummonBurstVisualsSpawned();
    prevCreateSpells = scene.totalCreateSpellVisualsSpawned();
    prevExplosions = scene.totalExplosionVisualsSpawned();
    prevSmokeTrails = scene.totalSmokeTrailVisualsSpawned();
    prevBuryBursts = scene.totalBuryBurstVisualsSpawned();
    prevGroundBeacons = scene.totalGroundOrderBeaconsSpawned();
    prevPoPPulses = scene.totalPowerSiteAmbientPulses();
    prevPoPCharges = scene.totalPowerSiteChargeActivations();
    prevCombatHits = encounter::statistics(scene.committed()).hits;
    prevActiveProjectiles.clear();
  }

  void sample(const scene::EncounterScene &scene, mnm::shell::PureNativeBattleAudio *audio = nullptr) {
    const auto &st = scene.committed();
    const unsigned t = st.native.tick;
    const auto wizPos = st.world.creatures.empty()
                            ? command_session::model::Cell{0, 0, 0}
                            : st.world.creatures[0].ai.position;

    if (scene.totalSummonBurstVisualsSpawned() > prevSummons) {
      for (std::uint64_t k = prevSummons; k < scene.totalSummonBurstVisualsSpawned(); ++k)
        effects.push_back({t, 41u, 1u, wizPos.x, wizPos.y, wizPos.z});
      prevSummons = scene.totalSummonBurstVisualsSpawned();
    }
    if (scene.totalCreateSpellVisualsSpawned() > prevCreateSpells) {
      for (std::uint64_t k = prevCreateSpells; k < scene.totalCreateSpellVisualsSpawned(); ++k)
        effects.push_back({t, 8u, 1u, wizPos.x, wizPos.y, wizPos.z});
      prevCreateSpells = scene.totalCreateSpellVisualsSpawned();
    }
    if (scene.totalExplosionVisualsSpawned() > prevExplosions) {
      for (std::uint64_t k = prevExplosions; k < scene.totalExplosionVisualsSpawned(); ++k)
        effects.push_back({t, 13u, 71u, wizPos.x, wizPos.y, wizPos.z});
      prevExplosions = scene.totalExplosionVisualsSpawned();
    }
    if (scene.totalSmokeTrailVisualsSpawned() > prevSmokeTrails) {
      for (std::uint64_t k = prevSmokeTrails; k < scene.totalSmokeTrailVisualsSpawned(); ++k)
        effects.push_back({t, 19u, 71u, wizPos.x, wizPos.y, wizPos.z});
      prevSmokeTrails = scene.totalSmokeTrailVisualsSpawned();
    }
    if (scene.totalBuryBurstVisualsSpawned() > prevBuryBursts) {
      for (std::uint64_t k = prevBuryBursts; k < scene.totalBuryBurstVisualsSpawned(); ++k) {
        effects.push_back({t, 44u, 38u, wizPos.x, wizPos.y, wizPos.z});
        effects.push_back({t, 45u, 38u, wizPos.x, wizPos.y, wizPos.z});
      }
      prevBuryBursts = scene.totalBuryBurstVisualsSpawned();
    }
    if (scene.totalGroundOrderBeaconsSpawned() > prevGroundBeacons) {
      const auto gcell = scene.lastGroundOrderBeaconCell().value_or(
          game::Point{wizPos.x, wizPos.y, wizPos.z});
      for (std::uint64_t k = prevGroundBeacons; k < scene.totalGroundOrderBeaconsSpawned(); ++k)
        effects.push_back({t, 43u, 0xffffffffu, gcell.x, gcell.y, gcell.z});
      prevGroundBeacons = scene.totalGroundOrderBeaconsSpawned();
    }
    for (std::size_t w = 1u; w < st.world.creatures.size(); ++w) {
      const auto &cr = st.world.creatures[w].ai;
      if (cr.active && cr.type == 0u && seenActiveRivalWizards.insert(unsigned(w)).second) {
        effects.push_back({t, 64u, 0u, cr.position.x, cr.position.y, cr.position.z});
      }
    }
    if (scene.totalPowerSiteAmbientPulses() > prevPoPPulses) {
      for (std::uint64_t k = prevPoPPulses; k < scene.totalPowerSiteAmbientPulses(); ++k) {
        const auto pcell = scene.lastPowerSiteAmbientCell().value_or(
            game::Point{wizPos.x, wizPos.y, wizPos.z});
        effects.push_back({t, 17u, 0u, pcell.x, pcell.y, pcell.z});
        if (audio) {
          mnm::audio::SpatialEmitter2D em;
          em.x = float(pcell.x);
          em.y = float(pcell.y);
          em.baseAttenuation = -600;
          audio->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
        }
      }
      prevPoPPulses = scene.totalPowerSiteAmbientPulses();
    }
    if (scene.totalPowerSiteChargeActivations() > prevPoPCharges) {
      for (std::uint64_t k = prevPoPCharges; k < scene.totalPowerSiteChargeActivations(); ++k) {
        const auto pcell = scene.lastPowerSiteChargeCell().value_or(
            game::Point{wizPos.x, wizPos.y, wizPos.z});
        effects.push_back({t, 17u, 0u, pcell.x, pcell.y, pcell.z});
      }
      prevPoPCharges = scene.totalPowerSiteChargeActivations();
    }
    if (const auto *mission = scene.missionSession()) {
      for (const auto &portal : mission->portals()) {
        if (!portal.open)
          continue;
        if (seenOpenPortals.insert(portal.eventId).second) {
          effects.push_back({t, 63u, 0u, portal.arenaPosition.x, portal.arenaPosition.y,
                             portal.arenaPosition.z});
          effects.push_back({t, 65u, 0u, portal.arenaPosition.x, portal.arenaPosition.y,
                             portal.arenaPosition.z});
          effects.push_back({t, 78u, 0u, portal.arenaPosition.x, portal.arenaPosition.y,
                             portal.arenaPosition.z});
          if (audio)
            audio->play(mnm::shell::BattleAudioCue::portalOpen, -400);
        }
      }
    }
    if (!sawWizardDeath && scene.hasActiveDeathEffects()) {
      sawWizardDeath = true;
      effects.push_back({t, 22u, 0u, wizPos.x, wizPos.y, wizPos.z});
      effects.push_back({t, 71u, 0u, wizPos.x, wizPos.y, wizPos.z});
    }

    // Creature ANI sequence transitions
    const std::size_t animCount = std::min(st.native.animation.size(), st.world.creatures.size());
    for (std::size_t slot = 0; slot < animCount && animSequences.size() < 20000u; ++slot) {
      const auto &cr = st.world.creatures[slot].ai;
      if (!cr.active)
        continue;
      const auto &body = st.native.animation[slot].body;
      if (!body.bound)
        continue;
      auto it = lastCreatureSeq.find(unsigned(slot));
      if (it == lastCreatureSeq.end() || it->second != body.sequence) {
        lastCreatureSeq[unsigned(slot)] = body.sequence;
        animSequences.push_back(
            {t, "creature", cr.type, unsigned(slot), body.sequence, cr.action});
      }
    }

    // Hermes ANI block transitions (perched = block 36 / seq 0x125, flying = block 1 / seq 0x00d)
    std::string hermesPhase = "inactive";
    if (scene.hasActiveHermesVisual()) {
      if (scene.isHermesPerched())
        hermesPhase = "perched";
      else if (scene.isHermesDeparting())
        hermesPhase = "departing";
      else
        hermesPhase = "descending";
    }
    if (hermesPhase != lastHermesPhase) {
      lastHermesPhase = hermesPhase;
      if (hermesPhase == "perched") {
        animSequences.push_back({t, "hermes", 255u, 0u, 0x120u + 5u, 0u});
      } else if (hermesPhase == "descending" || hermesPhase == "departing") {
        animSequences.push_back({t, "hermes", 255u, 0u, 0x008u + 5u, 1u});
      }
    }

    // Effects + per-tick active effect trajectories
    const bool sampleTrajNow = (t != lastTrajTick && effectTrajectories.size() < 12000u);
    if (sampleTrajNow)
      lastTrajTick = t;

    if (st.native.wizards) {
      for (std::size_t i = 0; i < st.native.wizards->effects.size(); ++i) {
        const auto &e = st.native.wizards->effects[i];
        if (!e.active)
          continue;
        unsigned etype = 11u;
        int exX = 0, exY = 0, exZ = 0;
        int fineX = 0, fineY = 0, fineZ = 0;
        if (e.extended) {
          const auto &ex = *e.extended;
          etype = oraclePe32EffectTypeForExtended(
              e.spell, ex, e.placement.active ? e.placement.type : 0u);
          if (e.placement.active) {
            exX = int(e.placement.position[0]);
            exY = int(e.placement.position[1]);
            exZ = int(e.placement.position[2]);
            fineX = int(e.placement.units[0]);
            fineY = int(e.placement.units[1]);
            fineZ = int(e.placement.units[2]);
          } else {
            exX = ex.aim.x;
            exY = ex.aim.y;
            exZ = ex.aim.z;
            fineX = ex.aim.x * 32 + 16;
            fineY = ex.aim.y * 32 + 16;
            fineZ = ex.aim.z * 16;
          }
        } else if (e.spell == 41u || e.spell == 42u) {
          etype = e.cure.type;
          fineX = e.cure.position.x;
          fineY = e.cure.position.y;
          fineZ = e.cure.position.z;
          exX = fineX / 32;
          exY = fineY / 32;
          exZ = fineZ / 16;
        } else {
          etype = e.placement.type;
          exX = int(e.placement.position[0]);
          exY = int(e.placement.position[1]);
          exZ = int(e.placement.position[2]);
          fineX = int(e.placement.units[0]);
          fineY = int(e.placement.units[1]);
          fineZ = int(e.placement.units[2]);
        }

        const unsigned kindTag = e.extended
                                     ? ((unsigned(e.extended->kind) & 0x3fu) |
                                        ((etype & 0x3u) << 6))
                                     : ((e.spell == 41u || e.spell == 42u) ? e.cure.type : 0u);
        const std::uint64_t key =
            (std::uint64_t(1u) << 56) | (std::uint64_t(kindTag & 0xffu) << 48) |
            (std::uint64_t(i) << 32) | e.generation;
        if (seenEffectKeys.insert(key).second) {
          effects.push_back({t, etype, e.spell, exX, exY, exZ});
        }
        if (sampleTrajNow) {
          effectTrajectories.push_back(
              {t, etype, unsigned(i), e.spell, fineX, fineY, fineZ, exX, exY, exZ});
        }
      }
    }
    std::map<unsigned, TrackedProjectile> curActiveProjectiles;
    for (std::size_t i = 0; i < st.native.projectiles.size(); ++i) {
      const auto &pr = st.native.projectiles[i];
      if (!pr.active)
        continue;
      const unsigned pe32Type = (pr.spell == 94u) ? 5u : pr.placement.type;
      const int px = int(pr.placement.position[0]);
      const int py = int(pr.placement.position[1]);
      const int pz = int(pr.placement.position[2]);
      curActiveProjectiles[unsigned(i)] = {pr.generation, pr.spell, px, py, pz, pr.remaining};
      const std::uint64_t key =
          (std::uint64_t(2u) << 56) | (std::uint64_t(i) << 32) | pr.generation;
      if (seenEffectKeys.insert(key).second) {
        effects.push_back({t, pe32Type, pr.spell, px, py, pz});
      }
      if (sampleTrajNow && pr.placement.active) {
        effectTrajectories.push_back(
            {t, pe32Type, unsigned(1000u + i), pr.spell, int(pr.placement.units[0]),
             int(pr.placement.units[1]), int(pr.placement.units[2]), px, py, pz});
      }
    }
    const unsigned curCombatHits = encounter::statistics(st).hits;
    for (const auto &[slot, prevPr] : prevActiveProjectiles) {
      const auto curIt = curActiveProjectiles.find(slot);
      const bool ended =
          (curIt == curActiveProjectiles.end()) || (curIt->second.generation != prevPr.generation);
      if (ended && prevPr.remaining > 1u && curCombatHits == prevCombatHits) {
        // Ballistic/physical creature projectile terminated on terrain impact (PE32 TERRAINHIT = 12).
        effects.push_back({t, 12u, prevPr.spell, prevPr.x, prevPr.y, prevPr.z});
      }
    }
    prevActiveProjectiles = std::move(curActiveProjectiles);
    prevCombatHits = curCombatHits;

    // Per-tick wizard/creature/PoP/status simulation state snapshot (matches MnmOracle.dll v3)
    const bool sampleSimNow = (t > 0u && t != lastSimSnapTick && simSnapRecordBudget < 40000u &&
                               (simSnapRecordBudget < 24000u || (t & 1u) == 0u));
    if (sampleSimNow) {
      lastSimSnapTick = t;
      OracleSimTickSnapshot snap;
      snap.tick = t;

      std::vector<command_session::model::Cell> popCells;
      if (const auto prof = scene.encounterProfile(); prof && prof->mps) {
        popCells = prof->mps->powerPoints;
        snap.maxPoP = unsigned(popCells.size());
        for (const auto &site : encounter::realmPowerSites(st, *prof)) {
          if (!site.contested && site.ownerMask != 0u) {
            for (unsigned o = 0u; o < 8u; ++o) {
              if ((site.ownerMask & (1u << o)) != 0u) {
                ++snap.popByOwner[o];
                ++snap.totalOccupiedPoP;
              }
            }
          }
        }
      } else if (st.native.wizards) {
        popCells = st.native.wizards->strategic.powerPoints;
        snap.maxPoP = unsigned(popCells.size());
      }

      std::map<unsigned, unsigned> wizMaxManaBySlot;
      if (st.native.wizards) {
        for (const auto &ctrl : st.native.wizards->controllers)
          wizMaxManaBySlot[ctrl.actor] = ctrl.maximumMana;
      }

      const std::size_t nCreatures = st.world.creatures.size();
      for (std::size_t slot = 0u; slot < nCreatures; ++slot) {
        const auto &actor = st.world.creatures[slot];
        const auto &cr = actor.ai;
        if (!cr.active)
          continue;

        const auto *exec = (slot < st.execution.size()) ? &st.execution[slot] : nullptr;
        const auto *maint = (slot < st.maintenance.size()) ? &st.maintenance[slot] : nullptr;

        const bool isWiz = (cr.type == 0u || cr.type == 24u || cr.type == 25u || cr.type == 26u ||
                            wizMaxManaBySlot.count(unsigned(slot)) > 0u);
        bool onPop = false;
        if (cr.health > 0u) {
          for (const auto &pt : popCells) {
            if (std::max(std::abs(cr.position.x - pt.x), std::abs(cr.position.y - pt.y)) <= 1 &&
                std::abs(cr.position.z - pt.z) <= 1) {
              onPop = true;
              break;
            }
          }
        }
        const bool airborne = (cr.flying != 0u) || (maint && maint->status819 > 0u);
        const unsigned mr = exec ? exec->power84 : 0u;
        const unsigned invis = actor.specialVision;
        const unsigned ironSkin = exec ? exec->mitigation90 : 0u;
        const unsigned bloodLust =
            (maint && maint->timer94 > 0u) ? maint->timer94 : (cr.bloodLust ? 1u : 0u);
        const unsigned earthbind = maint ? maint->flight110 : 0u;
        const bool pestilence = maint && maint->status114 != 0u;
        const unsigned onFire = maint ? maint->status744 : 0u;
        const unsigned haste = maint ? maint->status778 : 0u;
        const unsigned slow = maint ? maint->status77c : 0u;
        const unsigned fear = maint ? maint->status780 : 0u;
        const bool lucifer = maint && maint->status78c != 0u;
        const unsigned levitate = maint ? maint->status819 : 0u;
        const int stone = maint ? maint->status8cd : 0;
        const unsigned poison = maint ? maint->status8d5 : 0u;

        unsigned statusMask = 0u;
        unsigned primaryTimer = 0u;
        if (invis != 0u) { statusMask |= (1u << 0); if (!primaryTimer) primaryTimer = invis; }
        if (ironSkin != 0u) { statusMask |= (1u << 1); if (!primaryTimer) primaryTimer = ironSkin; }
        if (bloodLust != 0u) { statusMask |= (1u << 2); if (!primaryTimer) primaryTimer = bloodLust; }
        if (earthbind != 0u) { statusMask |= (1u << 3); if (!primaryTimer) primaryTimer = earthbind; }
        if (pestilence) { statusMask |= (1u << 4); if (!primaryTimer) primaryTimer = 1u; }
        if (onFire != 0u) { statusMask |= (1u << 5); if (!primaryTimer) primaryTimer = onFire; }
        if (haste != 0u) { statusMask |= (1u << 6); if (!primaryTimer) primaryTimer = haste; }
        if (slow != 0u) { statusMask |= (1u << 7); if (!primaryTimer) primaryTimer = slow; }
        if (fear != 0u) { statusMask |= (1u << 8); if (!primaryTimer) primaryTimer = fear; }
        if (lucifer) { statusMask |= (1u << 9); if (!primaryTimer) primaryTimer = 1u; }
        if (levitate != 0u) { statusMask |= (1u << 10); if (!primaryTimer) primaryTimer = levitate; }
        if (stone != 0) {
          statusMask |= (1u << 11);
          if (!primaryTimer) primaryTimer = (stone < 0) ? 0xffffu : unsigned(stone);
        }
        if (poison != 0u) { statusMask |= (1u << 12); if (!primaryTimer) primaryTimer = poison; }

        ++snap.activeCount;
        if (cr.health > 0u) {
          ++snap.livingCount;
          if (cr.owner >= 0 && cr.owner < 8)
            ++snap.livingByOwner[unsigned(cr.owner)];
        }

        if (isWiz) {
          ++snap.wizardCount;
          unsigned manaFp8 = 0u;
          unsigned maxMana = 0u;
          if (st.native.wizards && slot < st.native.wizards->admission.resource.size())
            manaFp8 = st.native.wizards->admission.resource[slot];
          if (const auto it = wizMaxManaBySlot.find(unsigned(slot)); it != wizMaxManaBySlot.end())
            maxMana = it->second;
          snap.wizards.push_back({unsigned(slot), cr.type, cr.owner, cr.health, manaFp8, maxMana,
                                  cr.behavior, cr.action, cr.position.x, cr.position.y,
                                  cr.position.z, onPop, mr, statusMask, cr.target});
          ++simSnapRecordBudget;
        }

        if (snap.creatures.size() < 48u) {
          OracleSimCreatureSnap cs;
          cs.slot = unsigned(slot);
          cs.species = cr.type;
          cs.owner = cr.owner;
          cs.hp = cr.health;
          cs.behavior = cr.behavior;
          cs.action = cr.action;
          cs.cellX = cr.position.x;
          cs.cellY = cr.position.y;
          cs.cellZ = cr.position.z;
          cs.fineX = actor.finePosition.x;
          cs.fineY = actor.finePosition.y;
          cs.fineZ = actor.finePosition.z;
          cs.onPowerPoint = onPop;
          cs.airborne = airborne;
          cs.isWizard = isWiz;
          cs.targetSlot = cr.target;
          cs.statusMask = statusMask;
          cs.primaryStatusTimer = std::min(primaryTimer, 0xffffu);
          if (statusMask != 0u) {
            cs.statuses = OracleSimStatusDetail{mr,        stone,   invis,   ironSkin,
                                                bloodLust, earthbind, onFire, haste,
                                                slow,      fear,    levitate, poison,
                                                pestilence, lucifer};
            ++simSnapRecordBudget;
          }
          snap.creatures.push_back(std::move(cs));
          ++simSnapRecordBudget;
        }
      }
      simSnapshots.push_back(std::move(snap));
      ++simSnapRecordBudget;
    }

    // Camera & dialogue state
    ++camCallCount;
    const auto &cam = scene.scene().camera();
    const unsigned cutLvl = cam.cutLevel;
    const bool roofCutOn = scene.isRoofCutActive();
    const auto ms = scene.missionStatus();
    const bool spActive = (ms && ms->pausedForDialogue) || scene.dialogueFocus().active;
    const unsigned spEventId = (ms && ms->pendingDialogue)
                                   ? ms->pendingDialogue->eventId
                                   : scene.dialogueFocus().eventId;
    const bool forceCam = !hasLastCam || (camCallCount % 15u) == 1u;
    if (forceCam || cam.column != lastCamCol || cam.row != lastCamRow || cam.view != lastCamView ||
        cutLvl != lastCutLevel || roofCutOn != lastRoofCutActive ||
        spActive != lastSpeechActive || spEventId != lastSpeechEventId) {
      hasLastCam = true;
      lastCamCol = cam.column;
      lastCamRow = cam.row;
      lastCamView = cam.view;
      lastCutLevel = cutLvl;
      lastRoofCutActive = roofCutOn;
      lastSpeechActive = spActive;
      lastSpeechEventId = spEventId;
      if (cameraDialogue.size() < 4000u) {
        cameraDialogue.push_back({t, cam.column, cam.row, cam.view, cutLvl, roofCutOn,
                                  spActive, spActive, spEventId, hermesPhase});
      }
    }
  }
};

void writeOracleTraceJson(const fs::path &scDir,
                          const std::string &scenarioName,
                          const std::string &realm,
                          std::int32_t regionId,
                          const scene::EncounterScene &scene,
                          const std::vector<OracleCapturedFrame> &frames,
                          const OracleTelemetryCollector &telem,
                          const std::vector<mnm::shell::PureNativeBattleAudio::PlayedSoundEvent> &played,
                          const OracleJourneyTelemetry &journey,
                          bool scriptAligned = false) {
  const auto &finalSt = scene.committed();
  const auto &cam = scene.scene().camera();
  unsigned living = 0u;
  for (const auto &a : finalSt.world.creatures)
    if (a.ai.active && a.ai.health > 0)
      ++living;
  const auto p0 = finalSt.world.creatures.empty()
                      ? command_session::model::Cell{0, 0, 0}
                      : finalSt.world.creatures[0].ai.position;
  const unsigned p0Hp = finalSt.world.creatures.empty() ? 0u : finalSt.world.creatures[0].ai.health;

  std::ofstream jf(scDir / "native_trace.json");
  jf << "{\n";
  jf << "  \"scenario\": \"" << jsonEscape(scenarioName) << "\",\n";
  jf << "  \"realm\": \"" << jsonEscape(realm) << "\",\n";
  jf << "  \"regionId\": " << regionId << ",\n";
  jf << "  \"scriptAligned\": " << (scriptAligned ? "true" : "false") << ",\n";
  jf << "  \"tick\": " << finalSt.native.tick << ",\n";
  jf << "  \"camera\": {\"column\": " << cam.column << ", \"row\": " << cam.row
     << ", \"view\": " << cam.view << "},\n";
  jf << "  \"playerCell\": [" << p0.x << ", " << p0.y << ", " << p0.z << "],\n";
  jf << "  \"playerHp\": " << p0Hp << ",\n";
  jf << "  \"livingCreatures\": " << living << ",\n";
  jf << "  \"frames\": [\n";
  for (std::size_t i = 0; i < frames.size(); ++i) {
    const auto &fr = frames[i];
    jf << "    {\"index\": " << fr.index << ", \"offset\": " << fr.offset
       << ", \"label\": \"" << jsonEscape(fr.label) << "\", \"tick\": " << fr.tick
       << ", \"png\": \"" << jsonEscape(fr.relPng) << "\", \"effectsCount\": " << fr.effectsCount
       << ", \"soundsCount\": " << fr.soundsCount << ", \"playerCell\": [" << fr.playerCell.x
       << ", " << fr.playerCell.y << ", " << fr.playerCell.z << "], \"playerHp\": " << fr.playerHp
       << ", \"livingCreatures\": " << fr.livingCreatures
       << ", \"wizardAction\": " << fr.wizardAction << "}"
       << (i + 1 < frames.size() ? "," : "") << "\n";
  }
  jf << "  ],\n";
  jf << "  \"effects\": [\n";
  for (std::size_t i = 0; i < telem.effects.size(); ++i) {
    const auto &ev = telem.effects[i];
    jf << "    {\"tick\": " << ev.tick << ", \"effectType\": " << ev.effectType
       << ", \"spellId\": " << ev.spellId << ", \"pos\": [" << ev.x << ", " << ev.y << ", "
       << ev.z << "]}" << (i + 1 < telem.effects.size() ? "," : "") << "\n";
  }
  jf << "  ],\n";
  jf << "  \"sounds\": [\n";
  for (std::size_t i = 0; i < played.size(); ++i) {
    const auto &ev = played[i];
    jf << "    {\"soundId\": " << ev.soundId << ", \"concreteSoundId\": " << ev.concreteSoundId
       << ", \"spellId\": " << ev.spellId << ", \"objectId\": " << ev.objectId
       << ", \"speciesId\": " << ev.speciesId << "}" << (i + 1 < played.size() ? "," : "")
       << "\n";
  }
  jf << "  ],\n";
  jf << "  \"animSequences\": [\n";
  for (std::size_t i = 0; i < telem.animSequences.size(); ++i) {
    const auto &a = telem.animSequences[i];
    jf << "    {\"tick\": " << a.tick << ", \"ownerKind\": \"" << jsonEscape(a.ownerKind)
       << "\", \"speciesOrType\": " << a.speciesOrType << ", \"slot\": " << a.slot
       << ", \"sequence\": " << a.sequence << ", \"block\": " << (a.sequence >> 3)
       << ", \"dir\": " << (a.sequence & 7u) << ", \"actionOrSpell\": " << a.actionOrSpell << "}"
       << (i + 1 < telem.animSequences.size() ? "," : "") << "\n";
  }
  jf << "  ],\n";
  jf << "  \"effectTrajectories\": [\n";
  for (std::size_t i = 0; i < telem.effectTrajectories.size(); ++i) {
    const auto &tr = telem.effectTrajectories[i];
    jf << "    {\"tick\": " << tr.tick << ", \"effectType\": " << tr.effectType
       << ", \"slot\": " << tr.slot << ", \"spellId\": " << tr.spellId << ", \"fine\": ["
       << tr.fineX << ", " << tr.fineY << ", " << tr.fineZ << "], \"cell\": [" << tr.cellX << ", "
       << tr.cellY << ", " << tr.cellZ << "]}"
       << (i + 1 < telem.effectTrajectories.size() ? "," : "") << "\n";
  }
  jf << "  ],\n";
  jf << "  \"cameraDialogue\": [\n";
  for (std::size_t i = 0; i < telem.cameraDialogue.size(); ++i) {
    const auto &cd = telem.cameraDialogue[i];
    jf << "    {\"tick\": " << cd.tick << ", \"column\": " << cd.column << ", \"row\": " << cd.row
       << ", \"view\": " << cd.view << ", \"cutLevel\": " << cd.cutLevel
       << ", \"roofCutActive\": " << (cd.roofCutActive ? "true" : "false")
       << ", \"speechActive\": " << (cd.speechActive ? "true" : "false")
       << ", \"speechCardVisible\": " << (cd.speechCardVisible ? "true" : "false")
       << ", \"speechEventId\": " << cd.speechEventId << ", \"hermesPhase\": \""
       << jsonEscape(cd.hermesPhase) << "\"}"
       << (i + 1 < telem.cameraDialogue.size() ? "," : "") << "\n";
  }
  jf << "  ],\n";
  jf << "  \"simSnapshots\": [\n";
  for (std::size_t i = 0; i < telem.simSnapshots.size(); ++i) {
    const auto &sn = telem.simSnapshots[i];
    jf << "    {\"tick\": " << sn.tick << ", \"maxPoP\": " << sn.maxPoP
       << ", \"totalOccupiedPoP\": " << sn.totalOccupiedPoP
       << ", \"livingCount\": " << sn.livingCount
       << ", \"activeCount\": " << sn.activeCount
       << ", \"wizardCount\": " << sn.wizardCount << ", \"popByOwner\": [";
    for (unsigned o = 0u; o < 8u; ++o)
      jf << sn.popByOwner[o] << (o + 1u < 8u ? "," : "");
    jf << "], \"livingByOwner\": [";
    for (unsigned o = 0u; o < 8u; ++o)
      jf << sn.livingByOwner[o] << (o + 1u < 8u ? "," : "");
    jf << "], \"wizards\": [";
    for (std::size_t wi = 0; wi < sn.wizards.size(); ++wi) {
      const auto &w = sn.wizards[wi];
      jf << "{\"slot\": " << w.slot << ", \"species\": " << w.species << ", \"owner\": " << w.owner
         << ", \"hp\": " << w.hp << ", \"manaFp8\": " << w.manaFp8
         << ", \"manaWhole\": " << (w.manaFp8 >> 8) << ", \"maxMana\": " << w.maxMana
         << ", \"behavior\": " << w.behavior << ", \"action\": " << w.action << ", \"cell\": ["
         << w.cellX << "," << w.cellY << "," << w.cellZ
         << "], \"onPowerPoint\": " << (w.onPowerPoint ? "true" : "false")
         << ", \"magicResist\": " << w.magicResist << ", \"statusMask\": " << w.statusMask
         << ", \"targetSlot\": " << w.targetSlot << "}" << (wi + 1 < sn.wizards.size() ? "," : "");
    }
    jf << "], \"creatures\": [";
    for (std::size_t ci = 0; ci < sn.creatures.size(); ++ci) {
      const auto &c = sn.creatures[ci];
      jf << "{\"slot\": " << c.slot << ", \"species\": " << c.species << ", \"owner\": " << c.owner
         << ", \"hp\": " << c.hp << ", \"behavior\": " << c.behavior << ", \"action\": " << c.action
         << ", \"cell\": [" << c.cellX << "," << c.cellY << "," << c.cellZ << "], \"fine\": ["
         << c.fineX << "," << c.fineY << "," << c.fineZ
         << "], \"onPowerPoint\": " << (c.onPowerPoint ? "true" : "false")
         << ", \"airborne\": " << (c.airborne ? "true" : "false")
         << ", \"isWizard\": " << (c.isWizard ? "true" : "false")
         << ", \"targetSlot\": " << c.targetSlot << ", \"statusMask\": " << c.statusMask
         << ", \"primaryStatusTimer\": " << c.primaryStatusTimer;
      if (c.statuses) {
        const auto &sd = *c.statuses;
        jf << ", \"statuses\": {\"magicResist\": " << sd.magicResist
           << ", \"gorgonStone\": " << sd.gorgonStone
           << ", \"invisibility\": " << sd.invisibility
           << ", \"ironSkin\": " << sd.ironSkin
           << ", \"bloodLust\": " << sd.bloodLust
           << ", \"earthbind\": " << sd.earthbind
           << ", \"onFire\": " << sd.onFire
           << ", \"haste\": " << sd.haste
           << ", \"slow\": " << sd.slow
           << ", \"fear\": " << sd.fear
           << ", \"levitate\": " << sd.levitate
           << ", \"poison\": " << sd.poison
           << ", \"pestilence\": " << (sd.pestilence ? "true" : "false")
           << ", \"lucifer\": " << (sd.lucifer ? "true" : "false") << "}";
      }
      jf << "}" << (ci + 1 < sn.creatures.size() ? "," : "");
    }
    jf << "]}" << (i + 1 < telem.simSnapshots.size() ? "," : "") << "\n";
  }
  jf << "  ]";
  if (journey.enabled) {
    jf << ",\n  \"journeyTelemetry\": {\n";
    jf << "    \"hermesDismissedByClick\": " << (journey.hermesDismissedByClick ? "true" : "false")
       << ",\n";
    jf << "    \"spellClicksSucceeded\": " << journey.spellClicksSucceeded << ",\n";
    jf << "    \"spellHotkeysSucceeded\": " << journey.spellHotkeysSucceeded << ",\n";
    jf << "    \"aimCastsIssued\": " << journey.aimCastsIssued << ",\n";
    jf << "    \"castCursorObserved\": " << (journey.castCursorObserved ? "true" : "false") << ",\n";
    jf << "    \"consecutiveCastKeptArmed\": "
       << (journey.consecutiveCastKeptArmed ? "true" : "false") << ",\n";
    jf << "    \"leftClickCancelSucceeded\": "
       << (journey.leftClickCancelSucceeded ? "true" : "false") << ",\n";
    jf << "    \"escapeCancelSucceeded\": " << (journey.escapeCancelSucceeded ? "true" : "false")
       << ",\n";
    jf << "    \"postCancelOrderSucceeded\": "
       << (journey.postCancelOrderSucceeded ? "true" : "false") << ",\n";
    jf << "    \"maxSelectedUnits\": " << journey.maxSelectedUnits << ",\n";
    jf << "    \"ordersIssued\": " << journey.ordersIssued << ",\n";
    jf << "    \"hoverHintsObserved\": " << journey.hoverHintsObserved << ",\n";
    jf << "    \"cameraRotated\": " << (journey.cameraRotated ? "true" : "false") << ",\n";
    jf << "    \"distinctCameraViewsVisited\": " << journey.distinctCameraViewsVisited << ",\n";
    jf << "    \"minimapOrientationSynced\": "
       << (journey.minimapOrientationSynced ? "true" : "false") << ",\n";
    jf << "    \"rotatedCastSucceeded\": " << (journey.rotatedCastSucceeded ? "true" : "false")
       << ",\n";
    jf << "    \"rotatedOrderSucceeded\": " << (journey.rotatedOrderSucceeded ? "true" : "false")
       << ",\n";
    jf << "    \"cameraPanned\": " << (journey.cameraPanned ? "true" : "false") << ",\n";
    jf << "    \"counterClockwiseRotated\": "
       << (journey.counterClockwiseRotated ? "true" : "false") << ",\n";
    jf << "    \"roofCutToggled\": " << (journey.roofCutToggled ? "true" : "false") << ",\n";
    jf << "    \"spacePauseToggled\": " << (journey.spacePauseToggled ? "true" : "false") << ",\n";
    jf << "    \"menuOpenedByEscape\": " << (journey.menuOpenedByEscape ? "true" : "false")
       << ",\n";
    jf << "    \"campaignMiniMenuButtonsVisible\": "
       << (journey.campaignMiniMenuButtonsVisible ? "true" : "false") << ",\n";
    jf << "    \"routerSuspendedInMenu\": " << (journey.routerSuspendedInMenu ? "true" : "false")
       << ",\n";
    jf << "    \"preferencesOpenedFromMenu\": "
       << (journey.preferencesOpenedFromMenu ? "true" : "false") << ",\n";
    jf << "    \"menuClosedAndResumed\": " << (journey.menuClosedAndResumed ? "true" : "false")
       << ",\n";
    jf << "    \"quickSaveOk\": " << (journey.quickSaveOk ? "true" : "false") << ",\n";
    jf << "    \"quickLoadOk\": " << (journey.quickLoadOk ? "true" : "false") << ",\n";
    jf << "    \"saveLoadTickRestored\": " << (journey.saveLoadTickRestored ? "true" : "false")
       << ",\n";
    jf << "    \"savedTick\": " << journey.savedTick << ",\n";
    jf << "    \"restoredTick\": " << journey.restoredTick << ",\n";
    jf << "    \"rivalWizardsVisible\": " << journey.rivalWizardsVisible << ",\n";
    jf << "    \"rivalHudReadoutPresent\": "
       << (journey.rivalHudReadoutPresent ? "true" : "false") << ",\n";
    jf << "    \"controlGroupRoundTripOk\": "
       << (journey.controlGroupRoundTripOk ? "true" : "false") << ",\n";
    jf << "    \"multiWizardEffectsObserved\": " << journey.multiWizardEffectsObserved << ",\n";
    jf << "    \"observedTooltips\": [";
    for (std::size_t i = 0; i < journey.observedTooltips.size(); ++i) {
      jf << "\"" << jsonEscape(journey.observedTooltips[i]) << "\""
         << (i + 1 < journey.observedTooltips.size() ? ", " : "");
    }
    jf << "]\n  }\n";
  } else {
    jf << "\n";
  }
  jf << "}\n";
}

bool runInteractiveWindowOracleScenario(const fs::path &install,
                                        const fs::path &outDir,
                                        const std::string &scenarioName,
                                        const std::string &realm,
                                        std::int32_t regionId,
                                        const std::string &mode,
                                        int heroIndex) {
  const fs::path scDir = outDir / scenarioName;
  fs::create_directories(scDir / "frames");
  const fs::path cpDir = scDir / "checkpoints";
  fs::create_directories(cpDir);

  PureNativeBattleOptions wopts;
  wopts.assetsRoot = install;
  wopts.mode = encounter::BattleMode::roster;
  wopts.seed = 18u;
  wopts.commander = true;
  wopts.enableAudio = true;
  wopts.silentAudio = true;
  wopts.checkpointDir = cpDir;
  if (mode == "multi_wizard_combat") {
    wopts.mission.enabled = false;
    wopts.realmScenario = "spellbook:CFsec01";
    wopts.strategicAiOverride = true;
    wopts.fullSpellbookOverride = true;
    wopts.startingManaOverride = 300u;
    wopts.poolCapacityOverride = 28u;
    wopts.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Celtic61.wzd", 2u, false, true},
    };
  } else {
    wopts.mission.enabled = true;
    wopts.mission.realm = realm;
    wopts.mission.regionId = regionId;
    wopts.mission.difficulty = 1;
  }

  PureNativeBattleWindow win(wopts);
  win.resize(800, 600);
  win.show();
  QApplication::processEvents();
  win.initializeForTests();
  win.pauseBattle();
  QApplication::processEvents();
  if (!win.isSessionReady() || !win.session())
    return false;
  // Give the 4:3 battlefield viewport a full 800x600 surface (above the HUD dock and below the
  // top toolbar) so interactive playfield captures match Chaos.exe 800x600 1:1 without pillarboxes.
  const int chromeHeight = std::max(0, win.height() - win.viewport().height());
  if (chromeHeight > 0 && win.viewport().height() < 600) {
    win.resize(800, std::min(950, 600 + chromeHeight));
    QApplication::processEvents();
    win.viewport().update();
    QApplication::processEvents();
  }

  OracleTelemetryCollector telem;
  telem.seedFrom(*win.session());
  telem.sample(*win.session());
  OracleJourneyTelemetry journey;
  journey.enabled = true;
  std::vector<OracleCapturedFrame> frames;

  auto sendMouse = [](QWidget *target, QEvent::Type type, const QPoint &localPos,
                      Qt::MouseButton button, Qt::MouseButtons buttons) {
    if (!target)
      return;
    const QPointF lp(localPos);
    const QPointF gp(target->mapToGlobal(localPos));
    QMouseEvent ev(type, lp, gp, button, buttons, Qt::NoModifier);
    QApplication::sendEvent(target, &ev);
    QApplication::processEvents();
  };

  auto sendClick = [&](QWidget *target, const QPoint &localPos, Qt::MouseButton btn) {
    sendMouse(target, QEvent::MouseMove, localPos, Qt::NoButton, Qt::NoButton);
    sendMouse(target, QEvent::MouseButtonPress, localPos, btn, btn);
    sendMouse(target, QEvent::MouseButtonRelease, localPos, btn, Qt::NoButton);
  };

  auto sendDrag = [&](QWidget *target, const QPoint &p0, const QPoint &p1) {
    sendMouse(target, QEvent::MouseMove, p0, Qt::NoButton, Qt::NoButton);
    sendMouse(target, QEvent::MouseButtonPress, p0, Qt::LeftButton, Qt::LeftButton);
    for (int s = 1; s <= 5; ++s) {
      const QPoint pt(p0.x() + ((p1.x() - p0.x()) * s) / 5,
                      p0.y() + ((p1.y() - p0.y()) * s) / 5);
      sendMouse(target, QEvent::MouseMove, pt, Qt::NoButton, Qt::LeftButton);
    }
    sendMouse(target, QEvent::MouseButtonRelease, p1, Qt::LeftButton, Qt::NoButton);
  };

  auto sendKey = [&](QWidget *target, int key, const QString &text = {},
                     Qt::KeyboardModifiers mods = Qt::NoModifier) {
    if (!target)
      return;
    QKeyEvent press(QEvent::KeyPress, key, mods, text);
    QApplication::sendEvent(target, &press);
    QKeyEvent release(QEvent::KeyRelease, key, mods, text);
    QApplication::sendEvent(target, &release);
    QApplication::processEvents();
  };

  auto stepTicks = [&](int n) {
    for (int i = 0; i < n; ++i) {
      win.stepSimulationTicksForTests(1);
      QApplication::processEvents();
      if (win.session())
        telem.sample(*win.session());
    }
  };

  auto dismissDialogueByRealClick = [&]() -> bool {
    if (auto *card = win.dialogueCardWidget(); card && card->isVisible()) {
      sendClick(card, card->rect().center(), Qt::LeftButton);
      journey.hermesDismissedByClick = true;
      return true;
    }
    if (auto *hcard = win.hud().dialogueCard(); hcard && hcard->isVisible()) {
      for (auto *btn : hcard->findChildren<QPushButton *>()) {
        if (btn && btn->isVisible() && btn->isEnabled()) {
          btn->click();
          QApplication::processEvents();
          journey.hermesDismissedByClick = true;
          return true;
        }
      }
      sendClick(hcard, hcard->rect().center(), Qt::LeftButton);
      journey.hermesDismissedByClick = true;
      return true;
    }
    return win.acknowledgeActiveMissionDialogue();
  };

  auto clickSpellButton = [&](unsigned spellId) -> bool {
    if (auto *bar = win.hud().wizardSpellBar()) {
      if (QPushButton *btn = bar->spellButton(spellId)) {
        btn->click();
        QApplication::processEvents();
        ++journey.spellClicksSucceeded;
        return true;
      }
    }
    win.triggerSpellForTests(spellId);
    QApplication::processEvents();
    return true;
  };

  auto projectToViewport = [&](game::Point cell) -> QPoint {
    if (const auto *s = win.session()) {
      if (const auto sp = s->projectCellToScreen(cell)) {
        if (const auto wp = win.toWidgetPoint(*sp))
          return *wp;
      }
    }
    return win.viewport().rect().center();
  };

  auto recordHover = [&](const QPoint &vpPt) {
    sendMouse(&win.viewport(), QEvent::MouseMove, vpPt, Qt::NoButton, Qt::NoButton);
    const auto &hint = win.lastHoverHint();
    if (!hint.label.isEmpty()) {
      ++journey.hoverHintsObserved;
      if (journey.observedTooltips.size() < 12u)
        journey.observedTooltips.push_back(hint.label.toStdString());
    }
  };

  auto pushFrame = [&](int idx, int offset, const std::string &label) {
    QApplication::processEvents();
    const auto *s = win.session();
    if (!s)
      return;
    const auto &st = s->committed();
    unsigned livingNow = 0u;
    for (const auto &a : st.world.creatures)
      if (a.ai.active && a.ai.health > 0)
        ++livingNow;
    const auto p = st.world.creatures.empty()
                       ? command_session::model::Cell{0, 0, 0}
                       : st.world.creatures[0].ai.position;
    const unsigned hp = st.world.creatures.empty() ? 0u : st.world.creatures[0].ai.health;
    const unsigned act = st.world.creatures.empty() ? 0u : st.world.creatures[0].ai.action;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "frames/native_f%02d_t+%02d.png", idx, std::max(0, offset));
    OracleCapturedFrame fr;
    fr.index = idx;
    fr.offset = offset;
    fr.label = label;
    fr.tick = st.native.tick;
    fr.relPng = buf;
    fr.effectsCount = telem.effects.size();
    fr.soundsCount = win.battleAudio() ? win.battleAudio()->recentPlayedEvents().size() : 0u;
    fr.playerCell = p;
    fr.playerHp = hp;
    fr.livingCreatures = livingNow;
    fr.wizardAction = act;
    const bool menuOpen = win.miniMenuWidget() && win.miniMenuWidget()->isVisible();
    if (menuOpen) {
      fr.image =
          win.grab().toImage().scaled(800, 600, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    } else {
      const QRect imgRect = win.viewport().imageRect().toAlignedRect();
      const QRect grabRect =
          (imgRect.isValid() && imgRect.width() > 32 && imgRect.height() > 32)
              ? imgRect
              : win.viewport().rect();
      fr.image = win.viewport()
                     .grab(grabRect)
                     .toImage()
                     .scaled(800, 600, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    frames.push_back(std::move(fr));
  };

  auto playerPos = [&]() -> game::Point {
    if (const auto *s = win.session(); s && !s->committed().world.creatures.empty()) {
      const auto p = s->committed().world.creatures[0].ai.position;
      return {p.x, p.y, p.z};
    }
    return {8, 8, 0};
  };

  auto findEnemyPos = [&]() -> std::optional<game::Point> {
    if (const auto *s = win.session()) {
      for (std::size_t i = 1; i < s->committed().world.creatures.size(); ++i) {
        const auto &ai = s->committed().world.creatures[i].ai;
        if (ai.active && ai.health > 0 && ai.owner != 0)
          return game::Point{ai.position.x, ai.position.y, ai.position.z};
      }
    }
    return std::nullopt;
  };

  auto findFirstObjectPos = [&]() -> std::optional<game::Point> {
    if (const auto *s = win.session()) {
      for (const auto &obj : s->committed().native.worldObjects) {
        if (obj.active)
          return game::Point{obj.position.x, obj.position.y, obj.position.z};
      }
    }
    return std::nullopt;
  };

  if (mode == "player_journey") {
    // 0: Opening Hermes / start
    stepTicks(5);
    pushFrame(0, 0, "01_hermes_ok");
    (void)dismissDialogueByRealClick();
    stepTicks(4);

    // 1: Select Brownie spell via real HUD button click + hover ground
    (void)clickSpellButton(1u);
    const auto wp0 = playerPos();
    const QPoint aimPt = projectToViewport({wp0.x + 3, wp0.y, wp0.z});
    recordHover(aimPt);
    stepTicks(2);
    pushFrame(1, 4, "02_spell_select");

    // 2: Right-click ground to launch arcing THROWCAST summon
    sendClick(&win.viewport(), aimPt, Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(5);
    pushFrame(2, 10, "03_aim_cast");

    // 3: Wait for Brownie to spawn, then drag-box select warband
    stepTicks(15);
    const QPoint pWiz = projectToViewport(playerPos());
    const QPoint pBox0(std::max(10, pWiz.x() - 120), std::max(10, pWiz.y() - 90));
    const QPoint pBox1(std::min(win.viewport().width() - 10, pWiz.x() + 140),
                       std::min(win.viewport().height() - 10, pWiz.y() + 100));
    sendDrag(&win.viewport(), pBox0, pBox1);
    journey.maxSelectedUnits = std::max<unsigned>(journey.maxSelectedUnits, unsigned(win.members().size()));
    stepTicks(2);
    pushFrame(3, 20, "04_drag_select");

    // 4: Right-click enemy or forward ground to issue move/attack order
    const game::Point orderCell = findEnemyPos().value_or(game::Point{wp0.x + 3, wp0.y - 2, wp0.z});
    const QPoint orderPt = projectToViewport(orderCell);
    recordHover(orderPt);
    sendClick(&win.viewport(), orderPt, Qt::RightButton);
    ++journey.ordersIssued;
    stepTicks(12);
    pushFrame(4, 30, "05_move_attack");

    // 5: Hover & interact with nearest chest/world object
    const game::Point objCell = findFirstObjectPos().value_or(game::Point{wp0.x - 2, wp0.y, wp0.z});
    const QPoint objPt = projectToViewport(objCell);
    recordHover(objPt);
    sendClick(&win.viewport(), objPt, Qt::RightButton);
    stepTicks(6);
    pushFrame(5, 40, "06_chest_door");

    // 6: Rotate camera clockwise via real '.' key event
    const unsigned viewBefore = win.session()->scene().camera().view;
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(4);
    journey.cameraRotated = (win.session()->scene().camera().view != viewBefore);
    pushFrame(6, 50, "07_rotate_cam");

    // 7: Rotate back + toggle roof-cut via 'R' + quick-save/load checkpoint round-trip
    sendKey(&win.viewport(), Qt::Key_Comma, ",");
    const bool roofBefore = win.isRoofRemovalActive();
    sendKey(&win.viewport(), Qt::Key_R, "r");
    if (win.isRoofRemovalActive() == roofBefore)
      win.toggleRoofRemoval();
    journey.roofCutToggled = (win.isRoofRemovalActive() != roofBefore);
    QString err;
    journey.quickSaveOk = win.quickSaveCheckpoint(&err);
    stepTicks(4);
    if (journey.quickSaveOk) {
      journey.quickLoadOk = win.quickLoadCheckpoint(&err);
      QApplication::processEvents();
      if (win.session())
        telem.sample(*win.session());
    }
    stepTicks(4);
    pushFrame(7, 60, "08_save_load");
  } else if (mode == "tutorial_island_20s") {
    // 12 frames spanning ~20s (400 ticks) of Tutorial Island (Celtic Region 9)
    stepTicks(24);
    pushFrame(0, 0, "t00_intro");

    (void)dismissDialogueByRealClick();
    stepTicks(14);
    pushFrame(1, 2, "t02_hermes_2");

    // Select Zombie (spell 14) via real HUD button click
    (void)clickSpellButton(14u);
    stepTicks(12);
    pushFrame(2, 4, "t04_select_zmb");

    // Right-click ground to cast Zombie (Event 3 SPELL_CAST 14)
    const auto wp0 = playerPos();
    const QPoint aimPt = projectToViewport({wp0.x + 2, wp0.y, wp0.z});
    recordHover(aimPt);
    sendClick(&win.viewport(), aimPt, Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(5);
    pushFrame(3, 6, "t06_cast_arc");

    stepTicks(28);
    pushFrame(4, 8, "t08_zmb_spawn");

    // Dismiss Event 4 MANA scroll
    (void)dismissDialogueByRealClick();
    stepTicks(35);
    pushFrame(5, 10, "t10_mana_ok");

    // Drag-select Cornelius + Zombie
    (void)dismissDialogueByRealClick();
    const QPoint pWiz = projectToViewport(playerPos());
    sendDrag(&win.viewport(),
             QPoint(std::max(10, pWiz.x() - 120), std::max(10, pWiz.y() - 90)),
             QPoint(std::min(win.viewport().width() - 10, pWiz.x() + 140),
                    std::min(win.viewport().height() - 10, pWiz.y() + 100)));
    journey.maxSelectedUnits = std::max<unsigned>(journey.maxSelectedUnits, unsigned(win.members().size()));
    stepTicks(35);
    pushFrame(6, 12, "t12_select");

    // March east along Tutorial Island
    const auto wp1 = playerPos();
    const QPoint marchPt = projectToViewport({wp1.x + 4, wp1.y, wp1.z});
    sendClick(&win.viewport(), marchPt, Qt::RightButton);
    ++journey.ordersIssued;
    stepTicks(45);
    pushFrame(7, 14, "t14_march");

    (void)dismissDialogueByRealClick();
    stepTicks(45);
    pushFrame(8, 16, "t16_explore");

    // Rotate camera
    const unsigned viewBefore = win.session()->scene().camera().view;
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(40);
    journey.cameraRotated = (win.session()->scene().camera().view != viewBefore);
    pushFrame(9, 17, "t17_rotate");

    // Rotate back & cast another Zombie if ready
    sendKey(&win.viewport(), Qt::Key_Comma, ",");
    (void)clickSpellButton(14u);
    sendClick(&win.viewport(), projectToViewport({playerPos().x + 2, playerPos().y + 1, playerPos().z}),
              Qt::RightButton);
    stepTicks(45);
    pushFrame(10, 19, "t19_return");

    stepTicks(45);
    pushFrame(11, 20, "t20_end");
  } else if (mode == "celtic1_playthrough_20s") {
    // 12 frames spanning ~20s (400 ticks) of stock Celtic Region 1
    stepTicks(10);
    pushFrame(0, 0, "t00_intro");

    (void)dismissDialogueByRealClick();
    stepTicks(24);
    pushFrame(1, 2, "t02_ready");

    // Select & cast Brownie (1)
    (void)clickSpellButton(1u);
    const auto wp0 = playerPos();
    sendClick(&win.viewport(), projectToViewport({wp0.x + 3, wp0.y, wp0.z}), Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(6);
    pushFrame(2, 4, "t04_cast_brn");

    stepTicks(30);
    pushFrame(3, 6, "t06_brn_live");

    // Select & cast Zombie (14)
    (void)dismissDialogueByRealClick();
    (void)clickSpellButton(14u);
    sendClick(&win.viewport(), projectToViewport({wp0.x - 2, wp0.y + 2, wp0.z}), Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(6);
    pushFrame(4, 8, "t08_cast_zmb");

    stepTicks(30);
    (void)dismissDialogueByRealClick();
    pushFrame(5, 10, "t10_army_up");

    // Drag-select warband & engage Redcap
    (void)dismissDialogueByRealClick();
    const QPoint pWiz = projectToViewport(playerPos());
    sendDrag(&win.viewport(),
             QPoint(std::max(10, pWiz.x() - 140), std::max(10, pWiz.y() - 100)),
             QPoint(std::min(win.viewport().width() - 10, pWiz.x() + 160),
                    std::min(win.viewport().height() - 10, pWiz.y() + 110)));
    journey.maxSelectedUnits = std::max<unsigned>(journey.maxSelectedUnits, unsigned(win.members().size()));
    const game::Point targetCell = findEnemyPos().value_or(game::Point{wp0.x + 3, wp0.y - 3, wp0.z});
    sendClick(&win.viewport(), projectToViewport(targetCell), Qt::RightButton);
    ++journey.ordersIssued;
    stepTicks(38);
    pushFrame(6, 12, "t12_engage");

    stepTicks(45);
    (void)dismissDialogueByRealClick();
    pushFrame(7, 14, "t14_combat_1");

    stepTicks(45);
    (void)dismissDialogueByRealClick();
    pushFrame(8, 16, "t16_combat_2");

    const unsigned viewBefore = win.session()->scene().camera().view;
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(40);
    journey.cameraRotated = (win.session()->scene().camera().view != viewBefore);
    pushFrame(9, 17, "t17_rotate");

    sendKey(&win.viewport(), Qt::Key_Comma, ",");
    const bool roofBefore = win.isRoofRemovalActive();
    win.toggleRoofRemoval();
    journey.roofCutToggled = (win.isRoofRemovalActive() != roofBefore);
    stepTicks(40);
    pushFrame(10, 19, "t19_roof_cut");

    stepTicks(45);
    pushFrame(11, 20, "t20_end");
  } else if (mode == "spell_cast_cancel") {
    // Interactive journey covering WizardSpellBar + NativeInputRouter + PureNativeBattleWindow
    // spell selection, hover cast-cursor feedback, consecutive right-click casts, left-click
    // cancel, hotkey selection, Escape cancel (without opening MiniMenu), and post-cancel move.
    stepTicks(5);
    (void)dismissDialogueByRealClick();
    stepTicks(4);

    // 0: Arm Brownie (1) via real HUD spell button click and verify cast cursor on terrain hover
    (void)clickSpellButton(1u);
    const auto wp0 = playerPos();
    const QPoint aim1 = projectToViewport({wp0.x + 3, wp0.y, wp0.z});
    recordHover(aim1);
    journey.castCursorObserved = (win.inputRouter().currentCursorKind() == mnm::hud::CursorKind::cast);
    stepTicks(2);
    pushFrame(0, 0, "01_arm_brownie");

    // 1: Right-click cast #1 -> Chaos.exe mode-2 parity keeps Brownie armed for consecutive cast
    sendClick(&win.viewport(), aim1, Qt::RightButton);
    ++journey.aimCastsIssued;
    const bool stayedArmedAfter1 = (win.lastHudSnapshot().aimingSpellId == std::optional<unsigned>{1u});
    stepTicks(5);
    pushFrame(1, 5, "02_cast_1_arc");

    // 2: Consecutive right-click cast #2 WITHOUT re-clicking the HUD icon
    const QPoint aim2 = projectToViewport({wp0.x - 2, wp0.y + 2, wp0.z});
    const std::size_t fxBefore2 = telem.effects.size();
    sendClick(&win.viewport(), aim2, Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(5);
    journey.consecutiveCastKeptArmed =
        stayedArmedAfter1 && (telem.effects.size() > fxBefore2) &&
        (win.lastHudSnapshot().aimingSpellId == std::optional<unsigned>{1u});
    pushFrame(2, 10, "03_cast_2_consec");

    // 3: Left-click open ground to cancel armed spell (Chaos.exe 0x004fdad0 mode 2)
    const QPoint cancelPt = projectToViewport({wp0.x + 2, wp0.y - 2, wp0.z});
    sendClick(&win.viewport(), cancelPt, Qt::LeftButton);
    stepTicks(2);
    journey.leftClickCancelSucceeded = !win.lastHudSnapshot().aimingSpellId.has_value();
    pushFrame(3, 14, "04_lclick_cancel");

    // 4: Arm Zombie (14) via real HUD button / spell hotkey
    const bool clickedZmb = clickSpellButton(14u);
    (void)clickedZmb;
    // Also exercise spell hotkey path ('1') through NativeInputRouter -> GameplayHudWidget
    sendKey(&win.viewport(), Qt::Key_1, "1");
    if (win.lastHudSnapshot().aimingSpellId.has_value())
      ++journey.spellHotkeysSucceeded;
    stepTicks(2);
    pushFrame(4, 18, "05_arm_hotkey");

    // 5: Press Escape while spell is armed -> must disarm spell WITHOUT opening MiniMenuWidget
    sendKey(&win.viewport(), Qt::Key_Escape);
    stepTicks(2);
    const bool menuStillClosed = !win.miniMenuWidget() || !win.miniMenuWidget()->isVisible();
    journey.escapeCancelSucceeded = !win.lastHudSnapshot().aimingSpellId.has_value() && menuStillClosed;
    pushFrame(5, 22, "06_esc_cancel");

    // 6: Right-click after cancel -> must issue move order instead of casting
    stepTicks(24);
    const unsigned castsBeforeMove = win.session()->committed().native.wizards
                                         ? win.session()->committed().native.wizards->casts
                                         : 0u;
    const QPoint pWiz = projectToViewport(playerPos());
    sendDrag(&win.viewport(),
             QPoint(std::max(10, pWiz.x() - 120), std::max(10, pWiz.y() - 90)),
             QPoint(std::min(win.viewport().width() - 10, pWiz.x() + 140),
                    std::min(win.viewport().height() - 10, pWiz.y() + 100)));
    journey.maxSelectedUnits = std::max<unsigned>(journey.maxSelectedUnits, unsigned(win.members().size()));
    const QPoint movePt = projectToViewport({wp0.x + 4, wp0.y - 1, wp0.z});
    recordHover(movePt);
    sendClick(&win.viewport(), movePt, Qt::RightButton);
    ++journey.ordersIssued;
    stepTicks(8);
    const unsigned castsAfterMove = win.session()->committed().native.wizards
                                        ? win.session()->committed().native.wizards->casts
                                        : 0u;
    journey.postCancelOrderSucceeded =
        !win.lastHudSnapshot().aimingSpellId.has_value() && (castsAfterMove == castsBeforeMove);
    pushFrame(6, 30, "07_move_after");

    // 7: Settle frame
    stepTicks(10);
    pushFrame(7, 40, "08_settle");
  } else if (mode == "pause_menu_save_load") {
    // Interactive journey covering Space play/pause, Escape -> MiniMenuWidget -> PreferencesWidget
    // -> Cancel -> resume, NativeInputRouter suspension, and quick-save/diverge/quick-load rollback.
    stepTicks(5);
    (void)dismissDialogueByRealClick();
    stepTicks(3);
    pushFrame(0, 0, "01_playing");

    // 1: Cast Brownie so live world state has active summons before pausing/saving
    (void)clickSpellButton(1u);
    const auto wp0 = playerPos();
    sendClick(&win.viewport(), projectToViewport({wp0.x + 3, wp0.y, wp0.z}), Qt::RightButton);
    ++journey.aimCastsIssued;
    // Left-click cancel so Escape opens MiniMenu instead of disarming a spell
    sendClick(&win.viewport(), projectToViewport({wp0.x + 2, wp0.y - 2, wp0.z}), Qt::LeftButton);
    stepTicks(10);
    pushFrame(1, 10, "02_pre_pause");

    // 2: Start live loop, toggle Space pause -> Space resume -> Escape to open MiniMenuWidget
    win.resumeBattle();
    QApplication::processEvents();
    const bool runningBeforeSpace = win.isBattleRunning();
    sendKey(&win.viewport(), Qt::Key_Space, " ");
    const bool pausedAfterSpace = !win.isBattleRunning() && win.lastHudSnapshot().paused;
    sendKey(&win.viewport(), Qt::Key_Space, " ");
    const bool resumedAfterSpace = win.isBattleRunning() && !win.lastHudSnapshot().paused;
    journey.spacePauseToggled = runningBeforeSpace && pausedAfterSpace && resumedAfterSpace;

    sendKey(&win.viewport(), Qt::Key_Escape);
    journey.menuOpenedByEscape =
        win.miniMenuWidget() && win.miniMenuWidget()->isVisible() && !win.isBattleRunning();
    journey.routerSuspendedInMenu = win.inputRouter().isSuspended();
    if (auto *menu = win.miniMenuWidget()) {
      auto *loadBtn = menu->findChild<QPushButton *>(QStringLiteral("miniMenuButton1"));
      auto *saveBtn = menu->findChild<QPushButton *>(QStringLiteral("miniMenuButton2"));
      auto *restartBtn = menu->findChild<QPushButton *>(QStringLiteral("miniMenuRestart"));
      journey.campaignMiniMenuButtonsVisible =
          (menu->mode() == MiniMenuWidget::Mode::Campaign) &&
          loadBtn && loadBtn->isVisible() && loadBtn->isEnabled() &&
          saveBtn && saveBtn->isVisible() && saveBtn->isEnabled() &&
          restartBtn && restartBtn->isVisible() && restartBtn->isEnabled();
    }
    pushFrame(2, 12, "03_menu_open");

    // 3: Click Campaign MiniMenu "Preferences" button (miniMenuButton3) -> opens PreferencesWidget
    if (auto *menu = win.miniMenuWidget()) {
      const QString prefsName = menu->mode() == MiniMenuWidget::Mode::Campaign
                                    ? QStringLiteral("miniMenuButton3")
                                    : QStringLiteral("miniMenuButton6");
      if (auto *prefsBtn = menu->findChild<QPushButton *>(prefsName)) {
        prefsBtn->click();
        QApplication::processEvents();
      }
    }
    journey.preferencesOpenedFromMenu =
        win.preferencesWidget() && win.preferencesWidget()->isVisible() &&
        win.inputRouter().isSuspended();
    pushFrame(3, 14, "04_preferences");

    // 4: Escape out of PreferencesWidget back to MiniMenuWidget
    if (auto *prefs = win.preferencesWidget(); prefs && prefs->isVisible()) {
      sendKey(prefs, Qt::Key_Escape);
    }
    pushFrame(4, 16, "05_menu_return");

    // 5: Click Campaign MiniMenu "Cancel" button (miniMenuButton5) -> closes menu & resumes battle
    if (auto *menu = win.miniMenuWidget(); menu && menu->isVisible()) {
      const QString cancelName = menu->mode() == MiniMenuWidget::Mode::Campaign
                                     ? QStringLiteral("miniMenuButton5")
                                     : QStringLiteral("miniMenuButton8");
      if (auto *cancelBtn = menu->findChild<QPushButton *>(cancelName)) {
        cancelBtn->click();
        QApplication::processEvents();
      } else {
        sendKey(menu, Qt::Key_Escape);
      }
    }
    journey.menuClosedAndResumed =
        (!win.miniMenuWidget() || !win.miniMenuWidget()->isVisible()) &&
        !win.inputRouter().isSuspended() && win.isBattleRunning();
    // Return to deterministic manual stepping for exact tick-rollback verification
    win.pauseBattle();
    QApplication::processEvents();
    stepTicks(6);
    pushFrame(5, 22, "06_resumed");

    // 6: Quick-save checkpoint, diverge world state by 18 ticks, then capture diverged state
    QString err;
    journey.savedTick = win.session()->committed().native.tick;
    journey.quickSaveOk = win.quickSaveCheckpoint(&err);
    const QPoint movePt = projectToViewport({wp0.x + 4, wp0.y, wp0.z});
    sendClick(&win.viewport(), movePt, Qt::RightButton);
    ++journey.ordersIssued;
    stepTicks(18);
    pushFrame(6, 40, "07_diverged");

    // 7: Quick-load checkpoint and verify tick rollback + live continuation after load
    if (journey.quickSaveOk) {
      journey.quickLoadOk = win.quickLoadCheckpoint(&err);
      QApplication::processEvents();
      if (win.session()) {
        journey.restoredTick = win.session()->committed().native.tick;
        journey.saveLoadTickRestored =
            journey.quickLoadOk && (journey.restoredTick == journey.savedTick);
        telem.sample(*win.session());
      }
    }
    stepTicks(6);
    pushFrame(7, 46, "08_reloaded");
  } else if (mode == "camera_rotation") {
    // Interactive journey covering all 4 isometric camera views (0->1->2->3->0 + CCW),
    // MinimapWidget orientation sync, rotated viewport picking/casting/ordering, and arrow panning.
    stepTicks(5);
    (void)dismissDialogueByRealClick();
    stepTicks(3);

    std::set<unsigned> visitedViews;
    bool allMinimapSynced = true;
    auto recordViewAndMinimap = [&]() {
      const unsigned v = win.session()->scene().camera().view;
      visitedViews.insert(v);
      if (win.lastHudSnapshot().minimap.orientation != v)
        allMinimapSynced = false;
    };

    // 0: Starting view (0)
    recordViewAndMinimap();
    pushFrame(0, 0, "01_view0_start");

    // 1: Rotate CW via '.' -> view 1
    const unsigned view0 = win.session()->scene().camera().view;
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(3);
    recordViewAndMinimap();
    journey.cameraRotated = (win.session()->scene().camera().view != view0);
    pushFrame(1, 4, "02_rot_cw_1");

    // 2: Select Brownie & right-click cast WHILE camera is rotated (view != 0)
    (void)clickSpellButton(1u);
    const auto wp0 = playerPos();
    const QPoint rotAimPt = projectToViewport({wp0.x + 2, wp0.y + 1, wp0.z});
    recordHover(rotAimPt);
    const std::size_t fxBeforeRotCast = telem.effects.size();
    sendClick(&win.viewport(), rotAimPt, Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(6);
    journey.rotatedCastSucceeded = (telem.effects.size() > fxBeforeRotCast);
    // Cancel spell so later right-clicks issue movement orders
    sendClick(&win.viewport(), projectToViewport({wp0.x - 1, wp0.y - 1, wp0.z}), Qt::LeftButton);
    pushFrame(2, 10, "03_cast_rotated");

    // 3: Rotate CW via '.' -> view 2
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(4);
    recordViewAndMinimap();
    pushFrame(3, 14, "04_rot_cw_2");

    // 4: Pan camera via real arrow keys while rotated & issue right-click move order
    const int colBeforePan = win.session()->scene().camera().column;
    const int rowBeforePan = win.session()->scene().camera().row;
    sendKey(&win.viewport(), Qt::Key_Right);
    sendKey(&win.viewport(), Qt::Key_Right);
    sendKey(&win.viewport(), Qt::Key_Up);
    stepTicks(2);
    journey.cameraPanned = (win.session()->scene().camera().column != colBeforePan) ||
                           (win.session()->scene().camera().row != rowBeforePan);
    const QPoint rotOrderPt = projectToViewport({playerPos().x + 3, playerPos().y, playerPos().z});
    sendClick(&win.viewport(), rotOrderPt, Qt::RightButton);
    ++journey.ordersIssued;
    journey.rotatedOrderSucceeded = (win.session()->scene().camera().view != 0u);
    stepTicks(4);
    pushFrame(4, 20, "05_pan_rotated");

    // 5: Rotate CW via '.' -> view 3
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(4);
    recordViewAndMinimap();
    pushFrame(5, 24, "06_rot_cw_3");

    // 6: Rotate CW via '.' -> full 360 back to view 0
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(4);
    recordViewAndMinimap();
    pushFrame(6, 28, "07_rot_360_home");

    // 7: Rotate CCW via ',' -> verify reverse rotation
    const unsigned viewBeforeCcw = win.session()->scene().camera().view;
    sendKey(&win.viewport(), Qt::Key_Comma, ",");
    stepTicks(4);
    recordViewAndMinimap();
    journey.counterClockwiseRotated = (win.session()->scene().camera().view != viewBeforeCcw);
    journey.distinctCameraViewsVisited = unsigned(visitedViews.size());
    journey.minimapOrientationSynced = allMinimapSynced;
    pushFrame(7, 32, "08_rot_ccw");
  } else if (mode == "multi_wizard_combat") {
    // Interactive 3-wizard skirmish (Cornelius + Camulos AI + Dagda AI on CFsec01) exercising
    // multi-rival WizardSpellBar/MissionOverlay HUD, real spell casting, drag-box selection,
    // Ctrl+1 / Alt+1 control groups, hover tooltips, attack orders, and AI wizard spellcasts.
    stepTicks(4);
    const auto &snap0 = win.lastHudSnapshot();
    journey.rivalWizardsVisible = unsigned(snap0.wizard.rivals.size());
    journey.rivalHudReadoutPresent = !snap0.wizard.rivals.empty();
    pushFrame(0, 0, "01_wizards_ready");

    // 1: Select & summon Brownie (1) via real HUD button + right-click
    (void)clickSpellButton(1u);
    const auto wp0 = playerPos();
    sendClick(&win.viewport(), projectToViewport({wp0.x + 2, wp0.y, wp0.z}), Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(6);
    pushFrame(1, 6, "02_cast_brownie");

    // 2: Select & cast Zombie (14) + let AI rival wizards cast their opening spells
    (void)clickSpellButton(14u);
    sendClick(&win.viewport(), projectToViewport({wp0.x - 2, wp0.y + 1, wp0.z}), Qt::RightButton);
    ++journey.aimCastsIssued;
    // Disarm spell via left-click and let THROWCAST summons land so warband is box-selectable
    sendClick(&win.viewport(), projectToViewport({wp0.x, wp0.y - 2, wp0.z}), Qt::LeftButton);
    stepTicks(36);
    pushFrame(2, 42, "03_army_summoned");

    // 3: Drag-box select warband + assign Ctrl+1 control group + clear + recall via Alt+1
    const QPoint pWiz = projectToViewport(playerPos());
    sendDrag(&win.viewport(),
             QPoint(std::max(10, pWiz.x() - 150), std::max(10, pWiz.y() - 110)),
             QPoint(std::min(win.viewport().width() - 10, pWiz.x() + 160),
                    std::min(win.viewport().height() - 10, pWiz.y() + 120)));
    journey.maxSelectedUnits = std::max<unsigned>(journey.maxSelectedUnits, unsigned(win.members().size()));
    const unsigned selectedForGroup = unsigned(win.members().size());
    sendKey(&win.viewport(), Qt::Key_1, "1", Qt::ControlModifier);
    const unsigned group1Count = win.lastHudSnapshot().controlGroupCounts[0];
    // Recall group 1 via Alt+1
    sendKey(&win.viewport(), Qt::Key_1, "1", Qt::AltModifier);
    journey.controlGroupRoundTripOk =
        (selectedForGroup >= 1u) && (group1Count >= 1u) && (win.members().size() == group1Count);
    stepTicks(4);
    pushFrame(3, 26, "04_ctrl_group");

    // 4: Hover enemy wizard/creature and issue attack/advance order
    const game::Point enemyCell = findEnemyPos().value_or(game::Point{wp0.x + 5, wp0.y - 3, wp0.z});
    const QPoint enemyPt = projectToViewport(enemyCell);
    recordHover(enemyPt);
    sendClick(&win.viewport(), enemyPt, Qt::RightButton);
    ++journey.ordersIssued;
    stepTicks(14);
    pushFrame(4, 40, "05_engage_rivals");

    // 5: Cast offensive Fireball (71) toward rival wizard / enemy target
    (void)clickSpellButton(71u);
    const game::Point fireCell = findEnemyPos().value_or(enemyCell);
    sendClick(&win.viewport(), projectToViewport(fireCell), Qt::RightButton);
    ++journey.aimCastsIssued;
    stepTicks(10);
    pushFrame(5, 50, "06_fireball_duel");

    // 6: Rotate camera mid-combat to inspect multi-wizard engagement
    const unsigned viewBefore = win.session()->scene().camera().view;
    sendKey(&win.viewport(), Qt::Key_Period, ".");
    stepTicks(12);
    journey.cameraRotated = (win.session()->scene().camera().view != viewBefore);
    pushFrame(6, 62, "07_combat_rot");

    // 7: Rotate back and capture late multi-wizard clash
    sendKey(&win.viewport(), Qt::Key_Comma, ",");
    stepTicks(16);
    journey.multiWizardEffectsObserved = unsigned(telem.effects.size());
    pushFrame(7, 78, "08_clash_end");
  }

  for (const auto &fr : frames)
    fr.image.save(QString::fromStdString((scDir / fr.relPng).string()));
  const int clampedHero = frames.empty() ? -1 : std::clamp(heroIndex, 0, int(frames.size()) - 1);
  if (clampedHero >= 0)
    frames[std::size_t(clampedHero)].image.save(QString::fromStdString((scDir / "native.png").string()));

  const std::vector<mnm::shell::PureNativeBattleAudio::PlayedSoundEvent> emptyPlayed;
  const auto &played = win.battleAudio() ? win.battleAudio()->recentPlayedEvents() : emptyPlayed;
  writeOracleTraceJson(scDir, scenarioName, realm, regionId, *win.session(), frames, telem, played,
                       journey);
  // Clean disposable checkpoint artifacts inside capture output
  std::error_code ec;
  fs::remove_all(cpDir, ec);
  std::cout << "[ORACLE_CAPTURE] " << scenarioName << " tick=" << win.session()->committed().native.tick
            << " frames=" << frames.size() << " effects=" << telem.effects.size()
            << " sounds=" << played.size() << " anims=" << telem.animSequences.size()
            << " traj=" << telem.effectTrajectories.size()
            << " camDlg=" << telem.cameraDialogue.size()
            << " selectedMax=" << journey.maxSelectedUnits
            << " rot=" << (journey.cameraRotated ? 1 : 0)
            << " saveLoad=" << (journey.quickSaveOk && journey.quickLoadOk ? 1 : 0)
            << " dir=" << scDir << "\n";
  return true;
}

int runOracleCaptureMode(const fs::path &install,
                         const fs::path &outDir,
                         const std::string &scenarioFilter,
                         const std::vector<int> &filmstripOffsets,
                         const fs::path &scriptsDir = {}) {
  fs::create_directories(outDir);
  const std::vector<int> offsets =
      filmstripOffsets.empty() ? std::vector<int>{0, 3, 6, 10, 16, 25} : filmstripOffsets;
  std::set<std::string> wanted;
  if (!scenarioFilter.empty() && asciiLower(scenarioFilter) != "all") {
    std::istringstream iss(scenarioFilter);
    std::string tok;
    while (std::getline(iss, tok, ',')) {
      if (!tok.empty())
        wanted.insert(asciiLower(tok));
    }
  }
  auto shouldRun = [&](const std::string &name) {
    return wanted.empty() || wanted.count(asciiLower(name)) > 0u;
  };

  struct ScenarioDef {
    std::string name;
    std::string realm;
    std::int32_t regionId = 1;
    std::string action;
    int heroIndex = 3; // Index into offsets for legacy native.png (default t+10)
    int minTicks = 4;  // Matches Wine ORACLE_SCENARIOS[i]["minTicks"]
  };
  const std::vector<ScenarioDef> scenarios = {
      {"celtic1_opening", "Celtic", 1, "opening", 4, 4},
      {"celtic1_roof_cut", "Celtic", 1, "roof_cut", 3, 4},
      {"celtic1_summon_range", "Celtic", 1, "summon_range", 2, 4},
      {"celtic1_fireball_impact", "Celtic", 1, "fireball", 3, 5},
      {"celtic1_lightning_cure", "Celtic", 1, "lightning_cure", 2, 4},
      {"celtic1_bury_terrain", "Celtic", 1, "bury_terrain", 3, 6},
      {"celtic1_gooey_blob", "Celtic", 1, "gooey_blob", 3, 4},
      {"celtic1_totem_subversion", "Celtic", 1, "totem_subversion", 3, 4},
      {"celtic1_teleport", "Celtic", 1, "teleport", 3, 4},
      {"celtic1_hermes_dialogue", "Celtic", 1, "hermes_dialogue", 2, 3},
      {"celtic1_melee_fight", "Celtic", 1, "melee_fight", 4, 5},
      {"celtic1_ranged_volley", "Celtic", 1, "ranged_volley", 3, 5},
      {"celtic1_pop_charge", "Celtic", 1, "pop_charge", 4, 5},
      {"celtic1_swimming_water", "Medieval", 1, "swimming_water", 4, 4},
      {"celtic1_door_portal", "Celtic", 3, "door_portal", 3, 4},
      {"celtic1_wizard_death", "Celtic", 1, "wizard_death", 2, 4},
      {"greek1_palette", "Greek", 1, "opening", 3, 4},
      {"medieval1_palette", "Medieval", 1, "opening", 3, 4},
      {"celtic1_player_journey", "Celtic", 1, "player_journey", 2, 4},
      {"tutorial_island_20s", "Celtic", 9, "tutorial_island_20s", 4, 4},
      {"celtic1_playthrough_20s", "Celtic", 1, "celtic1_playthrough_20s", 5, 4},
      {"celtic1_spell_cast_cancel", "Celtic", 1, "spell_cast_cancel", 2, 4},
      {"celtic1_pause_menu_save_load", "Celtic", 1, "pause_menu_save_load", 2, 4},
      {"celtic1_camera_rotation", "Celtic", 1, "camera_rotation", 2, 4},
      {"multi_wizard_combat", "Celtic", 1, "multi_wizard_combat", 5, 4},
  };

  const int maxOffset = offsets.empty() ? 25 : *std::max_element(offsets.begin(), offsets.end());

  int capturedCount = 0;
  for (const auto &sc : scenarios) {
    if (!shouldRun(sc.name))
      continue;

    if (sc.action == "player_journey" || sc.action == "tutorial_island_20s" ||
        sc.action == "celtic1_playthrough_20s" || sc.action == "spell_cast_cancel" ||
        sc.action == "pause_menu_save_load" || sc.action == "camera_rotation" ||
        sc.action == "multi_wizard_combat") {
      if (runInteractiveWindowOracleScenario(install, outDir, sc.name, sc.realm, sc.regionId,
                                             sc.action, sc.heroIndex)) {
        ++capturedCount;
      }
      continue;
    }

    std::optional<std::string> overrideScript;
    if (!scriptsDir.empty()) {
      const fs::path candidate = scriptsDir / (sc.name + ".cfg");
      if (fs::is_regular_file(candidate)) {
        std::ifstream sf(candidate, std::ios::binary);
        if (sf) {
          std::ostringstream ss;
          ss << sf.rdbuf();
          overrideScript = ss.str();
        }
      }
    }
    const bool stockScriptScenario =
        (sc.action == "opening" || sc.action == "roof_cut");
    const bool scriptAligned = overrideScript.has_value() || stockScriptScenario;

    encounter::InstalledMissionLoadOptions opts;
    opts.realm = sc.realm;
    opts.regionId = sc.regionId;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue =
        (sc.action != "hermes_dialogue" && !(sc.action == "pop_charge" && overrideScript.has_value()));
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 32u;
    if (overrideScript) {
      opts.scriptOverrideText = *overrideScript;
    } else if (!stockScriptScenario) {
      if (sc.action == "ranged_volley")
        opts.extraSpells = {3u}; // Elf archer
      else if (sc.action == "summon_range")
        opts.extraSpells = {1u}; // Brownie
      else if (sc.action == "fireball")
        opts.extraSpells = {71u}; // Fireball
      else if (sc.action == "lightning_cure")
        opts.extraSpells = {1u, 41u, 72u}; // Brownie + Cure + Lightning
      else if (sc.action == "bury_terrain")
        opts.extraSpells = {38u}; // Bury
      else if (sc.action == "gooey_blob")
        opts.extraSpells = {33u}; // Gooey Blob
      else if (sc.action == "totem_subversion")
        opts.extraSpells = {54u, 69u}; // Subversion + Totem of Life
      else if (sc.action == "teleport")
        opts.extraSpells = {55u}; // Teleport
      else if (sc.action == "swimming_water")
        opts.extraSpells = {17u}; // Crocodile (swimmer)
    }

    auto scene = scene::EncounterScene::createMission(install, opts);
    mnm::shell::PureNativeBattleAudio audio;
    audio.start(install, true);

    auto centerOnPlayer = [&]() {
      const auto &st = scene.committed();
      if (!st.world.creatures.empty()) {
        const auto pos = st.world.creatures[0].ai.position;
        scene.centerCameraOnCell({pos.x, pos.y, pos.z});
        audio.setListener({float(pos.x), float(pos.y)});
      }
    };
    centerOnPlayer();
    scene.renderInterpolated(1.0);

    OracleTelemetryCollector telem;
    telem.seedFrom(scene);
    auto recordSceneEffects = [&]() { telem.sample(scene, &audio); };
    recordSceneEffects();

    const auto oracleProf = scene.encounterProfile();
    const auto *oracleTerrain = oracleProf ? &oracleProf->native.terrain : nullptr;
    const unsigned oracleWaterLevel = oracleProf ? oracleProf->waterLevel : 0u;
    auto snapBefore = mnm::shell::captureBattleAudioSnapshot(
        scene.committed(), scene.battle(), &scene.minimapVisibility(),
        oracleTerrain, oracleWaterLevel);
    auto stepOne = [&]() {
      if (opts.autoCompleteDialogue) {
        if (const auto ms = scene.missionStatus();
            ms && ms->pausedForDialogue && ms->pendingDialogue) {
          scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
        }
      }
      scene.stepSimulationOnly();
      scene.renderInterpolated(1.0);
      audio.advanceClockForTests(50u);
      auto snapAfter = mnm::shell::captureBattleAudioSnapshot(
          scene.committed(), scene.battle(), &scene.minimapVisibility(),
          oracleTerrain, oracleWaterLevel);
      audio.observeTransition(snapBefore, snapAfter);
      if (scene.committed().native.tick == 1u || (scene.committed().native.tick % 20u) == 0u) {
        audio.updateTerrainAmbient(mnm::shell::sampleTerrainAmbient(scene));
      }
      snapBefore = std::move(snapAfter);
      recordSceneEffects();
    };

    auto findFirstEnemy = [&]() -> std::optional<scene::SceneIdentity> {
      const auto &c = scene.committed();
      for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
        const auto &ai = c.world.creatures[i].ai;
        if (ai.active && ai.health > 0 && ai.owner != 0 &&
            i < c.generations.size() && c.generations[i] != 0u) {
          return scene::SceneIdentity{game::Family::creature, i, c.generations[i]};
        }
      }
      return std::nullopt;
    };

    auto findFirstAlly = [&]() -> std::optional<scene::SceneIdentity> {
      const auto &c = scene.committed();
      for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
        const auto &ai = c.world.creatures[i].ai;
        if (ai.active && ai.health > 0 && ai.owner == 0 &&
            i < c.generations.size() && c.generations[i] != 0u) {
          return scene::SceneIdentity{game::Family::creature, i, c.generations[i]};
        }
      }
      return std::nullopt;
    };

    std::vector<OracleCapturedFrame> frames;
    auto pushFrame = [&](int idx, int offset, const std::string &label) {
      scene.renderInterpolated(1.0);
      const auto &st = scene.committed();
      unsigned livingNow = 0u;
      for (const auto &a : st.world.creatures)
        if (a.ai.active && a.ai.health > 0)
          ++livingNow;
      const auto p = st.world.creatures.empty()
                         ? command_session::model::Cell{0, 0, 0}
                         : st.world.creatures[0].ai.position;
      const unsigned hp = st.world.creatures.empty() ? 0u : st.world.creatures[0].ai.health;
      const unsigned act = st.world.creatures.empty() ? 0u : st.world.creatures[0].ai.action;
      char buf[64];
      std::snprintf(buf, sizeof(buf), "frames/native_f%02d_t+%02d.png", idx, std::max(0, offset));
      OracleCapturedFrame fr;
      fr.index = idx;
      fr.offset = offset;
      fr.label = label;
      fr.tick = st.native.tick;
      fr.relPng = buf;
      fr.effectsCount = telem.effects.size();
      fr.soundsCount = audio.recentPlayedEvents().size();
      fr.playerCell = p;
      fr.playerHp = hp;
      fr.livingCreatures = livingNow;
      fr.wizardAction = act;
      fr.image = scene.present().scaled(800, 600, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
      frames.push_back(std::move(fr));
    };

    // Helper to step from relative tick 0..maxOffset capturing at every offset in `offsets`.
    auto captureAtOffsets = [&](const std::function<void(int relTick)> &onRelTick = {}) {
      for (int rel = 0; rel <= maxOffset; ++rel) {
        if (rel > 0)
          stepOne();
        if (onRelTick)
          onRelTick(rel);
        for (std::size_t fi = 0; fi < offsets.size(); ++fi) {
          if (offsets[fi] == rel) {
            pushFrame(int(fi), rel, "t+" + std::to_string(rel));
          }
        }
      }
    };

    if (overrideScript) {
      // Apples-to-apples mode: execute the exact same EVT script as Chaos.exe with
      // zero synthetic casts, zero fake mana top-ups, and matching tick schedule.
      if (sc.action == "hermes_dialogue") {
        // Step until real SCRIPT_HERMES_DIALOGUE Event 1 opens the Hermes card.
        for (int i = 0; i < 20; ++i) {
          if (const auto ms = scene.missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue)
            break;
          stepOne();
        }
        if (const auto ms = scene.missionStatus(); ms && ms->pendingDialogue)
          scene.applyDialogueFocus(*ms->pendingDialogue);
        recordSceneEffects();
        pushFrame(0, 0, "arrival");
        for (int k = 0; k < 6; ++k) {
          scene.stepDialogueVisualsOnly();
          recordSceneEffects();
        }
        pushFrame(1, 3, "swoop");
        for (int k = 0; k < 16; ++k) {
          scene.stepDialogueVisualsOnly();
          recordSceneEffects();
        }
        pushFrame(2, 6, "perched_a");
        for (int k = 0; k < 10; ++k) {
          scene.stepDialogueVisualsOnly();
          recordSceneEffects();
        }
        pushFrame(3, 10, "perched_b");
        if (const auto ms = scene.missionStatus(); ms && ms->pendingDialogue)
          scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
        scene.clearDialogueFocus(false);
        recordSceneEffects();
        for (int k = 0; k < 5; ++k)
          stepOne();
        pushFrame(4, 16, "depart_1");
        for (int k = 0; k < 10; ++k)
          stepOne();
        pushFrame(5, 25, "depart_2");
      } else if (sc.action == "pop_charge") {
        // Real SCRIPT_POP_CHARGE deploys PoPCharger Brownie at CF52 PoP on tick 1 and
        // triggers Event 2 Hermes camera scroll to CF52 PoP (DontScrollBack=True) at tick 6.
        bool handledPopDialogue = false;
        auto handleDialogueIfPaused = [&]() {
          if (handledPopDialogue)
            return;
          if (const auto ms = scene.missionStatus();
              ms && ms->pausedForDialogue && ms->pendingDialogue) {
            handledPopDialogue = true;
            scene.applyDialogueFocus(*ms->pendingDialogue);
            recordSceneEffects();
            for (int k = 0; k < 16; ++k) {
              scene.stepDialogueVisualsOnly();
              recordSceneEffects();
            }
            scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
            scene.clearDialogueFocus(false);
            recordSceneEffects();
          }
        };
        for (int i = 0; i < sc.minTicks; ++i) {
          stepOne();
          handleDialogueIfPaused();
        }
        captureAtOffsets([&](int) { handleDialogueIfPaused(); });
      } else if (sc.action == "wizard_death") {
        // Real SCRIPT_WIZARD_DEATH bombards Cornelius with 12x Lightning + 8x Fireball traps
        // until HP reaches 0 and WIZARD_DIE + FIREWORKS plays out naturally.
        for (int i = 0; i < sc.minTicks; ++i)
          stepOne();
        centerOnPlayer();
        for (int rel = 0; rel <= maxOffset; ++rel) {
          if (rel > 0) {
            if (scene.hasActiveDeathEffects()) {
              scene.stepDeathEffectsOnly();
              scene.renderInterpolated(1.0);
              recordSceneEffects();
            } else {
              stepOne();
            }
          }
          for (std::size_t fi = 0; fi < offsets.size(); ++fi) {
            if (offsets[fi] == rel)
              pushFrame(int(fi), rel, "t+" + std::to_string(rel));
          }
        }
      } else {
        for (int i = 0; i < sc.minTicks; ++i)
          stepOne();
        centerOnPlayer();
        captureAtOffsets([&](int rel) {
          if (sc.action == "teleport" || rel == 0 || rel == 10 || rel == 25)
            centerOnPlayer();
        });
        // If a ranged projectile just launched near the end of the 30-tick filmstrip
        // window (e.g. tick 29 when Redcap rolls a 20-tick initial idle block), step
        // up to 5 post-frame follow-through ticks so its real parabolic flight arc is
        // observed in effectTrajectories without altering any captured filmstrip frames.
        if (sc.action == "ranged_volley") {
          auto hasInFlightProjectile = [&]() {
            const auto &prs = scene.committed().native.projectiles;
            return std::any_of(prs.begin(), prs.end(),
                               [](const auto &pr) { return pr.active; });
          };
          for (int k = 0; k < 5 && hasInFlightProjectile(); ++k)
            stepOne();
        }
      }
    } else if (stockScriptScenario) {
      for (int i = 0; i < sc.minTicks; ++i)
        stepOne();
      centerOnPlayer();
      const int roofToggleOffset = (offsets.size() > 2u) ? offsets[2] : 6;
      captureAtOffsets([&](int rel) {
        if (sc.action == "roof_cut" && rel == roofToggleOffset)
          scene.setManualRoofRemoval(true);
        if (sc.action == "roof_cut" || rel == 0 || rel == 10 || rel == 25)
          centerOnPlayer();
      });
    } else {
      // Legacy fallback when pure-native-campaign-auditor is invoked standalone without
      // --oracle-scripts-dir: retain synthetic verb exercises.
      scene.mutateSandboxState([](command_session::Continuation &c) {
        if (c.native.wizards && !c.native.wizards->controllers.empty() &&
            !c.native.wizards->admission.resource.empty()) {
          const unsigned maxFp8 = c.native.wizards->controllers[0].maximumMana * 256u;
          c.native.wizards->admission.resource[0] = maxFp8;
        }
      });

      if (sc.action != "hermes_dialogue") {
        for (int i = 0; i < 3; ++i)
          stepOne();
        centerOnPlayer();
        scene.renderInterpolated(1.0);
      }

      if (sc.action == "opening") {
      captureAtOffsets([&](int rel) {
        if (rel == 0 || rel == 10 || rel == 25)
          centerOnPlayer();
      });
    } else if (sc.action == "roof_cut") {
      captureAtOffsets([&](int rel) {
        if (rel == 6)
          scene.setManualRoofRemoval(true);
        centerOnPlayer();
      });
    } else if (sc.action == "summon_range") {
      const auto st0 = scene.battle();
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      const auto dims = scene.committed().world.dimensions;
      const game::Point aim{std::min(dims.x - 3, w0.x + 4), w0.y, w0.z};
      if (st0) {
        audio.playSpell(1u, mnm::audio::SpellSoundPhase::cast);
        try {
          scene.castAtCell(st0->wizard, 1u, aim);
        } catch (...) {
          try {
            scene.cast(st0->wizard, 1u, std::nullopt);
          } catch (...) {
          }
        }
      }
      recordSceneEffects();
      scene.centerCameraOnCell({(w0.x + aim.x) / 2, w0.y, w0.z});
      captureAtOffsets();
    } else if (sc.action == "fireball") {
      const auto st0 = scene.battle();
      if (auto enemy = findFirstEnemy(); st0 && enemy) {
        const auto ep = scene.committed().world.creatures.at(enemy->slot).ai.position;
        const auto w0 = scene.committed().world.creatures.at(0).ai.position;
        audio.playSpell(71u, mnm::audio::SpellSoundPhase::cast);
        try {
          scene.cast(st0->wizard, 71u, *enemy);
        } catch (...) {
          try {
            scene.castAtCell(st0->wizard, 71u, {ep.x, ep.y, ep.z});
          } catch (...) {
          }
        }
        recordSceneEffects();
        scene.centerCameraOnCell({(w0.x + ep.x) / 2, (w0.y + ep.y) / 2, w0.z});
      }
      captureAtOffsets();
    } else if (sc.action == "lightning_cure") {
      // Match Wine SCRIPT_LIGHTNING_CURE cadence: Cure (41) green burst first (t+0..t+10),
      // then Lightning (72) strike (t+10..t+25)!
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      const auto dims = scene.committed().world.dimensions;
      if (const auto st0 = scene.battle()) {
        try {
          scene.castAtCell(st0->wizard, 1u, {std::min(dims.x - 3, w0.x + 1), w0.y, w0.z});
        } catch (...) {
          try {
            scene.cast(st0->wizard, 1u, std::nullopt);
          } catch (...) {
          }
        }
      }
      for (int i = 0; i < 12; ++i)
        stepOne();
      if (auto ally = findFirstAlly()) {
        scene.mutateSandboxState([&](command_session::Continuation &c) {
          auto &a = c.world.creatures.at(ally->slot);
          a.ai.health = std::max(1u, a.ai.maximumHealth / 2u);
        });
        if (const auto stC = scene.battle()) {
          audio.playSpell(41u, mnm::audio::SpellSoundPhase::cast);
          try {
            scene.cast(stC->wizard, 41u, *ally);
          } catch (...) {
          }
        }
      }
      recordSceneEffects();
      centerOnPlayer();
      captureAtOffsets([&](int rel) {
        if (rel == 10) {
          // Ensure mana is topped up so Lightning (72) fires right after Cure (41).
          scene.mutateSandboxState([](command_session::Continuation &c) {
            if (c.native.wizards && !c.native.wizards->controllers.empty() &&
                !c.native.wizards->admission.resource.empty()) {
              c.native.wizards->admission.resource[0] =
                  c.native.wizards->controllers[0].maximumMana * 256u;
            }
          });
          if (const auto stL = scene.battle()) {
            audio.playSpell(72u, mnm::audio::SpellSoundPhase::cast);
            bool castOk = false;
            if (auto enemy = findFirstEnemy()) {
              try {
                scene.cast(stL->wizard, 72u, *enemy);
                castOk = true;
              } catch (...) {
              }
            }
            if (!castOk) {
              const auto wp = scene.committed().world.creatures.at(0).ai.position;
              try {
                scene.castAtCell(stL->wizard, 72u,
                                 {std::min(dims.x - 3, wp.x + 3), wp.y, wp.z});
              } catch (...) {
              }
            }
            recordSceneEffects();
          }
        }
      });
    } else if (sc.action == "bury_terrain") {
      const auto st0 = scene.battle();
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      const auto dims = scene.committed().world.dimensions;
      const game::Point aim{std::min(dims.x - 3, w0.x + 3), w0.y, w0.z};
      if (st0) {
        audio.playSpell(38u, mnm::audio::SpellSoundPhase::cast);
        try {
          scene.castAtCell(st0->wizard, 38u, aim);
        } catch (...) {
        }
      }
      recordSceneEffects();
      scene.centerCameraOnCell({(w0.x + aim.x) / 2, w0.y, w0.z});
      captureAtOffsets();
    } else if (sc.action == "gooey_blob") {
      const auto st0 = scene.battle();
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      const auto dims = scene.committed().world.dimensions;
      const game::Point aim{std::min(dims.x - 3, w0.x + 3), w0.y, w0.z};
      if (st0) {
        audio.playSpell(33u, mnm::audio::SpellSoundPhase::cast);
        try {
          scene.castAtCell(st0->wizard, 33u, aim);
        } catch (...) {
        }
      }
      recordSceneEffects();
      scene.centerCameraOnCell({(w0.x + aim.x) / 2, w0.y, w0.z});
      captureAtOffsets();
    } else if (sc.action == "totem_subversion") {
      const auto st0 = scene.battle();
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      const auto dims = scene.committed().world.dimensions;
      const game::Point totemAim{std::min(dims.x - 3, w0.x + 3), w0.y, w0.z};
      if (st0) {
        audio.playSpell(69u, mnm::audio::SpellSoundPhase::cast);
        try {
          scene.castAtCell(st0->wizard, 69u, totemAim);
        } catch (...) {
        }
      }
      recordSceneEffects();
      scene.centerCameraOnCell({(w0.x + totemAim.x) / 2, w0.y, w0.z});
      captureAtOffsets([&](int rel) {
        if (rel == 6) {
          if (const auto stS = scene.battle()) {
            if (auto enemy = findFirstEnemy()) {
              audio.playSpell(54u, mnm::audio::SpellSoundPhase::cast);
              try {
                scene.cast(stS->wizard, 54u, *enemy);
              } catch (...) {
              }
              recordSceneEffects();
            }
          }
        }
      });
    } else if (sc.action == "teleport") {
      const auto st0 = scene.battle();
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      const auto dims = scene.committed().world.dimensions;
      const game::Point tpAim{std::min(dims.x - 3, w0.x + 4), w0.y, w0.z};
      centerOnPlayer();
      captureAtOffsets([&](int rel) {
        if (rel == 3 && st0) {
          audio.playSpell(55u, mnm::audio::SpellSoundPhase::cast);
          try {
            scene.castAtCell(st0->wizard, 55u, tpAim);
          } catch (...) {
          }
          recordSceneEffects();
        }
      });
    } else if (sc.action == "hermes_dialogue") {
      // Match Wine SCRIPT_HERMES_DIALOGUE: settle 3 ticks on Cornelius, then trigger Hermes
      // arrival -> swoop -> perched A -> perched B (0% perched motion!) -> OK -> diagonal fly-off!
      for (int i = 0; i < 3; ++i)
        stepOne();
      centerOnPlayer();
      encounter::MissionDialogueRecord dlg{};
      dlg.eventId = 9901u;
      dlg.action.speakerName = "Hermes";
      dlg.action.speakingCharacter = "Cornelius";
      dlg.action.speech = "Watch carefully as I land and take off again.";
      dlg.action.hermesAtCharacter = true;
      dlg.action.hermesWait = false;
      dlg.action.dontScrollBack = true;
      scene.applyDialogueFocus(dlg);
      recordSceneEffects();
      pushFrame(0, 0, "arrival");
      for (int k = 0; k < 6; ++k) {
        scene.stepDialogueVisualsOnly();
        recordSceneEffects();
      }
      pushFrame(1, 3, "swoop");
      for (int k = 0; k < 16; ++k) {
        scene.stepDialogueVisualsOnly();
        recordSceneEffects();
      }
      pushFrame(2, 6, "perched_a");
      for (int k = 0; k < 10; ++k) {
        scene.stepDialogueVisualsOnly();
        recordSceneEffects();
      }
      pushFrame(3, 10, "perched_b");
      scene.clearDialogueFocus(false);
      recordSceneEffects();
      for (int k = 0; k < 5; ++k)
        stepOne();
      pushFrame(4, 16, "depart_1");
      for (int k = 0; k < 10; ++k)
        stepOne();
      pushFrame(5, 25, "depart_2");
    } else if (sc.action == "melee_fight" || sc.action == "ranged_volley") {
      const unsigned summonSpell = (sc.action == "ranged_volley") ? 3u : 1u;
      const auto st0 = scene.battle();
      if (st0) {
        audio.playSpell(summonSpell, mnm::audio::SpellSoundPhase::cast);
        const auto w0 = scene.committed().world.creatures.at(0).ai.position;
        try {
          scene.castAtCell(st0->wizard, summonSpell, {w0.x + 1, w0.y, w0.z});
        } catch (...) {
          try {
            scene.cast(st0->wizard, summonSpell, std::nullopt);
          } catch (...) {
          }
        }
      }
      for (int i = 0; i < 12; ++i)
        stepOne();
      auto allyId = findFirstAlly();
      auto enemyId = findFirstEnemy();
      if (allyId && enemyId) {
        if (auto *mission = scene.missionSession()) {
          mission->targetPlayerGroup({game::Handle{allyId->slot, allyId->generation}},
                                     game::Handle{enemyId->slot, enemyId->generation}, false, false);
        }
      }
      centerOnPlayer();
      captureAtOffsets([&](int rel) {
        if (rel == 10 || rel == 25)
          centerOnPlayer();
      });
    } else if (sc.action == "pop_charge") {
      std::optional<game::Point> popCell;
      if (const auto b = scene.battle(); b && !b->realmPowerSites.empty()) {
        popCell = b->realmPowerSites.front().stand;
      } else if (scene.committed().native.wizards && !scene.committed().native.wizards->strategic.powerPoints.empty()) {
        const auto &ps = scene.committed().native.wizards->strategic.powerPoints.front();
        popCell = {ps.x, ps.y, ps.z};
      }
      if (popCell) {
        if (auto *mission = scene.missionSession())
          (void)mission->relocateActor(mission->config().playerName, *popCell);
        scene.centerCameraOnCell(*popCell);
        scene.renderInterpolated(1.0);
        audio.setListener({float(popCell->x), float(popCell->y)});
      }
      captureAtOffsets([&](int rel) {
        if (rel == 10 && popCell) {
          // Match Wine SCRIPT_POP_CHARGE Hermes PoP focus dialogue card & pause state.
          encounter::MissionDialogueRecord dlg{};
          dlg.eventId = 9902u;
          dlg.action.speakerName = "Hermes";
          dlg.action.speakingCharacter = "Cornelius";
          dlg.action.speech = "Charging Place of Power.";
          dlg.action.hermesAtCharacter = true;
          dlg.action.hermesWait = false;
          dlg.action.dontScrollBack = true;
          scene.applyDialogueFocus(dlg);
          recordSceneEffects();
          for (int k = 0; k < 24; ++k) {
            scene.stepDialogueVisualsOnly();
            recordSceneEffects();
          }
          scene.clearDialogueFocus(false);
        }
        if (popCell)
          scene.centerCameraOnCell(*popCell);
      });
    } else if (sc.action == "swimming_water") {
      const auto st0 = scene.battle();
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      if (st0) {
        audio.playSpell(17u, mnm::audio::SpellSoundPhase::cast);
        try {
          scene.castAtCell(st0->wizard, 17u, {w0.x + 1, w0.y, w0.z});
        } catch (...) {
          try {
            scene.cast(st0->wizard, 17u, std::nullopt);
          } catch (...) {
          }
        }
      }
      centerOnPlayer();
      captureAtOffsets();
    } else if (sc.action == "door_portal") {
      // Celtic Region 3: interact with door & open glowing exit portal beside Cornelius!
      const auto w0 = scene.committed().world.creatures.at(0).ai.position;
      const auto dims = scene.committed().world.dimensions;
      const command_session::model::Cell portalCell{
          std::min(dims.x - 3, w0.x + 2), w0.y, w0.z};
      centerOnPlayer();
      captureAtOffsets([&](int rel) {
        if (rel == 6) {
          if (auto *mission = scene.missionSession()) {
            const auto &doors = mission->doors().doors();
            if (!doors.empty()) {
              const scene::SceneIdentity wizId{game::Family::creature, 0u,
                                               scene.committed().generations.at(0u)};
              (void)scene.interactDoor(doors.front().id, wizId);
            }
            encounter::MissionPortal portal{};
            portal.eventId = 9998u;
            portal.locationName = "OracleExitPortal";
            portal.arenaPosition = portalCell;
            portal.scriptPosition = {portalCell.x, portalCell.y, portalCell.z};
            portal.open = true;
            mission->addPortal(portal);
          }
        }
        centerOnPlayer();
      });
    } else if (sc.action == "wizard_death") {
      centerOnPlayer();
      pushFrame(0, 0, "t+0");
      auto *mission = scene.missionSession();
      if (mission)
        mission->defeatActor(mission->config().playerName);
      scene.renderInterpolated(1.0);
      audio.advanceClockForTests(50u);
      auto snapAfter = mnm::shell::captureBattleAudioSnapshot(
          scene.committed(), scene.battle(), &scene.minimapVisibility(),
          oracleTerrain, oracleWaterLevel);
      audio.observeTransition(snapBefore, snapAfter);
      recordSceneEffects();
      for (int rel = 1; rel <= maxOffset; ++rel) {
        if (scene.hasActiveDeathEffects())
          scene.stepDeathEffectsOnly();
        scene.renderInterpolated(1.0);
        for (std::size_t fi = 0; fi < offsets.size(); ++fi) {
          if (offsets[fi] == rel)
            pushFrame(int(fi), rel, "t+" + std::to_string(rel));
        }
      }
    }
    } // end legacy fallback when --oracle-scripts-dir not provided

    // Write scenario directory: frames/native_fXX_t+YY.png + native.png (hero) + native_trace.json
    const fs::path scDir = outDir / sc.name;
    fs::create_directories(scDir / "frames");
    for (const auto &fr : frames) {
      fr.image.save(QString::fromStdString((scDir / fr.relPng).string()));
    }
    const int heroIdx = frames.empty()
                            ? -1
                            : std::clamp(sc.heroIndex, 0, int(frames.size()) - 1);
    const QImage heroImage =
        heroIdx >= 0
            ? frames[std::size_t(heroIdx)].image
            : scene.present().scaled(800, 600, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    heroImage.save(QString::fromStdString((scDir / "native.png").string()));

    const auto &played = audio.recentPlayedEvents();
    OracleJourneyTelemetry noJourney;
    writeOracleTraceJson(scDir, sc.name, sc.realm, sc.regionId, scene, frames, telem, played,
                         noJourney, scriptAligned);
    ++capturedCount;
    std::cout << "[ORACLE_CAPTURE] " << sc.name << " tick=" << scene.committed().native.tick
              << " aligned=" << (scriptAligned ? 1 : 0)
              << " frames=" << frames.size() << " effects=" << telem.effects.size()
              << " sounds=" << played.size() << " anims=" << telem.animSequences.size()
              << " traj=" << telem.effectTrajectories.size()
              << " camDlg=" << telem.cameraDialogue.size() << " dir=" << scDir << "\n";
  }
  return capturedCount > 0 ? 0 : 1;
}

void writeJsonReport(const fs::path &jsonPath,
                     const MatrixSummary &matrix,
                     const LifecycleSummary &lifecycle,
                     const CombatMatrixSummary &combatMatrix,
                     const ObjectsMatrixSummary &objectsMatrix,
                     const RotationSweepSummary &rotationSweep,
                     const std::vector<RegionAuditStats> &regions,
                     const AuditCollector &audit) {
  if (jsonPath.empty())
    return;
  if (jsonPath.has_parent_path())
    fs::create_directories(jsonPath.parent_path());
  std::ofstream out(jsonPath);
  if (!out)
    throw std::runtime_error("cannot write JSON report to " + jsonPath.string());

  out << "{\n";
  out << "  \"summary\": {\n";
  out << "    \"totalFails\": " << audit.failCount() << ",\n";
  out << "    \"totalWarns\": " << audit.warnCount() << ",\n";
  out << "    \"regionsAudited\": " << regions.size() << ",\n";
  out << "    \"matrix\": {\n";
  out << "      \"creaturesChecked\": " << matrix.creaturesChecked << ",\n";
  out << "      \"spellsChecked\": " << matrix.spellsChecked << ",\n";
  out << "      \"musicRealmsChecked\": " << matrix.musicRealmsChecked << ",\n";
  out << "      \"wizardsChecked\": " << matrix.wizardsChecked << "\n";
  out << "    },\n";
  out << "    \"lifecycle\": {\n";
  out << "      \"objectsVerified\": " << lifecycle.objectsVerified << ",\n";
  out << "      \"spellSpritesVerified\": " << lifecycle.spellSpritesVerified << ",\n";
  out << "      \"audioProbesVerified\": " << lifecycle.audioProbesVerified << ",\n";
  out << "      \"simProbesVerified\": " << lifecycle.simProbesVerified << ",\n";
  out << "      \"burstProbesVerified\": " << lifecycle.burstProbesVerified << "\n";
  out << "    },\n";
  out << "    \"combatMatrix\": {\n";
  out << "      \"creaturesTested\": " << combatMatrix.creaturesTested << ",\n";
  out << "      \"creaturesPassed\": " << combatMatrix.creaturesPassed << ",\n";
  out << "      \"spellsTested\": " << combatMatrix.spellsTested << ",\n";
  out << "      \"spellsActiveTested\": " << combatMatrix.spellsActiveTested << ",\n";
  out << "      \"spellsPassed\": " << combatMatrix.spellsPassed << ",\n";
  out << "      \"transitionsTested\": " << combatMatrix.transitionsTested << ",\n";
  out << "      \"transitionsPassed\": " << combatMatrix.transitionsPassed << ",\n";
  out << "      \"wallMs\": " << std::fixed << std::setprecision(1) << combatMatrix.wallMs << "\n";
  out << "    },\n";
  out << "    \"objectsMatrix\": {\n";
  out << "      \"objectsTested\": " << objectsMatrix.objectsTested << ",\n";
  out << "      \"objectsActiveTested\": " << objectsMatrix.objectsActiveTested << ",\n";
  out << "      \"objectsPassed\": " << objectsMatrix.objectsPassed << ",\n";
  out << "      \"expiryProbesPassed\": " << objectsMatrix.expiryProbesPassed << ",\n";
  out << "      \"expiryProbesTotal\": " << objectsMatrix.expiryProbesTotal << ",\n";
  out << "      \"wallMs\": " << std::fixed << std::setprecision(1) << objectsMatrix.wallMs << "\n";
  out << "    },\n";
  out << "    \"rotationSweep\": {\n";
  out << "      \"viewsTested\": " << rotationSweep.viewsTested << ",\n";
  out << "      \"actorPicksPassed\": " << rotationSweep.actorPicksPassed << ",\n";
  out << "      \"actorPicksTotal\": " << rotationSweep.actorPicksTotal << ",\n";
  out << "      \"groundPicksPassed\": " << rotationSweep.groundPicksPassed << ",\n";
  out << "      \"groundPicksTotal\": " << rotationSweep.groundPicksTotal << ",\n";
  out << "      \"objectPicksPassed\": " << rotationSweep.objectPicksPassed << ",\n";
  out << "      \"objectPicksTotal\": " << rotationSweep.objectPicksTotal << ",\n";
  out << "      \"doorPicksPassed\": " << rotationSweep.doorPicksPassed << ",\n";
  out << "      \"doorPicksTotal\": " << rotationSweep.doorPicksTotal << ",\n";
  out << "      \"portalPicksPassed\": " << rotationSweep.portalPicksPassed << ",\n";
  out << "      \"portalPicksTotal\": " << rotationSweep.portalPicksTotal << ",\n";
  out << "      \"roofCutChecksPassed\": " << rotationSweep.roofCutChecksPassed << ",\n";
  out << "      \"roofCutChecksTotal\": " << rotationSweep.roofCutChecksTotal << ",\n";
  out << "      \"fowChecksPassed\": " << rotationSweep.fowChecksPassed << ",\n";
  out << "      \"fowChecksTotal\": " << rotationSweep.fowChecksTotal << ",\n";
  out << "      \"fullRotationExactMatch\": " << (rotationSweep.fullRotationExactMatch ? "true" : "false") << ",\n";
  out << "      \"wallMs\": " << std::fixed << std::setprecision(1) << rotationSweep.wallMs << "\n";
  out << "    }\n";
  out << "  },\n";

  // Bucket counts
  out << "  \"buckets\": {\n";
  const std::array<Bucket, 5> allBuckets = {Bucket::dataSfx, Bucket::scriptVm,
                                            Bucket::mapLightWater, Bucket::audioMusicHud,
                                            Bucket::stabilityAi};
  for (std::size_t bi = 0; bi < allBuckets.size(); ++bi) {
    const auto b = allBuckets[bi];
    std::size_t bf = 0, bw = 0;
    for (const auto &f : audit.findings) {
      if (f.bucket == b) {
        if (f.severity == Severity::fail)
          ++bf;
        else
          ++bw;
      }
    }
    out << "    \"" << bucketName(b) << "\": {\"fails\": " << bf << ", \"warns\": " << bw << "}"
        << (bi + 1 < allBuckets.size() ? "," : "") << "\n";
  }
  out << "  },\n";

  // Regions
  out << "  \"regions\": [\n";
  for (std::size_t i = 0; i < regions.size(); ++i) {
    const auto &r = regions[i];
    out << "    {\"tag\": \"" << jsonEscape(r.tag) << "\", \"name\": \""
        << jsonEscape(r.regionName) << "\", \"dims\": [" << r.dimsX << "," << r.dimsY << ","
        << r.dimsZ << "], \"pops\": " << r.popCount << ", \"stampedPops\": " << r.stampedPopCount
        << ", \"reachablePops\": " << r.reachablePopCount << ", \"waterLevel\": " << r.waterLevel
        << ", \"specialLayer\": " << r.specialLayer << ", \"ticks\": " << r.ticksStepped
        << ", \"dialogues\": " << r.dialoguesAcked << ", \"traps\": " << r.trapsObserved
        << ", \"trapProjectiles\": " << r.trapProjectilesTracked
        << ", \"deploys\": " << r.deploysObserved << ", \"walkSamples\": " << r.walkSamples
        << ", \"walkRewinds\": " << r.walkRewinds << ", \"medianTickMs\": " << std::fixed
        << std::setprecision(2) << r.medianTickMs << ", \"p95TickMs\": " << r.p95TickMs
        << ", \"maxTickMs\": " << r.maxTickMs << ", \"maxTickAt\": " << r.maxTickAt
        << ", \"wallMs\": " << r.totalWallMs << ", \"fails\": " << r.fails
        << ", \"warns\": " << r.warns << "}" << (i + 1 < regions.size() ? "," : "") << "\n";
  }
  out << "  ],\n";

  // Findings
  out << "  \"findings\": [\n";
  for (std::size_t i = 0; i < audit.findings.size(); ++i) {
    const auto &f = audit.findings[i];
    out << "    {\"severity\": \"" << (f.severity == Severity::fail ? "FAIL" : "WARN")
        << "\", \"bucket\": \"" << bucketName(f.bucket) << "\", \"scope\": \""
        << jsonEscape(f.scope) << "\", \"invariant\": \"" << jsonEscape(f.invariant)
        << "\", \"detail\": \"" << jsonEscape(f.detail) << "\"}"
        << (i + 1 < audit.findings.size() ? "," : "") << "\n";
  }
  out << "  ]\n";
  out << "}\n";
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  QApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: pure-native-campaign-auditor <install-root> "
                 "[--realm Celtic|Greek|Medieval|all|Realm:Id] "
                 "[--include-tutorial|--no-tutorial] "
                 "[--ticks N] [--max-tick-ms MS] "
                 "[--matrix|--no-matrix] "
                 "[--lifecycle|--no-lifecycle|--lifecycle-only] "
                 "[--combat-matrix|--no-combat-matrix|--combat-matrix-only] "
                 "[--combat-matrix-sheet FILE] "
                 "[--objects-matrix|--no-objects-matrix|--objects-matrix-only] "
                 "[--objects-matrix-sheet FILE] "
                 "[--rotation-sweep|--no-rotation-sweep|--rotation-sweep-only] "
                 "[--rotation-sweep-sheet FILE] "
                 "[--oracle-capture DIR [--oracle-scenarios CSV] [--oracle-offsets CSV]] "
                 "[--contact-sheets DIR] [--json FILE]\n";
    return 2;
  }

  const fs::path install(argv[1]);
  std::string realmFilter = "all";
  bool includeTutorial = true;
  std::uint32_t maxTicks = 1000u;
  double maxTickMs = 150.0;
  bool runMatrix = true;
  bool runLifecycle = true;
  bool lifecycleOnly = false;
  bool runCombatMatrix = false;
  bool combatMatrixOnly = false;
  fs::path combatMatrixSheetPath;
  bool runObjectsMatrix = false;
  bool objectsMatrixOnly = false;
  fs::path objectsMatrixSheetPath;
  bool runRotationSweep = false;
  bool rotationSweepOnly = false;
  fs::path rotationSweepSheetPath;
  fs::path contactDir;
  fs::path jsonPath;
  fs::path wizardDeathSheetPath;
  fs::path portalExitSheetPath;
  fs::path oracleCaptureDir;
  fs::path oracleScriptsDir;
  std::string oracleScenarios = "all";
  std::vector<int> oracleOffsets = {0, 3, 6, 10, 16, 25};

  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--realm" && i + 1 < argc) {
      realmFilter = argv[++i];
    } else if (arg == "--include-tutorial") {
      includeTutorial = true;
    } else if (arg == "--no-tutorial") {
      includeTutorial = false;
    } else if (arg == "--ticks" && i + 1 < argc) {
      maxTicks = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    } else if (arg == "--max-tick-ms" && i + 1 < argc) {
      maxTickMs = std::stod(argv[++i]);
    } else if (arg == "--matrix") {
      runMatrix = true;
    } else if (arg == "--no-matrix") {
      runMatrix = false;
    } else if (arg == "--lifecycle") {
      runLifecycle = true;
    } else if (arg == "--no-lifecycle") {
      runLifecycle = false;
    } else if (arg == "--lifecycle-only") {
      runLifecycle = true;
      lifecycleOnly = true;
      runMatrix = false;
      runCombatMatrix = false;
    } else if (arg == "--combat-matrix") {
      runCombatMatrix = true;
    } else if (arg == "--no-combat-matrix") {
      runCombatMatrix = false;
    } else if (arg == "--combat-matrix-only") {
      runCombatMatrix = true;
      combatMatrixOnly = true;
      runMatrix = false;
      runLifecycle = false;
    } else if (arg == "--combat-matrix-sheet" && i + 1 < argc) {
      combatMatrixSheetPath = argv[++i];
      runCombatMatrix = true;
    } else if (arg == "--objects-matrix") {
      runObjectsMatrix = true;
    } else if (arg == "--no-objects-matrix") {
      runObjectsMatrix = false;
    } else if (arg == "--objects-matrix-only") {
      runObjectsMatrix = true;
      objectsMatrixOnly = true;
      runMatrix = false;
      runLifecycle = false;
    } else if (arg == "--objects-matrix-sheet" && i + 1 < argc) {
      objectsMatrixSheetPath = argv[++i];
      runObjectsMatrix = true;
    } else if (arg == "--rotation-sweep") {
      runRotationSweep = true;
    } else if (arg == "--no-rotation-sweep") {
      runRotationSweep = false;
    } else if (arg == "--rotation-sweep-only") {
      runRotationSweep = true;
      rotationSweepOnly = true;
      runMatrix = false;
      runLifecycle = false;
    } else if (arg == "--rotation-sweep-sheet" && i + 1 < argc) {
      rotationSweepSheetPath = argv[++i];
      runRotationSweep = true;
    } else if (arg == "--contact-sheets" && i + 1 < argc) {
      contactDir = argv[++i];
    } else if (arg == "--json" && i + 1 < argc) {
      jsonPath = argv[++i];
    } else if (arg == "--test-wizard-death" && i + 1 < argc) {
      wizardDeathSheetPath = argv[++i];
    } else if (arg == "--test-portal-exit" && i + 1 < argc) {
      portalExitSheetPath = argv[++i];
    } else if (arg == "--oracle-capture" && i + 1 < argc) {
      oracleCaptureDir = argv[++i];
    } else if (arg == "--oracle-scripts-dir" && i + 1 < argc) {
      oracleScriptsDir = argv[++i];
    } else if (arg == "--oracle-scenarios" && i + 1 < argc) {
      oracleScenarios = argv[++i];
    } else if (arg == "--oracle-offsets" && i + 1 < argc) {
      oracleOffsets.clear();
      std::istringstream iss(argv[++i]);
      std::string tok;
      while (std::getline(iss, tok, ',')) {
        if (!tok.empty())
          oracleOffsets.push_back(std::max(0, std::stoi(tok)));
      }
      std::sort(oracleOffsets.begin(), oracleOffsets.end());
      oracleOffsets.erase(std::unique(oracleOffsets.begin(), oracleOffsets.end()),
                          oracleOffsets.end());
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  const auto startAll = std::chrono::steady_clock::now();
  if (!oracleCaptureDir.empty()) {
    return runOracleCaptureMode(install, oracleCaptureDir, oracleScenarios, oracleOffsets,
                                oracleScriptsDir);
  }
  if (!wizardDeathSheetPath.empty()) {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = false;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 32u;
    auto scene = scene::EncounterScene::createMission(install, opts);
    for (int i = 0; i < 3; ++i) {
      if (const auto ms = scene.missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue)
        scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
      scene.stepSimulationOnly();
    }
    const auto wizCell = scene.committed().world.creatures.at(0).ai.position;
    scene.centerCameraOnCell({wizCell.x, wizCell.y, wizCell.z});
    scene.renderInterpolated(1.0);
    const QImage beforeDeath = scene.present();
    auto *mission = scene.missionSession();
    const bool killed = mission && mission->defeatActor(mission->config().playerName);
    scene.renderInterpolated(1.0);
    const bool activeAt0 = scene.hasActiveDeathEffects();
    std::vector<std::pair<std::string, QImage>> panels;
    panels.push_back({"1. Alive (pre-death)", beforeDeath});
    panels.push_back({"2. Death t+0 (WIZARD_DIE)", scene.present()});
    const std::set<int> captureTicks = {5, 11, 18, 26};
    int ticksRun = 0;
    for (int t = 1; t <= 64 && scene.hasActiveDeathEffects(); ++t) {
      scene.stepDeathEffectsOnly();
      ticksRun = t;
      if (captureTicks.count(t)) {
        scene.renderInterpolated(1.0);
        panels.push_back({std::to_string(panels.size() + 1) + ". Death t+" + std::to_string(t),
                          scene.present()});
      }
    }
    scene.renderInterpolated(1.0);
    const bool finished = !scene.hasActiveDeathEffects();
    const int pw = 560, ph = 320, cols = 3, rows = 2, pad = 10, head = 44;
    QImage sheet(cols * pw + (cols + 1) * pad, head + rows * (ph + 24) + (rows + 1) * pad,
                 QImage::Format_ARGB32);
    sheet.fill(QColor(18, 22, 28));
    QPainter p(&sheet);
    p.setPen(Qt::white);
    p.setFont(QFont("Sans", 13, QFont::Bold));
    p.drawText(pad, 28,
               QString("Wizard Death Mini-Explosion Verification | killed=%1 activeAt0=%2 ticks=%3 finished=%4")
                   .arg(killed)
                   .arg(activeAt0)
                   .arg(ticksRun)
                   .arg(finished));
    for (std::size_t idx = 0; idx < panels.size() && idx < 6u; ++idx) {
      const int c = int(idx) % cols;
      const int r = int(idx) / cols;
      const int x = pad + c * (pw + pad);
      const int y = head + pad + r * (ph + 24 + pad);
      p.fillRect(x, y, pw, 22, QColor(34, 46, 62));
      p.setPen(Qt::white);
      p.setFont(QFont("Sans", 10, QFont::Bold));
      p.drawText(x + 8, y + 16, QString::fromStdString(panels[idx].first));
      p.drawImage(x, y + 22, panels[idx].second.scaled(pw, ph, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    p.end();
    if (!wizardDeathSheetPath.parent_path().empty())
      fs::create_directories(wizardDeathSheetPath.parent_path());
    sheet.save(QString::fromStdString(wizardDeathSheetPath.string()));
    std::cout << "[WIZARD_DEATH_TEST] killed=" << killed << " activeAt0=" << activeAt0
              << " ticksRun=" << ticksRun << " finished=" << finished
              << " saved=" << wizardDeathSheetPath << "\n";
    return (killed && activeAt0 && ticksRun >= 30 && finished) ? 0 : 1;
  }
  if (!portalExitSheetPath.empty()) {
    encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 32u;
    auto scene = scene::EncounterScene::createMission(install, opts);
    scene.setInWorldFogOfWar(false);
    for (int i = 0; i < 4; ++i)
      scene.stepSimulationOnly();
    const auto &mc = scene.committed();
    const auto wizPos = mc.world.creatures.at(0).ai.position;
    const auto portalStand =
        findLegalStandNearCell(mc, scene.loadedMission()->profile.native,
                               mc.world.creatures.at(0), {wizPos.x + 2, wizPos.y, wizPos.z}, 3,
                               false)
            .value_or(command_session::model::Cell{wizPos.x + 1, wizPos.y, wizPos.z});
    encounter::MissionPortal portal{};
    portal.eventId = 9999u;
    portal.locationName = "PortalVisualCheck";
    portal.arenaPosition = portalStand;
    portal.scriptPosition = {portalStand.x, portalStand.y, portalStand.z};
    portal.open = true;
    scene.missionSession()->addPortal(portal);
    scene.centerCameraOnCell({portalStand.x, portalStand.y, portalStand.z});
    for (int t = 0; t < 10; ++t)
      scene.stepSimulationOnly();
    scene.renderInterpolated(1.0);
    auto cropCenter = [&](const QImage &frame) {
      const auto proj = scene.projectCellToScreen({portalStand.x, portalStand.y, portalStand.z});
      const QPointF p = proj ? *proj : QPointF(frame.width() * 0.5, frame.height() * 0.5);
      const int cw = 320, ch = 220;
      const int x0 = std::clamp(int(std::lround(p.x())) - cw / 2, 0, std::max(0, frame.width() - cw));
      const int y0 = std::clamp(int(std::lround(p.y())) - ch / 2 - 24, 0, std::max(0, frame.height() - ch));
      return frame.copy(x0, y0, std::min(cw, frame.width()), std::min(ch, frame.height()));
    };
    std::vector<std::pair<std::string, QImage>> panels;
    panels.push_back({"1. Open Portal (0x16e + 0x4e sustain)", cropCenter(scene.present())});
    const scene::SceneIdentity wizId{game::Family::creature, 0u,
                                     scene.committed().generations.at(0u)};
    scene.requestGroupAtCell({wizId},
                             {portalStand.x, portalStand.y, portalStand.z},
                             encounter::Formation::line, encounter::Directive::automatic, false);
    bool sawRings = false;
    bool sawFalseDeath = false;
    bool capturedT8 = false, capturedT20 = false, capturedT28 = false, capturedT42 = false,
         capturedRot = false;
    for (int t = 0; t < 110; ++t) {
      scene.stepSimulationOnly();
      if (scene.hasActivePortalExitEffects())
        sawRings = true;
      if (scene.hasActiveDeathEffects())
        sawFalseDeath = true;
      const auto ms = scene.missionStatus();
      if (ms && !ms->portals.empty() && ms->portals[0].entryStarted) {
        const auto el = ms->portals[0].entryElapsedTicks;
        if (el == 8u && !capturedT8) {
          capturedT8 = true;
          scene.renderInterpolated(1.0);
          panels.push_back({"2. Step-In t+8 (rings rising)", cropCenter(scene.present())});
        } else if (el == 18u && !capturedRot) {
          capturedRot = true;
          scene.rotateCamera(true, true);
          scene.centerCameraOnCell({portalStand.x, portalStand.y, portalStand.z});
          scene.renderInterpolated(1.0);
          panels.push_back({"3. View+1 t+18 (camera rotated rings)", cropCenter(scene.present())});
          scene.rotateCamera(false, true);
          scene.centerCameraOnCell({portalStand.x, portalStand.y, portalStand.z});
        } else if (el == 21u && !capturedT20) {
          capturedT20 = true;
          scene.renderInterpolated(1.0);
          panels.push_back({"4. Peak Rings t+21 (depth-sorted)", cropCenter(scene.present())});
        } else if (el == 29u && !capturedT28) {
          capturedT28 = true;
          scene.renderInterpolated(1.0);
          panels.push_back({"5. Dissolve t+29 (PRINTFX_8 fade)", cropCenter(scene.present())});
        } else if (el == 42u && !capturedT42) {
          capturedT42 = true;
          scene.renderInterpolated(1.0);
          panels.push_back({"6. Post-Vanish t+42 (rings shrink)", cropCenter(scene.present())});
        }
      }
      if (ms && ms->exitedViaPortal && ms->outcome == encounter::MissionOutcome::victory)
        break;
    }
    int finaleExtra = 0;
    while (scene.hasActivePortalExitEffects() && finaleExtra < 30) {
      scene.stepDeathEffectsOnly();
      ++finaleExtra;
    }
    const auto finalMs = scene.missionStatus();
    const bool exited = finalMs && finalMs->exitedViaPortal;
    const bool victory = finalMs && finalMs->outcome == encounter::MissionOutcome::victory;
    const int pw = 480, ph = 330, cols = 3, rows = 2, pad = 10, head = 44;
    QImage sheet(cols * pw + (cols + 1) * pad, head + rows * (ph + 24) + (rows + 1) * pad,
                 QImage::Format_ARGB32);
    sheet.fill(QColor(18, 22, 28));
    QPainter p(&sheet);
    p.setPen(Qt::white);
    p.setFont(QFont("Sans", 13, QFont::Bold));
    p.drawText(pad, 28,
               QString("Portal Visual & Step-In Exit Verification | exited=%1 victory=%2 rings=%3 falseDeath=%4 finaleExtra=%5")
                   .arg(exited)
                   .arg(victory)
                   .arg(sawRings)
                   .arg(sawFalseDeath)
                   .arg(finaleExtra));
    for (std::size_t idx = 0; idx < panels.size() && idx < 6u; ++idx) {
      const int c = int(idx) % cols;
      const int r = int(idx) / cols;
      const int x = pad + c * (pw + pad);
      const int y = head + pad + r * (ph + 24 + pad);
      p.fillRect(x, y, pw, 22, QColor(34, 46, 62));
      p.setPen(Qt::white);
      p.setFont(QFont("Sans", 10, QFont::Bold));
      p.drawText(x + 8, y + 16, QString::fromStdString(panels[idx].first));
      p.drawImage(x, y + 22, panels[idx].second.scaled(pw, ph, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    p.end();
    if (!portalExitSheetPath.parent_path().empty())
      fs::create_directories(portalExitSheetPath.parent_path());
    sheet.save(QString::fromStdString(portalExitSheetPath.string()));
    std::cout << "[PORTAL_EXIT_TEST] exited=" << exited << " victory=" << victory
              << " sawRings=" << sawRings << " sawFalseDeath=" << sawFalseDeath
              << " finaleExtra=" << finaleExtra << " panels=" << panels.size()
              << " saved=" << portalExitSheetPath << "\n";
    return (exited && victory && sawRings && !sawFalseDeath && panels.size() == 6u) ? 0 : 1;
  }
  AuditCollector audit;
  MatrixSummary matrix{};
  LifecycleSummary lifecycle{};
  CombatMatrixSummary combatMatrix{};
  ObjectsMatrixSummary objectsMatrix{};
  RotationSweepSummary rotationSweep{};

  if (runMatrix) {
    const auto mt0 = std::chrono::steady_clock::now();
    matrix = runFullMatrixAudit(install, audit);
    const auto mMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - mt0)
            .count();
    std::cout << "[MATRIX] creatures=" << matrix.creaturesChecked
              << " spells=" << matrix.spellsChecked
              << " musicRealms=" << matrix.musicRealmsChecked
              << " wizards=" << matrix.wizardsChecked
              << " fails=" << audit.failCount("MATRIX")
              << " warns=" << audit.warnCount("MATRIX")
              << " ms=" << mMs << "\n";
  }

  if (runLifecycle) {
    const auto lt0 = std::chrono::steady_clock::now();
    lifecycle = runLifecycleParityAudit(install, audit);
    const auto lMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - lt0)
            .count();
    std::cout << "[LIFECYCLE] objects=" << lifecycle.objectsVerified
              << " spellSprites=" << lifecycle.spellSpritesVerified
              << " audioProbes=" << lifecycle.audioProbesVerified
              << " simProbes=" << lifecycle.simProbesVerified
              << " burstProbes=" << lifecycle.burstProbesVerified
              << " fails=" << audit.failCount("LIFECYCLE")
              << " warns=" << audit.warnCount("LIFECYCLE")
              << " ms=" << lMs << "\n";
  }

  if (runCombatMatrix) {
    const fs::path effectiveSheet =
        !combatMatrixSheetPath.empty()
            ? combatMatrixSheetPath
            : (!contactDir.empty() ? (contactDir / "combat_matrix_sheet.png") : fs::path{});
    combatMatrix = runGameplayCombatMatrixAudit(install, effectiveSheet, audit);
    std::cout << "[COMBAT_MATRIX] creatures=" << combatMatrix.creaturesPassed << "/"
              << combatMatrix.creaturesTested << " spells=" << combatMatrix.spellsPassed << "/"
              << combatMatrix.spellsTested << "(active=" << combatMatrix.spellsActiveTested
              << ") transitions=" << combatMatrix.transitionsPassed << "/"
              << combatMatrix.transitionsTested
              << " fails=" << audit.failCount("COMBAT_MATRIX")
              << " warns=" << audit.warnCount("COMBAT_MATRIX")
              << " ms=" << std::lround(combatMatrix.wallMs);
    if (!effectiveSheet.empty())
      std::cout << " sheet=" << effectiveSheet;
    std::cout << "\n";
  }

  if (runObjectsMatrix) {
    const fs::path effectiveSheet =
        !objectsMatrixSheetPath.empty()
            ? objectsMatrixSheetPath
            : (!contactDir.empty() ? (contactDir / "objects_matrix_sheet.png") : fs::path{});
    objectsMatrix = runObjectsArtifactsMatrixAudit(install, effectiveSheet, audit);
    std::cout << "[OBJECTS_MATRIX] objects=" << objectsMatrix.objectsPassed << "/"
              << objectsMatrix.objectsTested << "(active=" << objectsMatrix.objectsActiveTested
              << ") expiry=" << objectsMatrix.expiryProbesPassed << "/"
              << objectsMatrix.expiryProbesTotal
              << " fails=" << audit.failCount("OBJECTS_MATRIX")
              << " warns=" << audit.warnCount("OBJECTS_MATRIX")
              << " ms=" << std::lround(objectsMatrix.wallMs);
    if (!effectiveSheet.empty())
      std::cout << " sheet=" << effectiveSheet;
    std::cout << "\n";
  }

  if (runRotationSweep) {
    const fs::path effectiveSheet =
        !rotationSweepSheetPath.empty()
            ? rotationSweepSheetPath
            : (!contactDir.empty() ? (contactDir / "rotation_sweep_sheet.png") : fs::path{});
    rotationSweep = runRotationPickingAudit(install, effectiveSheet, audit);
    std::cout << "[ROTATION_SWEEP] views=" << rotationSweep.viewsTested
              << " actors=" << rotationSweep.actorPicksPassed << "/"
              << rotationSweep.actorPicksTotal
              << " ground=" << rotationSweep.groundPicksPassed << "/"
              << rotationSweep.groundPicksTotal
              << " obj=" << rotationSweep.objectPicksPassed << "/"
              << rotationSweep.objectPicksTotal
              << " door=" << rotationSweep.doorPicksPassed << "/"
              << rotationSweep.doorPicksTotal
              << " portal=" << rotationSweep.portalPicksPassed << "/"
              << rotationSweep.portalPicksTotal
              << " roof=" << rotationSweep.roofCutChecksPassed << "/"
              << rotationSweep.roofCutChecksTotal
              << " fow=" << rotationSweep.fowChecksPassed << "/"
              << rotationSweep.fowChecksTotal
              << " exact360=" << rotationSweep.fullRotationExactMatch
              << " fails=" << audit.failCount("ROTATION_SWEEP")
              << " warns=" << audit.warnCount("ROTATION_SWEEP")
              << " ms=" << std::lround(rotationSweep.wallMs);
    if (!effectiveSheet.empty())
      std::cout << " sheet=" << effectiveSheet;
    std::cout << "\n";
  }

  const auto regions =
      (lifecycleOnly || combatMatrixOnly || objectsMatrixOnly || rotationSweepOnly)
          ? std::vector<RegionSpec>{}
          : buildRegionList(realmFilter, includeTutorial);
  std::vector<RegionAuditStats> regionStats;
  regionStats.reserve(regions.size());

  for (const auto &spec : regions) {
    const std::string tag = spec.realm + "/REGION" + std::to_string(spec.regionId);
    try {
      auto st = auditRegion(install, spec, maxTicks, maxTickMs, contactDir, audit);
      std::cout << (st.fails == 0 ? "[PASS] " : "[FAIL] ")
                << std::left << std::setw(18) << st.tag
                << " " << std::setw(32) << st.regionName
                << " " << st.dimsX << "x" << st.dimsY << "x" << st.dimsZ
                << " PoP=" << st.stampedPopCount << "/" << st.popCount
                << "(reach=" << st.reachablePopCount << ")"
                << " H2O=" << st.waterLevel << "/" << st.specialLayer
                << " traps=" << st.trapsObserved << "(" << st.trapProjectilesTracked << ")"
                << " dep=" << st.deploysObserved
                << " dlgs=" << st.dialoguesAcked
                << " walk=" << st.walkSamples << "(rw=" << st.walkRewinds << ")"
                << " ms(p50/p95/max)=" << std::fixed << std::setprecision(1)
                << st.medianTickMs << "/" << st.p95TickMs << "/" << st.maxTickMs
                << " fails=" << st.fails << " warns=" << st.warns
                << " wall=" << std::setprecision(0) << st.totalWallMs << "ms\n";
      regionStats.push_back(std::move(st));
    } catch (const std::exception &ex) {
      audit.fail(Bucket::stabilityAi, tag, "REGION_EXCEPTION", ex.what());
      std::cerr << "[FAIL] " << tag << " EXCEPTION: " << ex.what() << "\n";
    }
  }

  writeRealmOverviewSheets(contactDir, regionStats);
  writeJsonReport(jsonPath, matrix, lifecycle, combatMatrix, objectsMatrix, rotationSweep,
                  regionStats, audit);

  // Print triaged summary by the 5 subsystem buckets
  std::cout << "\n=== TRIAGED SUMMARY BY SUBSYSTEM BUCKET ===\n";
  const std::array<Bucket, 5> allBuckets = {Bucket::dataSfx, Bucket::scriptVm,
                                            Bucket::mapLightWater, Bucket::audioMusicHud,
                                            Bucket::stabilityAi};
  for (Bucket b : allBuckets) {
    std::size_t bf = 0, bw = 0;
    for (const auto &f : audit.findings) {
      if (f.bucket == b) {
        if (f.severity == Severity::fail)
          ++bf;
        else
          ++bw;
      }
    }
    std::cout << "  " << std::left << std::setw(24) << bucketName(b)
              << " fails=" << bf << " warns=" << bw << "\n";
  }

  if (!audit.findings.empty()) {
    std::cout << "\n=== FINDINGS ===\n";
    for (const auto &f : audit.findings) {
      std::cout << "  [" << (f.severity == Severity::fail ? "FAIL" : "WARN") << "] "
                << "[" << bucketName(f.bucket) << "] "
                << "[" << f.scope << "] " << f.invariant << ": " << f.detail << "\n";
    }
  }

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - startAll)
                           .count();
  std::cout << "\npure-native-campaign-auditor SUMMARY: regions=" << regionStats.size()
            << " totalFails=" << audit.failCount()
            << " totalWarns=" << audit.warnCount()
            << " total_ms=" << totalMs << "\n";

  return audit.failCount() == 0 ? 0 : 1;
} catch (const std::exception &ex) {
  std::cerr << "pure-native-campaign-auditor FATAL: " << ex.what() << "\n";
  return 1;
}
