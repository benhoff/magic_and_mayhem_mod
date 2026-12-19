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
#include "../../assets/wizard.hpp"
#include "../../audio/realm_music_controller.hpp"
#include "../../audio/sound_catalog.hpp"
#include "../../game/simulation/difficulty_artifacts.hpp"
#include "../../reconstruction/rendering/effect_animation_selection.hpp"

#include <QApplication>
#include <QFont>
#include <QImage>
#include <QPainter>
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
  const std::set<unsigned> sceneBoundProjSpells = {93u, 94u, 95u, 96u, 98u, 99u, 100u};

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
        if (rangedSpell == 97u) {
          // Authentic Chaos.exe (00489200): Black Dog Hypnotic Gaze (SPELL_97) has no
          // type-3 effectani.cfg sprite and renders via procedural gaze sparks in encounter_vfx_fow.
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
  opts.poolCapacity = 32u;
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
           anchor.z >= 0 && anchor.z < dims.z && geom.legal(wizProbe, anchor));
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
        audit.warn(Bucket::mapLightWater, scope, "SPAWN_MPS_ANCHOR_OFFSET",
                   "Player wizard spawn offset by " + std::to_string(dist) +
                       " tiles even though MPS anchor is legal");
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

      // Check PoP stand legality
      if (!c0.world.creatures.empty()) {
        auto staticCont = c0;
        for (auto &cr : staticCont.world.creatures) {
          cr.ai.active = false;
          cr.ai.health = 0;
        }
        command_session::NativeCreatureGeometry staticGeom(staticCont, profile.native);
        auto wizProbe = c0.world.creatures[0];
        wizProbe.ai.active = false;
        if (!staticGeom.legal(wizProbe, {px, py, pz})) {
          audit.fail(Bucket::mapLightWater, scope, "POP_LEGAL_STAND",
                     "Place of Power #" + std::to_string(pi) + " at (" + std::to_string(px) + "," +
                         std::to_string(py) + "," + std::to_string(pz) +
                         ") is NOT a legal walkable stand for wizard");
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
          scene.setCamera(prevCam);
          const double lit = nonBlackFraction(probeImg);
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
  auto prevAudioSnap = mnm::shell::captureBattleAudioSnapshot(
      c0, st0, &scene.minimapVisibility());

  // ==========================================================================
  // 2. Script & Event Invariants (t = 1..maxTicks, auto-advancing dialogues)
  // ==========================================================================
  std::vector<double> tickLatencies;
  tickLatencies.reserve(maxTicks);
  std::vector<TrackedTrapProjectile> trackedTraps;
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
      for (const auto &act : rep->scenarioActions) {
        // --- DEPLOYMENT INVARIANTS ---
        if (const auto *dep = std::get_if<game::ScenarioDeploymentAction>(&act.payload)) {
          ++stats.deploysObserved;
          const bool deploysActor =
              !dep->characterName.empty() || dep->creatureType.has_value() || dep->wizard;
          if (deploysActor && !dep->characterName.empty()) {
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
                const int cfgHp = parseIntOr(
                    creatureCfg, "CREATURE_" + std::to_string(expectSpecies), "Health", 0);
                if (cfgHp > 0 && int(cr.ai.maximumHealth) != cfgHp) {
                  audit.fail(Bucket::scriptVm, scope, "DEPLOY_STATS",
                             "Deployed '" + dep->characterName + "' (species " +
                                 std::to_string(expectSpecies) + ") maxHealth=" +
                                 std::to_string(cr.ai.maximumHealth) + " != creature.cfg Health=" +
                                 std::to_string(cfgHp));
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
              audit.warn(Bucket::scriptVm, scope, "TRAP_SPELL_NO_PROJECTILE",
                         "Trap event " + std::to_string(act.eventId) + " at tick " +
                             std::to_string(t) + " spell=" + std::to_string(rawSpell) +
                             " did not spawn a tracked projectile/effect (may be instant/non-projectile)");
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
    const auto curAudioSnap =
        mnm::shell::captureBattleAudioSnapshot(afterC, stNow, &scene.minimapVisibility());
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
    if (!scene.hasAuthenticSpellEffectSprite(sid) || !scene.hasDepthSortedSpellEffectSprite(sid)) {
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

      // 5a. SPELL_46 (Gorgon Stare) sets dedicated status8cd independently of status114
      ++summary.simProbesVerified;
      live.mutate([&](command_session::Continuation &c) {
        c.maintenance.at(enemy).status114 = 2u; // Pre-existing Pestilence
        c.maintenance.at(enemy).status8cd = 0;
        c.native.wizards->economy.originalRules = false; // Deterministic hit for probe
      });
      runExtendedSpell(46u, wiz0, enemy);
      if (live.continuation().maintenance.at(enemy).status8cd == 0 ||
          live.continuation().maintenance.at(enemy).status114 != 2u) {
        audit.fail(Bucket::stabilityAi, scope, "LIFECYCLE_GORGON_STATUS8CD",
                   "SPELL_46 Gorgon Stare failed status8cd separation from Pestilence status114");
      }

      // 5b. SPELL_79 (Lucifer's Farewell) arms target without instant death
      ++summary.simProbesVerified;
      const unsigned hpBefore = live.continuation().world.creatures.at(ally).ai.health;
      runExtendedSpell(79u, wiz0, ally);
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

      // 5d. Salamander Skin (OBJECT_24) mirrors into protection8c9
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
      if (live.continuation().world.creatures.at(wiz0).protection8c9 == 0u) {
        audit.fail(Bucket::stabilityAi, scope, "LIFECYCLE_SALAMANDER_SYNC",
                   "OBJECT_24 Salamander Skin pickup did not sync into protection8c9");
      }
    }
  }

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

int runOracleCaptureMode(const fs::path &install,
                         const fs::path &outDir,
                         const std::string &scenarioFilter) {
  fs::create_directories(outDir);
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

  auto pe32EffectTypeForExtended = [](unsigned spellId,
                                      command_session::NativeExtendedEffectKind kind) -> unsigned {
    switch (spellId) {
    case 33u: return 25u; // GOOEY_BLOBSTART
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
    switch (kind) {
    case command_session::NativeExtendedEffectKind::areaProjectile: return 0u;
    case command_session::NativeExtendedEffectKind::lightning: return 21u;
    case command_session::NativeExtendedEffectKind::bombardment: return 35u;
    case command_session::NativeExtendedEffectKind::totem: return 33u;
    case command_session::NativeExtendedEffectKind::terrainEdit: return 47u;
    default: return 11u; // SPELLEFFECT
    }
  };

  struct ScenarioDef {
    std::string name;
    std::string realm;
    std::int32_t regionId = 1;
    std::string action; // "opening", "summon_brownie", "fireball", "wizard_death"
    int ticks = 40;
  };
  const std::vector<ScenarioDef> scenarios = {
      {"celtic1_opening", "Celtic", 1, "opening", 40},
      {"celtic1_summon_brownie", "Celtic", 1, "summon_brownie", 25},
      {"celtic1_fireball", "Celtic", 1, "fireball", 60},
      {"celtic1_wizard_death", "Celtic", 1, "wizard_death", 40},
      {"celtic2_opening", "Celtic", 2, "opening", 40},
      {"greek1_opening", "Greek", 1, "opening", 40},
      {"medieval1_opening", "Medieval", 1, "opening", 40},
  };

  int capturedCount = 0;
  for (const auto &sc : scenarios) {
    if (!shouldRun(sc.name))
      continue;

    encounter::InstalledMissionLoadOptions opts;
    opts.realm = sc.realm;
    opts.regionId = sc.regionId;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 32u;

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

    std::vector<OracleEffectEvent> effects;
    std::set<std::uint64_t> seenEffectKeys;
    std::uint64_t prevSummons = scene.totalSummonBurstVisualsSpawned();
    std::uint64_t prevCreateSpells = scene.totalCreateSpellVisualsSpawned();
    std::uint64_t prevExplosions = scene.totalExplosionVisualsSpawned();
    std::uint64_t prevSmokeTrails = scene.totalSmokeTrailVisualsSpawned();
    std::uint64_t prevPoPPulses = scene.totalPowerSiteAmbientPulses();
    bool sawWizardDeath = false;

    auto recordSceneEffects = [&]() {
      const auto &st = scene.committed();
      const unsigned t = st.native.tick;
      const auto wizPos = st.world.creatures.empty()
                              ? command_session::model::Cell{0, 0, 0}
                              : st.world.creatures[0].ai.position;
      if (scene.totalSummonBurstVisualsSpawned() > prevSummons) {
        for (std::uint64_t k = prevSummons; k < scene.totalSummonBurstVisualsSpawned(); ++k)
          effects.push_back({t, 41u, 1u, wizPos.x, wizPos.y, wizPos.z}); // SUMMON_CREATURE
        prevSummons = scene.totalSummonBurstVisualsSpawned();
      }
      if (scene.totalCreateSpellVisualsSpawned() > prevCreateSpells) {
        for (std::uint64_t k = prevCreateSpells; k < scene.totalCreateSpellVisualsSpawned(); ++k)
          effects.push_back({t, 8u, 1u, wizPos.x, wizPos.y, wizPos.z}); // CREATESPELL
        prevCreateSpells = scene.totalCreateSpellVisualsSpawned();
      }
      if (scene.totalExplosionVisualsSpawned() > prevExplosions) {
        for (std::uint64_t k = prevExplosions; k < scene.totalExplosionVisualsSpawned(); ++k)
          effects.push_back({t, 13u, 71u, wizPos.x, wizPos.y, wizPos.z}); // EXPLODE
        prevExplosions = scene.totalExplosionVisualsSpawned();
      }
      if (scene.totalSmokeTrailVisualsSpawned() > prevSmokeTrails) {
        for (std::uint64_t k = prevSmokeTrails; k < scene.totalSmokeTrailVisualsSpawned(); ++k)
          effects.push_back({t, 19u, 71u, wizPos.x, wizPos.y, wizPos.z}); // SMOKETRAIL
        prevSmokeTrails = scene.totalSmokeTrailVisualsSpawned();
      }
      if (scene.totalPowerSiteAmbientPulses() > prevPoPPulses) {
        for (std::uint64_t k = prevPoPPulses; k < scene.totalPowerSiteAmbientPulses(); ++k) {
          const auto pcell = scene.lastPowerSiteAmbientCell().value_or(
              game::Point{wizPos.x, wizPos.y, wizPos.z});
          effects.push_back({t, 17u, 0u, pcell.x, pcell.y, pcell.z}); // PLACEOFPOWER
          mnm::audio::SpatialEmitter2D em;
          em.x = float(pcell.x);
          em.y = float(pcell.y);
          em.baseAttenuation = -600;
          audio.playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
        }
        prevPoPPulses = scene.totalPowerSiteAmbientPulses();
      }
      if (!sawWizardDeath && scene.hasActiveDeathEffects()) {
        sawWizardDeath = true;
        effects.push_back({t, 22u, 0u, wizPos.x, wizPos.y, wizPos.z}); // WIZARD_DIE
        effects.push_back({t, 71u, 0u, wizPos.x, wizPos.y, wizPos.z}); // FIREWORKS
      }
      if (st.native.wizards) {
        for (std::size_t i = 0; i < st.native.wizards->effects.size(); ++i) {
          const auto &e = st.native.wizards->effects[i];
          if (!e.active)
            continue;
          const std::uint64_t key = (std::uint64_t(1u) << 56) | (std::uint64_t(i) << 32) | e.generation;
          if (!seenEffectKeys.insert(key).second)
            continue;
          if (e.extended) {
            const auto &ex = *e.extended;
            effects.push_back({t, pe32EffectTypeForExtended(e.spell, ex.kind), e.spell,
                               ex.aim.x, ex.aim.y, ex.aim.z});
          } else {
            effects.push_back({t, e.placement.type, e.spell,
                               int(e.placement.position[0]), int(e.placement.position[1]),
                               int(e.placement.position[2])});
          }
        }
      }
      for (std::size_t i = 0; i < st.native.projectiles.size(); ++i) {
        const auto &pr = st.native.projectiles[i];
        if (!pr.active)
          continue;
        const std::uint64_t key = (std::uint64_t(2u) << 56) | (std::uint64_t(i) << 32) | pr.generation;
        if (!seenEffectKeys.insert(key).second)
          continue;
        const unsigned pe32Type = (pr.spell == 94u) ? 5u : pr.placement.type; // 5 = INDIRECTTHROW
        effects.push_back({t, pe32Type, pr.spell,
                           int(pr.placement.position[0]), int(pr.placement.position[1]),
                           int(pr.placement.position[2])});
      }
    };

    auto snapBefore = mnm::shell::captureBattleAudioSnapshot(
        scene.committed(), scene.battle(), &scene.minimapVisibility());
    auto stepOne = [&]() {
      if (const auto ms = scene.missionStatus();
          ms && ms->pausedForDialogue && ms->pendingDialogue) {
        scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId);
      }
      scene.stepSimulationOnly();
      scene.renderInterpolated(1.0);
      audio.advanceClockForTests(50u);
      auto snapAfter = mnm::shell::captureBattleAudioSnapshot(
          scene.committed(), scene.battle(), &scene.minimapVisibility());
      audio.observeTransition(snapBefore, snapAfter);
      if (scene.committed().native.tick == 1u || (scene.committed().native.tick % 20u) == 0u) {
        audio.updateTerrainAmbient(mnm::shell::sampleTerrainAmbient(scene));
      }
      snapBefore = std::move(snapAfter);
      recordSceneEffects();
    };

    // Settle 3 opening ticks first
    for (int i = 0; i < 3; ++i)
      stepOne();
    centerOnPlayer();
    scene.renderInterpolated(1.0);

    QImage capturedImage;
    if (sc.action == "opening") {
      for (int i = 0; i < sc.ticks; ++i)
        stepOne();
      centerOnPlayer();
      scene.renderInterpolated(1.0);
      capturedImage = scene.present();
    } else if (sc.action == "summon_brownie") {
      const auto st0 = scene.battle();
      if (st0) {
        audio.playSpell(1u, mnm::audio::SpellSoundPhase::cast);
        scene.cast(st0->wizard, 1u, std::nullopt);
      }
      for (int i = 0; i < sc.ticks; ++i) {
        stepOne();
        if (i == 6)
          capturedImage = scene.present();
      }
      if (capturedImage.isNull())
        capturedImage = scene.present();
    } else if (sc.action == "fireball") {
      const auto st0 = scene.battle();
      std::optional<scene::SceneIdentity> enemyTarget;
      const auto &c = scene.committed();
      for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
        const auto &ai = c.world.creatures[i].ai;
        if (ai.active && ai.health > 0 && ai.owner != 0 &&
            i < c.generations.size() && c.generations[i] != 0u) {
          enemyTarget = scene::SceneIdentity{game::Family::creature, i, c.generations[i]};
          break;
        }
      }
      if (st0 && enemyTarget) {
        scene.cast(st0->wizard, 71u, *enemyTarget);
      }
      const auto exp0 = scene.totalExplosionVisualsSpawned();
      for (int i = 0; i < sc.ticks; ++i) {
        stepOne();
        if (capturedImage.isNull() && scene.totalExplosionVisualsSpawned() > exp0)
          capturedImage = scene.present();
      }
      if (capturedImage.isNull())
        capturedImage = scene.present();
    } else if (sc.action == "wizard_death") {
      auto *mission = scene.missionSession();
      if (mission)
        mission->defeatActor(mission->config().playerName);
      scene.renderInterpolated(1.0);
      audio.advanceClockForTests(50u);
      auto snapAfter = mnm::shell::captureBattleAudioSnapshot(
          scene.committed(), scene.battle(), &scene.minimapVisibility());
      audio.observeTransition(snapBefore, snapAfter);
      recordSceneEffects();
      for (int t = 1; t <= sc.ticks && scene.hasActiveDeathEffects(); ++t) {
        scene.stepDeathEffectsOnly();
        scene.renderInterpolated(1.0);
        if (t == 5)
          capturedImage = scene.present();
      }
      if (capturedImage.isNull())
        capturedImage = scene.present();
    }

    // Write scenario directory: native.png (800x600) + native_trace.json
    const fs::path scDir = outDir / sc.name;
    fs::create_directories(scDir);
    const QImage scaled =
        capturedImage.scaled(800, 600, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    scaled.save(QString::fromStdString((scDir / "native.png").string()));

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
    jf << "  \"scenario\": \"" << jsonEscape(sc.name) << "\",\n";
    jf << "  \"realm\": \"" << jsonEscape(sc.realm) << "\",\n";
    jf << "  \"regionId\": " << sc.regionId << ",\n";
    jf << "  \"tick\": " << finalSt.native.tick << ",\n";
    jf << "  \"camera\": {\"column\": " << cam.column << ", \"row\": " << cam.row
       << ", \"view\": " << cam.view << "},\n";
    jf << "  \"playerCell\": [" << p0.x << ", " << p0.y << ", " << p0.z << "],\n";
    jf << "  \"playerHp\": " << p0Hp << ",\n";
    jf << "  \"livingCreatures\": " << living << ",\n";
    jf << "  \"effects\": [\n";
    for (std::size_t i = 0; i < effects.size(); ++i) {
      const auto &ev = effects[i];
      jf << "    {\"tick\": " << ev.tick << ", \"effectType\": " << ev.effectType
         << ", \"spellId\": " << ev.spellId << ", \"pos\": [" << ev.x << ", " << ev.y << ", "
         << ev.z << "]}" << (i + 1 < effects.size() ? "," : "") << "\n";
    }
    jf << "  ],\n";
    const auto &played = audio.recentPlayedEvents();
    jf << "  \"sounds\": [\n";
    for (std::size_t i = 0; i < played.size(); ++i) {
      const auto &ev = played[i];
      jf << "    {\"soundId\": " << ev.soundId << ", \"concreteSoundId\": " << ev.concreteSoundId
         << ", \"spellId\": " << ev.spellId << ", \"objectId\": " << ev.objectId
         << ", \"speciesId\": " << ev.speciesId << "}" << (i + 1 < played.size() ? "," : "")
         << "\n";
    }
    jf << "  ]\n";
    jf << "}\n";
    ++capturedCount;
    std::cout << "[ORACLE_CAPTURE] " << sc.name << " tick=" << finalSt.native.tick
              << " effects=" << effects.size() << " sounds=" << played.size()
              << " living=" << living << " dir=" << scDir << "\n";
  }
  return capturedCount > 0 ? 0 : 1;
}

void writeJsonReport(const fs::path &jsonPath,
                     const MatrixSummary &matrix,
                     const LifecycleSummary &lifecycle,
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
                 "[--oracle-capture DIR [--oracle-scenarios CSV]] "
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
  fs::path contactDir;
  fs::path jsonPath;
  fs::path wizardDeathSheetPath;
  fs::path oracleCaptureDir;
  std::string oracleScenarios = "all";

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
    } else if (arg == "--contact-sheets" && i + 1 < argc) {
      contactDir = argv[++i];
    } else if (arg == "--json" && i + 1 < argc) {
      jsonPath = argv[++i];
    } else if (arg == "--test-wizard-death" && i + 1 < argc) {
      wizardDeathSheetPath = argv[++i];
    } else if (arg == "--oracle-capture" && i + 1 < argc) {
      oracleCaptureDir = argv[++i];
    } else if (arg == "--oracle-scenarios" && i + 1 < argc) {
      oracleScenarios = argv[++i];
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  const auto startAll = std::chrono::steady_clock::now();
  if (!oracleCaptureDir.empty()) {
    return runOracleCaptureMode(install, oracleCaptureDir, oracleScenarios);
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
  AuditCollector audit;
  MatrixSummary matrix{};
  LifecycleSummary lifecycle{};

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

  const auto regions =
      lifecycleOnly ? std::vector<RegionSpec>{} : buildRegionList(realmFilter, includeTutorial);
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
  writeJsonReport(jsonPath, matrix, lifecycle, regionStats, audit);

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
