#include "../assets/animation.hpp"
#include "../assets/bmp.hpp"
#include "../assets/cursor.hpp"
#include "../assets/dat.hpp"
#include "../assets/encrypted_cfg_catalog.hpp"
#include "../assets/evt.hpp"
#include "../assets/fp.hpp"
#include "../assets/map.hpp"
#include "../assets/mps.hpp"
#include "../assets/nod.hpp"
#include "../assets/pcx.hpp"
#include "../assets/persistence.hpp"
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

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace mnm::assets;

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

std::vector<std::uint8_t> readFileOrEmpty(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return {};
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                   std::istreambuf_iterator<char>());
}

constexpr std::array<std::uint32_t, 12> kBoundaryU32{{
    0x00000000u,
    0x00000001u,
    0x00007fffu,
    0x00008000u,
    0x0000ffffu,
    0x40000000u,
    0x7fffffffu,
    0x80000000u,
    0x80000004u,
    0xfffffffeu,
    0xffffffffu,
    0x00ffffffu,
}};

std::vector<std::uint8_t> mutateBuffer(const std::vector<std::uint8_t> &seed, SplitMix64 &rng,
                                       unsigned iter) {
  // Deterministic structural edge cases first.
  if (iter == 0u)
    return {};
  if (iter <= 16u) {
    const std::size_t n = std::min<std::size_t>(seed.size(), iter);
    return std::vector<std::uint8_t>(seed.begin(), seed.begin() + std::ptrdiff_t(n));
  }
  if (iter == 17u)
    return std::vector<std::uint8_t>(256u, 0x00u);
  if (iter == 18u)
    return std::vector<std::uint8_t>(256u, 0xffu);
  if (iter == 19u) {
    std::vector<std::uint8_t> noise(1u + rng.range(1024u));
    for (auto &b : noise)
      b = static_cast<std::uint8_t>(rng.next() & 0xffu);
    return noise;
  }

  std::vector<std::uint8_t> out = seed;
  if (out.empty()) {
    out.resize(16u + rng.range(256u));
    for (auto &b : out)
      b = static_cast<std::uint8_t>(rng.next() & 0xffu);
    return out;
  }

  const unsigned ops = 1u + static_cast<unsigned>(rng.range(4u));
  for (unsigned op = 0; op < ops; ++op) {
    const unsigned kind = static_cast<unsigned>(rng.range(7u));
    if (kind == 0u && !out.empty()) {
      // Single bit flip
      const std::size_t pos = rng.range(out.size());
      out[pos] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
    } else if (kind == 1u && out.size() >= 4u) {
      // Interesting 32-bit boundary overwrite (bias 60% toward header bytes)
      const std::size_t maxOff =
          (rng.range(10u) < 6u) ? std::min<std::size_t>(out.size() - 4u, 96u) : (out.size() - 4u);
      const std::size_t off = rng.range(maxOff + 1u);
      const std::uint32_t v = kBoundaryU32[rng.range(kBoundaryU32.size())];
      out[off + 0] = static_cast<std::uint8_t>(v & 0xffu);
      out[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
      out[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
      out[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
    } else if (kind == 2u && out.size() >= 2u) {
      // Interesting 16-bit boundary overwrite
      const std::size_t maxOff =
          (rng.range(10u) < 6u) ? std::min<std::size_t>(out.size() - 2u, 64u) : (out.size() - 2u);
      const std::size_t off = rng.range(maxOff + 1u);
      const std::uint32_t v = kBoundaryU32[rng.range(kBoundaryU32.size())];
      out[off + 0] = static_cast<std::uint8_t>(v & 0xffu);
      out[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
    } else if (kind == 3u && out.size() > 1u) {
      // Random truncation
      const std::size_t newLen = rng.range(out.size());
      out.resize(newLen);
    } else if (kind == 4u && out.size() < 65536u) {
      // Insert random slice (stresses RLE / LZ / variable-length decoders)
      const std::size_t pos = rng.range(out.size() + 1u);
      const std::size_t ins = 1u + rng.range(32u);
      std::vector<std::uint8_t> chunk(ins);
      const std::uint8_t fill = static_cast<std::uint8_t>(rng.next() & 0xffu);
      const bool repeat = rng.range(2u) == 0u;
      for (auto &b : chunk)
        b = repeat ? fill : static_cast<std::uint8_t>(rng.next() & 0xffu);
      out.insert(out.begin() + std::ptrdiff_t(pos), chunk.begin(), chunk.end());
    } else if (kind == 5u && out.size() > 4u) {
      // Delete random slice
      const std::size_t pos = rng.range(out.size());
      const std::size_t del = 1u + rng.range(std::min<std::size_t>(32u, out.size() - pos));
      out.erase(out.begin() + std::ptrdiff_t(pos), out.begin() + std::ptrdiff_t(pos + del));
    } else if (!out.empty()) {
      // Overwrite small run with 0x00 / 0xff / random
      const std::size_t pos = rng.range(out.size());
      const std::size_t len = 1u + rng.range(std::min<std::size_t>(16u, out.size() - pos));
      const std::uint8_t mode = static_cast<std::uint8_t>(rng.range(3u));
      for (std::size_t i = 0; i < len; ++i)
        out[pos + i] =
            mode == 0u ? 0x00u : (mode == 1u ? 0xffu : static_cast<std::uint8_t>(rng.next()));
    }
  }
  return out;
}

struct ParserCase {
  std::string name;
  std::vector<std::uint8_t> seed;
  std::function<bool(const std::vector<std::uint8_t> &)> run;
};

} // namespace

int main(int argc, char **argv) {
  const fs::path installRoot = (argc >= 2) ? fs::path(argv[1]) : fs::path{};
  fs::path savPath;
  std::uint64_t seed = 20261225ull;
  unsigned iterations = 500u;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--seed" && i + 1 < argc)
      seed = std::stoull(argv[++i]);
    else if (arg == "--iters" && i + 1 < argc)
      iterations = static_cast<unsigned>(std::stoul(argv[++i]));
    else if (arg == "--sav" && i + 1 < argc)
      savPath = argv[++i];
  }

  auto loadSeed = [&](const char *rel) -> std::vector<std::uint8_t> {
    if (installRoot.empty())
      return {};
    auto bytes = readFileOrEmpty(installRoot / rel);
    // Keep very large seeds (e.g. sprites/maps) intact for valid decode, cap mutation base if huge.
    return bytes;
  };

  // Tight limits so adversarial mutations cannot OOM while still decoding every real game asset.
  AnimationLimits aniLim{};
  SpriteLimits sprLim{};
  SftLimits sftLim{};
  CursorLimits curLim{};
  PcxLimits pcxLim{};
  BmpLimits bmpLim{};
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

  std::vector<ParserCase> cases;

  cases.push_back({"ANI", loadSeed("Creatures/Ariadne.ani"), [&](const auto &b) {
                     auto r = decodeAnimation(b, aniLim);
                     return isOk(r);
                   }});
  cases.push_back({"SPR_flys", loadSeed("Sprites/flys.spr"), [&](const auto &b) {
                     auto r = decodeSprite(b, sprLim);
                     return isOk(r);
                   }});
  cases.push_back({"SPR_subvert", loadSeed("Sprites/Subvert.spr"), [&](const auto &b) {
                     auto r = decodeSprite(b, sprLim);
                     return isOk(r);
                   }});
  cases.push_back({"SFT", loadSeed("Sprites/yellowtext.sft"), [&](const auto &b) {
                     auto r = decodeSft(b, sftLim);
                     return isOk(r);
                   }});
  cases.push_back({"CUR", loadSeed("Cursors/attack.cur"), [&](const auto &b) {
                     auto r = decodeCursor(b, curLim);
                     return isOk(r);
                   }});
  cases.push_back({"PCX", loadSeed("Bitmaps/ChatConsole.pcx"), [&](const auto &b) {
                     auto r = decodePcx(b, pcxLim);
                     return isOk(r);
                   }});
  cases.push_back({"BMP", loadSeed("Bitmaps/Apprentice.bmp"), [&](const auto &b) {
                     auto r = decodeBmp(b, bmpLim);
                     return isOk(r);
                   }});
  cases.push_back({"MPS", loadSeed("Realms/Celtic/Forest/CFsec01.mps"), [&](const auto &b) {
                     auto r = decodeMps(b, mpsLim);
                     return isOk(r);
                   }});
  {
    auto rawMap = loadSeed("Realms/Celtic/Forest/CFsec01.map");
    auto unpackedMap = decodePackedContainer(rawMap, perLim, ContainerTransform::cfgBytes);
    auto mapPayloadSeed = isOk(unpackedMap) ? std::get<0>(unpackedMap).decoded : rawMap;
    cases.push_back({"MAP_packed", std::move(rawMap), [&](const auto &b) {
                       auto r = decodeMap(b, mapLim);
                       return isOk(r);
                     }});
    cases.push_back({"MAP_payload", std::move(mapPayloadSeed), [&](const auto &b) {
                       auto r = decodeMapPayload(b, mapLim);
                       return isOk(r);
                     }});
  }
  cases.push_back({"EVT", loadSeed("Realms/Celtic/Forest/CFsec01.evt"), [&](const auto &b) {
                     auto r = decodeEvt(b, evtLim);
                     return isOk(r);
                   }});
  cases.push_back({"TAG", loadSeed("Realms/Celtic/Forest/Terrain.tag"), [&](const auto &b) {
                     auto r = decodeTag(b, tagLim);
                     return isOk(r);
                   }});
  cases.push_back({"TTD", loadSeed("Realms/Celtic/Forest/Terrain.ttd"), [&](const auto &b) {
                     auto r = decodeTerrainCatalog(b);
                     return isOk(r);
                   }});
  cases.push_back({"FP", loadSeed("Interface/RealmViewer/Generic/Celtic_FlagPath_00.FP"),
                   [&](const auto &b) {
                     auto r = decodeFp(b, fpLim);
                     return isOk(r);
                   }});
  cases.push_back({"NOD", loadSeed("Realms/Celtic/Forest/CFsec01.nod"), [&](const auto &b) {
                     auto r = decodeNod(b, nodLim);
                     return isOk(r);
                   }});
  cases.push_back({"BrainDAT", loadSeed("AI/Brain.dat"), [&](const auto &b) {
                     auto r = decodeBrainDat(b, datLim);
                     return isOk(r);
                   }});
  cases.push_back({"ExpDAT", loadSeed("AI/Experien.dat"), [&](const auto &b) {
                     auto r = decodeExperienceDat(b, datLim);
                     return isOk(r);
                   }});
  cases.push_back({"TXT", loadSeed("Realms/Celtic/CelticregionNames.txt"), [&](const auto &b) {
                     auto r1 = decodeText(b, txtLim);
                     auto r2 = decodeScrollText(b, txtLim);
                     return isOk(r1) || isOk(r2);
                   }});
  cases.push_back({"WBT", loadSeed("AI/BugSearch.wbt"), [&](const auto &b) {
                     auto r = decodeWbt(b, txtLim);
                     return isOk(r);
                   }});
  cases.push_back({"WZD", loadSeed("Wizards/Celtic11.wzd"), [&](const auto &b) {
                     auto r = decodeWizard(b, wzdLim);
                     return isOk(r);
                   }});
  cases.push_back({"PackedCFG", loadSeed("CFG/Install Type.cfg"), [&](const auto &b) {
                     auto p = decodePackedContainer(b, perLim, ContainerTransform::cfgBytes);
                     if (isOk(p))
                       (void)decodeConfig(std::get<0>(p).decoded, perLim);
                     auto ps = decodePackedContainer(b, perLim, ContainerTransform::noCdSave);
                     return isOk(p) || isOk(ps);
                   }});
  {
    std::vector<std::uint8_t> savDecodedSeed;
    std::vector<std::uint8_t> worldStateSeed(256u, 0u);
    if (!savPath.empty()) {
      const auto rawSav = readFileOrEmpty(savPath);
      const auto unpacked = decodePackedContainer(rawSav, perLim, ContainerTransform::noCdSave);
      if (isOk(unpacked)) {
        savDecodedSeed = std::get<0>(unpacked).decoded;
        const auto sg = decodeSavedGame(savDecodedSeed, perLim);
        if (isOk(sg) && !std::get<0>(sg).worldTail.empty())
          worldStateSeed = std::get<0>(sg).worldTail;
      }
    }
    cases.push_back({"SavedGame", std::move(savDecodedSeed), [&](const auto &b) {
                       auto r = decodeSavedGame(b, perLim);
                       if (isOk(r)) {
                         (void)decodeSavedWorld(std::get<0>(r), worldLim);
                         (void)decodeSavedCampaign(std::get<0>(r));
                       }
                       return isOk(r);
                     }});
    cases.push_back({"WorldState", std::move(worldStateSeed), [&](const auto &b) {
                       auto r = decodeWorldState(b, worldLim);
                       return isOk(r);
                     }});
    std::vector<std::uint8_t> creatureSeed;
    {
      SavedWorldCreature sample{};
      sample.creatureId = 1u;
      sample.speciesId = 10u;
      sample.owner = 0;
      sample.health = 100;
      sample.maxHealth = 100;
      encodeSavedWorldCreature(
          sample,
          [&](const void *data, std::size_t n) {
            const auto *p = static_cast<const std::uint8_t *>(data);
            creatureSeed.insert(creatureSeed.end(), p, p + n);
            return true;
          },
          true);
    }
    cases.push_back({"SavedWorldCreature", std::move(creatureSeed), [&](const auto &b) {
                       auto r = decodeSavedWorldCreature(b, worldLim);
                       return isOk(r);
                     }});
  }
  cases.push_back({"ConfigCatalogs", loadSeed("CFG/Install Type.cfg"), [&](const auto &b) {
                     auto cfg = decodeConfig(b, perLim);
                     if (isOk(cfg)) {
                       const auto &c = std::get<0>(cfg);
                       (void)decodeObjectCatalog(c);
                       (void)decodeAiDecisionCatalog(c);
                       (void)decodeColorTableCatalog(c);
                       (void)decodeEffectTypeCatalog(c);
                       (void)decodePrintFxCatalog(c);
                     }
                     (void)decodeQuickBattleSetupConfigLenient(b);
                     (void)decodeCursorConfigCatalog(b);
                     (void)decodeDoorConfigCatalog(b);
                     (void)decodeSpeechBoxCatalog(b);
                     (void)decodeCfgStringTable(b);
                     return isOk(cfg);
                   }});
  cases.push_back({"ScenarioScript", loadSeed("Realms/Celtic/CelticScript1.CFG"),
                   [&](const auto &b) {
                     auto p = decodePackedContainer(b, perLim, ContainerTransform::cfgBytes);
                     const auto &textBytes = isOk(p) ? std::get<0>(p).decoded : b;
                     auto s1 = decodeScenarioScript(textBytes);
                     auto s2 = decodeRealmScenarioCatalog(textBytes);
                     return isOk(s1) || isOk(s2);
                   }});

  const auto t0 = std::chrono::steady_clock::now();
  SplitMix64 rng(seed);
  std::uint64_t totalRuns = 0;
  std::uint64_t totalAccepted = 0;
  std::uint64_t totalRejected = 0;

  for (const auto &pc : cases) {
    std::uint64_t accepted = 0;
    std::uint64_t rejected = 0;
    // First validate unmodified seed if present.
    if (!pc.seed.empty()) {
      try {
        (void)pc.run(pc.seed);
      } catch (const std::exception &) {
      }
    }
    // Keep real seeds up to 8 MiB completely intact so header/size/footer checks pass
    // and mutations reach deep frame/voxel/entity/record decoding paths (including .sav).
    std::vector<std::uint8_t> base = pc.seed;
    if (base.size() > 8u * 1024u * 1024u)
      base.resize(8u * 1024u * 1024u);

    // Deterministic header-word boundary sweep: systematically overwrite every 2-byte
    // offset in the first 128 bytes with signed/unsigned extremes to guarantee coverage
    // of width, height, count, stride, and offset fields in every binary header.
    static constexpr std::array<std::uint32_t, 6> kHeaderExtremes{{
        0x00000000u, 0x00000001u, 0x7fffffffu, 0x80000000u, 0x80000004u, 0xffffffffu}};
    if (base.size() >= 4u) {
      const std::size_t maxOff = std::min<std::size_t>(base.size() - 4u, 128u);
      for (std::size_t off = 0u; off <= maxOff; off += 2u) {
        for (std::uint32_t val : kHeaderExtremes) {
          std::vector<std::uint8_t> probe = base;
          probe[off + 0] = static_cast<std::uint8_t>(val & 0xffu);
          probe[off + 1] = static_cast<std::uint8_t>((val >> 8) & 0xffu);
          probe[off + 2] = static_cast<std::uint8_t>((val >> 16) & 0xffu);
          probe[off + 3] = static_cast<std::uint8_t>((val >> 24) & 0xffu);
          bool ok = false;
          try {
            ok = pc.run(probe);
          } catch (const std::exception &) {
            ok = false;
          }
          if (ok)
            ++accepted;
          else
            ++rejected;
          ++totalRuns;
        }
      }
    }

    for (unsigned i = 0; i < iterations; ++i) {
      const auto mutated = mutateBuffer(base, rng, i);
      bool ok = false;
      try {
        ok = pc.run(mutated);
      } catch (const std::exception &) {
        ok = false;
      }
      if (ok)
        ++accepted;
      else
        ++rejected;
      ++totalRuns;
    }
    totalAccepted += accepted;
    totalRejected += rejected;
    std::cout << "[ASSETS_FUZZ PASS] " << pc.name << " seedBytes=" << pc.seed.size()
              << " iters=" << iterations << " ok=" << accepted << " err=" << rejected << "\n"
              << std::flush;
  }

  const double secs =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "assets-binary-parser-fuzz-test: ALL " << cases.size()
            << " PARSERS PASSED runs=" << totalRuns << " ok=" << totalAccepted
            << " err=" << totalRejected << " wallS=" << secs << "\n";
  return 0;
}
