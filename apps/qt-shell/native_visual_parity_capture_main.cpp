// Headless Pure Native OpenGL visual parity capture tool.
//
// Runs an installed Magic & Mayhem campaign mission inside EncounterScene with
// the exact same PRNG seed, command script, and Chaos.exe 15-field TerrainCamera
// parameters (viewLeft/Top/Right/Bottom, view, column, row, tileZ, offX/Y/Z,
// cutLevel, cutMode), saving lossless PNG frames + actor/VFX metadata JSON for
// camera-locked side-by-side comparison against live Wine Chaos.exe screenshots.
#include "../../assets/persistence.hpp"
#include "../../assets/save_world.hpp"
#include "../../game/simulation/pe32_creature_status_fsm.hpp"
#include "../native-encounter/campaign_mission.hpp"
#include "../scene-session/encounter_scene.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include "pure_native_battle_audio.hpp"
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QPen>
#include <QPointF>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace assets = mnm::assets;
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace scene = mnm::scene;
namespace recon = mnm::reconstruction;

namespace {

struct ScriptCmd {
  std::string kind;
  unsigned tick = 0;
  std::vector<int> args;
};

struct CaptureSpec {
  int tag = 0;
  unsigned renderedTick = 1;
  int viewLeft = 0;
  int viewTop = 0;
  int viewRight = 640;
  int viewBottom = 480;
  int view = 0;
  int column = 0;
  int row = 0;
  int tileZ = 0;
  int offX = 0;
  int offY = 0;
  int offZ = 0;
  int viewW = 640;
  int viewH = 480;
  int cutLevel = 16;
  int cutMode = 0;
  int detailLevel = 0;
  bool captured = false;
};

std::string readTextFile(const fs::path &p) {
  std::ifstream f(p);
  if (!f)
    throw std::runtime_error("Cannot open file: " + p.string());
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

game::Bytes readWholeFile(const fs::path &p) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f)
    throw std::runtime_error("Cannot open binary file: " + p.string());
  const auto sz = f.tellg();
  if (sz < 0)
    throw std::runtime_error("Cannot size binary file: " + p.string());
  f.seekg(0, std::ios::beg);
  game::Bytes out(static_cast<std::size_t>(sz));
  if (sz > 0)
    f.read(reinterpret_cast<char *>(out.data()), sz);
  return out;
}

std::vector<ScriptCmd> loadCommandFile(const fs::path &path) {
  std::vector<ScriptCmd> out;
  std::ifstream f(path);
  if (!f)
    throw std::runtime_error("Cannot open commands file: " + path.string());
  std::string line;
  while (std::getline(f, line)) {
    const auto hash = line.find('#');
    if (hash != std::string::npos)
      line.resize(hash);
    std::istringstream iss(line);
    std::string word;
    if (!(iss >> word))
      continue;
    unsigned tick = 0;
    if (!(iss >> tick))
      continue;
    ScriptCmd cmd;
    cmd.kind = word;
    cmd.tick = tick;
    int v = 0;
    while (iss >> v)
      cmd.args.push_back(v);
    out.push_back(std::move(cmd));
  }
  return out;
}

std::vector<CaptureSpec> loadCapturesFile(const fs::path &path) {
  std::vector<CaptureSpec> out;
  std::ifstream f(path);
  if (!f)
    throw std::runtime_error("Cannot open captures file: " + path.string());
  std::string line;
  while (std::getline(f, line)) {
    const auto hash = line.find('#');
    if (hash != std::string::npos)
      line.resize(hash);
    std::istringstream iss(line);
    CaptureSpec sp;
    if (!(iss >> sp.tag >> sp.renderedTick >> sp.viewLeft >> sp.viewTop >>
          sp.viewRight >> sp.viewBottom >> sp.view >> sp.column >> sp.row >>
          sp.tileZ >> sp.offX >> sp.offY >> sp.offZ >> sp.viewW >> sp.viewH >>
          sp.cutLevel >> sp.cutMode)) {
      continue;
    }
    int det = 0;
    if (iss >> det)
      sp.detailLevel = det;
    out.push_back(sp);
  }
  return out;
}

const char *ifaceCmdName(int id) {
  switch (id) {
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
}

std::optional<unsigned> resolveActiveSlotIn(const cs::Continuation &c,
                                            int logicalSlot,
                                            bool directSavSlots,
                                            std::optional<unsigned> &cachedDormantPrefix) {
  if (logicalSlot < 0)
    return std::nullopt;
  const unsigned u = static_cast<unsigned>(logicalSlot);
  if (!c.native.pe32PhaseSlots.empty()) {
    for (unsigned s = 0u; s < c.world.creatures.size() && s < c.native.pe32PhaseSlots.size(); ++s) {
      if (c.native.pe32PhaseSlots[s] == u && c.world.creatures[s].ai.active &&
          s < c.generations.size() && c.generations[s] != 0u) {
        return s;
      }
    }
  }
  if (directSavSlots) {
    if (u < c.world.creatures.size() && c.world.creatures[u].ai.active &&
        u < c.generations.size() && c.generations[u] != 0u) {
      return u;
    }
    return std::nullopt;
  }
  unsigned dormantPrefix = 0u;
  if (u > 0u) {
    if (cachedDormantPrefix.has_value()) {
      dormantPrefix = *cachedDormantPrefix;
    } else {
      for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
        const auto &r = c.world.creatures[s].ai;
        if (!r.active && r.health == 0u && !r.corpseA && !r.corpseB &&
            !r.history && !r.recent) {
          ++dormantPrefix;
        } else {
          cachedDormantPrefix = dormantPrefix;
          break;
        }
      }
    }
  }
  const unsigned mapped = u + dormantPrefix;
  if (mapped < c.world.creatures.size() && c.world.creatures[mapped].ai.active &&
      mapped < c.generations.size() && c.generations[mapped] != 0u) {
    return mapped;
  }
  if (cachedDormantPrefix.has_value())
    return std::nullopt;
  if (u < c.world.creatures.size() && c.world.creatures[u].ai.active &&
      u < c.generations.size() && c.generations[u] != 0u) {
    return u;
  }
  unsigned activeSeen = 0u;
  for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
    if (!c.world.creatures[s].ai.active)
      continue;
    if (int(activeSeen) == logicalSlot) {
      if (s < c.generations.size() && c.generations[s] != 0u)
        return s;
      return std::nullopt;
    }
    ++activeSeen;
  }
  return std::nullopt;
}

const char *audioChannelName(mnm::audio::AudioChannel ch) {
  switch (ch) {
  case mnm::audio::AudioChannel::ui: return "ui";
  case mnm::audio::AudioChannel::spells: return "spells";
  case mnm::audio::AudioChannel::creatures: return "creatures";
  case mnm::audio::AudioChannel::ambient: return "ambient";
  }
  return "spells";
}

void writeCaptureMetadata(
    const fs::path &jsonPath,
    const CaptureSpec &sp,
    const scene::EncounterScene &sc,
    unsigned autoCutLevel,
    const std::string &pngPath,
    const std::optional<enc::CampaignMissionSession::OriginalBattleImportReport> &savReport) {
  const auto &c = sc.committed();
  const auto &cam = sc.scene().camera();
  const auto &stats = sc.lastVfxStats();
  const auto *mission = sc.missionSession();
  unsigned livingCount = 0u;
  unsigned activeWorldObjects = 0u;
  for (const auto &cr : c.world.creatures)
    if (cr.ai.active && cr.ai.health > 0u)
      ++livingCount;
  for (const auto &obj : c.native.worldObjects)
    if (obj.active)
      ++activeWorldObjects;
  unsigned openPortals = 0u;
  unsigned openDoors = 0u;
  if (mission) {
    for (const auto &p : mission->portals())
      if (p.open)
        ++openPortals;
    for (const auto &d : mission->doors().doors())
      if (d.state == game::DoorState::open || d.state == game::DoorState::opening)
        ++openDoors;
  }
  bool playerActive = !c.world.creatures.empty() && c.world.creatures[0].ai.active;
  unsigned playerHp = playerActive ? c.world.creatures[0].ai.health : 0u;
  unsigned playerMaxHp = savReport ? static_cast<unsigned>(std::max(0, savReport->playerMaxHealth)) : playerHp;
  unsigned playerManaFp8 = 0u;
  unsigned playerMaxMana = 0u;
  if (c.native.wizards && !c.native.wizards->controllers.empty() &&
      !c.native.wizards->admission.resource.empty()) {
    playerManaFp8 = c.native.wizards->admission.resource[0];
    playerMaxMana = c.native.wizards->controllers[0].maximumMana;
  }
  std::ofstream out(jsonPath);
  out << "{\n"
      << "  \"tag\": " << sp.tag << ",\n"
      << "  \"renderedTick\": " << c.native.tick << ",\n"
      << "  \"expectedTick\": " << sp.renderedTick << ",\n"
      << "  \"viewportPng\": \"" << pngPath << "\",\n"
      << "  \"autoCutLevel\": " << autoCutLevel << ",\n"
      << "  \"appliedCutLevel\": " << cam.cutLevel << ",\n"
      << "  \"worldState\": {\n"
      << "    \"livingCount\": " << livingCount << ",\n"
      << "    \"openDoors\": " << openDoors << ",\n"
      << "    \"openPortals\": " << openPortals << ",\n"
      << "    \"activeWorldObjects\": " << activeWorldObjects << ",\n"
      << "    \"playerActive\": " << (playerActive ? "true" : "false") << ",\n"
      << "    \"playerHp\": " << playerHp << ",\n"
      << "    \"playerMaxHp\": " << playerMaxHp << ",\n"
      << "    \"playerManaFp8\": " << playerManaFp8 << ",\n"
      << "    \"playerMaxMana\": " << playerMaxMana << "\n"
      << "  },\n";
  if (savReport) {
    out << "  \"savImport\": {\n"
        << "    \"restoredWizards\": " << savReport->restoredWizards << ",\n"
        << "    \"restoredCreatures\": " << savReport->restoredCreatures << ",\n"
        << "    \"skippedUnplacedCreatures\": " << savReport->skippedUnplacedCreatures << ",\n"
        << "    \"restoredWorldObjects\": " << savReport->restoredWorldObjects << ",\n"
        << "    \"restoredOpenDoors\": " << savReport->restoredOpenDoors << ",\n"
        << "    \"restoredPortals\": " << savReport->restoredPortals << ",\n"
        << "    \"restoredDiplomacyPairs\": " << savReport->restoredDiplomacyPairs << ",\n"
        << "    \"restoredCompletedEvents\": " << savReport->restoredCompletedEvents << ",\n"
        << "    \"playerHealth\": " << savReport->playerHealth << ",\n"
        << "    \"playerMaxHealth\": " << savReport->playerMaxHealth << "\n"
        << "  },\n";
  }
  out << "  \"appliedCamera\": {\n"
      << "    \"viewLeft\": " << cam.f11 << ", \"viewTop\": " << cam.f15 << ",\n"
      << "    \"viewW\": " << cam.f51 << ", \"viewH\": " << cam.f55 << ",\n"
      << "    \"view\": " << cam.view << ", \"column\": " << cam.column << ", \"row\": " << cam.row << ",\n"
      << "    \"tileZ\": " << cam.f41 << ", \"offX\": " << cam.f45 << ", \"offY\": " << cam.f49 << ", \"offZ\": " << cam.f4d << ",\n"
      << "    \"cutLevel\": " << cam.cutLevel << ", \"cutMode\": " << cam.mode << "\n"
      << "  },\n"
      << "  \"vfxStats\": {\n"
      << "    \"activeParticles\": " << sc.activePe32ParticleCount() << ",\n"
      << "    \"activeLightning\": " << sc.activePe32LightningSegmentCount() << ",\n"
      << "    \"activePrintFx\": " << sc.activePrintFxCount() << ",\n"
      << "    \"fowShadedTiles\": " << stats.fowShadedTiles << ",\n"
      << "    \"fowDraws\": " << stats.fowDraws << ",\n"
      << "    \"dynamicLightDraws\": " << stats.dynamicLightDraws << ",\n"
      << "    \"vfxDraws\": " << stats.vfxDraws << ",\n"
      << "    \"waterDraws\": " << stats.waterDraws << ",\n"
      << "    \"weatherDraws\": " << stats.weatherDraws << "\n"
      << "  },\n"
      << "  \"creatures\": [\n";
  bool first = true;
  for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
    const auto &cr = c.world.creatures[s];
    if (!cr.ai.active)
      continue;
    const auto proj = sc.projectCellToScreen(
        game::Point{cr.ai.position.x, cr.ai.position.y, cr.ai.position.z});
    if (!first)
      out << ",\n";
    first = false;
    out << "    {\"slot\":" << s
        << ",\"species\":" << cr.ai.type
        << ",\"owner\":" << cr.ai.owner
        << ",\"hp\":" << cr.ai.health
        << ",\"airborne\":" << (cr.ai.flying != 0u ? "true" : "false")
        << ",\"cell\":[" << cr.ai.position.x << "," << cr.ai.position.y << "," << cr.ai.position.z << "]"
        << ",\"screen\":";
    if (proj) {
      out << "[" << int(proj->x()) - sp.viewLeft << "," << int(proj->y()) - sp.viewTop << "]";
    } else {
      out << "null";
    }
    out << "}";
  }
  out << "\n  ]\n}\n";
}

