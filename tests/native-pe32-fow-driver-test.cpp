#include "../apps/native-encounter/pe32_fow_driver.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace render = mnm::render;

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("PE32 FOW DRIVER TEST FAILED: " + msg);
}

cs::Continuation makeBaseWorld(int w, int h, int d) {
  cs::Continuation c{};
  c.world.dimensions = {w, h, d};
  c.world.localOwner = 0;
  for (unsigned i = 0u; i < 8u; ++i)
    c.world.relation[i][i] = 1;
  c.native.present = true;
  c.native.ownerVisibility.emplace();
  for (unsigned i = 0u; i < 8u; ++i)
    c.native.ownerVisibility->sharing[i][i] = 1u;
  return c;
}

cs::model::AutonomousCreature makeCreature(unsigned slot, int owner, unsigned species,
                                           int x, int y, int z, bool active = true,
                                           unsigned health = 100u) {
  cs::model::AutonomousCreature cr{};
  cr.ai.slot = slot;
  cr.ai.owner = owner;
  cr.ai.type = species;
  cr.ai.position = {x, y, z};
  cr.ai.active = active;
  cr.ai.health = health;
  return cr;
}

} // namespace

int main() {
  // 1. buildProbes: uses pe32PhaseSlots, ignores inactive slot collisions, and never
  //    appends observationPoints (open portals must not illuminate 3D FOW).
  {
    auto c = makeBaseWorld(64, 64, 8);
    c.world.creatures.push_back(makeCreature(0u, 0, 0u, 10, 10, 2, true, 200u));
    c.world.creatures.push_back(makeCreature(1u, 0, 5u, 20, 20, 2, true, 120u));
    // Inactive dead creature later in vector sharing stale phase slot 5 with active slot 1:
    c.world.creatures.push_back(makeCreature(2u, 0, 5u, 30, 30, 2, false, 0u));
    c.native.pe32PhaseSlots = {0u, 5u, 5u};
    cs::NativeObservationPoint portalOp{};
    portalOp.position = {50, 50, 2};
    portalOp.owner = 0;
    portalOp.range = 10;
    portalOp.permanent = true;
    c.native.observationPoints.push_back(portalOp);

    const auto probes = enc::Pe32FowDriver::buildProbes(c);
    require(probes.size() == 6u, "probes must size to max(pe32PhaseSlots)+1 = 6");
    require(probes[0].active && probes[0].alive && probes[0].x == 10 && probes[0].y == 10,
            "slot 0 probe mismatch");
    require(probes[5].active && probes[5].alive && probes[5].x == 20 && probes[5].y == 20,
            "inactive creature with colliding pe32PhaseSlot must not overwrite active probe");
    for (std::size_t i = 0u; i < probes.size(); ++i) {
      require(!(probes[i].x == 50 && probes[i].y == 50 && probes[i].active),
              "observationPoints must never enter 3D FOW probes");
    }
    std::cout << "[PASS] buildProbes fixed pe32PhaseSlots, collision guard, and no observationPoints\n";
  }

  // 2. Allied summon triggers requestForceRefresh (0x004f2dd0), while Subversion
  //    conversion of an already-living enemy does NOT reset fowSubTick (0x0051ec40).
  {
    auto c = makeBaseWorld(64, 64, 8);
    c.world.creatures.push_back(makeCreature(0u, 0, 0u, 8, 8, 2, true, 200u));
    c.world.creatures.push_back(makeCreature(1u, 1, 6u, 40, 40, 2, true, 120u)); // live enemy

    render::Pe32LightFowGrid grid(64, 64, 8, render::Pe32LightConfig::retailDefaults());
    enc::Pe32FowDriver driver;
    driver.seed(c, 0);

    enc::Pe32FowDriver::StepOptions opts{};
    opts.localOwner = 0;
    opts.detectSpawnsAndTeleports = false;
    (void)driver.step(grid, c, opts); // initial force-refresh -> subTick = 0
    opts.detectSpawnsAndTeleports = true;
    (void)driver.step(grid, c, opts); // subTick = 1
    (void)driver.step(grid, c, opts); // subTick = 2
    require(grid.fowSubTick() == 2, "expected subTick == 2 before Subversion");

    // Subvert already-living enemy (owner 1 -> 0): must NOT force-refresh!
    c.world.creatures[1].ai.owner = 0;
    const auto subRes = driver.step(grid, c, opts);
    require(!subRes.triggeredForceRefresh,
            "Subversion of an already-living enemy must NOT trigger requestForceRefresh");
    require(grid.fowSubTick() == 3,
            "Subversion must preserve round-robin fowSubTick (expected 3)");

    // Summon brand-new allied unit at (52, 52, 2): MUST force-refresh immediately!
    c.world.creatures.push_back(makeCreature(2u, 0, 7u, 52, 52, 2, true, 100u));
    const auto sumRes = driver.step(grid, c, opts);
    require(sumRes.triggeredForceRefresh,
            "newly summoned allied combat unit must trigger requestForceRefresh");
    require(grid.fowSubTick() == 0,
            "requestForceRefresh must reset fowSubTick to 0");
    require(grid.displayAt(52, 52, 2) > render::Pe32LightConfig::retailDefaults().ambientLight,
            "newly summoned unit tile must be lit immediately on spawn tick");
    std::cout << "[PASS] Summon triggers force-refresh while Subversion preserves fowSubTick\n";
  }

  // 3. Hermes (species 27) spawn & relocation stamp localized immediate reveal
  //    without resetting fowSubTick, and suppressHermesFallback suppresses fallback.
  {
    auto c = makeBaseWorld(64, 64, 8);
    c.world.creatures.push_back(makeCreature(0u, 0, 0u, 8, 8, 2, true, 200u));
    render::Pe32LightFowGrid grid(64, 64, 8, render::Pe32LightConfig::retailDefaults());
    enc::Pe32FowDriver driver;
    driver.seed(c, 0);

    enc::Pe32FowDriver::StepOptions opts{};
    opts.localOwner = 0;
    opts.detectSpawnsAndTeleports = false;
    (void)driver.step(grid, c, opts);
    opts.detectSpawnsAndTeleports = true;
    (void)driver.step(grid, c, opts); // subTick = 1
    (void)driver.step(grid, c, opts); // subTick = 2

    // Spawn Hermes at unexplored (45, 45, 2)
    require(grid.shroudAt(45, 45, 2) == render::kPe32LightDarkest,
            "Hermes spawn site should start unexplored");
    c.world.creatures.push_back(makeCreature(1u, 0, 27u, 45, 45, 2, true, 100u));
    const auto hRes = driver.step(grid, c, opts);
    require(!hRes.triggeredForceRefresh,
            "Hermes spawn must NOT reset fowSubTick via requestForceRefresh");
    require(grid.fowSubTick() == 3, "Hermes spawn must keep fowSubTick advancing (expected 3)");
    require(hRes.appliedImmediateReveal, "Hermes spawn must apply localized immediate reveal");
    require(grid.displayAt(45, 45, 2) > render::Pe32LightConfig::retailDefaults().ambientLight,
            "Hermes spawn tile must be immediately lit");

    // Relocate Hermes > 2 tiles with suppressHermesFallback = true: no fallback reveal
    c.world.creatures[1].ai.position = {10, 50, 2};
    opts.suppressHermesFallback = true;
    const auto hSupRes = driver.step(grid, c, opts);
    require(!hSupRes.appliedImmediateReveal,
            "suppressHermesFallback must prevent duplicate Hermes fallback reveal");
    require(grid.shroudAt(10, 50, 2) == render::kPe32LightDarkest,
            "suppressed Hermes relocation must not stamp fallback shroud reveal");
    std::cout << "[PASS] Hermes spawn/relocation localized reveal and fallback suppression\n";
  }

  // 4. Event 9 Teleport (dx > 1 || dy > 1, including 2-tile jump) triggers force-refresh;
  //    normal 1-tile walk and toroidal wrap-around 1-tile step do NOT.
  {
    auto c = makeBaseWorld(64, 64, 8);
    c.world.creatures.push_back(makeCreature(0u, 0, 0u, 63, 10, 2, true, 200u));
    render::Pe32LightFowGrid grid(64, 64, 8, render::Pe32LightConfig::retailDefaults());
    enc::Pe32FowDriver driver;
    driver.seed(c, 0);

    enc::Pe32FowDriver::StepOptions opts{};
    opts.localOwner = 0;
    opts.detectSpawnsAndTeleports = false;
    (void)driver.step(grid, c, opts);
    opts.detectSpawnsAndTeleports = true;

    // Toroidal 1-tile step across x = 63 -> 0: must NOT trigger force-refresh!
    c.world.creatures[0].ai.position = {0, 10, 2};
    const auto wrapRes = driver.step(grid, c, opts);
    require(!wrapRes.triggeredForceRefresh,
            "toroidal 1-tile step (63 -> 0) must NOT falsely trigger teleport refresh");
    require(grid.fowSubTick() == 1, "subTick should advance to 1 on toroidal walk");

    // Short 2-tile teleport (0 -> 2): MUST trigger force-refresh (0x0051ea96)!
    c.world.creatures[0].ai.position = {2, 10, 2};
    const auto tpRes = driver.step(grid, c, opts);
    require(tpRes.triggeredForceRefresh,
            "2-tile Event 9 teleport (dx=2) must trigger requestForceRefresh");
    require(grid.fowSubTick() == 0, "teleport refresh must reset fowSubTick to 0");
    std::cout << "[PASS] 2-tile teleport refresh and toroidal 1-tile walk guard\n";
  }

  // 5. Pre-FOW vs post-FOW illumination stamps split cleanly and advance consumedStamps.
  {
    auto c = makeBaseWorld(64, 64, 8);
    c.world.creatures.push_back(makeCreature(0u, 0, 0u, 8, 8, 2, true, 200u));
    render::Pe32LightFowGrid grid(64, 64, 8, render::Pe32LightConfig::retailDefaults());
    enc::Pe32FowDriver driver;
    driver.seed(c, 0);

    enc::Pe32FowDriver::StepOptions opts{};
    opts.localOwner = 0;
    opts.detectSpawnsAndTeleports = false;
    (void)driver.step(grid, c, opts);

    const std::vector<cs::model::Cell> stamps = {{30, 30, 2}, {50, 12, 2}};
    const std::vector<bool> preFow = {true, false};
    std::size_t consumed = 0u;

    const bool hadPre = enc::Pe32FowDriver::applyPreFowIlluminationStamps(
        grid, stamps, preFow, consumed, /*strictPe32ImmediateReveal=*/false);
    require(hadPre, "expected pre-FOW stamp to apply");
    require(grid.shroudAt(30, 30, 2) > render::kPe32LightDarkest,
            "pre-FOW stamp cell must be explored before step()");
    require(grid.shroudAt(50, 12, 2) == render::kPe32LightDarkest,
            "post-FOW stamp cell must NOT be applied during applyPreFowIlluminationStamps");

    opts.detectSpawnsAndTeleports = true;
    opts.strictPe32ImmediateReveal = false;
    const auto stepRes = driver.step(grid, c, opts, &stamps, &preFow, &consumed);
    require(stepRes.appliedImmediateReveal, "expected post-FOW stamp to apply during step()");
    require(consumed == stamps.size(), "consumedStamps must advance to stamps.size()");
    require(grid.displayAt(50, 12, 2) > render::Pe32LightConfig::retailDefaults().ambientLight,
            "post-FOW stamp cell must be lit after step()");
    std::cout << "[PASS] Pre-FOW and post-FOW illumination stamp routing\n";
  }

  std::cout << "ALL PE32 FOW DRIVER TESTS PASSED\n";
  return 0;
}
