#include "completion_bot/bot_search.hpp"

#include <algorithm>
#include <execinfo.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace mnm::completion_bot;

namespace {

std::string jsonEscape(const std::string &s) {
  std::ostringstream oss;
  for (unsigned char ch : s) {
    switch (ch) {
    case '"': oss << "\\\""; break;
    case '\\': oss << "\\\\"; break;
    case '\n': oss << "\\n"; break;
    case '\r': oss << "\\r"; break;
    case '\t': oss << "\\t"; break;
    default:
      if (ch < 0x20u) {
        oss << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(ch)
            << std::dec;
      } else {
        oss << static_cast<char>(ch);
      }
      break;
    }
  }
  return oss.str();
}

void writeJsonReport(const fs::path &path, const std::vector<RegionRunResult> &results) {
  std::ofstream ofs(path);
  if (!ofs)
    throw std::runtime_error("Cannot open json report output: " + path.string());
  ofs << "[\n";
  for (std::size_t i = 0u; i < results.size(); ++i) {
    const auto &r = results[i];
    ofs << "  {\n"
        << "    \"realm\": \"" << jsonEscape(r.spec.realm) << "\",\n"
        << "    \"regionId\": " << r.spec.regionId << ",\n"
        << "    \"regionName\": \"" << jsonEscape(r.regionName) << "\",\n"
        << "    \"victory\": " << (r.victory ? "true" : "false") << ",\n"
        << "    \"defeat\": " << (r.defeat ? "true" : "false") << ",\n"
        << "    \"checkpointOk\": " << (r.checkpointOk ? "true" : "false") << ",\n"
        << "    \"failureCategory\": \"" << failureCategoryName(r.failureCategory) << "\",\n"
        << "    \"ticks\": " << r.ticks << ",\n"
        << "    \"eventsDone\": " << r.eventsDone << ",\n"
        << "    \"eventsTotal\": " << r.eventsTotal << ",\n"
        << "    \"criticalDone\": " << r.criticalDone << ",\n"
        << "    \"criticalTotal\": " << r.criticalTotal << ",\n"
        << "    \"doorsOpened\": " << r.doorsOpened << ",\n"
        << "    \"enemiesKilled\": " << r.enemiesKilled << ",\n"
        << "    \"castsIssued\": " << r.castsIssued << ",\n"
        << "    \"movesIssued\": " << r.movesIssued << ",\n"
        << "    \"branchesExplored\": " << r.branchesExplored << ",\n"
        << "    \"winningArm\": \"" << jsonEscape(r.winningArm) << "\",\n"
        << "    \"bossMinHpPct\": " << r.bossMinHpPct << ",\n"
        << "    \"bossMinHpName\": \"" << jsonEscape(r.bossMinHpName) << "\",\n"
        << "    \"uniqueVisitedCells\": " << r.uniqueVisitedCells << ",\n"
        << "    \"manaStarvedPct\": " << r.manaStarvedPct << ",\n"
        << "    \"stagnantTicks\": " << r.stagnantTicks << ",\n";
    if (r.stuckSampleCell) {
      ofs << "    \"stuckSampleCell\": [" << r.stuckSampleCell->x << ", "
          << r.stuckSampleCell->y << ", " << r.stuckSampleCell->z << "],\n";
    } else {
      ofs << "    \"stuckSampleCell\": null,\n";
    }
    ofs << "    \"armTimeline\": [";
    for (std::size_t ti = 0u; ti < r.armTimeline.size(); ++ti) {
      if (ti > 0u)
        ofs << ", ";
      ofs << "{\"tick\": " << r.armTimeline[ti].first << ", \"arm\": \""
          << jsonEscape(r.armTimeline[ti].second) << "\"}";
    }
    ofs << "],\n"
        << "    \"wallMs\": " << std::fixed << std::setprecision(1) << r.wallMs << ",\n"
        << "    \"failureReason\": \"" << jsonEscape(r.failureReason) << "\"\n"
        << "  }" << (i + 1u < results.size() ? "," : "") << "\n";
  }
  ofs << "]\n";
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: " << argv[0]
              << " <game-install-root> [--realm Celtic|Greek|Medieval] [--region N] [--ticks N]"
                 " [--max-ticks N] [--load-sav PATH] [--reseed SEED] [--strict-pe32]"
                 " [--pe32-dual-owner-brain] [--dump-oracle-script PATH] [--verify-tape] [--no-search]"
                 " [--no-milestone-beam] [--search-budget-ms N] [--search-budget-ticks N]"
                 " [--arm NAME] [--hint-arm NAME] [--json-report PATH]"
                 " [--smoke] [--quiet] [--verbose]\n";
    return 2;
  }
  const fs::path installRoot(argv[1]);
  std::string realmFilter;
  std::optional<std::int32_t> regionFilter;
  std::optional<std::int32_t> difficultyOverride;
  std::optional<std::uint32_t> maxTicksOverride;
  BotOracleOptions oracleOpts;
  fs::path jsonReportPath;
  bool verbose = true;
  bool noCatch = false;
  bool smokeOnly = false;

  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg == "--realm" && i + 1 < argc)
      realmFilter = argv[++i];
    else if (arg == "--region" && i + 1 < argc)
      regionFilter = std::stoi(argv[++i]);
    else if (arg == "--difficulty" && i + 1 < argc)
      difficultyOverride = std::clamp(std::stoi(argv[++i]), 0, 3);
    else if ((arg == "--ticks" || arg == "--max-ticks") && i + 1 < argc)
      maxTicksOverride = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    else if (arg == "--load-sav" && i + 1 < argc)
      oracleOpts.loadSavPath = argv[++i];
    else if (arg == "--reseed" && i + 1 < argc)
      oracleOpts.reseed = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    else if (arg == "--strict-pe32")
      oracleOpts.strictPe32 = true;
    else if (arg == "--pe32-dual-owner-brain")
      oracleOpts.pe32DualOwnerBrain = true;
    else if (arg == "--dump-oracle-script" && i + 1 < argc)
      oracleOpts.dumpOracleScriptPath = argv[++i];
    else if (arg == "--verify-tape")
      oracleOpts.verifyTapeReplay = true;
    else if (arg == "--no-search")
      oracleOpts.enableSearch = false;
    else if (arg == "--no-milestone-beam")
      oracleOpts.enableMilestoneBeam = false;
    else if (arg == "--search-budget-ms" && i + 1 < argc)
      oracleOpts.searchBudgetMs = static_cast<std::uint64_t>(std::stoull(argv[++i]));
    else if (arg == "--search-budget-ticks" && i + 1 < argc)
      oracleOpts.searchBudgetTicks = static_cast<std::uint64_t>(std::stoull(argv[++i]));
    else if (arg == "--arm" && i + 1 < argc)
      oracleOpts.forceArmName = argv[++i];
    else if (arg == "--hint-arm" && i + 1 < argc)
      oracleOpts.hintArmName = argv[++i];
    else if (arg == "--json-report" && i + 1 < argc)
      jsonReportPath = argv[++i];
    else if (arg == "--quiet")
      verbose = false;
    else if (arg == "--verbose")
      verbose = true;
    else if (arg == "--no-catch")
      noCatch = true;
    else if (arg == "--smoke")
      smokeOnly = true;
  }
  if (noCatch) {
    std::set_terminate([]() {
      void *bt[48];
      const int n = backtrace(bt, 48);
      std::cerr << "\n=== TERMINATE BACKTRACE ===\n";
      backtrace_symbols_fd(bt, n, 2);
      std::_Exit(134);
    });
  }

  const auto all = all37Regions();
  std::vector<RegionSpec> specs;
  if (smokeOnly) {
    const std::vector<std::pair<std::string, std::int32_t>> smokeList = {
        {"Celtic", 1},   {"Celtic", 2},   {"Celtic", 9},   {"Greek", 2},    {"Greek", 3},
        {"Greek", 6},    {"Greek", 9},    {"Greek", 11},   {"Greek", 12},   {"Medieval", 3},
        {"Medieval", 6}, {"Medieval", 7}, {"Medieval", 11}, {"Medieval", 15}};
    for (const auto &s : all) {
      for (const auto &m : smokeList) {
        if (s.realm == m.first && s.regionId == m.second)
          specs.push_back(s);
      }
    }
  } else {
    for (const auto &s : all) {
      if (!realmFilter.empty() && !iequals(s.realm, realmFilter))
        continue;
      if (regionFilter && s.regionId != *regionFilter)
        continue;
      specs.push_back(s);
    }
  }

  std::size_t passed = 0u;
  std::size_t failed = 0u;
  double totalMs = 0.0;
  std::vector<RegionRunResult> jsonResults;
  jsonResults.reserve(specs.size());

  for (const auto &s : specs) {
    const std::uint32_t regionTicks = maxTicksOverride.value_or(
        (s.realm == "Medieval" && s.regionId == 16)
            ? 155000u
            : ((s.realm == "Medieval" && s.regionId == 10)
                   ? 36000u
                   : (((s.realm == "Medieval" && s.regionId == 12) ||
                       (s.realm == "Greek" && (s.regionId == 4 || s.regionId == 10)))
                          ? 26000u
                          : 18000u)));
    auto runOne = [&]() {
      const auto r = runCompletionBotWithSearch(installRoot, s, regionTicks, verbose,
                                                difficultyOverride, oracleOpts);
      jsonResults.push_back(r);
      totalMs += r.wallMs;
      const bool tapeModeOk = !oracleOpts.dumpOracleScriptPath.empty();
      if (r.victory || tapeModeOk) {
        ++passed;
        std::cout << (r.victory ? "[VICTORY] " : "[TAPE_OK] ") << std::left << std::setw(8)
                  << s.realm << " R" << std::setw(2) << s.regionId << " | " << std::setw(32)
                  << r.regionName.substr(0, 32)
                  << " | ticks=" << std::setw(5) << r.ticks
                  << " ev=" << std::setw(3) << r.eventsDone << "/" << std::setw(3) << r.eventsTotal
                  << " kills=" << std::setw(2) << r.enemiesKilled
                  << " doors=" << r.doorsOpened
                  << " casts=" << std::setw(3) << r.castsIssued
                  << " ckpt=" << (r.checkpointOk ? "OK" : "SKIP")
                  << " arm=" << r.winningArm
                  << " br=" << r.branchesExplored
                  << " | " << std::fixed << std::setprecision(1) << r.wallMs << "ms\n";
      } else {
        ++failed;
        std::cout << "[STALLED] " << std::left << std::setw(8) << s.realm << " R"
                  << std::setw(2) << s.regionId << " | " << std::setw(32)
                  << r.regionName.substr(0, 32)
                  << " | cat=" << failureCategoryName(r.failureCategory)
                  << " br=" << r.branchesExplored << " " << r.failureReason << " ("
                  << std::fixed << std::setprecision(1) << r.wallMs << "ms)\n";
      }
    };
    if (noCatch) {
      runOne();
    } else {
      try {
        runOne();
      } catch (const std::exception &ex) {
        ++failed;
        RegionRunResult errRes;
        errRes.spec = s;
        errRes.failureCategory = FailureCategory::Exception;
        errRes.failureReason = ex.what();
        jsonResults.push_back(errRes);
        std::cout << "[EXCEPT ] " << std::left << std::setw(8) << s.realm << " R"
                  << std::setw(2) << s.regionId << " | " << ex.what() << "\n";
      }
    }
  }

  if (!jsonReportPath.empty())
    writeJsonReport(jsonReportPath, jsonResults);

  std::cout << "\nLIVE 37-REGION COMPLETION BOT SUMMARY: victory=" << passed << "/"
            << specs.size() << " failed=" << failed << " totalMs=" << std::fixed
            << std::setprecision(1) << totalMs << "\n";
  return failed == 0u ? 0 : 1;
}