struct StreamFrameHeader {
  char magic[8] = {};
  std::uint32_t tag = 0;
  std::uint32_t renderedTick = 0;
  std::int32_t viewLeft = 0;
  std::int32_t viewTop = 0;
  std::int32_t viewRight = 800;
  std::int32_t viewBottom = 600;
  std::int32_t view = 0;
  std::int32_t column = 0;
  std::int32_t row = 0;
  std::int32_t tileZ = 0;
  std::int32_t offX = 0;
  std::int32_t offY = 0;
  std::int32_t offZ = 0;
  std::int32_t viewW = 800;
  std::int32_t viewH = 600;
  std::int32_t cutLevel = 16;
  std::int32_t cutMode = 0;
  std::int32_t detailLevel = 0;
  std::int32_t speechActive = 0;
  std::int32_t fullWidth = 800;
  std::int32_t fullHeight = 600;
  std::uint32_t pixelFormat = 0; // 0 = BGRX32 (Xvfb XWD), 1 = RGB24
  std::uint32_t reanchorTick = 0;
  std::uint32_t reanchorSavLen = 0;
  std::uint32_t pixelBytesLen = 0;
};
static_assert(sizeof(StreamFrameHeader) == 108, "StreamFrameHeader wire size");

struct StreamPacket {
  StreamFrameHeader hdr;
  std::string reanchorSavPath;
  std::vector<std::uint8_t> pixels;
};

bool readExactBytes(std::FILE *fp, void *dst, std::size_t n) {
  std::uint8_t *out = static_cast<std::uint8_t *>(dst);
  std::size_t got = 0u;
  while (got < n) {
    const std::size_t r = std::fread(out + got, 1u, n - got, fp);
    if (r == 0u)
      return false;
    got += r;
  }
  return true;
}

bool readStreamPacket(std::FILE *fp, StreamPacket &pkt) {
  std::uint8_t rawHdr[sizeof(StreamFrameHeader)];
  const std::size_t first = std::fread(rawHdr, 1u, 1u, fp);
  if (first == 0u)
    return false; // clean EOF
  if (!readExactBytes(fp, rawHdr + 1u, sizeof(rawHdr) - 1u))
    throw std::runtime_error("Truncated StreamFrameHeader in stream-diff input");
  std::memcpy(&pkt.hdr, rawHdr, sizeof(StreamFrameHeader));
  if (std::memcmp(pkt.hdr.magic, "MNMFRM01", 8u) != 0)
    throw std::runtime_error("Invalid StreamFrameHeader magic (expected MNMFRM01)");
  if (pkt.hdr.reanchorSavLen > 65536u || pkt.hdr.pixelBytesLen > 64u * 1024u * 1024u)
    throw std::runtime_error("Unreasonable StreamPacket payload length");
  pkt.reanchorSavPath.resize(pkt.hdr.reanchorSavLen);
  if (pkt.hdr.reanchorSavLen > 0u &&
      !readExactBytes(fp, pkt.reanchorSavPath.data(), pkt.hdr.reanchorSavLen)) {
    throw std::runtime_error("Truncated reanchorSavPath in stream-diff input");
  }
  pkt.pixels.resize(pkt.hdr.pixelBytesLen);
  if (pkt.hdr.pixelBytesLen > 0u &&
      !readExactBytes(fp, pkt.pixels.data(), pkt.hdr.pixelBytesLen)) {
    throw std::runtime_error("Truncated pixel payload in stream-diff input");
  }
  return true;
}

inline bool inChaosHudRegion(int x, int y, int w, int h) {
  if (x < 62 && y < 240)
    return true;
  if (x >= w - 236 && y < 176)
    return true;
  if (x >= w - 58 && y < 296)
    return true;
  if (x >= w - 540 && y >= h - 168)
    return true;
  // Retail bottom spell-bar braid & orb slots span y >= h - 56 across the bottom strip.
  if (y >= h - 56)
    return true;
  return false;
}

struct HotspotBox {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  double mae = 0.0;
};

struct FrameDiffMetrics {
  int w = 0;
  int h = 0;
  double maeRgb = 0.0;
  std::array<double, 3> maeChannels = {0.0, 0.0, 0.0};
  double rmseRgb = 0.0;
  double ssim = 1.0;
  std::array<double, 3> colorBiasRgb = {0.0, 0.0, 0.0};
  double wineBlackFrac = 0.0;
  double nativeBlackFrac = 0.0;
  double pctDiffGt16 = 0.0;
  double pctDiffGt32 = 0.0;
  double pctDiffGt64 = 0.0;
  double wineStepMae = -1.0;
  double nativeStepMae = -1.0;
  bool flickerSpike = false;
  bool speechCameraScroll = false;
  std::vector<HotspotBox> topHotspots;
};

double computeStepMaeWorld(const std::vector<std::uint8_t> &a,
                           const std::vector<std::uint8_t> &b,
                           int w, int h) {
  if (a.size() != b.size() || a.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3u)
    return -1.0;
  std::uint64_t totalAbs = 0u;
  std::uint64_t px = 0u;
  for (int y = 0; y < h; ++y) {
    const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 3u;
    for (int x = 0; x < w; ++x) {
      if (inChaosHudRegion(x, y, w, h))
        continue;
      const std::size_t i = rowOff + static_cast<std::size_t>(x) * 3u;
      totalAbs += static_cast<std::uint64_t>(std::abs(int(a[i]) - int(b[i]))) +
                  static_cast<std::uint64_t>(std::abs(int(a[i + 1u]) - int(b[i + 1u]))) +
                  static_cast<std::uint64_t>(std::abs(int(a[i + 2u]) - int(b[i + 2u])));
      ++px;
    }
  }
  return static_cast<double>(totalAbs) / (3.0 * static_cast<double>(std::max<std::uint64_t>(1u, px)));
}

