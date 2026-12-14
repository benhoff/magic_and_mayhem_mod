#include "skirmish-policy.hpp"
#include "../apps/native-encounter/commander.hpp"
#include "../game/persistence/snapshot.hpp"
#include <charconv>
#include <iostream>

namespace {
using namespace mnm;
using namespace skirmish;
namespace fs = std::filesystem;

void require(bool ok, const char *message) {
  if (!ok)
    throw std::runtime_error(message);
}

void act(game::CreatureRuleSession &session, const encounter::Profile &profile,
         const Continuation &c, const Decision &d) {
  switch (d.action) {
  case Action::wait:
    return;
  case Action::attack:
    require(encounter::targetGroup(session, d.units, d.target, false, false), "attack rejected");
    return;
  case Action::capture: {
    const auto p = encounter::ManaSite::center;
    require(encounter::moveGroup(session, profile.native, d.units, {p.x, p.y, p.z},
                                 encounter::Formation::line, false, false), "move rejected");
    return;
  }
  default:
    const auto wizard = c.native.wizards->controllers[0].actor;
    game::CreatureIntent cast{{wizard, c.generations.at(wizard)}, game::CreatureOrderKind::cast, {}, {}};
    cast.spell = d.action == Action::summon ? 17
               : d.action == Action::summonFaun ? 19
               : d.action == Action::bloodLust ? 42
               : d.action == Action::cure ? 41 : 73;
    if (cast.spell != 17 && cast.spell != 19)
      cast.target = d.target;
    session.command(cast);
  }
}

void save(const fs::path &path, const game::State &state) {
  require(game::writeSnapshot(path, state).durable, "checkpoint write failed");
}

void play(game::State initial, const fs::path &out, bool resume) {
  auto profile = encounter::decodeInputs(initial.campaign);
  game::World world(0);
  world.restore(std::move(initial));
  game::CreatureRuleSession session(std::move(world), encounter::runtime(profile));
  const auto state = [&]() -> const auto & { return session.world().state(); };
  bool saved = resume;
  try {
    for (;;) {
      const auto c = command_session::decode(state().systems);
      const auto tick = state().tick;
      require(c.native.tick == tick, "stale command state");
      if (const auto end = result(c)) {
        save(out / (resume ? "cold.mnw" : "end.mnw"), state());
        std::cout << end << " " << tick << std::endl;
        return;
      }
      require(tick < 4000, "no result within 4000 ticks");
      if (!saved && encounter::manaSite(c).player >= 0 && encounter::statistics(c).damage) {
        save(out / "fight.mnw", state());
        std::cout << "saved " << tick << std::endl;
        saved = true;
      }
      // Sample on a fixed cadence, with no scripted action times.
      if (tick % 2 == 0) {
        const auto d = decide(c, profile);
        if (d.action != Action::wait) {
          std::cout << tick << " " << static_cast<unsigned>(d.action) << " " << d.target.slot;
          for (auto unit : d.units)
            std::cout << " " << unit.slot;
          std::cout << std::endl;
          act(session, profile, c, d);
        }
      }
      session.step();
      require(state().tick == tick + 1, "nonadvancing tick");
    }
  } catch (...) {
    save(out / "failure.mnw", state());
    std::cerr << "tick " << state().tick << ": ";
    throw;
  }
}
} // namespace

int main(int argc, char **argv) try {
  const bool roster = argc == 5 && std::string_view(argv[1]) == "--roster";
  require(argc == 4 || roster, "skirmish-player [--roster] INSTALL SEED OUTPUT | --resume SAVE OUTPUT");
  const int offset = roster ? 1 : 0;
  const fs::path out = argv[3 + offset];
  if (!roster && std::string_view(argv[1]) == "--resume") {
    play(game::readSnapshot(argv[2]), out, true);
  } else {
    std::uint32_t seed = 0;
    const std::string_view input = argv[2 + offset];
    const auto parsed = std::from_chars(input.begin(), input.end(), seed);
    require(parsed.ec == std::errc{} && parsed.ptr == input.end(), "invalid seed");
    const auto mode = roster ? encounter::BattleMode::roster : encounter::BattleMode::veterancy;
    auto initial = encounter::newBattle(argv[1 + offset], mode, seed);
    require(command_session::decode(initial.systems).seed == seed, "seed not committed");
    save(out / "start.mnw", initial);
    play(std::move(initial), out, false);
  }
} catch (const std::exception &error) {
  std::cerr << error.what() << std::endl;
  return 1;
}
