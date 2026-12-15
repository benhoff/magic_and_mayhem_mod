#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include <QApplication>
#include <QPainter>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;

struct RegionSpec {
  const char *realm;
  std::int32_t regionId;
};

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

std::vector<RegionSpec> allInstalledRegions() {
  std::vector<RegionSpec> out;
  for (std::int32_t r = 1; r <= 9; ++r)
    out.push_back({"Celtic", r});
  for (std::int32_t r = 1; r <= 12; ++r)
    out.push_back({"Greek", r});
  for (std::int32_t r = 1; r <= 16; ++r)
    out.push_back({"Medieval", r});
  return out;
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: all-regions-scene-sweep-test INSTALL_ROOT [Realm[:RegionId]]\n";
    return 2;
  }
  const std::filesystem::path install(argv[1]);
  std::string filterRealm;
  std::optional<std::int32_t> filterRegion;
  if (argc >= 3) {
    const std::string arg(argv[2]);
    const auto colon = arg.find(':');
    if (colon == std::string::npos) {
      filterRealm = arg;
    } else {
      filterRealm = arg.substr(0, colon);
      filterRegion = std::stoi(arg.substr(colon + 1));
    }
  }

  const auto started = std::chrono::steady_clock::now();
  const auto specs = allInstalledRegions();
  unsigned passed = 0;
  unsigned total = 0;
  std::vector<std::string> failures;

  for (const auto &spec : specs) {
    if (!filterRealm.empty() && filterRealm != spec.realm)
      continue;
    if (filterRegion && *filterRegion != spec.regionId)
      continue;
    ++total;
    const auto t0 = std::chrono::steady_clock::now();
    const std::string tag = std::string(spec.realm) + "/REGION" + std::to_string(spec.regionId);
    try {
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
      opts.poolCapacity = 24u;
      opts.startingMana = 200u;

      auto scene = scene::EncounterScene::createMission(install, opts);
      if (!scene.isCampaignMission())
        throw std::runtime_error("EncounterScene not in campaign mission mode");
      const auto ms0 = scene.missionStatus();
      const auto st0 = scene.battle();
      if (!ms0 || !st0)
        throw std::runtime_error("missing missionStatus or BattleStatus");
      if (st0->result != scene::BattleResult::playing)
        throw std::runtime_error("mission did not start in playing state");

      const auto dims = scene.committed().world.dimensions;
      if (dims.x < 60 || dims.y < 60 || dims.z < 10) {
        throw std::runtime_error("unexpected stitched dimensions: " +
                                 std::to_string(dims.x) + "x" + std::to_string(dims.y) + "x" +
                                 std::to_string(dims.z));
      }
      const auto regionNodes = scene.committed().native.regions.size();
      if (regionNodes == 0 || regionNodes > 4096) {
        throw std::runtime_error("regional navigation nodes out of bounds: " +
                                 std::to_string(regionNodes));
      }

      const auto img0 = scene.present();
      if (img0.width() != 1120 || img0.height() != 640)
        throw std::runtime_error("unexpected viewport size");
      const double lit0 = nonBlackFraction(img0);
      if (lit0 <= 0.15) {
        std::ostringstream oss;
        oss << "initial frame mostly blank (lit=" << std::fixed << std::setprecision(3) << lit0 << ")";
        throw std::runtime_error(oss.str());
      }

      // Step 4 ticks, acknowledging any early scripted dialogue cleanly.
      unsigned dialoguesAcked = 0;
      for (int t = 0; t < 4; ++t) {
        if (const auto ms = scene.missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue) {
          if (!scene.acknowledgeMissionDialogue(ms->pendingDialogue->eventId))
            throw std::runtime_error("failed to acknowledge early mission dialogue");
          ++dialoguesAcked;
        }
        scene.step();
      }
      auto imgStep = scene.present();
      const double lit1 = nonBlackFraction(imgStep);
      if (lit1 <= 0.15) {
        std::ostringstream oss;
        oss << "post-step frame mostly blank (lit=" << std::fixed << std::setprecision(3) << lit1 << ")";
        throw std::runtime_error(oss.str());
      }

      // Build HUD snapshot + paint overlays.
      scene::EncounterHudViewState view;
      view.revision = 1;
      view.mode = encounter::BattleMode::roster;
      view.commanderEnabled = true;
      view.selection = {st0->wizard};
      const auto hud = scene::buildEncounterHudSnapshot(scene, view);
      if (hud.missionTitle.isEmpty() || hud.objectives.size() < 3)
        throw std::runtime_error("HUD mission title or objectives missing");
      if (hud.minimap.visibility.size() != std::size_t(dims.x) * std::size_t(dims.y))
        throw std::runtime_error("HUD minimap FoW visibility grid size mismatch");
      if (hud.wizard.portrait.isNull() || hud.wizard.spells.empty())
        throw std::runtime_error("HUD wizard portrait or spells missing");
      {
        QPainter painter(&imgStep);
        scene::paintEncounterOverlays(painter, scene, view.selection, view.mode);
      }

      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
      std::cout << "[PASS] " << std::left << std::setw(18) << tag
                << " " << std::setw(36) << ms0->regionName
                << " " << dims.x << "x" << dims.y << "x" << dims.z
                << " nav=" << regionNodes
                << " lit=" << std::fixed << std::setprecision(2) << (lit0 * 100.0) << "%"
                << " pops=" << st0->realmPowerSites.size()
                << " spells=" << hud.wizard.spells.size()
                << " dlgs=" << dialoguesAcked
                << " ms=" << ms << '\n';
      ++passed;
    } catch (const std::exception &error) {
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
      std::cerr << "[FAIL] " << tag << " (" << ms << "ms): " << error.what() << '\n';
      failures.push_back(tag + ": " + error.what());
    }
  }

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  std::cout << "all-regions-scene-sweep-test SUMMARY: passed=" << passed << "/" << total
            << " failed=" << failures.size() << " total_ms=" << totalMs << '\n';
  if (!failures.empty()) {
    std::cerr << "Failures:\n";
    for (const auto &f : failures)
      std::cerr << "  - " << f << '\n';
    return 1;
  }
  return 0;
} catch (const std::exception &error) {
  std::cerr << "all-regions-scene-sweep-test FATAL: " << error.what() << '\n';
  return 1;
}