FrameDiffMetrics computeFrameDiffMetrics(const std::vector<std::uint8_t> &wineRgb,
                                         const std::vector<std::uint8_t> &nativeRgb,
                                         int w, int h) {
  FrameDiffMetrics m;
  m.w = w;
  m.h = h;

  const std::size_t nPx = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<std::uint8_t> lumaW(nPx, 0u);
  std::vector<std::uint8_t> lumaN(nPx, 0u);

  const int tilesX = (w + 31) / 32;
  const int tilesY = (h + 31) / 32;
  std::vector<std::uint64_t> tileAbs(static_cast<std::size_t>(tilesX * tilesY), 0u);
  std::vector<std::uint32_t> tilePx(static_cast<std::size_t>(tilesX * tilesY), 0u);

  std::uint64_t worldPx = 0u;
  std::array<std::uint64_t, 3> sumAbs = {0u, 0u, 0u};
  std::array<std::uint64_t, 3> sumSq = {0u, 0u, 0u};
  std::array<std::int64_t, 3> sumW = {0, 0, 0};
  std::array<std::int64_t, 3> sumN = {0, 0, 0};
  std::uint64_t wineBlack = 0u;
  std::uint64_t nativeBlack = 0u;
  std::uint64_t diffGt16 = 0u;
  std::uint64_t diffGt32 = 0u;
  std::uint64_t diffGt64 = 0u;

  for (int y = 0; y < h; ++y) {
    const std::size_t rowPx = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
    const std::size_t rowOff = rowPx * 3u;
    const int ty = y / 32;
    for (int x = 0; x < w; ++x) {
      if (inChaosHudRegion(x, y, w, h))
        continue;
      const std::size_t idx = rowPx + static_cast<std::size_t>(x);
      const std::size_t i = rowOff + static_cast<std::size_t>(x) * 3u;
      const int wr = wineRgb[i];
      const int wg = wineRgb[i + 1u];
      const int wb = wineRgb[i + 2u];
      const int nr = nativeRgb[i];
      const int ng = nativeRgb[i + 1u];
      const int nb = nativeRgb[i + 2u];

      lumaW[idx] = static_cast<std::uint8_t>((wr * 299 + wg * 587 + wb * 114 + 500) / 1000);
      lumaN[idx] = static_cast<std::uint8_t>((nr * 299 + ng * 587 + nb * 114 + 500) / 1000);

      ++worldPx;
      sumW[0] += wr; sumW[1] += wg; sumW[2] += wb;
      sumN[0] += nr; sumN[1] += ng; sumN[2] += nb;
      const int dr = std::abs(wr - nr);
      const int dg = std::abs(wg - ng);
      const int db = std::abs(wb - nb);
      sumAbs[0] += static_cast<std::uint64_t>(dr);
      sumAbs[1] += static_cast<std::uint64_t>(dg);
      sumAbs[2] += static_cast<std::uint64_t>(db);
      sumSq[0] += static_cast<std::uint64_t>(dr * dr);
      sumSq[1] += static_cast<std::uint64_t>(dg * dg);
      sumSq[2] += static_cast<std::uint64_t>(db * db);

      if (wr <= 4 && wg <= 4 && wb <= 4)
        ++wineBlack;
      if (nr <= 4 && ng <= 4 && nb <= 4)
        ++nativeBlack;
      const int md = std::max({dr, dg, db});
      if (md > 16) {
        ++diffGt16;
        if (md > 32) {
          ++diffGt32;
          if (md > 64)
            ++diffGt64;
        }
      }
      const std::size_t ti = static_cast<std::size_t>(ty * tilesX + (x / 32));
      tileAbs[ti] += static_cast<std::uint64_t>(dr + dg + db);
      ++tilePx[ti];
    }
  }

  const double denom = static_cast<double>(std::max<std::uint64_t>(1u, worldPx));
  for (int c = 0; c < 3; ++c) {
    m.maeChannels[c] = static_cast<double>(sumAbs[c]) / denom;
    m.colorBiasRgb[c] = static_cast<double>(sumN[c] - sumW[c]) / denom;
  }
  m.maeRgb = static_cast<double>(sumAbs[0] + sumAbs[1] + sumAbs[2]) / (3.0 * denom);
  m.rmseRgb = std::sqrt(static_cast<double>(sumSq[0] + sumSq[1] + sumSq[2]) / (3.0 * denom));
  m.wineBlackFrac = static_cast<double>(wineBlack) / denom;
  m.nativeBlackFrac = static_cast<double>(nativeBlack) / denom;
  m.pctDiffGt16 = 100.0 * static_cast<double>(diffGt16) / denom;
  m.pctDiffGt32 = 100.0 * static_cast<double>(diffGt32) / denom;
  m.pctDiffGt64 = 100.0 * static_cast<double>(diffGt64) / denom;

  // Fast 8x8 non-overlapping windowed luma SSIM (matches verify-pe32-visual-diff.py).
  constexpr int kBlock = 8;
  constexpr double kC1 = (0.01 * 255.0) * (0.01 * 255.0);
  constexpr double kC2 = (0.03 * 255.0) * (0.03 * 255.0);
  constexpr double kBlockPx = 64.0;
  int nBlocks = 0;
  double ssimSum = 0.0;
  for (int y0 = 0; y0 + kBlock <= h; y0 += kBlock) {
    for (int x0 = 0; x0 + kBlock <= w; x0 += kBlock) {
      double sa = 0.0, sb = 0.0, saa = 0.0, sbb = 0.0, sab = 0.0;
      for (int dy = 0; dy < kBlock; ++dy) {
        const std::size_t row = static_cast<std::size_t>(y0 + dy) * static_cast<std::size_t>(w) +
                                static_cast<std::size_t>(x0);
        for (int dx = 0; dx < kBlock; ++dx) {
          const double va = static_cast<double>(lumaW[row + static_cast<std::size_t>(dx)]);
          const double vb = static_cast<double>(lumaN[row + static_cast<std::size_t>(dx)]);
          sa += va;
          sb += vb;
          saa += va * va;
          sbb += vb * vb;
          sab += va * vb;
        }
      }
      const double ma = sa / kBlockPx;
      const double mb = sb / kBlockPx;
      const double vaVar = std::max(0.0, saa / kBlockPx - ma * ma);
      const double vbVar = std::max(0.0, sbb / kBlockPx - mb * mb);
      const double cov = sab / kBlockPx - ma * mb;
      const double num = (2.0 * ma * mb + kC1) * (2.0 * cov + kC2);
      const double den = (ma * ma + mb * mb + kC1) * (vaVar + vbVar + kC2);
      ssimSum += (den > 0.0) ? (num / den) : 1.0;
      ++nBlocks;
    }
  }
  m.ssim = (nBlocks > 0) ? (ssimSum / static_cast<double>(nBlocks)) : 1.0;

  std::vector<HotspotBox> hotspots;
  hotspots.reserve(static_cast<std::size_t>(tilesX * tilesY));
  for (int ty = 0; ty < tilesY; ++ty) {
    for (int tx = 0; tx < tilesX; ++tx) {
      const int x = tx * 32;
      const int y = ty * 32;
      const int bw = std::min(32, w - x);
      const int bh = std::min(32, h - y);
      if (inChaosHudRegion(x + 16, y + 16, w, h))
        continue;
      const std::size_t ti = static_cast<std::size_t>(ty * tilesX + tx);
      if (tilePx[ti] == 0u)
        continue;
      const double patchMae = static_cast<double>(tileAbs[ti]) /
                              (3.0 * static_cast<double>(tilePx[ti]));
      hotspots.push_back(HotspotBox{x, y, bw, bh, patchMae});
    }
  }
  std::sort(hotspots.begin(), hotspots.end(),
            [](const HotspotBox &a, const HotspotBox &b) { return a.mae > b.mae; });
  if (hotspots.size() > 3u)
    hotspots.resize(3u);
  m.topHotspots = std::move(hotspots);
  return m;
}

void saveStreamTriptychPng(const fs::path &outPath,
                           const std::string &title,
                           const StreamFrameHeader &hdr,
                           const FrameDiffMetrics &m,
                           const std::vector<std::uint8_t> &wineRgb,
                           const std::vector<std::uint8_t> &nativeRgb) {
  const int w = m.w;
  const int h = m.h;
  constexpr int kHdrH = 36;
  constexpr int kGap = 4;
  QImage trip(w * 3 + kGap * 2, h + kHdrH, QImage::Format_RGB888);
  trip.fill(QColor(24, 24, 28));

  QImage imW(wineRgb.data(), w, h, w * 3, QImage::Format_RGB888);
  QImage imN(nativeRgb.data(), w, h, w * 3, QImage::Format_RGB888);

  QImage heat(w, h, QImage::Format_RGB888);
  for (int y = 0; y < h; ++y) {
    std::uint8_t *dst = heat.scanLine(y);
    const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 3u;
    for (int x = 0; x < w; ++x) {
      std::uint8_t r = 0, g = 0, b = 0;
      if (!inChaosHudRegion(x, y, w, h)) {
        const std::size_t i = rowOff + static_cast<std::size_t>(x) * 3u;
        const int dr = std::abs(int(wineRgb[i]) - int(nativeRgb[i]));
        const int dg = std::abs(int(wineRgb[i + 1u]) - int(nativeRgb[i + 1u]));
        const int db = std::abs(int(wineRgb[i + 2u]) - int(nativeRgb[i + 2u]));
        const int lum = (dr * 299 + dg * 587 + db * 114 + 500) / 1000;
        const int v = std::min(255, lum * 4);
        if (v < 64) {
          r = 0; g = 0; b = static_cast<std::uint8_t>(v * 4);
        } else if (v < 128) {
          r = 0; g = static_cast<std::uint8_t>((v - 64) * 4); b = static_cast<std::uint8_t>(255 - (v - 64) * 4);
        } else if (v < 192) {
          r = static_cast<std::uint8_t>((v - 128) * 4); g = 255; b = 0;
        } else {
          r = 255; g = static_cast<std::uint8_t>(255 - (v - 192) * 4); b = 0;
        }
      }
      dst[x * 3] = r;
      dst[x * 3 + 1] = g;
      dst[x * 3 + 2] = b;
    }
  }

  QPainter painter(&trip);
  painter.drawImage(0, kHdrH, imW);
  painter.drawImage(w + kGap, kHdrH, imN);
  painter.drawImage(w * 2 + kGap * 2, kHdrH, heat);

  painter.setPen(QPen(QColor(255, 255, 255), 2));
  for (std::size_t i = 0; i < m.topHotspots.size(); ++i) {
    const auto &hs = m.topHotspots[i];
    const int ox = w * 2 + kGap * 2 + hs.x;
    const int oy = kHdrH + hs.y;
    painter.drawRect(ox, oy, hs.w - 1, hs.h - 1);
    painter.drawText(ox + 3, oy + 12, QString("#%1").arg(i + 1));
  }

  QFont font("monospace", 9);
  painter.setFont(font);
  std::ostringstream h1, h2;
  h1 << title << " | t=" << hdr.renderedTick << " col=" << hdr.column << "," << hdr.row
     << ",z=" << hdr.tileZ << " view=" << hdr.view << " cut=" << hdr.cutLevel
     << " det=" << hdr.detailLevel << " vp=" << w << "x" << h;
  h2 << std::fixed << std::setprecision(2)
     << "MAE=" << m.maeRgb << " RMSE=" << m.rmseRgb
     << " SSIM=" << std::setprecision(4) << m.ssim
     << std::setprecision(2)
     << " Bias=(" << m.colorBiasRgb[0] << "," << m.colorBiasRgb[1] << "," << m.colorBiasRgb[2] << ")"
     << " >32px=" << std::setprecision(1) << m.pctDiffGt32 << "%"
     << " Black(W=" << (m.wineBlackFrac * 100.0) << "%,N=" << (m.nativeBlackFrac * 100.0) << "%)";
  painter.setPen(QColor(240, 240, 240));
  painter.drawText(6, 14, QString::fromStdString(h1.str()));
  painter.setPen(QColor(180, 235, 255));
  painter.drawText(6, 30, QString::fromStdString(h2.str()));
  painter.setPen(QColor(255, 255, 160));
  painter.drawText(6, kHdrH + 14, "WINE CHAOS.EXE");
  painter.drawText(w + kGap + 6, kHdrH + 14, "PURE NATIVE (Apple M1 OpenGL)");
  painter.drawText(w * 2 + kGap * 2 + 6, kHdrH + 14, "4x DIFF HEATMAP");
  painter.end();

  if (outPath.has_parent_path())
    fs::create_directories(outPath.parent_path());
  if (!trip.save(QString::fromStdString(outPath.string())))
    throw std::runtime_error("Failed to save triptych " + outPath.string());
}

void extractWineViewportRgb(const StreamPacket &pkt,
                            std::vector<std::uint8_t> &outRgb,
                            int &outW, int &outH) {
  const int fw = std::max(1, pkt.hdr.fullWidth);
  const int fh = std::max(1, pkt.hdr.fullHeight);
  const int vl = std::clamp(pkt.hdr.viewLeft, 0, fw - 1);
  const int vt = std::clamp(pkt.hdr.viewTop, 0, fh - 1);
  const int vr = std::clamp(pkt.hdr.viewRight, vl + 1, fw);
  const int vb = std::clamp(pkt.hdr.viewBottom, vt + 1, fh);
  outW = vr - vl;
  outH = vb - vt;
  outRgb.resize(static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH) * 3u);

  if (pkt.hdr.pixelFormat == 0u) {
    // BGRX32 full framebuffer (Xvfb XWD depth=24, bpp=32, r=0xff0000, g=0xff00, b=0xff)
    const std::size_t need = static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh) * 4u;
    if (pkt.pixels.size() < need)
      throw std::runtime_error("BGRX32 pixel payload smaller than fullWidth*fullHeight*4");
    for (int y = 0; y < outH; ++y) {
      const std::uint8_t *srcRow = pkt.pixels.data() +
                                   (static_cast<std::size_t>(vt + y) * static_cast<std::size_t>(fw) +
                                    static_cast<std::size_t>(vl)) * 4u;
      std::uint8_t *dstRow = outRgb.data() +
                             static_cast<std::size_t>(y) * static_cast<std::size_t>(outW) * 3u;
      for (int x = 0; x < outW; ++x) {
        dstRow[x * 3] = srcRow[x * 4 + 2];     // R
        dstRow[x * 3 + 1] = srcRow[x * 4 + 1]; // G
        dstRow[x * 3 + 2] = srcRow[x * 4 + 0]; // B
      }
    }
  } else {
    // RGB24 already cropped to outW x outH
    const std::size_t need = static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH) * 3u;
    if (pkt.pixels.size() < need)
      throw std::runtime_error("RGB24 pixel payload smaller than viewW*viewH*3");
    std::memcpy(outRgb.data(), pkt.pixels.data(), need);
  }
}

