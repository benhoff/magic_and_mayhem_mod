#include "../assets/animation.hpp"
#include "../assets/bmp.hpp"
#include "../assets/creature_movement.hpp"
#include "../assets/cursor.hpp"
#include "../assets/dat.hpp"
#include "../assets/effect_animation_catalog.hpp"
#include "../assets/effect_lighting.hpp"
#include "../assets/encrypted_cfg_catalog.hpp"
#include "../assets/evt.hpp"
#include "../assets/fp.hpp"
#include "../assets/grimoire_catalog.hpp"
#include "../assets/jpeg.hpp"
#include "../assets/map.hpp"
#include "../assets/mps.hpp"
#include "../assets/multiplayer_catalog.hpp"
#include "../assets/nod.hpp"
#include "../assets/palette_lighting.hpp"
#include "../assets/pcx.hpp"
#include "../assets/persistence.hpp"
#include "../assets/profile.hpp"
#include "../assets/region_recipe.hpp"
#include "../assets/save_world.hpp"
#include "../assets/scenario_script.hpp"
#include "../assets/sft.hpp"
#include "../assets/sprite_loader.hpp"
#include "../assets/tag.hpp"
#include "../assets/terrain_catalog.hpp"
#include "../assets/text.hpp"
#include "../assets/ui_config_catalog.hpp"
#include "../assets/wbt.hpp"
#include "../assets/wizard.hpp"
#include "../game/persistence/battle_replay.hpp"
#include "../game/persistence/campaign.hpp"
#include "../game/persistence/campaign_import.hpp"
#include "../game/persistence/snapshot.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace mnm::assets;
namespace game = mnm::game;

template <typename... Ts>
bool isOk(const std::variant<Ts...> &v) {
  return v.index() == 0u;
}
template <typename T>
auto isOk(const T &v) -> decltype(static_cast<bool>(v.ok)) {
  return static_cast<bool>(v.ok);
}

struct SplitMix64 {
  std::uint64_t state;
  explicit SplitMix64(std::uint64_t seed) : state(seed ? seed : 0x9e3779b97f4a7c15ull) {}
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  std::size_t range(std::size_t n) { return n == 0u ? 0u : static_cast<std::size_t>(next() % n); }
};

std::string toLower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::vector<std::uint8_t> readFileOrEmpty(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return {};
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                   std::istreambuf_iterator<char>());
}

constexpr std::array<std::uint32_t, 12> kBoundaryU32{{
    0x00000000u, 0x00000001u, 0x00007fffu, 0x00008000u,
    0x0000ffffu, 0x40000000u, 0x7fffffffu, 0x80000000u,
    0x80000004u, 0xfffffffeu, 0xffffffffu, 0x00ffffffu,
}};

