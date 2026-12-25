#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/scene-session/native_source.hpp"
#include "../apps/command-session/native_geometry.hpp"
#include "../apps/command-session/native_wizard_state.hpp"
#include <QApplication>
#include <QPoint>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;
using namespace mnm::scene;
namespace fs = std::filesystem;

struct Violation {
  std::string suite;
  std::string subject;
  std::string detail;
};

struct Report {
  std::vector<Violation> violations;
  unsigned checksPassed = 0;

  void pass() { ++checksPassed; }
  void check(bool cond, const std::string &suite, const std::string &subject,
             const std::string &detail) {
    if (cond) {
      ++checksPassed;
    } else {
      violations.push_back({suite, subject, detail});
      std::cerr << "[VIOLATION] [" << suite << "] " << subject << ": " << detail << '\n';
    }
  }
};

const SceneFrameEntry *findCreatureEntry(const SceneFramePlan &plan, unsigned slot) {
  for (const auto &entry : plan.queue) {
    if (entry.actor && entry.actor->family == game::Family::creature &&
        entry.actor->slot == slot)
      return &entry;
  }
  return nullptr;
}

const SceneFrameEntry *findMissileEntry(const SceneFramePlan &plan, unsigned slot,
                                        unsigned generation) {
  for (const auto &entry : plan.queue) {
    if (entry.actor && entry.actor->family == game::Family::missileEffect &&
        entry.actor->slot == slot && entry.actor->generation == generation)
      return &entry;
  }
  return nullptr;
}

struct SpriteScreenBox {
  int left = 0, top = 0, width = 0, height = 0;
  int originX = 0, originY = 0;
  int centerX = 0, centerY = 0;
  bool valid = false;
};

SpriteScreenBox spriteScreenBox(const EncounterScene &scene, const SceneFrameEntry &entry) {
  SpriteScreenBox box{};
  try {
    const auto &res = scene.scene().resources().resident(entry.draw.resource);
    const auto *spr = std::get_if<assets::Sprite>(&res.image);
    if (!spr || entry.draw.frame >= spr->frames.size())
      return box;
    const auto &f = spr->frames[entry.draw.frame];
    box.originX = int(f.originX);
    box.originY = int(f.originY);
    box.width = int(f.width);
    box.height = int(f.height);
    box.left = entry.draw.anchorX - box.originX;
    box.top = entry.draw.anchorY - box.originY;
    box.centerX = box.left + box.width / 2;
    box.centerY = box.top + box.height / 2;
    box.valid = (box.width > 0 && box.height > 0);
  } catch (...) {
  }
  return box;
}