std::unique_ptr<scene::EncounterScene> openSceneForConfig(
    const fs::path &install,
    const fs::path &savPath,
    const std::string &realm,
    int regionId,
    int difficulty,
    unsigned seed,
    bool explicitRealm,
    bool explicitRegion,
    bool explicitDifficulty,
    bool explicitSeed,
    enc::InstalledMissionLoadOptions opts,
    const recon::TerrainViewport &vpOverride,
    bool strictPe32,
    bool disableWeather,
    bool disableFow,
    std::optional<enc::CampaignMissionSession::OriginalBattleImportReport> &savImportReport) {
  std::unique_ptr<scene::EncounterScene> scenePtr;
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
    auto savedCampaign = std::get<assets::SavedCampaignProgress>(campRes);

    auto worldRes = assets::decodeSavedWorld(savedGame);
    if (const auto *err = std::get_if<assets::PersistenceError>(&worldRes))
      throw std::runtime_error("decodeSavedWorld failed: " + err->detail);
    const auto &savedWorld = std::get<assets::SavedWorld>(worldRes);

    if (explicitRealm)
      savedCampaign.realmName = realm;
    if (explicitRegion)
      savedCampaign.activeBattleRegionId = static_cast<std::uint32_t>(regionId);
    if (explicitDifficulty)
      savedCampaign.difficulty = static_cast<std::uint32_t>(std::clamp(difficulty, 0, 3));
    if (explicitSeed)
      savedCampaign.activeBattlePrngSeed = seed;

    enc::CampaignMissionSession::OriginalBattleImportReport report;
    const auto cpBytes = enc::importOriginalBattleCheckpoint(
        install, savedCampaign, savedWorld, opts, &report);
    opts.realm = report.realm;
    opts.regionId = report.regionId;
    opts.difficulty = static_cast<std::int32_t>(std::clamp(savedCampaign.difficulty, 0u, 3u));
    opts.seed = report.prngSeed ? report.prngSeed : 17u;
    opts.regionSeed = opts.seed;
    savImportReport = report;
    scenePtr = scene::EncounterScene::openMissionFromBytes(
        install, opts, cpBytes, nullptr, nullptr, vpOverride);
  } else {
    scenePtr = scene::EncounterScene::createMissionUnique(
        install, opts, nullptr, nullptr, vpOverride);
  }
  auto *mission = scenePtr->missionSession();
  if (!mission)
    throw std::runtime_error("EncounterScene did not initialize CampaignMissionSession");
  if (strictPe32) {
    auto &prof = const_cast<enc::Profile &>(mission->profile());
    prof.pe32StatusTick.strictPe32PestilenceQuirks = true;
    prof.strictPe32Effigy84SlotLeak = true;
    if (prof.pe32StatusTick.mrRecoveryDelay >
        mnm::game::simulation::kPe32MrRecoveryDelayMax) {
      prof.pe32StatusTick.mrRecoveryDelay =
          mnm::game::simulation::kPe32MrRecoveryDelayMax;
    }
    // RBF-18: retail Chaos.exe cold-booting a .sav rebuilds the underwater
    // palette from .data defaults 0x005e15d8..e8 ({-0.3, 0.1, 0.7}) without
    // reloading <Realm>.cfg's {-0.1, 0.1, 0.6}.
    if (!savPath.empty() && prof.waterLevel > 0u) {
      scenePtr->setTerrainTintOverride(std::array<double, 3>{-0.3, 0.1, 0.7});
    }
  }
  if (disableWeather)
    scenePtr->setInWorldAmbientEnvironment(false);
  if (disableFow)
    scenePtr->setInWorldFogOfWar(false);
  return scenePtr;
}