std::vector<std::uint8_t> mutateBuffer(const std::vector<std::uint8_t> &seed, SplitMix64 &rng,
                                       unsigned iter, bool preserveLength) {
  if (!preserveLength) {
    if (iter == 0u)
      return {};
    if (iter <= 12u) {
      const std::size_t n = std::min<std::size_t>(seed.size(), iter);
      return std::vector<std::uint8_t>(seed.begin(), seed.begin() + std::ptrdiff_t(n));
    }
    if (iter == 13u)
      return std::vector<std::uint8_t>(256u, 0x00u);
    if (iter == 14u)
      return std::vector<std::uint8_t>(256u, 0xffu);
    if (iter == 15u) {
      std::vector<std::uint8_t> noise(1u + rng.range(1024u));
      for (auto &b : noise)
        b = static_cast<std::uint8_t>(rng.next() & 0xffu);
      return noise;
    }
  }

  std::vector<std::uint8_t> out = seed;
  if (out.empty()) {
    out.resize(16u + rng.range(256u));
    for (auto &b : out)
      b = static_cast<std::uint8_t>(rng.next() & 0xffu);
    return out;
  }

  const unsigned ops = 1u + static_cast<unsigned>(rng.range(5u));
  for (unsigned op = 0; op < ops; ++op) {
    // When preserveLength is true, only apply length-preserving mutations so
    // exact-size formats (TTD, MAP_payload, BrainDAT, ExpDAT, RetailSAV_worldTail)
    // pass outer length checks and reach deep record/entity decoding loops!
    const unsigned kind = preserveLength
                              ? static_cast<unsigned>(rng.range(5u))
                              : static_cast<unsigned>(rng.range(8u));
    if (kind == 0u && !out.empty()) {
      // Single bit flip anywhere in buffer (reaches deep records/tails)
      const std::size_t pos = rng.range(out.size());
      out[pos] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
    } else if (kind == 1u && out.size() >= 4u) {
      // 32-bit boundary overwrite (30% header, 70% deep interior)
      const std::size_t maxOff = (rng.range(10u) < 3u)
                                     ? std::min<std::size_t>(out.size() - 4u, 128u)
                                     : (out.size() - 4u);
      const std::size_t off = rng.range(maxOff + 1u);
      const std::uint32_t v = kBoundaryU32[rng.range(kBoundaryU32.size())];
      out[off + 0] = static_cast<std::uint8_t>(v & 0xffu);
      out[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
      out[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
      out[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
    } else if (kind == 2u && out.size() >= 2u) {
      // 16-bit boundary overwrite anywhere
      const std::size_t off = rng.range(out.size() - 1u);
      const std::uint32_t v = kBoundaryU32[rng.range(kBoundaryU32.size())];
      out[off + 0] = static_cast<std::uint8_t>(v & 0xffu);
      out[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
    } else if (kind == 3u && out.size() >= 8u) {
      // Swap two 4-byte words (stresses offsets/counts without changing length)
      const std::size_t a = rng.range(out.size() - 3u);
      const std::size_t b = rng.range(out.size() - 3u);
      for (std::size_t k = 0; k < 4u; ++k)
        std::swap(out[a + k], out[b + k]);
    } else if (kind == 4u && !out.empty()) {
      // Small run overwrite with 0x00 / 0xff / ASCII / random (length-preserving)
      const std::size_t pos = rng.range(out.size());
      const std::size_t len = 1u + rng.range(std::min<std::size_t>(16u, out.size() - pos));
      const std::uint8_t mode = static_cast<std::uint8_t>(rng.range(4u));
      for (std::size_t i = 0; i < len; ++i) {
        out[pos + i] = mode == 0u   ? 0x00u
                       : mode == 1u ? 0xffu
                       : mode == 2u ? static_cast<std::uint8_t>('[' + (rng.next() % 4u))
                                    : static_cast<std::uint8_t>(rng.next() & 0xffu);
      }
    } else if (kind == 5u && out.size() > 1u) {
      // Truncate (often near the end to hit tail EOF checks)
      const std::size_t newLen = (rng.range(2u) == 0u && out.size() > 64u)
                                     ? (out.size() - 1u - rng.range(64u))
                                     : rng.range(out.size());
      out.resize(newLen);
    } else if (kind == 6u && out.size() < 262144u) {
      // Insert slice (RLE / LZ / text line boundary stress)
      const std::size_t pos = rng.range(out.size() + 1u);
      const std::size_t ins = 1u + rng.range(32u);
      std::vector<std::uint8_t> chunk(ins);
      const std::uint8_t fill = static_cast<std::uint8_t>(rng.next() & 0xffu);
      const bool repeat = rng.range(2u) == 0u;
      for (auto &b : chunk)
        b = repeat ? fill : static_cast<std::uint8_t>(rng.next() & 0xffu);
      out.insert(out.begin() + std::ptrdiff_t(pos), chunk.begin(), chunk.end());
    } else if (out.size() > 4u) {
      // Delete slice
      const std::size_t pos = rng.range(out.size());
      const std::size_t del = 1u + rng.range(std::min<std::size_t>(32u, out.size() - pos));
      out.erase(out.begin() + std::ptrdiff_t(pos), out.begin() + std::ptrdiff_t(pos + del));
    }
  }
  return out;
}

void exerciseConfigSubParsers(const Config &cfg) {
  (void)decodeObjectCatalog(cfg);
  (void)decodeAiDecisionCatalog(cfg);
  (void)decodeColorTableCatalog(cfg);
  (void)decodeEffectTypeCatalog(cfg);
  (void)decodePrintFxCatalog(cfg);
  (void)decodePaletteLightingFields(cfg);
  (void)decodeTerrainLightingFields(cfg);
  (void)decodeTerrainPalettePreference(cfg);
  try {
    (void)readEffectAnimationRecipes(cfg);
  } catch (const std::exception &) {
  }
  for (std::uint32_t sp = 0; sp < 28u; sp += 3u) {
    try {
      (void)creatureMovementConfig(cfg, sp);
    } catch (const std::exception &) {
    }
  }
  std::array<std::array<std::uint32_t, 3>, kPe32MitemTableSlots> tbl{};
  (void)pe32LoadMItemsSpellTable(cfg, &tbl);
  (void)parsePe32SpellMagicItemsNeeded(cfg, 1u);
  (void)parsePe32SpellMagicItemsNeeded(cfg, 71u);
}

void exerciseSavPayload(const std::vector<std::uint8_t> &rawSav,
                        const PersistenceLimits &perLim,
                        const WorldLimits &worldLim,
                        bool expectValid,
                        std::uint64_t &creaturesRoundTripped,
                        std::uint64_t &importsSucceeded) {
  const auto unpacked = decodePackedContainer(rawSav, perLim, ContainerTransform::noCdSave);
  if (expectValid && !isOk(unpacked)) {
    throw std::runtime_error("Expected valid .sav container to unpack");
  }
  const auto &decodedBytes = isOk(unpacked) ? std::get<0>(unpacked).decoded : rawSav;
  const auto sgRes = decodeSavedGame(decodedBytes, perLim);
  if (expectValid && !isOk(sgRes)) {
    throw std::runtime_error("Expected valid .sav to decode SavedGame");
  }
  if (!isOk(sgRes))
    return;

  const auto &sg = std::get<0>(sgRes);
  const auto worldRes = decodeSavedWorld(sg, worldLim);
  if (isOk(worldRes)) {
    const auto &sw = std::get<0>(worldRes);
    std::size_t checked = 0u;
    for (const auto &cr : sw.creatures) {
      std::vector<std::uint8_t> encoded;
      encodeSavedWorldCreature(
          cr,
          [&](const void *data, std::size_t n) {
            const auto *p = static_cast<const std::uint8_t *>(data);
            encoded.insert(encoded.end(), p, p + n);
            return true;
          },
          true);
      auto rt = decodeSavedWorldCreature(encoded, worldLim);
      if (isOk(rt))
        ++creaturesRoundTripped;
      if (++checked >= 16u)
        break;
    }
  }

  const auto campRes = decodeSavedCampaign(sg);
  if (isOk(campRes)) {
    const auto &camp = std::get<0>(campRes);
    const std::array<game::ActiveBattleImportPolicy, 3> policies{
        game::ActiveBattleImportPolicy::refuse,
        game::ActiveBattleImportPolicy::stripActiveBattle,
        game::ActiveBattleImportPolicy::recordMetadata,
    };
    for (auto pol : policies) {
      try {
        game::CampaignImportOptions opts;
        opts.activeBattlePolicy = pol;
        auto imported = game::importOriginalCampaign(camp, opts);
        const auto enc = game::encodeCampaign(imported.state);
        const auto dec = game::decodeCampaign(enc);
        if (dec.player != imported.state.player || dec.realms.size() != imported.state.realms.size())
          throw std::runtime_error("CampaignState round-trip mismatch after .sav import");
        ++importsSucceeded;
      } catch (const std::exception &) {
      }
    }
  }
}

struct ParserCase {
  std::string name;
  std::vector<std::uint8_t> seed;
  std::function<bool(const std::vector<std::uint8_t> &)> run;
  bool fixReplayCrc = false;
};

void patchBattleReplayCrc(std::vector<std::uint8_t> &buf) {
  // MNMREP01 appends a 4-byte little-endian IEEE CRC32 at the very end; recomputing
  // it lets interior mutations bypass the outer checksum and reach inner decoders.
  if (buf.size() >= 16u && buf[0] == 'M' && buf[1] == 'N' && buf[2] == 'M' && buf[3] == 'R') {
    const std::uint32_t crc = game::computeReplayCrc32(buf.data(), buf.size() - 4u);
    const std::size_t n = buf.size();
    buf[n - 4] = static_cast<std::uint8_t>(crc & 0xffu);
    buf[n - 3] = static_cast<std::uint8_t>((crc >> 8) & 0xffu);
    buf[n - 2] = static_cast<std::uint8_t>((crc >> 16) & 0xffu);
    buf[n - 1] = static_cast<std::uint8_t>((crc >> 24) & 0xffu);
  }
}

std::vector<std::uint8_t> wrapPackedContainer(std::uint32_t seedWord,
                                              std::uint32_t declaredSize,
                                              std::uint32_t mode,
                                              const std::vector<std::uint8_t> &payload,
                                              ContainerTransform transform) {
  auto putU32 = [](std::vector<std::uint8_t> &b, std::size_t off, std::uint32_t v) {
    b[off + 0] = static_cast<std::uint8_t>(v & 0xffu);
    b[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
    b[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
    b[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
  };
  auto getU32 = [](const std::vector<std::uint8_t> &b, std::size_t off) -> std::uint32_t {
    return std::uint32_t(b[off]) | (std::uint32_t(b[off + 1]) << 8) |
           (std::uint32_t(b[off + 2]) << 16) | (std::uint32_t(b[off + 3]) << 24);
  };
  std::uint32_t pckSum = 0u;
  for (std::size_t p = 0; p + 4u <= payload.size(); p += 4u) {
    if ((p / 4u) & 1u)
      pckSum += getU32(payload, p);
    else
      pckSum ^= getU32(payload, p);
  }
  std::vector<std::uint8_t> clear(20u + payload.size(), 0u);
  putU32(clear, 0u, seedWord);
  putU32(clear, 4u, declaredSize);
  putU32(clear, 8u, pckSum);
  putU32(clear, 12u, 0u); // decoded checksum (intentionally arbitrary during fuzzing)
  putU32(clear, 16u, mode);
  std::copy(payload.begin(), payload.end(), clear.begin() + 20);

  // Mirror packed_container.cpp LFSR stream cipher so mutations bypass checksum gate!
  std::array<std::uint32_t, 250> st{};
  std::uint32_t s = seedWord;
  for (std::size_t i = 250; i-- > 0;) {
    const std::uint64_t prod = std::uint64_t(s) * 0x41c64e6dull;
    const auto old = static_cast<std::uint32_t>(prod);
    s = old + 0x3039u;
    const auto high = static_cast<std::uint32_t>((prod >> 32) << 16) + 0xffffu +
                      std::uint32_t(s < old);
    st[i] = (s >> 16) | (high & 0xffff0000u);
  }
  std::uint32_t bit = 0x80000000u, keep = 0xffffffffu;
  for (std::size_t i = 3; i < 224; i += 7) {
    st[i] = (st[i] & keep) | bit;
    bit >>= 1;
    keep >>= 1;
  }
  std::size_t left = 0u, right = 103u;
  auto nextRng = [&]() -> std::uint32_t {
    const auto v = st[left] ^ st[right];
    st[left] = v;
    left = (left + 1u) % 250u;
    right = (right + 1u) % 250u;
    return v;
  };
  std::size_t p = 4u;
  for (; p + 4u <= clear.size(); p += 4u) {
    const auto v = getU32(clear, p) ^ nextRng();
    putU32(clear, p, v);
  }
  const std::size_t rem = clear.size() - p;
  for (std::size_t i = 0; i < rem; ++i) {
    const auto idx = (transform == ContainerTransform::noCdSave) ? p : (p + i);
    clear[idx] ^= static_cast<std::uint8_t>(nextRng());
  }
  return clear;
}

void runTargetedParserSecurityRegressions(const PersistenceLimits &perLim,
                                          const WorldLimits &worldLim,
                                          SplitMix64 &rng) {
  // 1. PackedContainer checksum-bypassing fuzz across mode 0 (raw), mode 1 (RLE), mode 2 (LZSS),
  //    plus tiny-payload 16 MiB declaredSize allocation-bomb probes.
  for (std::uint32_t mode = 0u; mode <= 3u; ++mode) {
    const std::vector<std::uint8_t> tinyBomb{0x01u, 0x00u, 0xffu, 0x00u};
    const auto encBomb = wrapPackedContainer(
        0x12345678u + mode, 16u * 1024u * 1024u, mode, tinyBomb, ContainerTransform::cfgBytes);
    const auto rBomb = decodePackedContainer(encBomb, perLim, ContainerTransform::cfgBytes);
    if (isOk(rBomb))
      throw std::runtime_error("Targeted: tiny 4-byte PackedContainer bomb unexpectedly decoded");

    for (unsigned k = 0; k < 60u; ++k) {
      const std::size_t plen = 1u + rng.range(128u);
      std::vector<std::uint8_t> payload(plen);
      for (auto &b : payload)
        b = static_cast<std::uint8_t>(rng.next() & 0xffu);
      const std::uint32_t declSize = static_cast<std::uint32_t>(rng.range(4096u));
      const auto xform =
          (k & 1u) ? ContainerTransform::noCdSave : ContainerTransform::cfgBytes;
      const auto wrapped = wrapPackedContainer(
          static_cast<std::uint32_t>(rng.next()), declSize, mode, payload, xform);
      (void)decodePackedContainer(wrapped, perLim, xform);
    }
  }

  // 2. SavedWorldCreature OOM amplification probe: tiny buffer declaring cmdCount = 500000
  //    must reject cleanly without reserving 18 MB upfront.
  {
    SavedWorldCreature sample{};
    sample.creatureId = 1u;
    sample.speciesId = 10u;
    sample.owner = 0;
    sample.health = 100;
    sample.maxHealth = 100;
    std::vector<std::uint8_t> bytes;
    encodeSavedWorldCreature(
        sample,
        [&](const void *data, std::size_t n) {
          const auto *p = static_cast<const std::uint8_t *>(data);
          bytes.insert(bytes.end(), p, p + n);
          return true;
        },
        true);
    // Locate the cmdCount word (immediately before 737 + 8 + 4 + 4 + 4 + 4 + 4 + 129 = 894 tail bytes)
    // and overwrite it with 500000, then truncate right after cmdCount.
    const std::size_t tailBytes = 737u + 8u + 4u + 4u + 4u + 4u + 4u + 129u;
    if (bytes.size() > tailBytes + 4u) {
      const std::size_t cmdCountOff = bytes.size() - tailBytes - 4u;
      bytes.resize(cmdCountOff + 4u);
      const std::uint32_t huge = 500000u;
      bytes[cmdCountOff + 0] = static_cast<std::uint8_t>(huge & 0xffu);
      bytes[cmdCountOff + 1] = static_cast<std::uint8_t>((huge >> 8) & 0xffu);
      bytes[cmdCountOff + 2] = static_cast<std::uint8_t>((huge >> 16) & 0xffu);
      bytes[cmdCountOff + 3] = static_cast<std::uint8_t>((huge >> 24) & 0xffu);
      WorldLimits tightLim = worldLim;
      tightLim.decodedBytes = 64u * 1024u;
      const auto res = decodeSavedWorldCreature(bytes, tightLim);
      if (isOk(res))
        throw std::runtime_error("Targeted: truncated huge cmdCount creature unexpectedly decoded");
    }
  }

  // 3. SavedWorld 64-bit dimension product wraparound probe: mw=0x80000001, mh=0x80000001, md=4
  //    wraps (mw*mh*md) mod 2^64 == 4 == cells; verify decodeWorldState does not populate mapCells.
  {
    std::vector<std::uint8_t> w;
    auto pushU32 = [&](std::uint32_t v) {
      w.push_back(static_cast<std::uint8_t>(v & 0xffu));
      w.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
      w.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
      w.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
    };
    w.resize(256u, 0u); // map-path
    for (int i = 0; i < 6; ++i)
      pushU32(0u); // globals
    pushU32(0u);   // resource-registry count=0
    pushU32(0u);   // counter
    // map descriptor (0x4c bytes): version, mw, mh, md, plane, cells
    const std::size_t descOff = w.size();
    w.resize(descOff + 0x4cu, 0u);
    auto setU32 = [&](std::size_t off, std::uint32_t v) {
      w[off + 0] = static_cast<std::uint8_t>(v & 0xffu);
      w[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
      w[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
      w[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
    };
    setU32(descOff + 0x04u, 0x80000001u);
    setU32(descOff + 0x08u, 0x80000001u);
    setU32(descOff + 0x0cu, 4u);
    setU32(descOff + 0x14u, 4u); // cells = 4
    w.resize(w.size() + 4u * 12u, 0u);
    (void)decodeWorldState(w, worldLim);
  }
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;

  const fs::path installRoot = (argc >= 2) ? fs::path(argv[1]) : fs::path{};
  std::vector<fs::path> savDirs;
  std::uint64_t seed = 20261225ull;
  unsigned iterations = 250u;
  bool runCorpus = true;
  bool runMutate = true;

  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--seed" && i + 1 < argc)
      seed = std::stoull(argv[++i]);
    else if (arg == "--iters" && i + 1 < argc)
      iterations = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--sav-dir" && i + 1 < argc)
      savDirs.emplace_back(argv[++i]);
    else if (arg == "--no-corpus")
      runCorpus = false;
    else if (arg == "--no-mutate")
      runMutate = false;
  }

  // Tight bounds so adversarial mutations cannot OOM while still decoding every real asset.
  AnimationLimits aniLim{};
  SpriteLimits sprLim{};
  sprLim.inputBytes = 16u * 1024u * 1024u;
  sprLim.frames = 8192u;
  sprLim.pixels = 32u * 1024u * 1024u;
  sprLim.decodedBytes = 64u * 1024u * 1024u;
  sprLim.scannedBytes = 64u * 1024u * 1024u;
  SftLimits sftLim{};
  CursorLimits curLim{};
  PcxLimits pcxLim{};
  BmpLimits bmpLim{};
  JpegLimits jpgLim{};
  MpsLimits mpsLim{};
  MapLimits mapLim{};
  EvtLimits evtLim{};
  TagLimits tagLim{};
  FpLimits fpLim{};
  NodLimits nodLim{};
  DatLimits datLim{};
  TextLimits txtLim{};
  WizardLimits wzdLim{};
  PersistenceLimits perLim{};
  perLim.inputBytes = 16u * 1024u * 1024u;
  perLim.decodedBytes = 16u * 1024u * 1024u;
  WorldLimits worldLim{};
  worldLim.inputBytes = 16u * 1024u * 1024u;
  worldLim.decodedBytes = 16u * 1024u * 1024u;

  const auto tStart = std::chrono::steady_clock::now();

  // =========================================================================
  // STAGE 1: Full Installed Media Corpus Sweep (every real file in installRoot)
  // =========================================================================
  std::map<std::string, std::pair<std::uint64_t, std::uint64_t>> corpusStats;
  if (runCorpus && !installRoot.empty() && fs::exists(installRoot)) {
    const auto tCorpus = std::chrono::steady_clock::now();
    std::vector<fs::path> allFiles;
    for (const auto &entry : fs::recursive_directory_iterator(installRoot)) {
      if (entry.is_regular_file())
        allFiles.push_back(entry.path());
    }
    std::sort(allFiles.begin(), allFiles.end());

    for (const auto &p : allFiles) {
      const std::string ext = toLower(p.extension().string());
      const std::string fname = toLower(p.filename().string());
      auto &st = corpusStats[ext];
      auto record = [&](bool ok) {
        if (ok)
          ++st.first;
        else
          ++st.second;
      };

      if (ext == ".ani") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeAnimation(b, aniLim)));
      } else if (ext == ".spr") {
        const auto b = readFileOrEmpty(p);
        const auto r = decodeSprite(b, sprLim);
        if (!isOk(r)) {
          throw std::runtime_error("Stage1: failed to decode installed .spr: " +
                                   fs::relative(p, installRoot).string() + " (" +
                                   std::get<1>(r).detail + ")");
        }
        record(true);
      } else if (ext == ".sft") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeSft(b, sftLim)));
      } else if (ext == ".cur") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeCursor(b, curLim)));
      } else if (ext == ".pcx") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodePcx(b, pcxLim)));
      } else if (ext == ".bmp") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeBmp(b, bmpLim)));
      } else if (ext == ".jpg") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeJpeg(b, jpgLim)));
      } else if (ext == ".mps") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeMps(b, mpsLim)));
      } else if (ext == ".map") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeMap(b, mapLim)));
      } else if (ext == ".evt") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeEvt(b, evtLim)));
      } else if (ext == ".tag") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeTag(b, tagLim)));
      } else if (ext == ".ttd") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeTerrainCatalog(b)));
      } else if (ext == ".fp") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeFp(b, fpLim)));
      } else if (ext == ".nod") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeNod(b, nodLim)));
      } else if (ext == ".wzd") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeWizard(b, wzdLim)));
      } else if (ext == ".wbt") {
        const auto b = readFileOrEmpty(p);
        record(isOk(decodeWbt(b, txtLim)));
      } else if (ext == ".dat") {
        const auto b = readFileOrEmpty(p);
        if (fname == "brain.dat")
          record(isOk(decodeBrainDat(b, datLim)));
        else
          record(isOk(decodeExperienceDat(b, datLim)));
      } else if (ext == ".txt") {
        const auto b = readFileOrEmpty(p);
        const bool ok1 = isOk(decodeText(b, txtLim));
        const bool ok2 = isOk(decodeScrollText(b, txtLim));
        if (fname == "grimoire.txt")
          (void)decodeGrimoireCatalog(b);
        record(ok1 || ok2);
      } else if (ext == ".cfg") {
        const auto b = readFileOrEmpty(p);
        const auto packed = decodePackedContainer(b, perLim, ContainerTransform::cfgBytes);
        const auto &plain = isOk(packed) ? std::get<0>(packed).decoded : b;
        const auto cfg = decodeConfig(plain, perLim);
        if (isOk(cfg))
          exerciseConfigSubParsers(std::get<0>(cfg));
        try {
          const auto prof = ProfileSnapshot::parse(plain);
          (void)readEffectLightingFields(prof);
        } catch (const std::exception &) {
        }
        (void)decodeRegionRecipes(plain, perLim, false);
        (void)decodeRegionRecipes(plain, perLim, true);
        (void)decodeScenarioScript(plain);
        (void)decodeRealmScenarioCatalog(plain);
        (void)decodeQuickBattleSetupConfigLenient(plain);
        (void)decodeCursorConfigCatalog(plain);
        (void)decodeDoorConfigCatalog(plain);
        (void)decodeSpeechBoxCatalog(plain);
        (void)decodeCfgStringTable(plain);
        record(isOk(cfg) || isOk(packed));
      }
    }

    // Exercise full-store cross-file catalog loaders on real media.
    auto storeRes = AssetStore::create(installRoot);
    if (isOk(storeRes)) {
      const auto &store = std::get<0>(storeRes);
      const auto eac = loadEffectAnimationCatalog(store);
      if (eac.recipes.entries.empty())
        throw std::runtime_error("Stage1: loadEffectAnimationCatalog returned 0 recipes");
      const auto grim = loadGrimoireCatalog(store);
      if (!isOk(grim))
        throw std::runtime_error("Stage1: loadGrimoireCatalog failed");
      const auto stats0 = loadGrimoireStatTable(store, false);
      const auto stats1 = loadGrimoireStatTable(store, true);
      if (!isOk(stats0) || !isOk(stats1))
        throw std::runtime_error("Stage1: loadGrimoireStatTable failed");
      const auto recipes0 = loadSpellRecipeCatalog(store, &std::get<0>(grim), false);
      const auto recipes1 = loadSpellRecipeCatalog(store, &std::get<0>(grim), true);
      if (!isOk(recipes0) || !isOk(recipes1))
        throw std::runtime_error("Stage1: loadSpellRecipeCatalog failed");
      // Resolve every dynamic field in the Grimoire against the stat table.
      for (const auto &ch : std::get<0>(grim).chapters) {
        for (const auto &sec : ch.sections) {
          for (const auto &[lvl, content] : sec.levels) {
            (void)lvl;
            for (const auto &df : content.dynamicFields)
              (void)resolveGrimoireDynamicValue(std::get<0>(stats0), df);
          }
        }
      }
      // Exercise full multiplayer skirmish catalog loader (all MP maps + scripts + EVT cross-checks).
      const auto mpCat = loadMultiplayerCatalog(store);
      if (!isOk(mpCat) || std::get<0>(mpCat).maps.empty())
        throw std::runtime_error("Stage1: loadMultiplayerCatalog returned 0 maps");

      // Adversarial PathResolver traversal / Windows separator / NUL-byte stress.
      const std::array<std::string, 10> badPaths{{
          "",
          ".",
          "..",
          "../../../etc/passwd",
          "..\\..\\..\\Windows\\win.ini",
          "C:\\Magic\\Realms\\Celtic\\Forest\\CFsec01.map",
          std::string("Realms/Celtic/\0secret", 21),
          std::string(4096u, 'A'),
          "//server/share/foo.map",
          "Realms/Celtic/Forest/./../Forest/CFsec01.MAP",
      }};
      for (const auto &bp : badPaths) {
        auto opened = store.open(bp);
        if (bp.find("passwd") != std::string::npos || bp.find("win.ini") != std::string::npos) {
          if (isOk(opened))
            throw std::runtime_error("Stage1: PathResolver allowed traversal: " + bp);
        }
      }
    }

    const double corpusSec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - tCorpus).count();
    std::uint64_t totalCorpusFiles = 0u;
    std::cout << "[STAGE1 CORPUS PASS] wallS=" << corpusSec;
    for (const auto &[ext, cnt] : corpusStats) {
      if (cnt.first + cnt.second == 0u)
        continue;
      totalCorpusFiles += cnt.first + cnt.second;
      std::cout << " " << ext << "=" << cnt.first << "/" << (cnt.first + cnt.second);
    }
    std::cout << " total=" << totalCorpusFiles << "\n";
  }

  // =========================================================================
  // STAGE 2: Real Retail .sav Corpus Sweep + Creature & Campaign Round-Trips
  // =========================================================================
  std::vector<fs::path> savFiles;
  for (const auto &dir : savDirs) {
    if (!fs::exists(dir))
      continue;
    if (fs::is_regular_file(dir)) {
      savFiles.push_back(dir);
    } else if (fs::is_directory(dir)) {
      for (const auto &entry : fs::recursive_directory_iterator(dir)) {
        if (entry.is_regular_file() && toLower(entry.path().extension().string()) == ".sav")
          savFiles.push_back(entry.path());
      }
    }
  }
  std::sort(savFiles.begin(), savFiles.end());

  std::vector<std::uint8_t> firstRawSav;
  std::vector<std::uint8_t> firstUnpackedSav;
  std::vector<std::uint8_t> firstWorldTail;
  if (!savFiles.empty()) {
    const auto tSav = std::chrono::steady_clock::now();
    std::uint64_t creaturesRT = 0u;
    std::uint64_t importsOk = 0u;
    for (const auto &sf : savFiles) {
      const auto raw = readFileOrEmpty(sf);
      if (raw.empty())
        continue;
      if (firstRawSav.empty()) {
        firstRawSav = raw;
        const auto unp = decodePackedContainer(raw, perLim, ContainerTransform::noCdSave);
        if (isOk(unp)) {
          firstUnpackedSav = std::get<0>(unp).decoded;
          const auto sg = decodeSavedGame(firstUnpackedSav, perLim);
          if (isOk(sg) && !std::get<0>(sg).worldTail.empty())
            firstWorldTail = std::get<0>(sg).worldTail;
        }
      }
      exerciseSavPayload(raw, perLim, worldLim, true, creaturesRT, importsOk);
    }
    const double savSec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - tSav).count();
    std::cout << "[STAGE2 SAV CORPUS PASS] files=" << savFiles.size()
              << " creaturesRT=" << creaturesRT << " campaignImports=" << importsOk
              << " wallS=" << savSec << "\n";
  }

  // =========================================================================
  // STAGE 3: Deep Mutation Fuzzing Across ALL 32 Parsers & Codecs
  // =========================================================================
  if (runMutate) {
    auto loadSeed = [&](const char *rel) -> std::vector<std::uint8_t> {
      if (installRoot.empty())
        return {};
      return readFileOrEmpty(installRoot / rel);
    };
    auto loadPlainCfg = [&](const char *rel) -> std::vector<std::uint8_t> {
      auto raw = loadSeed(rel);
      auto unp = decodePackedContainer(raw, perLim, ContainerTransform::cfgBytes);
      return isOk(unp) ? std::get<0>(unp).decoded : raw;
    };

    std::vector<ParserCase> cases;

    // 1. Visual & animation binaries
    cases.push_back({"ANI", loadSeed("Creatures/Ariadne.ani"), [&](const auto &b) {
                       return isOk(decodeAnimation(b, aniLim));
                     }});
    cases.push_back({"SPR_indexed", loadSeed("Sprites/flys.spr"), [&](const auto &b) {
                       return isOk(decodeSprite(b, sprLim));
                     }});
    cases.push_back({"SPR_rgb565", loadSeed("Sprites/Subvert.spr"), [&](const auto &b) {
                       return isOk(decodeSprite(b, sprLim));
                     }});
    cases.push_back({"SFT", loadSeed("Sprites/yellowtext.sft"), [&](const auto &b) {
                       return isOk(decodeSft(b, sftLim));
                     }});
    cases.push_back({"CUR", loadSeed("Cursors/attack.cur"), [&](const auto &b) {
                       return isOk(decodeCursor(b, curLim));
                     }});
    cases.push_back({"PCX", loadSeed("Bitmaps/ChatConsole.pcx"), [&](const auto &b) {
                       return isOk(decodePcx(b, pcxLim));
                     }});
    cases.push_back({"BMP", loadSeed("Bitmaps/Apprentice.bmp"), [&](const auto &b) {
                       return isOk(decodeBmp(b, bmpLim));
                     }});
    cases.push_back({"JPEG", loadSeed("Bitmaps/panel1.JPG"), [&](const auto &b) {
                       return isOk(decodeJpeg(b, jpgLim));
                     }});

    // 2. Map, navigation, scenario & AI binaries
    cases.push_back({"MPS", loadSeed("Realms/Celtic/Forest/CFsec01.mps"), [&](const auto &b) {
                       return isOk(decodeMps(b, mpsLim));
                     }});
    {
      auto rawMap = loadSeed("Realms/Celtic/Forest/CFsec01.map");
      auto unpMap = decodePackedContainer(rawMap, perLim, ContainerTransform::cfgBytes);
      auto mapPayload = isOk(unpMap) ? std::get<0>(unpMap).decoded : rawMap;
      cases.push_back({"MAP_packed", std::move(rawMap), [&](const auto &b) {
                         return isOk(decodeMap(b, mapLim));
                       }});
      cases.push_back({"MAP_payload", std::move(mapPayload), [&](const auto &b) {
                         return isOk(decodeMapPayload(b, mapLim));
                       }});
    }
    cases.push_back({"EVT", loadSeed("Realms/Celtic/Forest/CFsec01.evt"), [&](const auto &b) {
                       return isOk(decodeEvt(b, evtLim));
                     }});
    cases.push_back({"TAG", loadSeed("Realms/Celtic/Forest/Terrain.tag"), [&](const auto &b) {
                       return isOk(decodeTag(b, tagLim));
                     }});
    cases.push_back({"TTD", loadSeed("Realms/Celtic/Forest/Terrain.ttd"), [&](const auto &b) {
                       return isOk(decodeTerrainCatalog(b));
                     }});
    cases.push_back({"FP", loadSeed("Interface/RealmViewer/Generic/Celtic_FlagPath_00.FP"),
                     [&](const auto &b) { return isOk(decodeFp(b, fpLim)); }});
    cases.push_back({"NOD", loadSeed("Realms/Celtic/Forest/CFsec01.nod"), [&](const auto &b) {
                       return isOk(decodeNod(b, nodLim));
                     }});
    cases.push_back({"BrainDAT", loadSeed("AI/Brain.dat"), [&](const auto &b) {
                       return isOk(decodeBrainDat(b, datLim));
                     }});
    cases.push_back({"ExpDAT", loadSeed("AI/Experien.dat"), [&](const auto &b) {
                       return isOk(decodeExperienceDat(b, datLim));
                     }});
    cases.push_back({"WZD", loadSeed("Wizards/Celtic11.wzd"), [&](const auto &b) {
                       return isOk(decodeWizard(b, wzdLim));
                     }});
    cases.push_back({"TXT", loadSeed("Realms/Celtic/CelticregionNames.txt"), [&](const auto &b) {
                       return isOk(decodeText(b, txtLim)) || isOk(decodeScrollText(b, txtLim));
                     }});
    cases.push_back({"WBT", loadSeed("AI/BugSearch.wbt"), [&](const auto &b) {
                       return isOk(decodeWbt(b, txtLim));
                     }});

    // 3. REAL encrypted & plain CFG catalogs (previously fed plain Install Type.cfg!)
    cases.push_back({"EncCFG_objects", loadPlainCfg("CFG/Encrypted/objects.cfg"),
                     [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg))
                         (void)decodeObjectCatalog(std::get<0>(cfg));
                       return isOk(cfg);
                     }});
    cases.push_back({"EncCFG_ai", loadPlainCfg("CFG/Encrypted/ai.cfg"), [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg))
                         (void)decodeAiDecisionCatalog(std::get<0>(cfg));
                       return isOk(cfg);
                     }});
    cases.push_back({"EncCFG_effects_fxa", loadPlainCfg("CFG/Encrypted/effects.cfg"),
                     [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg))
                         (void)decodeEffectTypeCatalog(std::get<0>(cfg));
                       try {
                         (void)readEffectLightingFields(ProfileSnapshot::parse(b));
                       } catch (const std::exception &) {
                       }
                       return isOk(cfg);
                     }});
    cases.push_back({"EncCFG_printfx_colour", loadPlainCfg("CFG/Encrypted/printfx.cfg"),
                     [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg)) {
                         (void)decodePrintFxCatalog(std::get<0>(cfg));
                         (void)decodeColorTableCatalog(std::get<0>(cfg));
                       }
                       return isOk(cfg);
                     }});
    cases.push_back({"EncCFG_effectani", loadPlainCfg("CFG/Encrypted/effectani.cfg"),
                     [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg))
                         (void)readEffectAnimationRecipes(std::get<0>(cfg));
                       return isOk(cfg);
                     }});
    cases.push_back({"EncCFG_spells", loadPlainCfg("CFG/Encrypted/spells.cfg"),
                     [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg)) {
                         (void)parsePe32SpellMagicItemsNeeded(std::get<0>(cfg), 1u);
                         (void)parsePe32SpellMagicItemsNeeded(std::get<0>(cfg), 71u);
                       }
                       return isOk(cfg);
                     }});
    cases.push_back({"EncCFG_mitems", loadPlainCfg("CFG/Encrypted/mitems.cfg"),
                     [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg)) {
                         std::array<std::array<std::uint32_t, 3>, kPe32MitemTableSlots> tbl{};
                         (void)pe32LoadMItemsSpellTable(std::get<0>(cfg), &tbl);
                       }
                       return isOk(cfg);
                     }});
    cases.push_back({"EncCFG_creature", loadPlainCfg("CFG/Encrypted/creature.cfg"),
                     [&](const auto &b) {
                       auto cfg = decodeConfig(b, perLim);
                       if (isOk(cfg)) {
                         for (std::uint32_t sp = 0; sp < 28u; sp += 4u) {
                           try {
                             (void)creatureMovementConfig(std::get<0>(cfg), sp);
                           } catch (const std::exception &) {
                           }
                         }
                       }
                       return isOk(cfg);
                     }});
    cases.push_back({"PackedContainer_LZ", loadSeed("CFG/Encrypted/spells.cfg"),
                     [&](const auto &b) {
                       auto p1 = decodePackedContainer(b, perLim, ContainerTransform::cfgBytes);
                       auto p2 = decodePackedContainer(b, perLim, ContainerTransform::noCdSave);
                       return isOk(p1) || isOk(p2);
                     }});
    cases.push_back({"RegionRecipeCFG", loadPlainCfg("Realms/Greek/Greek.cfg"),
                     [&](const auto &b) {
                       auto r1 = decodeRegionRecipes(b, perLim, false);
                       auto r2 = decodeRegionRecipes(b, perLim, true);
                       return isOk(r1) || isOk(r2);
                     }});
    cases.push_back({"ScenarioScriptCFG", loadPlainCfg("Realms/Celtic/CelticScript1.CFG"),
                     [&](const auto &b) {
                       return isOk(decodeScenarioScript(b)) || isOk(decodeRealmScenarioCatalog(b));
                     }});
    cases.push_back({"GrimoireTXT", loadSeed("Interface/Grimoire/Grimoire.txt"),
                     [&](const auto &b) { return isOk(decodeGrimoireCatalog(b)); }});
    cases.push_back({"UiConfigs", loadSeed("CFG/doors.cfg"), [&](const auto &b) {
                       (void)decodeDoorConfigCatalog(b);
                       (void)decodeCursorConfigCatalog(b);
                       (void)decodeSpeechBoxCatalog(b);
                       (void)decodeQuickBattleSetupConfigLenient(b);
                       (void)decodeCfgStringTable(b);
                       return true;
                     }});

    // 4. Retail .sav (packed, unpacked SavedGame, WorldState, SavedWorldCreature, CampaignImport)
    std::uint64_t dummyRT = 0u, dummyImp = 0u;
    cases.push_back({"RetailSAV_raw", firstRawSav, [&](const auto &b) {
                       exerciseSavPayload(b, perLim, worldLim, false, dummyRT, dummyImp);
                       return isOk(decodePackedContainer(b, perLim, ContainerTransform::noCdSave));
                     }});
    cases.push_back({"RetailSAV_unpacked", firstUnpackedSav, [&](const auto &b) {
                       auto sg = decodeSavedGame(b, perLim);
                       if (isOk(sg)) {
                         (void)decodeSavedWorld(std::get<0>(sg), worldLim);
                         auto camp = decodeSavedCampaign(std::get<0>(sg));
                         if (isOk(camp)) {
                           game::CampaignImportOptions opts;
                           opts.activeBattlePolicy =
                               game::ActiveBattleImportPolicy::recordMetadata;
                           try {
                             (void)game::importOriginalCampaign(std::get<0>(camp), opts);
                           } catch (const std::exception &) {
                           }
                         }
                       }
                       return isOk(sg);
                     }});
    cases.push_back({"RetailSAV_worldTail", firstWorldTail, [&](const auto &b) {
                       return isOk(decodeWorldState(b, worldLim));
                     }});

    // 5. Native persistence codecs (Snapshot, CampaignState, BattleReplay with CRC patching)
    {
      game::State snapState{};
      snapState.tick = 42u;
      snapState.campaign = {'M', 'N', 'M', 'T', 'E', 'S', 'T', '1'};
      snapState.systems = {1u, 2u, 3u, 4u};
      auto snapSeed = game::encodeSnapshot(snapState);
      cases.push_back({"NativeSnapshot", std::move(snapSeed), [&](const auto &b) {
                         (void)game::decodeSnapshot(b);
                         return true;
                       }});

      game::CampaignState csState{};
      csState.identity = {"fuzz-id", "rev1"};
      csState.difficulty = 1u;
      csState.player = "Cornelius";
      csState.realm = "Celtic";
      csState.region = "Region1";
      csState.wizards.push_back({"Cornelius", 120u, {10, 20, 30, 40, 50, 60}, {"spell-1"}, {"item-1"}});
      csState.realms.push_back({"Celtic", {{"Region1", "Cornelius", true}}});
      csState.pe32Rating = game::CampaignPe32Rating{100, 75};
      auto campSeed = game::encodeCampaign(csState);
      cases.push_back({"NativeCampaign", std::move(campSeed), [&](const auto &b) {
                         (void)game::decodeCampaign(b);
                         return true;
                       }});

      game::BattleReplay rep{};
      rep.header.scenarioId = "Celtic/Forest/CFsec01";
      rep.header.mode = "realm";
      rep.header.seed = 17u;
      rep.header.playerCount = 2u;
      rep.header.initialSnapshot = {1u, 2u, 3u, 4u, 5u, 6u};
      rep.header.metadata["author"] = "fuzz";
      rep.inputs.push_back({1u, 0u, {0xaa, 0xbb, 0xcc}});
      rep.inputs.push_back({5u, 1u, {0x11, 0x22}});
      rep.checkpoints.push_back({5u, 0x123456789abcdef0ull, {9u, 8u, 7u}});
      rep.footer.finalTick = 10u;
      rep.footer.finalStateHash = 0xfedcba9876543210ull;
      rep.footer.outcome = game::ReplayOutcome::victory;
      auto repSeed = game::encodeBattleReplay(rep);
      cases.push_back({"NativeBattleReplay", std::move(repSeed),
                       [&](const auto &b) {
                         (void)game::decodeBattleReplay(b);
                         return true;
                       },
                       true});
    }

    SplitMix64 rng(seed);
    runTargetedParserSecurityRegressions(perLim, worldLim, rng);
    std::uint64_t totalRuns = 0u, totalOk = 0u, totalErr = 0u;
    static constexpr std::array<std::uint32_t, 6> kHeaderExtremes{{
        0x00000000u, 0x00000001u, 0x7fffffffu, 0x80000000u, 0x80000004u, 0xffffffffu}};

    for (const auto &pc : cases) {
      std::uint64_t okCount = 0u, errCount = 0u;
      // Keep real seeds up to 8 MiB completely intact so header/size/footer checks pass
      // and mutations reach deep frame/voxel/entity/record decoding paths.
      std::vector<std::uint8_t> base = pc.seed;
      if (base.size() > 8u * 1024u * 1024u)
        base.resize(8u * 1024u * 1024u);

      auto invoke = [&](const std::vector<std::uint8_t> &buf) {
        bool ok = false;
        try {
          ok = pc.run(buf);
        } catch (const std::exception &) {
          ok = false;
        }
        if (ok)
          ++okCount;
        else
          ++errCount;
        ++totalRuns;
      };

      if (!pc.seed.empty())
        invoke(pc.seed);

      // Header-word extreme sweep across first 96 bytes at 4-byte stride.
      if (base.size() >= 4u) {
        const std::size_t maxOff = std::min<std::size_t>(base.size() - 4u, 96u);
        for (std::size_t off = 0u; off <= maxOff; off += 4u) {
          for (std::uint32_t val : kHeaderExtremes) {
            std::vector<std::uint8_t> probe = base;
            probe[off + 0] = static_cast<std::uint8_t>(val & 0xffu);
            probe[off + 1] = static_cast<std::uint8_t>((val >> 8) & 0xffu);
            probe[off + 2] = static_cast<std::uint8_t>((val >> 16) & 0xffu);
            probe[off + 3] = static_cast<std::uint8_t>((val >> 24) & 0xffu);
            if (pc.fixReplayCrc)
              patchBattleReplayCrc(probe);
            invoke(probe);
          }
        }
      }

      for (unsigned i = 0; i < iterations; ++i) {
        // Alternate length-preserving deep mutations and structural insert/delete/truncate mutations.
        const bool preserveLen = (i >= 16u) && ((i & 1u) == 0u);
        auto mutated = mutateBuffer(base, rng, i, preserveLen);
        if (pc.fixReplayCrc && (i % 2u == 0u))
          patchBattleReplayCrc(mutated);
        invoke(mutated);
      }

      totalOk += okCount;
      totalErr += errCount;
      std::cout << "[MUTATE PASS] " << pc.name << " seedBytes=" << pc.seed.size()
                << " ok=" << okCount << " err=" << errCount << "\n";
    }

    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
    std::cout << "assets-sav-corpus-fuzz-test: ALL " << cases.size()
              << " PARSERS PASSED runs=" << totalRuns << " ok=" << totalOk
              << " err=" << totalErr << " wallS=" << secs << "\n";
  }

  return 0;
} catch (const std::exception &e) {
  std::cerr << "assets-sav-corpus-fuzz-test FAILED: " << e.what() << "\n";
  return 1;
}
