// Headless native PE32 parity dumper for:
//   1) --init-dump   : Exhaustive Tick-1 struct/init table dump (CreatureDef[0..27],
//                      8 HTH matrices, SpellDef[0..102], ObjectSpec[0..122], and per-region
//                      tick-1 Creature[], PlaceOfPower, WorldObject[], EVT events).
//   2) --micro-diff  : Deterministic PRNG-seeded, command-queue-driven per-tick simulation
//                      trace (exact actor state + exact R250 PRNG draws per tick).
//
// Zero Qt, zero OpenGL, zero Xvfb dependency.
#include "../../assets/persistence.hpp"
#include "../../assets/save_world.hpp"
#include "../../assets/sp1_balance.hpp"
#include "../../game/persistence/save_library.hpp"
#include "../../game/simulation/pe32_progression_rules.hpp"
#include "../../game/simulation/pe32_spell_handlers.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../../game/simulation/pe32_sound_tables.hpp"
#include "../../renderer/scenes/pe32_light_fow_mist.hpp"
#include "pe32_fow_driver.hpp"
#include "campaign_mission.hpp"
#include "pe32_dual_owner_brain.hpp"
#include "spell_catalog.hpp"
#include "species.hpp"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
namespace enc = mnm::encounter;
namespace cs = mnm::command_session;
namespace game = mnm::game;
namespace assets = mnm::assets;

namespace {

std::string jsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char ch : s) {
    switch (ch) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (ch < 0x20u || ch >= 0x80u) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(ch));
        out += buf;
      } else {
        out.push_back(char(ch));
      }
      break;
    }
  }
  return out;
}

std::optional<fs::path> resolveCaseInsensitivePath(const fs::path &root, std::string_view rel) {
  fs::path cur = root;
  std::size_t pos = 0;
  while (pos < rel.size()) {
    std::size_t sep = rel.find_first_of("/\\", pos);
    if (sep == std::string_view::npos)
      sep = rel.size();
    const std::string part(rel.substr(pos, sep - pos));
    pos = (sep < rel.size()) ? sep + 1 : sep;
    if (part.empty() || part == ".")
      continue;
    fs::path direct = cur / part;
    if (fs::exists(direct)) {
      cur = direct;
      continue;
    }
    if (!fs::is_directory(cur))
      return std::nullopt;
    std::string lowerPart = part;
    std::transform(lowerPart.begin(), lowerPart.end(), lowerPart.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    bool found = false;
    for (const auto &ent : fs::directory_iterator(cur)) {
      std::string name = ent.path().filename().string();
      std::string lowerName = name;
      std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (lowerName == lowerPart) {
        cur = ent.path();
        found = true;
        break;
      }
    }
    if (!found)
      return std::nullopt;
  }
  return cur;
}

game::Bytes readWholeFile(const fs::path &p) {
  std::ifstream f(p, std::ios::binary);
  if (!f)
    throw std::runtime_error("Cannot open file: " + p.string());
  f.seekg(0, std::ios::end);
  const auto sz = f.tellg();
  f.seekg(0, std::ios::beg);
  game::Bytes out(static_cast<std::size_t>(sz));
  if (sz > 0)
    f.read(reinterpret_cast<char *>(out.data()), sz);
  return out;
}

assets::Config loadEncryptedCfg(const fs::path &install, std::string_view rel) {
  auto p = resolveCaseInsensitivePath(install, rel);
  if (!p)
    throw std::runtime_error("Missing config: " + std::string(rel));
  auto raw = readWholeFile(*p);
  auto packed = assets::decodePackedContainer(raw);
  if (std::holds_alternative<assets::PackedContainer>(packed)) {
    auto cfg = assets::decodeConfig(std::get<assets::PackedContainer>(packed).decoded);
    if (std::holds_alternative<assets::Config>(cfg))
      return std::get<assets::Config>(std::move(cfg));
  }
  auto cfg = assets::decodeConfig(raw);
  if (!std::holds_alternative<assets::Config>(cfg))
    throw std::runtime_error("Failed to decode config: " + p->string());
  return std::get<assets::Config>(std::move(cfg));
}

std::uint32_t computeStatusMask(const cs::Continuation &c, unsigned slot) {
  std::uint32_t mask = 0u;
  if (slot >= c.world.creatures.size())
    return 0u;
  const auto &a = c.world.creatures[slot];
  const auto *exec = (slot < c.execution.size()) ? &c.execution[slot] : nullptr;
  const auto *m = (slot < c.maintenance.size()) ? &c.maintenance[slot] : nullptr;
  if (a.specialVision != 0u) mask |= (1u << 0);                                    // INVIS
  if (exec && exec->mitigation90 != 0u) mask |= (1u << 1);                         // IRON_SKIN
  if ((m && m->timer94 > 0u) || a.ai.bloodLust) mask |= (1u << 2);                 // BLOOD_LUST
  if (m && m->flight110 != 0u) mask |= (1u << 3);                                  // EARTHBIND
  if (m && m->status114 != 0u) mask |= (1u << 4);                                  // PESTILENCE
  if (m && m->status744 != 0u) mask |= (1u << 5);                                  // ON_FIRE
  if (m && m->status778 != 0u) mask |= (1u << 6);                                  // HASTE
  if (m && m->status77c != 0u) mask |= (1u << 7);                                  // SLOW
  if (m && m->status780 != 0u) mask |= (1u << 8);                                  // FEAR
  if (m && m->status78c != 0u) mask |= (1u << 9);                                  // LUCIFER
  if (m && m->status819 != 0u) mask |= (1u << 10);                                 // LEVITATE
  if (m && m->status8cd != 0) mask |= (1u << 11);                                  // STONE
  if (m && m->status8d5 != 0u) mask |= (1u << 12);                                 // POISON
  return mask;
}

int evtTypeEnumPe32(assets::ScenarioEventType t) {
  switch (t) {
  case assets::ScenarioEventType::none: return 0;
  case assets::ScenarioEventType::command: return 1;
  case assets::ScenarioEventType::dialogue: return 2;
  case assets::ScenarioEventType::deployment: return 3;
  case assets::ScenarioEventType::portal: return 4;
  case assets::ScenarioEventType::trap: return 5;
  case assets::ScenarioEventType::diplomacy: return 6;
  case assets::ScenarioEventType::experience: return 8;
  case assets::ScenarioEventType::flag: return 9;
  default: return -1;
  }
}

std::vector<cs::model::Cell> collectPowerPoints(const cs::Continuation &c,
                                                const enc::Profile &profile) {
  if (c.native.wizards && !c.native.wizards->strategic.powerPoints.empty())
    return c.native.wizards->strategic.powerPoints;
  if (profile.mps && !profile.mps->powerPoints.empty())
    return profile.mps->powerPoints;
  return {};
}

std::uint32_t oracleFnv1a32Byte(std::uint32_t h, std::uint8_t b) {
  h ^= static_cast<std::uint32_t>(b);
  return h * 16777619u;
}

std::uint32_t oracleFnv1a32U32(std::uint32_t h, std::uint32_t v) {
  h = oracleFnv1a32Byte(h, static_cast<std::uint8_t>(v & 0xffu));
  h = oracleFnv1a32Byte(h, static_cast<std::uint8_t>((v >> 8u) & 0xffu));
  h = oracleFnv1a32Byte(h, static_cast<std::uint8_t>((v >> 16u) & 0xffu));
  h = oracleFnv1a32Byte(h, static_cast<std::uint8_t>((v >> 24u) & 0xffu));
  return h;
}

std::uint32_t oracleFmix32(std::uint32_t h) {
  h ^= h >> 16u;
  h *= 0x85ebca6bu;
  h ^= h >> 13u;
  h *= 0xc2b2ae35u;
  h ^= h >> 16u;
  return h;
}

bool isCoreSimEffectType(unsigned etype) {
  switch (etype) {
  case 1u:
  case 2u:
  case 3u:
  case 5u:
  case 6u:
  case 7u:
  case 11u:
  case 13u:
  case 14u:
  case 21u:
  case 25u:
  case 26u:
  case 27u:
  case 30u:
  case 33u:
  case 35u:
  case 36u:
  case 56u:
  case 62u:
  case 65u:
  case 76u:
  case 77u:
    return true;
  default:
    return false;
  }
}

bool isProjectileEffectType(unsigned etype) {
  switch (etype) {
  case 1u:
  case 2u:
  case 3u:
  case 5u:
  case 6u:
  case 7u:
  case 30u:
  case 35u:
  case 36u:
    return true;
  default:
    return false;
  }
}

void appendMagicMistHashJson(std::ostringstream &os,
                             bool &first,
                             unsigned tick,
                             const cs::Continuation &snapC) {
  const auto dims = snapC.world.dimensions;
  const std::uint32_t cellCount =
      (dims.x > 0 && dims.y > 0) ? std::uint32_t(dims.x) * std::uint32_t(dims.y) : 0u;
  struct MistCol {
    int zMin = 127;
    int zMax = -128;
    std::uint16_t ttl = 0u;
  };
  std::map<std::uint32_t, MistCol> cols;
  if (cellCount > 0u && snapC.native.wizards) {
    const auto &ws = *snapC.native.wizards;
    for (std::size_t ei = 0u; ei < ws.effects.size(); ++ei) {
      const auto &ef = ws.effects[ei];
      if (!ef.active || ef.spell != 77u || !ef.extended)
        continue;
      const std::uint64_t mistKey =
          (std::uint64_t(ei) << 32u) | std::uint64_t(ef.generation);
      const auto mit = ws.magicMistColumns.find(mistKey);
      if (mit == ws.magicMistColumns.end())
        continue;
      const std::uint16_t ttl = static_cast<std::uint16_t>(
          std::clamp<unsigned>(ef.extended->remainingTicks, 1u, 65535u));
      for (const auto &[colKey, zRange] : mit->second) {
        const std::uint32_t cx = colKey & 0xffffu;
        const std::uint32_t cy = (colKey >> 16u) & 0xffffu;
        if (cx >= std::uint32_t(dims.x) || cy >= std::uint32_t(dims.y))
          continue;
        const std::uint32_t idx = cy * std::uint32_t(dims.x) + cx;
        auto &mc = cols[idx];
        mc.zMin = std::min(mc.zMin, std::clamp(zRange.first, -128, 127));
        mc.zMax = std::max(mc.zMax, std::clamp(zRange.second, -128, 127));
        mc.ttl = std::max(mc.ttl, ttl);
      }
    }
  }
  std::uint32_t geomHash = cols.empty() ? 0u : 2166136261u;
  std::uint32_t fullHash = cols.empty() ? 0u : 2166136261u;
  std::uint32_t ttlSum = 0u;
  for (const auto &[idx, mc] : cols) {
    const std::uint8_t zMinB = static_cast<std::uint8_t>(static_cast<std::int8_t>(mc.zMin));
    const std::uint8_t zMaxB = static_cast<std::uint8_t>(static_cast<std::int8_t>(mc.zMax));
    const std::uint32_t packed =
        (idx & 0xffffu) | (std::uint32_t(zMinB) << 16u) | (std::uint32_t(zMaxB) << 24u);
    geomHash = oracleFnv1a32U32(geomHash, packed);
    fullHash = oracleFnv1a32U32(fullHash, packed);
    fullHash = oracleFnv1a32U32(fullHash, std::uint32_t(mc.ttl));
    ttlSum += mc.ttl;
  }
  char ghBuf[16];
  char fhBuf[16];
  std::snprintf(ghBuf, sizeof(ghBuf), "0x%08x", geomHash);
  std::snprintf(fhBuf, sizeof(fhBuf), "0x%08x", fullHash);
  if (!first) os << ",\n";
  first = false;
  os << "    {\"tick\":" << tick
     << ",\"geomHash\":\"" << ghBuf << "\""
     << ",\"fullHash\":\"" << fhBuf << "\""
     << ",\"activeCols\":" << cols.size()
     << ",\"ttlSum\":" << ttlSum
     << ",\"activeFlag\":" << (!cols.empty() ? "true" : "false")
     << ",\"phase\":" << (tick & 1u)
     << ",\"reportedActive\":" << std::min<std::size_t>(cols.size(), 65535u)
     << ",\"cellCount\":" << cellCount
     << "}";
}

void appendPopTimersHashJson(std::ostringstream &os,
                             bool &first,
                             unsigned tick,
                             const cs::Continuation &snapC,
                             const enc::Profile &profile,
                             const std::array<int, 8> &peToNativeOwner,
                             const std::function<int(int)> &nativeToPeOwner) {
  std::uint32_t timersHash = 2166136261u;
  std::uint32_t holdersHash = 2166136261u;
  unsigned seenCount = 0u;
  const auto &intel = snapC.native.mapObservationIntel;
  for (std::size_t p = 0u; p < game::kPe32MaxMapObservationPoints; ++p) {
    for (std::size_t peO = 0u; peO < game::kPe32ObservationOwners; ++peO) {
      const int natO = peToNativeOwner[peO];
      const std::uint32_t rawAge =
          (natO >= 0 && natO < 8) ? intel.ticksSinceSeen[p][std::size_t(natO)]
                                  : game::kPe32ObservationPointUnseenAge;
      const std::uint32_t age =
          (rawAge >= game::kPe32ObservationPointUnseenAge) ? std::uint32_t(tick) : rawAge;
      const std::int32_t rawHolder =
          (natO >= 0 && natO < 8) ? intel.lastSeenHolderOwner[p][std::size_t(natO)] : -1;
      const std::int32_t peHolder = (rawHolder >= 0) ? nativeToPeOwner(rawHolder) : -1;
      timersHash = oracleFnv1a32U32(timersHash, age);
      holdersHash = oracleFnv1a32U32(holdersHash, static_cast<std::uint32_t>(peHolder));
      if (age < std::uint32_t(tick))
        ++seenCount;
    }
  }
  const unsigned regenRate = profile.manaSpriteRegenRate;
  std::uint32_t nextMsTick = 0u;
  if (regenRate > 0u && snapC.native.wizards) {
    if (profile.maxManaSprites > 0u && !snapC.native.manaSpriteRespawnCells.empty()) {
      const unsigned k = snapC.native.wizards->manaSpriteRegenTicks;
      nextMsTick = (k <= regenRate) ? (tick + (regenRate - k)) : tick;
    } else {
      const std::uint32_t period = std::uint32_t(regenRate) + 1u;
      const std::uint32_t cycles = (tick > 0u) ? ((std::uint32_t(tick) - 1u) / period) : 0u;
      nextMsTick = cycles * period + std::uint32_t(regenRate);
    }
  }
  const unsigned activeMs = snapC.native.activeManaSpriteCount;
  const unsigned anchorCnt = static_cast<unsigned>(snapC.native.manaSpriteRespawnCells.size());
  const unsigned scanCursor = static_cast<unsigned>(intel.scanCursor) & 0xffu;
  const unsigned maxMs = std::min(profile.maxManaSprites, 255u);
  char thBuf[16];
  char hhBuf[16];
  std::snprintf(thBuf, sizeof(thBuf), "0x%08x", timersHash);
  std::snprintf(hhBuf, sizeof(hhBuf), "0x%08x", holdersHash);
  if (!first) os << ",\n";
  first = false;
  os << "    {\"tick\":" << tick
     << ",\"timersHash\":\"" << thBuf << "\""
     << ",\"holdersHash\":\"" << hhBuf << "\""
     << ",\"nextManaSpriteTick\":" << nextMsTick
     << ",\"activeManaSprites\":" << activeMs
     << ",\"anchorCount\":" << anchorCnt
     << ",\"seenCount\":" << seenCount
     << ",\"scanCursor\":" << scanCursor
     << ",\"maxManaSprites\":" << maxMs
     << ",\"manaSpriteRegenRate\":" << regenRate
     << "}";
}

void appendEffectPoolHashJson(std::ostringstream &os,
                              bool &first,
                              unsigned tick,
                              const cs::Continuation &snapC,
                              const std::vector<enc::MissionPortal> *portals) {
  std::array<std::uint16_t, 89> typeCounts{};
  std::uint32_t allHash = 0u;
  std::uint32_t coreHash = 0u;
  unsigned allCount = 0u;
  unsigned coreCount = 0u;
  unsigned fireCount = 0u;
  unsigned projCount = 0u;

  auto recordEffect = [&](unsigned etype, unsigned spellId, int tx, int ty, int tz) {
    const std::uint32_t h0 = oracleFnv1a32U32(
        2166136261u, (etype & 0xffu) | ((spellId & 0xffffu) << 16u));
    const std::uint32_t h1 = oracleFnv1a32U32(
        h0, (std::uint32_t(tx) & 0xffu) | ((std::uint32_t(ty) & 0xffu) << 8u) |
                ((std::uint32_t(tz) & 0xffu) << 16u));
    const std::uint32_t mh = oracleFmix32(h1);
    allHash += mh;
    ++allCount;
    if (etype < 89u && typeCounts[etype] < 0xffffu)
      ++typeCounts[etype];
    if (isCoreSimEffectType(etype)) {
      coreHash += mh;
      ++coreCount;
    }
    if (etype == 14u)
      ++fireCount;
    if (isProjectileEffectType(etype))
      ++projCount;
  };

  if (snapC.native.wizards) {
    const auto &ws = *snapC.native.wizards;
    const int maxZ = std::max(0, snapC.world.dimensions.z - 1);
    for (unsigned fxSlot = 0u; fxSlot < ws.effects.size(); ++fxSlot) {
      const auto &fx = ws.effects[fxSlot];
      if (!fx.active)
        continue;
      if (fx.extended && fx.spell == 58u &&
          fx.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
          fx.extended->hopsRemaining == 64u) {
        const auto &ex = *fx.extended;
        for (std::size_t k = 0u; k < ex.trailCells.size(); ++k) {
          const unsigned packedMeta =
              (k < fx.placement.parameters.size())
                  ? fx.placement.parameters[k]
                  : ((k - fx.placement.parameters.size() < ex.fireTileMeta.size())
                         ? ex.fireTileMeta[k - fx.placement.parameters.size()]
                         : 0u);
          const unsigned birthTick =
              (k < ex.fireTileBirthTicks.size())
                  ? ex.fireTileBirthTicks[k]
                  : (((packedMeta & 0x7ffu) == 0x7ffu) ? UINT32_MAX : (packedMeta & 0x7ffu));
          if (birthTick == UINT32_MAX)
            continue;
          const auto &fc = ex.trailCells[k];
          int liveZ = fc.z;
          if (!ws.fallingFireTiles.empty()) {
            const std::uint64_t fKey =
                (std::uint64_t(fxSlot & 0xffu) << 40u) |
                (std::uint64_t(fx.generation & 0xffffu) << 24u) |
                (std::uint64_t(fc.x & 0xff) << 16u) |
                (std::uint64_t(fc.y & 0xff) << 8u) |
                std::uint64_t(fc.z & 0xff);
            if (const auto fit = ws.fallingFireTiles.find(fKey);
                fit != ws.fallingFireTiles.end()) {
              liveZ = std::clamp(fit->second.first >> 4, 0, maxZ);
            }
          }
          recordEffect(14u, 58u, fc.x, fc.y, liveZ);
        }
        continue;
      }
      int ex = int(fx.placement.position[0]);
      int ey = int(fx.placement.position[1]);
      int ez = int(fx.placement.position[2]);
      if (fx.extended && ex == 0 && ey == 0 && ez == 0) {
        ex = fx.extended->aim.x;
        ey = fx.extended->aim.y;
        ez = fx.extended->aim.z;
      }
      unsigned etype = fx.placement.type;
      if (etype == 0u) {
        if (!fx.extended && fx.spell == 41u && fx.cure.type != 0u) {
          etype = fx.cure.type;
          if (ex == 0 && ey == 0 && ez == 0) {
            ex = fx.cure.position.x >> 5;
            ey = fx.cure.position.y >> 5;
            ez = fx.cure.position.z >> 4;
          }
        } else if (!fx.extended && fx.spell == 42u && fx.cure.type != 0u) {
          etype = (fx.cure.type == 11u) ? 11u : 76u;
          if (ex == 0 && ey == 0 && ez == 0) {
            ex = fx.cure.position.x >> 5;
            ey = fx.cure.position.y >> 5;
            ez = fx.cure.position.z >> 4;
          }
        } else if (fx.extended) {
          const auto &ext = *fx.extended;
          if (ext.kind == cs::NativeExtendedEffectKind::persistentZone) {
            if (fx.spell == 33u)
              etype = (ext.hopsRemaining == 27u) ? 27u : ((ext.appliedCount == 0u) ? 25u : 26u);
            else if (fx.spell == 58u)
              etype = 14u;
            else if (fx.spell == 65u)
              etype = 33u;
            else if (fx.spell == 35u)
              etype = 56u;
          } else if (ext.kind == cs::NativeExtendedEffectKind::totem) {
            etype = (ext.appliedCount == 0u && ext.pulseCounter > 0u) ? 32u : 33u;
          } else if (ext.kind == cs::NativeExtendedEffectKind::lightning && fx.spell == 34u) {
            etype = ext.resolved ? 36u : 35u;
          } else if (ext.kind == cs::NativeExtendedEffectKind::lightning && fx.spell == 72u) {
            etype = 21u;
          } else if (ext.kind == cs::NativeExtendedEffectKind::lightning && fx.spell == 87u) {
            etype = 46u; // Chain Lightning controller (non-core in Chaos.exe EffectManager)
          }
        }
      }
      if (etype == 33u && fx.extended) {
        const auto pillarSpec = game::pe32TotemPillarSpec(fx.spell);
        if (pillarSpec.valid && pillarSpec.pillarHeight > 1)
          ez = fx.extended->aim.z + (pillarSpec.pillarHeight - 1);
      }
      if (etype > 0u) {
        const unsigned emitSpell =
            (etype == 13u && fx.spell == 50u) ? 0xffffu : fx.spell;
        recordEffect(etype, emitSpell, ex, ey, ez);
      }
    }
  }
  for (const auto &pr : snapC.native.projectiles) {
    if (!pr.active)
      continue;
    if (pr.spell == 98u && pr.placement.parameters[62] > 0u)
      continue;
    const unsigned etype = (pr.placement.type != 0u) ? pr.placement.type : 5u;
    recordEffect(etype, pr.spell, int(pr.placement.position[0]),
                 int(pr.placement.position[1]), int(pr.placement.position[2]));
  }
  if (portals) {
    for (const auto &p : *portals) {
      if (!p.open)
        continue;
      recordEffect(p.effectType, 0xffffu, p.arenaPosition.x, p.arenaPosition.y, p.arenaPosition.z);
    }
  }

  unsigned distinctTypes = 0u;
  std::uint32_t histHash = 0u;
  if (allCount > 0u) {
    histHash = 2166136261u;
    for (unsigned i = 0u; i < 89u; ++i) {
      if (typeCounts[i] > 0u)
        ++distinctTypes;
      histHash = oracleFnv1a32U32(histHash, std::uint32_t(typeCounts[i]));
    }
  }
  char ahBuf[16], hhBuf[16], chBuf[16];
  std::snprintf(ahBuf, sizeof(ahBuf), "0x%08x", allHash);
  std::snprintf(hhBuf, sizeof(hhBuf), "0x%08x", histHash);
  std::snprintf(chBuf, sizeof(chBuf), "0x%08x", coreHash);
  if (!first) os << ",\n";
  first = false;
  os << "    {\"tick\":" << tick
     << ",\"allHash\":\"" << ahBuf << "\""
     << ",\"typeHistHash\":\"" << hhBuf << "\""
     << ",\"coreHash\":\"" << chBuf << "\""
     << ",\"allCount\":" << allCount
     << ",\"coreCount\":" << coreCount
     << ",\"distinctTypes\":" << distinctTypes
     << ",\"effectHighWater\":" << allCount
     << ",\"fireCount\":" << fireCount
     << ",\"projectileCount\":" << projCount
     << "}";
}

void appendDoorTrapPortalJson(std::ostringstream &os,
                              bool &first,
                              unsigned tick,
                              const cs::Continuation &snapC,
                              const enc::CampaignMissionSession *mission,
                              const assets::ScenarioScript *qbScript = nullptr) {
  const auto dims = snapC.world.dimensions;
  const std::size_t expectedCells =
      (dims.x > 0 && dims.y > 0 && dims.z > 0)
          ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
          : 0u;
  std::uint32_t doorsHash = 2166136261u;
  unsigned unlockedDoorCells = 0u;
  unsigned lockedDoorCells = 0u;
  if (expectedCells > 0u && snapC.native.cells.size() == expectedCells) {
    for (std::size_t idx = 0u; idx < expectedCells; ++idx) {
      const std::uint32_t df = static_cast<std::uint32_t>(snapC.native.cells[idx].flags) & 0x0180u;
      if (df == 0u)
        continue;
      if ((df & 0x0080u) != 0u)
        ++unlockedDoorCells;
      if ((df & 0x0100u) != 0u)
        ++lockedDoorCells;
      doorsHash = oracleFnv1a32U32(
          doorsHash, (std::uint32_t(idx) & 0xffffffu) | ((df >> 7u) << 24u));
    }
  }
  if (unlockedDoorCells == 0u && lockedDoorCells == 0u)
    doorsHash = 0u;

  std::uint32_t trapsHash = 2166136261u;
  unsigned trapTotal = 0u;
  unsigned trapActive = 0u;
  unsigned trapCompleted = 0u;
  std::uint32_t portalsHash = 0u;
  unsigned openPortals = 0u;
  bool portalActiveFlag = false;
  if (mission) {
    const auto &scriptEvts = mission->runner().script().events;
    const auto rSnap = mission->runner().snapshot();
    std::set<std::uint32_t> seenIds;
    for (std::size_t i = 0u; i < scriptEvts.size() && i < rSnap.slots.size(); ++i) {
      const auto &ev = scriptEvts[i];
      if (!seenIds.insert(ev.id).second)
        continue;
      if (!ev.valid || ev.type != assets::ScenarioEventType::trap)
        continue;
      const auto &sl = rSnap.slots[i];
      unsigned st = 0u;
      if (sl.completed)
        st = 2u;
      else if (sl.activeCommand || sl.activeDialogue || sl.dialogueDismissRemaining > 0 ||
               sl.prePauseRemaining >= 0 || sl.postPauseRemaining > 0)
        st = 1u;
      const std::int32_t limit = ev.numberOfActions.value_or(1);
      std::uint32_t rem = 0u;
      if (st != 2u) {
        rem = (limit <= 0)
                  ? 0xffffffffu
                  : static_cast<std::uint32_t>(
                        std::max<std::int32_t>(0, limit - int(sl.actionsExecuted)));
      }
      ++trapTotal;
      if (st == 2u)
        ++trapCompleted;
      else if (st == 1u)
        ++trapActive;
      trapsHash = oracleFnv1a32U32(trapsHash, (ev.id & 0xffffu) | (st << 16u));
      trapsHash = oracleFnv1a32U32(trapsHash, rem);
    }
    for (const auto &p : mission->portals()) {
      if (!p.open)
        continue;
      const std::uint32_t key =
          (std::uint32_t(p.arenaPosition.x) & 0xffu) |
          ((std::uint32_t(p.arenaPosition.y) & 0xffu) << 8u) |
          ((std::uint32_t(p.arenaPosition.z) & 0xffu) << 16u) |
          ((p.effectType & 0xffu) << 24u);
      portalsHash += oracleFmix32(oracleFnv1a32U32(2166136261u, key));
      ++openPortals;
      if (p.entryStarted)
        portalActiveFlag = true;
    }
  } else if (qbScript) {
    // Exact Chaos.exe EventManager::LoadScript (0x0055aa49): Quick Battle loads
    // Realms/Multiplayer/MultiplayerScript<regionId>.CFG sequentially for
    // contiguous [EVENT_1], [EVENT_2], ..., stopping at the first missing ID
    // (e.g. MultiplayerScript36.CFG loads EVENT_1..25 and stops before EVENT_28).
    std::map<std::uint32_t, const assets::ScenarioEvent *> byId;
    for (const auto &ev : qbScript->events)
      byId.emplace(ev.id, &ev);
    for (std::uint32_t eid = 1u; ; ++eid) {
      const auto it = byId.find(eid);
      if (it == byId.end())
        break;
      const auto &ev = *it->second;
      if (!ev.valid || ev.type != assets::ScenarioEventType::trap)
        continue;
      const std::int32_t limit = ev.numberOfActions.value_or(1);
      const std::uint32_t rem =
          (limit <= 0) ? 0xffffffffu
                       : static_cast<std::uint32_t>(std::max<std::int32_t>(0, limit));
      ++trapTotal;
      trapsHash = oracleFnv1a32U32(trapsHash, ev.id & 0xffffu);
      trapsHash = oracleFnv1a32U32(trapsHash, rem);
    }
  }
  if (trapTotal == 0u)
    trapsHash = 0u;

  char dhBuf[16], thBuf[16], phBuf[16];
  std::snprintf(dhBuf, sizeof(dhBuf), "0x%08x", doorsHash);
  std::snprintf(thBuf, sizeof(thBuf), "0x%08x", trapsHash);
  std::snprintf(phBuf, sizeof(phBuf), "0x%08x", portalsHash);
  if (!first) os << ",\n";
  first = false;
  os << "    {\"tick\":" << tick
     << ",\"doorsHash\":\"" << dhBuf << "\""
     << ",\"trapsHash\":\"" << thBuf << "\""
     << ",\"portalsHash\":\"" << phBuf << "\""
     << ",\"unlockedDoorCells\":" << unlockedDoorCells
     << ",\"lockedDoorCells\":" << lockedDoorCells
     << ",\"trapTotal\":" << trapTotal
     << ",\"trapActive\":" << trapActive
     << ",\"trapCompleted\":" << trapCompleted
     << ",\"openPortals\":" << openPortals
     << ",\"portalActiveFlag\":" << (portalActiveFlag ? "true" : "false")
     << ",\"portalAuxCount\":0"
     << "}";
}

void appendOrderRouteHashJson(std::ostringstream &os,
                              bool &first,
                              unsigned tick,
                              const cs::Continuation &snapC,
                              const std::map<unsigned, unsigned> *liveNativeToPe32) {
  auto mapSlot = [&](unsigned nativeSlot) -> unsigned {
    if (liveNativeToPe32) {
      if (auto it = liveNativeToPe32->find(nativeSlot); it != liveNativeToPe32->end())
        return it->second;
    }
    return nativeSlot;
  };
  std::vector<std::pair<unsigned, unsigned>> livingSorted; // (pe32Slot, nativeSlot)
  for (unsigned s = 0u; s < snapC.world.creatures.size(); ++s) {
    const auto &a = snapC.world.creatures[s];
    if (a.ai.active && a.ai.health > 0u)
      livingSorted.emplace_back(mapSlot(s), s);
  }
  std::sort(livingSorted.begin(), livingSorted.end());

  std::uint32_t facingHash = 2166136261u;
  std::uint32_t routeHash = 2166136261u;
  std::uint32_t orderHash = 2166136261u;
  unsigned livingCount = 0u;
  unsigned routingCount = 0u;
  unsigned movingCount = 0u;
  unsigned orderedCreatures = 0u;
  unsigned totalOrders = 0u;
  unsigned followingCount = 0u;

  for (const auto &[peSlot, natSlot] : livingSorted) {
    const auto &a = snapC.world.creatures[natSlot];
    ++livingCount;
    const std::uint32_t facing =
        (natSlot < snapC.actions.motion.size()) ? (snapC.actions.motion[natSlot].direction & 7u) : 0u;
    const std::uint32_t motionActive = a.ai.motion ? 1u : 0u;
    const std::uint32_t routePresent = (a.ai.marker != 0u) ? 1u : 0u;
    const std::uint32_t substate = a.substate & 0xffu;
    const std::uint32_t routePhase = a.routePhase & 0xffu;
    const std::int32_t followRaw =
        (natSlot < snapC.execution.size()) ? snapC.execution[natSlot].follow : -1;
    std::uint32_t followPacked = 0xffu;
    if (followRaw >= 0) {
      const unsigned fPe = mapSlot(unsigned(followRaw));
      if (fPe < 255u)
        followPacked = fPe;
    }

    facingHash = oracleFnv1a32U32(
        facingHash, (peSlot & 0xffffu) | (facing << 16u) | (motionActive << 20u) |
                        (routePresent << 21u) | (substate << 24u));
    if (routePresent != 0u)
      ++routingCount;
    if (motionActive != 0u)
      ++movingCount;
    if (followRaw >= 0)
      ++followingCount;

    if (routePresent != 0u || a.ai.behavior == 2u || followRaw >= 0) {
      const std::uint32_t rdx = static_cast<std::uint32_t>(a.destination.x) & 0xffu;
      const std::uint32_t rdy = static_cast<std::uint32_t>(a.destination.y) & 0xffu;
      const std::uint32_t rdz = static_cast<std::uint32_t>(a.destination.z) & 0xffu;
      routeHash = oracleFnv1a32U32(
          routeHash, (peSlot & 0xffffu) | (routePhase << 16u) | (routePresent << 24u));
      routeHash = oracleFnv1a32U32(
          routeHash, rdx | (rdy << 8u) | (rdz << 16u) | (followPacked << 24u));
    }

    if (natSlot < snapC.execution.size() && !snapC.execution[natSlot].orders.empty()) {
      const auto &ex = snapC.execution[natSlot];
      const unsigned ordCnt = static_cast<unsigned>(std::min<std::size_t>(ex.orders.size(), 32u));
      const auto *headOrd = &ex.orders.front();
      if (ex.orderCursor) {
        for (const auto &ord : ex.orders) {
          if (ord.serial == *ex.orderCursor) {
            headOrd = &ord;
            break;
          }
        }
      }
      const std::uint32_t hKind = headOrd->kind & 0xffu;
      const std::uint32_t hDx = static_cast<std::uint32_t>(headOrd->destination.x) & 0xffu;
      const std::uint32_t hDy = static_cast<std::uint32_t>(headOrd->destination.y) & 0xffu;
      const std::uint32_t hDz = static_cast<std::uint32_t>(headOrd->destination.z) & 0xffu;
      std::uint32_t hTgt = 0xffu;
      if (headOrd->target >= 0) {
        const unsigned tPe = mapSlot(unsigned(headOrd->target));
        if (tPe < 255u)
          hTgt = tPe;
      }
      ++orderedCreatures;
      totalOrders += ordCnt;
      orderHash = oracleFnv1a32U32(
          orderHash, (peSlot & 0xffffu) | ((ordCnt & 0xffu) << 16u) | (hKind << 24u));
      orderHash = oracleFnv1a32U32(
          orderHash, hDx | (hDy << 8u) | (hDz << 16u) | (hTgt << 24u));
    }
  }

  if (livingCount == 0u)
    facingHash = 0u;
  if (routingCount == 0u && followingCount == 0u && routeHash == 2166136261u)
    routeHash = 0u;
  if (totalOrders == 0u)
    orderHash = 0u;

  char fhBuf[16], rhBuf[16], ohBuf[16];
  std::snprintf(fhBuf, sizeof(fhBuf), "0x%08x", facingHash);
  std::snprintf(rhBuf, sizeof(rhBuf), "0x%08x", routeHash);
  std::snprintf(ohBuf, sizeof(ohBuf), "0x%08x", orderHash);
  if (!first) os << ",\n";
  first = false;
  os << "    {\"tick\":" << tick
     << ",\"facingHash\":\"" << fhBuf << "\""
     << ",\"routeHash\":\"" << rhBuf << "\""
     << ",\"orderHash\":\"" << ohBuf << "\""
     << ",\"livingCount\":" << livingCount
     << ",\"routingCount\":" << routingCount
     << ",\"movingCount\":" << movingCount
     << ",\"orderedCreatures\":" << orderedCreatures
     << ",\"totalOrders\":" << totalOrders
     << ",\"followingCount\":" << followingCount
     << "}";
}

void appendOwnerBrainHashJson(std::ostringstream &os,
                              bool &first,
                              unsigned tick,
                              const cs::Continuation &snapC,
                              const enc::Profile &profile,
                              const std::function<int(int)> &nativeToPeOwner) {
  auto emitBrain = [&](unsigned brainId,
                       bool lockstepAvail,
                       unsigned phase,
                       unsigned clock,
                       std::uint32_t tasksHash,
                       std::uint32_t kindHistHash,
                       unsigned sourceCount,
                       unsigned activeTaskCount,
                       unsigned pendingRootsCount,
                       unsigned execPendingCount,
                       unsigned q0,
                       unsigned q1,
                       unsigned q2,
                       unsigned nextSerialMod256) {
    char thBuf[16], khBuf[16];
    std::snprintf(thBuf, sizeof(thBuf), "0x%08x", tasksHash);
    std::snprintf(khBuf, sizeof(khBuf), "0x%08x", kindHistHash);
    if (!first) os << ",\n";
    first = false;
    os << "    {\"tick\":" << tick
       << ",\"brainId\":" << brainId
       << ",\"lockstepAvailable\":" << (lockstepAvail ? "true" : "false")
       << ",\"phase\":" << (phase & 0xffu)
       << ",\"clock\":" << (clock & 0xffffu)
       << ",\"tasksHash\":\"" << thBuf << "\""
       << ",\"kindHistHash\":\"" << khBuf << "\""
       << ",\"sourceCount\":" << sourceCount
       << ",\"activeTaskCount\":" << activeTaskCount
       << ",\"pendingRootsCount\":" << pendingRootsCount
       << ",\"execPendingCount\":" << execPendingCount
       << ",\"specialQueues\":[" << (q0 & 0xffu) << "," << (q1 & 0xffu) << "," << (q2 & 0xffu) << "]"
       << ",\"nextSerialMod256\":" << (nextSerialMod256 & 0xffu)
       << "}";
  };

  if (profile.pe32DualOwnerBrain) {
    for (unsigned b = 0u; b < 2u; ++b) {
      const auto &br = profile.pe32DualOwnerBrain->brains[b];
      std::array<std::uint8_t, 64> kindHist{};
      std::uint32_t tasksHash = 0u;
      for (const auto &[serial, task] : br.tasks) {
        (void)serial;
        const std::uint32_t tkind = task.kind & 0xffu;
        const int peOwn = nativeToPeOwner(int(task.owner));
        const std::uint32_t towner = (peOwn >= 0 && peOwn < 255) ? std::uint32_t(peOwn) : 0xffu;
        const std::uint32_t tresult = task.complete ? 1u : 0u;
        const std::uint32_t texpires = static_cast<std::uint32_t>(task.expires);
        if (tkind < 64u && kindHist[tkind] < 255u)
          ++kindHist[tkind];
        std::uint32_t th = oracleFnv1a32U32(2166136261u, tkind | (towner << 8u) | (tresult << 16u));
        th = oracleFnv1a32U32(th, texpires);
        tasksHash += oracleFmix32(th);
      }
      std::uint32_t kindHistHash = 0u;
      if (!br.tasks.empty()) {
        kindHistHash = 2166136261u;
        for (std::uint8_t c : kindHist)
          kindHistHash = oracleFnv1a32Byte(kindHistHash, c);
      }
      emitBrain(
          b, true, br.driver.phase,
          static_cast<unsigned>(std::max(0, br.driver.clock)),
          tasksHash, kindHistHash,
          static_cast<unsigned>(br.storage.manager.nodes.size()),
          static_cast<unsigned>(br.tasks.size()),
          static_cast<unsigned>(br.storage.pendingRoots.size()),
          static_cast<unsigned>(br.driver.execution.size()),
          static_cast<unsigned>(br.storage.pending.general.size()),
          static_cast<unsigned>(br.storage.pending.wizard.size()),
          static_cast<unsigned>(br.storage.pending.other.size()),
          br.nextSerial & 0xffu);
    }
    return;
  }

  unsigned b0Src = 0u, b0Tasks = 0u, b0Pend = 0u, b0Exec = 0u, b0Clock = 0u, b0Phase = 0u;
  unsigned b0Q0 = 0u, b0Q1 = 0u, b0Q2 = 0u, b0Serial = 1u;
  if (snapC.native.ownerSources) {
    const auto &osrc = *snapC.native.ownerSources;
    b0Src = static_cast<unsigned>(osrc.storage.manager.nodes.size());
    b0Pend = static_cast<unsigned>(osrc.storage.pendingRoots.size());
    b0Q0 = static_cast<unsigned>(osrc.storage.pending.general.size());
    b0Q1 = static_cast<unsigned>(osrc.storage.pending.wizard.size());
    b0Q2 = static_cast<unsigned>(osrc.storage.pending.other.size());
    b0Serial = osrc.nextSerial & 0xffu;
    if (osrc.driver) {
      b0Clock = static_cast<unsigned>(std::max(0, osrc.driver->clock));
      b0Phase = osrc.driver->phase;
      b0Exec = static_cast<unsigned>(osrc.driver->execution.size());
    }
    for (const auto &sp : osrc.planners) {
      if (sp.planner && sp.planner->active)
        ++b0Tasks;
    }
  }
  emitBrain(0u, false, b0Phase, b0Clock, 0u, 0u, b0Src, b0Tasks, b0Pend, b0Exec,
            b0Q0, b0Q1, b0Q2, b0Serial);
  unsigned b1Src = 0u, b1Tasks = 0u, b1Serial = 1u;
  if (snapC.native.wizards) {
    b1Src = static_cast<unsigned>(snapC.native.wizards->controllers.size());
    b1Serial = snapC.native.wizards->nextSerial & 0xffu;
    for (const auto &ctrl : snapC.native.wizards->controllers) {
      if (ctrl.active)
        ++b1Tasks;
    }
  }
  emitBrain(1u, false, 0u, tick, 0u, 0u, b1Src, b1Tasks, 0u, 0u, 0u, 0u, 0u, b1Serial);
}

void writeIntArray28(std::ostream &os, const std::array<int, 28> &arr) {
  os << "[";
  for (std::size_t i = 0; i < 28; ++i) {
    if (i) os << ",";
    os << arr[i];
  }
  os << "]";
}

void writeCreatureSnapshotJson(std::ostream &os,
                               const enc::CampaignMissionSession &mission,
                               const cs::Continuation &c,
                               const enc::Profile &profile,
                               unsigned slot,
                               const std::map<unsigned, unsigned> *liveNativeToPe32 = nullptr) {
  const auto &a = c.world.creatures[slot];
  const bool isWiz = cs::model::isWizardKind(a.ai.kind);
  std::uint32_t manaFp8 = 0u;
  std::uint32_t maxMana = 0u;
  if (isWiz && c.native.wizards) {
    if (slot < c.native.wizards->admission.resource.size())
      manaFp8 = c.native.wizards->admission.resource[slot];
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == slot) {
        maxMana = ctrl.maximumMana;
        break;
      }
    }
  }
  unsigned mr = (slot < c.execution.size()) ? c.execution[slot].power84 : 0u;
  if (mr == 0u) {
    auto it = profile.dynamicSpecies.find(a.ai.type);
    if (it != profile.dynamicSpecies.end())
      mr = it->second.magicResist;
  }
  // Exact Chaos.exe creature+0xfc (gateFC) matches oracle_observer.c on_pop directly.
  const bool onPop = (a.ai.active && a.ai.gateFC != 0u);
  const std::uint32_t statusMask = computeStatusMask(c, slot);
  const auto *exec = (slot < c.execution.size()) ? &c.execution[slot] : nullptr;
  const auto *m = (slot < c.maintenance.size()) ? &c.maintenance[slot] : nullptr;
  const unsigned stMr = std::min(255u, mr);
  const int stStone =
      !m ? 0 : (m->status8cd < 0 ? -1 : std::min(254, m->status8cd));
  const unsigned stInvis = std::min(65535u, a.specialVision);
  const unsigned stIronSkin = std::min(65535u, exec ? exec->mitigation90 : 0u);
  const unsigned stBloodLust = std::min(65535u, m ? m->timer94 : 0u);
  const unsigned stEarthbind = std::min(65535u, m ? m->flight110 : 0u);
  const unsigned stOnFire = std::min(65535u, m ? m->status744 : 0u);
  const unsigned stHaste = std::min(65535u, m ? m->status778 : 0u);
  const unsigned stSlow = std::min(65535u, m ? m->status77c : 0u);
  const unsigned stFear = std::min(65535u, m ? m->status780 : 0u);
  const unsigned stLevitate = std::min(65535u, m ? m->status819 : 0u);
  const unsigned stPoison = std::min(255u, m ? m->status8d5 : 0u);
  const bool stPestilence = (m && m->status114 != 0u);
  const bool stLucifer = (m && m->status78c != 0u);
  const int fineX = a.finePosition.x;
  const int fineY = a.finePosition.y;
  const int fineZ = a.finePosition.z;
  const int bodyAnimSeq =
      (slot < c.native.animation.size() && c.native.animation[slot].body.bound)
          ? int(c.native.animation[slot].body.sequence)
          : -1;

  unsigned pe32Species =
      (isWiz && slot > 0u && slot <= 3u) ? (23u + slot) : a.ai.type;
  if (isWiz && slot > 0u) {
    for (const auto &binding : mission.actors()) {
      if (binding.isWizard && binding.slot == slot &&
          (binding.speciesId == 0 ||
           (binding.speciesId >= 24 && binding.speciesId <= 26))) {
        pe32Species = static_cast<unsigned>(binding.speciesId);
        break;
      }
    }
  }
  unsigned pe32SlotOut = slot;
  if (liveNativeToPe32) {
    if (const auto it = liveNativeToPe32->find(slot); it != liveNativeToPe32->end())
      pe32SlotOut = it->second;
  } else if (slot < c.native.pe32PhaseSlots.size() &&
             c.native.pe32PhaseSlots[slot] != UINT32_MAX) {
    pe32SlotOut = c.native.pe32PhaseSlots[slot];
  }
  os << "{\"slot\":" << slot
     << ",\"pe32Slot\":" << pe32SlotOut
     << ",\"species\":" << a.ai.type
     << ",\"pe32Species\":" << pe32Species
     << ",\"owner\":" << a.ai.owner
     << ",\"pe32Owner\":" << mission.pe32OwnerForNativeOwner(a.ai.owner)
     << ",\"isWizard\":" << (isWiz ? "true" : "false")
     << ",\"hp\":" << a.ai.health
     << ",\"maxHealth\":" << a.ai.maximumHealth
     << ",\"manaFp8\":" << manaFp8
     << ",\"maxMana\":" << maxMana
     << ",\"magicResist\":" << mr
     << ",\"bravery\":" << a.ai.bravery
     << ",\"onPoP\":" << (onPop ? 1 : 0)
     << ",\"airborne\":" << (a.ai.flying ? "true" : "false")
     << ",\"behavior\":" << a.ai.behavior
     << ",\"substate\":" << a.substate
     << ",\"action\":" << a.ai.action
     << ",\"targetSlot\":" << a.ai.target
     << ",\"destination\":[" << a.destination.x << "," << a.destination.y << "," << a.destination.z << "]"
     << ",\"cell\":[" << a.ai.position.x << "," << a.ai.position.y << "," << a.ai.position.z << "]"
     << ",\"fine\":[" << fineX << "," << fineY << "," << fineZ << "]"
     << ",\"animSeq\":" << bodyAnimSeq
     << ",\"statusMask\":" << statusMask
     << ",\"statuses\":{"
     << "\"magicResist\":" << stMr
     << ",\"stone\":" << stStone
     << ",\"invisibility\":" << stInvis
     << ",\"ironSkin\":" << stIronSkin
     << ",\"bloodLust\":" << stBloodLust
     << ",\"earthbind\":" << stEarthbind
     << ",\"onFire\":" << stOnFire
     << ",\"haste\":" << stHaste
     << ",\"slow\":" << stSlow
     << ",\"fear\":" << stFear
     << ",\"levitate\":" << stLevitate
     << ",\"poison\":" << stPoison
     << ",\"pestilence\":" << (stPestilence ? "true" : "false")
     << ",\"lucifer\":" << (stLucifer ? "true" : "false")
     << "}}";
}

void writeStaticTablesJson(std::ostream &os,
                           const fs::path &install,
                           const enc::Profile &profile,
                           const cs::Continuation &c) {
  const auto creatureCfg = loadEncryptedCfg(install, "CFG/Encrypted/creature.cfg");
  const auto hthCfg = loadEncryptedCfg(install, "CFG/Encrypted/hth.cfg");
  const assets::Animation emptyAni{};

  auto parseCfgInt = [&](const assets::Config &cfg, const std::string &sec,
                         const char *key, int fallback) -> int {
    const auto *val = cfg.find(sec, key);
    if (!val || val->empty())
      return fallback;
    try {
      return std::stoi(*val);
    } catch (...) {
      return fallback;
    }
  };
  auto parseHthRow = [&](const char *sec, unsigned sp) -> std::array<int, 28> {
    std::array<int, 28> row{};
    char keyBuf[32];
    std::snprintf(keyBuf, sizeof(keyBuf), "Creat_%02u", sp);
    const auto *val = hthCfg.find(sec, keyBuf);
    if (!val)
      return row;
    std::string s = *val;
    std::replace(s.begin(), s.end(), ',', ' ');
    std::istringstream iss(s);
    for (std::size_t k = 0; k < 28 && (iss >> row[k]); ++k) {
    }
    return row;
  };

  // 1. CreatureDef[0..27] + HTH matrices
  os << "  \"creatureDefs\": [\n";
  for (unsigned sp = 0u; sp < 28u; ++sp) {
    enc::LoadedSpecies ls;
    bool viaLoader = false;
    auto it = profile.dynamicSpecies.find(sp);
    if (it != profile.dynamicSpecies.end()) {
      ls = it->second;
      viaLoader = true;
    } else if (sp >= 1u && sp <= 23u) {
      ls = enc::loadSpeciesProfile(creatureCfg, hthCfg, sp, 0u, emptyAni,
                                   profile.native.defaultScalar);
      viaLoader = true;
    } else {
      const std::string sec = "CREATURE_" + std::to_string(sp);
      ls.type = sp;
      // Exact Chaos.exe CreatureType::Load clamps: Health [1, 500], ImmuneSystem [1, 100].
      ls.maximumHealth = unsigned(std::clamp(parseCfgInt(creatureCfg, sec, "Health", 1), 1, 500));
      ls.magicResist = unsigned(std::max(0, parseCfgInt(creatureCfg, sec, "MagicResist", 0)));
      ls.bravery = parseCfgInt(creatureCfg, sec, "Bravery", 0);
      ls.burnTime = unsigned(std::max(0, parseCfgInt(creatureCfg, sec, "BurnTime", 0)));
      ls.burnDamage = unsigned(std::max(0, parseCfgInt(creatureCfg, sec, "BurnDamage", 0)));
      ls.weight = unsigned(std::max(0, parseCfgInt(creatureCfg, sec, "Weight", 0)));
      ls.fireRange = parseCfgInt(creatureCfg, sec, "FireRange", 0);
      ls.fireRate = unsigned(std::max(0, parseCfgInt(creatureCfg, sec, "FireRate", 0)));
      ls.sight.range = parseCfgInt(creatureCfg, sec, "ViewRange", 0);
      ls.intelligence = unsigned(std::max(0, parseCfgInt(creatureCfg, sec, "Intelligence", 0)));
      ls.nativeType.periodicResistance =
          unsigned(std::clamp(parseCfgInt(creatureCfg, sec, "ImmuneSystem", 1), 1, 100));
      ls.nativeType.width = std::max(1, parseCfgInt(creatureCfg, sec, "TileSizeXY", 1));
      ls.nativeType.height = std::max(1, parseCfgInt(creatureCfg, sec, "TileHeight", 1));
      ls.flyingHeight = unsigned(std::max(0, parseCfgInt(creatureCfg, sec, "FlyingHeight", 0)));
      ls.canFly = parseCfgInt(creatureCfg, sec, "FlyingSpeed", 0) > 0;
      ls.hth = parseHthRow("HTH_Matrix", sp);
      ls.stun = parseHthRow("Stun_Matrix", sp);
      ls.lrc = parseHthRow("LRC_Matrix", sp);
      ls.taunt = parseHthRow("Taunt_Matrix", sp);
      ls.allyRadius = parseHthRow("Assist_Matrix", sp);
      ls.enemyRadius = parseHthRow("FearHate_Matrix", sp);
      ls.retaliateThreshold = parseHthRow("ResponsetoLRC_Matrix", sp);
    }
    if (sp > 0u) os << ",\n";
    os << "    {\"species\":" << sp
       << ",\"viaSpeciesLoader\":" << (viaLoader ? "true" : "false")
       << ",\"health\":" << ls.maximumHealth
       << ",\"magicResist\":" << ls.magicResist
       << ",\"bravery\":" << ls.bravery
       << ",\"burnTime\":" << ls.burnTime
       << ",\"burnDamage\":" << ls.burnDamage
       << ",\"weight\":" << ls.weight
       << ",\"fireRange\":" << ls.fireRange
       << ",\"fireRate\":" << ls.fireRate
       << ",\"viewRange\":" << ls.sight.range
       << ",\"intelligence\":" << ls.intelligence
       << ",\"immuneSystem\":" << ls.nativeType.periodicResistance
       << ",\"tileSizeXY\":" << ls.nativeType.width
       << ",\"tileHeight\":" << ls.nativeType.height
       << ",\"flyingHeight\":" << ls.flyingHeight
       << ",\"canFly\":" << (ls.canFly ? "true" : "false")
       << ",\"matrices\":{\"HTH_Matrix\":";
    writeIntArray28(os, ls.hth);
    os << ",\"Stun_Matrix\":";
    writeIntArray28(os, ls.stun);
    os << ",\"LRC_Matrix\":";
    writeIntArray28(os, ls.lrc);
    os << ",\"Taunt_Matrix\":";
    writeIntArray28(os, ls.taunt);
    os << ",\"Assist_Matrix\":";
    writeIntArray28(os, ls.allyRadius);
    os << ",\"FearHate_Matrix\":";
    writeIntArray28(os, ls.enemyRadius);
    os << ",\"ResponsetoLRC_Matrix\":";
    writeIntArray28(os, ls.retaliateThreshold);
    os << "}}";
  }
  os << "\n  ],\n";

  // 2. SpellDef[0..102]
  os << "  \"spellDefs\": [\n";
  for (unsigned sid = 0u; sid < 103u; ++sid) {
    int manaCost = 0, strength = 0, damage = 0, duration = 0, speed = 0, radiusTiles = 0;
    unsigned alignmentNative = 1u, balanceAmount = 0u;
    bool checkMR = false, checkIT = false, checkBR = false;
    if (c.native.wizards) {
      const auto &ws = *c.native.wizards;
      if (sid < ws.admission.spells.size())
        manaCost = int(ws.admission.spells[sid].cost);
      if (sid < ws.spells.size()) {
        duration = ws.spells[sid].duration;
        speed = ws.spells[sid].speed;
      }
      if (sid < ws.spellMeta.size()) {
        const auto &m = ws.spellMeta[sid];
        damage = m.damage;
        strength = m.strength;
        radiusTiles = int(m.radius);
        alignmentNative = m.alignment;
        balanceAmount = m.balanceAmount;
        checkMR = m.checkMR;
        checkIT = m.checkIT;
        checkBR = m.checkBR;
      }
    }
    // Native and PE32 both encode alignment as 0=LAW, 1=NEUTRAL, 2=CHAOS.
    const unsigned alignmentPe32 = alignmentNative;
    // Map native radius tiles (3=SMALL,5=MEDIUM,7=LARGE) -> PE32 enum (0,1,2)
    unsigned radiusPe32 = 0u;
    if (radiusTiles >= 7) radiusPe32 = 2u;
    else if (radiusTiles >= 5) radiusPe32 = 1u;

    if (sid > 0u) os << ",\n";
    os << "    {\"spellId\":" << sid
       << ",\"manaCost\":" << manaCost
       << ",\"spellStrength\":" << strength
       << ",\"damage\":" << damage
       << ",\"duration\":" << duration
       << ",\"speed\":" << speed
       << ",\"alignment\":" << alignmentPe32
       << ",\"balanceAmount\":" << balanceAmount
       << ",\"radius\":" << radiusPe32
       << ",\"doMRCheck\":" << (checkMR ? 1 : 0)
       << ",\"doITCheck\":" << (checkIT ? 1 : 0)
       << ",\"doBRCheck\":" << (checkBR ? 1 : 0)
       << "}";
  }
  os << "\n  ],\n";

  // 3. ObjectSpec[0..122]
  os << "  \"objectSpecs\": [\n";
  for (unsigned oid = 0u; oid < 123u; ++oid) {
    const auto *spec = profile.artifactCatalog.find(oid);
    if (oid > 0u) os << ",\n";
    if (spec) {
      unsigned usedBy = 0u;
      if (spec->usableByWizard && !spec->usableByCreature) usedBy = 1u;
      else if (spec->usableByCreature) usedBy = 2u;
      os << "    {\"objectId\":" << oid
         << ",\"data1\":" << spec->data1
         << ",\"data2\":" << spec->data2
         << ",\"data3\":" << spec->data3
         << ",\"data4\":" << spec->initialCharges
         << ",\"occurance\":" << spec->occurrence
         << ",\"usedBy\":" << usedBy
         << "}";
    } else {
      os << "    {\"objectId\":" << oid << ",\"missing\":true}";
    }
  }
  os << "\n  ]";
}

void writeRegionInitStateJson(std::ostream &os,
                              const enc::LoadedCampaignMission &loaded,
                              const enc::CampaignMissionSession &mission,
                              unsigned dumpTick) {
  const auto &c = mission.continuation();
  const auto &profile = mission.profile();
  const auto &runner = mission.runner();
  const auto &script = runner.script();
  const auto snap = runner.snapshot();

  unsigned activeCreatures = 0u;
  for (const auto &a : c.world.creatures)
    if (a.ai.active) ++activeCreatures;
  unsigned activeWobjs = 0u;
  for (const auto &o : c.native.worldObjects)
    if (o.active) ++activeWobjs;

  // Deduplicate [EVENT_N] by first occurrence (matching Chaos.exe sequential [EVENT_1..N]
  // GetPrivateProfileString lookup; e.g. MedievalScript5.CFG has duplicate [EVENT_52] blocks).
  std::vector<std::size_t> uniqueEvtIndices;
  {
    std::vector<std::uint32_t> seenIds;
    for (std::size_t i = 0; i < script.events.size(); ++i) {
      const std::uint32_t id = script.events[i].id;
      if (std::find(seenIds.begin(), seenIds.end(), id) == seenIds.end()) {
        seenIds.push_back(id);
        uniqueEvtIndices.push_back(i);
      }
    }
  }

  const auto popCells = collectPowerPoints(c, profile);
  os << "{\n";
  os << "    \"realm\": \"" << jsonEscape(loaded.realm) << "\",\n";
  os << "    \"regionId\": " << loaded.regionId << ",\n";
  os << "    \"regionName\": \"" << jsonEscape(loaded.regionName) << "\",\n";
  os << "    \"scriptPath\": \"" << jsonEscape(loaded.scriptPath) << "\",\n";
  os << "    \"dumpTick\": " << dumpTick << ",\n";
  os << "    \"simTick\": " << c.native.tick << ",\n";
  os << "    \"header\": {"
     << "\"maxPoP\":" << popCells.size()
     << ",\"difficulty\":" << loaded.difficulty
     << ",\"activeCreatures\":" << activeCreatures
     << ",\"activeWorldObjects\":" << activeWobjs
     << ",\"evtCount\":" << uniqueEvtIndices.size()
     << ",\"mapDims\":[" << c.world.dimensions.x << "," << c.world.dimensions.y
     << "," << c.world.dimensions.z << "]"
     << "},\n";

  // Creatures
  os << "    \"creatures\": [\n";
  bool firstC = true;
  for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
    if (!c.world.creatures[slot].ai.active)
      continue;
    if (!firstC) os << ",\n";
    firstC = false;
    os << "      ";
    writeCreatureSnapshotJson(os, mission, c, profile, slot);
  }
  os << "\n    ],\n";

  // Power points
  os << "    \"powerPoints\": [";
  for (std::size_t i = 0; i < popCells.size(); ++i) {
    if (i) os << ",";
    const auto &p = popCells[i];
    os << "[" << p.x << "," << p.y << "," << p.z << "]";
  }
  os << "],\n";

  // WorldObjects
  os << "    \"worldObjects\": [\n";
  bool firstO = true;
  for (const auto &o : c.native.worldObjects) {
    if (!o.active) continue;
    if (!firstO) os << ",\n";
    firstO = false;
    os << "      {\"id\":" << o.id
       << ",\"objectId\":" << o.objectType
       << ",\"cell\":[" << o.position.x << "," << o.position.y << "," << o.position.z << "]"
       << ",\"magnitude\":" << o.magnitude
       << "}";
  }
  os << "\n    ],\n";

  // Registered doors
  os << "    \"doors\": [\n";
  for (std::size_t di = 0; di < mission.doors().doors().size(); ++di) {
    const auto &d = mission.doors().doors()[di];
    if (di) os << ",\n";
    const int cx = (d.minCorner.x + d.maxCorner.x) / 2;
    const int cy = (d.minCorner.y + d.maxCorner.y) / 2;
    const int cz = d.minCorner.z;
    os << "      {\"id\":" << d.id
       << ",\"name\":\"" << jsonEscape(d.name) << "\""
       << ",\"cell\":[" << cx << "," << cy << "," << cz << "]"
       << ",\"locked\":" << (d.lockMode == game::DoorLockMode::keyObject ? "true" : "false")
       << ",\"open\":" << (d.state == game::DoorState::open ? "true" : "false")
       << "}";
  }
  os << "\n    ],\n";

  // Named EVT areas referenced by the script
  {
    std::set<std::string> areaNames;
    auto addOpt = [&](const std::optional<std::string> &s) {
      if (s && !s->empty()) areaNames.insert(*s);
    };
    for (const auto &ev : script.events) {
      if (!ev.valid) continue;
      addOpt(ev.conditions.dependentLocation);
      addOpt(ev.conditions.triggerLocation);
      addOpt(ev.deployment.deploymentLocation);
      addOpt(ev.trap.trapTargetLocation);
      addOpt(ev.trap.sourceLocation);
      addOpt(ev.command.destinationLocation);
      addOpt(ev.portal.portalLocation);
    }
    const auto dims = c.world.dimensions;
    os << "    \"areas\": {\n";
    bool firstArea = true;
    for (const auto &aname : areaNames) {
      const auto boxes = loaded.areas.findAreas(aname);
      if (boxes.empty()) continue;
      const auto ctr = boxes.front().center(dims.x, dims.y);
      if (!firstArea) os << ",\n";
      firstArea = false;
      os << "      \"" << jsonEscape(aname) << "\":[" << ctr.x << "," << ctr.y << "," << ctr.z << "]";
    }
    os << "\n    },\n";
  }

  // EVT events
  os << "    \"events\": [\n";
  for (std::size_t ui = 0; ui < uniqueEvtIndices.size(); ++ui) {
    const std::size_t i = uniqueEvtIndices[ui];
    const auto &ev = script.events[i];
    const int st = (i < snap.slots.size())
                       ? (snap.slots[i].completed
                              ? 2
                              : ((snap.slots[i].activeCommand || snap.slots[i].activeDialogue ||
                                  snap.slots[i].prePauseRemaining >= 0 ||
                                  snap.slots[i].postPauseRemaining > 0)
                                     ? 1
                                     : 0))
                       : 0;
    // Exact Chaos.exe 0x543313: when Valid == False, the entire section is skipped
    // (eventType=0, prePause=0, postPause=0, minDifficulty=-1, maxDifficulty=-1).
    const int evType = ev.valid ? evtTypeEnumPe32(ev.type) : 0;
    const int livePrePause =
        !ev.valid ? 0
                  : ((i < snap.slots.size() && snap.slots[i].prePauseRemaining >= 0)
                         ? snap.slots[i].prePauseRemaining
                         : (ev.prePause ? *ev.prePause : 0));
    const int postPauseVal =
        !ev.valid ? 0
                  : ((i < snap.slots.size() && snap.slots[i].postPauseRemaining > 0)
                         ? snap.slots[i].postPauseRemaining
                         : ((i < snap.slots.size() && snap.slots[i].completed)
                                ? 0
                                : (ev.postPause ? *ev.postPause : 0)));
    const int minDiffVal = (!ev.valid || !ev.minimumDifficulty) ? -1 : *ev.minimumDifficulty;
    const int maxDiffVal = (!ev.valid || !ev.maximumDifficulty) ? -1 : *ev.maximumDifficulty;
    if (ui > 0) os << ",\n";
    os << "      {\"index\":" << ev.id
       << ",\"valid\":" << (ev.valid ? 1 : 0)
       << ",\"eventType\":" << evType
       << ",\"eventTypeName\":\"" << jsonEscape(assets::scenarioEventTypeName(ev.type)) << "\""
       << ",\"state\":" << st
       << ",\"numberOfActions\":" << (ev.numberOfActions ? *ev.numberOfActions : 1)
       << ",\"prePause\":" << livePrePause
       << ",\"postPause\":" << postPauseVal
       << ",\"timeElapsed\":" << (ev.timeElapsed ? *ev.timeElapsed : 0)
       << ",\"timeLimit\":" << (ev.timeLimit ? *ev.timeLimit : 0)
       << ",\"minDifficulty\":" << minDiffVal
       << ",\"maxDifficulty\":" << maxDiffVal
       << ",\"flagSet\":" << (ev.conditions.flagSet ? *ev.conditions.flagSet : -1)
       << ",\"flagClear\":" << (ev.conditions.flagClear ? *ev.conditions.flagClear : -1)
       << ",\"setFlag\":" << (ev.flag.setFlag ? *ev.flag.setFlag : -1)
       << ",\"clearFlag\":" << (ev.flag.clearFlag ? *ev.flag.clearFlag : -1)
       << "}";
  }
  os << "\n    ]\n";
  os << "  }";
}

struct ScriptCmd {
  std::string kind;
  unsigned tick = 0;
  std::vector<int> args;
  std::string textArg;
};

std::vector<ScriptCmd> loadCommandFile(const fs::path &path) {
  std::ifstream f(path);
  if (!f)
    throw std::runtime_error("Cannot open command file: " + path.string());
  std::vector<ScriptCmd> out;
  std::string line;
  while (std::getline(f, line)) {
    auto hash = line.find('#');
    if (hash != std::string::npos)
      line.resize(hash);
    std::istringstream iss(line);
    ScriptCmd cmd;
    if (!(iss >> cmd.kind >> cmd.tick))
      continue;
    if (cmd.kind == "move_area") {
      std::string rest;
      std::getline(iss, rest);
      auto first = rest.find_first_not_of(" \t\r\n");
      auto last = rest.find_last_not_of(" \t\r\n");
      if (first != std::string::npos && last != std::string::npos)
        cmd.textArg = rest.substr(first, last - first + 1);
    } else {
      int v = 0;
      while (iss >> v)
        cmd.args.push_back(v);
    }
    out.push_back(std::move(cmd));
  }
  return out;
}

struct PrngDrawRecord {
  unsigned tick = 0;
  std::string stream;
  std::uint32_t value = 0;
};

struct StepBrainHookGuard {
  static inline const mnm::reconstruction::combat::RandomState *target = nullptr;
  static inline std::vector<std::uint32_t> draws;
  static void onDraw(const mnm::reconstruction::combat::RandomState *s, std::uint32_t v) {
    if (s == target)
      draws.push_back(v);
  }
  explicit StepBrainHookGuard(const mnm::reconstruction::combat::RandomState *tPtr) {
    draws.clear();
    target = tPtr;
    if (target)
      mnm::reconstruction::combat::setRandomDrawHook(&onDraw);
  }
  ~StepBrainHookGuard() {
    mnm::reconstruction::combat::setRandomDrawHook(nullptr);
    target = nullptr;
  }
};

void extractR250Draws(unsigned tick,
                      const char *streamName,
                      const mnm::reconstruction::combat::RandomState &before,
                      const mnm::reconstruction::combat::RandomState &after,
                      std::vector<PrngDrawRecord> &out) {
  const unsigned delta = (after.left + 250u - before.left) % 250u;
  for (unsigned k = 0u; k < delta; ++k) {
    const unsigned idx = (before.left + k) % 250u;
    out.push_back({tick, streamName, after.words[idx]});
  }
}

struct RegionEntry {
  std::string realm;
  std::int32_t regionId;
};

std::vector<RegionEntry> allCampaignRegions() {
  std::vector<RegionEntry> out;
  // Celtic: 1..9 (includes Region 9 Tutorial Island)
  for (int r = 1; r <= 9; ++r) out.push_back({"Celtic", r});
  // Greek: 1..12
  for (int r = 1; r <= 12; ++r) out.push_back({"Greek", r});
  // Medieval: 1..16
  for (int r = 1; r <= 16; ++r) out.push_back({"Medieval", r});
  return out;
}

int runInitDump(const fs::path &install,
                const std::string &realm,
                std::int32_t regionId,
                std::int32_t difficulty,
                unsigned seed,
                unsigned dumpTick,
                bool allRegions,
                const std::optional<std::string> &scriptOverride,
                const fs::path &outPath) {
  std::vector<RegionEntry> targets;
  if (allRegions) {
    targets = allCampaignRegions();
  } else {
    targets.push_back({realm, regionId});
  }

  std::ofstream outFile;
  std::ostream *os = &std::cout;
  if (!outPath.empty()) {
    if (outPath.has_parent_path())
      fs::create_directories(outPath.parent_path());
    outFile.open(outPath);
    if (!outFile)
      throw std::runtime_error("Cannot open output file: " + outPath.string());
    os = &outFile;
  }

  *os << "{\n";
  *os << "  \"mode\": \"native_init_dump\",\n";
  *os << "  \"seed\": " << seed << ",\n";
  *os << "  \"difficulty\": " << difficulty << ",\n";
  *os << "  \"dumpTick\": " << dumpTick << ",\n";

  bool wroteStatic = false;
  std::ostringstream regionsJson;
  regionsJson << "  \"regions\": [\n";
  std::size_t okCount = 0;

  for (const auto &t : targets) {
    enc::InstalledMissionLoadOptions opts;
    opts.realm = t.realm;
    opts.regionId = t.regionId;
    opts.difficulty = difficulty;
    opts.seed = seed;
    opts.regionSeed = seed;
    // Exact Chaos.exe tick-1 init parity: open DIALOGUE events remain in state=1 until
    // dismissed rather than completing on tick 1 (e.g. Medieval_R4 EVENT_48/49 -> 52,
    // Medieval_R12 EVENT_65 -> 88).
    opts.autoCompleteDialogue = false;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 96u;
    if (scriptOverride && !allRegions)
      opts.scriptOverrideText = *scriptOverride;

    auto loaded = enc::loadInstalledCampaignMission(install, opts);
    auto mission = loaded.start(seed);
    for (unsigned step = 0u; step < dumpTick; ++step) {
      mission.step();
    }

    if (!wroteStatic) {
      writeStaticTablesJson(*os, install, mission.profile(), mission.continuation());
      *os << ",\n";
      wroteStatic = true;
    }

    if (okCount > 0) regionsJson << ",\n";
    regionsJson << "  ";
    writeRegionInitStateJson(regionsJson, loaded, mission, dumpTick);
    ++okCount;
  }

  regionsJson << "\n  ]\n";
  *os << regionsJson.str();
  *os << "}\n";
  return 0;
}

int runMicroDiff(const fs::path &install,
                 const std::string &realm,
                 std::int32_t regionId,
                 std::int32_t difficulty,
                 unsigned seed,
                 unsigned ticks,
                 unsigned commandDelayTicks,
                 bool stopOnOutcome,
                 bool respectTutorialDialogue,
                 const std::optional<std::string> &scriptOverride,
                 const std::optional<std::string> &playerWzdOverride,
                 const fs::path &commandsPath,
                 const fs::path &savPath,
                 const std::optional<unsigned> &savBaseTickOpt,
                 int fowSubTickOverride,
                 bool savContinuousCommands,
                 bool pe32OwnerBrainLockstep,
                 bool pe32OwnerBrainTrace,
                 const fs::path &outPath) {
  std::vector<ScriptCmd> cmds;
  if (!commandsPath.empty())
    cmds = loadCommandFile(commandsPath);

  std::optional<assets::SavedCampaignProgress> loadedSavCampaign;
  std::optional<assets::SavedWorld> loadedSavWorld;
  if (!savPath.empty()) {
    const auto rawSav = readWholeFile(savPath);
    game::Bytes plainSav;
    auto packedNoCd = assets::decodePackedContainer(
        rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::noCdSave);
    if (std::holds_alternative<assets::PackedContainer>(packedNoCd)) {
      plainSav = std::move(std::get<assets::PackedContainer>(packedNoCd).decoded);
    } else {
      auto packedCfg = assets::decodePackedContainer(
          rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::cfgBytes);
      if (std::holds_alternative<assets::PackedContainer>(packedCfg)) {
        plainSav = std::move(std::get<assets::PackedContainer>(packedCfg).decoded);
      } else {
        plainSav = rawSav;
      }
    }
    auto savedGameRes = assets::decodeSavedGame(plainSav);
    if (const auto *err = std::get_if<assets::PersistenceError>(&savedGameRes))
      throw std::runtime_error("decodeSavedGame failed: " + err->detail);
    const auto &savedGame = std::get<assets::SavedGame>(savedGameRes);
    assets::SavedCampaignOptions campOpts;
    campOpts.requireSpellboxConsistency = false;
    auto campRes = assets::decodeSavedCampaign(savedGame, campOpts);
    if (const auto *err = std::get_if<assets::PersistenceError>(&campRes))
      throw std::runtime_error("decodeSavedCampaign failed: " + err->detail);
    loadedSavCampaign = std::move(std::get<assets::SavedCampaignProgress>(campRes));
    auto worldRes = assets::decodeSavedWorld(savedGame);
    if (const auto *err = std::get_if<assets::PersistenceError>(&worldRes))
      throw std::runtime_error("decodeSavedWorld failed: " + err->detail);
    loadedSavWorld = std::move(std::get<assets::SavedWorld>(worldRes));
  }

  enc::InstalledMissionLoadOptions opts;
  opts.realm = realm;
  opts.regionId = regionId;
  opts.difficulty = difficulty;
  opts.seed = seed;
  opts.regionSeed = seed;
  opts.autoCompleteDialogue = !respectTutorialDialogue;
  opts.autoDialogueDismissDelayTicks =
      (!savPath.empty() && !respectTutorialDialogue) ? 2u : 0u;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 96u;
  opts.enablePe32DualOwnerBrain = pe32OwnerBrainLockstep;
  if (scriptOverride)
    opts.scriptOverrideText = *scriptOverride;
  if (playerWzdOverride)
    opts.playerWizardPathOverride = *playerWzdOverride;

  auto loaded = enc::loadInstalledCampaignMission(install, opts);
  // Oracle differential parity opt-in (docs/retail-bug-fixes.md RBF-01 & RBF-02):
  // reproduce retail Chaos.exe Pestilence contagion/cure-tick quirks (0x00507d69 /
  // 0x00507e85) and MRDelay [0, 25] clamp (0x004e7ccd) against retail Chaos.exe.
  loaded.profile.pe32StatusTick.strictPe32PestilenceQuirks = true;
  loaded.profile.strictPe32Effigy84SlotLeak = true;
  loaded.profile.strictPe32KingDeathSuccession = true;
  loaded.profile.strictPe32EmptyCourierPickupAni = true;
  if (pe32OwnerBrainLockstep) {
    if (!loaded.profile.pe32DualOwnerBrain)
      loaded.profile.pe32DualOwnerBrain =
          std::make_shared<enc::Pe32DualOwnerBrain>();
    loaded.profile.pe32DualOwnerBrain->traceEnabled = pe32OwnerBrainTrace;
    loaded.profile.pe32DualOwnerBrain->continuousSavSegment = savContinuousCommands;
  }
  if (loaded.profile.pe32StatusTick.mrRecoveryDelay >
      mnm::game::simulation::kPe32MrRecoveryDelayMax) {
    loaded.profile.pe32StatusTick.mrRecoveryDelay =
        mnm::game::simulation::kPe32MrRecoveryDelayMax;
    for (auto &mt : loaded.profile.initial.maintenance) {
      if (mt.powerDeadline > 0u) {
        mt.powerDeadline = unsigned(std::max<std::int32_t>(
            1, loaded.profile.pe32StatusTick.mrRecoveryDelay));
      }
    }
  }
  // Record synthetic command-script `cast` overrides so wizardStates reports
  // authentic spellbook knowledge rather than test-harness opcode-4 unlocks.
  std::vector<std::array<bool, 104>> syntheticCastUnlocked;
  // Chaos.exe NetClient opcode 4 (0x0057baea) executes any valid spell ID
  // directly without consulting the UI talisman spellbook.
  if (loaded.profile.initial.native.wizards) {
    syntheticCastUnlocked.resize(loaded.profile.initial.native.wizards->controllers.size());
    for (auto &arr : syntheticCastUnlocked)
      arr.fill(false);
    for (const auto &cmd : cmds) {
      if ((cmd.kind == "cast" || cmd.kind == "cast_owner") && !cmd.args.empty()) {
        const unsigned spellId = unsigned(cmd.args[0]);
        const int srcSlot = cmd.args.size() >= 2 ? cmd.args[1] : 0;
        for (std::size_t ci = 0;
             ci < loaded.profile.initial.native.wizards->controllers.size(); ++ci) {
          if (srcSlot == 0 && ci != 0u)
            continue;
          auto &ctrl = loaded.profile.initial.native.wizards->controllers[ci];
          if (spellId < ctrl.learned.size() && !ctrl.learned[spellId]) {
            ctrl.learned[spellId] = true;
            syntheticCastUnlocked[ci][spellId] = true;
          }
        }
      }
    }
  }
  auto mission = loaded.start(seed);

  std::optional<enc::CampaignMissionSession::OriginalBattleImportReport> savImportReport;
  unsigned baseTick = 0u;
  if (loadedSavWorld && loadedSavCampaign) {
    savImportReport = mission.applyOriginalSavedWorld(*loadedSavWorld, *loadedSavCampaign);
    savImportReport->realm = loaded.realm;
    savImportReport->regionId = loaded.regionId;
    baseTick = savBaseTickOpt.value_or(loadedSavWorld->counter);
    mission.setSimulationTick(baseTick);
    if (savContinuousCommands)
      mission.preserveRestoredActiveCommands();
    // On .sav load, Chaos.exe Wizard[0].unlockedSpells (+0x92a) contains strictly
    // savedCampaign.playerWizard.unlockedSpells (not pre-populated _start*.wzd
    // defaults or un-unlocked spellbox assignments). Mark any extra controller-0
    // learned bits present at baseTick as syntheticCastUnlocked so casting stays
    // permissive while wizardStates matches Chaos.exe bit-for-bit.
    const auto &postSavSnap = mission.continuation();
    if (postSavSnap.native.wizards && !postSavSnap.native.wizards->controllers.empty()) {
      if (syntheticCastUnlocked.size() < postSavSnap.native.wizards->controllers.size()) {
        const std::size_t oldSz = syntheticCastUnlocked.size();
        syntheticCastUnlocked.resize(postSavSnap.native.wizards->controllers.size());
        for (std::size_t i = oldSz; i < syntheticCastUnlocked.size(); ++i)
          syntheticCastUnlocked[i].fill(false);
      }
      std::array<bool, 104> savUnlocked{};
      savUnlocked.fill(false);
      for (std::uint32_t sp : loadedSavCampaign->playerWizard.unlockedSpells) {
        if (sp < savUnlocked.size())
          savUnlocked[sp] = true;
      }
      const auto &pCtrl = postSavSnap.native.wizards->controllers[0];
      for (unsigned sp = 0u; sp < 104u && sp < pCtrl.learned.size(); ++sp) {
        if (pCtrl.learned[sp] && !savUnlocked[sp])
          syntheticCastUnlocked[0][sp] = true;
      }
    }
  }

  std::vector<PrngDrawRecord> allDraws;
  std::ostringstream ticksJson;
  std::ostringstream cmdsJson;
  std::ostringstream evtTransJson;
  std::ostringstream effectPosJson;
  std::ostringstream spellSoundsJson;
  std::ostringstream sounds3dJson;
  std::ostringstream sounds2dJson;
  std::ostringstream animSeqJson;
  std::ostringstream fowHashesJson;
  std::ostringstream terrainHashesJson;
  std::ostringstream wizardStatesJson;
  std::ostringstream campaignStatesJson;
  std::ostringstream diplomacyStatesJson;
  std::ostringstream dangerHashesJson;
  std::ostringstream magicMistHashesJson;
  std::ostringstream popTimersHashesJson;
  std::ostringstream effectPoolHashesJson;
  std::ostringstream doorTrapPortalJson;
  std::ostringstream orderRouteHashesJson;
  std::ostringstream ownerBrainHashesJson;
  std::ostringstream audioCuesJson;
  std::ostringstream terrainDeltasJson;
  std::ostringstream worldObjectDeltasJson;
  std::ostringstream playerItemsJson;
  std::ostringstream soundsJson;
  std::ostringstream effectsJson;
  bool firstCmdLog = true;
  bool firstEvtTrans = true;
  bool firstEffectPos = true;
  bool firstSpellSound = true;
  bool firstSound3d = true;
  bool firstSound2d = true;
  bool firstAnimSeq = true;
  bool firstFowHash = true;
  bool firstTerrainHash = true;
  bool firstWizardState = true;
  bool firstCampaignState = true;
  bool firstDiplomacyState = true;
  bool firstDangerHash = true;
  bool firstMagicMistHash = true;
  bool firstPopTimersHash = true;
  bool firstEffectPoolHash = true;
  bool firstDoorTrapPortal = true;
  bool firstOrderRouteHash = true;
  bool firstOwnerBrainHash = true;
  bool firstAudioCue = true;
  bool firstTerrainDelta = true;
  bool firstWorldObjDelta = true;
  bool firstPlayerItem = true;
  bool firstSoundLog = true;
  bool firstEffectLog = true;
  std::set<std::pair<unsigned, unsigned>> seenEffects;
  std::set<std::int32_t> observedPlayerItems;
  std::array<std::int32_t, 42> prevInvObj{};
  std::array<std::uint8_t, 42> prevInvAvail{};
  std::array<std::uint32_t, 42> prevInvCharges{};
  prevInvObj.fill(-1);
  // Seed pre-loop baseline for 2D sound triggers (802 item add, 808 dialogue open)
  // and creature body animation sequence transition tracking (fieldOff 0xb0).
  struct SndInvSlotTrack {
    std::array<std::int32_t, 42> obj{};
    std::array<std::uint8_t, 42> avail{};
    std::array<std::uint32_t, 42> charges{};
    SndInvSlotTrack() { obj.fill(-1); }
  };
  std::vector<SndInvSlotTrack> prevSndInvByCreature(
      mission.continuation().world.creatures.size());
  for (std::size_t ci = 0u; ci < mission.continuation().world.creatures.size(); ++ci) {
    const auto &cr0 = mission.continuation().world.creatures[ci];
    for (std::size_t k = 0u; k < cr0.inventory.size() && k < 42u; ++k) {
      const auto &inv = cr0.inventory[k];
      prevSndInvByCreature[ci].avail[k] = inv.available ? 1u : 0u;
      prevSndInvByCreature[ci].obj[k] =
          inv.available ? static_cast<std::int32_t>(inv.kind) : -1;
      prevSndInvByCreature[ci].charges[k] = inv.available ? inv.count : 0u;
    }
  }
  std::size_t prevDialogueCount = mission.dialogueHistory().size();
  std::vector<int> prevCreatureBodySeq(mission.continuation().world.creatures.size(), -1);
  for (std::size_t s = 0u; s < mission.continuation().world.creatures.size(); ++s) {
    if (mission.continuation().world.creatures[s].ai.active &&
        s < mission.continuation().native.animation.size() &&
        mission.continuation().native.animation[s].body.bound) {
      prevCreatureBodySeq[s] = int(mission.continuation().native.animation[s].body.sequence);
    }
  }
  auto recordBodyAnimTransitions = [&](const cs::Continuation &snapC, unsigned stampTick) {
    if (prevCreatureBodySeq.size() < snapC.world.creatures.size())
      prevCreatureBodySeq.resize(snapC.world.creatures.size(), -1);
    for (std::size_t s = 0u; s < snapC.world.creatures.size(); ++s) {
      const auto &cr = snapC.world.creatures[s];
      if (!cr.ai.active) {
        prevCreatureBodySeq[s] = -1;
        continue;
      }
      if (s >= snapC.native.animation.size() || !snapC.native.animation[s].body.bound)
        continue;
      const int curSeq = int(snapC.native.animation[s].body.sequence);
      if (curSeq != prevCreatureBodySeq[s]) {
        prevCreatureBodySeq[s] = curSeq;
        unsigned pe32Sp = cr.ai.type;
        if (cs::model::isWizardKind(cr.ai.kind) && s > 0u) {
          pe32Sp = (s <= 3u) ? (23u + unsigned(s)) : cr.ai.type;
          for (const auto &binding : mission.actors()) {
            if (binding.isWizard && binding.slot == s &&
                (binding.speciesId == 0 ||
                 (binding.speciesId >= 24 && binding.speciesId <= 26))) {
              pe32Sp = static_cast<unsigned>(binding.speciesId);
              break;
            }
          }
        }
        if (!firstAnimSeq) animSeqJson << ",\n";
        firstAnimSeq = false;
        animSeqJson << "    {\"tick\":" << stampTick
                    << ",\"ownerKind\":1"
                    << ",\"speciesOrType\":" << pe32Sp
                    << ",\"owner\":" << cr.ai.owner
                    << ",\"pe32Owner\":" << mission.pe32OwnerForNativeOwner(cr.ai.owner)
                    << ",\"slot\":" << s
                    << ",\"seq\":" << curSeq
                    << ",\"actionOrSpell\":" << cr.ai.action
                    << ",\"fieldOff\":176}";
      }
    }
  };
  std::optional<unsigned> victoryTick;
  std::optional<unsigned> defeatTick;
  unsigned postOutcomeTicks = 0u;
  constexpr std::uint32_t kTrackedTerrainFlags = 0x41b4u;
  constexpr std::uint32_t kAnimTileFlag = 0x0008u;
  constexpr std::uint32_t kTerrainPackMask = kTrackedTerrainFlags | kAnimTileFlag;
  std::vector<std::uint32_t> prevTerrainCells;
  bool terrainBaselineInited = false;
  struct TrackedWorldObj {
    bool active = false;
    unsigned objectId = 0u;
    int x = 0, y = 0, z = 0;
  };
  std::vector<TrackedWorldObj> prevWorldObjs;
  bool worldObjBaselineInited = false;
  // Drain any startup cues before tick 1 so per-tick audio cues reflect simulation ticks.
  (void)enc::drainSimulationCues(mission.continuation());
  const auto &scriptEvts = mission.runner().script().events;
  std::vector<int> prevEvtState(scriptEvts.size(), 0);
  std::vector<std::uint32_t> prevEvtActs(scriptEvts.size(), 0u);
  {
    // Seed baseline EVT state from restored .sav so evtTransitions only records
    // events that actually transition during the replay window (1..ticks).
    const auto initRunnerSnap = mission.runner().snapshot();
    for (std::size_t ei = 0; ei < scriptEvts.size() && ei < initRunnerSnap.slots.size(); ++ei) {
      const auto &ev = scriptEvts[ei];
      const auto &sl = initRunnerSnap.slots[ei];
      const bool postPauseIsIdle =
          (ev.type == assets::ScenarioEventType::command &&
           ev.numberOfActions.value_or(1) < 0);
      prevEvtState[ei] = sl.completed
                             ? 2
                             : ((sl.activeCommand || sl.activeDialogue ||
                                 sl.dialogueDismissRemaining > 0 ||
                                 sl.prePauseRemaining >= 0 ||
                                 (!postPauseIsIdle && sl.postPauseRemaining > 0))
                                    ? 1
                                    : 0);
      prevEvtActs[ei] = sl.actionsExecuted;
    }
  }
  // Exact PE32 creature pool slot tracking for --sav replay: seeded from
  // c.native.pe32PhaseSlots at baseTick, and assigning the lowest free PE32
  // slot index (0, 1, 2, ...) to each newly summoned/deployed creature so
  // commands targeting summoned slots (e.g. Celtic R6 slot 25, Celtic R8 slot 34)
  // align 1:1 with Chaos.exe even when Native has scattered dormant wizard holes.
  std::map<unsigned, unsigned> livePe32ToNative;
  std::map<unsigned, unsigned> liveNativeToPe32;
  std::map<unsigned, unsigned> lastNativeForPe32;
  auto syncLivePe32Slots = [&](const cs::Continuation &c, bool useInitialPhaseSlots) {
    (void)useInitialPhaseSlots;
    for (auto it = liveNativeToPe32.begin(); it != liveNativeToPe32.end(); ) {
      const unsigned ns = it->first;
      if (ns >= c.world.creatures.size() || !c.world.creatures[ns].ai.active) {
        lastNativeForPe32[it->second] = ns;
        livePe32ToNative.erase(it->second);
        it = liveNativeToPe32.erase(it);
      } else {
        ++it;
      }
    }
    for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
      if (!c.world.creatures[s].ai.active)
        continue;
      if (liveNativeToPe32.find(s) != liveNativeToPe32.end())
        continue;
      unsigned pe32Id = 0u;
      if (s < c.native.pe32PhaseSlots.size() &&
          c.native.pe32PhaseSlots[s] != UINT32_MAX &&
          livePe32ToNative.find(c.native.pe32PhaseSlots[s]) == livePe32ToNative.end()) {
        pe32Id = c.native.pe32PhaseSlots[s];
      } else {
        while (livePe32ToNative.find(pe32Id) != livePe32ToNative.end())
          ++pe32Id;
      }
      liveNativeToPe32[s] = pe32Id;
      livePe32ToNative[pe32Id] = s;
      lastNativeForPe32[pe32Id] = s;
    }
  };
  syncLivePe32Slots(mission.continuation(), true);
  // Capture actor tile at cmd.tick for `stop` commands and dynamic targets at
  // cmd.tick for live `cast` (-1/-2), `move_item`, `move_nearest_item`, and
  // `move_portal` so Native matches Chaos.exe oracle_observer.c's exact
  // end-of-tick-T submission snapshot before NetClient's turn delay.
  struct CapturedDynamicCast {
    bool valid = false;
    int resolvedTargetSlot = -1;
    std::optional<unsigned> resolvedNativeTargetSlot;
    game::Point srcCell{0, 0, 0};
    game::Point dstCell{0, 0, 0};
  };
  std::vector<std::optional<game::Point>> capturedStopCells(cmds.size());
  std::vector<CapturedDynamicCast> capturedDynamicCasts(cmds.size());
  std::vector<std::optional<game::Point>> capturedMoveItemCells(cmds.size());
  std::vector<std::optional<game::Point>> capturedMovePortalCells(cmds.size());
  std::vector<bool> ifaceEvtExecuted(cmds.size(), false);
  // Cache initial dormant campaign-wizard slot prefix once initial EVT spawns appear
  // so later creature deaths/explosions never shift slot-index mapping.
  std::optional<unsigned> cachedDormantPrefix;

  auto ifaceCmdName = [](int cmdId) -> const char * {
    switch (cmdId) {
    case 1: return "SPELL_SELECTED";
    case 2: return "SPELL_CAST";
    case 3: return "CREATURE_SELECTED";
    case 4: return "MOVEMENT_ORDER";
    case 5: return "FLYING_ORDER";
    case 6: return "ATTACK_ORDER";
    case 7: return "DRAG_SELECTION";
    case 8: return "ROOF_REMOVAL";
    case 9: return "MAP_ROTATED";
    default: return "";
    }
  };

  bool firstSimSnapshot = true;
  auto emitSimSnapshot = [&](const cs::Continuation &snapC) {
    const auto popCells = collectPowerPoints(snapC, mission.profile());
    std::array<unsigned, 8> popByOwner{};
    std::array<unsigned, 8> livingByOwner{};
    unsigned activeCount = 0u;
    unsigned livingCount = 0u;
    unsigned wizardCount = 0u;
    unsigned totalOccupiedPoP = 0u;
    for (unsigned slot = 0u; slot < snapC.world.creatures.size(); ++slot) {
      const auto &cr = snapC.world.creatures[slot];
      if (!cr.ai.active)
        continue;
      ++activeCount;
      if (cs::model::isWizardKind(cr.ai.kind))
        ++wizardCount;
      if (cr.ai.health > 0u) {
        ++livingCount;
        const int pe32Own = mission.pe32OwnerForNativeOwner(cr.ai.owner);
        if (pe32Own >= 0 && pe32Own < 8)
          ++livingByOwner[std::size_t(pe32Own)];
        const bool onPop = (cr.ai.gateFC != 0u);
        if (onPop) {
          ++totalOccupiedPoP;
          if (pe32Own >= 0 && pe32Own < 8)
            ++popByOwner[std::size_t(pe32Own)];
        }
      }
    }
    unsigned activeWorldObjCount = 0u;
    for (const auto &wo : snapC.native.worldObjects) {
      if (wo.active)
        ++activeWorldObjCount;
    }

    if (!firstSimSnapshot) ticksJson << ",\n";
    firstSimSnapshot = false;
    ticksJson << "    {\"tick\":" << snapC.native.tick
              << ",\"maxPoP\":" << popCells.size()
              << ",\"totalOccupiedPoP\":" << totalOccupiedPoP
              << ",\"livingCount\":" << livingCount
              << ",\"activeCount\":" << activeCount
              << ",\"wizardCount\":" << wizardCount
              << ",\"activeWorldObjectCount\":" << activeWorldObjCount
              << ",\"popByOwner\":[";
    for (std::size_t k = 0; k < 8; ++k) {
      if (k) ticksJson << ",";
      ticksJson << popByOwner[k];
    }
    ticksJson << "],\"livingByOwner\":[";
    for (std::size_t k = 0; k < 8; ++k) {
      if (k) ticksJson << ",";
      ticksJson << livingByOwner[k];
    }
    ticksJson << "],\"creatures\":[";
    bool firstCr = true;
    for (unsigned slot = 0u; slot < snapC.world.creatures.size(); ++slot) {
      if (!snapC.world.creatures[slot].ai.active)
        continue;
      if (!firstCr) ticksJson << ",";
      firstCr = false;
      writeCreatureSnapshotJson(ticksJson, mission, snapC, mission.profile(), slot,
                                &liveNativeToPe32);
    }
    ticksJson << "]}";
  };

  // Exact PE32 5-buffer 3D toroidal FOW compositor (0x004f27a0) + per-owner tactical
  // creature visibility counts for headless ORACLE_REC_FOW_HASH parity diffing, driven
  // through the shared Pe32FowDriver also used by EncounterScene.
  std::optional<mnm::render::Pe32LightFowGrid> fowGrid;
  enc::Pe32FowDriver fowDriver;
  bool fowSnapshotValid = true;
  bool fowStartedFullCycle = true;
  {
    const auto &initC = mission.continuation();
    const auto dims = initC.world.dimensions;
    const int localOwner =
        (initC.world.localOwner >= 0 && initC.world.localOwner < 8) ? initC.world.localOwner : 0;
    if (dims.x > 0 && dims.y > 0 && dims.z > 0) {
      fowGrid.emplace(dims.x, dims.y, dims.z, mnm::render::Pe32LightConfig::retailDefaults());
      const auto &savedShroud = mission.savedFowShroudGrid();
      const std::size_t expectedShroud =
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(fowGrid->halfDepth());
      if (savedShroud.size() == expectedShroud) {
        fowGrid->loadShroudGrid(savedShroud);
        if (fowSubTickOverride >= 0) {
          // Segmented .sav re-anchor against a continuously-running Wine trace:
          // align sub-tick phase AND fast-forward fowRemaining_/fowCursor_ via the
          // exact 0x004f291b batch recurrence so ticks subTick..7 stamp the exact
          // remaining units into shroudGrid_ without losing moved-unit footprints.
          enc::Pe32FowDriver::alignMidCycleFromSavedShroud(*fowGrid, fowSubTickOverride, initC,
                                                           localOwner);
          fowSnapshotValid = false;
          fowStartedFullCycle = (fowGrid->fowSubTick() == 0);
        } else if (mission.savedWorldCounter() > 0u) {
          fowGrid->setFowSubTick(int(
              (mission.savedWorldCounter() + baseTick) %
              std::uint32_t(mnm::render::kPe32FowAmortizedTicks)));
        }
      }
    }
    fowDriver.seed(initC, localOwner, /*spectatorPostDeath=*/false);
  }
  std::size_t consumedFowStamps = mission.illuminationStamps().size();
  auto fnv1a32FowGrid = [](const std::vector<std::int8_t> &grid, std::uint32_t &outLit) -> std::uint32_t {
    outLit = 0u;
    if (grid.empty())
      return 0u;
    std::uint32_t h = 2166136261u;
    for (std::int8_t sv : grid) {
      const std::uint8_t b = static_cast<std::uint8_t>(sv);
      h ^= static_cast<std::uint32_t>(b);
      h *= 16777619u;
      if (sv > -127)
        ++outLit;
    }
    return h;
  };
  auto stepFowGridFor = [&](const cs::Continuation &snapC, bool detectSpawns,
                            bool suppressHermesFallback = false) {
    if (!fowGrid)
      return;
    const int localOwner =
        (snapC.world.localOwner >= 0 && snapC.world.localOwner < 8) ? snapC.world.localOwner : 0;
    enc::Pe32FowDriver::StepOptions opts{};
    opts.localOwner = localOwner;
    opts.detectSpawnsAndTeleports = detectSpawns;
    opts.suppressHermesFallback = suppressHermesFallback;
    opts.strictPe32ImmediateReveal = true;
    opts.postFowDeployedSlots = &mission.lastStepPostFowDeployedSlots();
    opts.preFowPositionOverrides = &mission.preFowPositionOverrides();
    const auto res = fowDriver.step(
        *fowGrid, snapC, opts,
        &mission.illuminationStamps(), &mission.illuminationStampPreFow(),
        &consumedFowStamps);
    if (res.startedFullCycle)
      fowStartedFullCycle = true;
    if (res.report.fowCommitted && fowStartedFullCycle)
      fowSnapshotValid = true;
  };
  bool fowGridSteppedOrLoaded = !mission.savedFowShroudGrid().empty();
  // Exact Chaos.exe 0x0046b8f7 (map-load initial FOW pass): on fresh starts
  // (non-.sav), run the Map::Load force-refresh pass on initial pre-step
  // creatures before tick 1 so tick 1 observes the pre-EVT-deploy shroud/FOW
  // grid (subTick=0), then tick >= 2 advances FOW at end-of-tick.
  if (fowGrid && !savImportReport) {
    stepFowGridFor(mission.continuation(), /*detectSpawns=*/false);
    fowGridSteppedOrLoaded = true;
  }
  auto emitFowHash = [&](const cs::Continuation &snapC, bool stepAfter) {
    const int localOwner =
        (snapC.world.localOwner >= 0 && snapC.world.localOwner < 8) ? snapC.world.localOwner : 0;
    std::uint32_t shroudExplored = 0u;
    std::uint32_t shroudHash = 0u;
    std::uint32_t fowLit = 0u;
    std::uint32_t fowHash = 0u;
    int fowSubTick = 0;
    if (fowGrid && fowGridSteppedOrLoaded) {
      // With alignMidCycleCursor(), shroudGrid_ tracks every subTick verbatim from
      // cutover onwards; fowHash remains gated on fowSnapshotValid until the first
      // full 0..7 cycle commits.
      shroudHash = fnv1a32FowGrid(fowGrid->shroudGrid(), shroudExplored);
      if (fowSnapshotValid) {
        bool hasActiveLightEffect = false;
        if (snapC.native.wizards) {
          for (const auto &ef : snapC.native.wizards->effects) {
            // Exact CFG/Encrypted/effects.cfg [FXA_*] LightSourceDiameter > 0:
            // ONLY ET 3 (4), ET 13 (6), ET 21 (10), ET 22 (10), ET 24 (5), ET 36 (4)
            // emit dynamic light (ET 8 summon puff, ET 14 fire, ET 17 have diameter 0).
            if (ef.active && (ef.placement.type == 3u || ef.placement.type == 13u ||
                              ef.placement.type == 21u || ef.placement.type == 22u ||
                              ef.placement.type == 24u || ef.placement.type == 36u)) {
              hasActiveLightEffect = true;
              break;
            }
          }
        }
        const auto &committedFow =
            (fowGrid->fowDirectToDisplay() && !hasActiveLightEffect)
                ? fowGrid->displayGrid()
                : fowGrid->fowSnapshotGrid();
        fowHash = fnv1a32FowGrid(committedFow, fowLit);
      }
      fowSubTick = fowGrid->fowSubTick();
    }
    std::array<unsigned, 8> visOwner{};
    for (const auto &cr : snapC.world.creatures) {
      if (!cr.ai.active || cr.ai.health == 0)
        continue;
      for (unsigned o = 0u; o < 8u; ++o) {
        if (cr.ai.visible[o] != 0) {
          const int pe32Own = mission.pe32OwnerForNativeOwner(int(o));
          if (pe32Own >= 0 && pe32Own < 8 && visOwner[std::size_t(pe32Own)] < 255u)
            ++visOwner[std::size_t(pe32Own)];
        }
      }
    }
    char shBuf[16];
    char fhBuf[16];
    std::snprintf(shBuf, sizeof(shBuf), "0x%08x", shroudHash);
    std::snprintf(fhBuf, sizeof(fhBuf), "0x%08x", fowHash);
    if (!firstFowHash) fowHashesJson << ",\n";
    firstFowHash = false;
    fowHashesJson << "    {\"tick\":" << snapC.native.tick
                  << ",\"shroudHash\":\"" << shBuf << "\""
                  << ",\"fowHash\":\"" << fhBuf << "\""
                  << ",\"shroudExplored\":" << shroudExplored
                  << ",\"fowLit\":" << fowLit
                  << ",\"fowSubTick\":" << fowSubTick
                  << ",\"localPlayer\":" << localOwner
                  << ",\"visByOwner\":["
                  << visOwner[0] << "," << visOwner[1] << "," << visOwner[2] << "," << visOwner[3] << ","
                  << visOwner[4] << "," << visOwner[5] << "," << visOwner[6] << "," << visOwner[7]
                  << "]}";
    if (stepAfter) {
      stepFowGridFor(snapC, /*detectSpawns=*/false);
      fowGridSteppedOrLoaded = true;
    }
  };

  auto fnv1a32Byte = [](std::uint32_t h, std::uint8_t b) -> std::uint32_t {
    h ^= static_cast<std::uint32_t>(b);
    return h * 16777619u;
  };
  auto fnv1a32U32 = [&](std::uint32_t h, std::uint32_t v) -> std::uint32_t {
    h = fnv1a32Byte(h, static_cast<std::uint8_t>(v & 0xffu));
    h = fnv1a32Byte(h, static_cast<std::uint8_t>((v >> 8u) & 0xffu));
    h = fnv1a32Byte(h, static_cast<std::uint8_t>((v >> 16u) & 0xffu));
    h = fnv1a32Byte(h, static_cast<std::uint8_t>((v >> 24u) & 0xffu));
    return h;
  };

  // Emit per-tick 3D terrain grid checksum (matching ORACLE_REC_TERRAIN_HASH).
  auto emitTerrainHash = [&](const cs::Continuation &snapC, unsigned mutatedThisTick) {
    const auto dims = snapC.world.dimensions;
    const std::size_t expectedCells =
        (dims.x > 0 && dims.y > 0 && dims.z > 0)
            ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
            : 0u;
    if (expectedCells == 0u || snapC.native.cells.size() != expectedCells)
      return;
    const auto &terrainDefs = mission.profile().native.terrain;
    std::vector<std::uint8_t> linkedAnimMask;
    if (!mission.profile().linkedTerrainAnimations.empty()) {
      linkedAnimMask.assign(expectedCells, 0u);
      for (const auto &[cellIdx, seqId] : mission.profile().linkedTerrainAnimations) {
        (void)seqId;
        if (cellIdx < expectedCells)
          linkedAnimMask[cellIdx] = 1u;
      }
    }
    std::uint32_t terrainHash = 2166136261u;
    std::uint32_t rawHash = 2166136261u;
    std::uint32_t nonEmptyCells = 0u;
    std::uint32_t flaggedCells = 0u;
    std::uint32_t kindSum = 0u;
    for (std::size_t idx = 0u; idx < expectedCells; ++idx) {
      const auto &cell = snapC.native.cells[idx];
      const std::uint32_t kind = static_cast<std::uint32_t>(cell.kind);
      const std::uint32_t flags10 = static_cast<std::uint32_t>(cell.flags);
      const std::uint32_t trackedFlags = flags10 & kTrackedTerrainFlags;
      std::uint32_t canonKind = kind;
      if (kind != 0u) {
        ++nonEmptyCells;
        const std::uint32_t cls94 =
            (kind < terrainDefs.size()) ? static_cast<std::uint32_t>(terrainDefs[kind].classification_94) : 0u;
        const bool isAnimTile =
            (flags10 & kAnimTileFlag) != 0u ||
            (!linkedAnimMask.empty() && linkedAnimMask[idx] != 0u);
        if (isAnimTile || cls94 == 16u) {
          canonKind = 0x8000u | (cls94 & 0x7fffu);
        }
      }
      if (trackedFlags != 0u)
        ++flaggedCells;
      kindSum += canonKind;
      terrainHash = fnv1a32U32(terrainHash, (canonKind & 0xffffu) | (trackedFlags << 16u));
      rawHash = fnv1a32U32(rawHash, (kind & 0xffffu) | ((flags10 & kTerrainPackMask) << 16u));
    }
    char thBuf[16];
    char rhBuf[16];
    std::snprintf(thBuf, sizeof(thBuf), "0x%08x", terrainHash);
    std::snprintf(rhBuf, sizeof(rhBuf), "0x%08x", rawHash);
    if (!firstTerrainHash) terrainHashesJson << ",\n";
    firstTerrainHash = false;
    terrainHashesJson << "    {\"tick\":" << snapC.native.tick
                      << ",\"terrainHash\":\"" << thBuf << "\""
                      << ",\"rawKindHash\":\"" << rhBuf << "\""
                      << ",\"nonEmptyCells\":" << nonEmptyCells
                      << ",\"flaggedCells\":" << flaggedCells
                      << ",\"kindSum\":" << kindSum
                      << ",\"mapDims\":[" << dims.x << "," << dims.y << "," << dims.z << "]"
                      << ",\"mutatedThisTick\":" << std::min(mutatedThisTick, 255u)
                      << "}";
  };

  // Emit per-tick wizard spellbook/cooldown/ingredient/talisman/XP & campaign carry-over
  // state (matching ORACLE_REC_WIZARD_STATE & ORACLE_REC_CAMPAIGN_STATE).
  const std::uint32_t baseRatingMax =
      loadedSavCampaign ? loadedSavCampaign->ratingMax : 0u;
  const std::uint32_t baseRatingEarned =
      loadedSavCampaign ? loadedSavCampaign->ratingEarned : 0u;
  const std::uint32_t basePlayerWizardXp =
      loadedSavCampaign ? loadedSavCampaign->playerWizard.experience : 0u;
  const std::uint32_t baseGameMode =
      loadedSavCampaign ? loadedSavCampaign->gameMode : 5u;
  const unsigned realmCodeVal = [&]() -> unsigned {
    if (loaded.realm.empty()) return 3u;
    const char c0 = char(std::tolower(static_cast<unsigned char>(loaded.realm[0])));
    if (c0 == 'c') return 0u;
    if (c0 == 'g') return 1u;
    if (c0 == 'm') return 2u;
    return 3u;
  }();

  int blockedCastWorldBalanceDelta = 0;

  auto emitWizardAndCampaignState = [&](const cs::Continuation &snapC) {
    const int localOwner =
        (snapC.world.localOwner >= 0 && snapC.world.localOwner < 8) ? snapC.world.localOwner : 0;
    const int localPe32Owner = mission.pe32OwnerForNativeOwner(localOwner);
    std::map<int, std::size_t> peOwnerToCtrlIdx;
    if (snapC.native.wizards) {
      for (std::size_t ci = 0u; ci < snapC.native.wizards->controllers.size(); ++ci) {
        const auto &ctrl = snapC.native.wizards->controllers[ci];
        if (ctrl.actor < snapC.world.creatures.size()) {
          const int peOwn = mission.pe32OwnerForNativeOwner(snapC.world.creatures[ctrl.actor].ai.owner);
          if (peOwn >= 0 && peOwn < 8 && peOwnerToCtrlIdx.find(peOwn) == peOwnerToCtrlIdx.end())
            peOwnerToCtrlIdx[peOwn] = ci;
        }
      }
    }
    // Exact Chaos.exe 0x00657d44 (g_worldBalance): updated at 0x0057bd23..0x0057bd44
    // inside CastSpell (admitCast -> admission.resourceCounter; Law -= delta, Chaos += delta)
    // before the 0x004e1db0 throw-arc check and never rolled back on arc refusal.
    const int worldBalancePe32 =
        (snapC.native.wizards
             ? static_cast<int>(static_cast<std::int32_t>(
                   snapC.native.wizards->admission.resourceCounter))
             : 0) +
        blockedCastWorldBalanceDelta;
    for (const auto &[peOwn, ci] : peOwnerToCtrlIdx) {
      const auto &ctrl = snapC.native.wizards->controllers[ci];
      const unsigned actorSlot = ctrl.actor;
      const bool actorActive =
          actorSlot < snapC.world.creatures.size() && snapC.world.creatures[actorSlot].ai.active;
      if (!actorActive && peOwn != localPe32Owner)
        continue;
      int wizSlotOut = -1;
      unsigned rangedCdRem = 0u;
      unsigned actionCd = 0u;
      unsigned painCd = 0u;
      if (actorActive) {
        if (auto it = liveNativeToPe32.find(actorSlot); it != liveNativeToPe32.end())
          wizSlotOut = int(it->second);
        else
          wizSlotOut = int(actorSlot);
        // Native reuses execution.rangedDeadline for the Scythian Bow turret scan/draw
        // timer on non-ranged actors (wizards), whereas Chaos.exe keeps that timer on the
        // hovering ET 51/52 effect object and leaves Creature[wizard]+0x160 at 0.
        if (snapC.world.creatures[actorSlot].ai.ranged != 0 &&
            actorSlot < snapC.execution.size() &&
            snapC.execution[actorSlot].rangedDeadline > snapC.native.tick) {
          rangedCdRem = snapC.execution[actorSlot].rangedDeadline - snapC.native.tick;
        }
        actionCd = static_cast<unsigned>(std::clamp(snapC.world.creatures[actorSlot].cooldown, 0, 255));
        if (actorSlot < snapC.maintenance.size())
          painCd = std::min(255u, snapC.maintenance[actorSlot].timer660);
      }

      std::array<std::uint8_t, 13> spellBits{};
      unsigned uniqueSpells = 0u;
      for (unsigned sp = 0u; sp < 104u; ++sp) {
        const bool isSyntheticOnly =
            (ci < syntheticCastUnlocked.size()) && syntheticCastUnlocked[ci][sp];
        const bool known = ctrl.learned[sp] && !isSyntheticOnly;
        if (known) {
          spellBits[sp >> 3u] |= static_cast<std::uint8_t>(1u << (sp & 7u));
          ++uniqueSpells;
        }
      }
      std::uint32_t spellsHash = 2166136261u;
      for (std::uint8_t b : spellBits)
        spellsHash = fnv1a32Byte(spellsHash, b);

      std::uint32_t ingMask = 0u;
      for (unsigned id = 0u; id < 21u; ++id) {
        if (ctrl.spellbook.ingredients[id] > 0u)
          ingMask |= (1u << id);
      }
      if (peOwn == localPe32Owner) {
        for (std::uint32_t ing : mission.awardedIngredients()) {
          if (ing < 21u)
            ingMask |= (1u << ing);
        }
      }
      const unsigned talLaw = std::min(7u, ctrl.spellbook.talismanCounts[0]);
      const unsigned talNeu = std::min(7u, ctrl.spellbook.talismanCounts[1]);
      const unsigned talCha = std::min(7u, ctrl.spellbook.talismanCounts[2]);
      const bool hasSpellbox =
          (peOwn == localPe32Owner) &&
          (ctrl.spellbook.enabled && (talLaw > 0u || talNeu > 0u || talCha > 0u || ingMask != 0u));
      std::uint32_t talismanSlotsHash = 0u;
      if (hasSpellbox) {
        talismanSlotsHash = 2166136261u;
        for (std::size_t si = 0u; si < 63u; ++si) {
          const int v = ctrl.spellbook.assignments[si];
          const std::uint32_t norm = (v >= 0 && v < 21) ? static_cast<std::uint32_t>(v) : 0xffffffffu;
          talismanSlotsHash = fnv1a32U32(talismanSlotsHash, norm);
        }
      }
      const unsigned controlLimit = std::min(255u, ctrl.spellbook.controlLimit);
      const std::uint32_t wizardXp = (peOwn == localPe32Owner) ? basePlayerWizardXp : 0u;

      char shBuf[16];
      char thBuf[16];
      std::snprintf(shBuf, sizeof(shBuf), "0x%08x", spellsHash);
      std::snprintf(thBuf, sizeof(thBuf), "0x%08x", talismanSlotsHash);
      if (!firstWizardState) wizardStatesJson << ",\n";
      firstWizardState = false;
      wizardStatesJson << "    {\"tick\":" << snapC.native.tick
                       << ",\"owner\":" << peOwn
                       << ",\"wizSlot\":" << wizSlotOut
                       << ",\"unlockedSpellCount\":" << std::min(255u, uniqueSpells)
                       << ",\"controlLimit\":" << controlLimit
                       << ",\"spellsHash\":\"" << shBuf << "\""
                       << ",\"ingredientMask\":" << ingMask
                       << ",\"talismanCounts\":[" << talLaw << "," << talNeu << "," << talCha << "]"
                       << ",\"hasSpellbox\":" << (hasSpellbox ? "true" : "false")
                       << ",\"talismanSlotsHash\":\"" << thBuf << "\""
                       << ",\"wizardXp\":" << wizardXp
                       << ",\"rangedCooldownRem\":" << std::min(65535u, rangedCdRem)
                       << ",\"actionCooldown\":" << actionCd
                       << ",\"painCooldown\":" << painCd
                       << "}";
    }

    const auto activeFlags = mission.activeScriptFlags();
    std::uint32_t flagsHash = 2166136261u;
    unsigned activeFlagsCount = 0u;
    for (int fi = 0; fi < 60; ++fi) {
      const std::uint8_t fl = activeFlags.count(fi) ? 1u : 0u;
      flagsHash = fnv1a32Byte(flagsHash, fl);
      activeFlagsCount += fl;
    }
    const auto &completedRegs = mission.config().completedRegions;
    std::uint32_t regionsHash = 2166136261u;
    unsigned completedRegsCount = 0u;
    for (int ri = 0; ri < 44; ++ri) {
      const std::uint8_t rf = completedRegs.count(ri + 1) ? 1u : 0u;
      regionsHash = fnv1a32Byte(regionsHash, rf);
      completedRegsCount += rf;
    }
    char fhBuf[16];
    char rhBuf[16];
    std::snprintf(fhBuf, sizeof(fhBuf), "0x%08x", flagsHash);
    std::snprintf(rhBuf, sizeof(rhBuf), "0x%08x", regionsHash);
    if (!firstCampaignState) campaignStatesJson << ",\n";
    firstCampaignState = false;
    campaignStatesJson << "    {\"tick\":" << snapC.native.tick
                       << ",\"ratingMax\":" << baseRatingMax
                       << ",\"ratingEarned\":" << baseRatingEarned
                       << ",\"campaignFlagsHash\":\"" << fhBuf << "\""
                       << ",\"completedRegionsHash\":\"" << rhBuf << "\""
                       << ",\"worldBalance\":" << worldBalancePe32
                       << ",\"regionId\":" << loaded.regionId
                       << ",\"difficulty\":" << loaded.difficulty
                       << ",\"gameMode\":" << baseGameMode
                       << ",\"activeFlagsCount\":" << activeFlagsCount
                       << ",\"completedRegionsCount\":" << completedRegsCount
                       << ",\"realmCode\":" << realmCodeVal
                       << "}";
  };

  // Emit per-tick 8x8 diplomacy matrix & regional danger checksums
  // (matching ORACLE_REC_DIPLOMACY & ORACLE_REC_DANGER_HASH).
  auto emitDiplomacyAndDanger = [&](const cs::Continuation &snapC) {
    std::array<int, 8> peToNativeOwner{};
    peToNativeOwner.fill(-1);
    for (int nat = 0; nat < 8; ++nat) {
      const int pe = mission.pe32OwnerForNativeOwner(nat);
      if (pe >= 0 && pe < 8 && peToNativeOwner[std::size_t(pe)] < 0)
        peToNativeOwner[std::size_t(pe)] = nat;
    }
    const auto rSnap = mission.runner().snapshot();
    const auto &dip = rSnap.diplomacy;
    std::array<int, 8> peToDipIdx{};
    peToDipIdx.fill(-1);
    for (std::size_t di = 0u; di < dip.armyNames.size(); ++di) {
      const int natOwn = mission.ownerForArmy(dip.armyNames[di]);
      if (natOwn >= 0 && natOwn < 8) {
        const int peOwn = mission.pe32OwnerForNativeOwner(natOwn);
        if (peOwn >= 0 && peOwn < 8 && peToDipIdx[std::size_t(peOwn)] < 0)
          peToDipIdx[std::size_t(peOwn)] = int(di);
      }
    }

    std::array<bool, 8> activePeOwner{};
    const int localOwnerDip =
        (snapC.world.localOwner >= 0 && snapC.world.localOwner < 8) ? snapC.world.localOwner : 0;
    const int localPeDip = mission.pe32OwnerForNativeOwner(localOwnerDip);
    if (localPeDip >= 0 && localPeDip < 8)
      activePeOwner[std::size_t(localPeDip)] = true;
    for (unsigned o = 0u; o < 8u; ++o) {
      if (peToDipIdx[o] >= 0)
        activePeOwner[o] = true;
    }
    for (const auto &cr : snapC.world.creatures) {
      if (!cr.ai.active)
        continue;
      const int peO = mission.pe32OwnerForNativeOwner(cr.ai.owner);
      if (peO >= 0 && peO < 8)
        activePeOwner[std::size_t(peO)] = true;
    }

    std::uint64_t friendlyMask = 0u;
    std::uint64_t canViewMask = 0u;
    std::uint32_t lockedHash = 2166136261u;
    std::uint32_t dmgHash = 2166136261u;
    std::uint32_t activeOwnersMask = 0u;
    for (unsigned o = 0u; o < 8u; ++o) {
      const int natA = peToNativeOwner[o];
      const int dipA = peToDipIdx[o];
      const bool activeA = activePeOwner[o] && (natA >= 0);
      if (activeA)
        activeOwnersMask |= (1u << o);
      for (unsigned k = 0u; k < 8u; ++k) {
        const int natB = peToNativeOwner[k];
        const int dipB = peToDipIdx[k];
        const bool bothActive = activeA && activePeOwner[k] && (natB >= 0);
        std::uint8_t fr = 0u;
        std::uint8_t vw = 0u;
        std::uint8_t lk = 0u;
        std::uint32_t dmg = 0u;
        if (bothActive) {
          fr = (snapC.world.relation[std::size_t(natA)][std::size_t(natB)] != 0) ? 1u : 0u;
          if (snapC.native.ownerVisibility) {
            vw = (snapC.native.ownerVisibility->sharing[std::size_t(natA)][std::size_t(natB)] != 0)
                     ? 1u
                     : 0u;
          } else {
            vw = (o == k) ? 1u : 0u;
          }
          if (snapC.native.wizards)
            dmg = snapC.native.wizards->friendlyDamage[std::size_t(natA)][std::size_t(natB)];
          if (dipA >= 0 && dipB >= 0 &&
              std::size_t(dipA) < dip.allianceLockMatrix.size() &&
              std::size_t(dipB) < dip.allianceLockMatrix[std::size_t(dipA)].size()) {
            lk = (dip.allianceLockMatrix[std::size_t(dipA)][std::size_t(dipB)] != 0u) ? 1u : 0u;
          }
        }
        if (fr)
          friendlyMask |= (std::uint64_t(1u) << (o * 8u + k));
        if (vw)
          canViewMask |= (std::uint64_t(1u) << (o * 8u + k));
        lockedHash = fnv1a32Byte(lockedHash, lk);
        dmgHash = fnv1a32U32(dmgHash, dmg);
      }
    }
    char fmBuf[24];
    char vmBuf[24];
    char lhBuf[16];
    char dmBuf[16];
    std::snprintf(fmBuf, sizeof(fmBuf), "0x%016llx", static_cast<unsigned long long>(friendlyMask));
    std::snprintf(vmBuf, sizeof(vmBuf), "0x%016llx", static_cast<unsigned long long>(canViewMask));
    std::snprintf(lhBuf, sizeof(lhBuf), "0x%08x", lockedHash);
    std::snprintf(dmBuf, sizeof(dmBuf), "0x%06x", dmgHash & 0x00ffffffu);
    if (!firstDiplomacyState) diplomacyStatesJson << ",\n";
    firstDiplomacyState = false;
    diplomacyStatesJson << "    {\"tick\":" << snapC.native.tick
                        << ",\"friendlyMask\":\"" << fmBuf << "\""
                        << ",\"canViewMask\":\"" << vmBuf << "\""
                        << ",\"allianceLockedHash\":\"" << lhBuf << "\""
                        << ",\"activeOwnersMask\":" << activeOwnersMask
                        << ",\"friendlyDmgHash24\":\"" << dmBuf << "\""
                        << "}";

    const auto &regions = snapC.native.regions;
    const unsigned regCnt = static_cast<unsigned>(std::min<std::size_t>(regions.size(), 4096u));
    std::uint32_t dangerHash = 0u;
    std::uint32_t deductHash = 0u;
    unsigned nzDangerRegs = 0u;
    unsigned nzDeductRegs = 0u;
    unsigned nzBaseRegs = 0u;
    if (regCnt > 0u) {
      dangerHash = 2166136261u;
      deductHash = 2166136261u;
      for (unsigned r = 0u; r < regCnt; ++r) {
        const auto &reg = regions[r];
        unsigned anyD = 0u;
        unsigned anyK = 0u;
        for (unsigned peO = 0u; peO < 8u; ++peO) {
          const int natO = peToNativeOwner[peO];
          for (unsigned j = 0u; j < 7u; ++j) {
            const std::uint8_t dv =
                (natO >= 0) ? reg.danger[std::size_t(natO)][j] : 0u;
            dangerHash = fnv1a32Byte(dangerHash, dv);
            if (dv != 0u)
              anyD = 1u;
            const std::uint8_t kv =
                (natO >= 0) ? reg.deductedDanger[std::size_t(natO)][j] : 0u;
            deductHash = fnv1a32Byte(deductHash, kv);
            if (kv != 0u)
              anyK = 1u;
          }
        }
        dangerHash = fnv1a32Byte(dangerHash, reg.dangerBase);
        if (reg.dangerBase != 0u) {
          anyD = 1u;
          ++nzBaseRegs;
        }
        nzDangerRegs += anyD;
        nzDeductRegs += anyK;
      }
    }
    std::uint32_t dtHash = 2166136261u;
    std::uint32_t ktHash = 2166136261u;
    for (unsigned peO = 0u; peO < 8u; ++peO) {
      const int natO = peToNativeOwner[peO];
      std::uint32_t dTot = 0u;
      std::uint32_t kTot = 0u;
      if (natO >= 0 && snapC.native.regionalDanger) {
        dTot = static_cast<std::uint32_t>(
            snapC.native.regionalDanger->state.dangerTotals[std::size_t(natO)]);
        kTot = static_cast<std::uint32_t>(
            snapC.native.regionalDanger->state.deductionTotals[std::size_t(natO)]);
      }
      dtHash = fnv1a32U32(dtHash, dTot);
      ktHash = fnv1a32U32(ktHash, kTot);
    }
    char dhBuf[16];
    char khBuf[16];
    char dthBuf[16];
    char kthBuf[16];
    std::snprintf(dhBuf, sizeof(dhBuf), "0x%08x", dangerHash);
    std::snprintf(khBuf, sizeof(khBuf), "0x%08x", deductHash);
    std::snprintf(dthBuf, sizeof(dthBuf), "0x%08x", dtHash);
    std::snprintf(kthBuf, sizeof(kthBuf), "0x%08x", ktHash);
    if (!firstDangerHash) dangerHashesJson << ",\n";
    firstDangerHash = false;
    dangerHashesJson << "    {\"tick\":" << snapC.native.tick
                     << ",\"dangerHash\":\"" << dhBuf << "\""
                     << ",\"deductionHash\":\"" << khBuf << "\""
                     << ",\"dangerTotalsHash\":\"" << dthBuf << "\""
                     << ",\"deductionTotalsHash\":\"" << kthBuf << "\""
                     << ",\"regionCount\":" << regCnt
                     << ",\"nonZeroDangerRegions\":" << nzDangerRegs
                     << ",\"nonZeroDeductRegions\":" << nzDeductRegs
                     << ",\"nonZeroBaseRegions\":" << nzBaseRegs
                     << "}";

    auto natToPe = [&](int natOwn) -> int {
      return mission.pe32OwnerForNativeOwner(natOwn);
    };
    appendMagicMistHashJson(magicMistHashesJson, firstMagicMistHash, snapC.native.tick, snapC);
    appendPopTimersHashJson(popTimersHashesJson, firstPopTimersHash, snapC.native.tick, snapC,
                            mission.profile(), peToNativeOwner, natToPe);
    appendEffectPoolHashJson(effectPoolHashesJson, firstEffectPoolHash, snapC.native.tick, snapC,
                             &mission.portals());
    appendDoorTrapPortalJson(doorTrapPortalJson, firstDoorTrapPortal, snapC.native.tick, snapC,
                             &mission);
    appendOrderRouteHashJson(orderRouteHashesJson, firstOrderRouteHash, snapC.native.tick, snapC,
                             &liveNativeToPe32);
    appendOwnerBrainHashJson(ownerBrainHashesJson, firstOwnerBrainHash, snapC.native.tick, snapC,
                             mission.profile(), natToPe);
  };

  if (savImportReport) {
    // Emit immediate post-.sav-load snapshot at baseTick (matching Chaos.exe's tick == baseTick
    // snapshot captured right after ORACLE_CMD_SAVE), seed terrain/worldObject delta baselines
    // without emitting synthetic 'init' deltas, and apply any boundary `reseed <baseTick> <seed>`
    // command so post-save tick baseTick+1 shares the exact R250 PRNG stream with Chaos.exe.
    const auto &loadedC = mission.continuation();
    emitSimSnapshot(loadedC);
    if (fowGrid && fowGrid->forceRefreshPending()) {
      // Fresh .sav load (e.g. seg 0 anchor.sav, where Wine also executed Map::Load):
      // run the initial Map::Load force-refresh immediately at baseTick so shroud/FOW
      // matches Chaos.exe before tick baseTick+1 steps.
      stepFowGridFor(loadedC, /*detectSpawns=*/false);
      fowGridSteppedOrLoaded = true;
    }
    emitFowHash(loadedC, /*stepAfter=*/false);
    emitTerrainHash(loadedC, 0u);
    emitWizardAndCampaignState(loadedC);
    emitDiplomacyAndDanger(loadedC);
    {
      const auto dims = loadedC.world.dimensions;
      const std::size_t expectedCells =
          (dims.x > 0 && dims.y > 0 && dims.z > 0)
              ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
              : 0u;
      if (expectedCells > 0u && loadedC.native.cells.size() == expectedCells) {
        prevTerrainCells.resize(expectedCells);
        for (std::size_t idx = 0u; idx < expectedCells; ++idx) {
          const auto &cell = loadedC.native.cells[idx];
          prevTerrainCells[idx] =
              (std::uint32_t(cell.kind) & 0xffffu) |
              ((std::uint32_t(cell.flags) & kTerrainPackMask) << 16);
        }
        terrainBaselineInited = true;
      }
      const auto &wobjs = loadedC.native.worldObjects;
      prevWorldObjs.resize(wobjs.size());
      for (std::size_t si = 0u; si < wobjs.size(); ++si) {
        const auto &wo = wobjs[si];
        prevWorldObjs[si] = {wo.active, wo.objectType, wo.position.x,
                             wo.position.y, wo.position.z};
      }
      worldObjBaselineInited = true;
    }
    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      const auto &cmd = cmds[ci];
      if (cmd.kind == "reseed" && cmd.tick == baseTick && !cmd.args.empty()) {
        mission.reseedSimulationRandom(std::uint32_t(cmd.args[0]));
        if (!firstCmdLog) cmdsJson << ",\n";
        firstCmdLog = false;
        cmdsJson << "    {\"index\":" << ci << ",\"tick\":" << baseTick
                 << ",\"kind\":\"reseed\",\"accepted\":true}";
      }
    }
  }

  for (unsigned t = baseTick + 1u; t <= ticks; ++t) {
    for (int dlgGuard = 0; dlgGuard < 8 && mission.pausedForDialogue(); ++dlgGuard) {
      auto dlg = mission.pendingDialogue();
      if (!dlg)
        break;
      bool handledByIfaceEvt = false;
      for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
        const auto &cmd = cmds[ci];
        if (cmd.kind != "iface_evt" || ifaceEvtExecuted[ci])
          continue;
        if (cmd.tick == dlg->eventId && cmd.args.size() >= 3) {
          ifaceEvtExecuted[ci] = true;
          const char *cname = ifaceCmdName(cmd.args[0]);
          bool accepted = false;
          if (cname && *cname) {
            std::optional<std::int32_t> spArg;
            std::optional<std::int32_t> crArg;
            if (cmd.args[1] >= 0) spArg = cmd.args[1];
            if (cmd.args[2] >= 0) crArg = cmd.args[2];
            mission.dispatchInterfaceCommand(cname, spArg, crArg);
            accepted = true;
          }
          if (!firstCmdLog) cmdsJson << ",\n";
          firstCmdLog = false;
          cmdsJson << "    {\"index\":" << ci << ",\"tick\":" << t
                   << ",\"kind\":\"iface_evt\",\"accepted\":" << (accepted ? "true" : "false") << "}";
          handledByIfaceEvt = true;
          break;
        }
      }
      if (handledByIfaceEvt)
        continue;
      const bool hasTutorialCmd =
          respectTutorialDialogue && !dlg->action.tutorialCommand.empty();
      if (!hasTutorialCmd)
        mission.acknowledgeDialogue(dlg->eventId);
      else
        break;
    }

    syncLivePe32Slots(mission.continuation(), false);

    auto resolveActiveSlotIn = [&](const cs::Continuation &c, int requestedSlot)
        -> std::optional<unsigned> {
      if (requestedSlot < 0)
        return std::nullopt;
      const unsigned u = unsigned(requestedSlot);
      if (const auto it = livePe32ToNative.find(u); it != livePe32ToNative.end()) {
        const unsigned s = it->second;
        if (s < c.world.creatures.size() && c.world.creatures[s].ai.active &&
            s < c.generations.size() && c.generations[s] != 0u) {
          return s;
        }
      }
      return std::nullopt;
    };

    const bool deferGiveItemPostStep = (commandDelayTicks > 0u || !savPath.empty());
    // Dispatch scheduled commands for tick t (non-reseed commands shifted by
    // commandDelayTicks to align with Chaos.exe's NetClient turn buffer).
    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      const auto &cmd = cmds[ci];
      if (cmd.kind == "iface_evt" || cmd.kind == "save" ||
          (cmd.kind == "iface" && !savPath.empty()) ||
          (cmd.kind == "give_item" && deferGiveItemPostStep))
        continue;
      const unsigned effectiveTick =
          (cmd.kind == "reseed" || cmd.kind == "anim_norm" ||
           cmd.kind == "iface" || cmd.kind == "give_item")
              ? cmd.tick
              : (cmd.tick + commandDelayTicks);
      if (effectiveTick != t)
        continue;
      bool accepted = false;
      std::string errMsg;
      const auto &c = mission.continuation();
      auto makeHandle = [&](int slot) -> std::optional<game::Handle> {
        auto resolved = resolveActiveSlotIn(c, slot);
        if (!resolved)
          return std::nullopt;
        return game::Handle{*resolved, c.generations[*resolved]};
      };
      auto findLivingOwnerHandle = [&](int targetPe32Owner) -> std::optional<game::Handle> {
        std::optional<unsigned> fallback;
        int bestDist2 = 0x7fffffff;
        int refX = 0, refY = 0;
        if (!c.world.creatures.empty() && c.world.creatures[0].ai.active) {
          refX = c.world.creatures[0].ai.position.x;
          refY = c.world.creatures[0].ai.position.y;
        }
        for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
          const auto &cr = c.world.creatures[s];
          if (!cr.ai.active || cr.ai.health == 0u)
            continue;
          if (cr.ai.type == 27u)
            continue;
          if (mission.pe32OwnerForNativeOwner(cr.ai.owner) != targetPe32Owner)
            continue;
          if (s >= c.generations.size() || c.generations[s] == 0u)
            continue;
          if (cs::model::isWizardKind(cr.ai.kind))
            return game::Handle{s, c.generations[s]};
          const int dx = cr.ai.position.x - refX;
          const int dy = cr.ai.position.y - refY;
          const int d2 = dx * dx + dy * dy;
          if (!fallback || d2 < bestDist2) {
            bestDist2 = d2;
            fallback = s;
          }
        }
        if (fallback)
          return game::Handle{*fallback, c.generations[*fallback]};
        return std::nullopt;
      };

      const auto beforeCmdMain = mission.continuation().native.random;
      try {
        if (cmd.kind == "reseed" && cmd.args.size() >= 1) {
          mission.reseedSimulationRandom(std::uint32_t(cmd.args[0]));
          accepted = true;
        } else if (cmd.kind == "anim_norm") {
          mission.normalizeAnimationsForPe32Save();
          accepted = true;
        } else if (cmd.kind == "iface" && cmd.args.size() >= 3) {
          const char *cname = ifaceCmdName(cmd.args[0]);
          if (cname && *cname) {
            std::optional<std::int32_t> spArg;
            std::optional<std::int32_t> crArg;
            if (cmd.args[1] >= 0) spArg = cmd.args[1];
            if (cmd.args[2] >= 0) crArg = cmd.args[2];
            mission.dispatchInterfaceCommand(cname, spArg, crArg);
            accepted = true;
          }
        } else if (cmd.kind == "move" && cmd.args.size() >= 4) {
          if (auto h = makeHandle(cmd.args[0])) {
            game::CreatureIntent intent;
            intent.actor = *h;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = {cmd.args[1], cmd.args[2], cmd.args[3]};
            mission.command(intent);
            accepted = true;
          }
        } else if (cmd.kind == "move_portal" && cmd.args.size() >= 1) {
          if (auto h = makeHandle(cmd.args[0])) {
            if (capturedMovePortalCells[ci]) {
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = *capturedMovePortalCells[ci];
              mission.command(intent);
              accepted = true;
            } else {
              for (const auto &portal : mission.portals()) {
                if (!portal.open)
                  continue;
                // Exact Chaos.exe oracle_observer.c: move_portal orders the actor
                // directly onto portal.arenaPosition (even if a vanishing boss still
                // occupies it when the command is issued).
                const auto dst = portal.arenaPosition;
                game::CreatureIntent intent;
                intent.actor = *h;
                intent.kind = game::CreatureOrderKind::move;
                intent.position = {dst.x, dst.y, dst.z};
                mission.command(intent);
                accepted = true;
                break;
              }
            }
          }
        } else if (cmd.kind == "move_owner" && cmd.args.size() >= 2) {
          auto ah = makeHandle(cmd.args[0]);
          auto th = findLivingOwnerHandle(cmd.args[1]);
          if (ah && th) {
            const auto &ap = c.world.creatures[ah->slot].ai.position;
            auto tp = c.world.creatures[th->slot].ai.position;
            const int dx = tp.x - ap.x;
            const int dy = tp.y - ap.y;
            const int adx = dx < 0 ? -dx : dx;
            const int ady = dy < 0 ? -dy : dy;
            if (dx * dx + dy * dy > 36) {
              if (adx <= 40 && ady <= 40) {
                const int cheb = adx > ady ? adx : ady;
                if (cheb > 5) {
                  const int nx = tp.x - (dx * 5) / cheb;
                  const int ny = tp.y - (dy * 5) / cheb;
                  if (nx >= 0 && ny >= 0) {
                    tp.x = nx;
                    tp.y = ny;
                  }
                }
              }
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {tp.x, tp.y, tp.z};
              mission.command(intent);
              accepted = true;
            }
          }
        } else if ((cmd.kind == "move_item" || cmd.kind == "move_nearest_item") &&
                   cmd.args.size() >= 2) {
          if (auto ah = makeHandle(cmd.args[0])) {
            if (capturedMoveItemCells[ci]) {
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = *capturedMoveItemCells[ci];
              mission.command(intent);
              accepted = true;
            } else if (cmd.kind == "move_nearest_item") {
              const auto &ap = c.world.creatures[ah->slot].ai.position;
              const int mw = std::max(1, c.world.dimensions.x);
              const int mh = std::max(1, c.world.dimensions.y);
              int bestDist = 0x7fffffff;
              std::optional<game::Point> bestPos;
              for (const auto &obj : c.native.worldObjects) {
                if (!obj.active || int(obj.objectType) != cmd.args[1])
                  continue;
                int dx = std::abs(obj.position.x - ap.x);
                if (mw - dx < dx) dx = mw - dx;
                int dy = std::abs(obj.position.y - ap.y);
                if (mh - dy < dy) dy = mh - dy;
                const int dist = dx + dy;
                if (!bestPos || dist < bestDist) {
                  bestDist = dist;
                  bestPos = game::Point{obj.position.x, obj.position.y, obj.position.z};
                }
              }
              if (bestPos) {
                game::CreatureIntent intent;
                intent.actor = *ah;
                intent.kind = game::CreatureOrderKind::move;
                intent.position = *bestPos;
                mission.command(intent);
                accepted = true;
              }
            } else {
              for (const auto &obj : c.native.worldObjects) {
                if (!obj.active || int(obj.objectType) != cmd.args[1])
                  continue;
                game::CreatureIntent intent;
                intent.actor = *ah;
                intent.kind = game::CreatureOrderKind::move;
                intent.position = {obj.position.x, obj.position.y, obj.position.z};
                mission.command(intent);
                accepted = true;
                break;
              }
            }
          }
        } else if (cmd.kind == "stop" && cmd.args.size() >= 1) {
          if (auto h = makeHandle(cmd.args[0])) {
            if (capturedStopCells[ci]) {
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = *capturedStopCells[ci];
              mission.command(intent);
              accepted = true;
            } else {
              accepted = mission.stopPlayerGroup({*h});
            }
          }
        } else if (cmd.kind == "attack" && cmd.args.size() >= 2) {
          auto ah = makeHandle(cmd.args[0]);
          auto th = makeHandle(cmd.args[1]);
          if (ah && th) {
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::attack;
            intent.target = *th;
            mission.command(intent);
            accepted = true;
          }
        } else if (cmd.kind == "attack_owner" && cmd.args.size() >= 2) {
          auto th = findLivingOwnerHandle(cmd.args[1]);
          if (th) {
            if (cmd.args[0] < 0) {
              for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
                const auto &cr = c.world.creatures[s];
                if (!cr.ai.active || cr.ai.health == 0u || cr.ai.owner != 0)
                  continue;
                if (cs::model::isWizardKind(cr.ai.kind) || cr.ai.type == 27u)
                  continue;
                if (s >= c.generations.size() || c.generations[s] == 0u)
                  continue;
                game::CreatureIntent intent;
                intent.actor = game::Handle{s, c.generations[s]};
                intent.kind = game::CreatureOrderKind::attack;
                intent.target = *th;
                mission.command(intent);
                accepted = true;
              }
            } else if (auto ah = makeHandle(cmd.args[0])) {
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::attack;
              intent.target = *th;
              mission.command(intent);
              accepted = true;
            }
          }
        } else if (cmd.kind == "cast" && cmd.args.size() >= 9) {
          // cast <tick> <spell> <src_slot> <tgt_slot|-1|-2> <sx> <sy> <sz> <tx> <ty> <tz>
          // Resolve dynamic (-1/-2) casts using exact end-of-submission-tick capture
          // (or inline fallback when commandDelayTicks == 0 or cmd.tick < startTick).
          int effTgtSlot = cmd.args[2];
          std::optional<unsigned> effNativeTgtSlot;
          game::Point effSrc{cmd.args[3], cmd.args[4], cmd.args[5]};
          game::Point effDst{cmd.args[6], cmd.args[7], cmd.args[8]};
          if (capturedDynamicCasts[ci].valid) {
            effTgtSlot = capturedDynamicCasts[ci].resolvedTargetSlot;
            effNativeTgtSlot = capturedDynamicCasts[ci].resolvedNativeTargetSlot;
            effSrc = capturedDynamicCasts[ci].srcCell;
            effDst = capturedDynamicCasts[ci].dstCell;
          } else if (cmd.args[2] == -2 || cmd.args[3] < 0 || cmd.args[6] < 0) {
            int casterPe32Owner = 0;
            if (auto sh = makeHandle(cmd.args[1])) {
              const auto &caster = c.world.creatures[sh->slot];
              casterPe32Owner = mission.pe32OwnerForNativeOwner(caster.ai.owner);
              if (cmd.args[3] < 0)
                effSrc = {caster.ai.position.x, caster.ai.position.y, caster.ai.position.z};
            }
            if (cmd.args[2] == -2) {
              int bestDist = 0x7fffffff;
              int bestPe32Slot = -1;
              unsigned bestNativeSlot = 0u;
              for (const auto &[pe32Id, s] : livePe32ToNative) {
                if (s >= c.world.creatures.size())
                  continue;
                const auto &cand = c.world.creatures[s];
                if (!cand.ai.active || cand.ai.health == 0u || cand.ai.type == 27u)
                  continue;
                if (mission.pe32OwnerForNativeOwner(cand.ai.owner) == casterPe32Owner)
                  continue;
                const int d = std::max(std::abs(cand.ai.position.x - effSrc.x),
                                       std::abs(cand.ai.position.y - effSrc.y));
                if (d < bestDist) {
                  bestDist = d;
                  bestPe32Slot = int(pe32Id);
                  bestNativeSlot = s;
                }
              }
              effTgtSlot = bestPe32Slot;
              if (effTgtSlot >= 0) {
                effNativeTgtSlot = bestNativeSlot;
                const auto &tp = c.world.creatures[bestNativeSlot].ai.position;
                effDst = {tp.x, tp.y, tp.z};
              } else {
                effDst = {effSrc.x + 2, effSrc.y, effSrc.z};
              }
            } else if (cmd.args[6] < 0) {
              if (effTgtSlot >= 0) {
                if (auto th = makeHandle(effTgtSlot)) {
                  effNativeTgtSlot = th->slot;
                  const auto &tp = c.world.creatures[th->slot].ai.position;
                  effDst = {tp.x, tp.y, tp.z};
                } else if (const auto it = lastNativeForPe32.find(unsigned(effTgtSlot));
                           it != lastNativeForPe32.end() &&
                           it->second < c.world.creatures.size()) {
                  // Exact oracle_observer.c:1508..1513: even if target slot is inactive/dead,
                  // read its last stored tile coordinates from the PE32 creature slot.
                  const auto &tp = c.world.creatures[it->second].ai.position;
                  effDst = {tp.x, tp.y, tp.z};
                }
              } else {
                const int rx = effSrc.x + cmd.args[7];
                const int ry = effSrc.y + cmd.args[8];
                effDst = {rx > 0 ? rx : 1, ry > 0 ? ry : 1, effSrc.z};
              }
            }
          }
          if (auto ah = makeHandle(cmd.args[1])) {
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = unsigned(cmd.args[0]);
            intent.position = effDst;
            if (effTgtSlot >= 0) {
              if (effNativeTgtSlot && *effNativeTgtSlot < c.world.creatures.size() &&
                  c.world.creatures[*effNativeTgtSlot].ai.active &&
                  *effNativeTgtSlot < c.generations.size() &&
                  c.generations[*effNativeTgtSlot] != 0u) {
                intent.target = game::Handle{*effNativeTgtSlot, c.generations[*effNativeTgtSlot]};
              } else {
                intent.target = makeHandle(effTgtSlot);
              }
              if (intent.target && intent.spell != 41u && intent.spell != 52u &&
                  intent.spell != 60u && intent.spell != 71u && intent.spell != 74u &&
                  intent.spell != 80u && intent.spell != 82u && intent.spell != 85u &&
                  intent.spell != 87u && intent.spell != 89u && intent.spell != 90u &&
                  intent.target->slot < c.world.creatures.size() &&
                  c.world.creatures[intent.target->slot].ai.health == 0u) {
                const auto &dp = c.world.creatures[intent.target->slot].ai.position;
                if (dp.x > 0 || dp.y > 0 || dp.z > 0)
                  intent.position = {dp.x, dp.y, dp.z};
                intent.target.reset();
              } else if (!intent.target && effTgtSlot > 0) {
                std::optional<unsigned> deadIdx = effNativeTgtSlot;
                if (!deadIdx) {
                  if (const auto lit = lastNativeForPe32.find(unsigned(effTgtSlot));
                      lit != lastNativeForPe32.end()) {
                    deadIdx = lit->second;
                  }
                }
                if (!deadIdx && !c.native.pe32PhaseSlots.empty()) {
                  for (unsigned s = 0u; s < c.world.creatures.size() && s < c.native.pe32PhaseSlots.size(); ++s) {
                    if (c.native.pe32PhaseSlots[s] == unsigned(effTgtSlot)) {
                      deadIdx = s;
                      break;
                    }
                  }
                }
                if (!deadIdx && cachedDormantPrefix.has_value())
                  deadIdx = *cachedDormantPrefix + unsigned(effTgtSlot);
                if (deadIdx && *deadIdx < c.world.creatures.size()) {
                  const auto &dp = c.world.creatures[*deadIdx].ai.position;
                  if (dp.x > 0 || dp.y > 0 || dp.z > 0)
                    intent.position = {dp.x, dp.y, dp.z};
                  if ((intent.spell == 41u || intent.spell == 60u ||
                       intent.spell == 71u || intent.spell == 74u ||
                       intent.spell == 80u ||
                       intent.spell == 82u || intent.spell == 85u ||
                       intent.spell == 87u || intent.spell == 90u) &&
                      *deadIdx < c.generations.size() && c.generations[*deadIdx] != 0u) {
                    intent.target = game::Handle{*deadIdx, c.generations[*deadIdx]};
                  }
                }
              }
            }
            mission.command(intent);
            accepted = true;
          } else if (cmd.args[0] > 0 && cmd.args[0] < 124) {
            // Exact Chaos.exe 0x0057b7e1..0x0057c118 (NetClient opcode 4 cast):
            // when the caster creature is already dead/missing (source == -1),
            // Chaos.exe skips mana checks, plays the cast sound at (sx, sy, sz + 2),
            // and still enters the spell dispatch jump table. For ET 30 (case 2,
            // esi == 3: spells 78/79/83/84/85/86), 0x0057c0df only requires
            // target != -1 and still spawns Effect Type 30 at target's last cell.
            const unsigned spellId = unsigned(cmd.args[0]);
            const cs::model::Cell castPos{effSrc.x, effSrc.y, effSrc.z + 2};
            enc::recordSimulationCue(
                mission.continuation(),
                {0u, mission.continuation().native.tick, enc::SimulationCueKind::cast,
                 spellId, UINT32_MAX, 0u, castPos});
            const bool isEt30Spell =
                spellId == 78u || spellId == 79u || spellId == 83u ||
                spellId == 84u || spellId == 85u || spellId == 86u;
            if (isEt30Spell && effTgtSlot >= 0) {
              auto resolveAnySlot = [&](int pe32Idx) -> std::optional<unsigned> {
                if (pe32Idx < 0)
                  return std::nullopt;
                if (auto h = makeHandle(pe32Idx))
                  return h->slot;
                if (const auto lit = lastNativeForPe32.find(unsigned(pe32Idx));
                    lit != lastNativeForPe32.end() &&
                    lit->second < c.world.creatures.size()) {
                  return lit->second;
                }
                if (!c.native.pe32PhaseSlots.empty()) {
                  for (unsigned s = 0u;
                       s < c.world.creatures.size() && s < c.native.pe32PhaseSlots.size();
                       ++s) {
                    if (c.native.pe32PhaseSlots[s] == unsigned(pe32Idx))
                      return s;
                  }
                }
                if (cachedDormantPrefix.has_value() &&
                    *cachedDormantPrefix + unsigned(pe32Idx) < c.world.creatures.size()) {
                  return *cachedDormantPrefix + unsigned(pe32Idx);
                }
                return std::nullopt;
              };
              const auto deadSrc = resolveAnySlot(cmd.args[1]);
              const auto deadTgt = resolveAnySlot(effTgtSlot);
              if (deadSrc && deadTgt) {
                accepted = mission.spawnDeadCasterEt30Cast(
                    spellId, *deadSrc, *deadTgt,
                    cs::model::Cell{effSrc.x, effSrc.y, effSrc.z},
                    cs::model::Cell{effDst.x, effDst.y, effDst.z});
              }
            }
          }
        } else if (cmd.kind == "cast_owner" && cmd.args.size() >= 3) {
          auto ah = makeHandle(cmd.args[1]);
          auto th = findLivingOwnerHandle(cmd.args[2]);
          if (ah && th) {
            const auto &tp = c.world.creatures[th->slot].ai.position;
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = unsigned(cmd.args[0]);
            intent.target = *th;
            intent.position = {tp.x, tp.y, tp.z};
            mission.command(intent);
            accepted = true;
          }
        } else if (cmd.kind == "use_item" && cmd.args.size() >= 2) {
          // use_item <tick> <actor_slot> <inv_index>
          if (auto ah = makeHandle(cmd.args[0])) {
            const unsigned invIdx = unsigned(std::max(0, cmd.args[1]));
            std::optional<unsigned> preItemId;
            if (ah->slot < c.world.creatures.size()) {
              const auto &actorCr = c.world.creatures[ah->slot];
              if (invIdx < actorCr.inventory.size() &&
                  actorCr.inventory[invIdx].available != 0u &&
                  actorCr.inventory[invIdx].count > 0u) {
                preItemId = actorCr.inventory[invIdx].kind;
              }
            }
            accepted = mission.activateInventoryArtifact(ah->slot, invIdx);
            const bool pe32RefusesWithSound =
                preItemId.has_value() && *preItemId <= 84u &&
                *preItemId != 5u && *preItemId != 23u && *preItemId != 25u &&
                *preItemId != 50u && *preItemId != 57u && *preItemId != 59u &&
                *preItemId != 61u;
            if (!accepted && pe32RefusesWithSound) {
              // Exact Chaos.exe 0x00468b1e..0x00468f3c: failed artifact activation
              // for switch-handled IDs (<= 84, excluding silent-return IDs) plays
              // 2D sound 1011 (0x3f3) during Phase 1 ProcessFrame.
              const unsigned failTick = (t > 0u) ? (t - 1u) : t;
              if (!firstSound2d) sounds2dJson << ",\n";
              firstSound2d = false;
              sounds2dJson << "    {\"tick\":" << failTick
                           << ",\"soundId\":1011,\"source\":\"use_item_fail\"}";
            }
          }
        } else if (cmd.kind == "give_item" && cmd.args.size() >= 2) {
          // give_item <tick> <actor_slot> <object_id>
          if (auto ah = makeHandle(cmd.args[0])) {
            accepted = mission.giveInventoryItem(
                ah->slot, unsigned(std::max(0, cmd.args[1])), /*notifyUi=*/true);
          }
        }
      } catch (const std::exception &ex) {
        accepted = false;
        errMsg = ex.what();
      }
      if (cmd.kind != "reseed" && cmd.kind != "iface" && cmd.kind != "give_item") {
        // Exact Chaos.exe World::Tick Phase 1 (ProcessNetworkCommands) runs before
        // g_gameTick increments from t-1 to t, so synchronous command PRNG draws
        // and PlaySpellCastSound triggers stamp at tick t-1.
        const unsigned phase1Tick = (t > 0u) ? (t - 1u) : t;
        extractR250Draws(phase1Tick, "main", beforeCmdMain,
                         mission.continuation().native.random, allDraws);
        recordBodyAnimTransitions(mission.continuation(), phase1Tick);
        auto pe32CastSoundId = [](unsigned sid) -> unsigned {
          if (sid >= 1u && sid <= 23u) return 701u;
          switch (sid) {
          case 97u: return 6u;
          case 99u: return 35u;
          case 95u: return 71u;
          case 96u: return 95u;
          case 102u: return 394u;
          case 93u: return 415u;
          case 94u: return 418u;
          case 33u: case 35u: case 38u: case 43u: case 44u: case 46u:
          case 50u: case 52u: case 54u: case 58u: case 65u: case 68u:
          case 69u: case 70u: case 75u: case 76u: case 82u: case 86u:
          case 91u: return 701u;
          case 62u: case 71u: case 89u: return 708u;
          case 81u: return 715u;
          case 92u: return 717u;
          case 55u: return 738u;
          case 77u: return 739u;
          case 41u: case 42u: case 74u: case 78u: case 79u: case 80u:
          case 83u: case 84u: case 85u: return 749u;
          case 98u: return 751u;
          default: return 0u;
          }
        };
        auto emitSound3dP1 = [&](unsigned tickVal, unsigned soundId, const cs::model::Cell &pos) {
          if (soundId == 0u) return;
          if (!firstSound3d) sounds3dJson << ",\n";
          firstSound3d = false;
          sounds3dJson << "    {\"tick\":" << tickVal
                       << ",\"soundId\":" << soundId
                       << ",\"cell\":[" << pos.x << "," << pos.y << "," << pos.z << "]}";
        };
        auto emitActionAudio3d = [&](const cs::Continuation &cont, unsigned tickVal,
                                     const enc::SimulationAudioCue &cue) {
          if (cue.auxArg == 0u && cue.spellOrCueId > 0u) {
            emitSound3dP1(tickVal, cue.spellOrCueId, cue.position);
            return;
          }
          const int actorOwner =
              cue.actorSlot < cont.world.creatures.size()
                  ? cont.world.creatures[cue.actorSlot].ai.owner
                  : 0;
          const std::uint8_t wizVoice = game::pe32DefaultWizardVoiceStage(
              cue.spellOrCueId, actorOwner, cont.world.localOwner);
          if (cue.auxArg == 1u) {
            const auto taunts = game::pe32SpeciesTauntSoundIds(cue.spellOrCueId);
            for (std::uint8_t k = 0u; k < taunts.count; ++k)
              emitSound3dP1(tickVal, unsigned(taunts.ids[k]), cue.position);
          } else if (cue.auxArg == 2u) {
            if (const auto sid = game::pe32SpeciesMeleeStrikeSoundId(cue.spellOrCueId, wizVoice))
              emitSound3dP1(tickVal, unsigned(*sid), cue.position);
          } else if (cue.auxArg == 3u) {
            if (const auto sid = game::pe32SpeciesFlinchSoundId(cue.spellOrCueId, wizVoice))
              emitSound3dP1(tickVal, unsigned(*sid), cue.position);
          } else if (cue.auxArg == 5u) {
            if (const auto sid = game::pe32SpeciesDeathSoundId(cue.spellOrCueId, wizVoice))
              emitSound3dP1(tickVal, unsigned(*sid), cue.position);
          }
        };
        for (const auto &cue : enc::drainSimulationCues(mission.continuation())) {
          if (!firstAudioCue) audioCuesJson << ",\n";
          firstAudioCue = false;
          audioCuesJson << "    {\"tick\":" << phase1Tick
                        << ",\"kind\":" << unsigned(cue.kind)
                        << ",\"spellOrCueId\":" << cue.spellOrCueId
                        << ",\"actorSlot\":" << cue.actorSlot
                        << ",\"auxArg\":" << cue.auxArg
                        << ",\"cell\":[" << cue.position.x << "," << cue.position.y << "," << cue.position.z << "]}";
          if (cue.kind == enc::SimulationCueKind::cast && cue.spellOrCueId > 0u) {
            if (!accepted && cue.actorSlot != UINT32_MAX) {
              // Exact Chaos.exe 0x0057bd23..0x0057bd44: when LiveSession::command
              // rolls back a cast refused by throw-arc check ("Cast blocked"),
              // g_worldBalance (0x00657d44) was already shifted before castCue
              // and is not reverted by the mana refund.
              const auto &curCont = mission.continuation();
              if (curCont.native.wizards &&
                  cue.spellOrCueId < curCont.native.wizards->admission.spells.size() &&
                  cue.actorSlot < curCont.world.creatures.size() &&
                  curCont.world.creatures[cue.actorSlot].block7c == 0u) {
                const auto &admSpell =
                    curCont.native.wizards->admission.spells[cue.spellOrCueId];
                if (admSpell.resourceMode == 0u)
                  blockedCastWorldBalanceDelta -= static_cast<int>(admSpell.resourceDelta);
                else if (admSpell.resourceMode == 2u)
                  blockedCastWorldBalanceDelta += static_cast<int>(admSpell.resourceDelta);
              }
            }
            if (!firstSpellSound) spellSoundsJson << ",\n";
            firstSpellSound = false;
            spellSoundsJson << "    {\"tick\":" << phase1Tick
                            << ",\"spellId\":" << cue.spellOrCueId
                            << ",\"cell\":[" << cue.position.x << "," << cue.position.y << "," << cue.position.z << "]}";
            emitSound3dP1(phase1Tick, pe32CastSoundId(cue.spellOrCueId), cue.position);
          } else if (cue.kind == enc::SimulationCueKind::effectCue && cue.spellOrCueId > 0u) {
            emitSound3dP1(phase1Tick, cue.spellOrCueId, cue.position);
          } else if (cue.kind == enc::SimulationCueKind::artifactAudio &&
                     cue.auxArg == 0u && cue.spellOrCueId > 0u) {
            emitSound3dP1(phase1Tick, cue.spellOrCueId, cue.position);
          } else if (cue.kind == enc::SimulationCueKind::actionAudio) {
            emitActionAudio3d(mission.continuation(), phase1Tick, cue);
          }
        }
      }

      if (!firstCmdLog) cmdsJson << ",\n";
      firstCmdLog = false;
      cmdsJson << "    {\"index\":" << ci << ",\"tick\":" << t
               << ",\"kind\":\"" << jsonEscape(cmd.kind) << "\""
               << ",\"accepted\":" << (accepted ? "true" : "false");
      if (!errMsg.empty())
        cmdsJson << ",\"error\":\"" << jsonEscape(errMsg) << "\"";
      cmdsJson << "}";
    }

    // Exact Chaos.exe oracle_observer.c phase order: SpeechBox auto-dismiss runs
    // BEFORE World::Update while g_gameTick is still t-1, so any Hermes departure/
    // reset PRNG draws (0x0050dbee) and body-anim resets stamp at phase1Tick = t-1.
    if (mission.runner().config().autoDialogueDismissDelayTicks > 0u) {
      const auto beforePreDlgMain = mission.continuation().native.random;
      mission.advancePreStepAutoDismissDialogues();
      const unsigned phase1Tick = (t > 0u) ? (t - 1u) : t;
      extractR250Draws(phase1Tick, "main", beforePreDlgMain,
                       mission.continuation().native.random, allDraws);
      recordBodyAnimTransitions(mission.continuation(), phase1Tick);
    }

    const auto beforeMain = mission.continuation().native.random;
    const bool hasWiz = bool(mission.continuation().native.wizards);
    const auto beforeWiz = hasWiz ? mission.continuation().native.wizards->random
                                  : mnm::reconstruction::combat::RandomState{};
    const bool hasOwnerSources = bool(mission.continuation().native.ownerSources);
    const bool hasOwnerPlanner = bool(mission.continuation().native.ownerPlanner);
    const auto beforeBrain = hasOwnerSources
                                 ? mission.continuation().native.ownerSources->storage.sources.random
                                 : (hasOwnerPlanner ? mission.continuation().native.ownerPlanner->random
                                                    : mnm::reconstruction::combat::RandomState{});

    // Capture every Brain PRNG draw directly via RandomDrawHook so bootstrap ticks
    // with >= 250 draws never wrap modulo 250 in extractR250Draws.
    const mnm::reconstruction::combat::RandomState *brainRngPtr =
        hasOwnerSources ? &mission.continuation().native.ownerSources->storage.sources.random
                        : (hasOwnerPlanner ? &mission.continuation().native.ownerPlanner->random
                                           : nullptr);
    std::vector<std::uint32_t> capturedBrainDraws;
    enc::MissionStepReport stepRep;
    {
      StepBrainHookGuard hookGuard(brainRngPtr);
      stepRep = mission.step();
      capturedBrainDraws = std::move(StepBrainHookGuard::draws);
    }

    // In .sav replay mode, dispatch ORACLE_CMD_IFACE after World::Update so
    // SpeechBox auto-dismiss on tick t completes before UI interface triggers.
    // Any Illuminate=True dialogue fired by ORACLE_CMD_IFACE, SpeechBox auto-dismiss,
    // or mid-tick TriggerLocation is tagged preFow=true on mission.illuminationStampPreFow()
    // and stamped onto fowScratch_->displayGrid_ BEFORE Phase 23 UpdateFow.
    if (!savPath.empty()) {
      for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
        const auto &cmd = cmds[ci];
        if (cmd.kind != "iface" || cmd.tick != t || cmd.args.size() < 3)
          continue;
        bool accepted = false;
        const char *cname = ifaceCmdName(cmd.args[0]);
        if (cname && *cname) {
          std::optional<std::int32_t> spArg;
          std::optional<std::int32_t> crArg;
          if (cmd.args[1] >= 0) spArg = cmd.args[1];
          if (cmd.args[2] >= 0) crArg = cmd.args[2];
          mission.dispatchInterfaceCommand(cname, spArg, crArg);
          accepted = true;
        }
        if (!firstCmdLog) cmdsJson << ",\n";
        firstCmdLog = false;
        cmdsJson << "    {\"index\":" << ci << ",\"tick\":" << t
                 << ",\"kind\":\"iface\",\"accepted\":" << (accepted ? "true" : "false") << "}";
      }
    }

    const auto &afterC = mission.continuation();
    syncLivePe32Slots(afterC, false);
    // Exact Chaos.exe oracle_observer.c parity: ORACLE_CMD_GIVE_ITEM runs in
    // dispatch_scheduled_commands(tick) at the entry of tick+1's World::Update
    // (when g_gameTick == tick), i.e. AFTER tick's Phase 24 CheckEvents and
    // BEFORE tick's snapshot/inventory/sound-802 emission and tick+1's CheckEvents.
    if (deferGiveItemPostStep) {
      for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
        const auto &cmd = cmds[ci];
        if (cmd.kind != "give_item" || cmd.tick != t || cmd.args.size() < 2)
          continue;
        bool accepted = false;
        if (auto slot = resolveActiveSlotIn(afterC, cmd.args[0])) {
          accepted = mission.giveInventoryItem(
              *slot, unsigned(std::max(0, cmd.args[1])), /*notifyUi=*/true);
        }
        if (!firstCmdLog) cmdsJson << ",\n";
        firstCmdLog = false;
        cmdsJson << "    {\"index\":" << ci << ",\"tick\":" << t
                 << ",\"kind\":\"give_item\",\"accepted\":"
                 << (accepted ? "true" : "false") << "}";
      }
    }
    // Exact Chaos.exe oracle_observer.c parity: dispatch_scheduled_commands(t)
    // runs at end-of-tick t and captures live actor/item/portal coordinates for
    // NetClient packet delivery at t + commandDelayTicks.
    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      const auto &cmd = cmds[ci];
      if (cmd.tick != t)
        continue;
      if (cmd.kind == "stop" && cmd.args.size() >= 1) {
        if (auto slot = resolveActiveSlotIn(afterC, cmd.args[0])) {
          const auto &pos = afterC.world.creatures[*slot].ai.position;
          capturedStopCells[ci] = game::Point{pos.x, pos.y, pos.z};
        }
      } else if (cmd.kind == "cast" && cmd.args.size() >= 9 &&
                 (cmd.args[2] == -2 || cmd.args[3] < 0 || cmd.args[6] < 0)) {
        CapturedDynamicCast cap;
        cap.valid = true;
        cap.resolvedTargetSlot = cmd.args[2];
        cap.srcCell = {cmd.args[3], cmd.args[4], cmd.args[5]};
        cap.dstCell = {cmd.args[6], cmd.args[7], cmd.args[8]};
        int casterPe32Owner = 0;
        if (auto cslot = resolveActiveSlotIn(afterC, cmd.args[1])) {
          const auto &caster = afterC.world.creatures[*cslot];
          casterPe32Owner = mission.pe32OwnerForNativeOwner(caster.ai.owner);
          if (cmd.args[3] < 0)
            cap.srcCell = {caster.ai.position.x, caster.ai.position.y, caster.ai.position.z};
        }
        if (cmd.args[2] == -2) {
          int bestDist = 0x7fffffff;
          int bestPe32Slot = -1;
          unsigned bestNativeSlot = 0u;
          for (const auto &[pe32Id, s] : livePe32ToNative) {
            if (s >= afterC.world.creatures.size())
              continue;
            const auto &cand = afterC.world.creatures[s];
            if (!cand.ai.active || cand.ai.health == 0u || cand.ai.type == 27u)
              continue;
            if (mission.pe32OwnerForNativeOwner(cand.ai.owner) == casterPe32Owner)
              continue;
            const int d = std::max(std::abs(cand.ai.position.x - cap.srcCell.x),
                                   std::abs(cand.ai.position.y - cap.srcCell.y));
            if (d < bestDist) {
              bestDist = d;
              bestPe32Slot = int(pe32Id);
              bestNativeSlot = s;
            }
          }
          cap.resolvedTargetSlot = bestPe32Slot;
          if (bestPe32Slot >= 0) {
            cap.resolvedNativeTargetSlot = bestNativeSlot;
            const auto &tp = afterC.world.creatures[bestNativeSlot].ai.position;
            cap.dstCell = {tp.x, tp.y, tp.z};
          } else {
            cap.dstCell = {cap.srcCell.x + 2, cap.srcCell.y, cap.srcCell.z};
          }
        } else if (cmd.args[6] < 0) {
          if (cap.resolvedTargetSlot >= 0) {
            if (auto tslot = resolveActiveSlotIn(afterC, cap.resolvedTargetSlot)) {
              cap.resolvedNativeTargetSlot = *tslot;
              const auto &tp = afterC.world.creatures[*tslot].ai.position;
              cap.dstCell = {tp.x, tp.y, tp.z};
            } else if (const auto it = lastNativeForPe32.find(unsigned(cap.resolvedTargetSlot));
                       it != lastNativeForPe32.end() &&
                       it->second < afterC.world.creatures.size()) {
              // Exact oracle_observer.c:1508..1513: inactive/dead explicit target slots
              // still supply their last stored tile coordinates for opcode-4 aim.
              const auto &tp = afterC.world.creatures[it->second].ai.position;
              cap.dstCell = {tp.x, tp.y, tp.z};
            }
          } else {
            const int rx = cap.srcCell.x + cmd.args[7];
            const int ry = cap.srcCell.y + cmd.args[8];
            cap.dstCell = {rx > 0 ? rx : 1, ry > 0 ? ry : 1, cap.srcCell.z};
          }
        }
        capturedDynamicCasts[ci] = cap;
      } else if (cmd.kind == "move_nearest_item" && cmd.args.size() >= 2) {
        if (auto aslot = resolveActiveSlotIn(afterC, cmd.args[0])) {
          const auto &ap = afterC.world.creatures[*aslot].ai.position;
          const int mw = std::max(1, afterC.world.dimensions.x);
          const int mh = std::max(1, afterC.world.dimensions.y);
          int bestDist = 0x7fffffff;
          std::optional<game::Point> bestPos;
          for (const auto &obj : afterC.native.worldObjects) {
            if (!obj.active || int(obj.objectType) != cmd.args[1])
              continue;
            int dx = std::abs(obj.position.x - ap.x);
            if (mw - dx < dx) dx = mw - dx;
            int dy = std::abs(obj.position.y - ap.y);
            if (mh - dy < dy) dy = mh - dy;
            const int dist = dx + dy;
            if (!bestPos || dist < bestDist) {
              bestDist = dist;
              bestPos = game::Point{obj.position.x, obj.position.y, obj.position.z};
            }
          }
          if (bestPos)
            capturedMoveItemCells[ci] = bestPos;
        }
      } else if (cmd.kind == "move_item" && cmd.args.size() >= 2) {
        for (const auto &obj : afterC.native.worldObjects) {
          if (!obj.active || int(obj.objectType) != cmd.args[1])
            continue;
          capturedMoveItemCells[ci] = game::Point{obj.position.x, obj.position.y, obj.position.z};
          break;
        }
      } else if (cmd.kind == "move_portal" && cmd.args.size() >= 1) {
        for (const auto &portal : mission.portals()) {
          if (!portal.open)
            continue;
          capturedMovePortalCells[ci] = game::Point{
              portal.arenaPosition.x, portal.arenaPosition.y, portal.arenaPosition.z};
          break;
        }
      }
    }
    extractR250Draws(t, "main", beforeMain, afterC.native.random, allDraws);
    if (hasWiz && afterC.native.wizards)
      extractR250Draws(t, "wizard", beforeWiz, afterC.native.wizards->random, allDraws);
    if (hasOwnerSources && afterC.native.ownerSources) {
      if (!capturedBrainDraws.empty() &&
          capturedBrainDraws.size() >=
              ((afterC.native.ownerSources->storage.sources.random.left + 250u - beforeBrain.left) %
               250u)) {
        for (std::uint32_t v : capturedBrainDraws)
          allDraws.push_back({t, "brain", v});
      } else {
        extractR250Draws(t, "brain", beforeBrain,
                         afterC.native.ownerSources->storage.sources.random, allDraws);
      }
    } else if (hasOwnerPlanner && afterC.native.ownerPlanner) {
      if (!capturedBrainDraws.empty() &&
          capturedBrainDraws.size() >=
              ((afterC.native.ownerPlanner->random.left + 250u - beforeBrain.left) % 250u)) {
        for (std::uint32_t v : capturedBrainDraws)
          allDraws.push_back({t, "brain", v});
      } else {
        extractR250Draws(t, "brain", beforeBrain,
                         afterC.native.ownerPlanner->random, allDraws);
      }
    }

    // Drain per-tick simulation audio cues (spell casts, melee/action SFX, artifact SFX).
    auto pe32CastSoundIdP2 = [](unsigned sid) -> unsigned {
      if (sid >= 1u && sid <= 23u) return 701u;
      switch (sid) {
      case 97u: return 6u;
      case 99u: return 35u;
      case 95u: return 71u;
      case 96u: return 95u;
      case 102u: return 394u;
      case 93u: return 415u;
      case 94u: return 418u;
      case 33u: case 35u: case 38u: case 43u: case 44u: case 46u:
      case 50u: case 52u: case 54u: case 58u: case 65u: case 68u:
      case 69u: case 70u: case 75u: case 76u: case 82u: case 86u:
      case 91u: return 701u;
      case 62u: case 71u: case 89u: return 708u;
      case 81u: return 715u;
      case 92u: return 717u;
      case 55u: return 738u;
      case 77u: return 739u;
      case 41u: case 42u: case 74u: case 78u: case 79u: case 80u:
      case 83u: case 84u: case 85u: return 749u;
      case 98u: return 751u;
      default: return 0u;
      }
    };
    auto emitSound3dP2 = [&](unsigned tickVal, unsigned soundId, const cs::model::Cell &pos) {
      if (soundId == 0u) return;
      if (!firstSound3d) sounds3dJson << ",\n";
      firstSound3d = false;
      sounds3dJson << "    {\"tick\":" << tickVal
                   << ",\"soundId\":" << soundId
                   << ",\"cell\":[" << pos.x << "," << pos.y << "," << pos.z << "]}";
    };
    auto emitSound = [&](unsigned tickVal, const char *kindStr, int idVal) {
      if (!firstSoundLog) soundsJson << ",\n";
      firstSoundLog = false;
      soundsJson << "    {\"tick\":" << tickVal
                 << ",\"kind\":\"" << kindStr << "\""
                 << ",\"id\":" << idVal << "}";
    };
    std::vector<int> emittedEffectCuesThisTick;
    for (const auto &cue : enc::drainSimulationCues(afterC)) {
      if (!firstAudioCue) audioCuesJson << ",\n";
      firstAudioCue = false;
      audioCuesJson << "    {\"tick\":" << afterC.native.tick
                    << ",\"kind\":" << unsigned(cue.kind)
                    << ",\"spellOrCueId\":" << cue.spellOrCueId
                    << ",\"actorSlot\":" << cue.actorSlot
                    << ",\"auxArg\":" << cue.auxArg
                    << ",\"cell\":[" << cue.position.x << "," << cue.position.y << "," << cue.position.z << "]}";
      if (cue.kind == enc::SimulationCueKind::cast && cue.spellOrCueId > 0u) {
        if (!firstSpellSound) spellSoundsJson << ",\n";
        firstSpellSound = false;
        spellSoundsJson << "    {\"tick\":" << afterC.native.tick
                        << ",\"spellId\":" << cue.spellOrCueId
                        << ",\"cell\":[" << cue.position.x << "," << cue.position.y << "," << cue.position.z << "]}";
        emitSound3dP2(afterC.native.tick, pe32CastSoundIdP2(cue.spellOrCueId), cue.position);
      } else if (cue.kind == enc::SimulationCueKind::effectCue && cue.spellOrCueId > 0u) {
        emitSound3dP2(afterC.native.tick, cue.spellOrCueId, cue.position);
      } else if (cue.kind == enc::SimulationCueKind::artifactAudio &&
                 cue.auxArg == 0u && cue.spellOrCueId > 0u) {
        emitSound3dP2(afterC.native.tick, cue.spellOrCueId, cue.position);
      } else if (cue.kind == enc::SimulationCueKind::actionAudio) {
        if (cue.auxArg == 0u && cue.spellOrCueId > 0u) {
          emitSound3dP2(afterC.native.tick, cue.spellOrCueId, cue.position);
        } else {
          const int actorOwner =
              cue.actorSlot < afterC.world.creatures.size()
                  ? afterC.world.creatures[cue.actorSlot].ai.owner
                  : 0;
          const std::uint8_t wizVoice = game::pe32DefaultWizardVoiceStage(
              cue.spellOrCueId, actorOwner, afterC.world.localOwner);
          if (cue.auxArg == 1u) {
            const auto taunts = game::pe32SpeciesTauntSoundIds(cue.spellOrCueId);
            for (std::uint8_t k = 0u; k < taunts.count; ++k)
              emitSound3dP2(afterC.native.tick, unsigned(taunts.ids[k]), cue.position);
          } else if (cue.auxArg == 2u) {
            if (const auto sid = game::pe32SpeciesMeleeStrikeSoundId(cue.spellOrCueId, wizVoice))
              emitSound3dP2(afterC.native.tick, unsigned(*sid), cue.position);
          } else if (cue.auxArg == 3u) {
            if (const auto sid = game::pe32SpeciesFlinchSoundId(cue.spellOrCueId, wizVoice))
              emitSound3dP2(afterC.native.tick, unsigned(*sid), cue.position);
          } else if (cue.auxArg == 5u) {
            if (const auto sid = game::pe32SpeciesDeathSoundId(cue.spellOrCueId, wizVoice))
              emitSound3dP2(afterC.native.tick, unsigned(*sid), cue.position);
          }
        }
      }
      if (cue.kind == enc::SimulationCueKind::cast) {
        emitSound(cue.tick, "spell_cast", int(cue.spellOrCueId));
      } else if (cue.kind == enc::SimulationCueKind::artifactAudio) {
        emitSound(cue.tick, "artifact_audio", int(cue.spellOrCueId));
      } else if (cue.kind == enc::SimulationCueKind::actionAudio && cue.auxArg == 0u) {
        emitSound(cue.tick, "action_audio", int(cue.spellOrCueId));
      } else if (cue.kind == enc::SimulationCueKind::effectCue) {
        emittedEffectCuesThisTick.push_back(int(cue.spellOrCueId));
        emitSound(cue.tick, "effect_cue", int(cue.spellOrCueId));
      }
    }
    for (const auto &act : stepRep.scenarioActions) {
      std::string sndStr;
      if (const auto *tp = std::get_if<game::ScenarioTrapAction>(&act.payload))
        sndStr = tp->sound;
      else if (const auto *dp = std::get_if<game::ScenarioDialogueAction>(&act.payload))
        sndStr = dp->sound;
      if (!sndStr.empty()) {
        try {
          const int sid = std::stoi(sndStr);
          if (std::find(emittedEffectCuesThisTick.begin(), emittedEffectCuesThisTick.end(), sid) ==
              emittedEffectCuesThisTick.end()) {
            emitSound(afterC.native.tick, "evt_sound", sid);
          }
        } catch (...) {
        }
      }
    }

    // Snapshot active spell / projectile / hazard effects on this tick.
    if (afterC.native.wizards) {
      const auto &fxList = afterC.native.wizards->effects;
      for (std::size_t ei = 0; ei < fxList.size(); ++ei) {
        const auto &fx = fxList[ei];
        if (!fx.active)
          continue;
        int ex = int(fx.placement.position[0]);
        int ey = int(fx.placement.position[1]);
        int ez = int(fx.placement.position[2]);
        int fxFineX = int(fx.placement.units[0]);
        int fxFineY = int(fx.placement.units[1]);
        int fxFineZ = int(fx.placement.units[2]);
        unsigned extKind = 0u;
        unsigned remTicks = 0u;
        if (fx.extended) {
          extKind = unsigned(fx.extended->kind);
          remTicks = fx.extended->remainingTicks;
          if (ex == 0 && ey == 0 && ez == 0) {
            ex = fx.extended->aim.x;
            ey = fx.extended->aim.y;
            ez = fx.extended->aim.z;
          }
        }
        unsigned reportedEffectType = fx.placement.type;
        if (reportedEffectType == 0u) {
          if (!fx.extended && fx.spell == 41u && fx.cure.type != 0u) {
            reportedEffectType = fx.cure.type; // ET 77 (0x4d) Cure swirl or ET 11 warmup
            if (fxFineX == 0 && fxFineY == 0 && fxFineZ == 0) {
              fxFineX = fx.cure.position.x;
              fxFineY = fx.cure.position.y;
              fxFineZ = fx.cure.position.z;
            }
            if (ex == 0 && ey == 0 && ez == 0) {
              ex = fxFineX >> 5;
              ey = fxFineY >> 5;
              ez = fxFineZ >> 4;
            }
          } else if (!fx.extended && fx.spell == 42u && fx.cure.type != 0u) {
            reportedEffectType = (fx.cure.type == 11u) ? 11u : 76u; // ET 11 warmup / ET 76 Blood Lust swirl
            if (fxFineX == 0 && fxFineY == 0 && fxFineZ == 0) {
              fxFineX = fx.cure.position.x;
              fxFineY = fx.cure.position.y;
              fxFineZ = fx.cure.position.z;
            }
            if (ex == 0 && ey == 0 && ez == 0) {
              ex = fxFineX >> 5;
              ey = fxFineY >> 5;
              ez = fxFineZ >> 4;
            }
          } else if (fx.extended && fx.spell == 58u &&
                     fx.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
                     (fx.extended->hopsRemaining != 64u || !fx.extended->trailCells.empty())) {
            reportedEffectType = 14u; // ET 14 (0x0e) active SPELL_58 ground Fire tile(s)
          } else if (fx.extended && fx.spell == 34u &&
                     fx.extended->kind == cs::NativeExtendedEffectKind::lightning) {
            reportedEffectType = fx.extended->resolved ? 36u : 35u; // ET 35 falling / ET 36 explode
          }
        }
        if (!firstEffectPos) effectPosJson << ",\n";
        firstEffectPos = false;
        effectPosJson << "    {\"tick\":" << afterC.native.tick
                      << ",\"slot\":" << ei
                      << ",\"effectType\":" << reportedEffectType
                      << ",\"spellId\":" << fx.spell
                      << ",\"extendedKind\":" << extKind
                      << ",\"remainingTicks\":" << remTicks
                      << ",\"cell\":[" << ex << "," << ey << "," << ez << "]"
                      << ",\"fine\":[" << fxFineX << "," << fxFineY << "," << fxFineZ << "]}";
        if (seenEffects.insert({unsigned(ei), fx.generation}).second) {
          if (!firstEffectLog) effectsJson << ",\n";
          firstEffectLog = false;
          const auto cell = fx.extended ? fx.extended->origin : cs::model::Cell{};
          effectsJson << "    {\"tick\":" << afterC.native.tick
                      << ",\"spellId\":" << fx.spell
                      << ",\"extendedKind\":" << extKind
                      << ",\"cell\":[" << cell.x << "," << cell.y << "," << cell.z << "]}";
        }
      }
    }
    // Snapshot active creature ranged projectiles (ET 5/3 arrows, bolts, darts, etc.)
    // stored in c.native.projectiles so effectPositions covers ballistic projectiles too.
    for (std::size_t pi = 0; pi < afterC.native.projectiles.size(); ++pi) {
      const auto &pr = afterC.native.projectiles[pi];
      if (!pr.active)
        continue;
      if (pr.spell == 98u && pr.placement.parameters[62] > 0u)
        continue; // Scythian Bow draw-phase pending release, not yet an in-flight arrow
      const unsigned reportedEffectType =
          (pr.placement.type != 0u) ? pr.placement.type : 5u;
      const int px = int(pr.placement.position[0]);
      const int py = int(pr.placement.position[1]);
      const int pz = int(pr.placement.position[2]);
      const int pFineX = int(pr.placement.units[0]);
      const int pFineY = int(pr.placement.units[1]);
      const int pFineZ = int(pr.placement.units[2]);
      if (!firstEffectPos) effectPosJson << ",\n";
      firstEffectPos = false;
      effectPosJson << "    {\"tick\":" << afterC.native.tick
                    << ",\"slot\":" << (10000u + unsigned(pi))
                    << ",\"effectType\":" << reportedEffectType
                    << ",\"spellId\":" << pr.spell
                    << ",\"extendedKind\":0"
                    << ",\"remainingTicks\":" << pr.remaining
                    << ",\"cell\":[" << px << "," << py << "," << pz << "]"
                    << ",\"fine\":[" << pFineX << "," << pFineY << "," << pFineZ << "]}";
    }
    // Emit direct 2D gameplay sound triggers (matching Chaos.exe PlaySound2D callers):
    //   1044 (0x00496741): Portal opened
    //   808  (0x004da059): Dialogue/SpeechBox opened
    //   802  (0x005099c5): Non-ManaSprite item added to local player's inventory
    auto emitSound2d = [&](unsigned tickVal, unsigned soundId, const char *sourceStr) {
      if (!firstSound2d) sounds2dJson << ",\n";
      firstSound2d = false;
      sounds2dJson << "    {\"tick\":" << tickVal
                   << ",\"soundId\":" << soundId
                   << ",\"source\":\"" << sourceStr << "\"}";
    };
    for (std::uint32_t pid : stepRep.newlyOpenedPortals) {
      emitSound2d(afterC.native.tick, 1044u, "portal_open");
      if (!firstEffectLog) effectsJson << ",\n";
      firstEffectLog = false;
      effectsJson << "    {\"tick\":" << afterC.native.tick
                  << ",\"effectType\":62,\"spellId\":0,\"portalEventId\":" << pid << "}";
    }
    const bool dialogueFiredThisTick =
        (mission.dialogueHistory().size() > prevDialogueCount);
    if (dialogueFiredThisTick) {
      for (std::size_t di = prevDialogueCount; di < mission.dialogueHistory().size(); ++di) {
        emitSound2d(afterC.native.tick, 808u, "dialogue_open");
      }
      prevDialogueCount = mission.dialogueHistory().size();
    }
    // Track creature body animation sequence transitions (fieldOff 0xb0 = 176).
    recordBodyAnimTransitions(afterC, afterC.native.tick);
    // Track player inventory items & per-slot deltas on Cornelius (slot 0).
    // Exact Chaos.exe / oracle_observer.c (line 2574): scan slot 0's 42-slot
    // inventory whenever slot 0 is active (regardless of health), so death-drop
    // clears emit matching inventory_clear records on the death tick.
    if (!afterC.world.creatures.empty() &&
        afterC.world.creatures[0].ai.active) {
      const auto &corn = afterC.world.creatures[0];
      const unsigned invCnt = corn.inventoryCount;
      for (std::size_t k = 0u; k < corn.inventory.size() && k < 42u; ++k) {
        const auto &inv = corn.inventory[k];
        const std::uint8_t avail = inv.available ? 1u : 0u;
        const std::int32_t oid = avail ? static_cast<std::int32_t>(inv.kind) : -1;
        const std::uint32_t chg = avail ? inv.count : 0u;
        if (avail && chg > 0u)
          observedPlayerItems.insert(oid);
        if (avail && (oid != prevInvObj[k] || avail != prevInvAvail[k] || chg != prevInvCharges[k])) {
          if (!firstPlayerItem) playerItemsJson << ",\n";
          firstPlayerItem = false;
          playerItemsJson << "    {\"tick\":" << afterC.native.tick
                          << ",\"source\":\"inventory\""
                          << ",\"itemId\":" << oid
                          << ",\"chargesOrPoints\":1"
                          << ",\"slotOrIndex\":" << k
                          << ",\"invCount\":" << invCnt
                          << ",\"charges\":" << chg << "}";
        } else if (!avail && prevInvAvail[k]) {
          if (!firstPlayerItem) playerItemsJson << ",\n";
          firstPlayerItem = false;
          playerItemsJson << "    {\"tick\":" << afterC.native.tick
                          << ",\"source\":\"inventory_clear\""
                          << ",\"itemId\":-1"
                          << ",\"chargesOrPoints\":0"
                          << ",\"slotOrIndex\":" << k
                          << ",\"invCount\":" << invCnt
                          << ",\"charges\":0}";
        }
        prevInvObj[k] = oid;
        prevInvAvail[k] = avail;
        prevInvCharges[k] = chg;
      }
    }
    // Exact Chaos.exe 0x0050998d..0x005099c5: Creature::AddObjectToInventory emits
    // 2D sound 802 (0x322) whenever any local-owner creature receives a non-19 item.
    if (prevSndInvByCreature.size() < afterC.world.creatures.size())
      prevSndInvByCreature.resize(afterC.world.creatures.size());
    const int localOwnerSnd =
        (afterC.world.localOwner >= 0 && afterC.world.localOwner < 8)
            ? afterC.world.localOwner
            : 0;
    for (std::size_t ci = 0u; ci < afterC.world.creatures.size(); ++ci) {
      const auto &cr = afterC.world.creatures[ci];
      auto &tr = prevSndInvByCreature[ci];
      const bool isLocalOwned = cr.ai.active && cr.ai.owner == localOwnerSnd;
      for (std::size_t k = 0u; k < cr.inventory.size() && k < 42u; ++k) {
        const auto &inv = cr.inventory[k];
        const std::uint8_t avail = inv.available ? 1u : 0u;
        const std::int32_t oid = avail ? static_cast<std::int32_t>(inv.kind) : -1;
        const std::uint32_t chg = avail ? inv.count : 0u;
        if (isLocalOwned && avail && oid != 19 &&
            (!tr.avail[k] || oid != tr.obj[k] || chg > tr.charges[k])) {
          emitSound2d(afterC.native.tick, 802u, "inventory_add");
        }
        tr.obj[k] = oid;
        tr.avail[k] = avail;
        tr.charges[k] = chg;
      }
    }
    if (!victoryTick && mission.outcome() == enc::MissionOutcome::victory)
      victoryTick = afterC.native.tick;
    if (!defeatTick && mission.outcome() == enc::MissionOutcome::defeat)
      defeatTick = afterC.native.tick;

    // Record any EVT state / actionsExecuted transitions on this tick.
    const auto runnerSnap = mission.runner().snapshot();
    for (std::size_t ei = 0; ei < scriptEvts.size() && ei < runnerSnap.slots.size(); ++ei) {
      const auto &ev = scriptEvts[ei];
      if (!ev.valid)
        continue;
      const auto &sl = runnerSnap.slots[ei];
      const bool postPauseIsIdle =
          (ev.type == assets::ScenarioEventType::command &&
           ev.numberOfActions.value_or(1) < 0);
      int curState = 0;
      if (sl.completed)
        curState = 2;
      else if (sl.activeCommand || sl.activeDialogue ||
               sl.dialogueDismissRemaining > 0 ||
               sl.prePauseRemaining >= 0 ||
               (!postPauseIsIdle && sl.postPauseRemaining > 0))
        curState = 1;
      const std::uint32_t curActs = sl.actionsExecuted;
      const int prevSt = (prevEvtState[ei] < 0) ? 0 : prevEvtState[ei];
      if (prevEvtState[ei] < 0) {
        prevEvtState[ei] = curState;
        prevEvtActs[ei] = curActs;
        if (curState == 0 && curActs == 0u)
          continue;
      } else if (curState == prevEvtState[ei] &&
                 (curState == 1 ||
                  (curState == 0 && ev.numberOfActions.value_or(1) < 0) ||
                  curActs == prevEvtActs[ei])) {
        prevEvtActs[ei] = curActs;
        continue;
      } else {
        prevEvtState[ei] = curState;
        prevEvtActs[ei] = curActs;
      }
      if (!firstEvtTrans) evtTransJson << ",\n";
      firstEvtTrans = false;
      evtTransJson << "    {\"tick\":" << afterC.native.tick
                   << ",\"index\":" << ev.id
                   << ",\"eventType\":" << evtTypeEnumPe32(ev.type)
                   << ",\"state\":" << curState
                   << ",\"prevState\":" << prevSt
                   << ",\"actionsExecuted\":" << curActs
                   << ",\"prePause\":" << sl.prePauseRemaining
                   << ",\"postPause\":" << sl.postPauseRemaining
                   << "}";
    }

    // Track per-tick terrain cell mutations (kind + gameplay flags10 mask 0x41b4) matching
    // MnmOracle.dll ORACLE_REC_TERRAIN_DELTA & ORACLE_REC_TERRAIN_HASH.
    unsigned terrainMutatedThisTick = 0u;
    {
      const auto dims = afterC.world.dimensions;
      const std::size_t expectedCells =
          (dims.x > 0 && dims.y > 0 && dims.z > 0)
              ? std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z)
              : 0u;
      if (expectedCells > 0u && afterC.native.cells.size() == expectedCells) {
        if (!terrainBaselineInited) {
          prevTerrainCells.resize(expectedCells);
          for (std::size_t idx = 0u; idx < expectedCells; ++idx) {
            const auto &cell = afterC.native.cells[idx];
            prevTerrainCells[idx] =
                (std::uint32_t(cell.kind) & 0xffffu) |
                ((std::uint32_t(cell.flags) & kTerrainPackMask) << 16);
          }
          terrainBaselineInited = true;
        } else if (prevTerrainCells.size() == expectedCells) {
          std::size_t idx = 0u;
          for (int z = 0; z < dims.z; ++z) {
            for (int y = 0; y < dims.y; ++y) {
              for (int x = 0; x < dims.x; ++x, ++idx) {
                const auto &cell = afterC.native.cells[idx];
                const std::uint32_t cur =
                    (std::uint32_t(cell.kind) & 0xffffu) |
                    ((std::uint32_t(cell.flags) & kTerrainPackMask) << 16);
                const std::uint32_t prev = prevTerrainCells[idx];
                if (cur == prev)
                  continue;
                prevTerrainCells[idx] = cur;
                const std::uint32_t prevKind = prev & 0xffffu;
                const std::uint32_t curKind = cur & 0xffffu;
                const std::uint32_t prevFlags = prev >> 16;
                const std::uint32_t curFlags = cur >> 16;
                if (curKind != 0u &&
                    (prevFlags & kTrackedTerrainFlags) ==
                        (curFlags & kTrackedTerrainFlags)) {
                  if ((prevFlags & kAnimTileFlag) != 0u &&
                      (curFlags & kAnimTileFlag) != 0u) {
                    continue;
                  }
                  const auto &terrainDefs = mission.profile().native.terrain;
                  if (prevKind != 0u &&
                      prevKind < terrainDefs.size() &&
                      curKind < terrainDefs.size() &&
                      terrainDefs[prevKind].classification_94 == 16 &&
                      terrainDefs[curKind].classification_94 == 16) {
                    continue;
                  }
                }
                ++terrainMutatedThisTick;
                if (!firstTerrainDelta) terrainDeltasJson << ",\n";
                firstTerrainDelta = false;
                terrainDeltasJson << "    {\"tick\":" << afterC.native.tick
                                  << ",\"cell\":[" << x << "," << y << "," << z << "]"
                                  << ",\"prevKind\":" << prevKind
                                  << ",\"kind\":" << curKind
                                  << ",\"prevFlags\":" << (prevFlags & kTrackedTerrainFlags)
                                  << ",\"flags\":" << (curFlags & kTrackedTerrainFlags)
                                  << "}";
              }
            }
          }
        }
      }
    }

    // Track per-tick ground WorldObject / artifact init, spawn, despawn, and move deltas matching
    // MnmOracle.dll ORACLE_REC_WORLD_OBJ_DELTA.
    {
      const auto &wobjs = afterC.native.worldObjects;
      if (!worldObjBaselineInited) {
        prevWorldObjs.resize(wobjs.size());
        for (std::size_t si = 0u; si < wobjs.size(); ++si) {
          const auto &wo = wobjs[si];
          prevWorldObjs[si] = {wo.active, wo.objectType, wo.position.x,
                               wo.position.y, wo.position.z};
          if (!wo.active)
            continue;
          if (!firstWorldObjDelta) worldObjectDeltasJson << ",\n";
          firstWorldObjDelta = false;
          worldObjectDeltasJson << "    {\"tick\":" << afterC.native.tick
                                << ",\"slot\":" << si
                                << ",\"objectId\":" << wo.objectType
                                << ",\"event\":\"init\""
                                << ",\"cell\":[" << wo.position.x << ","
                                << wo.position.y << "," << wo.position.z << "]}";
        }
        worldObjBaselineInited = true;
      } else {
        const std::size_t maxSlots = std::max(prevWorldObjs.size(), wobjs.size());
        if (prevWorldObjs.size() < maxSlots)
          prevWorldObjs.resize(maxSlots);
        for (std::size_t si = 0u; si < maxSlots; ++si) {
          const auto prev = prevWorldObjs[si];
          const bool curActive = (si < wobjs.size()) && wobjs[si].active;
          const unsigned curObjId = curActive ? wobjs[si].objectType : 0u;
          const int cx = curActive ? wobjs[si].position.x : 0;
          const int cy = curActive ? wobjs[si].position.y : 0;
          const int cz = curActive ? wobjs[si].position.z : 0;
          if (!prev.active && !curActive)
            continue;
          auto emitObjDelta = [&](const char *evName, unsigned oid, int ox, int oy, int oz,
                                  bool hasPrevCell, int px, int py, int pz) {
            if (!firstWorldObjDelta) worldObjectDeltasJson << ",\n";
            firstWorldObjDelta = false;
            worldObjectDeltasJson << "    {\"tick\":" << afterC.native.tick
                                  << ",\"slot\":" << si
                                  << ",\"objectId\":" << oid
                                  << ",\"event\":\"" << evName << "\""
                                  << ",\"cell\":[" << ox << "," << oy << "," << oz << "]";
            if (hasPrevCell) {
              worldObjectDeltasJson << ",\"prevCell\":[" << px << "," << py << "," << pz << "]";
            }
            worldObjectDeltasJson << "}";
          };
          if (!prev.active && curActive) {
            emitObjDelta("spawn", curObjId, cx, cy, cz, false, 0, 0, 0);
          } else if (prev.active && !curActive) {
            emitObjDelta("despawn", prev.objectId, prev.x, prev.y, prev.z, false, 0, 0, 0);
          } else if (prev.objectId != curObjId) {
            emitObjDelta("despawn", prev.objectId, prev.x, prev.y, prev.z, false, 0, 0, 0);
            emitObjDelta("spawn", curObjId, cx, cy, cz, false, 0, 0, 0);
          } else if (prev.x != cx || prev.y != cy || prev.z != cz) {
            emitObjDelta("move", curObjId, cx, cy, cz, true, prev.x, prev.y, prev.z);
          }
          prevWorldObjs[si] = {curActive, curObjId, cx, cy, cz};
        }
      }
    }

    emitSimSnapshot(afterC);
    bool hadPreFowIllum = false;
    if (fowGrid) {
      hadPreFowIllum = enc::Pe32FowDriver::applyPreFowIlluminationStamps(
          *fowGrid, mission.illuminationStamps(), mission.illuminationStampPreFow(),
          consumedFowStamps, /*strictPe32ImmediateReveal=*/true);
    }
    if (savImportReport.has_value() || afterC.native.tick > 1u) {
      stepFowGridFor(afterC, /*detectSpawns=*/true,
                     /*suppressHermesFallback=*/hadPreFowIllum || dialogueFiredThisTick);
      fowGridSteppedOrLoaded = true;
    } else if (fowGrid) {
      (void)enc::Pe32FowDriver::applyPostFowIlluminationStamps(
          *fowGrid, mission.illuminationStamps(), mission.illuminationStampPreFow(),
          consumedFowStamps, /*strictPe32ImmediateReveal=*/true);
    }
    emitFowHash(afterC, /*stepAfter=*/false);
    emitTerrainHash(afterC, terrainMutatedThisTick);
    emitWizardAndCampaignState(afterC);
    emitDiplomacyAndDanger(afterC);
    if (stopOnOutcome && mission.outcome() != enc::MissionOutcome::inProgress) {
      if (++postOutcomeTicks >= 3u)
        break;
    }
  }

  std::ofstream outFile;
  std::ostream *os = &std::cout;
  if (!outPath.empty()) {
    if (outPath.has_parent_path())
      fs::create_directories(outPath.parent_path());
    outFile.open(outPath);
    if (!outFile)
      throw std::runtime_error("Cannot open output file: " + outPath.string());
    os = &outFile;
  }

  const char *outcomeStr = "inProgress";
  if (mission.outcome() == enc::MissionOutcome::victory)
    outcomeStr = "victory";
  else if (mission.outcome() == enc::MissionOutcome::defeat)
    outcomeStr = "defeat";

  *os << "{\n";
  *os << "  \"mode\": \"native_micro_diff\",\n";
  *os << "  \"realm\": \"" << jsonEscape(loaded.realm) << "\",\n";
  *os << "  \"regionId\": " << loaded.regionId << ",\n";
  *os << "  \"seed\": " << seed << ",\n";
  if (savImportReport) {
    *os << "  \"savPath\": \"" << jsonEscape(savPath.string()) << "\",\n";
    *os << "  \"savBaseTick\": " << baseTick << ",\n";
    *os << "  \"savImport\": {"
        << "\"restoredWizards\":" << savImportReport->restoredWizards
        << ",\"restoredCreatures\":" << savImportReport->restoredCreatures
        << ",\"skippedDeadCreatures\":" << savImportReport->skippedDeadCreatures
        << ",\"restoredWorldObjects\":" << savImportReport->restoredWorldObjects
        << ",\"restoredPortals\":" << savImportReport->restoredPortals
        << ",\"restoredOpenDoors\":" << savImportReport->restoredOpenDoors
        << ",\"restoredCompletedEvents\":" << savImportReport->restoredCompletedEvents
        << ",\"restoredCommands\":" << savImportReport->restoredCommands
        << "},\n";
  }
  *os << "  \"ticks\": " << mission.continuation().native.tick << ",\n";
  *os << "  \"outcome\": \"" << outcomeStr << "\",\n";
  *os << "  \"victory\": " << (mission.outcome() == enc::MissionOutcome::victory ? "true" : "false") << ",\n";
  *os << "  \"defeat\": " << (mission.outcome() == enc::MissionOutcome::defeat ? "true" : "false") << ",\n";
  if (victoryTick)
    *os << "  \"victoryTick\": " << *victoryTick << ",\n";
  else
    *os << "  \"victoryTick\": null,\n";
  if (defeatTick)
    *os << "  \"defeatTick\": " << *defeatTick << ",\n";
  else
    *os << "  \"defeatTick\": null,\n";
  *os << "  \"defeatReason\": \"" << jsonEscape(mission.defeatReason()) << "\",\n";
  *os << "  \"commandsInjected\": [\n" << cmdsJson.str() << "\n  ],\n";
  *os << "  \"evtTransitions\": [\n" << evtTransJson.str() << "\n  ],\n";
  *os << "  \"effectPositions\": [\n" << effectPosJson.str() << "\n  ],\n";
  *os << "  \"spellSounds\": [\n" << spellSoundsJson.str() << "\n  ],\n";
  *os << "  \"sounds3d\": [\n" << sounds3dJson.str() << "\n  ],\n";
  *os << "  \"sounds2d\": [\n" << sounds2dJson.str() << "\n  ],\n";
  *os << "  \"animSequences\": [\n" << animSeqJson.str() << "\n  ],\n";
  *os << "  \"fowHashes\": [\n" << fowHashesJson.str() << "\n  ],\n";
  *os << "  \"terrainHashes\": [\n" << terrainHashesJson.str() << "\n  ],\n";
  *os << "  \"wizardStates\": [\n" << wizardStatesJson.str() << "\n  ],\n";
  *os << "  \"campaignStates\": [\n" << campaignStatesJson.str() << "\n  ],\n";
  *os << "  \"diplomacyStates\": [\n" << diplomacyStatesJson.str() << "\n  ],\n";
  *os << "  \"dangerHashes\": [\n" << dangerHashesJson.str() << "\n  ],\n";
  *os << "  \"magicMistHashes\": [\n" << magicMistHashesJson.str() << "\n  ],\n";
  *os << "  \"popTimersHashes\": [\n" << popTimersHashesJson.str() << "\n  ],\n";
  *os << "  \"effectPoolHashes\": [\n" << effectPoolHashesJson.str() << "\n  ],\n";
  *os << "  \"doorTrapPortalStates\": [\n" << doorTrapPortalJson.str() << "\n  ],\n";
  *os << "  \"orderRouteHashes\": [\n" << orderRouteHashesJson.str() << "\n  ],\n";
  *os << "  \"ownerBrainHashes\": [\n" << ownerBrainHashesJson.str() << "\n  ],\n";
  *os << "  \"audioCues\": [\n" << audioCuesJson.str() << "\n  ],\n";
  *os << "  \"terrainDeltas\": [\n" << terrainDeltasJson.str() << "\n  ],\n";
  *os << "  \"worldObjectDeltas\": [\n" << worldObjectDeltasJson.str() << "\n  ],\n";
  *os << "  \"playerItems\": [\n" << playerItemsJson.str() << "\n  ],\n";
  *os << "  \"dialogues\": [\n";
  for (std::size_t i = 0; i < mission.dialogueHistory().size(); ++i) {
    const auto &d = mission.dialogueHistory()[i];
    if (i) *os << ",\n";
    *os << "    {\"tick\":" << d.tick
        << ",\"eventId\":" << d.eventId
        << ",\"speakerName\":\"" << jsonEscape(d.action.speakerName) << "\""
        << ",\"speech\":\"" << jsonEscape(d.action.speech) << "\"}";
  }
  *os << "\n  ],\n";
  *os << "  \"portals\": [\n";
  for (std::size_t i = 0; i < mission.portals().size(); ++i) {
    const auto &p = mission.portals()[i];
    if (i) *os << ",\n";
    *os << "    {\"eventId\":" << p.eventId
        << ",\"open\":" << (p.open ? "true" : "false")
        << ",\"openedTick\":" << p.openedTick
        << ",\"entryStarted\":" << (p.entryStarted ? "true" : "false")
        << ",\"exitCharacter\":\"" << jsonEscape(p.exitCharacter) << "\""
        << ",\"cell\":[" << p.arenaPosition.x << "," << p.arenaPosition.y << "," << p.arenaPosition.z << "]}";
  }
  *os << "\n  ],\n";
  *os << "  \"totalExperience\": " << mission.totalExperience() << ",\n";
  *os << "  \"gainedItems\": [";
  {
    bool first = true;
    for (std::int32_t item : mission.gainedItems()) {
      if (!first) *os << ",";
      first = false;
      *os << item;
    }
  }
  *os << "],\n";
  *os << "  \"awardedIngredients\": [";
  {
    bool first = true;
    for (std::uint32_t ing : mission.awardedIngredients()) {
      if (!first) *os << ",";
      first = false;
      *os << ing;
    }
  }
  *os << "],\n";
  *os << "  \"observedPlayerItems\": [";
  {
    bool first = true;
    for (std::int32_t item : observedPlayerItems) {
      if (!first) *os << ",";
      first = false;
      *os << item;
    }
  }
  *os << "],\n";
  *os << "  \"effects\": [\n" << effectsJson.str() << "\n  ],\n";
  *os << "  \"sounds\": [\n" << soundsJson.str() << "\n  ],\n";
  *os << "  \"terrainEditsExecuted\": " << mission.stats().terrainEditsExecuted << ",\n";
  *os << "  \"prngDraws\": [\n";
  for (std::size_t i = 0; i < allDraws.size(); ++i) {
    if (i) *os << ",\n";
    *os << "    {\"seq\":" << (i + 1)
        << ",\"tick\":" << allDraws[i].tick
        << ",\"stream\":\"" << allDraws[i].stream << "\""
        << ",\"value\":" << allDraws[i].value << "}";
  }
  *os << "\n  ],\n";
  *os << "  \"simSnapshots\": [\n" << ticksJson.str() << "\n  ]\n";
  *os << "}\n";
  return 0;
}

const char *missionOutcomeName(enc::MissionOutcome o) {
  switch (o) {
  case enc::MissionOutcome::inProgress: return "inProgress";
  case enc::MissionOutcome::victory: return "victory";
  case enc::MissionOutcome::defeat: return "defeat";
  }
  return "unknown";
}

struct SemanticSnapshot {
  unsigned tick = 0;
  bool playerActive = false;
  unsigned playerHp = 0;
  unsigned playerMaxHp = 0;
  unsigned playerManaFp8 = 0;
  unsigned playerMaxMana = 0;
  cs::model::Cell playerCell{};
  unsigned activeCreatures = 0;
  unsigned livingCreatures = 0;
  unsigned livingWizards = 0;
  std::array<unsigned, 8> livingByOwner{};
  unsigned openDoors = 0;
  unsigned closedDoors = 0;
  unsigned openPortals = 0;
  std::int64_t totalExperience = 0;
  std::size_t gainedItemsCount = 0;
  std::size_t awardedIngredientsCount = 0;
  std::size_t completedEvents = 0;
  enc::MissionOutcome outcome = enc::MissionOutcome::inProgress;
};

SemanticSnapshot captureSemanticSnapshot(const enc::CampaignMissionSession &mission) {
  SemanticSnapshot s;
  const auto &c = mission.continuation();
  s.tick = c.native.tick;
  if (!c.world.creatures.empty()) {
    const auto &p = c.world.creatures[0];
    s.playerActive = p.ai.active && p.ai.health > 0u;
    s.playerHp = p.ai.health;
    s.playerMaxHp = p.ai.maximumHealth;
    s.playerCell = p.ai.position;
  }
  if (c.native.wizards) {
    if (!c.native.wizards->admission.resource.empty())
      s.playerManaFp8 = c.native.wizards->admission.resource[0];
    if (!c.native.wizards->controllers.empty())
      s.playerMaxMana = c.native.wizards->controllers[0].maximumMana;
  }
  for (const auto &a : c.world.creatures) {
    if (!a.ai.active)
      continue;
    ++s.activeCreatures;
    if (a.ai.health > 0u) {
      ++s.livingCreatures;
      const unsigned sp = a.ai.type;
      if (sp == 0u || sp == 24u || sp == 25u || sp == 26u)
        ++s.livingWizards;
      if (a.ai.owner >= 0 && a.ai.owner < 8)
        ++s.livingByOwner[std::size_t(a.ai.owner)];
    }
  }
  for (const auto &d : mission.doors().doors()) {
    if (d.state == game::DoorState::open || d.state == game::DoorState::opening ||
        d.state == game::DoorState::destroyed)
      ++s.openDoors;
    else
      ++s.closedDoors;
  }
  for (const auto &p : mission.portals()) {
    if (p.open)
      ++s.openPortals;
  }
  s.totalExperience = mission.totalExperience();
  s.gainedItemsCount = mission.gainedItems().size();
  s.awardedIngredientsCount = mission.awardedIngredients().size();
  s.completedEvents = mission.runner().completedEventCount();
  s.outcome = mission.outcome();
  return s;
}

void writeSemanticSnapshotJson(std::ostream &os, const SemanticSnapshot &s) {
  os << "{"
     << "\"tick\":" << s.tick
     << ",\"playerActive\":" << (s.playerActive ? "true" : "false")
     << ",\"playerHp\":" << s.playerHp
     << ",\"playerMaxHp\":" << s.playerMaxHp
     << ",\"playerManaFp8\":" << s.playerManaFp8
     << ",\"playerMaxMana\":" << s.playerMaxMana
     << ",\"playerCell\":[" << s.playerCell.x << "," << s.playerCell.y << "," << s.playerCell.z << "]"
     << ",\"activeCreatures\":" << s.activeCreatures
     << ",\"livingCreatures\":" << s.livingCreatures
     << ",\"livingWizards\":" << s.livingWizards
     << ",\"livingByOwner\":[";
  for (std::size_t k = 0; k < 8; ++k) {
    if (k) os << ",";
    os << s.livingByOwner[k];
  }
  os << "]"
     << ",\"openDoors\":" << s.openDoors
     << ",\"closedDoors\":" << s.closedDoors
     << ",\"openPortals\":" << s.openPortals
     << ",\"totalExperience\":" << s.totalExperience
     << ",\"gainedItemsCount\":" << s.gainedItemsCount
     << ",\"awardedIngredientsCount\":" << s.awardedIngredientsCount
     << ",\"completedEvents\":" << s.completedEvents
     << ",\"outcome\":\"" << missionOutcomeName(s.outcome) << "\""
     << "}";
}

int runSavReplay(const fs::path &install,
                 const fs::path &savPath,
                 const std::optional<std::string> &explicitRealm,
                 const std::optional<std::int32_t> &explicitRegionId,
                 const std::optional<std::int32_t> &explicitDifficulty,
                 const std::optional<unsigned> &explicitSeed,
                 unsigned ticks,
                 unsigned commandDelayTicks,
                 const std::optional<std::string> &scriptOverride,
                 const fs::path &commandsPath,
                 const fs::path &outPath) {
  std::vector<ScriptCmd> cmds;
  if (!commandsPath.empty())
    cmds = loadCommandFile(commandsPath);

  const auto rawSav = readWholeFile(savPath);
  game::Bytes plainSav;
  auto packedNoCd = assets::decodePackedContainer(
      rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::noCdSave);
  if (std::holds_alternative<assets::PackedContainer>(packedNoCd)) {
    plainSav = std::move(std::get<assets::PackedContainer>(packedNoCd).decoded);
  } else {
    auto packedCfg = assets::decodePackedContainer(
        rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::cfgBytes);
    if (std::holds_alternative<assets::PackedContainer>(packedCfg)) {
      plainSav = std::move(std::get<assets::PackedContainer>(packedCfg).decoded);
    } else {
      plainSav = rawSav;
    }
  }

  auto savedGameRes = assets::decodeSavedGame(plainSav);
  if (const auto *err = std::get_if<assets::PersistenceError>(&savedGameRes))
    throw std::runtime_error("decodeSavedGame failed: " + err->detail);
  const auto &savedGame = std::get<assets::SavedGame>(savedGameRes);

  assets::SavedCampaignOptions campOpts;
  campOpts.requireSpellboxConsistency = false;
  auto campRes = assets::decodeSavedCampaign(savedGame, campOpts);
  if (const auto *err = std::get_if<assets::PersistenceError>(&campRes))
    throw std::runtime_error("decodeSavedCampaign failed: " + err->detail);
  const auto &savedCampaign = std::get<assets::SavedCampaignProgress>(campRes);

  auto worldRes = assets::decodeSavedWorld(savedGame);
  if (const auto *err = std::get_if<assets::PersistenceError>(&worldRes))
    throw std::runtime_error("decodeSavedWorld failed: " + err->detail);
  const auto &savedWorld = std::get<assets::SavedWorld>(worldRes);

  unsigned savLivingCount = 0u;
  unsigned savWizardCount = 0u;
  for (const auto &sc : savedWorld.creatures) {
    if (sc.health > 0) {
      ++savLivingCount;
      if (sc.speciesId == 0u || sc.speciesId == 24u || sc.speciesId == 25u || sc.speciesId == 26u)
        ++savWizardCount;
    }
  }

  enc::InstalledMissionLoadOptions opts;
  opts.realm = explicitRealm ? *explicitRealm
                             : (!savedCampaign.realmName.empty() ? savedCampaign.realmName : "Celtic");
  if (explicitRegionId) {
    opts.regionId = *explicitRegionId;
  } else if (savedCampaign.activeBattleRegionId && *savedCampaign.activeBattleRegionId >= 1u &&
             *savedCampaign.activeBattleRegionId <= 16u) {
    opts.regionId = static_cast<std::int32_t>(*savedCampaign.activeBattleRegionId);
  } else {
    opts.regionId = 1;
  }
  opts.difficulty = explicitDifficulty
                        ? *explicitDifficulty
                        : static_cast<std::int32_t>(std::clamp(savedCampaign.difficulty, 0u, 3u));
  const unsigned prngSeed = explicitSeed
                                ? *explicitSeed
                                : savedCampaign.activeBattlePrngSeed.value_or(17u);
  opts.seed = prngSeed ? prngSeed : 17u;
  opts.regionSeed = opts.seed;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = std::clamp(std::max({96u, savLivingCount + 8u}), 24u, 125u);

  if (savedCampaign.playerWizard.maxMana > 0) {
    opts.startingMana =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxMana, 1, 1000));
  }
  opts.talismans = {
      std::clamp(savedCampaign.playerWizard.talismanCounts[0], 1u, 7u),
      std::clamp(savedCampaign.playerWizard.talismanCounts[1], 1u, 7u),
      std::clamp(savedCampaign.playerWizard.talismanCounts[2], 1u, 7u),
  };
  for (std::uint32_t ing : savedCampaign.playerWizard.ingredients) {
    if (ing < 21u)
      opts.grantIngredients.push_back(ing);
  }
  for (std::uint32_t sp : savedCampaign.playerWizard.unlockedSpells) {
    if (sp > 23u && sp <= 103u)
      opts.extraSpells.push_back(sp);
  }
  if (savedCampaign.spellbox.populated) {
    std::array<int, 63> slots{};
    slots.fill(-1);
    for (const auto &a : savedCampaign.spellbox.assignments) {
      if (a.alignment < 3u && a.slot < 21u && a.ingredientId < 21u)
        slots[a.alignment * 21u + a.slot] = static_cast<int>(a.ingredientId);
    }
    opts.playerTalismanAssignments = slots;
  }
  if (savedCampaign.playerWizard.controlLimit > 0) {
    opts.playerControlLimit =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.controlLimit, 1, 40));
  }
  if (savedCampaign.playerWizard.maxHealth > 0) {
    opts.playerMaxHealth =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxHealth, 1, 800));
  }
  if (scriptOverride)
    opts.scriptOverrideText = *scriptOverride;

  auto loaded = enc::loadInstalledCampaignMission(install, opts);
  if (loaded.profile.initial.native.wizards) {
    for (const auto &cmd : cmds) {
      if (cmd.kind == "cast" && !cmd.args.empty()) {
        const unsigned spellId = unsigned(cmd.args[0]);
        const int srcSlot = cmd.args.size() >= 2 ? cmd.args[1] : 0;
        for (std::size_t ci = 0;
             ci < loaded.profile.initial.native.wizards->controllers.size(); ++ci) {
          if (srcSlot == 0 && ci != 0u)
            continue;
          auto &ctrl = loaded.profile.initial.native.wizards->controllers[ci];
          if (spellId < ctrl.learned.size())
            ctrl.learned[spellId] = true;
        }
      }
    }
  }
  auto mission = loaded.start(opts.seed);
  auto importReport = mission.applyOriginalSavedWorld(savedWorld, savedCampaign);
  importReport.realm = loaded.realm;
  importReport.regionId = loaded.regionId;

  auto captureHostilePairs = [](const enc::CampaignMissionSession &m) {
    std::vector<std::string> out;
    const auto &dip = m.runner().diplomacy();
    const auto &names = dip.armyNames();
    for (std::size_t i = 0; i < names.size(); ++i) {
      for (std::size_t j = i + 1; j < names.size(); ++j) {
        if (dip.areHostile(names[i], names[j]))
          out.push_back(names[i] + ":" + names[j]);
      }
    }
    return out;
  };
  const auto startHostilePairs = captureHostilePairs(mission);
  const auto startSnap = captureSemanticSnapshot(mission);
  const auto startItems = mission.gainedItems();
  const auto startIngredients = mission.awardedIngredients();
  const std::size_t startDoorEvents = mission.doorEventHistory().size();

  struct LivingRecord {
    unsigned species = 0;
    int owner = 0;
    bool isWizard = false;
  };
  std::map<unsigned, LivingRecord> prevLiving;
  auto scanLiving = [&](const cs::Continuation &c) {
    std::map<unsigned, LivingRecord> m;
    for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
      const auto &a = c.world.creatures[s];
      if (a.ai.active && a.ai.health > 0u) {
        const unsigned sp = a.ai.type;
        m[s] = {sp, a.ai.owner, (sp == 0u || sp == 24u || sp == 25u || sp == 26u)};
      }
    }
    return m;
  };
  prevLiving = scanLiving(mission.continuation());

  struct DeathRecord {
    unsigned tick = 0;
    unsigned slot = 0;
    unsigned species = 0;
    int owner = 0;
    bool isWizard = false;
  };
  std::vector<DeathRecord> deaths;

  std::ostringstream cmdsJson;
  std::ostringstream evtTransJson;
  std::ostringstream ticksJson;
  bool firstCmdLog = true;
  bool firstEvtTrans = true;
  bool firstTickSnap = true;
  const auto &scriptEvts = mission.runner().script().events;
  std::vector<int> prevEvtState(scriptEvts.size(), 0);
  std::vector<std::uint32_t> prevEvtActs(scriptEvts.size(), 0u);
  {
    // Seed baseline EVT state from restored .sav so evtTransitions only records
    // events that actually transition during the replay window (1..ticks).
    const auto initRunnerSnap = mission.runner().snapshot();
    for (std::size_t ei = 0; ei < scriptEvts.size() && ei < initRunnerSnap.slots.size(); ++ei) {
      const auto &ev = scriptEvts[ei];
      const auto &sl = initRunnerSnap.slots[ei];
      const bool postPauseIsIdle =
          (ev.type == assets::ScenarioEventType::command &&
           ev.numberOfActions.value_or(1) < 0);
      prevEvtState[ei] = sl.completed
                             ? 2
                             : ((sl.activeCommand || sl.activeDialogue ||
                                 sl.dialogueDismissRemaining > 0 ||
                                 sl.prePauseRemaining >= 0 ||
                                 (!postPauseIsIdle && sl.postPauseRemaining > 0))
                                    ? 1
                                    : 0);
      prevEvtActs[ei] = sl.actionsExecuted;
    }
  }
  // Exact PE32 creature pool slot tracking for --sav replay: seeded from
  // c.native.pe32PhaseSlots at baseTick, and assigning the lowest free PE32
  // slot index (0, 1, 2, ...) to each newly summoned/deployed creature so
  // commands targeting summoned slots (e.g. Celtic R6 slot 25, Celtic R8 slot 34)
  // align 1:1 with Chaos.exe even when Native has scattered dormant wizard holes.
  std::map<unsigned, unsigned> livePe32ToNative;
  std::map<unsigned, unsigned> liveNativeToPe32;
  auto syncLivePe32Slots = [&](const cs::Continuation &c, bool useInitialPhaseSlots) {
    (void)useInitialPhaseSlots;
    if (savPath.empty())
      return;
    for (auto it = liveNativeToPe32.begin(); it != liveNativeToPe32.end(); ) {
      const unsigned ns = it->first;
      if (ns >= c.world.creatures.size() || !c.world.creatures[ns].ai.active) {
        livePe32ToNative.erase(it->second);
        it = liveNativeToPe32.erase(it);
      } else {
        ++it;
      }
    }
    for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
      if (!c.world.creatures[s].ai.active)
        continue;
      if (liveNativeToPe32.find(s) != liveNativeToPe32.end())
        continue;
      unsigned pe32Id = 0u;
      if (s < c.native.pe32PhaseSlots.size() &&
          c.native.pe32PhaseSlots[s] != UINT32_MAX &&
          livePe32ToNative.find(c.native.pe32PhaseSlots[s]) == livePe32ToNative.end()) {
        pe32Id = c.native.pe32PhaseSlots[s];
      } else {
        while (livePe32ToNative.find(pe32Id) != livePe32ToNative.end())
          ++pe32Id;
      }
      liveNativeToPe32[s] = pe32Id;
      livePe32ToNative[pe32Id] = s;
    }
  };
  syncLivePe32Slots(mission.continuation(), true);

  auto appendSimSnap = [&](unsigned snapTick) {
    const auto &c = mission.continuation();
    if (!firstTickSnap) ticksJson << ",\n";
    firstTickSnap = false;
    ticksJson << "    {\"tick\":" << snapTick << ",\"creatures\":[";
    bool firstCr = true;
    for (unsigned slot = 0u; slot < c.world.creatures.size(); ++slot) {
      if (!c.world.creatures[slot].ai.active)
        continue;
      if (!firstCr) ticksJson << ",";
      firstCr = false;
      writeCreatureSnapshotJson(ticksJson, mission, c, mission.profile(), slot);
    }
    ticksJson << "]}";
  };
  appendSimSnap(0u);

  unsigned ticksCompleted = 0u;
  bool softLocked = false;
  std::string stepError;
  std::optional<unsigned> cachedDormantPrefix;

  for (unsigned t = 1u; t <= ticks; ++t) {
    if (mission.pausedForDialogue()) {
      if (auto dlg = mission.pendingDialogue()) {
        if (!dlg->action.tutorialCommand.empty()) {
          mission.recordTutorialCommand(dlg->action.tutorialCommand);
          (void)mission.dispatchInterfaceCommand(dlg->action.tutorialCommand);
        }
        if (mission.pausedForDialogue())
          mission.acknowledgeDialogue(dlg->eventId);
      }
    }

    syncLivePe32Slots(mission.continuation(), false);

    auto resolveActiveSlotIn = [&](const cs::Continuation &c, int requestedSlot)
        -> std::optional<unsigned> {
      if (requestedSlot < 0)
        return std::nullopt;
      const unsigned u = unsigned(requestedSlot);
      if (!savPath.empty()) {
        if (const auto it = livePe32ToNative.find(u); it != livePe32ToNative.end()) {
          const unsigned s = it->second;
          if (s < c.world.creatures.size() && c.world.creatures[s].ai.active &&
              s < c.generations.size() && c.generations[s] != 0u) {
            return s;
          }
        }
        return std::nullopt;
      }
      // When restored from a retail .sav, match exact PE32 creature pool ID first
      // via c.native.pe32PhaseSlots so multi-wizard regions align 1:1 with Wine.
      if (!c.native.pe32PhaseSlots.empty()) {
        for (unsigned s = 0u; s < c.world.creatures.size() && s < c.native.pe32PhaseSlots.size(); ++s) {
          if (c.native.pe32PhaseSlots[s] == u) {
            if (c.world.creatures[s].ai.active &&
                s < c.generations.size() && c.generations[s] != 0u) {
              return s;
            }
            return std::nullopt;
          }
        }
      }
      unsigned dormantPrefix = 0u;
      if (u > 0u) {
        if (cachedDormantPrefix.has_value()) {
          dormantPrefix = *cachedDormantPrefix;
        } else {
          // When wizards occupy reserved controller slots (0..controllers.size()-1)
          // with scattered dormant wizard holes (e.g. Celtic R8 active wizards at
          // slots 0, 2, 3 and dormant holes at 1, 4, 5), count every dormant wizard
          // slot before firstCreatureSlot so newly summoned creature slots align 1:1
          // with Chaos.exe's contiguous creature pool.
          const unsigned wizardEnd =
              (c.native.wizards && !c.native.wizards->controllers.empty())
                  ? std::min<unsigned>(unsigned(c.native.wizards->controllers.size()),
                                       unsigned(c.world.creatures.size()))
                  : unsigned(c.world.creatures.size());
          for (unsigned s = 1u; s < wizardEnd; ++s) {
            const auto &r = c.world.creatures[s].ai;
            if (!r.active && r.health == 0 && !r.corpseA && !r.corpseB &&
                !r.history && !r.recent) {
              ++dormantPrefix;
            } else if (!c.native.wizards || c.native.wizards->controllers.empty()) {
              break;
            }
          }
          cachedDormantPrefix = dormantPrefix;
        }
      }
      const unsigned mapped = u + dormantPrefix;
      if (mapped < c.world.creatures.size() && c.world.creatures[mapped].ai.active &&
          mapped < c.generations.size() && c.generations[mapped] != 0u) {
        return mapped;
      }
      if (cachedDormantPrefix.has_value()) {
        return std::nullopt;
      }
      if (u < c.world.creatures.size() && c.world.creatures[u].ai.active &&
          u < c.generations.size() && c.generations[u] != 0u) {
        return u;
      }
      std::vector<unsigned> activeSlots;
      for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
        if (c.world.creatures[s].ai.active && s < c.generations.size() && c.generations[s] != 0u)
          activeSlots.push_back(s);
      }
      if (u < activeSlots.size())
        return activeSlots[u];
      return std::nullopt;
    };

    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      const auto &cmd = cmds[ci];
      const unsigned effectiveTick =
          (cmd.kind == "reseed" || cmd.kind == "save") ? cmd.tick : (cmd.tick + commandDelayTicks);
      if (effectiveTick != t)
        continue;
      bool accepted = false;
      std::string errMsg;
      const auto &c = mission.continuation();
      auto makeHandle = [&](int slot) -> std::optional<game::Handle> {
        auto resolved = resolveActiveSlotIn(c, slot);
        if (!resolved)
          return std::nullopt;
        return game::Handle{*resolved, c.generations[*resolved]};
      };

      try {
        if (cmd.kind == "save") {
          accepted = true;
        } else if (cmd.kind == "reseed" && cmd.args.size() >= 1) {
          mission.reseedSimulationRandom(std::uint32_t(cmd.args[0]));
          accepted = true;
        } else if (cmd.kind == "move" && cmd.args.size() >= 4) {
          if (auto h = makeHandle(cmd.args[0])) {
            game::CreatureIntent intent;
            intent.actor = *h;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = {cmd.args[1], cmd.args[2], cmd.args[3]};
            mission.command(intent);
            accepted = true;
          }
        } else if (cmd.kind == "stop" && cmd.args.size() >= 1) {
          if (auto h = makeHandle(cmd.args[0]))
            accepted = mission.stopPlayerGroup({*h});
        } else if (cmd.kind == "attack" && cmd.args.size() >= 2) {
          auto ah = makeHandle(cmd.args[0]);
          auto th = makeHandle(cmd.args[1]);
          if (ah && th) {
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::attack;
            intent.target = *th;
            mission.command(intent);
            accepted = true;
          }
        } else if (cmd.kind == "cast" && cmd.args.size() >= 9) {
          if (auto ah = makeHandle(cmd.args[1])) {
            const auto &caster = c.world.creatures[ah->slot];
            const auto cPos = caster.ai.position;
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = unsigned(cmd.args[0]);
            if (cmd.args[2] == -2) {
              // Dynamically target nearest living hostile non-Hermes creature
              int bestDist = INT32_MAX;
              std::optional<unsigned> bestSlot;
              for (unsigned sl = 0u; sl < c.world.creatures.size(); ++sl) {
                const auto &cand = c.world.creatures[sl];
                if (!cand.ai.active || cand.ai.health == 0u || cand.ai.type == 27u)
                  continue;
                if (cand.ai.owner == caster.ai.owner)
                  continue;
                if (caster.ai.owner >= 0 && caster.ai.owner < 8 &&
                    cand.ai.owner >= 0 && cand.ai.owner < 8 &&
                    c.world.relation[std::size_t(caster.ai.owner)][std::size_t(cand.ai.owner)] != 0)
                  continue;
                const int d = std::max(std::abs(cand.ai.position.x - cPos.x),
                                       std::abs(cand.ai.position.y - cPos.y));
                if (d < bestDist) {
                  bestDist = d;
                  bestSlot = sl;
                }
              }
              if (bestSlot && *bestSlot < c.generations.size() && c.generations[*bestSlot] != 0u) {
                const auto tp = c.world.creatures[*bestSlot].ai.position;
                intent.target = game::Handle{*bestSlot, c.generations[*bestSlot]};
                intent.position = {tp.x, tp.y, tp.z};
              } else {
                intent.position = {cPos.x + 2, cPos.y, cPos.z};
              }
            } else if (cmd.args[6] < 0) {
              if (cmd.args[2] >= 0) {
                if (auto th = makeHandle(cmd.args[2])) {
                  const auto tp = c.world.creatures[th->slot].ai.position;
                  intent.target = *th;
                  intent.position = {tp.x, tp.y, tp.z};
                }
              } else {
                // Relative offset from caster's live tile: (cPos.x + a7, cPos.y + a8, cPos.z)
                const auto dims = c.world.dimensions;
                const int rx = std::clamp(cPos.x + cmd.args[7], 1, std::max(1, dims.x - 2));
                const int ry = std::clamp(cPos.y + cmd.args[8], 1, std::max(1, dims.y - 2));
                intent.position = {rx, ry, cPos.z};
              }
            } else {
              intent.position = {cmd.args[6], cmd.args[7], cmd.args[8]};
              if (cmd.args[2] >= 0) {
                intent.target = makeHandle(cmd.args[2]);
                if (!intent.target && cmd.args[2] > 0 && cachedDormantPrefix.has_value()) {
                  const unsigned deadIdx = *cachedDormantPrefix + unsigned(cmd.args[2]);
                  if (deadIdx < c.world.creatures.size()) {
                    const auto &dp = c.world.creatures[deadIdx].ai.position;
                    if (dp.x > 0 || dp.y > 0 || dp.z > 0)
                      intent.position = {dp.x, dp.y, dp.z};
                  }
                }
              }
            }
            mission.command(intent);
            accepted = true;
          }
        } else if (cmd.kind == "use_item" && cmd.args.size() >= 2) {
          if (auto ah = makeHandle(cmd.args[0])) {
            accepted = mission.activateInventoryArtifact(
                ah->slot, unsigned(std::max(0, cmd.args[1])));
          }
        } else if (cmd.kind == "give_item" && cmd.args.size() >= 2) {
          if (auto ah = makeHandle(cmd.args[0])) {
            accepted = mission.giveInventoryItem(
                ah->slot, unsigned(std::max(0, cmd.args[1])), /*notifyUi=*/true);
          }
        } else if (cmd.kind == "move_area" && !cmd.textArg.empty()) {
          const auto boxes = loaded.areas.findAreas(cmd.textArg);
          if (!boxes.empty()) {
            const auto dims = c.world.dimensions;
            const auto center = boxes.front().center(dims.x, dims.y);
            if (auto h = makeHandle(0)) {
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = center;
              mission.command(intent);
              accepted = true;
            }
          }
        } else if (cmd.kind == "pickup_nearest") {
          const int wantType = cmd.args.empty() ? -1 : cmd.args[0];
          const auto wizPos = c.world.creatures[0].ai.position;
          int bestDist = INT32_MAX;
          std::optional<cs::model::Cell> targetCell;
          for (const auto &wo : c.native.worldObjects) {
            if (!wo.active) continue;
            if (wantType >= 0 && int(wo.objectType) != wantType) continue;
            const int d = std::max(std::abs(wo.position.x - wizPos.x),
                                   std::abs(wo.position.y - wizPos.y));
            if (d < bestDist) {
              bestDist = d;
              targetCell = wo.position;
            }
          }
          if (targetCell) {
            if (auto h = makeHandle(0)) {
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {targetCell->x, targetCell->y, targetCell->z};
              mission.command(intent);
              accepted = true;
            }
          }
        } else if (cmd.kind == "interact_door") {
          const auto wizPos = c.world.creatures[0].ai.position;
          std::optional<std::uint32_t> doorId;
          if (!cmd.args.empty()) {
            doorId = static_cast<std::uint32_t>(cmd.args[0]);
          } else if (const auto *d = mission.findDoorNear(wizPos, 3, 3)) {
            doorId = d->id;
          }
          if (doorId) {
            const auto ir = mission.interactDoor(*doorId, 0u);
            accepted = (ir == game::DoorInteractionResult::opened ||
                        ir == game::DoorInteractionResult::unlockedAndOpened ||
                        ir == game::DoorInteractionResult::closed);
          }
        } else if (cmd.kind == "enter_portal") {
          for (const auto &p : mission.portals()) {
            if (!p.open) continue;
            if (auto stand = mission.resolvePortalEntryStand(p)) {
              if (auto h = makeHandle(0)) {
                game::CreatureIntent intent;
                intent.actor = *h;
                intent.kind = game::CreatureOrderKind::move;
                intent.position = {stand->x, stand->y, stand->z};
                mission.command(intent);
                accepted = true;
                break;
              }
            }
          }
        }
      } catch (const std::exception &ex) {
        accepted = false;
        errMsg = ex.what();
      }

      if (!firstCmdLog) cmdsJson << ",\n";
      firstCmdLog = false;
      cmdsJson << "    {\"index\":" << ci << ",\"tick\":" << t
               << ",\"kind\":\"" << jsonEscape(cmd.kind) << "\""
               << ",\"accepted\":" << (accepted ? "true" : "false");
      if (!errMsg.empty())
        cmdsJson << ",\"error\":\"" << jsonEscape(errMsg) << "\"";
      cmdsJson << "}";
    }

    const unsigned tickBefore = mission.continuation().native.tick;
    try {
      mission.step();
    } catch (const std::exception &ex) {
      softLocked = true;
      stepError = ex.what();
      break;
    }
    const auto &afterC = mission.continuation();
    if (afterC.native.tick == tickBefore && mission.outcome() == enc::MissionOutcome::inProgress) {
      softLocked = true;
      stepError = "Simulation tick failed to advance at step " + std::to_string(t);
      break;
    }
    ticksCompleted = t;

    const auto curLiving = scanLiving(afterC);
    for (const auto &[slot, rec] : prevLiving) {
      if (curLiving.find(slot) == curLiving.end()) {
        deaths.push_back({t, slot, rec.species, rec.owner, rec.isWizard});
      }
    }
    prevLiving = curLiving;

    const auto runnerSnap = mission.runner().snapshot();
    for (std::size_t ei = 0; ei < scriptEvts.size() && ei < runnerSnap.slots.size(); ++ei) {
      const auto &ev = scriptEvts[ei];
      if (!ev.valid) continue;
      const auto &sl = runnerSnap.slots[ei];
      int curState = sl.completed
                         ? 2
                         : ((sl.activeCommand || sl.activeDialogue ||
                             sl.postPauseRemaining > 0 ||
                             sl.prePauseRemaining >= 0)
                                ? 1
                                : 0);
      const std::uint32_t curActs = sl.actionsExecuted;
      const int prevSt = (prevEvtState[ei] < 0) ? 0 : prevEvtState[ei];
      if (prevEvtState[ei] < 0) {
        prevEvtState[ei] = curState;
        prevEvtActs[ei] = curActs;
        if (curState == 0 && curActs == 0u) continue;
      } else if (curState == prevEvtState[ei] &&
                 (curState == 1 ||
                  (curState == 0 && ev.numberOfActions.value_or(1) < 0) ||
                  curActs == prevEvtActs[ei])) {
        prevEvtActs[ei] = curActs;
        continue;
      } else {
        prevEvtState[ei] = curState;
        prevEvtActs[ei] = curActs;
      }
      if (!firstEvtTrans) evtTransJson << ",\n";
      firstEvtTrans = false;
      evtTransJson << "    {\"tick\":" << t
                   << ",\"index\":" << ev.id
                   << ",\"eventType\":" << evtTypeEnumPe32(ev.type)
                   << ",\"eventTypeName\":\"" << jsonEscape(assets::scenarioEventTypeName(ev.type)) << "\""
                   << ",\"state\":" << curState
                   << ",\"prevState\":" << prevSt
                   << ",\"actionsExecuted\":" << curActs
                   << "}";
    }

    if (t == ticks || (t % 10u) == 0u)
      appendSimSnap(t);
    if (mission.outcome() != enc::MissionOutcome::inProgress)
      break;
  }

  const auto endSnap = captureSemanticSnapshot(mission);
  const auto endHostilePairs = captureHostilePairs(mission);
  std::vector<std::int32_t> newItems;
  for (std::int32_t id : mission.gainedItems()) {
    if (startItems.count(id) == 0u)
      newItems.push_back(id);
  }
  std::vector<std::uint32_t> newIngredients;
  for (std::uint32_t id : mission.awardedIngredients()) {
    if (startIngredients.count(id) == 0u)
      newIngredients.push_back(id);
  }

  std::ofstream outFile;
  std::ostream *os = &std::cout;
  if (!outPath.empty()) {
    if (outPath.has_parent_path())
      fs::create_directories(outPath.parent_path());
    outFile.open(outPath);
    if (!outFile)
      throw std::runtime_error("Cannot open output file: " + outPath.string());
    os = &outFile;
  }

  *os << "{\n";
  *os << "  \"mode\": \"native_sav_replay\",\n";
  *os << "  \"savPath\": \"" << jsonEscape(savPath.string()) << "\",\n";
  *os << "  \"realm\": \"" << jsonEscape(loaded.realm) << "\",\n";
  *os << "  \"regionId\": " << loaded.regionId << ",\n";
  *os << "  \"regionName\": \"" << jsonEscape(loaded.regionName) << "\",\n";
  *os << "  \"ticksRequested\": " << ticks << ",\n";
  *os << "  \"ticksCompleted\": " << ticksCompleted << ",\n";
  *os << "  \"savImport\": {"
      << "\"realm\":\"" << jsonEscape(importReport.realm) << "\""
      << ",\"regionId\":" << importReport.regionId
      << ",\"mapPath\":\"" << jsonEscape(importReport.mapPath) << "\""
      << ",\"prngSeed\":" << importReport.prngSeed
      << ",\"restoredWizards\":" << importReport.restoredWizards
      << ",\"restoredCreatures\":" << importReport.restoredCreatures
      << ",\"restoredCommands\":" << importReport.restoredCommands
      << ",\"restoredWorldObjects\":" << importReport.restoredWorldObjects
      << ",\"restoredPortals\":" << importReport.restoredPortals
      << ",\"restoredOpenDoors\":" << importReport.restoredOpenDoors
      << ",\"restoredUnlockedDoors\":" << importReport.restoredUnlockedDoors
      << ",\"restoredCompletedEvents\":" << importReport.restoredCompletedEvents
      << ",\"restoredActiveEvents\":" << importReport.restoredActiveEvents
      << ",\"restoredInventoryItems\":" << importReport.restoredInventoryItems
      << ",\"restoredDiplomacyPairs\":" << importReport.restoredDiplomacyPairs
      << ",\"skippedDeadCreatures\":" << importReport.skippedDeadCreatures
      << ",\"skippedUnplacedCreatures\":" << importReport.skippedUnplacedCreatures
      << ",\"restoredFlags\":" << importReport.restoredFlags
      << ",\"restoredCompletedRegions\":" << importReport.restoredCompletedRegions
      << ",\"playerHealth\":" << importReport.playerHealth
      << ",\"playerMaxHealth\":" << importReport.playerMaxHealth
      << ",\"playerManaFp8\":" << importReport.playerManaFp8
      << ",\"playerMaxMana\":" << importReport.playerMaxMana
      << ",\"savCreatureCount\":" << savedWorld.creatures.size()
      << ",\"savLivingCount\":" << savLivingCount
      << ",\"savWizardCount\":" << savWizardCount
      << "},\n";
  *os << "  \"startState\": ";
  writeSemanticSnapshotJson(*os, startSnap);
  *os << ",\n";
  *os << "  \"endState\": ";
  writeSemanticSnapshotJson(*os, endSnap);
  *os << ",\n";
  *os << "  \"deltas\": {"
      << "\"playerHpDelta\":" << (std::int64_t(endSnap.playerHp) - std::int64_t(startSnap.playerHp))
      << ",\"playerManaFp8Delta\":" << (std::int64_t(endSnap.playerManaFp8) - std::int64_t(startSnap.playerManaFp8))
      << ",\"experienceDelta\":" << (endSnap.totalExperience - startSnap.totalExperience)
      << ",\"livingDelta\":" << (std::int64_t(endSnap.livingCreatures) - std::int64_t(startSnap.livingCreatures))
      << ",\"doorsOpenedDelta\":" << (std::int64_t(endSnap.openDoors) - std::int64_t(startSnap.openDoors))
      << ",\"portalsOpenedDelta\":" << (std::int64_t(endSnap.openPortals) - std::int64_t(startSnap.openPortals))
      << ",\"deathsCount\":" << deaths.size()
      << ",\"doorEventsCount\":" << (mission.doorEventHistory().size() - startDoorEvents)
      << "},\n";
  *os << "  \"healthChecks\": {"
      << "\"softLocked\":" << (softLocked ? "true" : "false")
      << ",\"stepError\":\"" << jsonEscape(stepError) << "\""
      << ",\"outcome\":\"" << missionOutcomeName(mission.outcome()) << "\""
      << ",\"playerExitedPortal\":" << (mission.playerExitedViaPortal() ? "true" : "false")
      << ",\"defeatReason\":\"" << jsonEscape(mission.defeatReason()) << "\""
      << "},\n";
  *os << "  \"diplomacy\": {\"startHostile\":[";
  for (std::size_t i = 0; i < startHostilePairs.size(); ++i) {
    if (i) *os << ",";
    *os << "\"" << jsonEscape(startHostilePairs[i]) << "\"";
  }
  *os << "],\"endHostile\":[";
  for (std::size_t i = 0; i < endHostilePairs.size(); ++i) {
    if (i) *os << ",";
    *os << "\"" << jsonEscape(endHostilePairs[i]) << "\"";
  }
  *os << "]},\n";
  *os << "  \"deaths\": [\n";
  for (std::size_t i = 0; i < deaths.size(); ++i) {
    if (i) *os << ",\n";
    *os << "    {\"tick\":" << deaths[i].tick
        << ",\"slot\":" << deaths[i].slot
        << ",\"species\":" << deaths[i].species
        << ",\"owner\":" << deaths[i].owner
        << ",\"isWizard\":" << (deaths[i].isWizard ? "true" : "false") << "}";
  }
  *os << "\n  ],\n";
  *os << "  \"pickups\": {\"newItems\":[";
  for (std::size_t i = 0; i < newItems.size(); ++i) {
    if (i) *os << ",";
    *os << newItems[i];
  }
  *os << "],\"newIngredients\":[";
  for (std::size_t i = 0; i < newIngredients.size(); ++i) {
    if (i) *os << ",";
    *os << newIngredients[i];
  }
  *os << "]},\n";
  *os << "  \"doors\": [\n";
  for (std::size_t i = 0; i < mission.doors().doors().size(); ++i) {
    const auto &d = mission.doors().doors()[i];
    if (i) *os << ",\n";
    *os << "    {\"id\":" << d.id
        << ",\"state\":\"" << game::doorStateName(d.state) << "\"}";
  }
  *os << "\n  ],\n";
  *os << "  \"portals\": [\n";
  for (std::size_t i = 0; i < mission.portals().size(); ++i) {
    const auto &p = mission.portals()[i];
    if (i) *os << ",\n";
    *os << "    {\"eventId\":" << p.eventId
        << ",\"open\":" << (p.open ? "true" : "false")
        << ",\"cell\":[" << p.arenaPosition.x << "," << p.arenaPosition.y << "," << p.arenaPosition.z << "]}";
  }
  *os << "\n  ],\n";
  *os << "  \"dialogues\": [\n";
  for (std::size_t i = 0; i < mission.dialogueHistory().size(); ++i) {
    const auto &d = mission.dialogueHistory()[i];
    if (i) *os << ",\n";
    *os << "    {\"tick\":" << d.tick
        << ",\"eventId\":" << d.eventId
        << ",\"speakerName\":\"" << jsonEscape(d.action.speakerName) << "\""
        << ",\"speech\":\"" << jsonEscape(d.action.speech) << "\"}";
  }
  *os << "\n  ],\n";
  *os << "  \"commandsInjected\": [\n" << cmdsJson.str() << "\n  ],\n";
  *os << "  \"evtTransitions\": [\n" << evtTransJson.str() << "\n  ],\n";
  *os << "  \"simSnapshots\": [\n" << ticksJson.str() << "\n  ]\n";
  *os << "}\n";
  return 0;
}

int runSavRoundtripStress(const fs::path &install,
                          const fs::path &savPath,
                          const std::optional<std::string> &explicitRealm,
                          const std::optional<std::int32_t> &explicitRegionId,
                          const std::optional<std::int32_t> &explicitDifficulty,
                          const std::optional<unsigned> &explicitSeed,
                          unsigned stepA,
                          unsigned stepB,
                          bool chaosSpells,
                          unsigned reloadEvery,
                          unsigned chaosSeed,
                          unsigned chaosWindup,
                          const fs::path &outPath) {
  std::vector<std::string> diffs;
  auto fail = [&](const std::string &msg) { diffs.push_back(msg); };

  const auto rawSav = readWholeFile(savPath);
  game::Bytes plainSav;
  auto packedNoCd = assets::decodePackedContainer(
      rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::noCdSave);
  if (std::holds_alternative<assets::PackedContainer>(packedNoCd)) {
    plainSav = std::move(std::get<assets::PackedContainer>(packedNoCd).decoded);
  } else {
    auto packedCfg = assets::decodePackedContainer(
        rawSav, assets::PersistenceLimits{}, assets::ContainerTransform::cfgBytes);
    if (std::holds_alternative<assets::PackedContainer>(packedCfg)) {
      plainSav = std::move(std::get<assets::PackedContainer>(packedCfg).decoded);
    } else {
      plainSav = rawSav;
    }
  }

  auto savedGameRes = assets::decodeSavedGame(plainSav);
  if (const auto *err = std::get_if<assets::PersistenceError>(&savedGameRes))
    throw std::runtime_error("decodeSavedGame failed: " + err->detail);
  const auto &savedGame = std::get<assets::SavedGame>(savedGameRes);

  assets::SavedCampaignOptions campOpts;
  campOpts.requireSpellboxConsistency = false;
  auto campRes = assets::decodeSavedCampaign(savedGame, campOpts);
  if (const auto *err = std::get_if<assets::PersistenceError>(&campRes))
    throw std::runtime_error("decodeSavedCampaign failed: " + err->detail);
  const auto &savedCampaign = std::get<assets::SavedCampaignProgress>(campRes);

  auto worldRes = assets::decodeSavedWorld(savedGame);
  if (const auto *err = std::get_if<assets::PersistenceError>(&worldRes))
    throw std::runtime_error("decodeSavedWorld failed: " + err->detail);
  const auto &savedWorld = std::get<assets::SavedWorld>(worldRes);

  unsigned savLivingCount = 0u;
  for (const auto &sc : savedWorld.creatures) {
    if (sc.health > 0)
      ++savLivingCount;
  }

  enc::InstalledMissionLoadOptions opts;
  opts.realm = explicitRealm ? *explicitRealm
                             : (!savedCampaign.realmName.empty() ? savedCampaign.realmName : "Celtic");
  if (explicitRegionId) {
    opts.regionId = *explicitRegionId;
  } else if (savedCampaign.activeBattleRegionId && *savedCampaign.activeBattleRegionId >= 1u &&
             *savedCampaign.activeBattleRegionId <= 16u) {
    opts.regionId = static_cast<std::int32_t>(*savedCampaign.activeBattleRegionId);
  } else {
    opts.regionId = 1;
  }
  opts.difficulty = explicitDifficulty
                        ? *explicitDifficulty
                        : static_cast<std::int32_t>(std::clamp(savedCampaign.difficulty, 0u, 3u));
  const unsigned prngSeed = explicitSeed
                                ? *explicitSeed
                                : savedCampaign.activeBattlePrngSeed.value_or(17u);
  opts.seed = prngSeed ? prngSeed : 17u;
  opts.regionSeed = opts.seed;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = std::clamp(std::max({96u, savLivingCount + 8u}), 24u, 125u);

  if (savedCampaign.playerWizard.maxMana > 0) {
    opts.startingMana =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxMana, 1, 1000));
  }
  opts.talismans = {
      std::clamp(savedCampaign.playerWizard.talismanCounts[0], 1u, 7u),
      std::clamp(savedCampaign.playerWizard.talismanCounts[1], 1u, 7u),
      std::clamp(savedCampaign.playerWizard.talismanCounts[2], 1u, 7u),
  };
  for (std::uint32_t ing : savedCampaign.playerWizard.ingredients) {
    if (ing < 21u)
      opts.grantIngredients.push_back(ing);
  }
  for (std::uint32_t sp : savedCampaign.playerWizard.unlockedSpells) {
    if (sp > 23u && sp <= 103u)
      opts.extraSpells.push_back(sp);
  }
  if (savedCampaign.spellbox.populated) {
    std::array<int, 63> slots{};
    slots.fill(-1);
    for (const auto &a : savedCampaign.spellbox.assignments) {
      if (a.alignment < 3u && a.slot < 21u && a.ingredientId < 21u)
        slots[a.alignment * 21u + a.slot] = static_cast<int>(a.ingredientId);
    }
    opts.playerTalismanAssignments = slots;
  }
  if (savedCampaign.playerWizard.controlLimit > 0) {
    opts.playerControlLimit =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.controlLimit, 1, 40));
  }
  if (savedCampaign.playerWizard.maxHealth > 0) {
    opts.playerMaxHealth =
        static_cast<unsigned>(std::clamp(savedCampaign.playerWizard.maxHealth, 1, 800));
  }

  static constexpr std::array<unsigned, 74> kAllPlayableSpells = {{
      // 23 creature summons
      1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u,
      17u, 18u, 19u, 20u, 21u, 22u, 23u,
      // Area hazards, bombardments, totems, Bury, Disenchant, Teleport, Raise Dead
      33u, 34u, 35u, 38u, 43u, 52u, 55u, 58u, 65u, 69u, 70u, 75u, 76u, 77u,
      81u, 88u, 91u, 92u,
      // Ally buffs, healing, equipment, own-unit spells
      41u, 42u, 60u, 74u, 78u, 79u, 82u, 83u, 84u, 85u, 90u,
      // Direct projectiles, lightning, debuffs, subversion, illusion
      44u, 46u, 50u, 54u, 62u, 68u, 71u, 72u, 73u, 80u, 86u, 87u, 89u,
      93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u, 101u,
  }};

  assets::SavedCampaignProgress effCamp = savedCampaign;
  assets::SavedWorld effWorld = savedWorld;
  effCamp.realmName = opts.realm;
  effCamp.activeBattleRegionId = static_cast<std::uint32_t>(opts.regionId);
  effCamp.difficulty = static_cast<std::uint32_t>(opts.difficulty);
  effCamp.activeBattlePrngSeed = opts.seed;

  if (chaosSpells) {
    opts.startingMana = std::max(opts.startingMana, 900u);
    opts.defaultCastWindup = chaosWindup;
    opts.extraSpells.clear();
    for (unsigned sp : kAllPlayableSpells) {
      if (sp > 23u)
        opts.extraSpells.push_back(sp);
    }
    opts.grantIngredients.clear();
    for (std::uint32_t ing = 0u; ing < 21u; ++ing)
      opts.grantIngredients.push_back(ing);
    opts.talismans = {7u, 7u, 7u};
    opts.playerControlLimit = std::max(opts.playerControlLimit, 24u);
    effCamp.playerWizard.maxMana = std::max(effCamp.playerWizard.maxMana, 900);
    for (auto &sc : effWorld.creatures) {
      if (sc.speciesId == 0u && sc.health > 0) {
        sc.maxMana = std::max(sc.maxMana, 900);
        sc.manaFp8 = std::max(sc.manaFp8, 900 * 256);
        // Carry a stack of Mana Sprites so the chaos loop exercises activateInventoryArtifact
        // across mid-flight reloads whenever mana dips.
        std::uint32_t freeSlot = 0u;
        for (const auto &it : sc.inventory)
          freeSlot = std::max(freeSlot, it.slotIndex + 1u);
        if (freeSlot < 42u) {
          assets::SavedWorldInventoryItem sprite{};
          sprite.slotIndex = freeSlot;
          sprite.objectType = 19u;
          sprite.magnitude = 120u;
          sprite.charges = 20u;
          sprite.available = 1u;
          sc.inventory.push_back(sprite);
        }
        break;
      }
    }
  }

  enc::CampaignMissionSession::OriginalBattleImportReport importReport{};
  game::Bytes cp1 =
      enc::importOriginalBattleCheckpoint(install, effCamp, effWorld, opts, &importReport);
  if (chaosSpells) {
    // Ensure all 74 playable spells are marked learned inside cp1's persisted CMD1 state.
    auto cpDecoded = enc::decodeMissionCheckpoint(cp1);
    auto cont = cs::decode(cpDecoded.simulationState.systems);
    if (cont.native.wizards && !cont.native.wizards->controllers.empty()) {
      auto &ctrl = cont.native.wizards->controllers[0];
      for (unsigned sp : kAllPlayableSpells) {
        if (sp < ctrl.learned.size())
          ctrl.learned[sp] = true;
      }
      if (!cont.native.wizards->admission.resource.empty()) {
        cont.native.wizards->admission.resource[0] = ctrl.maximumMana * 256u;
      }
    }
    cpDecoded.simulationState.systems = cs::encode(cont);
    cp1 = enc::encodeMissionCheckpoint(cpDecoded);
  }

  // Stage 2: Inspect cp1 via save_library::inspectSaveBytes
  const auto meta1 = game::inspectSaveBytes(cp1, savPath.filename().string() + ".mnmmis");
  if (!meta1.valid)
    fail("cp1 inspectSaveBytes invalid: " + meta1.errorDetail);
  if (meta1.format != game::SaveFormatKind::missionCheckpoint)
    fail("cp1 inspectSaveBytes format is not missionCheckpoint");
  if (meta1.difficulty != opts.difficulty) {
    fail("cp1 inspectSaveBytes difficulty mismatch: meta=" + std::to_string(meta1.difficulty) +
         " expected=" + std::to_string(opts.difficulty));
  }

  // Stage 3: Cold-resume BOTH sessA and sessRef from cp1
  auto loaded = enc::loadInstalledCampaignMission(install, opts);
  if (chaosSpells && loaded.profile.initial.native.wizards) {
    for (auto &ctrl : loaded.profile.initial.native.wizards->controllers) {
      for (unsigned sp : kAllPlayableSpells) {
        if (sp < ctrl.learned.size())
          ctrl.learned[sp] = true;
      }
    }
  }
  auto sessA = loaded.resume(cp1);
  auto sessRef = loaded.resume(cp1);

  auto ackDialogueIfPaused = [](enc::CampaignMissionSession &m) {
    if (m.pausedForDialogue()) {
      if (auto dlg = m.pendingDialogue()) {
        if (!dlg->action.tutorialCommand.empty()) {
          m.recordTutorialCommand(dlg->action.tutorialCommand);
          (void)m.dispatchInterfaceCommand(dlg->action.tutorialCommand);
        }
        if (m.pausedForDialogue())
          m.acknowledgeDialogue(dlg->eventId);
      }
    }
  };

  auto stepLoop = [&](enc::CampaignMissionSession &m, unsigned n, const char *tag) -> unsigned {
    unsigned done = 0u;
    for (unsigned t = 1u; t <= n; ++t) {
      ackDialogueIfPaused(m);
      const unsigned beforeTick = m.continuation().native.tick;
      m.step();
      done = t;
      if (m.outcome() != enc::MissionOutcome::inProgress)
        break;
      if (m.continuation().native.tick == beforeTick) {
        fail(std::string(tag) + ": tick failed to advance at step " + std::to_string(t));
        break;
      }
    }
    return done;
  };

  unsigned doneA = 0u;
  unsigned doneB = 0u;
  unsigned doneRef = 0u;
  game::Bytes cp2;
  game::SaveEntryMetadata meta2{};
  unsigned midReloads = 0u;
  unsigned midFlightActiveReloads = 0u;
  unsigned chaosCastsAccepted = 0u;
  unsigned chaosCastsRefused = 0u;
  std::set<unsigned> chaosSpellsLanded;

  std::optional<enc::CampaignMissionSession> sessBHolder;

  if (!chaosSpells) {
    // Stage 4: Step sessA for stepA ticks -> export cp2 -> inspectSaveBytes -> cold-resume sessB -> stepB ticks
    doneA = stepLoop(sessA, stepA, "sessA");
    cp2 = sessA.exportCheckpointBytes();
    meta2 = game::inspectSaveBytes(cp2, "roundtrip_cp2.mnmmis");
    if (!meta2.valid)
      fail("cp2 inspectSaveBytes invalid: " + meta2.errorDetail);
    if (meta2.format != game::SaveFormatKind::missionCheckpoint)
      fail("cp2 inspectSaveBytes format is not missionCheckpoint");
    midReloads = 1u;

    sessBHolder.emplace(loaded.resume(cp2));
    doneB = (sessBHolder->outcome() == enc::MissionOutcome::inProgress)
                ? stepLoop(*sessBHolder, stepB, "sessB")
                : 0u;

    // Stage 5: Continuous reference run from cp1 for stepA + stepB ticks
    doneRef = stepLoop(sessRef, stepA + stepB, "sessRef");
  } else {
    // Active mid-flight chaos mode: lockstep commands across ALL 73 playable spells +
    // rolling cold MNMMIS01 reloads every `reloadEvery` ticks, asserting command acceptance
    // parity AND final byte-exact MNMMIS01 parity against uninterrupted sessRef.
    const unsigned totalTicks = stepA + stepB;
    const unsigned effReloadEvery = reloadEvery > 0u ? reloadEvery : 7u;
    std::uint32_t rngState = (chaosSeed ^ (opts.seed * 2654435761u)) | 1u;
    auto nextRng = [&]() -> std::uint32_t {
      rngState += 0x9e3779b9u;
      std::uint32_t z = rngState;
      z = (z ^ (z >> 16)) * 0x85ebca6bu;
      z = (z ^ (z >> 13)) * 0xc2b2ae35u;
      return z ^ (z >> 16);
    };

    meta2.valid = true;

    std::size_t spellCursor = nextRng() % kAllPlayableSpells.size();
    for (unsigned t = 1u; t <= totalTicks; ++t) {
      ackDialogueIfPaused(sessA);
      ackDialogueIfPaused(sessRef);

      if (!sessRef.continuation().world.creatures.empty() &&
          sessRef.continuation().world.creatures[0].ai.active &&
          sessRef.continuation().world.creatures[0].ai.health > 0u &&
          sessRef.outcome() == enc::MissionOutcome::inProgress) {
        // Use a carried Mana Sprite organically when mana dips, before taking any refs into continuation().
        {
          const auto &cInit = sessRef.continuation();
          const auto &wInit = cInit.world.creatures[0];
          std::optional<unsigned> spriteSlot;
          if (cInit.native.wizards && !cInit.native.wizards->admission.resource.empty() &&
              cInit.native.wizards->admission.resource[0] < 200u * 256u) {
            for (std::size_t invIdx = 0; invIdx < wInit.inventory.size(); ++invIdx) {
              if (wInit.inventory[invIdx].available && wInit.inventory[invIdx].count > 0u &&
                  wInit.inventory[invIdx].kind == 19u) {
                spriteSlot = unsigned(invIdx);
                break;
              }
            }
          }
          if (spriteSlot) {
            const bool okA = sessA.activateInventoryArtifact(0u, *spriteSlot);
            const bool okR = sessRef.activateInventoryArtifact(0u, *spriteSlot);
            if (okA != okR) {
              fail("chaos tick " + std::to_string(t) + " mana sprite activation diverged");
            }
          }
        }

        // Snapshot all handles/positions by value before issuing any mutating command.
        const auto &cSnap = sessRef.continuation();
        const auto wizPos = cSnap.world.creatures[0].ai.position;
        const int wizOwner = cSnap.world.creatures[0].ai.owner;
        const auto dims = cSnap.world.dimensions;
        const game::Handle wizH{0u, cSnap.generations.at(0)};

        std::vector<unsigned> allies;
        std::vector<unsigned> hostiles;
        std::vector<unsigned> corpses;
        for (unsigned sl = 1u; sl < cSnap.world.creatures.size(); ++sl) {
          const auto &a = cSnap.world.creatures[sl];
          if (sl >= cSnap.generations.size() || cSnap.generations[sl] == 0u)
            continue;
          if (!a.ai.active) {
            if (a.ai.health == 0u && (a.ai.corpseA != 0u || a.ai.corpseB != 0u))
              corpses.push_back(sl);
            continue;
          }
          if (a.ai.health == 0u) {
            corpses.push_back(sl);
            continue;
          }
          if (a.ai.owner == wizOwner) {
            allies.push_back(sl);
          } else if (wizOwner >= 0 && wizOwner < 8 && a.ai.owner >= 0 && a.ai.owner < 8 &&
                     cSnap.world.relation[std::size_t(wizOwner)][std::size_t(a.ai.owner)] == 0) {
            hostiles.push_back(sl);
          }
        }
        auto sortByDist = [&](std::vector<unsigned> &vec) {
          std::sort(vec.begin(), vec.end(), [&](unsigned a, unsigned b) {
            const auto &pa = cSnap.world.creatures[a].ai.position;
            const auto &pb = cSnap.world.creatures[b].ai.position;
            const int da = std::max(std::abs(pa.x - wizPos.x), std::abs(pa.y - wizPos.y));
            const int db = std::max(std::abs(pb.x - wizPos.x), std::abs(pb.y - wizPos.y));
            return da != db ? da < db : a < b;
          });
        };
        sortByDist(allies);
        sortByDist(hostiles);
        sortByDist(corpses);

        std::optional<game::Handle> firstAllyH;
        std::optional<game::Handle> firstHostileH;
        if (!allies.empty())
          firstAllyH = game::Handle{allies.front(), cSnap.generations[allies.front()]};
        if (!hostiles.empty())
          firstHostileH = game::Handle{hostiles.front(), cSnap.generations[hostiles.front()]};

        // Plan spell cast from cSnap before any mutation.
        const unsigned sp = kAllPlayableSpells[spellCursor % kAllPlayableSpells.size()];
        ++spellCursor;
        game::CreatureIntent castIntent;
        castIntent.actor = wizH;
        castIntent.kind = game::CreatureOrderKind::cast;
        castIntent.spell = sp;

        const int ox = int(nextRng() % 5u) - 2;
        const int oy = int(nextRng() % 5u) - 2;
        const int ax = std::clamp(wizPos.x + (ox == 0 && oy == 0 ? 1 : ox), 1, std::max(1, dims.x - 2));
        const int ay = std::clamp(wizPos.y + oy, 1, std::max(1, dims.y - 2));
        castIntent.position = {ax, ay, wizPos.z};

        const bool isAllyBuff = (sp == 41u || sp == 42u || sp == 74u || sp == 78u ||
                                 sp == 82u || sp == 83u || sp == 84u || sp == 85u);
        const bool isOwnUnitSpell = (sp == 60u || sp == 79u || sp == 90u);
        const bool isEnemyTargeted = (sp == 44u || sp == 46u || sp == 50u || sp == 54u ||
                                      sp == 62u || sp == 68u || sp == 71u || sp == 72u ||
                                      sp == 73u || sp == 80u || sp == 86u || sp == 87u ||
                                      sp == 89u || (sp >= 93u && sp <= 101u));

        if (isAllyBuff) {
          const unsigned tgt = (!allies.empty() && (nextRng() & 1u)) ? allies.front() : 0u;
          const auto tp = cSnap.world.creatures[tgt].ai.position;
          castIntent.target = game::Handle{tgt, cSnap.generations[tgt]};
          castIntent.position = {tp.x, tp.y, tp.z};
        } else if (isOwnUnitSpell && !allies.empty()) {
          const unsigned tgt = allies.front();
          const auto tp = cSnap.world.creatures[tgt].ai.position;
          castIntent.target = game::Handle{tgt, cSnap.generations[tgt]};
          castIntent.position = {tp.x, tp.y, tp.z};
        } else if (sp == 52u && !corpses.empty()) {
          const unsigned tgt = corpses.front();
          const auto tp = cSnap.world.creatures[tgt].ai.position;
          castIntent.target = game::Handle{tgt, cSnap.generations[tgt]};
          castIntent.position = {tp.x, tp.y, tp.z};
        } else if (isEnemyTargeted && !hostiles.empty()) {
          const unsigned tgt = hostiles.front();
          const auto tp = cSnap.world.creatures[tgt].ai.position;
          castIntent.target = game::Handle{tgt, cSnap.generations[tgt]};
          castIntent.position = {tp.x, tp.y, tp.z};
        }

        auto issueBothIntent = [&](const game::CreatureIntent &intent, const char *label) -> bool {
          bool okA = false, okR = false;
          std::string errA, errR;
          try { sessA.command(intent); okA = true; } catch (const std::exception &ex) { errA = ex.what(); }
          try { sessRef.command(intent); okR = true; } catch (const std::exception &ex) { errR = ex.what(); }
          if (okA != okR) {
            fail(std::string("chaos tick ") + std::to_string(t) + " " + label +
                 " spell=" + std::to_string(intent.spell) +
                 " acceptance diverged: split=" + (okA ? "OK" : errA) +
                 " ref=" + (okR ? "OK" : errR));
          }
          return okA && okR;
        };

        if (issueBothIntent(castIntent, "cast")) {
          ++chaosCastsAccepted;
          chaosSpellsLanded.insert(sp);
          // Immediately probe RBF-08 duplicate-cast guard on the exact same tick (must refuse identically!).
          if (t % effReloadEvery == 1u)
            (void)issueBothIntent(castIntent, "dup_cast_rbf08");
        } else {
          ++chaosCastsRefused;
        }

        // Occasional move / attack using value-copied handles & positions (never dangling cSnap refs).
        if (t % 5u == 0u && firstAllyH && firstHostileH) {
          game::CreatureIntent atk;
          atk.actor = *firstAllyH;
          atk.kind = game::CreatureOrderKind::attack;
          atk.target = *firstHostileH;
          (void)issueBothIntent(atk, "attack");
        } else if (t % 9u == 0u) {
          game::CreatureIntent mv;
          mv.actor = wizH;
          mv.kind = game::CreatureOrderKind::move;
          mv.position = {ax, ay, wizPos.z};
          (void)issueBothIntent(mv, "move");
        }
      }

      const unsigned beforeA = sessA.continuation().native.tick;
      const unsigned beforeR = sessRef.continuation().native.tick;
      sessA.step();
      sessRef.step();
      doneA = t;
      doneRef = t;
      if (sessA.outcome() != sessRef.outcome()) {
        fail("chaos tick " + std::to_string(t) + " outcome diverged");
        break;
      }
      if (sessA.outcome() != enc::MissionOutcome::inProgress)
        break;
      if (sessA.continuation().native.tick == beforeA || sessRef.continuation().native.tick == beforeR) {
        fail("chaos tick " + std::to_string(t) + " failed to advance");
        break;
      }

      if ((t % effReloadEvery) == 0u && t < totalTicks) {
        // Count active mid-flight effects/projectiles/windups at the reload boundary.
        const auto &curC = sessA.continuation();
        bool anyMidFlight = false;
        if (!curC.native.projectiles.empty()) {
          for (const auto &pr : curC.native.projectiles)
            if (pr.active) { anyMidFlight = true; break; }
        }
        if (!anyMidFlight && curC.native.wizards) {
          for (const auto &ef : curC.native.wizards->effects)
            if (ef.active) { anyMidFlight = true; break; }
          for (const auto &ctrl : curC.native.wizards->controllers)
            if (ctrl.pendingCast.has_value()) { anyMidFlight = true; break; }
        }
        if (anyMidFlight)
          ++midFlightActiveReloads;

        cp2 = sessA.exportCheckpointBytes();
        meta2 = game::inspectSaveBytes(cp2, "chaos_mid_cp.mnmmis");
        if (!meta2.valid)
          fail("chaos tick " + std::to_string(t) + " cp inspectSaveBytes invalid: " + meta2.errorDetail);
        if (meta2.format != game::SaveFormatKind::missionCheckpoint)
          fail("chaos tick " + std::to_string(t) + " cp format != missionCheckpoint");
        sessA = loaded.resume(cp2);
        ++midReloads;
      }
    }
    sessBHolder.emplace(std::move(sessA));
  }

  auto &sessB = *sessBHolder;

  // Stage 6: Compare sessB vs sessRef for exact deterministic parity
  const auto &cB = sessB.continuation();
  const auto &cR = sessRef.continuation();
  if (cB.native.tick != cR.native.tick) {
    fail("simTick mismatch: split=" + std::to_string(cB.native.tick) +
         " ref=" + std::to_string(cR.native.tick));
  }
  if (sessB.runner().elapsedTicks() != sessRef.runner().elapsedTicks()) {
    fail("scenarioTick mismatch: split=" + std::to_string(sessB.runner().elapsedTicks()) +
         " ref=" + std::to_string(sessRef.runner().elapsedTicks()));
  }
  if (sessB.outcome() != sessRef.outcome()) {
    fail(std::string("outcome mismatch: split=") + missionOutcomeName(sessB.outcome()) +
         " ref=" + missionOutcomeName(sessRef.outcome()));
  }
  if (sessB.totalExperience() != sessRef.totalExperience()) {
    fail("experience mismatch: split=" + std::to_string(sessB.totalExperience()) +
         " ref=" + std::to_string(sessRef.totalExperience()));
  }

  const auto snapB = captureSemanticSnapshot(sessB);
  const auto snapR = captureSemanticSnapshot(sessRef);
  if (snapB.playerHp != snapR.playerHp || snapB.playerManaFp8 != snapR.playerManaFp8 ||
      snapB.playerActive != snapR.playerActive ||
      !(snapB.playerCell == snapR.playerCell)) {
    std::ostringstream oss;
    oss << "player mismatch: split=(hp=" << snapB.playerHp << ",mana=" << snapB.playerManaFp8
        << ",cell=[" << snapB.playerCell.x << "," << snapB.playerCell.y << "," << snapB.playerCell.z
        << "]) ref=(hp=" << snapR.playerHp << ",mana=" << snapR.playerManaFp8
        << ",cell=[" << snapR.playerCell.x << "," << snapR.playerCell.y << "," << snapR.playerCell.z << "])";
    fail(oss.str());
  }
  if (cB.world.creatures.size() != cR.world.creatures.size()) {
    fail("creature pool size mismatch");
  } else {
    unsigned actorDiffs = 0u;
    for (std::size_t s = 0; s < cB.world.creatures.size(); ++s) {
      const auto &aB = cB.world.creatures[s];
      const auto &aR = cR.world.creatures[s];
      if (aB.ai.active != aR.ai.active || aB.ai.health != aR.ai.health ||
          aB.ai.type != aR.ai.type || aB.ai.owner != aR.ai.owner ||
          !(aB.ai.position == aR.ai.position) || !(aB.finePosition == aR.finePosition) ||
          aB.ai.behavior != aR.ai.behavior || aB.substate != aR.substate ||
          aB.ai.action != aR.ai.action || aB.inventoryCount != aR.inventoryCount) {
        if (actorDiffs < 5u) {
          std::ostringstream oss;
          oss << "actor[" << s << "] mismatch: split=(act=" << aB.ai.active
              << ",hp=" << aB.ai.health << ",sp=" << aB.ai.type << ",own=" << aB.ai.owner
              << ",pos=[" << aB.ai.position.x << "," << aB.ai.position.y << "," << aB.ai.position.z
              << "],fine=[" << aB.finePosition.x << "," << aB.finePosition.y << "," << aB.finePosition.z
              << "],b=" << aB.ai.behavior << ",sub=" << aB.substate << ",inv=" << aB.inventoryCount
              << ") ref=(act=" << aR.ai.active << ",hp=" << aR.ai.health
              << ",sp=" << aR.ai.type << ",own=" << aR.ai.owner
              << ",pos=[" << aR.ai.position.x << "," << aR.ai.position.y << "," << aR.ai.position.z
              << "],fine=[" << aR.finePosition.x << "," << aR.finePosition.y << "," << aR.finePosition.z
              << "],b=" << aR.ai.behavior << ",sub=" << aR.substate << ",inv=" << aR.inventoryCount << ")";
          fail(oss.str());
        }
        ++actorDiffs;
      }
    }
    if (actorDiffs > 5u)
      fail("total actor diffs=" + std::to_string(actorDiffs));
  }

  // Completed EVT state parity
  const auto rSnapB = sessB.runner().snapshot();
  const auto rSnapR = sessRef.runner().snapshot();
  if (rSnapB.slots.size() != rSnapR.slots.size()) {
    fail("runner slot count mismatch");
  } else {
    unsigned evtDiffs = 0u;
    for (std::size_t i = 0; i < rSnapB.slots.size(); ++i) {
      const auto &sB = rSnapB.slots[i];
      const auto &sR = rSnapR.slots[i];
      if (sB.completed != sR.completed || sB.actionsExecuted != sR.actionsExecuted ||
          sB.prePauseRemaining != sR.prePauseRemaining ||
          sB.postPauseRemaining != sR.postPauseRemaining) {
        if (evtDiffs < 5u) {
          std::ostringstream oss;
          oss << "evt[" << (i + 1u) << "] mismatch: split=(done=" << sB.completed
              << ",acts=" << sB.actionsExecuted << ",pre=" << sB.prePauseRemaining
              << ",post=" << sB.postPauseRemaining << ") ref=(done=" << sR.completed
              << ",acts=" << sR.actionsExecuted << ",pre=" << sR.prePauseRemaining
              << ",post=" << sR.postPauseRemaining << ")";
          fail(oss.str());
        }
        ++evtDiffs;
      }
    }
    if (evtDiffs > 5u)
      fail("total evt diffs=" + std::to_string(evtDiffs));
  }

  // Doors, portals, world objects, diplomacy parity
  if (sessB.doors().doors().size() != sessRef.doors().doors().size()) {
    fail("door count mismatch");
  } else {
    for (std::size_t i = 0; i < sessB.doors().doors().size(); ++i) {
      const auto &dB = sessB.doors().doors()[i];
      const auto &dR = sessRef.doors().doors()[i];
      if (dB.id != dR.id || dB.state != dR.state || dB.lockMode != dR.lockMode) {
        fail("door[" + std::to_string(dB.id) + "] state/lock mismatch");
        break;
      }
    }
  }
  if (sessB.portals().size() != sessRef.portals().size()) {
    fail("portal count mismatch");
  } else {
    for (std::size_t i = 0; i < sessB.portals().size(); ++i) {
      const auto &pB = sessB.portals()[i];
      const auto &pR = sessRef.portals()[i];
      if (pB.eventId != pR.eventId || pB.open != pR.open || !(pB.arenaPosition == pR.arenaPosition)) {
        fail("portal[" + std::to_string(i) + "] mismatch");
        break;
      }
    }
  }
  if (cB.native.worldObjects.size() != cR.native.worldObjects.size()) {
    fail("worldObject count mismatch: split=" + std::to_string(cB.native.worldObjects.size()) +
         " ref=" + std::to_string(cR.native.worldObjects.size()));
  } else {
    for (std::size_t i = 0; i < cB.native.worldObjects.size(); ++i) {
      const auto &oB = cB.native.worldObjects[i];
      const auto &oR = cR.native.worldObjects[i];
      if (oB.active != oR.active || oB.objectType != oR.objectType ||
          !(oB.position == oR.position) || oB.magnitude != oR.magnitude) {
        fail("worldObject[" + std::to_string(i) + "] mismatch");
        break;
      }
    }
  }
  if (rSnapB.diplomacy.matrix != rSnapR.diplomacy.matrix ||
      rSnapB.diplomacy.visionMatrix != rSnapR.diplomacy.visionMatrix) {
    fail("diplomacy matrix mismatch");
  }

  // Final byte-exact checkpoint parity check
  const game::Bytes cpB = sessB.exportCheckpointBytes();
  const game::Bytes cpRef = sessRef.exportCheckpointBytes();
  const std::uint64_t hashB = game::fnv1a64(cpB);
  const std::uint64_t hashRef = game::fnv1a64(cpRef);
  const bool byteExact = (cpB == cpRef);
  if (!byteExact) {
    std::size_t firstDiff = 0u;
    const std::size_t minSz = std::min(cpB.size(), cpRef.size());
    while (firstDiff < minSz && cpB[firstDiff] == cpRef[firstDiff])
      ++firstDiff;
    std::size_t diffBytes = (cpB.size() > cpRef.size()) ? (cpB.size() - cpRef.size())
                                                        : (cpRef.size() - cpB.size());
    for (std::size_t i = 0u; i < minSz; ++i)
      if (cpB[i] != cpRef[i]) ++diffBytes;

    std::string sectionInfo;
    try {
      const auto dB = enc::decodeMissionCheckpoint(cpB);
      const auto dR = enc::decodeMissionCheckpoint(cpRef);
      if (dB.runnerSnapshot != dR.runnerSnapshot) sectionInfo += " runnerSnapshot";
      if (dB.doorsSnapshot != dR.doorsSnapshot) sectionInfo += " doorsSnapshot";
      if (dB.simulationState.systems != dR.simulationState.systems) {
        const auto &sB = dB.simulationState.systems;
        const auto &sR = dR.simulationState.systems;
        std::size_t cmdDiffs = 0u;
        std::size_t firstCmd = 0u;
        bool foundFirst = false;
        const std::size_t cm = std::min(sB.size(), sR.size());
        for (std::size_t k = 0; k < cm; ++k) {
          if (sB[k] != sR[k]) {
            if (!foundFirst) { firstCmd = k; foundFirst = true; }
            ++cmdDiffs;
          }
        }
        sectionInfo += " CMD1(sz=" + std::to_string(sB.size()) + "/" + std::to_string(sR.size()) +
                       " first=" + std::to_string(firstCmd) + " n=" + std::to_string(cmdDiffs) + " ";
        if (foundFirst) {
          char hexBuf[64];
          std::snprintf(hexBuf, sizeof(hexBuf), "b=0x%02x r=0x%02x ", unsigned(sB[firstCmd]), unsigned(sR[firstCmd]));
          sectionInfo += hexBuf;
        }
        const auto mB = cs::decode(sB);
        const auto mR = cs::decode(sR);
        if (mB.backend != mR.backend) sectionInfo += "backend ";
        if (mB.generations != mR.generations) sectionInfo += "generations ";
        if (mB.bindings.size() != mR.bindings.size()) sectionInfo += "bindingsSz ";
        if (mB.world.creatures.size() == mR.world.creatures.size()) {
          for (std::size_t ci = 0; ci < mB.world.creatures.size(); ++ci) {
            const auto &aB = mB.world.creatures[ci];
            const auto &aR = mR.world.creatures[ci];
            if (aB.ai.visible != aR.ai.visible) sectionInfo += "vis[" + std::to_string(ci) + "] ";
            if (aB.ai.target != aR.ai.target ||
                aB.ai.corpseA != aR.ai.corpseA || aB.ai.corpseB != aR.ai.corpseB ||
                aB.ai.bravery != aR.ai.bravery || aB.ai.flying != aR.ai.flying ||
                aB.specialVision != aR.specialVision || aB.protection8c9 != aR.protection8c9 ||
                aB.mode != aR.mode || aB.block7c != aR.block7c || aB.block71c != aR.block71c ||
                aB.block723 != aR.block723 || aB.blockDE3 != aR.blockDE3) {
              sectionInfo += "crMisc[" + std::to_string(ci) + "] ";
            }
          }
        }
        if (mB.native.ownerVisibility.has_value() && mR.native.ownerVisibility.has_value()) {
          if (mB.native.ownerVisibility->sharing != mR.native.ownerVisibility->sharing)
            sectionInfo += "visShare ";
        }
        if (mB.native.projectiles.size() != mR.native.projectiles.size()) {
          sectionInfo += "projSz ";
        } else {
          for (std::size_t pi = 0; pi < mB.native.projectiles.size(); ++pi) {
            if (mB.native.projectiles[pi].active != mR.native.projectiles[pi].active ||
                mB.native.projectiles[pi].remaining != mR.native.projectiles[pi].remaining ||
                mB.native.projectiles[pi].placement.position != mR.native.projectiles[pi].placement.position) {
              sectionInfo += "proj[" + std::to_string(pi) + "] ";
              break;
            }
          }
        }
        if (mB.native.observationPoints.size() != mR.native.observationPoints.size()) {
          sectionInfo += "obsPtSz ";
        } else {
          for (std::size_t oi = 0; oi < mB.native.observationPoints.size(); ++oi) {
            if (mB.native.observationPoints[oi].remaining != mR.native.observationPoints[oi].remaining) {
              sectionInfo += "obsPt[" + std::to_string(oi) + "] ";
              break;
            }
          }
        }
        if (mB.native.cells.size() != mR.native.cells.size()) {
          sectionInfo += "cellsSize ";
        } else {
          for (std::size_t ci = 0; ci < mB.native.cells.size(); ++ci) {
            if (mB.native.cells[ci].kind != mR.native.cells[ci].kind ||
                mB.native.cells[ci].flags != mR.native.cells[ci].flags ||
                mB.native.cells[ci].occupant != mR.native.cells[ci].occupant ||
                mB.native.cells[ci].links != mR.native.cells[ci].links) {
              sectionInfo += "cell[" + std::to_string(ci) + "] ";
              break;
            }
          }
        }
        if (mB.native.random.left != mR.native.random.left ||
            mB.native.random.right != mR.native.random.right ||
            mB.native.random.words != mR.native.random.words) {
          sectionInfo += "random ";
        }
        if (mB.native.wizards.has_value() != mR.native.wizards.has_value()) {
          sectionInfo += "wizardsOpt ";
        } else if (mB.native.wizards) {
          const auto &wB = *mB.native.wizards;
          const auto &wR = *mR.native.wizards;
          if (wB.casts != wR.casts || wB.impacts != wR.impacts ||
              wB.terrainEdits != wR.terrainEdits || wB.economy.manaRefundedFixed != wR.economy.manaRefundedFixed)
            sectionInfo += "wizCounters ";
          if (wB.effects.size() != wR.effects.size()) {
            sectionInfo += "wizEffectsSize ";
          } else {
            for (std::size_t ei = 0; ei < wB.effects.size(); ++ei) {
              const auto &eB = wB.effects[ei];
              const auto &eR = wR.effects[ei];
              if (eB.active != eR.active || eB.spell != eR.spell || eB.generation != eR.generation ||
                  eB.extended.has_value() != eR.extended.has_value()) {
                sectionInfo += "wizEff[" + std::to_string(ei) + "] ";
                break;
              }
              if (eB.extended &&
                  (eB.extended->kind != eR.extended->kind ||
                   eB.extended->remainingTicks != eR.extended->remainingTicks ||
                   eB.extended->pulseCounter != eR.extended->pulseCounter ||
                   eB.extended->appliedCount != eR.extended->appliedCount ||
                   eB.extended->resolved != eR.extended->resolved ||
                   !(eB.extended->origin == eR.extended->origin) ||
                   !(eB.extended->aim == eR.extended->aim))) {
                sectionInfo += "wizExtEff[" + std::to_string(ei) + ",sp=" + std::to_string(eB.spell) + "] ";
                break;
              }
            }
          }
          if (wB.controllers.size() == wR.controllers.size()) {
            for (std::size_t ci = 0; ci < wB.controllers.size(); ++ci) {
              if (wB.controllers[ci].lastCastTick != wR.controllers[ci].lastCastTick ||
                  wB.controllers[ci].castSpellsThisTick != wR.controllers[ci].castSpellsThisTick) {
                sectionInfo += "ctrlLastCast[" + std::to_string(ci) + "] ";
              }
              if (wB.controllers[ci].nextThink != wR.controllers[ci].nextThink ||
                  wB.controllers[ci].cursor != wR.controllers[ci].cursor) {
                sectionInfo += "ctrlThink[" + std::to_string(ci) + "] ";
              }
            }
          }
          if (wB.magicMistColumns != wR.magicMistColumns) sectionInfo += "magicMist ";
          if (wB.fallingFireTiles.size() != wR.fallingFireTiles.size()) sectionInfo += "fallingFire ";
          if (wB.cachedSuperFireballWaves.size() != wR.cachedSuperFireballWaves.size()) sectionInfo += "superFb ";
          if (wB.friendlyDamage != wR.friendlyDamage) sectionInfo += "friendlyDmg ";
        }
        if (mB.maintenance.size() == mR.maintenance.size()) {
          for (std::size_t mi = 0; mi < mB.maintenance.size(); ++mi) {
            const auto &x = mB.maintenance[mi];
            const auto &y = mR.maintenance[mi];
            if (x.lifespan != y.lifespan || x.timer94 != y.timer94 || x.status744 != y.status744 ||
                x.status778 != y.status778 || x.status77c != y.status77c || x.status780 != y.status780 ||
                x.status819 != y.status819 || x.status8cd != y.status8cd || x.status8d5 != y.status8d5) {
              sectionInfo += "maint[" + std::to_string(mi) + "] ";
              break;
            }
          }
        }
        if (mB.native.ownerSources.has_value() && mR.native.ownerSources.has_value()) {
          const auto &oB = *mB.native.ownerSources;
          const auto &oR = *mR.native.ownerSources;
          if (oB.decisions != oR.decisions || oB.splits != oR.splits || oB.merges != oR.merges ||
              oB.storage.sources.random.words != oR.storage.sources.random.words) {
            sectionInfo += "ownerSources ";
          }
        }
        sectionInfo += ")";
      }
    } catch (...) {
      sectionInfo += " decodeErr";
    }
    fail("final MNMMIS01 bytes differ: splitSize=" + std::to_string(cpB.size()) +
         " refSize=" + std::to_string(cpRef.size()) +
         " firstDiff=" + std::to_string(firstDiff) +
         " diffBytes=" + std::to_string(diffBytes) +
         " sections=[" + sectionInfo + "]" +
         " splitFnv=" + std::to_string(hashB) + " refFnv=" + std::to_string(hashRef));
  }

  const bool ok = diffs.empty();
  std::ofstream outFile;
  std::ostream *os = &std::cout;
  if (!outPath.empty()) {
    if (outPath.has_parent_path())
      fs::create_directories(outPath.parent_path());
    outFile.open(outPath);
    if (!outFile)
      throw std::runtime_error("Cannot open output file: " + outPath.string());
    os = &outFile;
  }

  *os << "{\n"
      << "  \"mode\": \"sav_roundtrip_stress\",\n"
      << "  \"ok\": " << (ok ? "true" : "false") << ",\n"
      << "  \"savPath\": \"" << jsonEscape(savPath.string()) << "\",\n"
      << "  \"realm\": \"" << jsonEscape(loaded.realm) << "\",\n"
      << "  \"regionId\": " << loaded.regionId << ",\n"
      << "  \"difficulty\": " << opts.difficulty << ",\n"
      << "  \"stepA\": " << stepA << ",\n"
      << "  \"stepB\": " << stepB << ",\n"
      << "  \"doneA\": " << doneA << ",\n"
      << "  \"doneB\": " << doneB << ",\n"
      << "  \"doneRef\": " << doneRef << ",\n"
      << "  \"cp1Bytes\": " << cp1.size() << ",\n"
      << "  \"cp2Bytes\": " << cp2.size() << ",\n"
      << "  \"cp1Valid\": " << (meta1.valid ? "true" : "false") << ",\n"
      << "  \"cp2Valid\": " << (meta2.valid ? "true" : "false") << ",\n"
      << "  \"chaosSpells\": " << (chaosSpells ? "true" : "false") << ",\n"
      << "  \"midReloads\": " << midReloads << ",\n"
      << "  \"midFlightActiveReloads\": " << midFlightActiveReloads << ",\n"
      << "  \"chaosCastsAccepted\": " << chaosCastsAccepted << ",\n"
      << "  \"chaosCastsRefused\": " << chaosCastsRefused << ",\n"
      << "  \"chaosSpellsDistinct\": " << chaosSpellsLanded.size() << ",\n"
      << "  \"byteExactFinalCheckpoint\": " << (byteExact ? "true" : "false") << ",\n"
      << "  \"finalSimTick\": " << cB.native.tick << ",\n"
      << "  \"finalScenarioTick\": " << sessB.runner().elapsedTicks() << ",\n"
      << "  \"finalOutcome\": \"" << missionOutcomeName(sessB.outcome()) << "\",\n"
      << "  \"savImport\": {"
      << "\"restoredWizards\":" << importReport.restoredWizards
      << ",\"restoredCreatures\":" << importReport.restoredCreatures
      << ",\"restoredWorldObjects\":" << importReport.restoredWorldObjects
      << ",\"restoredPortals\":" << importReport.restoredPortals
      << ",\"restoredOpenDoors\":" << importReport.restoredOpenDoors
      << ",\"restoredCompletedEvents\":" << importReport.restoredCompletedEvents
      << ",\"restoredActiveEvents\":" << importReport.restoredActiveEvents
      << ",\"restoredInventoryItems\":" << importReport.restoredInventoryItems
      << ",\"restoredDiplomacyPairs\":" << importReport.restoredDiplomacyPairs
      << "},\n"
      << "  \"diffs\": [";
  for (std::size_t i = 0; i < diffs.size(); ++i) {
    if (i) *os << ", ";
    *os << "\"" << jsonEscape(diffs[i]) << "\"";
  }
  *os << "]\n}\n";
  return ok ? 0 : 1;
}

int runQuickBattleDump(const fs::path &install,
                       unsigned regionId,
                       unsigned wizardCount,
                       unsigned mana,
                       unsigned health,
                       unsigned pops,
                       unsigned manaSprites,
                       unsigned artefacts,
                       unsigned controlLimit,
                       unsigned magicItems,
                       unsigned lives,
                       unsigned gameTime,
                       const std::array<unsigned, 4> &handicaps,
                       bool sp1Balance,
                       std::optional<unsigned> manaSpriteRegenRateOverride,
                       const fs::path &commandsPath,
                       unsigned seed,
                       unsigned ticks,
                       bool pe32OwnerBrainLockstep,
                       bool pe32OwnerBrainTrace,
                       const fs::path &outPath) {
  enc::RealmBattleRequest req;
  req.realm = "Multiplayer";
  req.regionId = regionId;
  req.regionSeed = seed;
  req.summonRoster = enc::allCreatureSpecies();
  req.poolCapacity = std::clamp(
      std::max<unsigned>(64u, wizardCount * std::max<unsigned>(8u, controlLimit) + wizardCount),
      32u, 120u);
  req.startingMana = mana;
  req.difficulty = 0u; // Exact Chaos.exe SinglePlayer Quick Battle default difficulty (0 = Initiate).
  req.humanPlayer = true;
  req.powerPointsOnly = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.playerControlLimit = controlLimit;
  req.playerMaxHealth = health;
  req.quickBattlePlacesOfPower = pops;
  req.quickBattleManaSprites = manaSprites;
  req.quickBattleArtefacts = artefacts;
  req.quickBattleHealth = health;
  req.quickBattleControlLimit = controlLimit;
  req.quickBattleLives = lives;
  req.quickBattleGameTime = gameTime;
  req.quickBattleMagicItems = magicItems;
  std::array<unsigned, 8> hc8{};
  for (std::size_t i = 0; i < 4; ++i)
    hc8[i] = handicaps[i];
  req.quickBattleHandicaps = hc8;
  req.quickBattleNoInitialGuards = true;
  req.sp1Balance = sp1Balance;
  req.enablePe32DualOwnerBrain = pe32OwnerBrainLockstep;
  req.talismans = (magicItems > 0u) ? std::array<unsigned, 3>{3u, 3u, 3u}
                                    : std::array<unsigned, 3>{0u, 0u, 0u};
  req.wizards.reserve(wizardCount);
  for (unsigned w = 0; w < wizardCount; ++w) {
    enc::WizardSlotSpec ws;
    ws.human = (w == 0u);
    ws.team = w;
    ws.useAuthenticSpellbook = false;
    req.wizards.push_back(std::move(ws));
  }

  const auto blob = enc::loadRealmBattleInputs(install, req);
  auto profile = enc::decodeInputs(blob);
  if (pe32OwnerBrainLockstep)
    enc::enablePe32DualOwnerBrain(profile, pe32OwnerBrainTrace);
  if (manaSpriteRegenRateOverride && *manaSpriteRegenRateOverride > 0u)
    profile.manaSpriteRegenRate = *manaSpriteRegenRateOverride;
  auto live = enc::createLive(profile, seed);
  std::vector<ScriptCmd> cmds;
  if (!commandsPath.empty())
    cmds = loadCommandFile(commandsPath);
  const auto &c0 = live.continuation();

  const auto popCells = collectPowerPoints(c0, profile);

  // Load optional Realms/Multiplayer/MultiplayerScript<regionId>.CFG so Channel 40
  // (doorTrapPortalStates) matches Chaos.exe EventManager::LoadScript (0x0055aa49).
  std::optional<assets::ScenarioScript> qbScript;
  {
    const fs::path mpDir = install / "Realms" / "Multiplayer";
    const std::string wantName = "multiplayerscript" + std::to_string(regionId) + ".cfg";
    std::error_code ec;
    if (fs::exists(mpDir, ec) && fs::is_directory(mpDir, ec)) {
      for (const auto &entry : fs::directory_iterator(mpDir, ec)) {
        if (!entry.is_regular_file(ec))
          continue;
        std::string fn = entry.path().filename().string();
        std::transform(fn.begin(), fn.end(), fn.begin(),
                       [](unsigned char ch) { return char(std::tolower(ch)); });
        if (fn == wantName) {
          std::ifstream sf(entry.path(), std::ios::binary);
          if (sf) {
            std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(sf)),
                                            std::istreambuf_iterator<char>());
            auto decoded = assets::decodeScenarioScript(bytes);
            if (std::holds_alternative<assets::ScenarioScript>(decoded))
              qbScript = std::move(std::get<assets::ScenarioScript>(decoded));
          }
          break;
        }
      }
    }
  }

  auto writeObjList = [&](std::ostream &os, const cs::Continuation &cont) {
    os << "[";
    bool first = true;
    for (std::size_t idx = 0; idx < cont.native.worldObjects.size(); ++idx) {
      const auto &wo = cont.native.worldObjects[idx];
      if (!wo.active)
        continue;
      if (!first) os << ",";
      first = false;
      os << "{\"slot\":" << idx
         << ",\"objectId\":" << wo.objectType
         << ",\"cell\":[" << wo.position.x << "," << wo.position.y << "," << wo.position.z << "]"
         << ",\"magnitude\":" << wo.magnitude << "}";
    }
    os << "]";
  };

  auto isRealControllerWizard = [](const cs::Continuation &cont, unsigned slot) -> bool {
    const auto &a = cont.world.creatures[slot];
    if (!cs::model::isWizardKind(a.ai.kind) || a.block7c != 0u)
      return false;
    if (!cont.native.wizards)
      return true;
    for (const auto &ctrl : cont.native.wizards->controllers) {
      if (ctrl.actor == slot)
        return true;
    }
    return false;
  };

  auto writeWizList = [&](std::ostream &os, const cs::Continuation &cont) {
    os << "[";
    bool first = true;
    for (unsigned slot = 0; slot < cont.world.creatures.size(); ++slot) {
      const auto &a = cont.world.creatures[slot];
      if (!a.ai.active || !isRealControllerWizard(cont, slot))
        continue;
      std::uint32_t manaFp8 = 0u;
      std::uint32_t maxMana = 0u;
      unsigned ctrlLim = 0u;
      if (cont.native.wizards) {
        if (slot < cont.native.wizards->admission.resource.size())
          manaFp8 = cont.native.wizards->admission.resource[slot];
        for (const auto &ctrl : cont.native.wizards->controllers) {
          if (ctrl.actor == slot) {
            maxMana = ctrl.maximumMana;
            ctrlLim = ctrl.spellbook.controlLimit;
            break;
          }
        }
      }
      bool onPop = false;
      for (const auto &pt : popCells) {
        if (pt.x == a.ai.position.x && pt.y == a.ai.position.y && pt.z == a.ai.position.z) {
          onPop = true;
          break;
        }
      }
      if (!first) os << ",";
      first = false;
      os << "{\"slot\":" << slot
         << ",\"owner\":" << a.ai.owner
         << ",\"hp\":" << a.ai.health
         << ",\"maxHealth\":" << a.ai.maximumHealth
         << ",\"manaFp8\":" << manaFp8
         << ",\"maxMana\":" << maxMana
         << ",\"controlLimit\":" << ctrlLim
         << ",\"onPoP\":" << (onPop ? 1 : 0)
         << ",\"cell\":[" << a.ai.position.x << "," << a.ai.position.y << "," << a.ai.position.z << "]}";
    }
    os << "]";
  };

  auto countActiveCreatures = [](const cs::Continuation &cont) -> unsigned {
    unsigned n = 0;
    for (const auto &a : cont.world.creatures)
      if (a.ai.active) ++n;
    return n;
  };
  auto countActiveObjects = [](const cs::Continuation &cont) -> unsigned {
    unsigned n = 0;
    for (const auto &wo : cont.native.worldObjects)
      if (wo.active) ++n;
    return n;
  };

  // Load SP1-aware spell/creature stats for init comparison
  auto spellsCfg = loadEncryptedCfg(install, "CFG/Encrypted/spells.cfg");
  auto creatureCfg = loadEncryptedCfg(install, "CFG/Encrypted/creature.cfg");
  if (sp1Balance) {
    assets::applySp1SpellBalance(spellsCfg);
    assets::applySp1CreatureBalance(creatureCfg);
  }
  auto cfgInt = [](const assets::Config &cfg, const std::string &sec, const char *key, int fb) {
    if (const auto *v = cfg.find(sec, key); v && !v->empty()) {
      try { return std::stoi(*v); } catch (...) {}
    }
    return fb;
  };

  // Sample Quick Battle magic items via exact PE32 weighted sampling
  auto mitemsCfg = loadEncryptedCfg(install, "CFG/Encrypted/mitems.cfg");
  auto mitemEntries = game::canonicalPe32QuickBattleMitemTable();
  for (std::size_t idx = 0; idx < mitemEntries.size(); ++idx) {
    const std::string sec = "Item_" + std::to_string(idx);
    const int wt = cfgInt(mitemsCfg, sec, "SelectionWeight",
                          static_cast<int>(mitemEntries[idx].selectionWeight));
    mitemEntries[idx].selectionWeight = std::clamp(wt, 0, 100);
    const std::array<const char *, 3> keys = {"LawSpell", "NeutralSpell", "ChaosSpell"};
    for (std::size_t a = 0; a < 3; ++a) {
      const int rawSid = cfgInt(mitemsCfg, sec, keys[a], 92);
      const std::uint32_t sid = (rawSid < 0 || rawSid >= 92) ? 92u : static_cast<std::uint32_t>(rawSid);
      mitemEntries[idx].spellIds[a] = sid;
      if (sid < game::kPe32MitemNoSpellSentinel) {
        const int mc = cfgInt(spellsCfg, "SPELL_" + std::to_string(sid), "ManaCost", 0);
        mitemEntries[idx].spellManaCosts[a] = mc > 0 ? static_cast<unsigned>(mc) : 0u;
      } else {
        mitemEntries[idx].spellManaCosts[a] = 0u;
      }
    }
  }
  std::uint32_t mRng = seed != 0u ? seed : 0x6d6e6d31u;
  const auto mSampled = game::pe32SampleQuickBattleMagicItems(
      mitemEntries, static_cast<std::int32_t>(magicItems), mana,
      [&]() { mRng = mRng * 1664525u + 1013904223u; return mRng; });

  std::ofstream fout;
  std::ostream *os = &std::cout;
  if (!outPath.empty()) {
    fs::create_directories(outPath.parent_path());
    fout.open(outPath);
    if (!fout)
      throw std::runtime_error("Cannot open output file: " + outPath.string());
    os = &fout;
  }

  *os << "{\n";
  *os << "  \"mode\": \"quick-battle\",\n";
  *os << "  \"regionId\": " << regionId << ",\n";
  *os << "  \"sp1Balance\": " << (sp1Balance ? "true" : "false") << ",\n";
  *os << "  \"pe32OwnerBrainLockstep\": " << (pe32OwnerBrainLockstep ? "true" : "false") << ",\n";
  *os << "  \"header\": {"
      << "\"mapDims\":[" << c0.world.dimensions.x << "," << c0.world.dimensions.y << "," << c0.world.dimensions.z << "]"
      << ",\"popCount\":" << popCells.size()
      << ",\"activeCreatures\":" << countActiveCreatures(c0)
      << ",\"activeWorldObjects\":" << countActiveObjects(c0)
      << ",\"manaSpriteRespawnCellCount\":" << c0.native.manaSpriteRespawnCells.size()
      << ",\"activeManaSpriteCount\":" << c0.native.activeManaSpriteCount
      << "},\n";
  *os << "  \"pops\": [";
  for (std::size_t i = 0; i < popCells.size(); ++i) {
    if (i) *os << ",";
    *os << "[" << popCells[i].x << "," << popCells[i].y << "," << popCells[i].z << "]";
  }
  *os << "],\n";
  *os << "  \"wizards\": ";
  writeWizList(*os, c0);
  *os << ",\n";
  *os << "  \"worldObjects\": ";
  writeObjList(*os, c0);
  *os << ",\n";
  *os << "  \"sampledIngredients\": [";
  for (std::size_t i = 0; i < mSampled.pickedIds.size(); ++i) {
    if (i) *os << ",";
    *os << mSampled.pickedIds[i];
  }
  *os << "],\n";
  *os << "  \"spellDefs\": [";
  for (unsigned sid = 0; sid <= 102; ++sid) {
    if (sid) *os << ",";
    const std::string sec = "SPELL_" + std::to_string(sid);
    *os << "{\"spellId\":" << sid
        << ",\"manaCost\":" << cfgInt(spellsCfg, sec, "ManaCost", 0)
        << ",\"damage\":" << cfgInt(spellsCfg, sec, "Damage", 0)
        << ",\"duration\":" << cfgInt(spellsCfg, sec, "Duration", 0)
        << ",\"spellStrength\":" << cfgInt(spellsCfg, sec, "SpellStrength", 0)
        << ",\"range\":" << cfgInt(spellsCfg, sec, "Range", 0)
        << "}";
  }
  *os << "],\n";
  *os << "  \"creatureDefs\": [";
  for (unsigned sp = 0; sp <= 23; ++sp) {
    if (sp) *os << ",";
    unsigned hp = 0u;
    if (const auto it = profile.dynamicSpecies.find(sp); it != profile.dynamicSpecies.end()) {
      hp = it->second.maximumHealth;
    } else {
      const std::string sec = "CREATURE_" + std::to_string(sp);
      hp = unsigned(std::clamp(cfgInt(creatureCfg, sec, "Health", 0), 0, 500));
    }
    *os << "{\"species\":" << sp << ",\"health\":" << hp << "}";
  }
  *os << "],\n";

  auto writeCreatureList = [&](std::ostream &os, const cs::Continuation &cont) {
    os << "[";
    bool first = true;
    for (unsigned slot = 0; slot < cont.world.creatures.size(); ++slot) {
      const auto &a = cont.world.creatures[slot];
      if (!a.ai.active || a.ai.health == 0u)
        continue;
      const bool isWiz = isRealControllerWizard(cont, slot);
      std::uint32_t manaFp8 = 0u;
      if (isWiz && cont.native.wizards &&
          slot < cont.native.wizards->admission.resource.size()) {
        manaFp8 = cont.native.wizards->admission.resource[slot];
      }
      bool onPop = false;
      for (const auto &pt : popCells) {
        if (pt.x == a.ai.position.x && pt.y == a.ai.position.y &&
            std::abs(pt.z - a.ai.position.z) <= 1) {
          onPop = true;
          break;
        }
      }
      if (!first) os << ",";
      first = false;
      os << "{\"slot\":" << slot
         << ",\"owner\":" << a.ai.owner
         << ",\"species\":" << a.ai.type
         << ",\"isWizard\":" << (isWiz ? "true" : "false")
         << ",\"hp\":" << a.ai.health
         << ",\"manaFp8\":" << manaFp8
         << ",\"onPoP\":" << (onPop ? 1 : 0)
         << ",\"behavior\":" << a.ai.behavior
         << ",\"action\":" << a.ai.action
         << ",\"cell\":[" << a.ai.position.x << "," << a.ai.position.y << "," << a.ai.position.z << "]}";
    }
    os << "]";
  };

  struct QbPlayerSnapshot {
    bool valid = false;
    unsigned remainingLives = 0u;
    unsigned invManaSprites = 0u;
    bool alive = false;
    bool qbEnded = false;
    std::int32_t score = 0;
    unsigned kills = 0u;
    unsigned deaths = 0u;
    unsigned respawnTimerTicks = 0u;
    unsigned wizHp = 0u;
    unsigned activeManaSprites = 0u;
  };
  std::array<QbPlayerSnapshot, 4> prevQb{};
  std::ostringstream qbStatesJson;
  bool firstQbState = true;
  std::ostringstream qbTerrainHashesJson;
  bool firstQbTerrainHash = true;
  std::ostringstream qbWizardStatesJson;
  bool firstQbWizardState = true;
  std::ostringstream qbCampaignStatesJson;
  bool firstQbCampaignState = true;
  std::ostringstream qbDiplomacyStatesJson;
  bool firstQbDiplomacyState = true;
  std::ostringstream qbDangerHashesJson;
  bool firstQbDangerHash = true;
  std::ostringstream qbMagicMistHashesJson;
  bool firstQbMagicMistHash = true;
  std::ostringstream qbPopTimersHashesJson;
  bool firstQbPopTimersHash = true;
  std::ostringstream qbEffectPoolHashesJson;
  bool firstQbEffectPoolHash = true;
  std::ostringstream qbDoorTrapPortalJson;
  bool firstQbDoorTrapPortal = true;
  std::ostringstream qbOrderRouteHashesJson;
  bool firstQbOrderRouteHash = true;
  std::ostringstream qbOwnerBrainHashesJson;
  bool firstQbOwnerBrainHash = true;

  auto qbFnv1a32Byte = [](std::uint32_t h, std::uint8_t b) -> std::uint32_t {
    return (h ^ static_cast<std::uint32_t>(b)) * 16777619u;
  };
  auto qbFnv1a32U32 = [&](std::uint32_t h, std::uint32_t v) -> std::uint32_t {
    h = qbFnv1a32Byte(h, static_cast<std::uint8_t>(v & 0xffu));
    h = qbFnv1a32Byte(h, static_cast<std::uint8_t>((v >> 8u) & 0xffu));
    h = qbFnv1a32Byte(h, static_cast<std::uint8_t>((v >> 16u) & 0xffu));
    h = qbFnv1a32Byte(h, static_cast<std::uint8_t>((v >> 24u) & 0xffu));
    return h;
  };

  auto emitQbOracleChannels = [&](unsigned tick, const cs::Continuation &ct) {
    // 1. 3D terrain grid checksum (matching ORACLE_REC_TERRAIN_HASH)
    const auto dims = ct.world.dimensions;
    const std::size_t totalCells =
        static_cast<std::size_t>(std::max(0, dims.x)) *
        static_cast<std::size_t>(std::max(0, dims.y)) *
        static_cast<std::size_t>(std::max(0, dims.z));
    std::uint32_t terrainHash = 2166136261u;
    std::uint32_t rawHash = 2166136261u;
    unsigned nonEmptyCells = 0u;
    unsigned flaggedCells = 0u;
    std::uint32_t kindSum = 0u;
    constexpr std::uint32_t kTrackedTerrainFlags = 0x41b4u;
    constexpr std::uint32_t kAnimTileFlag = 0x0008u;
    constexpr std::uint32_t kTerrainPackMask = kTrackedTerrainFlags | kAnimTileFlag;
    const auto &terrainDefs = profile.native.terrain;
    for (std::size_t idx = 0u; idx < totalCells && idx < ct.native.cells.size(); ++idx) {
      const auto &cell = ct.native.cells[idx];
      const std::uint32_t kind = static_cast<std::uint32_t>(cell.kind);
      const std::uint32_t flags10 = static_cast<std::uint32_t>(cell.flags);
      const std::uint32_t trackedFlags = flags10 & kTrackedTerrainFlags;
      std::uint32_t canonKind = kind;
      if (kind != 0u) {
        ++nonEmptyCells;
        const std::uint32_t cls94 =
            (kind < terrainDefs.size())
                ? static_cast<std::uint32_t>(terrainDefs[kind].classification_94)
                : 0u;
        if ((flags10 & kAnimTileFlag) != 0u || cls94 == 16u) {
          canonKind = 0x8000u | (cls94 & 0x7fffu);
        }
      }
      if (trackedFlags != 0u)
        ++flaggedCells;
      kindSum += canonKind;
      terrainHash = qbFnv1a32U32(terrainHash, (canonKind & 0xffffu) | (trackedFlags << 16u));
      rawHash = qbFnv1a32U32(rawHash, (kind & 0xffffu) | ((flags10 & kTerrainPackMask) << 16u));
    }
    char thBuf[16];
    char rhBuf[16];
    std::snprintf(thBuf, sizeof(thBuf), "0x%08x", terrainHash);
    std::snprintf(rhBuf, sizeof(rhBuf), "0x%08x", rawHash);
    if (!firstQbTerrainHash) qbTerrainHashesJson << ",\n";
    firstQbTerrainHash = false;
    qbTerrainHashesJson << "    {\"tick\":" << tick
                        << ",\"terrainHash\":\"" << thBuf << "\""
                        << ",\"rawKindHash\":\"" << rhBuf << "\""
                        << ",\"nonEmptyCells\":" << nonEmptyCells
                        << ",\"flaggedCells\":" << flaggedCells
                        << ",\"kindSum\":" << kindSum
                        << ",\"mapDims\":[" << dims.x << "," << dims.y << "," << dims.z << "]"
                        << ",\"mutatedThisTick\":0}";

    // 2. Wizard state & campaign state (matching ORACLE_REC_WIZARD_STATE & ORACLE_REC_CAMPAIGN_STATE)
    const int worldBalancePe32 =
        ct.native.wizards
            ? static_cast<int>(static_cast<std::int32_t>(
                  ct.native.wizards->admission.resourceCounter))
            : 0;
    if (ct.native.wizards) {
      for (std::size_t ci = 0u; ci < ct.native.wizards->controllers.size(); ++ci) {
        const auto &ctrl = ct.native.wizards->controllers[ci];
        const unsigned actorSlot = ctrl.actor;
        if (actorSlot >= ct.world.creatures.size())
          continue;
        const auto &wa = ct.world.creatures[actorSlot];
        const int own = wa.ai.owner;
        if (own < 0 || own >= 8)
          continue;
        const bool actorActive = wa.ai.active;
        if (!actorActive && own != 0)
          continue;
        unsigned rangedCdRem = 0u;
        unsigned actionCd = 0u;
        unsigned painCd = 0u;
        if (actorActive) {
          // Native reuses execution.rangedDeadline for the Scythian Bow turret scan/draw
          // timer on non-ranged actors (wizards), whereas Chaos.exe keeps that timer on the
          // hovering ET 51/52 effect object and leaves Creature[wizard]+0x160 at 0.
          if (wa.ai.ranged != 0 && actorSlot < ct.execution.size() &&
              ct.execution[actorSlot].rangedDeadline > ct.native.tick) {
            rangedCdRem = ct.execution[actorSlot].rangedDeadline - ct.native.tick;
          }
          actionCd = static_cast<unsigned>(std::clamp(wa.cooldown, 0, 255));
          if (actorSlot < ct.maintenance.size())
            painCd = std::min(255u, ct.maintenance[actorSlot].timer660);
        }
        std::array<std::uint8_t, 13> spellBits{};
        unsigned uniqueSpells = 0u;
        for (unsigned sp = 0u; sp < 104u; ++sp) {
          if (ctrl.learned[sp]) {
            spellBits[sp >> 3u] |= static_cast<std::uint8_t>(1u << (sp & 7u));
            ++uniqueSpells;
          }
        }
        std::uint32_t spellsHash = 2166136261u;
        for (std::uint8_t b : spellBits)
          spellsHash = qbFnv1a32Byte(spellsHash, b);
        std::uint32_t ingMask = 0u;
        for (unsigned id = 0u; id < 21u; ++id) {
          if (ctrl.spellbook.ingredients[id] > 0u)
            ingMask |= (1u << id);
        }
        const unsigned talLaw = std::min(7u, ctrl.spellbook.talismanCounts[0]);
        const unsigned talNeu = std::min(7u, ctrl.spellbook.talismanCounts[1]);
        const unsigned talCha = std::min(7u, ctrl.spellbook.talismanCounts[2]);
        const bool hasSpellbox =
            (own == 0) &&
            (ctrl.spellbook.enabled &&
             (talLaw > 0u || talNeu > 0u || talCha > 0u || ingMask != 0u));
        std::uint32_t talismanSlotsHash = 0u;
        if (hasSpellbox) {
          talismanSlotsHash = 2166136261u;
          for (std::size_t si = 0u; si < 63u; ++si) {
            const int v = ctrl.spellbook.assignments[si];
            const std::uint32_t norm =
                (v >= 0 && v < 21) ? static_cast<std::uint32_t>(v) : 0xffffffffu;
            talismanSlotsHash = qbFnv1a32U32(talismanSlotsHash, norm);
          }
        }
        char shBuf[16];
        char tshBuf[16];
        std::snprintf(shBuf, sizeof(shBuf), "0x%08x", spellsHash);
        std::snprintf(tshBuf, sizeof(tshBuf), "0x%08x", talismanSlotsHash);
        if (!firstQbWizardState) qbWizardStatesJson << ",\n";
        firstQbWizardState = false;
        qbWizardStatesJson << "    {\"tick\":" << tick
                           << ",\"owner\":" << own
                           << ",\"wizSlot\":" << (actorActive ? int(actorSlot) : -1)
                           << ",\"unlockedSpellCount\":" << std::min(255u, uniqueSpells)
                           << ",\"controlLimit\":" << std::min(255u, ctrl.spellbook.controlLimit)
                           << ",\"spellsHash\":\"" << shBuf << "\""
                           << ",\"ingredientMask\":" << ingMask
                           << ",\"talismanCounts\":[" << talLaw << "," << talNeu << "," << talCha << "]"
                           << ",\"hasSpellbox\":" << (hasSpellbox ? "true" : "false")
                           << ",\"talismanSlotsHash\":\"" << tshBuf << "\""
                           << ",\"wizardXp\":0"
                           << ",\"rangedCooldownRem\":" << std::min(65535u, rangedCdRem)
                           << ",\"actionCooldown\":" << actionCd
                           << ",\"painCooldown\":" << painCd
                           << "}";
      }
    }

    std::uint32_t flagsHash = 2166136261u;
    for (int fi = 0; fi < 60; ++fi)
      flagsHash = qbFnv1a32Byte(flagsHash, 0u);
    std::uint32_t regionsHash = 2166136261u;
    for (int ri = 0; ri < 44; ++ri)
      regionsHash = qbFnv1a32Byte(regionsHash, 0u);
    char fhBuf[16];
    char rghBuf[16];
    std::snprintf(fhBuf, sizeof(fhBuf), "0x%08x", flagsHash);
    std::snprintf(rghBuf, sizeof(rghBuf), "0x%08x", regionsHash);
    if (!firstQbCampaignState) qbCampaignStatesJson << ",\n";
    firstQbCampaignState = false;
    qbCampaignStatesJson << "    {\"tick\":" << tick
                         << ",\"ratingMax\":0"
                         << ",\"ratingEarned\":0"
                         << ",\"campaignFlagsHash\":\"" << fhBuf << "\""
                         << ",\"completedRegionsHash\":\"" << rghBuf << "\""
                         << ",\"worldBalance\":" << worldBalancePe32
                         << ",\"regionId\":" << regionId
                         << ",\"difficulty\":0"
                         << ",\"gameMode\":1"
                         << ",\"activeFlagsCount\":0"
                         << ",\"completedRegionsCount\":0"
                         << ",\"realmCode\":2}";

    // 3. 8x8 diplomacy matrix & regional danger checksums
    std::uint64_t friendlyMask = 0u;
    std::uint64_t canViewMask = 0u;
    std::uint32_t lockedHash = 2166136261u;
    std::uint32_t dmgHash = 2166136261u;
    std::uint32_t activeOwnersMask = 0u;
    for (unsigned o = 0u; o < 8u; ++o) {
      const bool activeA = (o < wizardCount);
      if (activeA)
        activeOwnersMask |= (1u << o);
      for (unsigned k = 0u; k < 8u; ++k) {
        const bool bothActive = activeA && (k < wizardCount);
        std::uint8_t fr = 0u;
        std::uint8_t vw = 0u;
        std::uint32_t dmg = 0u;
        if (bothActive) {
          fr = (ct.world.relation[o][k] != 0) ? 1u : 0u;
          if (ct.native.ownerVisibility) {
            vw = (ct.native.ownerVisibility->sharing[o][k] != 0) ? 1u : 0u;
          } else {
            vw = (o == k) ? 1u : 0u;
          }
          if (ct.native.wizards)
            dmg = ct.native.wizards->friendlyDamage[o][k];
        }
        if (fr)
          friendlyMask |= (std::uint64_t(1u) << (o * 8u + k));
        if (vw)
          canViewMask |= (std::uint64_t(1u) << (o * 8u + k));
        lockedHash = qbFnv1a32Byte(lockedHash, 0u);
        dmgHash = qbFnv1a32U32(dmgHash, dmg);
      }
    }
    char fmBuf[24];
    char vmBuf[24];
    char lhBuf[16];
    char dmBuf[16];
    std::snprintf(fmBuf, sizeof(fmBuf), "0x%016llx", static_cast<unsigned long long>(friendlyMask));
    std::snprintf(vmBuf, sizeof(vmBuf), "0x%016llx", static_cast<unsigned long long>(canViewMask));
    std::snprintf(lhBuf, sizeof(lhBuf), "0x%08x", lockedHash);
    std::snprintf(dmBuf, sizeof(dmBuf), "0x%06x", dmgHash & 0x00ffffffu);
    if (!firstQbDiplomacyState) qbDiplomacyStatesJson << ",\n";
    firstQbDiplomacyState = false;
    qbDiplomacyStatesJson << "    {\"tick\":" << tick
                          << ",\"friendlyMask\":\"" << fmBuf << "\""
                          << ",\"canViewMask\":\"" << vmBuf << "\""
                          << ",\"allianceLockedHash\":\"" << lhBuf << "\""
                          << ",\"activeOwnersMask\":" << activeOwnersMask
                          << ",\"friendlyDmgHash24\":\"" << dmBuf << "\""
                          << "}";

    const auto &regions = ct.native.regions;
    const unsigned regCnt = static_cast<unsigned>(std::min<std::size_t>(regions.size(), 4096u));
    std::uint32_t dangerHash = 0u;
    std::uint32_t deductHash = 0u;
    unsigned nzDangerRegs = 0u;
    unsigned nzDeductRegs = 0u;
    unsigned nzBaseRegs = 0u;
    if (regCnt > 0u) {
      dangerHash = 2166136261u;
      deductHash = 2166136261u;
      for (unsigned r = 0u; r < regCnt; ++r) {
        const auto &reg = regions[r];
        unsigned anyD = 0u;
        unsigned anyK = 0u;
        for (unsigned o = 0u; o < 8u; ++o) {
          for (unsigned j = 0u; j < 7u; ++j) {
            const std::uint8_t dv = reg.danger[o][j];
            dangerHash = qbFnv1a32Byte(dangerHash, dv);
            if (dv != 0u) anyD = 1u;
            const std::uint8_t kv = reg.deductedDanger[o][j];
            deductHash = qbFnv1a32Byte(deductHash, kv);
            if (kv != 0u) anyK = 1u;
          }
        }
        dangerHash = qbFnv1a32Byte(dangerHash, reg.dangerBase);
        if (reg.dangerBase != 0u) {
          anyD = 1u;
          ++nzBaseRegs;
        }
        nzDangerRegs += anyD;
        nzDeductRegs += anyK;
      }
    }
    std::uint32_t dtHash = 2166136261u;
    std::uint32_t ktHash = 2166136261u;
    for (unsigned o = 0u; o < 8u; ++o) {
      std::uint32_t dTot = 0u;
      std::uint32_t kTot = 0u;
      if (ct.native.regionalDanger) {
        dTot = static_cast<std::uint32_t>(ct.native.regionalDanger->state.dangerTotals[o]);
        kTot = static_cast<std::uint32_t>(ct.native.regionalDanger->state.deductionTotals[o]);
      }
      dtHash = qbFnv1a32U32(dtHash, dTot);
      ktHash = qbFnv1a32U32(ktHash, kTot);
    }
    char dhBuf[16];
    char khBuf[16];
    char dthBuf[16];
    char kthBuf[16];
    std::snprintf(dhBuf, sizeof(dhBuf), "0x%08x", dangerHash);
    std::snprintf(khBuf, sizeof(khBuf), "0x%08x", deductHash);
    std::snprintf(dthBuf, sizeof(dthBuf), "0x%08x", dtHash);
    std::snprintf(kthBuf, sizeof(kthBuf), "0x%08x", ktHash);
    if (!firstQbDangerHash) qbDangerHashesJson << ",\n";
    firstQbDangerHash = false;
    qbDangerHashesJson << "    {\"tick\":" << tick
                       << ",\"dangerHash\":\"" << dhBuf << "\""
                       << ",\"deductionHash\":\"" << khBuf << "\""
                       << ",\"dangerTotalsHash\":\"" << dthBuf << "\""
                       << ",\"deductionTotalsHash\":\"" << kthBuf << "\""
                       << ",\"regionCount\":" << regCnt
                       << ",\"nonZeroDangerRegions\":" << nzDangerRegs
                       << ",\"nonZeroDeductRegions\":" << nzDeductRegs
                       << ",\"nonZeroBaseRegions\":" << nzBaseRegs
                       << "}";

    std::array<int, 8> qbIdentityOwners{0, 1, 2, 3, 4, 5, 6, 7};
    auto qbIdOwner = [](int o) -> int { return o; };
    appendMagicMistHashJson(qbMagicMistHashesJson, firstQbMagicMistHash, tick, ct);
    appendPopTimersHashJson(qbPopTimersHashesJson, firstQbPopTimersHash, tick, ct, profile,
                            qbIdentityOwners, qbIdOwner);
    appendEffectPoolHashJson(qbEffectPoolHashesJson, firstQbEffectPoolHash, tick, ct, nullptr);
    appendDoorTrapPortalJson(qbDoorTrapPortalJson, firstQbDoorTrapPortal, tick, ct, nullptr,
                             qbScript ? &*qbScript : nullptr);
    appendOrderRouteHashJson(qbOrderRouteHashesJson, firstQbOrderRouteHash, tick, ct, nullptr);
    appendOwnerBrainHashJson(qbOwnerBrainHashesJson, firstQbOwnerBrainHash, tick, ct, profile,
                             qbIdOwner);
  };

  auto recordQbPlayerStates = [&](unsigned tick, const cs::Continuation &ct) {
    if (!ct.native.wizards)
      return;
    const auto &ws = *ct.native.wizards;
    const auto out = enc::evaluateBattleOutcome(ct, 0);
    const bool qbEnded = (out.result != enc::BattleResult::ongoing);
    for (unsigned o = 0u; o < wizardCount && o < 4u; ++o) {
      QbPlayerSnapshot cur{};
      cur.valid = true;
      cur.qbEnded = qbEnded;
      cur.activeManaSprites = ct.native.activeManaSpriteCount;
      if (o < ws.quickBattleRuntimes.size()) {
        const auto &rt = ws.quickBattleRuntimes[o];
        cur.remainingLives = rt.remainingLives;
        cur.score = rt.score;
        cur.kills = rt.kills;
        cur.deaths = rt.deaths;
        cur.respawnTimerTicks = rt.respawnTimerTicks;
      }
      if (o < ws.controllers.size()) {
        const unsigned wSlot = ws.controllers[o].actor;
        if (wSlot < ct.world.creatures.size()) {
          const auto &wa = ct.world.creatures[wSlot];
          if (wa.ai.active && wa.ai.health > 0u) {
            cur.alive = true;
            cur.wizHp = wa.ai.health;
            for (const auto &item : wa.inventory) {
              if (item.available != 0u && item.kind == 19u)
                cur.invManaSprites += (item.count > 0u ? item.count : 1u);
            }
          }
        }
      }
      const auto &p = prevQb[o];
      if (!p.valid || p.remainingLives != cur.remainingLives ||
          p.invManaSprites != cur.invManaSprites || p.alive != cur.alive ||
          p.qbEnded != cur.qbEnded || p.score != cur.score ||
          p.kills != cur.kills || p.deaths != cur.deaths ||
          p.respawnTimerTicks != cur.respawnTimerTicks ||
          p.wizHp != cur.wizHp || p.activeManaSprites != cur.activeManaSprites) {
        prevQb[o] = cur;
        if (!firstQbState)
          qbStatesJson << ",\n";
        firstQbState = false;
        qbStatesJson << "    {\"tick\":" << tick
                     << ",\"owner\":" << o
                     << ",\"remainingLives\":" << cur.remainingLives
                     << ",\"invManaSprites\":" << cur.invManaSprites
                     << ",\"alive\":" << (cur.alive ? "true" : "false")
                     << ",\"qbEnded\":" << (cur.qbEnded ? "true" : "false")
                     << ",\"score\":" << cur.score
                     << ",\"kills\":" << cur.kills
                     << ",\"deaths\":" << cur.deaths
                     << ",\"respawnTimerTicks\":" << cur.respawnTimerTicks
                     << ",\"wizHp\":" << cur.wizHp
                     << ",\"activeManaSprites\":" << cur.activeManaSprites
                     << "}";
      }
    }
  };

  // Step ticks and record tick summaries
  *os << "  \"simSnapshots\": [\n";
  for (unsigned t = 1; t <= ticks; ++t) {
    // Dispatch pre-step commands (movement, give_item_owner, qb_expire_timer).
    for (const auto &cmd : cmds) {
      if (cmd.tick != t)
        continue;
      if (cmd.kind == "qb_expire_timer") {
        live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &) {
          if (c.native.wizards && !c.native.wizards->quickBattleTimeExpired)
            c.native.wizards->quickBattleRemainingTicks = 1u;
        });
        continue;
      }
      if (cmd.kind == "give_item_owner" && cmd.args.size() >= 2u) {
        const int targetOwner = cmd.args[0];
        const unsigned objId = unsigned(std::max(0, cmd.args[1]));
        live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &) {
          if (!c.native.wizards || targetOwner < 0 ||
              unsigned(targetOwner) >= c.native.wizards->controllers.size())
            return;
          const unsigned wSlot = c.native.wizards->controllers[unsigned(targetOwner)].actor;
          if (wSlot >= c.world.creatures.size())
            return;
          auto &wiz = c.world.creatures[wSlot];
          if (!wiz.ai.active || wiz.ai.health == 0u)
            return;
          const auto *spec = objId <= 122u ? profile.artifactCatalog.find(objId) : nullptr;
          unsigned mag = 1u;
          if (spec) {
            if (spec->manaRestore > 0) mag = unsigned(spec->manaRestore);
            else if (spec->durationTicks > 0) mag = unsigned(spec->durationTicks);
          }
          for (auto &slot : wiz.inventory) {
            if (!slot.available) {
              slot.kind = objId;
              slot.magnitude = mag;
              slot.count = 1u;
              slot.available = 1u;
              ++wiz.inventoryCount;
              break;
            }
          }
        });
        continue;
      }
      if ((cmd.kind != "move_item" && cmd.kind != "move_nearest_item") ||
          cmd.args.size() < 2u)
        continue;
      const unsigned actorSlot = unsigned(std::max(0, cmd.args[0]));
      const unsigned objId = unsigned(std::max(0, cmd.args[1]));
      live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
        if (actorSlot >= c.world.creatures.size())
          return;
        auto &actor = c.world.creatures[actorSlot];
        if (!actor.ai.active || actor.ai.health == 0u)
          return;
        const int mw = std::max(1, c.world.dimensions.x);
        const int mh = std::max(1, c.world.dimensions.y);
        int bestDist = INT32_MAX;
        std::optional<cs::model::Cell> bestCell;
        for (const auto &wo : c.native.worldObjects) {
          if (!wo.active || wo.objectType != objId)
            continue;
          int dx = std::abs(wo.position.x - actor.ai.position.x);
          dx = std::min(dx, mw - dx);
          int dy = std::abs(wo.position.y - actor.ai.position.y);
          dy = std::min(dy, mh - dy);
          const int d = dx + dy;
          if (d < bestDist) {
            bestDist = d;
            bestCell = wo.position;
          }
        }
        if (bestCell)
          commands.move(actor, *bestCell);
      });
    }
    (void)live.step();
    // Dispatch damage_owner after tick t's pre-systems so 50-tick respawn timer
    // starts counting on tick t+1 and respawns on exact tick t+50 (matching 0x00507822).
    for (const auto &cmd : cmds) {
      if (cmd.tick != t || cmd.kind != "damage_owner" || cmd.args.size() < 3u)
        continue;
      const int victimOwner = cmd.args[0];
      const int killerOwner = cmd.args[1];
      const int amount = std::max(1, cmd.args[2]);
      live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
        if (!c.native.wizards || victimOwner < 0 ||
            unsigned(victimOwner) >= c.native.wizards->controllers.size())
          return;
        const unsigned vSlot = c.native.wizards->controllers[unsigned(victimOwner)].actor;
        if (vSlot >= c.world.creatures.size())
          return;
        auto &victim = c.world.creatures[vSlot];
        if (!victim.ai.active || victim.ai.health == 0u)
          return;
        unsigned killerSlot = UINT32_MAX;
        if (killerOwner >= 0 &&
            unsigned(killerOwner) < c.native.wizards->controllers.size()) {
          killerSlot = c.native.wizards->controllers[unsigned(killerOwner)].actor;
        }
        auto fx = enc::consequences(profile)(c);
        fx.bindCommands(commands);
        fx.damage(victim, amount, killerOwner, killerSlot);
        cs::updateNativeWorldPlannerSources(c);
      });
    }
    const auto &ct = live.continuation();
    recordQbPlayerStates(t, ct);
    emitQbOracleChannels(t, ct);
    std::array<unsigned, 8> popByOwner{};
    unsigned totalOccPop = 0u;
    for (const auto &pt : popCells) {
      for (const auto &a : ct.world.creatures) {
        if (a.ai.active && a.ai.health > 0u && a.ai.owner >= 0 && a.ai.owner < 8 &&
            a.ai.position.x == pt.x && a.ai.position.y == pt.y &&
            std::abs(a.ai.position.z - pt.z) <= 1) {
          ++popByOwner[unsigned(a.ai.owner)];
          ++totalOccPop;
          break;
        }
      }
    }
    if (t > 1) *os << ",\n";
    *os << "    {\"tick\":" << t
        << ",\"activeCreatures\":" << countActiveCreatures(ct)
        << ",\"activeWorldObjects\":" << countActiveObjects(ct)
        << ",\"activeManaSpriteCount\":" << ct.native.activeManaSpriteCount
        << ",\"totalOccupiedPoP\":" << totalOccPop
        << ",\"popByOwner\":[";
    for (unsigned o = 0u; o < 8u; ++o) {
      if (o) *os << ",";
      *os << popByOwner[o];
    }
    *os << "],\"wizards\":";
    writeWizList(*os, ct);
    *os << ",\"creatures\":";
    writeCreatureList(*os, ct);
    *os << "}";
  }
  *os << "\n  ],\n";
  const auto endOutcome = enc::evaluateBattleOutcome(live.continuation(), 0);
  const char *outcomeStr = "ongoing";
  if (endOutcome.result == enc::BattleResult::victory) outcomeStr = "victory";
  else if (endOutcome.result == enc::BattleResult::defeat) outcomeStr = "defeat";
  else if (endOutcome.result == enc::BattleResult::draw) outcomeStr = "draw";
  *os << "  \"battleOutcome\": {\"result\":\"" << outcomeStr
      << "\",\"winningOwner\":" << endOutcome.winningOwner
      << ",\"livingWizards\":" << endOutcome.livingWizards << "},\n";
  *os << "  \"qbPlayerStates\": [\n" << qbStatesJson.str() << "\n  ],\n";
  *os << "  \"terrainHashes\": [\n" << qbTerrainHashesJson.str() << "\n  ],\n";
  *os << "  \"wizardStates\": [\n" << qbWizardStatesJson.str() << "\n  ],\n";
  *os << "  \"campaignStates\": [\n" << qbCampaignStatesJson.str() << "\n  ],\n";
  *os << "  \"diplomacyStates\": [\n" << qbDiplomacyStatesJson.str() << "\n  ],\n";
  *os << "  \"dangerHashes\": [\n" << qbDangerHashesJson.str() << "\n  ],\n";
  *os << "  \"magicMistHashes\": [\n" << qbMagicMistHashesJson.str() << "\n  ],\n";
  *os << "  \"popTimersHashes\": [\n" << qbPopTimersHashesJson.str() << "\n  ],\n";
  *os << "  \"effectPoolHashes\": [\n" << qbEffectPoolHashesJson.str() << "\n  ],\n";
  *os << "  \"doorTrapPortalStates\": [\n" << qbDoorTrapPortalJson.str() << "\n  ],\n";
  *os << "  \"orderRouteHashes\": [\n" << qbOrderRouteHashesJson.str() << "\n  ],\n";
  *os << "  \"ownerBrainHashes\": [\n" << qbOwnerBrainHashesJson.str() << "\n  ]\n}\n";
  return 0;
}

} // namespace

int main(int argc, char **argv) try {
  std::string mode;
  fs::path install;
  fs::path savPath;
  std::optional<unsigned> savBaseTick;
  std::string realm = "Celtic";
  std::int32_t regionId = 1;
  std::int32_t difficulty = 1;
  unsigned seed = 18u;
  unsigned qbWizards = 4u;
  unsigned qbMana = 120u;
  unsigned qbHealth = 400u;
  unsigned qbPops = 4u;
  unsigned qbManaSprites = 5u;
  unsigned qbArtefacts = 5u;
  unsigned qbControlLimit = 20u;
  unsigned qbMagicItems = 0u;
  unsigned qbLives = 1u;
  unsigned qbGameTime = 45u;
  std::array<unsigned, 4> qbHandicaps{0u, 0u, 0u, 0u};
  bool qbSp1 = false;
  std::optional<unsigned> qbManaSpriteRegenRate;
  std::optional<std::string> explicitRealm;
  std::optional<std::int32_t> explicitRegionId;
  std::optional<std::int32_t> explicitDifficulty;
  std::optional<unsigned> explicitSeed;
  unsigned dumpTick = 1u;
  unsigned ticks = 40u;
  unsigned stepA = 40u;
  unsigned stepB = 20u;
  bool chaosSpells = false;
  unsigned reloadEvery = 7u;
  unsigned chaosSeed = 20261224u;
  unsigned chaosWindup = 0u;
  unsigned commandDelayTicks = 0u;
  bool stopOnOutcome = false;
  bool respectTutorialDialogue = false;
  bool allRegions = false;
  fs::path scriptOverridePath;
  std::optional<std::string> playerWzdOverride;
  fs::path commandsPath;
  fs::path outPath;
  int fowSubTickOverride = -1;
  bool savContinuousCommands = false;
  bool pe32OwnerBrainLockstep = false;
  bool pe32OwnerBrainTrace = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--init-dump" && i + 1 < argc) {
      mode = "init-dump";
      install = argv[++i];
    } else if (arg == "--micro-diff" && i + 1 < argc) {
      mode = "micro-diff";
      install = argv[++i];
    } else if (arg == "--sav-replay" && i + 1 < argc) {
      mode = "sav-replay";
      install = argv[++i];
    } else if (arg == "--sav-roundtrip-stress" && i + 1 < argc) {
      mode = "sav-roundtrip-stress";
      install = argv[++i];
    } else if (arg == "--quick-battle" && i + 1 < argc) {
      mode = "quick-battle";
      install = argv[++i];
    } else if (arg == "--wizards" && i + 1 < argc) {
      qbWizards = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--mana" && i + 1 < argc) {
      qbMana = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--health" && i + 1 < argc) {
      qbHealth = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--pops" && i + 1 < argc) {
      qbPops = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--mana-sprites" && i + 1 < argc) {
      qbManaSprites = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--artefacts" && i + 1 < argc) {
      qbArtefacts = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--control-limit" && i + 1 < argc) {
      qbControlLimit = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--magic-items" && i + 1 < argc) {
      qbMagicItems = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--lives" && i + 1 < argc) {
      qbLives = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--game-time" && i + 1 < argc) {
      qbGameTime = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--handicaps" && i + 1 < argc) {
      std::string s = argv[++i];
      std::replace(s.begin(), s.end(), ',', ' ');
      std::istringstream iss(s);
      for (std::size_t k = 0; k < 4 && (iss >> qbHandicaps[k]); ++k) {}
    } else if (arg == "--sp1") {
      qbSp1 = true;
    } else if (arg == "--mana-sprite-regen-rate" && i + 1 < argc) {
      qbManaSpriteRegenRate = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--step-a" && i + 1 < argc) {
      stepA = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--step-b" && i + 1 < argc) {
      stepB = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--chaos-spells") {
      chaosSpells = true;
    } else if (arg == "--reload-every" && i + 1 < argc) {
      reloadEvery = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--chaos-seed" && i + 1 < argc) {
      chaosSeed = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--windup" && i + 1 < argc) {
      chaosWindup = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--sav" && i + 1 < argc) {
      savPath = argv[++i];
    } else if (arg == "--sav-base-tick" && i + 1 < argc) {
      savBaseTick = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--fow-subtick" && i + 1 < argc) {
      fowSubTickOverride = std::stoi(argv[++i]);
    } else if (arg == "--sav-continuous-commands") {
      savContinuousCommands = true;
    } else if (arg == "--pe32-ownerbrain-lockstep") {
      pe32OwnerBrainLockstep = true;
    } else if (arg == "--pe32-ownerbrain-trace") {
      pe32OwnerBrainTrace = true;
    } else if (arg == "--realm" && i + 1 < argc) {
      realm = argv[++i];
      explicitRealm = realm;
    } else if (arg == "--region" && i + 1 < argc) {
      regionId = std::stoi(argv[++i]);
      explicitRegionId = regionId;
    } else if (arg == "--difficulty" && i + 1 < argc) {
      difficulty = std::stoi(argv[++i]);
      explicitDifficulty = difficulty;
    } else if (arg == "--seed" && i + 1 < argc) {
      seed = static_cast<unsigned>(std::stoul(argv[++i]));
      explicitSeed = seed;
    } else if (arg == "--dump-tick" && i + 1 < argc) {
      dumpTick = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--ticks" && i + 1 < argc) {
      ticks = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--command-delay-ticks" && i + 1 < argc) {
      commandDelayTicks = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--stop-on-outcome") {
      stopOnOutcome = true;
    } else if (arg == "--respect-tutorial-dialogue") {
      respectTutorialDialogue = true;
    } else if (arg == "--all-regions") {
      allRegions = true;
    } else if (arg == "--script-override" && i + 1 < argc) {
      scriptOverridePath = argv[++i];
    } else if (arg == "--player-wzd" && i + 1 < argc) {
      playerWzdOverride = argv[++i];
    } else if (arg == "--commands" && i + 1 < argc) {
      commandsPath = argv[++i];
    } else if (arg == "--out" && i + 1 < argc) {
      outPath = argv[++i];
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  if (mode.empty() || install.empty() ||
      ((mode == "sav-replay" || mode == "sav-roundtrip-stress") && savPath.empty())) {
    std::cerr << "Usage:\n"
              << "  native-pe32-parity-dump --init-dump <install> [--realm R --region N | --all-regions] [--out file.json]\n"
              << "  native-pe32-parity-dump --micro-diff <install> --realm R --region N --seed S --ticks T [--commands cmd.txt] [--out file.json]\n"
              << "  native-pe32-parity-dump --sav-replay <install> --sav file.sav [--realm R --region N] [--ticks T] [--commands cmd.txt] [--out file.json]\n"
              << "  native-pe32-parity-dump --sav-roundtrip-stress <install> --sav file.sav [--realm R --region N] [--step-a 40] [--step-b 20] [--out file.json]\n";
    return 2;
  }

  std::optional<std::string> scriptOverride;
  if (!scriptOverridePath.empty()) {
    auto bytes = readWholeFile(scriptOverridePath);
    scriptOverride = std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  }

  if (mode == "quick-battle") {
    return runQuickBattleDump(install, unsigned(std::max(1, regionId)), qbWizards, qbMana,
                              qbHealth, qbPops, qbManaSprites, qbArtefacts, qbControlLimit,
                              qbMagicItems, qbLives, qbGameTime, qbHandicaps, qbSp1,
                              qbManaSpriteRegenRate, commandsPath, seed, ticks,
                              pe32OwnerBrainLockstep, pe32OwnerBrainTrace, outPath);
  }
  if (mode == "init-dump") {
    return runInitDump(install, realm, regionId, difficulty, seed, dumpTick,
                       allRegions, scriptOverride, outPath);
  }
  if (mode == "sav-replay") {
    return runSavReplay(install, savPath, explicitRealm, explicitRegionId, explicitDifficulty,
                        explicitSeed, ticks, commandDelayTicks, scriptOverride, commandsPath, outPath);
  }
  if (mode == "sav-roundtrip-stress") {
    return runSavRoundtripStress(install, savPath, explicitRealm, explicitRegionId,
                                 explicitDifficulty, explicitSeed, stepA, stepB,
                                 chaosSpells, reloadEvery, chaosSeed, chaosWindup, outPath);
  }
  return runMicroDiff(install, realm, regionId, difficulty, seed, ticks, commandDelayTicks,
                      stopOnOutcome, respectTutorialDialogue, scriptOverride, playerWzdOverride,
                      commandsPath, savPath, savBaseTick, fowSubTickOverride,
                      savContinuousCommands, pe32OwnerBrainLockstep, pe32OwnerBrainTrace,
                      outPath);
} catch (const std::exception &ex) {
  std::cerr << "native-pe32-parity-dump error: " << ex.what() << "\n";
  return 1;
}