void executeCommandsForTick(
    unsigned t,
    const std::vector<ScriptCmd> &cmds,
    unsigned commandDelayTicks,
    bool directSavSlots,
    std::optional<unsigned> &cachedDormantPrefix,
    std::vector<std::optional<game::Point>> &capturedStopCells,
    enc::CampaignMissionSession *mission) {
  for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
    if (cmds[ci].kind == "stop" && cmds[ci].tick == t && !cmds[ci].args.empty()) {
      const auto &c = mission->continuation();
      if (auto slot = resolveActiveSlotIn(c, cmds[ci].args[0], directSavSlots, cachedDormantPrefix)) {
        const auto &p = c.world.creatures[*slot].ai.position;
        capturedStopCells[ci] = game::Point{p.x, p.y, p.z};
      }
    }
  }

  for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
    const auto &cmd = cmds[ci];
    if (cmd.kind == "cam" || cmd.kind == "capture" || cmd.kind == "save" || cmd.kind == "iface_evt")
      continue;
    const unsigned effectiveTick =
        (cmd.kind == "reseed" || cmd.kind == "iface") ? cmd.tick : (cmd.tick + commandDelayTicks);
    if (effectiveTick != t)
      continue;
    const auto &c = mission->continuation();
    auto makeHandle = [&](int slot) -> std::optional<game::Handle> {
      auto resolved = resolveActiveSlotIn(c, slot, directSavSlots, cachedDormantPrefix);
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
        if (!cr.ai.active || cr.ai.health == 0u || cr.ai.type == 27u)
          continue;
        if (mission->pe32OwnerForNativeOwner(cr.ai.owner) != targetPe32Owner)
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

    try {
      if (cmd.kind == "reseed" && cmd.args.size() >= 1) {
        mission->reseedSimulationRandom(std::uint32_t(cmd.args[0]));
      } else if (cmd.kind == "iface" && cmd.args.size() >= 3) {
        const char *cname = ifaceCmdName(cmd.args[0]);
        if (cname && *cname) {
          std::optional<std::int32_t> spArg;
          std::optional<std::int32_t> crArg;
          if (cmd.args[1] >= 0) spArg = cmd.args[1];
          if (cmd.args[2] >= 0) crArg = cmd.args[2];
          mission->dispatchInterfaceCommand(cname, spArg, crArg);
        }
      } else if (cmd.kind == "move" && cmd.args.size() >= 4) {
        if (auto h = makeHandle(cmd.args[0])) {
          game::CreatureIntent intent;
          intent.actor = *h;
          intent.kind = game::CreatureOrderKind::move;
          intent.position = {cmd.args[1], cmd.args[2], cmd.args[3]};
          mission->command(intent);
        }
      } else if (cmd.kind == "move_portal" && cmd.args.size() >= 1) {
        if (auto h = makeHandle(cmd.args[0])) {
          for (const auto &portal : mission->portals()) {
            if (!portal.open)
              continue;
            auto stand = mission->resolvePortalEntryStand(portal);
            const auto dst = stand ? *stand : portal.arenaPosition;
            game::CreatureIntent intent;
            intent.actor = *h;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = {dst.x, dst.y, dst.z};
            mission->command(intent);
            break;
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
            mission->command(intent);
          }
        }
      } else if (cmd.kind == "move_item" && cmd.args.size() >= 2) {
        if (auto ah = makeHandle(cmd.args[0])) {
          for (const auto &obj : c.native.worldObjects) {
            if (!obj.active || int(obj.objectType) != cmd.args[1])
              continue;
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = {obj.position.x, obj.position.y, obj.position.z};
            mission->command(intent);
            break;
          }
        }
      } else if (cmd.kind == "stop" && cmd.args.size() >= 1) {
        if (auto h = makeHandle(cmd.args[0])) {
          if (capturedStopCells[ci]) {
            game::CreatureIntent intent;
            intent.actor = *h;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = *capturedStopCells[ci];
            mission->command(intent);
          } else {
            (void)mission->stopPlayerGroup({*h});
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
          mission->command(intent);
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
              mission->command(intent);
            }
          } else if (auto ah = makeHandle(cmd.args[0])) {
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::attack;
            intent.target = *th;
            mission->command(intent);
          }
        }
      } else if (cmd.kind == "cast" && cmd.args.size() >= 9) {
        if (auto ah = makeHandle(cmd.args[1])) {
          game::CreatureIntent intent;
          intent.actor = *ah;
          intent.kind = game::CreatureOrderKind::cast;
          intent.spell = static_cast<unsigned>(cmd.args[0]);
          const auto &srcPos = c.world.creatures[ah->slot].ai.position;
          if (cmd.args[6] < 0) {
            intent.position = {
                std::max(1, srcPos.x + cmd.args[7]),
                std::max(1, srcPos.y + cmd.args[8]),
                srcPos.z};
          } else {
            intent.position = {cmd.args[6], cmd.args[7], cmd.args[8]};
          }
          if (cmd.args[2] == -2) {
            const int casterOwner = c.world.creatures[ah->slot].ai.owner;
            int bestDist = 0x7fffffff;
            std::optional<unsigned> bestSlot;
            for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
              const auto &cr = c.world.creatures[s];
              if (!cr.ai.active || cr.ai.health == 0u || cr.ai.type == 27u)
                continue;
              if (cr.ai.owner == casterOwner)
                continue;
              if (s >= c.generations.size() || c.generations[s] == 0u)
                continue;
              const int dx = std::abs(cr.ai.position.x - srcPos.x);
              const int dy = std::abs(cr.ai.position.y - srcPos.y);
              const int d = std::max(dx, dy);
              if (d < bestDist) {
                bestDist = d;
                bestSlot = s;
              }
            }
            if (bestSlot) {
              intent.target = game::Handle{*bestSlot, c.generations[*bestSlot]};
              const auto &tp = c.world.creatures[*bestSlot].ai.position;
              intent.position = {tp.x, tp.y, tp.z};
            } else {
              intent.position = {srcPos.x + 2, srcPos.y, srcPos.z};
            }
          } else if (cmd.args[2] >= 0) {
            intent.target = makeHandle(cmd.args[2]);
          }
          mission->command(intent);
        }
      } else if (cmd.kind == "cast_owner" && cmd.args.size() >= 3) {
        auto ah = makeHandle(cmd.args[1]);
        auto th = findLivingOwnerHandle(cmd.args[2]);
        if (ah && th) {
          const auto &tp = c.world.creatures[th->slot].ai.position;
          game::CreatureIntent intent;
          intent.actor = *ah;
          intent.kind = game::CreatureOrderKind::cast;
          intent.spell = static_cast<unsigned>(cmd.args[0]);
          intent.target = *th;
          intent.position = {tp.x, tp.y, tp.z};
          mission->command(intent);
        }
      } else if (cmd.kind == "use_item" && cmd.args.size() >= 2) {
        if (auto ah = makeHandle(cmd.args[0])) {
          (void)mission->activateInventoryArtifact(
              ah->slot, static_cast<unsigned>(std::max(0, cmd.args[1])));
        }
      }
    } catch (const std::exception &) {
      // Refused cast/order mirrors Chaos.exe refusal without aborting capture.
    }
  }
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);

  fs::path install = "working/game-clean";
  std::string realm = "Celtic";
  int regionId = 1;
  int difficulty = 1;
  unsigned seed = 18u;
  unsigned commandDelayTicks = 2u;
  fs::path commandsPath;
  fs::path capturesPath;
  fs::path streamDiffPath;
  fs::path outDir;
  fs::path savPath;
  fs::path audioTracePath;
  unsigned savBaseTick = 0u;
  unsigned sampleEvery = 500u;
  unsigned maxOutlierTriptychs = 30u;
  std::string streamTitle = "stream";
  std::optional<unsigned> maxTicksOpt;
  bool explicitRealm = false;
  bool explicitRegion = false;
  bool explicitDifficulty = false;
  bool explicitSeed = false;
  std::optional<std::string> scriptOverridePath;
  std::optional<std::string> playerWzdPath;
  bool autoCutLevel = false;
  bool disableWeather = false;
  bool disableFow = false;
  bool respectTutorialDialogue = false;
  bool strictPe32 = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto needVal = [&](const char *flag) -> std::string {
      if (i + 1 >= argc)
        throw std::runtime_error(std::string("Missing value for ") + flag);
      return argv[++i];
    };
    if (arg == "--install") install = needVal("--install");
    else if (arg == "--realm") { realm = needVal("--realm"); explicitRealm = true; }
    else if (arg == "--region") { regionId = std::stoi(needVal("--region")); explicitRegion = true; }
    else if (arg == "--difficulty") { difficulty = std::stoi(needVal("--difficulty")); explicitDifficulty = true; }
    else if (arg == "--seed") { seed = static_cast<unsigned>(std::stoul(needVal("--seed"))); explicitSeed = true; }
    else if (arg == "--command-delay") commandDelayTicks = static_cast<unsigned>(std::stoul(needVal("--command-delay")));
    else if (arg == "--commands") commandsPath = needVal("--commands");
    else if (arg == "--captures-file") capturesPath = needVal("--captures-file");
    else if (arg == "--stream-diff") streamDiffPath = needVal("--stream-diff");
    else if (arg == "--sample-every") sampleEvery = static_cast<unsigned>(std::stoul(needVal("--sample-every")));
    else if (arg == "--max-outlier-triptychs") maxOutlierTriptychs = static_cast<unsigned>(std::stoul(needVal("--max-outlier-triptychs")));
    else if (arg == "--stream-title") streamTitle = needVal("--stream-title");
    else if (arg == "--out-dir") outDir = needVal("--out-dir");
    else if (arg == "--sav") savPath = needVal("--sav");
    else if (arg == "--sav-base-tick") savBaseTick = static_cast<unsigned>(std::stoul(needVal("--sav-base-tick")));
    else if (arg == "--max-ticks") maxTicksOpt = static_cast<unsigned>(std::stoul(needVal("--max-ticks")));
    else if (arg == "--audio-trace") audioTracePath = needVal("--audio-trace");
    else if (arg == "--script-override") scriptOverridePath = needVal("--script-override");
    else if (arg == "--player-wzd") playerWzdPath = needVal("--player-wzd");
    else if (arg == "--auto-cut-level") autoCutLevel = true;
    else if (arg == "--disable-weather") disableWeather = true;
    else if (arg == "--disable-fow") disableFow = true;
    else if (arg == "--respect-tutorial-dialogue") respectTutorialDialogue = true;
    else if (arg == "--strict-pe32") strictPe32 = true;
    else throw std::runtime_error("Unknown argument: " + arg);
  }

  if (outDir.empty() || (capturesPath.empty() && streamDiffPath.empty()))
    throw std::runtime_error("Both --out-dir and either --captures-file or --stream-diff are required");

  fs::create_directories(outDir);

  std::vector<ScriptCmd> cmds;
  if (!commandsPath.empty())
    cmds = loadCommandFile(commandsPath);

  enc::InstalledMissionLoadOptions opts;
  opts.realm = realm;
  opts.regionId = regionId;
  opts.difficulty = difficulty;
  opts.seed = seed;
  opts.regionSeed = seed;
  opts.autoCompleteDialogue = !respectTutorialDialogue;
  if (!savPath.empty() && opts.autoCompleteDialogue)
    opts.autoDialogueDismissDelayTicks = 2u;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 96u;
  if (scriptOverridePath)
    opts.scriptOverrideText = readTextFile(*scriptOverridePath);
  if (playerWzdPath)
    opts.playerWizardPathOverride = *playerWzdPath;
  for (const auto &cmd : cmds) {
    if ((cmd.kind == "cast" || cmd.kind == "cast_owner") && !cmd.args.empty()) {
      const unsigned spId = static_cast<unsigned>(cmd.args[0]);
      if (std::find(opts.extraSpells.begin(), opts.extraSpells.end(), spId) == opts.extraSpells.end())
        opts.extraSpells.push_back(spId);
    }
  }

  if (!streamDiffPath.empty()) {
    std::FILE *streamFp = (streamDiffPath == "-") ? stdin : std::fopen(streamDiffPath.string().c_str(), "rb");
    if (!streamFp)
      throw std::runtime_error("Cannot open --stream-diff input: " + streamDiffPath.string());

    StreamPacket pkt;
    if (!readStreamPacket(streamFp, pkt)) {
      if (streamFp != stdin)
        std::fclose(streamFp);
      throw std::runtime_error("Stream-diff input contained 0 frames");
    }

    const recon::TerrainViewport vpOverride{
        pkt.hdr.viewLeft,
        pkt.hdr.viewTop,
        pkt.hdr.viewRight,
        pkt.hdr.viewBottom,
    };

    std::optional<enc::CampaignMissionSession::OriginalBattleImportReport> savImportReport;
    auto scenePtr = openSceneForConfig(
        install, savPath, realm, regionId, difficulty, seed,
        explicitRealm, explicitRegion, explicitDifficulty, explicitSeed,
        opts, vpOverride, strictPe32, disableWeather, disableFow, savImportReport);
    auto *mission = scenePtr->missionSession();

    if (!savPath.empty()) {
      for (const auto &cmd : cmds) {
        if (cmd.kind == "reseed" && cmd.tick == savBaseTick && !cmd.args.empty()) {
          mission->reseedSimulationRandom(std::uint32_t(cmd.args[0]));
        }
      }
    }

    std::vector<std::optional<game::Point>> capturedStopCells(cmds.size());
    bool directSavSlots = !savPath.empty();
    std::optional<unsigned> cachedDormantPrefix;
    unsigned currentTick = savPath.empty() ? 0u : savBaseTick;

    std::ofstream metricsOut(outDir / "metrics.jsonl");
    if (!metricsOut)
      throw std::runtime_error("Cannot open metrics.jsonl in " + outDir.string());

    std::vector<std::uint8_t> wineRgb;
    std::vector<std::uint8_t> nativeRgb;
    std::vector<std::uint8_t> prevWineRgb;
    std::vector<std::uint8_t> prevNativeRgb;
    struct BufferedNativeFrame {
      std::vector<std::uint8_t> rgb;
      StreamFrameHeader hdr{};
      int w = 0;
      int h = 0;
    };
    std::deque<BufferedNativeFrame> nativeHistory;
    StreamFrameHeader prevHdr{};
    double prevMae = 0.0;
    bool hasPrev = false;

    std::uint64_t frameCount = 0u;
    std::uint64_t reanchorCount = 0u;
    std::uint64_t speechCount = 0u;
    std::uint64_t outlierCount = 0u;
    std::uint64_t flickerCount = 0u;
    std::uint64_t outlierTriptychsSaved = 0u;
    std::uint64_t sampleTriptychsSaved = 0u;
    double sumMae = 0.0;
    double maxMae = 0.0;
    unsigned maxMaeTick = 0u;
    double minSsim = 1.0;
    double totalRenderMs = 0.0;
    double totalDiffMs = 0.0;
    const auto streamT0 = std::chrono::steady_clock::now();

    bool havePkt = true;
    while (havePkt) {
      bool didReanchor = false;
      if (!pkt.reanchorSavPath.empty()) {
        // Hot-reload Native EncounterScene from live Wine retail .sav checkpoint
        // without overriding the live saved PRNG seed!
        scenePtr.reset();
        savImportReport.reset();
        scenePtr = openSceneForConfig(
            install, fs::path(pkt.reanchorSavPath), realm, regionId, difficulty, seed,
            explicitRealm, explicitRegion, explicitDifficulty, /*explicitSeed=*/false,
            opts, vpOverride, strictPe32, disableWeather, disableFow, savImportReport);
        mission = scenePtr->missionSession();
        directSavSlots = true;
        cachedDormantPrefix.reset();
        currentTick = pkt.hdr.reanchorTick;
        hasPrev = false;
        nativeHistory.clear();
        didReanchor = true;
        ++reanchorCount;
      }

      // Keep EncounterScene's camera synced with Wine's [0x689969]/[0x68996d]
      // before stepping in post-death spectator mode so 0x004f2a9f stamps FOW
      // around the live Wine camera on every commit cycle and re-anchor load.
      if (scenePtr->committed().environment.localOwner < 0) {
        recon::TerrainCamera preCam = scenePtr->scene().camera();
        if (preCam.column != pkt.hdr.column || preCam.row != pkt.hdr.row) {
          preCam.column = pkt.hdr.column;
          preCam.row = pkt.hdr.row;
          scenePtr->setCamera(preCam);
        }
      }

      while (currentTick < pkt.hdr.renderedTick) {
        const unsigned nextT = currentTick + 1u;
        executeCommandsForTick(
            nextT, cmds, commandDelayTicks, directSavSlots,
            cachedDormantPrefix, capturedStopCells, mission);
        scenePtr->step();
        currentTick = nextT;
      }

      const auto tRender0 = std::chrono::steady_clock::now();
      auto &sc = *scenePtr;
      const auto dims = sc.committed().world.dimensions;
      recon::TerrainCamera cam = sc.scene().camera();
      cam.f11 = pkt.hdr.viewLeft;
      cam.f15 = pkt.hdr.viewTop;
      cam.f51 = pkt.hdr.viewW;
      cam.f55 = pkt.hdr.viewH;
      cam.view = static_cast<std::uint32_t>(pkt.hdr.view & 3);
      cam.column = pkt.hdr.column;
      cam.row = pkt.hdr.row;
      cam.f41 = pkt.hdr.tileZ;
      cam.f45 = pkt.hdr.offX;
      cam.f49 = pkt.hdr.offY;
      cam.f4d = pkt.hdr.offZ;
      if (!autoCutLevel) {
        cam.cutLevel = static_cast<std::uint32_t>(
            std::clamp(pkt.hdr.cutLevel, 1, std::max(1, dims.z)));
        cam.mode = static_cast<std::uint32_t>(std::clamp(pkt.hdr.cutMode, 0, 1));
        if (pkt.hdr.detailLevel > 0)
          sc.setTerrainDetailLevel(static_cast<std::uint32_t>(pkt.hdr.detailLevel));
      }
      recon::expandTerrainCameraWindow(
          cam,
          static_cast<std::uint32_t>(dims.x),
          static_cast<std::uint32_t>(dims.y),
          static_cast<std::uint32_t>(dims.z),
          vpOverride);
      sc.setLockRoofCutLevel(!autoCutLevel);
      sc.setCamera(cam);
      const QImage full = sc.present();
      sc.setLockRoofCutLevel(false);
      const auto tRender1 = std::chrono::steady_clock::now();

      const auto tDiff0 = std::chrono::steady_clock::now();
      int vw = 0, vh = 0;
      extractWineViewportRgb(pkt, wineRgb, vw, vh);
      QImage cropped = full.copy(pkt.hdr.viewLeft, pkt.hdr.viewTop, vw, vh)
                           .convertToFormat(QImage::Format_RGB888);
      if (cropped.width() != vw || cropped.height() != vh)
        cropped = cropped.scaled(vw, vh, Qt::IgnoreAspectRatio, Qt::FastTransformation);
      nativeRgb.resize(static_cast<std::size_t>(vw) * static_cast<std::size_t>(vh) * 3u);
      for (int y = 0; y < vh; ++y) {
        std::memcpy(nativeRgb.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(vw) * 3u,
                    cropped.constScanLine(y),
                    static_cast<std::size_t>(vw) * 3u);
      }

      FrameDiffMetrics m = computeFrameDiffMetrics(wineRgb, nativeRgb, vw, vh);
      int wineLagTicks = 0;
      if (hasPrev && prevWineRgb.size() == wineRgb.size() && prevNativeRgb.size() == nativeRgb.size()) {
        m.wineStepMae = computeStepMaeWorld(prevWineRgb, wineRgb, vw, vh);
        m.nativeStepMae = computeStepMaeWorld(prevNativeRgb, nativeRgb, vw, vh);

        // Under streaming capture load, Chaos.exe (0x00576895) simulates at 30 Hz
        // while rendering at 15 Hz (repeating the identical Xvfb framebuffer on
        // skipped odd ticks with wineStepMae == 0.0) and DirectDraw double-buffering
        // presents 1-2 sim ticks behind Native's synchronous post-step present.
        // Separate Wine's presentation skip/lag from genuine Native divergence:
        //   1. Exact Wine frame-skip (wineStepMae == 0.0): Wine did not render tick t,
        //      so compare against the best same-camera Native frame in t-1..t-3.
        //   2. High-motion Wine presentation lag (wineStepMae > 5.0 && mae > 16.0):
        //      Wine rendered a genuinely new frame that matches Native t-1 or t-2
        //      unambiguously (lagMae < 10.0 and lagMae + 8.0 < mae). Because Wine
        //      itself jumped > 5.0 MAE, this never masks a Native-only flicker.
        auto sameCamera = [](const StreamFrameHeader &a, const StreamFrameHeader &b) {
          return a.column == b.column && a.row == b.row && a.tileZ == b.tileZ &&
                 a.offX == b.offX && a.offY == b.offY && a.cutLevel == b.cutLevel &&
                 a.view == b.view;
        };
        const bool wineSkippedRender = (m.wineStepMae == 0.0);
        if (!didReanchor && m.maeRgb > 16.0 && (wineSkippedRender || m.wineStepMae > 5.0)) {
          const double origWineStep = m.wineStepMae;
          const double origNativeStep = m.nativeStepMae;
          const unsigned maxLag = wineSkippedRender ? 3u : 2u;
          double bestLagMae = m.maeRgb;
          std::optional<FrameDiffMetrics> bestLagMetrics;
          int bestLag = 0;
          for (const auto &hist : nativeHistory) {
            if (hist.w != vw || hist.h != vh || !sameCamera(hist.hdr, pkt.hdr))
              continue;
            if (pkt.hdr.renderedTick <= hist.hdr.renderedTick)
              continue;
            const unsigned lag = pkt.hdr.renderedTick - hist.hdr.renderedTick;
            if (lag < 1u || lag > maxLag)
              continue;
            FrameDiffMetrics cand = computeFrameDiffMetrics(wineRgb, hist.rgb, vw, vh);
            if (cand.maeRgb < bestLagMae) {
              bestLagMae = cand.maeRgb;
              bestLagMetrics = std::move(cand);
              bestLag = static_cast<int>(lag);
            }
          }
          const bool acceptLag =
              bestLagMetrics.has_value() &&
              (wineSkippedRender ? (bestLagMae < m.maeRgb)
                                 : (bestLagMae < 10.0 && bestLagMae + 8.0 < m.maeRgb));
          if (acceptLag) {
            m = std::move(*bestLagMetrics);
            m.wineStepMae = origWineStep;
            m.nativeStepMae = origNativeStep;
            wineLagTicks = bestLag;
          }
        }

        // A flicker spike is a sudden Native-only frame jump that diverges away from
        // Wine (never a re-anchor frame, never when Wine skipped rendering the tick,
        // never a frame that closely matches Wine <= 8.0 MAE, and never a frame
        // converging back toward Wine).
        const bool divergedFromWine =
            (m.maeRgb > 8.0) && ((m.maeRgb > prevMae + 2.0) || (m.maeRgb > 16.0));
        if (!didReanchor && !wineSkippedRender && divergedFromWine &&
            m.nativeStepMae > std::max(12.0, m.wineStepMae * 2.5 + 6.0)) {
          const bool camMoved = !sameCamera(prevHdr, pkt.hdr);
          // During SpeechBox transitions, Wine's Xvfb framebuffer can lag camera/roof
          // pans by 1 frame (wineStepMae ~ 0 while Native already follows the new camera).
          const bool speechPan =
              (prevHdr.speechActive != 0 || pkt.hdr.speechActive != 0) &&
              (camMoved || m.wineStepMae < 0.5);
          if (speechPan) {
            m.speechCameraScroll = true;
          } else {
            m.flickerSpike = true;
            ++flickerCount;
          }
        }
      }
      const auto tDiff1 = std::chrono::steady_clock::now();

      const double renderMs = std::chrono::duration<double, std::milli>(tRender1 - tRender0).count();
      const double diffMs = std::chrono::duration<double, std::milli>(tDiff1 - tDiff0).count();
      totalRenderMs += renderMs;
      totalDiffMs += diffMs;
      ++frameCount;
      sumMae += m.maeRgb;
      if (m.maeRgb > maxMae) {
        maxMae = m.maeRgb;
        maxMaeTick = pkt.hdr.renderedTick;
      }
      if (m.ssim < minSsim)
        minSsim = m.ssim;

      const double maxAbsBias = std::max({std::abs(m.colorBiasRgb[0]),
                                          std::abs(m.colorBiasRgb[1]),
                                          std::abs(m.colorBiasRgb[2])});
      const double blackDelta = std::abs(m.nativeBlackFrac - m.wineBlackFrac);
      const bool isSpeech =
          (pkt.hdr.speechActive != 0) ||
          (hasPrev && prevHdr.speechActive != 0);
      if (isSpeech)
        ++speechCount;
      const bool isOutlier =
          !isSpeech && ((m.maeRgb > 22.0) || (maxAbsBias > 14.0) || (blackDelta > 0.15) || m.flickerSpike);
      if (isOutlier)
        ++outlierCount;

      std::string savedTrip;
      const bool isSample =
          (frameCount == 1u) || didReanchor ||
          (sampleEvery > 0u && (frameCount % sampleEvery) == 0u);
      if (isSample) {
        const fs::path tp = outDir / "triptychs" /
                            ("sample_t" + std::to_string(pkt.hdr.renderedTick) +
                             "_f" + std::to_string(frameCount) + ".png");
        saveStreamTriptychPng(tp, streamTitle + (didReanchor ? " [REANCHOR]" : " [SAMPLE]"),
                              pkt.hdr, m, wineRgb, nativeRgb);
        savedTrip = tp.string();
        ++sampleTriptychsSaved;
      } else if (isOutlier && outlierTriptychsSaved < maxOutlierTriptychs) {
        const fs::path tp = outDir / "triptychs" /
                            ("outlier_t" + std::to_string(pkt.hdr.renderedTick) +
                             "_f" + std::to_string(frameCount) + ".png");
        saveStreamTriptychPng(tp, streamTitle + " [OUTLIER]",
                              pkt.hdr, m, wineRgb, nativeRgb);
        savedTrip = tp.string();
        ++outlierTriptychsSaved;
      }

      metricsOut << std::fixed << std::setprecision(4)
                 << "{\"frame\":" << frameCount
                 << ",\"tag\":" << pkt.hdr.tag
                 << ",\"tick\":" << pkt.hdr.renderedTick
                 << ",\"reanchored\":" << (didReanchor ? "true" : "false")
                 << ",\"mae\":" << std::setprecision(3) << m.maeRgb
                 << ",\"rmse\":" << m.rmseRgb
                 << ",\"ssim\":" << std::setprecision(4) << m.ssim
                 << ",\"bias\":[" << std::setprecision(3) << m.colorBiasRgb[0] << ","
                 << m.colorBiasRgb[1] << "," << m.colorBiasRgb[2] << "]"
                 << ",\"wineBlack\":" << std::setprecision(4) << m.wineBlackFrac
                 << ",\"nativeBlack\":" << m.nativeBlackFrac
                 << ",\"gt32Pct\":" << std::setprecision(2) << m.pctDiffGt32
                 << ",\"wineStepMae\":" << std::setprecision(3) << m.wineStepMae
                 << ",\"nativeStepMae\":" << m.nativeStepMae
                 << ",\"flicker\":" << (m.flickerSpike ? "true" : "false")
                 << ",\"speechActive\":" << (isSpeech ? "true" : "false")
                 << ",\"outlier\":" << (isOutlier ? "true" : "false")
                 << ",\"renderMs\":" << std::setprecision(2) << renderMs
                 << ",\"diffMs\":" << diffMs;
      if (wineLagTicks > 0)
        metricsOut << ",\"wineLag\":" << wineLagTicks;
      if (!savedTrip.empty())
        metricsOut << ",\"triptych\":\"" << savedTrip << "\"";
      metricsOut << "}\n";
      if ((frameCount & 31u) == 0u || didReanchor || isOutlier)
        metricsOut.flush();

      if (frameCount == 1u || didReanchor || (frameCount % 250u) == 0u) {
        const double elapsedS = std::chrono::duration<double>(
                                    std::chrono::steady_clock::now() - streamT0)
                                    .count();
        std::cout << std::fixed << std::setprecision(2)
                  << "[stream] frame=" << frameCount
                  << " tick=" << pkt.hdr.renderedTick
                  << (didReanchor ? " [REANCHOR]" : "")
                  << " mae=" << m.maeRgb
                  << " ssim=" << std::setprecision(4) << m.ssim
                  << std::setprecision(2)
                  << " renderMs=" << renderMs
                  << " diffMs=" << diffMs
                  << " outliers=" << outlierCount
                  << " flickers=" << flickerCount
                  << " wall=" << elapsedS << "s\n"
                  << std::flush;
      }

      if (!nativeHistory.empty() &&
          (nativeHistory.back().w != vw || nativeHistory.back().h != vh)) {
        nativeHistory.clear();
      }
      nativeHistory.push_back(BufferedNativeFrame{nativeRgb, pkt.hdr, vw, vh});
      while (nativeHistory.size() > 3u)
        nativeHistory.pop_front();

      prevWineRgb.swap(wineRgb);
      prevNativeRgb.swap(nativeRgb);
      prevHdr = pkt.hdr;
      prevMae = m.maeRgb;
      hasPrev = true;

      havePkt = readStreamPacket(streamFp, pkt);
    }

    metricsOut.flush();
    if (streamFp != stdin)
      std::fclose(streamFp);

    const double totalWallS = std::chrono::duration<double>(
                                  std::chrono::steady_clock::now() - streamT0)
                                  .count();
    std::ofstream sumOut(outDir / "stream_summary.json");
    sumOut << std::fixed << std::setprecision(4)
           << "{\n"
           << "  \"title\": \"" << streamTitle << "\",\n"
           << "  \"frameCount\": " << frameCount << ",\n"
           << "  \"reanchorCount\": " << reanchorCount << ",\n"
           << "  \"speechCount\": " << speechCount << ",\n"
           << "  \"outlierCount\": " << outlierCount << ",\n"
           << "  \"flickerCount\": " << flickerCount << ",\n"
           << "  \"sampleTriptychsSaved\": " << sampleTriptychsSaved << ",\n"
           << "  \"outlierTriptychsSaved\": " << outlierTriptychsSaved << ",\n"
           << "  \"meanMaeRgb\": " << (frameCount ? (sumMae / double(frameCount)) : 0.0) << ",\n"
           << "  \"maxMaeRgb\": " << maxMae << ",\n"
           << "  \"maxMaeTick\": " << maxMaeTick << ",\n"
           << "  \"minSsim\": " << minSsim << ",\n"
           << "  \"meanRenderMs\": " << (frameCount ? (totalRenderMs / double(frameCount)) : 0.0) << ",\n"
           << "  \"meanDiffMs\": " << (frameCount ? (totalDiffMs / double(frameCount)) : 0.0) << ",\n"
           << "  \"wallSeconds\": " << totalWallS << "\n"
           << "}\n";
    return 0;
  }

  auto captures = loadCapturesFile(capturesPath);
  if (captures.empty())
    throw std::runtime_error("No capture entries found in " + capturesPath.string());

  unsigned maxTick = savBaseTick;
  for (const auto &sp : captures)
    maxTick = std::max(maxTick, sp.renderedTick);
  if (maxTicksOpt)
    maxTick = std::max(maxTick, *maxTicksOpt);

  const recon::TerrainViewport vpOverride{
      captures.front().viewLeft,
      captures.front().viewTop,
      captures.front().viewRight,
      captures.front().viewBottom,
  };

  std::optional<enc::CampaignMissionSession::OriginalBattleImportReport> savImportReport;
  auto scenePtr = openSceneForConfig(
      install, savPath, realm, regionId, difficulty, seed,
      explicitRealm, explicitRegion, explicitDifficulty, explicitSeed,
      opts, vpOverride, strictPe32, disableWeather, disableFow, savImportReport);
  auto &sc = *scenePtr;
  auto *mission = sc.missionSession();

  // Live PureNativeBattleAudio -> SoundCatalogPlayer/Device trace + PCM health check.
  struct AudioTraceEntry {
    unsigned tick = 0;
    std::int32_t soundId = 0;
    std::int32_t concreteSoundId = 0;
    bool is3D = false;
    bool isLoop = false;
    std::int32_t volume = 0;
    std::int32_t pan = 0;
    mnm::audio::AudioChannel channel = mnm::audio::AudioChannel::spells;
    bool culled = false;
  };
  const bool traceAudio = !audioTracePath.empty();
  std::unique_ptr<mnm::shell::PureNativeBattleAudio> battleAudio;
  std::vector<AudioTraceEntry> audioEvents;
  unsigned currentAudioTick = savBaseTick;
  mnm::shell::BattleAudioSnapshot prevAudioSnap;
  std::size_t lastPowerSitePulses = 0u;
  std::size_t lastPowerSiteCharges = 0u;
  constexpr std::uint32_t kAudioSampleRate = 48000u;
  constexpr std::size_t kFramesPerTick = kAudioSampleRate / 20u; // 50 ms per 20 Hz game tick
  std::vector<std::int16_t> pcmTickBuf;
  std::uint64_t pcmTicksMixed = 0u;
  std::uint64_t pcmTotalFrames = 0u;
  std::uint64_t pcmNonZeroSamples = 0u;
  std::uint64_t pcmNanCount = 0u;
  std::uint64_t pcmClippedSamples = 0u;
  double pcmPeakAbs = 0.0;
  std::int32_t pcmPeakInt16 = 0;
  std::size_t audioMaxActiveVoices = 0u;
  std::size_t audioMaxActiveLoops = 0u;

  auto syncAudioListenerFromScene = [&]() {
    if (!battleAudio)
      return;
    const auto &cam = sc.scene().camera();
    const auto dims = sc.committed().world.dimensions;
    mnm::audio::SpatialListener2D listener;
    listener.x = float(cam.column);
    listener.y = float(cam.row);
    listener.orientation = std::uint8_t(cam.view & 3u);
    listener.isometric = true;
    listener.pe32SpatialModel = true;
    listener.mapWidth = float(dims.x);
    listener.mapHeight = float(dims.y);
    battleAudio->setListener(listener);
  };

  if (traceAudio) {
    battleAudio = std::make_unique<mnm::shell::PureNativeBattleAudio>();
    if (!battleAudio->startHeadlessOffline(install, kAudioSampleRate)) {
      throw std::runtime_error("PureNativeBattleAudio::startHeadlessOffline failed: " +
                               battleAudio->lastError().toStdString());
    }
    battleAudio->player()->setPlayTraceCallback(
        [&](const mnm::audio::SoundCatalogPlayer::PlayTraceRecord &rec) {
          audioEvents.push_back(AudioTraceEntry{
              currentAudioTick,
              rec.soundId,
              rec.concreteSoundId,
              rec.is3D,
              rec.isLoop,
              rec.volume,
              rec.pan,
              rec.channel,
              rec.culled,
          });
        });
    syncAudioListenerFromScene();
    const auto vis = sc.minimapVisibility();
    const auto prof = sc.encounterProfile();
    prevAudioSnap = mnm::shell::captureBattleAudioSnapshot(
        sc.committed(), sc.battle(), &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    lastPowerSitePulses = sc.totalPowerSiteAmbientPulses();
    lastPowerSiteCharges = sc.totalPowerSiteChargeActivations();
  }

  std::vector<std::optional<game::Point>> capturedStopCells(cmds.size());
  const bool directSavSlots = !savPath.empty();
  std::optional<unsigned> cachedDormantPrefix;

  auto doCaptureIfDue = [&](unsigned currentTick) {
    for (auto &sp : captures) {
      if (sp.captured || sp.renderedTick != currentTick)
        continue;
      sp.captured = true;
      const unsigned autoCut = sc.scene().camera().cutLevel;
      const auto dims = sc.committed().world.dimensions;
      recon::TerrainCamera cam = sc.scene().camera();
      cam.f11 = sp.viewLeft;
      cam.f15 = sp.viewTop;
      cam.f51 = sp.viewW;
      cam.f55 = sp.viewH;
      cam.view = static_cast<std::uint32_t>(sp.view & 3);
      cam.column = sp.column;
      cam.row = sp.row;
      cam.f41 = sp.tileZ;
      cam.f45 = sp.offX;
      cam.f49 = sp.offY;
      cam.f4d = sp.offZ;
      if (!autoCutLevel) {
        cam.cutLevel = static_cast<std::uint32_t>(
            std::clamp(sp.cutLevel, 1, std::max(1, dims.z)));
        cam.mode = static_cast<std::uint32_t>(std::clamp(sp.cutMode, 0, 1));
        if (sp.detailLevel > 0)
          sc.setTerrainDetailLevel(static_cast<std::uint32_t>(sp.detailLevel));
      }
      recon::expandTerrainCameraWindow(
          cam,
          static_cast<std::uint32_t>(dims.x),
          static_cast<std::uint32_t>(dims.y),
          static_cast<std::uint32_t>(dims.z),
          vpOverride);
      sc.setLockRoofCutLevel(!autoCutLevel);
      sc.setCamera(cam);
      const QImage full = sc.present();
      const QImage cropped = full.copy(sp.viewLeft, sp.viewTop, sp.viewW, sp.viewH);
      const fs::path pngPath = outDir / ("native_" + std::to_string(sp.tag) + ".png");
      const fs::path jsonPath = outDir / ("native_" + std::to_string(sp.tag) + ".json");
      if (!cropped.save(QString::fromStdString(pngPath.string())))
        throw std::runtime_error("Failed to save " + pngPath.string());
      writeCaptureMetadata(jsonPath, sp, sc, autoCut, pngPath.string(), savImportReport);
      sc.setLockRoofCutLevel(false);
    }
  };

  if (!savPath.empty()) {
    for (const auto &cmd : cmds) {
      if (cmd.kind == "reseed" && cmd.tick == savBaseTick && !cmd.args.empty()) {
        mission->reseedSimulationRandom(std::uint32_t(cmd.args[0]));
      }
    }
    doCaptureIfDue(savBaseTick);
  }

  const unsigned startLoopTick = savPath.empty() ? 1u : (savBaseTick + 1u);
  for (unsigned t = startLoopTick; t <= maxTick; ++t) {
    // Capture live actor positions on original stop tick for command-delay alignment.
    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      if (cmds[ci].kind == "stop" && cmds[ci].tick == t && !cmds[ci].args.empty()) {
        const auto &c = mission->continuation();
        if (auto slot = resolveActiveSlotIn(c, cmds[ci].args[0], directSavSlots, cachedDormantPrefix)) {
          const auto &p = c.world.creatures[*slot].ai.position;
          capturedStopCells[ci] = game::Point{p.x, p.y, p.z};
        }
      }
    }

    for (std::size_t ci = 0; ci < cmds.size(); ++ci) {
      const auto &cmd = cmds[ci];
      if (cmd.kind == "cam" || cmd.kind == "capture" || cmd.kind == "save" || cmd.kind == "iface_evt")
        continue;
      const unsigned effectiveTick =
          (cmd.kind == "reseed" || cmd.kind == "iface") ? cmd.tick : (cmd.tick + commandDelayTicks);
      if (effectiveTick != t)
        continue;
      const auto &c = mission->continuation();
      auto makeHandle = [&](int slot) -> std::optional<game::Handle> {
        auto resolved = resolveActiveSlotIn(c, slot, directSavSlots, cachedDormantPrefix);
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
          if (!cr.ai.active || cr.ai.health == 0u || cr.ai.type == 27u)
            continue;
          if (mission->pe32OwnerForNativeOwner(cr.ai.owner) != targetPe32Owner)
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

      try {
        if (cmd.kind == "reseed" && cmd.args.size() >= 1) {
          mission->reseedSimulationRandom(std::uint32_t(cmd.args[0]));
        } else if (cmd.kind == "iface" && cmd.args.size() >= 3) {
          const char *cname = ifaceCmdName(cmd.args[0]);
          if (cname && *cname) {
            std::optional<std::int32_t> spArg;
            std::optional<std::int32_t> crArg;
            if (cmd.args[1] >= 0) spArg = cmd.args[1];
            if (cmd.args[2] >= 0) crArg = cmd.args[2];
            mission->dispatchInterfaceCommand(cname, spArg, crArg);
          }
        } else if (cmd.kind == "move" && cmd.args.size() >= 4) {
          if (auto h = makeHandle(cmd.args[0])) {
            game::CreatureIntent intent;
            intent.actor = *h;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = {cmd.args[1], cmd.args[2], cmd.args[3]};
            mission->command(intent);
          }
        } else if (cmd.kind == "move_portal" && cmd.args.size() >= 1) {
          if (auto h = makeHandle(cmd.args[0])) {
            for (const auto &portal : mission->portals()) {
              if (!portal.open)
                continue;
              auto stand = mission->resolvePortalEntryStand(portal);
              const auto dst = stand ? *stand : portal.arenaPosition;
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {dst.x, dst.y, dst.z};
              mission->command(intent);
              break;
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
              mission->command(intent);
            }
          }
        } else if (cmd.kind == "move_item" && cmd.args.size() >= 2) {
          if (auto ah = makeHandle(cmd.args[0])) {
            for (const auto &obj : c.native.worldObjects) {
              if (!obj.active || int(obj.objectType) != cmd.args[1])
                continue;
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = {obj.position.x, obj.position.y, obj.position.z};
              mission->command(intent);
              break;
            }
          }
        } else if (cmd.kind == "stop" && cmd.args.size() >= 1) {
          if (auto h = makeHandle(cmd.args[0])) {
            if (capturedStopCells[ci]) {
              game::CreatureIntent intent;
              intent.actor = *h;
              intent.kind = game::CreatureOrderKind::move;
              intent.position = *capturedStopCells[ci];
              mission->command(intent);
            } else {
              (void)mission->stopPlayerGroup({*h});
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
            mission->command(intent);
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
                mission->command(intent);
              }
            } else if (auto ah = makeHandle(cmd.args[0])) {
              game::CreatureIntent intent;
              intent.actor = *ah;
              intent.kind = game::CreatureOrderKind::attack;
              intent.target = *th;
              mission->command(intent);
            }
          }
        } else if (cmd.kind == "cast" && cmd.args.size() >= 9) {
          if (auto ah = makeHandle(cmd.args[1])) {
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = static_cast<unsigned>(cmd.args[0]);
            const auto &srcPos = c.world.creatures[ah->slot].ai.position;
            if (cmd.args[6] < 0) {
              intent.position = {
                  std::max(1, srcPos.x + cmd.args[7]),
                  std::max(1, srcPos.y + cmd.args[8]),
                  srcPos.z};
            } else {
              intent.position = {cmd.args[6], cmd.args[7], cmd.args[8]};
            }
            if (cmd.args[2] == -2) {
              // Exact match to oracle_observer.c tgt_slot == -2: dynamically resolve
              // nearest living non-Hermes enemy to caster.
              const int casterOwner = c.world.creatures[ah->slot].ai.owner;
              int bestDist = 0x7fffffff;
              std::optional<unsigned> bestSlot;
              for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
                const auto &cr = c.world.creatures[s];
                if (!cr.ai.active || cr.ai.health == 0u || cr.ai.type == 27u)
                  continue;
                if (cr.ai.owner == casterOwner)
                  continue;
                if (s >= c.generations.size() || c.generations[s] == 0u)
                  continue;
                const int dx = std::abs(cr.ai.position.x - srcPos.x);
                const int dy = std::abs(cr.ai.position.y - srcPos.y);
                const int d = std::max(dx, dy);
                if (d < bestDist) {
                  bestDist = d;
                  bestSlot = s;
                }
              }
              if (bestSlot) {
                intent.target = game::Handle{*bestSlot, c.generations[*bestSlot]};
                const auto &tp = c.world.creatures[*bestSlot].ai.position;
                intent.position = {tp.x, tp.y, tp.z};
              } else {
                intent.position = {srcPos.x + 2, srcPos.y, srcPos.z};
              }
            } else if (cmd.args[2] >= 0) {
              intent.target = makeHandle(cmd.args[2]);
            } else if (cmd.args[2] == -2) {
              // Nearest living hostile creature to caster (mirrors MnmOracle -2 shorthand).
              int bestD2 = 0x7fffffff;
              std::optional<unsigned> bestSlot;
              for (unsigned s = 0u; s < c.world.creatures.size(); ++s) {
                const auto &cr = c.world.creatures[s];
                if (!cr.ai.active || cr.ai.health == 0u || cr.ai.owner == 0 || cr.ai.type == 27u)
                  continue;
                if (s >= c.generations.size() || c.generations[s] == 0u)
                  continue;
                const int dx = cr.ai.position.x - srcPos.x;
                const int dy = cr.ai.position.y - srcPos.y;
                const int d2 = dx * dx + dy * dy;
                if (d2 < bestD2) {
                  bestD2 = d2;
                  bestSlot = s;
                }
              }
              if (bestSlot) {
                intent.target = game::Handle{*bestSlot, c.generations[*bestSlot]};
                const auto &tp = c.world.creatures[*bestSlot].ai.position;
                intent.position = {tp.x, tp.y, tp.z};
              }
            }
            mission->command(intent);
          }
        } else if (cmd.kind == "cast_owner" && cmd.args.size() >= 3) {
          auto ah = makeHandle(cmd.args[1]);
          auto th = findLivingOwnerHandle(cmd.args[2]);
          if (ah && th) {
            const auto &tp = c.world.creatures[th->slot].ai.position;
            game::CreatureIntent intent;
            intent.actor = *ah;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = static_cast<unsigned>(cmd.args[0]);
            intent.target = *th;
            intent.position = {tp.x, tp.y, tp.z};
            mission->command(intent);
          }
        } else if (cmd.kind == "use_item" && cmd.args.size() >= 2) {
          if (auto ah = makeHandle(cmd.args[0])) {
            (void)mission->activateInventoryArtifact(
                ah->slot, static_cast<unsigned>(std::max(0, cmd.args[1])));
          }
        }
      } catch (const std::exception &) {
        // Refused cast/order mirrors Chaos.exe refusal without aborting capture.
      }
    }

    sc.step();
    const unsigned steppedTick = savPath.empty() ? sc.committed().native.tick : t;
    if (battleAudio) {
      currentAudioTick = steppedTick;
      syncAudioListenerFromScene();
      battleAudio->updateTerrainAmbient(mnm::shell::sampleTerrainAmbient(sc));
      const auto vis = sc.minimapVisibility();
      const auto prof = sc.encounterProfile();
      const auto afterSnap = mnm::shell::captureBattleAudioSnapshot(
          sc.committed(), sc.battle(), &vis,
          prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
      battleAudio->observeTransition(prevAudioSnap, afterSnap);
      prevAudioSnap = afterSnap;
      const auto pulses = sc.totalPowerSiteAmbientPulses();
      if (pulses > lastPowerSitePulses) {
        lastPowerSitePulses = pulses;
        if (const auto cell = sc.lastPowerSiteAmbientCell()) {
          mnm::audio::SpatialEmitter2D em;
          em.x = float(cell->x);
          em.y = float(cell->y);
          em.baseAttenuation = -600;
          battleAudio->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
        }
      }
      const auto charges = sc.totalPowerSiteChargeActivations();
      if (charges > lastPowerSiteCharges) {
        lastPowerSiteCharges = charges;
        if (const auto cell = sc.lastPowerSiteChargeCell()) {
          mnm::audio::SpatialEmitter2D em;
          em.x = float(cell->x);
          em.y = float(cell->y);
          em.baseAttenuation = -300;
          battleAudio->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 250u);
        }
      }
      battleAudio->advanceClockForTests(50u);
      audioMaxActiveVoices =
          std::max(audioMaxActiveVoices, battleAudio->player()->activeVoiceCount());
      audioMaxActiveLoops =
          std::max(audioMaxActiveLoops, battleAudio->activeLoopCount());
      if (battleAudio->player()->mixStereo(kFramesPerTick, pcmTickBuf) == mnm::audio::Error::ok) {
        ++pcmTicksMixed;
        pcmTotalFrames += kFramesPerTick;
        for (const std::int16_t s : pcmTickBuf) {
          if (s != 0)
            ++pcmNonZeroSamples;
          const std::int32_t absInt = std::abs(static_cast<std::int32_t>(s));
          if (absInt > pcmPeakInt16)
            pcmPeakInt16 = absInt;
          const double norm = static_cast<double>(absInt) / 32768.0;
          if (!std::isfinite(norm)) {
            ++pcmNanCount;
          } else {
            if (norm > pcmPeakAbs)
              pcmPeakAbs = norm;
            if (norm > 0.99)
              ++pcmClippedSamples;
          }
        }
      }
    }
    doCaptureIfDue(steppedTick);
  }

  for (const auto &sp : captures) {
    if (!sp.captured)
      throw std::runtime_error("Never reached capture tick " + std::to_string(sp.renderedTick));
  }

  if (battleAudio) {
    const std::size_t loopsBeforeTeardown = battleAudio->activeLoopCount();
    const std::uint64_t playedTotal = battleAudio->playedCount();
    const std::uint64_t culledTotal = battleAudio->culledDistanceCount();
    // Mission teardown: clear all managed & ambient loops and verify zero lingering loops.
    battleAudio->clearLoops();
    battleAudio->setCountdownAlarmActive(false);
    const std::size_t lingeringLoops =
        battleAudio->activeLoopCount() + battleAudio->audibleLoopCount() +
        battleAudio->ambientLoopCount();
    battleAudio->stop();

    if (audioTracePath.has_parent_path())
      fs::create_directories(audioTracePath.parent_path());
    std::ofstream aout(audioTracePath);
    if (!aout)
      throw std::runtime_error("Cannot open audio trace output: " + audioTracePath.string());
    aout << "{\n"
         << "  \"playedCount\": " << playedTotal << ",\n"
         << "  \"culledDistanceCount\": " << culledTotal << ",\n"
         << "  \"pcmHealth\": {\n"
         << "    \"sampleRate\": " << kAudioSampleRate << ",\n"
         << "    \"ticksMixed\": " << pcmTicksMixed << ",\n"
         << "    \"totalFramesMixed\": " << pcmTotalFrames << ",\n"
         << "    \"nonZeroSamples\": " << pcmNonZeroSamples << ",\n"
         << "    \"nanCount\": " << pcmNanCount << ",\n"
         << "    \"peakAbs\": " << std::fixed << std::setprecision(6) << pcmPeakAbs << ",\n"
         << "    \"peakInt16\": " << pcmPeakInt16 << ",\n"
         << "    \"clippedSamples\": " << pcmClippedSamples << ",\n"
         << "    \"clippingFlagged\": " << (pcmPeakAbs > 0.99 ? "true" : "false") << ",\n"
         << "    \"maxActiveVoices\": " << audioMaxActiveVoices << ",\n"
         << "    \"maxActiveLoops\": " << audioMaxActiveLoops << ",\n"
         << "    \"activeLoopsBeforeTeardown\": " << loopsBeforeTeardown << ",\n"
         << "    \"lingeringLoopVoicesAfterEnd\": " << lingeringLoops << "\n"
         << "  },\n"
         << "  \"events\": [\n";
    for (std::size_t i = 0; i < audioEvents.size(); ++i) {
      const auto &ev = audioEvents[i];
      if (i)
        aout << ",\n";
      aout << "    {\"tick\":" << ev.tick
           << ",\"soundId\":" << ev.soundId
           << ",\"concreteSoundId\":" << ev.concreteSoundId
           << ",\"is3D\":" << (ev.is3D ? "true" : "false")
           << ",\"isLoop\":" << (ev.isLoop ? "true" : "false")
           << ",\"volume\":" << ev.volume
           << ",\"pan\":" << ev.pan
           << ",\"channel\":\"" << audioChannelName(ev.channel) << "\""
           << ",\"culled\":" << (ev.culled ? "true" : "false") << "}";
    }
    aout << "\n  ]\n}\n";
  }
  return 0;
} catch (const std::exception &ex) {
  std::cerr << "native-visual-parity-capture FAIL: " << ex.what() << "\n";
  return 1;
}