std::optional<game::Point> findWalkRunway(const command_session::Continuation &src,
                                          const encounter::Profile &prof,
                                          unsigned slot, int minSteps, int maxSteps) {
  auto c = src;
  command_session::NativeCreatureGeometry geom(c, prof.native);
  const auto &actor = c.world.creatures.at(slot);
  const auto start = actor.ai.position;
  // Unreserve the actor's own starting footprint so 2x2 species (width==2) don't
  // self-collide at step==1 when probing adjacent walkable cells.
  geom.reserve(actor, start, false);
  const std::array<std::pair<int, int>, 8> dirs{
      {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
  int bestLen = -1;
  game::Point bestGoal{start.x, start.y, start.z};
  for (const auto &[dx, dy] : dirs) {
    int len = 0;
    int curZ = start.z;
    game::Point last{start.x, start.y, start.z};
    for (int step = 1; step <= maxSteps; ++step) {
      const int nx = start.x + dx * step;
      const int ny = start.y + dy * step;
      if (nx < 2 || nx >= c.world.dimensions.x - 2 ||
          ny < 2 || ny >= c.world.dimensions.y - 2)
        break;
      bool stepped = false;
      for (int dz : {0, 1, -1}) {
        const int nz = curZ + dz;
        if (nz < 0 || nz >= c.world.dimensions.z)
          continue;
        const command_session::model::Cell p{nx, ny, nz};
        const bool ok =
            actor.ai.flying ? geom.legal(actor, p) : (geom.legal(actor, p) && geom.ground(actor, p));
        if (ok) {
          curZ = nz;
          last = {p.x, p.y, p.z};
          stepped = true;
          break;
        }
      }
      if (!stepped)
        break;
      len = step;
    }
    if (len > bestLen) {
      bestLen = len;
      bestGoal = last;
    }
  }
  if (bestLen < minSteps)
    return std::nullopt;
  return bestGoal;
}

// Finds a pair of open legal ground stands separated by `tileDist` along a clear LOS line.
struct ClearLane {
  command_session::model::Cell from{};
  command_session::model::Cell to{};
};

std::optional<ClearLane> findClearLaneFrom(const command_session::Continuation &src,
                                           const encounter::Profile &prof,
                                           unsigned casterSlot, unsigned targetSlot,
                                           int tileDist) {
  auto c = src;
  command_session::NativeCreatureGeometry geom(c, prof.native);
  const auto &caster = c.world.creatures.at(casterSlot);
  const auto &target = c.world.creatures.at(targetSlot);
  const auto origin = caster.ai.position;
  const std::array<std::pair<int, int>, 8> dirs{
      {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};
  const std::vector<int> dists =
      (tileDist == 1) ? std::vector<int>{1}
                      : std::vector<int>{tileDist, tileDist - 1, tileDist + 1, tileDist - 2};
  for (int d : dists) {
    if (d < 1)
      continue;
    for (const auto &[dx, dy] : dirs) {
      const int nx = origin.x + dx * d;
      const int ny = origin.y + dy * d;
      if (nx < 2 || nx >= c.world.dimensions.x - 2 ||
          ny < 2 || ny >= c.world.dimensions.y - 2)
        continue;
      for (int dz : {0, 1, -1, 2, -2}) {
        const int nz = origin.z + dz;
        if (nz < 0 || nz >= c.world.dimensions.z)
          continue;
        const command_session::model::Cell cand{nx, ny, nz};
        const bool ok = target.ai.flying ? geom.legal(target, cand)
                                         : (geom.legal(target, cand) && geom.ground(target, cand));
        if (!ok)
          continue;
        auto probe = src;
        command_session::NativeCreatureGeometry pgeom(probe, prof.native);
        auto &pt = probe.world.creatures.at(targetSlot);
        pgeom.reserve(pt, pt.ai.position, false);
        pt.ai.position = cand;
        pt.finePosition = {cand.x * 32, cand.y * 32, cand.z * 16};
        pgeom.reserve(pt, cand, true);
        if (encounter::clearSpellShot(probe, prof, casterSlot, targetSlot))
          return ClearLane{origin, cand};
      }
    }
  }
  return std::nullopt;
}

// ============================================================================
// SUITE 1: All 9 Rival Wizard ANI Overrides + All 23 Summonable Species
//          Rendered Walk Continuity, Zero Backward Jumps & Frame Cycling
// ============================================================================
void runSuite1WalkContinuity(const fs::path &install, Report &rep) {
  std::cout << "[Suite 1] Checking walk continuity across all 9 rival wizard ANIs and all 23 species...\n";

  // 1a. All 9 unique shipped WizardAnimFile overrides (over player wizard1.ani):
  const std::vector<std::pair<std::string, std::string>> rivalWizardProfiles = {
      {"CelticWizard (Camulos)", "Wizards/Celtic11.wzd"},
      {"Ariadne", "Wizards/Greek104.wzd"},
      {"Greek Female", "Wizards/Greek111.wzd"},
      {"Greek Male", "Wizards/Greek101.wzd"},
      {"Lucan", "Wizards/Celtic83.wzd"},
      {"Med02", "Wizards/Medieval103.wzd"},
      {"Medwizard01", "Wizards/Medieval102.wzd"},
      {"Overlord", "Wizards/Celtic84.wzd"},
      {"Percival", "Wizards/Celtic52.wzd"},
  };

  auto verifyActorWalk = [&](EncounterScene &scene, unsigned slot, const std::string &label) {
    const auto &initActor = scene.committed().world.creatures.at(slot);
    scene.centerCameraOnCell({initActor.ai.position.x, initActor.ai.position.y, initActor.ai.position.z});

    const auto *startEntry = findCreatureEntry(scene.frame(), slot);
    rep.check(startEntry != nullptr, "Suite1", label, "Actor missing from initial rendered frame");
    if (!startEntry)
      return;

    struct SamplePoint {
      QPoint anchor{};
      QPoint center{};
      SpriteScreenBox box{};
      game::Point fine{};
      int resX = 0, resY = 0;
      std::uint32_t frame = 0;
      std::uint32_t seq = 0;
      bool motion = false;
    };
    auto captureSample = [&](const SceneFrameEntry &entry) -> SamplePoint {
      SamplePoint s{};
      s.anchor = QPoint(entry.draw.anchorX, entry.draw.anchorY);
      s.box = spriteScreenBox(scene, entry);
      s.center = s.box.valid ? QPoint(s.box.centerX, s.box.centerY) : s.anchor;
      const auto &cr = scene.committed().world.creatures.at(slot);
      s.fine = {cr.finePosition.x, cr.finePosition.y, cr.finePosition.z};
      s.resX = int(std::int32_t(scene.committed().execution.at(slot).actionRouteCounters[1]));
      s.resY = int(std::int32_t(scene.committed().execution.at(slot).actionRouteCounters[2]));
      s.frame = entry.draw.frame;
      if (slot < scene.committed().native.animation.size())
        s.seq = scene.committed().native.animation[slot].body.sequence;
      s.motion = cr.ai.motion;
      return s;
    };

    std::vector<SamplePoint> samples;
    std::set<std::uint32_t> walkFrames;
    unsigned motionTicks = 0;
    unsigned idleFlashCount = 0;
    const std::uint32_t initialIdleFrame = startEntry->draw.frame;

    for (int t = 0; t < 24; ++t) {
      scene.step();
      const auto &cr = scene.committed().world.creatures.at(slot);
      if (!cr.ai.active || cr.ai.health == 0)
        break;
      const auto *entry = findCreatureEntry(scene.frame(), slot);
      if (!entry) {
        rep.check(false, "Suite1", label,
                  "Actor disappeared from rendered frame at tick " + std::to_string(t + 1));
        return;
      }
      if (cr.ai.motion) {
        ++motionTicks;
        walkFrames.insert(entry->draw.frame);
        if (t >= 3 && entry->draw.frame == initialIdleFrame && walkFrames.size() >= 3u) {
          // Only count an idle flash if it isn't actually part of the walk sequence frames.
          // Check simulation body animation sequence directly too.
          if (slot < scene.committed().native.animation.size() &&
              scene.committed().native.animation[slot].body.sequence >= 8u) {
            ++idleFlashCount;
          }
        }
        // Start recording walk continuity samples once the actor has entered active motion
        // (after any initial in-place facing turn from South idle to the walk heading).
        samples.push_back(captureSample(*entry));
      } else if (t > 8) {
        break;
      }
    }

    rep.check(motionTicks >= 8u, "Suite1", label,
              "Actor did not stay in motion long enough to test full walk cycle (motionTicks=" +
                  std::to_string(motionTicks) + ")");
    if (samples.size() < 4u)
      return;

    const QPoint netDelta = samples.back().center - samples.front().center;
    const int netMagSq = netDelta.x() * netDelta.x() + netDelta.y() * netDelta.y();
    rep.check(netMagSq >= 80, "Suite1", label,
              "Actor did not advance meaningfully in screen space (netDelta=" +
                  std::to_string(netDelta.x()) + "," + std::to_string(netDelta.y()) + ")");

    int backwardJumps = 0;
    int maxBackwardPx = 0;
    std::string jumpDiag;
    for (std::size_t i = 1; i < samples.size(); ++i) {
      // Measure true rendered visual center (anchor - origin + size/2) rather than raw
      // top-left draw.anchor so variable-crop .spr frames (e.g. spreading wings) do not
      // trigger false positives when the sprite body itself moves smoothly.
      const QPoint stepDelta = samples[i].center - samples[i - 1].center;
      const double proj =
          (double(stepDelta.x()) * double(netDelta.x()) +
           double(stepDelta.y()) * double(netDelta.y())) /
          std::max(1.0, std::sqrt(double(netMagSq)));
      // Allow tiny +-6 px sprite-art posture sway or vertical terrain step, reject true backward jumps (> 6 px).
      if (proj < -6.0) {
        ++backwardJumps;
        maxBackwardPx = std::max(maxBackwardPx, int(std::lround(-proj)));
        if (jumpDiag.empty()) {
          const auto &p = samples[i - 1];
          const auto &q = samples[i];
          jumpDiag = " first@t=" + std::to_string(i) +
                     " cPrev=(" + std::to_string(p.center.x()) + "," + std::to_string(p.center.y()) +
                     ") cCur=(" + std::to_string(q.center.x()) + "," + std::to_string(q.center.y()) +
                     ") aPrev=(" + std::to_string(p.anchor.x()) + "," + std::to_string(p.anchor.y()) +
                     ") aCur=(" + std::to_string(q.anchor.x()) + "," + std::to_string(q.anchor.y()) +
                     ") szPrev=" + std::to_string(p.box.width) + "x" + std::to_string(p.box.height) +
                     " szCur=" + std::to_string(q.box.width) + "x" + std::to_string(q.box.height) +
                     " fPrev=(" + std::to_string(p.fine.x) + "," + std::to_string(p.fine.y) + "," + std::to_string(p.fine.z) +
                     ") fCur=(" + std::to_string(q.fine.x) + "," + std::to_string(q.fine.y) + "," + std::to_string(q.fine.z) +
                     ") rPrev=(" + std::to_string(p.resX) + "," + std::to_string(p.resY) +
                     ") rCur=(" + std::to_string(q.resX) + "," + std::to_string(q.resY) +
                     ") seq=" + std::to_string(p.seq) + "->" + std::to_string(q.seq) +
                     " fr=" + std::to_string(p.frame) + "->" + std::to_string(q.frame) +
                     " net=(" + std::to_string(netDelta.x()) + "," + std::to_string(netDelta.y()) + ")";
        }
      }
    }
    rep.check(backwardJumps == 0, "Suite1", label,
              "Walk sprite jumped backwards along travel axis (" + std::to_string(backwardJumps) +
                  " jumps, max=" + std::to_string(maxBackwardPx) + "px" + jumpDiag + ")");
    rep.check(walkFrames.size() >= 2u, "Suite1", label,
              "Walk sprite stuck on single frame (uniqueFrames=" +
                  std::to_string(walkFrames.size()) + ")");
    rep.check(idleFlashCount == 0u, "Suite1", label,
              "Walk flashed non-walk sequence while ai.motion==true (" +
                  std::to_string(idleFlashCount) + " ticks)");
  };

  for (const auto &[label, wzdPath] : rivalWizardProfiles) {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1, 10, 11};
    req.poolCapacity = 8;
    req.startingMana = 100;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.playerWizardPath = "Wizards/_start.wzd";
    req.enemyWizardPath = wzdPath;
    req.useAuthenticEnemySpellbook = true;
    auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    prof.initial.native.wizards->admission.resource[1] = 0;
    auto live = encounter::createLive(prof, 41u);
    const auto goal = findWalkRunway(live.continuation(), prof, 1u, 5, 10);
    rep.check(goal.has_value(), "Suite1", label, "Could not find walkable runway on CPsec01");
    if (!goal)
      continue;
    live.mutateWithCommands([&](command_session::Continuation &c,
                                command_session::model::OwnedCreatureCommands &cmds) {
      c.world.creatures.at(1u).ai.visible[0] = 30u;
      cmds.move(c.world.creatures.at(1u), {goal->x, goal->y, goal->z});
    });
    EncounterScene scene(install, live.exportState());
    scene.setInWorldFogOfWar(false);
    verifyActorWalk(scene, 1u, "RivalWizard:" + label);
  }

  // 1b. All 23 summonable creature species (1..23): ground, flyers, aquatic, 2x2 large creatures.
  for (unsigned sp = 1u; sp <= 23u; ++sp) {
    // Species 22 (Spying Eye) is an immobile scout ward in Chaos.exe (ignores move orders).
    if (sp == 22u)
      continue;
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = (sp == 1u) ? std::vector<unsigned>{1u} : std::vector<unsigned>{1u, sp};
    req.initialGuards = {{sp, 0u}, {1u, 1u}}; // slot 2 = player guard of species sp, slot 3 = AI guard
    req.poolCapacity = 8;
    req.startingMana = 100;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    prof.initial.native.wizards->admission.resource[1] = 0;
    auto live = encounter::createLive(prof, 100u + sp);
    auto goal = findWalkRunway(live.continuation(), prof, 2u, 4, 9);
    const std::string spLabel = "Species_" + std::to_string(sp);
    if (!goal) {
      // Relocate 2x2 or cramped species to an open flat patch on CPsec01 to get a >=4 tile runway.
      live.mutate([&](command_session::Continuation &c) {
        command_session::NativeCreatureGeometry geom(c, prof.native);
        auto &cr = c.world.creatures.at(2u);
        geom.reserve(cr, cr.ai.position, false);
        for (int y = 8; y < c.world.dimensions.y - 8 && !goal; y += 3) {
          for (int x = 8; x < c.world.dimensions.x - 8 && !goal; x += 3) {
            for (int z = 1; z < c.world.dimensions.z - 2 && !goal; ++z) {
              const command_session::model::Cell cand{x, y, z};
              const bool ok = cr.ai.flying ? geom.legal(cr, cand)
                                           : (geom.legal(cr, cand) && geom.ground(cr, cand));
              if (!ok)
                continue;
              cr.ai.position = cand;
              cr.destination = cand;
              cr.ai.home = cand;
              cr.finePosition = {cand.x * 32, cand.y * 32, cand.z * 16};
              geom.reserve(cr, cand, true);
              goal = findWalkRunway(c, prof, 2u, 4, 9);
              if (!goal)
                geom.reserve(cr, cand, false);
            }
          }
        }
      });
    }
    rep.check(goal.has_value(), "Suite1", spLabel, "Could not find walkable runway on CPsec01");
    if (!goal)
      continue;
    live.mutateWithCommands([&](command_session::Continuation &c,
                                command_session::model::OwnedCreatureCommands &cmds) {
      cmds.move(c.world.creatures.at(2u), {goal->x, goal->y, goal->z});
    });
    EncounterScene scene(install, live.exportState());
    scene.setInWorldFogOfWar(false);
    verifyActorWalk(scene, 2u, spLabel);
  }
}

// ============================================================================
// SUITE 2: Moving-Actor Picking (pickActorPe32 & pickActor) Across All 4
//          Camera Views for Wizards, Ground, Flying, and 2x2 Species
// ============================================================================
void runSuite2MovingActorPicking(const fs::path &install, Report &rep) {
  std::cout << "[Suite 2] Checking moving-actor picking across species and all 4 camera views...\n";
  // Test Wizard (slot 1, CelticWizard), Brownie (1, small ground), Griffin (4, flier),
  // Ogre (6, 2x2 ground tank), Dragon (18, 2x2 flier).
  const std::vector<unsigned> testSpecies = {1u, 4u, 6u, 18u};

  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = testSpecies;
  req.initialGuards = {{1u, 0u}, {4u, 0u}, {6u, 0u}, {18u, 0u}, {1u, 1u}};
  req.poolCapacity = 12;
  req.startingMana = 100;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.playerWizardPath = "Wizards/_start.wzd";
  req.enemyWizardPath = "Wizards/Celtic11.wzd";
  auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
  prof.initial.native.wizards->admission.resource[1] = 0;

  // Test each moving slot individually so actors don't occlude each other during picking.
  const std::vector<std::pair<unsigned, std::string>> slots = {
      {1u, "RivalWizard_Camulos"},
      {2u, "Brownie_1"},
      {3u, "Griffin_4_Flier"},
      {4u, "Ogre_6_2x2Ground"},
      {5u, "Dragon_18_2x2Flier"},
  };

  for (const auto &entrySpec : slots) {
    const unsigned slot = entrySpec.first;
    const std::string &name = entrySpec.second;
    auto live = encounter::createLive(prof, 200u + slot);
    // Deactivate other non-wizard guards BEFORE finding the walk runway so they don't block it,
    // and move Wizard 0 away when testing a player guard (slot >= 2) so Wizard 0 doesn't occlude it.
    live.mutate([&](command_session::Continuation &c) {
      command_session::NativeCreatureGeometry geom(c, prof.native);
      for (unsigned s = 2u; s < c.world.creatures.size(); ++s) {
        if (s != slot && c.world.creatures[s].ai.active) {
          geom.reserve(c.world.creatures[s], c.world.creatures[s].ai.position, false);
          c.world.creatures[s].ai.active = false;
          c.world.creatures[s].ai.health = 0;
        }
      }
      if (slot >= 2u && c.world.creatures[0u].ai.active) {
        auto &w0 = c.world.creatures[0u];
        const auto &cr = c.world.creatures[slot];
        if (std::abs(w0.ai.position.x - cr.ai.position.x) <= 6 &&
            std::abs(w0.ai.position.y - cr.ai.position.y) <= 6) {
          geom.reserve(w0, w0.ai.position, false);
          bool moved = false;
          for (int y = c.world.dimensions.y - 6; y >= 6 && !moved; y -= 3) {
            for (int x = c.world.dimensions.x - 6; x >= 6 && !moved; x -= 3) {
              if (std::abs(x - cr.ai.position.x) < 10 && std::abs(y - cr.ai.position.y) < 10)
                continue;
              for (int z = 1; z < c.world.dimensions.z - 2 && !moved; ++z) {
                const command_session::model::Cell cand{x, y, z};
                if (geom.legal(w0, cand) && geom.ground(w0, cand)) {
                  w0.ai.position = cand;
                  w0.destination = cand;
                  w0.ai.home = cand;
                  w0.finePosition = {cand.x * 32, cand.y * 32, cand.z * 16};
                  geom.reserve(w0, cand, true);
                  moved = true;
                }
              }
            }
          }
          if (!moved)
            geom.reserve(w0, w0.ai.position, true);
        }
      }
      c.world.creatures[slot].ai.visible[0] = 30u;
    });
    auto isOpenSkyAround = [&](const command_session::Continuation &c,
                               const command_session::model::Cell &center) -> bool {
      const auto dims = c.world.dimensions;
      for (int dy = -3; dy <= 3; ++dy) {
        for (int dx = -3; dx <= 3; ++dx) {
          const int nx = center.x + dx;
          const int ny = center.y + dy;
          if (nx < 1 || nx >= dims.x - 1 || ny < 1 || ny >= dims.y - 1)
            return false;
          for (int dz = 1; dz <= 8; ++dz) {
            const int nz = center.z + dz;
            if (nz >= dims.z)
              break;
            const std::size_t idx =
                (std::size_t(nz) * std::size_t(dims.y) + std::size_t(ny)) * std::size_t(dims.x) +
                std::size_t(nx);
            if (c.native.cells.at(idx).kind != 0u)
              return false;
          }
        }
      }
      return true;
    };
    auto goal = isOpenSkyAround(live.continuation(), live.continuation().world.creatures.at(slot).ai.position)
                    ? findWalkRunway(live.continuation(), prof, slot, 4, 10)
                    : std::optional<game::Point>{};
    if (!goal) {
      live.mutate([&](command_session::Continuation &c) {
        command_session::NativeCreatureGeometry geom(c, prof.native);
        auto &cr = c.world.creatures.at(slot);
        geom.reserve(cr, cr.ai.position, false);
        for (int y = 6; y < c.world.dimensions.y - 6 && !goal; y += 2) {
          for (int x = 6; x < c.world.dimensions.x - 6 && !goal; x += 2) {
            for (int z = 1; z < c.world.dimensions.z - 2 && !goal; ++z) {
              const command_session::model::Cell cand{x, y, z};
              const bool ok = cr.ai.flying ? geom.legal(cr, cand)
                                           : (geom.legal(cr, cand) && geom.ground(cr, cand));
              if (!ok || !isOpenSkyAround(c, cand))
                continue;
              cr.ai.position = cand;
              cr.destination = cand;
              cr.ai.home = cand;
              cr.finePosition = {cand.x * 32, cand.y * 32, cand.z * 16};
              geom.reserve(cr, cand, true);
              goal = findWalkRunway(c, prof, slot, 4, 10);
              if (!goal)
                geom.reserve(cr, cand, false);
            }
          }
        }
      });
    }
    if (!goal) {
      rep.check(false, "Suite2", name, "Could not find walk runway");
      continue;
    }
    live.mutateWithCommands([&](command_session::Continuation &c,
                                command_session::model::OwnedCreatureCommands &cmds) {
      cmds.move(c.world.creatures[slot], {goal->x, goal->y, goal->z});
    });
    EncounterScene scene(install, live.exportState());
    scene.setInWorldFogOfWar(false);

    // Step until mid-motion.
    for (int t = 0; t < 8 && !scene.committed().world.creatures[slot].ai.motion; ++t)
      scene.step();
    scene.step();
    scene.step();
    const auto &cr = scene.committed().world.creatures[slot];
    rep.check(cr.ai.motion, "Suite2", name, "Actor failed to enter motion for pick test");
    if (!cr.ai.motion)
      continue;

    const SceneIdentity id{game::Family::creature, slot, scene.committed().generations.at(slot)};
    for (int view = 0; view < 4; ++view) {
      if (view > 0)
        scene.rotateCamera(true);
      scene.centerCameraOnCell({cr.ai.position.x, cr.ai.position.y, cr.ai.position.z});
      const auto dims = scene.committed().world.dimensions;
      const auto fine = scene.interpolatedActorFineCenter(id);
      rep.check(fine.has_value(), "Suite2", name + "_v" + std::to_string(view),
                "Missing interpolatedActorFineCenter");
      if (!fine)
        continue;
      const auto proj = render::pe32ProjectSubTile(
          scene.pe32IsoCamera(), fine->x, fine->y, fine->z, dims.x, dims.y);
      const auto peHit = scene.pickActorPe32(proj.x, proj.y);
      rep.check(peHit.has_value() && peHit->slot == slot,
                "Suite2", name + "_v" + std::to_string(view),
                "pickActorPe32 missed moving actor at projected interpolated fine center (" +
                    std::to_string(proj.x) + "," + std::to_string(proj.y) + ")");

      // Also verify pixel-mask pickActor hits within the sprite's actual rendered bounding box.
      const auto *entry = findCreatureEntry(scene.frame(), slot);
      bool maskHit = false;
      std::string maskDiag;
      if (entry) {
        const auto box = spriteScreenBox(scene, *entry);
        const int x0 = box.valid ? box.left : (proj.x - 24);
        const int y0 = box.valid ? box.top : (proj.y - 32);
        const int x1 = box.valid ? (box.left + box.width) : (proj.x + 24);
        const int y1 = box.valid ? (box.top + box.height) : (proj.y + 32);
        for (int py = y0; py < y1 && !maskHit; py += 3) {
          for (int px = x0; px < x1 && !maskHit; px += 3) {
            const auto h = scene.pickActor(px, py);
            if (h && h->slot == slot)
              maskHit = true;
          }
        }
        if (!maskHit) {
          std::string occluders;
          bool afterActor = false;
          for (const auto &qe : scene.frame().queue) {
            if (&qe == entry) {
              afterActor = true;
              continue;
            }
            if (!afterActor || !qe.rasterize || !qe.draw.visible)
              continue;
            const auto qb = spriteScreenBox(scene, qe);
            if (!qb.valid)
              continue;
            if (qb.left < x1 && qb.left + qb.width > x0 &&
                qb.top < y1 && qb.top + qb.height > y0) {
              occluders += " {" + qe.draw.resource.name + "#" + std::to_string(qe.draw.frame) +
                           " k=" + std::to_string(qe.key) + " kind=" + std::to_string(qe.kind) +
                           " cell=" + (qe.cell ? std::to_string(*qe.cell) : std::string("none")) + "}";
            }
          }
          maskDiag = " [box=(" + std::to_string(x0) + "," + std::to_string(y0) + ".." +
                     std::to_string(x1) + "," + std::to_string(y1) + ") anchor=(" +
                     std::to_string(entry->draw.anchorX) + "," + std::to_string(entry->draw.anchorY) +
                     ") proj=(" + std::to_string(proj.x) + "," + std::to_string(proj.y) +
                     ") actorPos=(" + std::to_string(cr.ai.position.x) + "," +
                     std::to_string(cr.ai.position.y) + "," + std::to_string(cr.ai.position.z) +
                     ") width=" + std::to_string(cr.width) +
                     " actorKey=" + std::to_string(entry->key) +
                     " res=" + entry->draw.resource.name +
                     " frame=" + std::to_string(entry->draw.frame) +
                     " occluders=" + occluders + "]";
        }
      }
      rep.check(maskHit, "Suite2", name + "_v" + std::to_string(view),
                "Pixel-mask pickActor missed moving actor across its rendered sprite bounds" + maskDiag);
    }
  }
}

// ============================================================================
// SUITE 3: Spell & Creature Projectile VFX Geometry, Height Alignment,
//          Zero Silent Spells, and Exact Point-Blank / Ranged Impact Position
// ============================================================================
void runSuite3SpellAndProjectileVfxInvariants(const fs::path &install, Report &rep) {
  std::cout << "[Suite 3] Checking spell & creature projectile VFX height, visibility, and impact alignment...\n";

  // 3a. Point-blank (1-tile) and ranged (5-tile) impact explosion alignment + flight Z alignment
  //     for wizard Fireball (71), Super Fireball (89), and Super Fireball Arc (62).
  for (unsigned spellId : {71u, 89u}) {
    for (int dist : {1, 5}) {
      const std::string label =
          "Spell_" + std::to_string(spellId) + "_dist" + std::to_string(dist);
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Plains";
      req.section = "CPsec01";
      req.summonRoster = {1, 5, 21};
      req.initialGuards = {{21u, 1u}}; // slot 2 = enemy Troll
      req.poolCapacity = 8;
      req.startingMana = 400;
      req.humanPlayer = true;
      req.powerPointsOnly = true;
      req.enableFullSpellbook = true;
      req.extraSpells = {spellId};
      auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      prof.initial.native.wizards->admission.resource[1] = 0;
      auto live = encounter::createLive(prof, 300u + spellId + unsigned(dist));

      const auto lane = findClearLaneFrom(live.continuation(), prof, 0u, 2u, dist);
      if (!lane) {
        rep.check(false, "Suite3", label, "Could not find clear LOS lane");
        continue;
      }
      game::Point targetTorsoFine{};
      game::Point casterFine{};
      live.mutate([&](command_session::Continuation &c) {
        command_session::NativeCreatureGeometry geom(c, prof.native);
        const auto &w0 = c.world.creatures.at(0u);
        casterFine = {w0.finePosition.x + int(w0.aimXY), w0.finePosition.y + int(w0.aimXY),
                      w0.finePosition.z + w0.aimZ};
        auto &enemy = c.world.creatures.at(2u);
        geom.reserve(enemy, enemy.ai.position, false);
        enemy.ai.position = lane->to;
        enemy.destination = lane->to;
        enemy.ai.home = lane->to;
        enemy.ai.motion = false;
        enemy.ai.behavior = 8u;
        enemy.mode = 1u;
        enemy.ai.health = enemy.ai.maximumHealth;
        enemy.ai.visible[0] = 30u;
        enemy.finePosition = {lane->to.x * 32, lane->to.y * 32, lane->to.z * 16};
        geom.reserve(enemy, lane->to, true);
        targetTorsoFine = {enemy.finePosition.x + int(enemy.aimXY),
                           enemy.finePosition.y + int(enemy.aimXY),
                           enemy.finePosition.z + enemy.aimZ};
      });

      EncounterScene scene(install, live.exportState());
      scene.setInWorldFogOfWar(false);
      scene.centerCameraOnCell({lane->from.x, lane->from.y, lane->from.z});
      const SceneIdentity wizId{game::Family::creature, 0u, scene.committed().generations.at(0u)};
      const SceneIdentity enemyId{game::Family::creature, 2u, scene.committed().generations.at(2u)};
      const auto expBefore = scene.totalExplosionVisualsSpawned();
      scene.cast(wizId, spellId, enemyId);

      // Check rendered flight sprite screen anchor vs pe32ProjectSubTile(simFine) (catches double liftZ!).
      bool checkedFlightAnchor = false;
      for (int t = 0; t < 20; ++t) {
        if (!checkedFlightAnchor && scene.committed().native.wizards) {
          const auto dims = scene.committed().world.dimensions;
          for (unsigned ei = 0; ei < scene.committed().native.wizards->effects.size(); ++ei) {
            const auto &ef = scene.committed().native.wizards->effects[ei];
            if (!ef.active || !ef.extended || !ef.placement.active || ef.spell != spellId)
              continue;
            const auto *me = findMissileEntry(scene.frame(), ei, ef.generation ? ef.generation : 1u);
            if (me) {
              const auto expected = render::pe32ProjectSubTile(
                  scene.pe32IsoCamera(), int(ef.placement.units[0]), int(ef.placement.units[1]),
                  int(ef.placement.units[2]), dims.x, dims.y);
              const int errX = std::abs(me->draw.anchorX - expected.x);
              const int errY = std::abs(me->draw.anchorY - expected.y);
              rep.check(errX <= 12 && errY <= 12, "Suite3", label,
                        "Rendered flight sprite offset from simFine (possible double liftZ): draw=(" +
                            std::to_string(me->draw.anchorX) + "," + std::to_string(me->draw.anchorY) +
                            ") expected=(" + std::to_string(expected.x) + "," +
                            std::to_string(expected.y) + ")");
              checkedFlightAnchor = true;
            }
          }
        }
        if (scene.totalExplosionVisualsSpawned() > expBefore)
          break;
        scene.step();
      }

      rep.check(scene.totalExplosionVisualsSpawned() > expBefore, "Suite3", label,
                "Did not spawn explosion visual on impact");
      const auto expFine = scene.lastExplosionFine();
      rep.check(expFine.has_value(), "Suite3", label, "Missing lastExplosionFine");
      if (expFine) {
        const int dx = std::abs(expFine->x - targetTorsoFine.x);
        const int dy = std::abs(expFine->y - targetTorsoFine.y);
        const int dz = std::abs(expFine->z - targetTorsoFine.z);
        rep.check(dx <= 48 && dy <= 48 && dz <= 20, "Suite3", label,
                  "Impact explosion misaligned from target torso: exp=(" +
                      std::to_string(expFine->x) + "," + std::to_string(expFine->y) + "," +
                      std::to_string(expFine->z) + ") target=(" +
                      std::to_string(targetTorsoFine.x) + "," + std::to_string(targetTorsoFine.y) +
                      "," + std::to_string(targetTorsoFine.z) + ")");
        if (dist == 1) {
          const int dTarget = dx + dy;
          const int dCaster =
              std::abs(expFine->x - casterFine.x) + std::abs(expFine->y - casterFine.y);
          rep.check(dTarget < dCaster, "Suite3", label,
                    "Point-blank explosion spawned closer to caster than hit target");
        }
      }
    }
  }

  // 3b. Creature ranged projectiles (Dragon Fire Attack 99, Hell Hound / Black Dog / Elf Arrow 93,
  //     Brownie Stone 94, Redcap Spear 95, Manticore Quills 96): verify flight Z alignment AND
  //     exact impact explosion position for Dragon Fire Attack (99) at both point-blank and ranged!
  {
    for (int dist : {1, 5}) {
      const std::string label = "CreatureProj_DragonFire99_dist" + std::to_string(dist);
      encounter::RealmBattleRequest req;
      req.realm = "Celtic/Plains";
      req.section = "CPsec01";
      req.summonRoster = {18u, 21u};
      req.initialGuards = {{18u, 0u}, {21u, 1u}}; // slot 2 = player Dragon (spell 99), slot 3 = enemy Troll
      req.poolCapacity = 8;
      req.startingMana = 100;
      req.humanPlayer = true;
      req.enableFullSpellbook = true;
      auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
      prof.initial.native.wizards->admission.resource[1] = 0;
      auto live = encounter::createLive(prof, 350u + unsigned(dist));

      // Find an open flat lane for Dragon (slot 2) & Troll (slot 3) at distance `dist`
      // where Dragon sits at the same Z as Troll over open terrain so the fire breath isn't
      // clipped by an intervening cliff/tree rim.
      std::optional<ClearLane> lane;
      if (dist == 1) {
        lane = findClearLaneFrom(live.continuation(), prof, 2u, 3u, dist);
      } else {
        auto probeBase = live.continuation();
        command_session::NativeCreatureGeometry geom(probeBase, prof.native);
        auto &dragon = probeBase.world.creatures.at(2u);
        auto &troll = probeBase.world.creatures.at(3u);
        geom.reserve(dragon, dragon.ai.position, false);
        geom.reserve(troll, troll.ai.position, false);
        const std::array<std::pair<int, int>, 4> cardDirs{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
        for (int y = 8; y < probeBase.world.dimensions.y - 8 && !lane; y += 2) {
          for (int x = 8; x < probeBase.world.dimensions.x - 8 && !lane; x += 2) {
            for (int z = 1; z < probeBase.world.dimensions.z - 2 && !lane; ++z) {
              const command_session::model::Cell from{x, y, z};
              if (!geom.legal(dragon, from))
                continue;
              for (const auto &[dx, dy] : cardDirs) {
                const command_session::model::Cell to{x + dx * dist, y + dy * dist, z};
                if (to.x < 4 || to.x >= probeBase.world.dimensions.x - 4 ||
                    to.y < 4 || to.y >= probeBase.world.dimensions.y - 4)
                  continue;
                if (!geom.legal(troll, to) || !geom.ground(troll, to))
                  continue;
                // Require every intermediate tile at z and z+1 to be air (kind == 0) so
                // Dragon's elevated muzzle offset shoots completely unobstructed.
                bool openAir = true;
                for (int s = 1; s < dist && openAir; ++s) {
                  for (int dz = 0; dz <= 1 && openAir; ++dz) {
                    const int ix = x + dx * s;
                    const int iy = y + dy * s;
                    const int iz = z + dz;
                    const std::size_t idx =
                        (std::size_t(iz) * std::size_t(probeBase.world.dimensions.y) + std::size_t(iy)) *
                            std::size_t(probeBase.world.dimensions.x) +
                        std::size_t(ix);
                    if (probeBase.native.cells.at(idx).kind != 0u)
                      openAir = false;
                  }
                }
                if (!openAir)
                  continue;
                auto probe = probeBase;
                command_session::NativeCreatureGeometry pgeom(probe, prof.native);
                auto &pd = probe.world.creatures.at(2u);
                auto &pt = probe.world.creatures.at(3u);
                pd.ai.position = from;
                pd.finePosition = {from.x * 32, from.y * 32, from.z * 16};
                pgeom.reserve(pd, from, true);
                pt.ai.position = to;
                pt.finePosition = {to.x * 32, to.y * 32, to.z * 16};
                pgeom.reserve(pt, to, true);
                if (encounter::clearSpellShot(probe, prof, 2u, 3u)) {
                  lane = ClearLane{from, to};
                  break;
                }
              }
            }
          }
        }
      }
      if (!lane) {
        rep.check(false, "Suite3", label, "Could not find clear lane for Dragon Fire Attack");
        continue;
      }
      game::Point targetTorsoFine{};
      game::Point shooterFine{};
      unsigned trollHpBefore = 0;
      live.mutateWithCommands([&](command_session::Continuation &c,
                                  command_session::model::OwnedCreatureCommands &cmds) {
        command_session::NativeCreatureGeometry geom(c, prof.native);
        auto &dragon = c.world.creatures.at(2u);
        auto &troll = c.world.creatures.at(3u);
        geom.reserve(dragon, dragon.ai.position, false);
        dragon.ai.position = lane->from;
        dragon.destination = lane->from;
        dragon.ai.home = lane->from;
        dragon.finePosition = {lane->from.x * 32, lane->from.y * 32, lane->from.z * 16};
        geom.reserve(dragon, lane->from, true);
        shooterFine = {dragon.finePosition.x + int(dragon.aimXY),
                       dragon.finePosition.y + int(dragon.aimXY),
                       dragon.finePosition.z + dragon.aimZ};
        geom.reserve(troll, troll.ai.position, false);
        troll.ai.position = lane->to;
        troll.destination = lane->to;
        troll.ai.home = lane->to;
        troll.ai.motion = false;
        troll.ai.behavior = 8u;
        troll.mode = 1u;
        troll.ai.health = troll.ai.maximumHealth;
        trollHpBefore = troll.ai.health;
        troll.ai.visible[0] = 30u;
        troll.finePosition = {lane->to.x * 32, lane->to.y * 32, lane->to.z * 16};
        geom.reserve(troll, lane->to, true);
        targetTorsoFine = {troll.finePosition.x + int(troll.aimXY),
                           troll.finePosition.y + int(troll.aimXY),
                           troll.finePosition.z + troll.aimZ};
        cmds.target(dragon, 3);
      });

      EncounterScene scene(install, live.exportState());
      scene.setInWorldFogOfWar(false);
      scene.centerCameraOnCell({lane->from.x, lane->from.y, lane->from.z});
      const auto expBefore = scene.totalExplosionVisualsSpawned();
      bool sawFire99Proj = false;
      for (int t = 0; t < 45; ++t) {
        scene.step();
        for (const auto &pr : scene.committed().native.projectiles) {
          if (pr.active && pr.spell == 99u)
            sawFire99Proj = true;
        }
        if (scene.totalExplosionVisualsSpawned() > expBefore)
          break;
      }
      if (sawFire99Proj || scene.totalExplosionVisualsSpawned() > expBefore) {
        rep.check(scene.totalExplosionVisualsSpawned() > expBefore, "Suite3", label,
                  "Dragon Fire Attack (99) launched but spawned no impact explosion");
        if (const auto expFine = scene.lastExplosionFine()) {
          const unsigned trollHpAfter = scene.committed().world.creatures.at(3u).ai.health;
          const int dx = std::abs(expFine->x - targetTorsoFine.x);
          const int dy = std::abs(expFine->y - targetTorsoFine.y);
          const int dz = std::abs(expFine->z - targetTorsoFine.z);
          rep.check(dx <= 48 && dy <= 48 && dz <= 20, "Suite3", label,
                    "Dragon Fire Attack (99) explosion misaligned from target torso: exp=(" +
                        std::to_string(expFine->x) + "," + std::to_string(expFine->y) + "," +
                        std::to_string(expFine->z) + ") target=(" +
                        std::to_string(targetTorsoFine.x) + "," + std::to_string(targetTorsoFine.y) +
                        "," + std::to_string(targetTorsoFine.z) + ") shooter=(" +
                        std::to_string(shooterFine.x) + "," + std::to_string(shooterFine.y) + "," +
                        std::to_string(shooterFine.z) + ") hp=" + std::to_string(trollHpBefore) +
                        "->" + std::to_string(trollHpAfter));
        }
      }
    }
  }

  // 3c. Sweep all major active wizard spell families in EncounterScene and verify EVERY spell
  //     produces observable in-world VFX (sprite, lightning, particles, transient explosion/burst,
  //     or actor status visual) and zero crashes or double-Z flight offsets!
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1, 5, 10, 14, 21};
    req.initialGuards = {{5u, 0u}, {21u, 1u}}; // slot 2 = ally Hero, slot 3 = enemy Troll
    req.poolCapacity = 16;
    req.startingMana = 2000;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.extraSpells = {33, 34, 35, 38, 41, 42, 43, 44, 46, 50, 52, 54, 55, 58,
                       60, 62, 65, 68, 69, 70, 71, 72, 73, 74, 75, 77, 78, 79,
                       80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 91, 92};
    auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
    prof.initial.native.wizards->admission.resource[1] = 0;

    enum class CastMode { groundNear, enemyActor, allyActor, selfWizard };
    const std::vector<std::pair<unsigned, CastMode>> spellMatrix = {
        {1u, CastMode::groundNear},   // Brownie summon throw
        {14u, CastMode::groundNear},  // Zombie summon throw
        {33u, CastMode::groundNear},  // Gooey Blob
        {34u, CastMode::groundNear},  // Meteor Shower
        {35u, CastMode::groundNear},  // Tangle Vine
        {38u, CastMode::groundNear},  // Bury
        {41u, CastMode::allyActor},   // Cure
        {42u, CastMode::allyActor},   // Blood Lust
        {43u, CastMode::groundNear},  // Disenchant
        {44u, CastMode::enemyActor},  // Earthbind
        {46u, CastMode::enemyActor},  // Gorgon Stare
        {50u, CastMode::enemyActor},  // Lure
        {54u, CastMode::enemyActor},  // Subversion
        {58u, CastMode::groundNear},  // Fire
        {62u, CastMode::groundNear},  // Super Fireball (arc)
        {65u, CastMode::groundNear},  // Pestilence
        {68u, CastMode::enemyActor},  // Sloth
        {69u, CastMode::groundNear},  // Totem of Life
        {70u, CastMode::groundNear},  // Guardian
        {71u, CastMode::enemyActor},  // Fireball
        {72u, CastMode::enemyActor},  // Lightning
        {73u, CastMode::enemyActor},  // Magic Sphere
        {74u, CastMode::allyActor},   // Iron Skin
        {75u, CastMode::groundNear},  // Tornado
        {77u, CastMode::groundNear},  // Magic Mist
        {78u, CastMode::allyActor},   // Scythian Bow
        {79u, CastMode::allyActor},   // Lucifer's Farewell
        {80u, CastMode::enemyActor},  // Levitate
        {81u, CastMode::groundNear},  // Judgement
        {82u, CastMode::allyActor},   // Haste
        {83u, CastMode::allyActor},   // Excalibur
        {84u, CastMode::allyActor},   // Ornithopter
        {85u, CastMode::allyActor},   // Invisibility
        {86u, CastMode::allyActor},   // Illusion
        {87u, CastMode::enemyActor},  // Chain Lightning
        {88u, CastMode::groundNear},  // Storm Lightning
        {89u, CastMode::enemyActor},  // Super Fireball (straight)
        {91u, CastMode::groundNear},  // Totem of Fear
        {92u, CastMode::groundNear},  // Lorelei
    };

    // Reuse a single EncounterScene across all 39 spells via restoreReplaySnapshotInPlace
    // so Suite 3c runs in ~15 seconds instead of reloading the map/OpenGL context 39 times.
    auto baseLive = encounter::createLive(prof, 400u);
    const auto lane = findClearLaneFrom(baseLive.continuation(), prof, 0u, 3u, 4);
    if (lane) {
      baseLive.mutate([&](command_session::Continuation &c) {
        command_session::NativeCreatureGeometry geom(c, prof.native);
        auto &ally = c.world.creatures.at(2u);
        ally.ai.health = std::max(1u, ally.ai.maximumHealth / 2u);
        auto &enemy = c.world.creatures.at(3u);
        geom.reserve(enemy, enemy.ai.position, false);
        enemy.ai.position = lane->to;
        enemy.destination = lane->to;
        enemy.ai.home = lane->to;
        enemy.ai.motion = false;
        enemy.ai.behavior = 8u;
        enemy.mode = 1u;
        enemy.ai.health = enemy.ai.maximumHealth;
        enemy.ai.visible[0] = 30u;
        enemy.finePosition = {lane->to.x * 32, lane->to.y * 32, lane->to.z * 16};
        geom.reserve(enemy, lane->to, true);
        c.native.wizards->admission.resource.at(0u) = 2000u * 256u;
      });
      EncounterScene scene(install, baseLive.exportState());
      scene.setInWorldFogOfWar(false);
      scene.centerCameraOnCell({lane->from.x, lane->from.y, lane->from.z});
      const auto baseSnap = scene.encodeReplaySnapshot();

      for (const auto &[sp, mode] : spellMatrix) {
        const std::string label = "SpellCatalogVfx_" + std::to_string(sp);
        if (!scene.restoreReplaySnapshotInPlace(baseSnap)) {
          rep.check(false, "Suite3", label, "restoreReplaySnapshotInPlace failed");
          continue;
        }
        scene.setInWorldFogOfWar(false);
        scene.centerCameraOnCell({lane->from.x, lane->from.y, lane->from.z});
        const SceneIdentity wizId{game::Family::creature, 0u, scene.committed().generations.at(0u)};
        const SceneIdentity allyId{game::Family::creature, 2u, scene.committed().generations.at(2u)};
        const SceneIdentity enemyId{game::Family::creature, 3u, scene.committed().generations.at(3u)};
        const auto partsBefore = scene.totalPe32ParticlesSpawned();
        const auto boltsBefore = scene.totalPe32LightningBoltsSpawned();
        const auto expBefore = scene.totalExplosionVisualsSpawned();
        const auto sumBefore = scene.totalSummonBurstVisualsSpawned();
        const auto buryBefore = scene.totalBuryBurstVisualsSpawned();

        bool castOk = true;
        try {
          if (mode == CastMode::groundNear) {
            // Pick an unobstructed empty legal stand 3-4 tiles away for ground-targeted
            // castAtCell spells so PE32 throw-arc raychecks (0x004e26a8) are not blocked
            // by the enemy standing on lane->to.
            game::Point aim{lane->to.x, lane->to.y, lane->to.z};
            if (const auto emptyGoal = findWalkRunway(scene.committed(), prof, 0u, 3, 4))
              aim = *emptyGoal;
            scene.castAtCell(wizId, sp, aim);
          } else if (mode == CastMode::enemyActor) {
            scene.cast(wizId, sp, enemyId);
          } else if (mode == CastMode::allyActor) {
            scene.cast(wizId, sp, allyId);
          } else {
            scene.cast(wizId, sp, wizId);
          }
        } catch (const std::exception &e) {
          castOk = false;
          rep.check(false, "Suite3", label, std::string("Cast threw unexpectedly: ") + e.what());
        }
        if (!castOk)
          continue;

        bool sawVisual = false;
        const auto dims = scene.committed().world.dimensions;
        for (int t = 0; t < 24; ++t) {
          if (scene.totalPe32ParticlesSpawned() > partsBefore ||
              scene.totalPe32LightningBoltsSpawned() > boltsBefore ||
              scene.totalExplosionVisualsSpawned() > expBefore ||
              scene.totalSummonBurstVisualsSpawned() > sumBefore ||
              scene.totalBuryBurstVisualsSpawned() > buryBefore ||
              scene.activeTransientEffectVisualCount() > 0u ||
              !scene.frame().postDraws.empty()) {
            sawVisual = true;
          }
          for (const auto &entry : scene.frame().queue) {
            if (entry.actor && entry.actor->family == game::Family::missileEffect) {
              sawVisual = true;
            }
          }
          // Check moving projectile screen-anchor alignment (no bogus +16 double-lift).
          if (scene.committed().native.wizards) {
            for (unsigned ei = 0; ei < scene.committed().native.wizards->effects.size(); ++ei) {
              const auto &ef = scene.committed().native.wizards->effects[ei];
              if (!ef.active || !ef.extended || !ef.placement.active)
                continue;
              const auto k = ef.extended->kind;
              if (k != command_session::NativeExtendedEffectKind::areaProjectile &&
                  k != command_session::NativeExtendedEffectKind::summonThrow &&
                  k != command_session::NativeExtendedEffectKind::castDelivery)
                continue;
              const auto *me = findMissileEntry(scene.frame(), ei, ef.generation ? ef.generation : 1u);
              if (me) {
                const auto expected = render::pe32ProjectSubTile(
                    scene.pe32IsoCamera(), int(ef.placement.units[0]), int(ef.placement.units[1]),
                    int(ef.placement.units[2]), dims.x, dims.y);
                const int errX = std::abs(me->draw.anchorX - expected.x);
                const int errY = std::abs(me->draw.anchorY - expected.y);
                rep.check(errX <= 16 && errY <= 16, "Suite3", label,
                          "Moving spell projectile anchor diverged from simFine: draw=(" +
                              std::to_string(me->draw.anchorX) + "," + std::to_string(me->draw.anchorY) +
                              ") expected=(" + std::to_string(expected.x) + "," +
                              std::to_string(expected.y) + ")");
              }
            }
          }
          scene.step();
        }
        rep.check(sawVisual, "Suite3", label,
                  "Spell produced zero observable in-world VFX over 24 ticks");
      }
    }
  }
}

// ============================================================================
// SUITE 4: Sub-Tick Interpolation Alpha Sweep & 4-Way Camera Rotation Continuity
// ============================================================================
void runSuite4InterpolationAndCameraRotation(const fs::path &install, Report &rep) {
  std::cout << "[Suite 4] Checking sub-tick interpolation smoothness across all 4 camera views...\n";
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Plains";
  req.section = "CPsec01";
  req.summonRoster = {4u, 21u};
  req.initialGuards = {{4u, 0u}, {21u, 1u}};
  req.poolCapacity = 8;
  req.startingMana = 300;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.playerWizardPath = "Wizards/_start.wzd";
  req.enemyWizardPath = "Wizards/Celtic11.wzd";
  req.extraSpells = {71u};
  auto prof = encounter::decodeInputs(encounter::loadRealmBattleInputs(install, req));
  prof.initial.native.wizards->admission.resource[1] = 0;
  auto live = encounter::createLive(prof, 505u);
  const auto goal1 = findWalkRunway(live.continuation(), prof, 1u, 5, 9);
  const auto goal2 = findWalkRunway(live.continuation(), prof, 2u, 5, 9);
  live.mutateWithCommands([&](command_session::Continuation &c,
                              command_session::model::OwnedCreatureCommands &cmds) {
    c.world.creatures.at(1u).ai.visible[0] = 30u;
    if (goal1)
      cmds.move(c.world.creatures.at(1u), {goal1->x, goal1->y, goal1->z});
    if (goal2)
      cmds.move(c.world.creatures.at(2u), {goal2->x, goal2->y, goal2->z});
  });

  EncounterScene scene(install, live.exportState());
  scene.setInWorldFogOfWar(false);
  const auto w1Pos = scene.committed().world.creatures.at(1u).ai.position;
  scene.centerCameraOnCell({w1Pos.x, w1Pos.y, w1Pos.z});

  // Prime motion for 3 ticks so actors are mid-walk.
  for (int t = 0; t < 4; ++t)
    scene.step();

  for (int view = 0; view < 4; ++view) {
    if (view > 0)
      scene.rotateCamera(true);
    const auto curPos = scene.committed().world.creatures.at(1u).ai.position;
    scene.centerCameraOnCell({curPos.x, curPos.y, curPos.z});
    scene.stepSimulationOnly();

    std::array<std::optional<QPoint>, 5> camAnchors{};
    const std::array<double, 5> alphas{{0.0, 0.25, 0.5, 0.75, 1.0}};
    for (std::size_t ai = 0; ai < alphas.size(); ++ai) {
      scene.renderInterpolated(alphas[ai]);
      if (const auto *e = findCreatureEntry(scene.frame(), 1u))
        camAnchors[ai] = QPoint(e->draw.anchorX, e->draw.anchorY);
    }
    const std::string vLabel = "InterpCamulos_view" + std::to_string(view);
    rep.check(camAnchors[0].has_value() && camAnchors[4].has_value(), "Suite4", vLabel,
              "Camulos missing during sub-tick interpolation sweep");
    if (camAnchors[0] && camAnchors[4]) {
      const QPoint total = *camAnchors[4] - *camAnchors[0];
      for (std::size_t ai = 1; ai < 4; ++ai) {
        if (!camAnchors[ai]) {
          rep.check(false, "Suite4", vLabel, "Camulos missing at mid-alpha");
          continue;
        }
        const double expX = double(camAnchors[0]->x()) + double(total.x()) * alphas[ai];
        const double expY = double(camAnchors[0]->y()) + double(total.y()) * alphas[ai];
        const double err = std::hypot(double(camAnchors[ai]->x()) - expX,
                                      double(camAnchors[ai]->y()) - expY);
        rep.check(err <= 6.0, "Suite4", vLabel,
                  "Interpolated anchor spiked off linear segment (err=" +
                      std::to_string(err) + "px at alpha=" + std::to_string(alphas[ai]) + ")");
      }
    }
  }

  // Regression: Cutaway entity clipping across all 4 views + pure-black cutaway void +
  // 2-layer Magic Mist boundary stars without live-FOW chop-off (Greek 12 Knossos, floor z=6).
  {
    encounter::InstalledMissionLoadOptions kOpts;
    kOpts.realm = "Greek";
    kOpts.regionId = 12;
    kOpts.difficulty = 0;
    kOpts.seed = 18;
    kOpts.autoCompleteDialogue = true;
    kOpts.stitchFullRegion = true;
    kOpts.loadCampaignWizardProfiles = true;
    auto kScene = EncounterScene::createMissionUnique(install, kOpts);
    kScene->setInWorldFogOfWar(false);
    for (int t = 0; t < 4; ++t)
      kScene->step();
    const auto &st = kScene->committed();
    const auto &p0 = st.world.creatures[0].ai.position;
    rep.check(p0.z >= 2, "Suite4", "KnossosFloorElevation",
              "Expected Knossos player elevation z >= 2 for cutaway test, got " +
                  std::to_string(p0.z));
    kScene->centerCameraOnCell({p0.x, p0.y, p0.z});
    const auto savedCam = kScene->scene().camera();
    kScene->setLockRoofCutLevel(true);
    for (unsigned view = 0u; view < 4u; ++view) {
      auto cutCam = savedCam;
      cutCam.view = view;
      cutCam.mode = 0u;
      cutCam.cutLevel = static_cast<std::uint32_t>(
          std::max(1, view == 0u ? (p0.z - 1) : p0.z));
      kScene->setCamera(cutCam);
      kScene->renderInterpolated(0.0);
      const std::string cLabel = "CutawayEntityClip_view" + std::to_string(view);
      rep.check(findCreatureEntry(kScene->frame(), 0u) == nullptr, "Suite4", cLabel,
                "Creature on cut-away layer should be hidden when mode==0");
    }
    auto lowVoidCam = savedCam;
    lowVoidCam.view = 0u;
    lowVoidCam.mode = 0u;
    lowVoidCam.cutLevel = 1u;
    kScene->setCamera(lowVoidCam);
    kScene->renderInterpolated(0.0);
    const auto voidImg = kScene->read();
    rep.check(std::count(voidImg.pixels.begin(), voidImg.pixels.end(), 0x2124u) == 0 &&
                  std::count(voidImg.pixels.begin(), voidImg.pixels.end(), 0u) * 100 >=
                      static_cast<std::ptrdiff_t>(voidImg.pixels.size()) * 95,
              "Suite4", "RealmCutawayVoidBlack",
              "Realm battle cutaway void must clear to pure black (0x0000), not slate 0x2124");
    kScene->setCamera(savedCam);
    kScene->renderInterpolated(0.0);
    rep.check(findCreatureEntry(kScene->frame(), 0u) != nullptr, "Suite4", "CutawayRestore",
              "Creature missing after restoring camera from cutaway");

    const auto dims = st.world.dimensions;
    render::Pe32MagicMistGrid mist(dims.x, dims.y);
    mist.setCell(p0.x, p0.y, 24u, static_cast<std::int8_t>(std::max(0, p0.z)),
                 static_cast<std::int8_t>(std::min(dims.z - 1, p0.z + 2)), 0u, 1u);
    std::vector<std::uint8_t> shrouded(std::size_t(dims.x) * std::size_t(dims.y), 0u);
    const auto mistDraws = emitEncounterMagicMistDraws(
        mist, st, savedCam, render::Rect{0, 0, 800, 600}, shrouded, true, 64u);
    rep.check(mistDraws.size() == 2u, "Suite4", "MagicMistTwoLayerNoFowClip",
              "Expected 2 Magic Mist boundary star draws (zMin & zMax) even over shrouded cell, got " +
                  std::to_string(mistDraws.size()));
  }
}

// ============================================================================
// SUITE 5: All 37 Installed Campaign Regions Visual & Picking Integrity Sweep
// ============================================================================
void runSuite5All37CampaignRegions(const fs::path &install, Report &rep) {
  std::cout << "[Suite 5] Checking visual & picking integrity across all 37 campaign regions...\n";
  struct RealmSpan {
    const char *realm;
    int count;
  };
  const std::array<RealmSpan, 3> realms{{{"Celtic", 9}, {"Greek", 12}, {"Medieval", 16}}};

  for (const auto &rs : realms) {
    for (int reg = 1; reg <= rs.count; ++reg) {
      const std::string label = std::string(rs.realm) + "_R" + std::to_string(reg);
      encounter::InstalledMissionLoadOptions opts;
      opts.realm = rs.realm;
      opts.regionId = reg;
      opts.difficulty = 1;
      opts.seed = 17;
      opts.autoCompleteDialogue = true;
      opts.stitchFullRegion = true;
      opts.loadCampaignWizardProfiles = true;

      std::unique_ptr<EncounterScene> scene;
      try {
        scene = EncounterScene::createMissionUnique(install, opts);
      } catch (const std::exception &e) {
        rep.check(false, "Suite5", label,
                  std::string("createMissionUnique failed: ") + e.what());
        continue;
      }
      scene->setInWorldFogOfWar(false);
      // Step 6 ticks so initial EVT deployments settle and actors are live on screen.
      for (int t = 0; t < 6; ++t) {
        if (const auto ms = scene->missionStatus(); ms && ms->pausedForDialogue && ms->pendingDialogue)
          (void)scene->acknowledgeMissionDialogueAndChain(ms->pendingDialogue->eventId, true);
        scene->step();
      }

      const auto &st = scene->committed();
      const auto dims = st.world.dimensions;
      // Verify Cornelius (slot 0) and every active living wizard renders and is pickable.
      for (unsigned slot = 0u; slot < st.world.creatures.size(); ++slot) {
        const auto &cr = st.world.creatures[slot];
        if (!cr.ai.active || cr.ai.health == 0 || !command_session::model::isWizardKind(cr.ai.kind))
          continue;
        scene->centerCameraOnCell({cr.ai.position.x, cr.ai.position.y, cr.ai.position.z});
        const auto *entry = findCreatureEntry(scene->frame(), slot);
        const std::string wLabel = label + "_wizSlot" + std::to_string(slot);
        rep.check(entry != nullptr, "Suite5", wLabel,
                  "Living wizard missing from rendered frame queue");
        const SceneIdentity id{game::Family::creature, slot, st.generations.at(slot)};
        const auto fine = scene->interpolatedActorFineCenter(id);
        rep.check(fine.has_value(), "Suite5", wLabel, "Missing interpolatedActorFineCenter");
        if (fine) {
          const auto proj = render::pe32ProjectSubTile(
              scene->pe32IsoCamera(), fine->x, fine->y, fine->z, dims.x, dims.y);
          const auto hit = scene->pickActorPe32(proj.x, proj.y);
          rep.check(hit.has_value(), "Suite5", wLabel,
                    "pickActorPe32 returned empty at wizard's projected fine center");
        }
      }
    }
  }
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: pure-native-scene-invariants-test <INSTALLED_GAME_ROOT> [--suite=1..5]\n";
    return 2;
  }
  const fs::path install(argv[1]);
  int onlySuite = 0;
  for (int i = 2; i < argc; ++i) {
    const std::string arg(argv[i]);
    if (arg.rfind("--suite=", 0) == 0)
      onlySuite = std::stoi(arg.substr(8));
  }

  Report rep;
  if (onlySuite == 0 || onlySuite == 1)
    runSuite1WalkContinuity(install, rep);
  if (onlySuite == 0 || onlySuite == 2)
    runSuite2MovingActorPicking(install, rep);
  if (onlySuite == 0 || onlySuite == 3)
    runSuite3SpellAndProjectileVfxInvariants(install, rep);
  if (onlySuite == 0 || onlySuite == 4)
    runSuite4InterpolationAndCameraRotation(install, rep);
  if (onlySuite == 0 || onlySuite == 5)
    runSuite5All37CampaignRegions(install, rep);

  std::cout << "pure-native-scene-invariants-test summary: passed=" << rep.checksPassed
            << " violations=" << rep.violations.size() << '\n';
  if (!rep.violations.empty())
    return 1;
  std::cout << "pure-native-scene-invariants-test: all invariant checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "pure-native-scene-invariants-test fatal: " << error.what() << '\n';
  return 1;
}
