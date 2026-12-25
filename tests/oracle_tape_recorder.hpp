#pragma once

#include "../apps/command-session/native_geometry.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::test_oracle {

// Translates authentic CampaignMissionSession intents into MNM_ORACLE_CMD_SCRIPT
// lines matching runtime/differential-oracle/oracle_observer.c and
// apps/native-encounter/pe32_parity_dump_main.cpp.
class OracleTapeRecorder final {
public:
  explicit OracleTapeRecorder(bool enabled = false,
                              unsigned commandDelayTicks = 2u,
                              bool directSlotIndices = false)
      : enabled_(enabled),
        commandDelayTicks_(commandDelayTicks),
        directSlotIndices_(directSlotIndices) {}

  bool enabled() const { return enabled_; }
  void setEnabled(bool enabled) { enabled_ = enabled; }
  void setBaseTick(unsigned baseTick) { baseTick_ = baseTick; }
  unsigned baseTick() const { return baseTick_; }
  void setDirectSlotIndices(bool direct) { directSlotIndices_ = direct; }
  std::size_t commandCount() const { return commandCount_; }

  void recordComment(std::string_view comment) {
    if (!enabled_)
      return;
    lines_.push_back(std::string("# ") + std::string(comment));
  }

  void recordReseed(unsigned tick, std::uint32_t seed) {
    if (!enabled_)
      return;
    std::ostringstream oss;
    oss << "reseed " << tick << ' ' << seed;
    lines_.push_back(oss.str());
    ++commandCount_;
  }

  // Maps a native creature pool slot to the logical PE32 slot used by
  // oracle_observer.c and pe32_parity_dump_main.cpp::resolveActiveSlotIn.
  int logicalSlotForNative(const mnm::command_session::Continuation &c,
                           unsigned nativeSlot) {
    if (nativeSlot == 0u)
      return 0;
    // When restored from a retail .sav, applyOriginalSavedWorld records each actor's
    // exact PE32 creature pool ID in c.native.pe32PhaseSlots[nativeSlot].
    if (nativeSlot < c.native.pe32PhaseSlots.size() &&
        c.native.pe32PhaseSlots[nativeSlot] != UINT32_MAX) {
      return static_cast<int>(c.native.pe32PhaseSlots[nativeSlot]);
    }
    if (directSlotIndices_)
      return static_cast<int>(nativeSlot);
    if (!cachedDormantPrefix_.has_value()) {
      unsigned prefix = 0u;
      for (unsigned s = 1u; s < c.world.creatures.size(); ++s) {
        const auto &r = c.world.creatures[s].ai;
        if (!r.active && r.health == 0u && !r.corpseA && !r.corpseB &&
            !r.history && !r.recent) {
          ++prefix;
        } else {
          cachedDormantPrefix_ = prefix;
          break;
        }
      }
    }
    const unsigned prefix = cachedDormantPrefix_.value_or(0u);
    if (nativeSlot >= prefix)
      return static_cast<int>(nativeSlot - prefix);
    return static_cast<int>(nativeSlot);
  }

  // Record an authentic CreatureIntent that executes before simulation tick `execSimTick`.
  // Non-reseed NetClient commands are shifted earlier by `commandDelayTicks_` so
  // Chaos.exe's NetClient turn buffer and pe32_parity_dump execute them on `execSimTick`.
  void recordIntent(unsigned execSimTick,
                    const mnm::command_session::Continuation &c,
                    const mnm::game::CreatureIntent &intent) {
    if (!enabled_)
      return;
    if (execSimTick <= baseTick_ + commandDelayTicks_)
      return;
    const unsigned cmdTick = execSimTick - commandDelayTicks_;
    const int srcSlot = logicalSlotForNative(c, intent.actor.slot);
    if (srcSlot < 0)
      return;

    std::ostringstream oss;
    switch (intent.kind) {
    case mnm::game::CreatureOrderKind::move: {
      oss << "move " << cmdTick << ' ' << srcSlot << ' '
          << intent.position.x << ' ' << intent.position.y << ' ' << intent.position.z;
      break;
    }
    case mnm::game::CreatureOrderKind::attack: {
      if (!intent.target)
        return;
      const int tgtSlot = logicalSlotForNative(c, intent.target->slot);
      if (tgtSlot < 0)
        return;
      oss << "attack " << cmdTick << ' ' << srcSlot << ' ' << tgtSlot;
      break;
    }
    case mnm::game::CreatureOrderKind::cast: {
      int tgtSlot = -1;
      mnm::game::Point aim = intent.position;
      if (intent.target) {
        tgtSlot = logicalSlotForNative(c, intent.target->slot);
        if (aim.x == 0 && aim.y == 0 && aim.z == 0 &&
            intent.target->slot < c.world.creatures.size()) {
          const auto &tp = c.world.creatures[intent.target->slot].ai.position;
          aim = {tp.x, tp.y, tp.z};
        }
      } else if (aim.x == 0 && aim.y == 0 && aim.z == 0 &&
                 intent.actor.slot < c.world.creatures.size()) {
        const auto &sp = c.world.creatures[intent.actor.slot].ai.position;
        aim = {sp.x, sp.y, sp.z};
      }
      // Pass -1 -1 -1 for src coords so Wine oracle_observer.c resolves live caster
      // position at command dispatch time (matching pe32_parity_dump_main.cpp).
      oss << "cast " << cmdTick << ' ' << intent.spell << ' ' << srcSlot << ' ' << tgtSlot
          << " -1 -1 -1 "
          << std::max(0, aim.x) << ' ' << std::max(0, aim.y) << ' ' << std::max(0, aim.z);
      break;
    }
    default:
      return;
    }

    lines_.push_back(oss.str());
    ++commandCount_;
  }

  void recordStop(unsigned execSimTick,
                  const mnm::command_session::Continuation &c,
                  unsigned actorSlot) {
    if (!enabled_)
      return;
    if (execSimTick <= baseTick_ + commandDelayTicks_)
      return;
    const unsigned cmdTick = execSimTick - commandDelayTicks_;
    const int srcSlot = logicalSlotForNative(c, actorSlot);
    if (srcSlot < 0)
      return;
    std::ostringstream oss;
    oss << "stop " << cmdTick << ' ' << srcSlot;
    lines_.push_back(oss.str());
    ++commandCount_;
  }

  void recordUseItem(unsigned execSimTick,
                     const mnm::command_session::Continuation &c,
                     unsigned actorSlot,
                     unsigned invIndex) {
    if (!enabled_)
      return;
    if (execSimTick <= baseTick_ + commandDelayTicks_)
      return;
    const unsigned cmdTick = execSimTick - commandDelayTicks_;
    const int srcSlot = logicalSlotForNative(c, actorSlot);
    if (srcSlot < 0)
      return;
    std::ostringstream oss;
    oss << "use_item " << cmdTick << ' ' << srcSlot << ' ' << invIndex;
    lines_.push_back(oss.str());
    ++commandCount_;
  }

  static int ifaceCommandId(std::string_view name) {
    std::string up(name);
    std::transform(up.begin(), up.end(), up.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    if (up == "SPELL_SELECTED" || up == "SPELL_SELECT") return 1;
    if (up == "SPELL_CAST") return 2;
    if (up == "CREATURE_SELECTED" || up == "CREATURE_SELECT") return 3;
    if (up == "MOVEMENT_ORDER" || up == "CREATURE_MOVED") return 4;
    if (up == "FLYING_ORDER") return 5;
    if (up == "ATTACK_ORDER" || up == "CREATURE_ATTACK") return 6;
    if (up == "DRAG_SELECTION" || up == "CREATURE_GROUPED") return 7;
    if (up == "ROOF_REMOVAL") return 8;
    if (up == "MAP_ROTATED" || up == "ROTATE_CAMERA") return 9;
    return 0;
  }

  void recordIface(unsigned simTick,
                   std::string_view cmdName,
                   std::optional<std::int32_t> spellArg,
                   std::optional<std::int32_t> creatureArg) {
    if (!enabled_)
      return;
    const int cmdId = ifaceCommandId(cmdName);
    if (cmdId <= 0 || simTick <= baseTick_)
      return;
    std::ostringstream oss;
    oss << "iface " << simTick << ' ' << cmdId << ' '
        << (spellArg ? *spellArg : -1) << ' '
        << (creatureArg ? *creatureArg : -1);
    lines_.push_back(oss.str());
    ++commandCount_;
  }

  std::string render() const {
    std::ostringstream out;
    for (const auto &line : lines_)
      out << line << '\n';
    return out.str();
  }

  void writeToFile(const std::filesystem::path &path) const {
    if (path.has_parent_path())
      std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path);
    if (!out)
      throw std::runtime_error("Cannot open oracle script output: " + path.string());
    for (const auto &line : lines_)
      out << line << '\n';
  }

private:
  bool enabled_ = false;
  unsigned commandDelayTicks_ = 2u;
  bool directSlotIndices_ = false;
  unsigned baseTick_ = 0u;
  std::optional<unsigned> cachedDormantPrefix_;
  std::size_t commandCount_ = 0u;
  std::vector<std::string> lines_;
};

} // namespace mnm::test_oracle
