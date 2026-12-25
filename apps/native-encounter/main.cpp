#include "../../game/persistence/snapshot.hpp"
#include "encounter_combat_api.hpp"
#include "encounter_profile.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <charconv>
#include <iostream>
#include <stdexcept>
namespace {
unsigned number(const char *s) {
  unsigned v = 0;
  const auto end = s + std::char_traits<char>::length(s);
  auto r = std::from_chars(s, end, v);
  if (r.ec != std::errc{} || r.ptr != end)
    throw std::invalid_argument("invalid encounter argument");
  return v;
}
void advance(mnm::game::CreatureRuleSession &s, unsigned ticks) {
  if (ticks > 8192)
    throw std::invalid_argument("encounter tick bound");
  for (unsigned i = 0; i < ticks; ++i)
    s.step();
}
void result(const mnm::game::CreatureRuleSession &s) {
  auto c = mnm::command_session::decode(s.world().state().systems);
  auto stats = mnm::encounter::statistics(c);
  std::cout << "{\"success\":true,\"ticks\":" << c.native.tick
            << ",\"regions\":" << c.native.regions.size()
            << ",\"hits\":" << stats.hits << ",\"damage\":" << stats.damage
            << ",\"stuns\":" << stats.stuns
            << ",\"knockbacks\":" << stats.knockbacks
            << ",\"deaths\":" << stats.deaths << ",\"actors\":[";
  bool first = true;
  for (const auto &a : c.world.creatures) {
    if (!first)
      std::cout << ',';
    first = false;
    std::cout << "{\"health\":" << a.ai.health
              << ",\"active\":" << (a.ai.active ? "true" : "false")
              << ",\"behavior\":" << a.ai.behavior
              << ",\"action\":" << a.ai.action
              << ",\"motion\":" << (a.ai.motion ? "true" : "false")
              << ",\"position\":[" << a.ai.position.x << ',' << a.ai.position.y
              << ',' << a.ai.position.z << "]}";
  }
  std::cout << ']';
  if (c.native.ownerPlanner && c.native.wizards) {
    const auto actor = c.native.ownerPlanner->actor;
    const auto *planner = &*c.native.ownerPlanner;
    unsigned nextSerial = planner->nextSerial;
    if (const auto &sources = c.native.ownerSources) {
      nextSerial = sources->nextSerial;
      for (const auto &row : sources->planners)
        if (row.planner &&
            std::find(row.planner->members.begin(), row.planner->members.end(), actor) !=
                row.planner->members.end()) {
          planner = &*row.planner;
          break;
        }
    }
    std::cout << ",\"owner_planner\":{\"actor\":" << actor
              << ",\"kind6_active\":" << (planner->active ? "true" : "false")
              << ",\"active_serial\":" << planner->activeSerial
              << ",\"next_serial\":" << nextSerial
              << ",\"shared_scheduler\":" << (c.native.wizards->mixed ? "true" : "false");
    if (c.native.mixedGroupBase || c.native.ownerSources) {
      std::cout << ",\"group_members\":[";
      for (unsigned i = 0; i < planner->members.size(); ++i)
        std::cout << (i ? "," : "") << planner->members[i];
      std::cout << ']';
    }
    std::cout << '}';
  }
  if (c.native.ownerSources && c.native.wizards) {
    const auto &sources = *c.native.ownerSources;
    std::cout << ",\"source_merges\":" << sources.merges;
    if (c.native.mixedSourceSplits)
      std::cout << ",\"source_splits\":" << sources.splits;
    std::cout << ",\"ordinary_sources\":[";
    bool first = true;
    for (const auto &row : sources.planners) {
      if (!row.planner)
        continue;
      const auto &planner = *row.planner;
      std::cout << (first ? "" : ",") << "{\"owner\":" << planner.owner
                << ",\"kind6_serial\":" << (planner.active ? planner.activeSerial : 0)
                << ",\"members\":[";
      for (unsigned i = 0; i < planner.members.size(); ++i)
        std::cout << (i ? "," : "") << planner.members[i];
      std::cout << "]}";
      first = false;
    }
    std::cout << ']';
  }
  if (c.native.ownerSources && c.native.ownerSources->defence) {
    const auto &defence = *c.native.ownerSources->defence;
    const auto *script = defence.interaction ? &*defence.interaction : nullptr;
    const char *name = defence.bank ? "general" : script ? "interaction" : defence.guarding() ? "guard" : "retreat";
    const bool pending = defence.search || defence.guardSearch || (script && script->search);
    std::cout << ",\"" << name << "\":{\"pending\":" << (pending ? "true" : "false")
              << ",\"installations\":" << defence.installations << ",\"orders\":" << defence.orders
              << ",\"active_serial\":" << (defence.active ? defence.active->serial : 0);
    if (defence.guarding())
      std::cout << ",\"completed_interaction_visits\":" << defence.completedInteractionVisits;
    if (defence.bank)
      std::cout << ",\"active_kind\":" << defence.activeKind();
    if (script)
      std::cout << ",\"completed\":"
                << (script->state == mnm::command_session::NativeInteraction::State::finished ? "true" : "false");
    std::cout << '}';
  }
  if(c.native.wizards){const auto &w=*c.native.wizards;
    std::cout<<",\"wizard\":{\"casts\":"<<w.casts<<",\"heals\":"<<w.heals<<",\"impacts\":"<<w.impacts<<",\"bounces\":"<<w.bounces<<",\"expirations\":"<<w.expirations
             <<",\"summons\":"<<w.summons<<",\"decisions\":"<<w.decisions<<",\"refusals\":"<<w.refusedCasts;
    if(!w.spellMeta.empty() || w.economy.originalRules || w.strategic.enabled){
      std::cout<<",\"interruptions\":"<<w.interruptions<<",\"subversions\":"<<w.subversions
               <<",\"teleports\":"<<w.teleports<<",\"terrain_edits\":"<<w.terrainEdits
               <<",\"dispels\":"<<w.dispels<<",\"mana_refunded\":"<<w.economy.manaRefundedFixed;
      if(w.strategic.enabled){
        std::cout<<",\"strategic\":{\"k8\":"<<w.strategic.kind8Installs
                 <<",\"k9\":"<<w.strategic.kind9Installs<<",\"k11\":"<<w.strategic.kind11Installs
                 <<",\"k12\":"<<w.strategic.kind12Installs<<",\"k13\":"<<w.strategic.kind13Installs
                 <<",\"k14\":"<<w.strategic.kind14Installs
                 <<",\"items_collected\":"<<w.strategic.itemsCollected<<"}";
      }
    }
    std::cout<<",\"mana\":[";
    for(unsigned i=0;i<w.controllers.size();++i){if(i)std::cout<<',';std::cout<<w.admission.resource[w.controllers[i].actor];}
    std::cout<<"]}";
  }
  std::cout << "}\n";
}
} // namespace
int main(int argc, char **argv) try {
  using namespace mnm;
  const std::string command=argc>1?argv[1]:"";
  const bool sources=command=="run-sources" || command=="run-autogroups" || command=="run-skirmish";
  const bool grouped=command=="run-combined-group-planner";
  const bool automaticMixed=command=="run-combined-auto-planner";
  const bool retreat=command=="run-combined-retreat-planner";
  const bool guard=command=="run-combined-guard-planner";
  const bool interaction=command=="run-combined-interaction-planner";
  const bool general=command=="run-combined-general-planner";
  const bool combined=grouped || automaticMixed || retreat || guard || interaction || general || command=="run-combined-planner";
  const bool wizards=combined || command=="run-wizards";
  const bool planner=sources || combined || command=="run-planner";
  const bool regional=planner || command=="run-regional" || command=="run-danger" || command=="run-knowledge" || command=="run-visibility";
  if(argc==10 && (command=="run" || wizards || regional)){
    const unsigned scenario=wizards?10:command=="run-skirmish"?9:sources?8:0;
    auto p=encounter::decodeInputs(encounter::loadInputs(argv[2],{number(argv[3]),number(argv[4]),number(argv[5]),number(argv[6])},scenario));
    if(regional)encounter::enableRegionalNavigation(p);
    if(command=="run-danger")encounter::enableRegionalDanger(p);
    if(command=="run-knowledge")encounter::enableOwnerKnowledge(p);
    if(command=="run-visibility")encounter::enableOwnerVisibility(p);
    if(planner)encounter::enableOwnerPlanner(p,std::filesystem::path(argv[2])/"AI/Brain.dat",number(argv[7]));
    if(grouped)encounter::enableMixedGroupPlanner(p);
    if(automaticMixed)command_session::prepareNativeMixedAutomaticSources(p.initial);
    if(retreat)encounter::enableMixedRetreatPlanner(p,std::filesystem::path(argv[2])/"AI/Brain.dat");
    if(guard)encounter::enableMixedGuardPlanner(p,std::filesystem::path(argv[2])/"AI/Brain.dat");
    if(interaction)encounter::enableMixedInteractionPlanner(p);
    if(general)encounter::enableMixedGeneralPlanner(p,std::filesystem::path(argv[2])/"AI/Brain.dat");
    if(command=="run-autogroups")mnm::command_session::enableAutomaticOwnerSources(p.initial);
    auto s=encounter::create(p,number(argv[7]));advance(s,number(argv[8]));
    game::writeSnapshot(argv[9],s.world().state());result(s);return 0;
  }
  if (argc == 9 && (command == "run-battle" || command == "run-spellbook-battle")) {
    encounter::RealmBattleRequest req;
    req.realm = argv[3];
    req.section = argv[4];
    req.humanPlayer = false;
    if (command == "run-spellbook-battle") {
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      req.grantIngredients = {1, 2, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17, 18};
      req.talismans = {5, 5, 5};
    }
    std::string spec(argv[5]);
    if (spec == "all23") {
      req.summonRoster = encounter::allCreatureSpecies();
    } else if (spec != "all") {
      std::size_t pos = 0;
      while (pos <= spec.size()) {
        const auto comma = spec.find(',', pos);
        const auto token =
            spec.substr(pos, comma == std::string::npos ? comma : comma - pos);
        if (token.empty())
          throw std::invalid_argument("empty species id");
        req.summonRoster.push_back(number(token.c_str()));
        if (comma == std::string::npos)
          break;
        pos = comma + 1;
      }
    }
    auto p = encounter::decodeInputs(
        encounter::loadRealmBattleInputs(argv[2], req));
    auto live = encounter::createLive(p, number(argv[6]));
    const unsigned ticks = number(argv[7]);
    if (ticks > 8192)
      throw std::invalid_argument("encounter tick bound");
    for (unsigned i = 0; i < ticks; ++i)
      live.step();
    auto state = live.exportState();
    game::writeSnapshot(argv[8], state);
    game::World world(0);
    world.restore(std::move(state));
    game::CreatureRuleSession s(std::move(world), encounter::runtime(p));
    result(s);
    return 0;
  }
  if (argc == 10 && command == "run-map") {
    auto parseTeam = [](const char *spec, unsigned owner,
                        std::vector<encounter::SkirmishUnitSpec> &out) {
      std::string text(spec);
      if (text.empty())
        throw std::invalid_argument("empty species team");
      std::size_t pos = 0;
      while (pos <= text.size()) {
        const auto comma = text.find(',', pos);
        const auto token =
            text.substr(pos, comma == std::string::npos ? comma : comma - pos);
        if (token.empty())
          throw std::invalid_argument("empty species id");
        out.push_back({number(token.c_str()), owner});
        if (comma == std::string::npos)
          break;
        pos = comma + 1;
      }
    };
    std::vector<encounter::SkirmishUnitSpec> units;
    parseTeam(argv[5], 0, units);
    parseTeam(argv[6], 1, units);
    encounter::RealmMapRequest req;
    req.realm = argv[3];
    req.section = argv[4];
    auto p = encounter::decodeInputs(
        encounter::loadRealmMapSkirmishInputs(argv[2], req, units));
    auto live = encounter::createLive(p, number(argv[7]));
    const unsigned ticks = number(argv[8]);
    if (ticks > 8192)
      throw std::invalid_argument("encounter tick bound");
    for (unsigned i = 0; i < ticks; ++i)
      live.step();
    auto state = live.exportState();
    game::writeSnapshot(argv[9], state);
    game::World world(0);
    world.restore(std::move(state));
    game::CreatureRuleSession s(std::move(world), encounter::runtime(p));
    result(s);
    return 0;
  }
  if (argc == 12 && command == "run-species") {
    auto parseTeam = [](const char *spec, unsigned owner,
                        std::vector<encounter::SkirmishUnitSpec> &out) {
      std::string text(spec);
      if (text.empty())
        throw std::invalid_argument("empty species team");
      std::size_t pos = 0;
      while (pos <= text.size()) {
        const auto comma = text.find(',', pos);
        const auto token =
            text.substr(pos, comma == std::string::npos ? comma : comma - pos);
        if (token.empty())
          throw std::invalid_argument("empty species id");
        out.push_back({number(token.c_str()), owner});
        if (comma == std::string::npos)
          break;
        pos = comma + 1;
      }
    };
    std::vector<encounter::SkirmishUnitSpec> units;
    parseTeam(argv[7], 0, units);
    parseTeam(argv[8], 1, units);
    auto p = encounter::decodeInputs(encounter::loadSpeciesSkirmishInputs(
        argv[2], {number(argv[3]), number(argv[4]), number(argv[5]), number(argv[6])},
        units));
    auto s = encounter::create(p, number(argv[9]));
    advance(s, number(argv[10]));
    game::writeSnapshot(argv[11], s.world().state());
    result(s);
    return 0;
  }
  if (argc == 5 && std::string(argv[1]) == "resume") {
    auto saved = game::readSnapshot(argv[2]);
    auto p = encounter::decodeInputs(saved.campaign);
    game::World world(0);
    world.restore(std::move(saved));
    game::CreatureRuleSession s(std::move(world), encounter::runtime(p));
    advance(s, number(argv[3]));
    game::writeSnapshot(argv[4], s.world().state());
    result(s);
    return 0;
  }
  if (argc == 10 && std::string(argv[1]) == "edit-terrain") {
    auto saved = game::readSnapshot(argv[2]);
    auto p = encounter::decodeInputs(saved.campaign);
    game::World world(0);
    world.restore(std::move(saved));
    game::CreatureRuleSession s(std::move(world), encounter::runtime(p));
    const auto kind = number(argv[6]), mask = number(argv[7]),
               value = number(argv[8]);
    if (kind > 65535 || mask > 65535 || value > 65535)
      throw std::invalid_argument("terrain edit word bound");
    encounter::editTerrain(
        s, p,
        {{{int(number(argv[3])), int(number(argv[4])), int(number(argv[5]))},
          std::uint16_t(kind),
          std::uint16_t(mask),
          std::uint16_t(value)}});
    game::writeSnapshot(argv[9], s.world().state());
    result(s);
    return 0;
  }
  std::cerr << "Usage: native-encounter run|run-regional|run-danger|run-knowledge|run-visibility|run-planner|run-sources|run-autogroups|run-skirmish|run-wizards|run-combined-planner|run-combined-group-planner|run-combined-auto-planner|run-combined-retreat-planner|run-combined-guard-planner|run-combined-interaction-planner|run-combined-general-planner INSTALL X "
               "Y WIDTH "
               "HEIGHT SEED "
               "TICKS NEW_SNAPSHOT\n"
               "       native-encounter run-species INSTALL X Y WIDTH HEIGHT TEAM_A TEAM_B SEED TICKS NEW_SNAPSHOT\n"
               "       native-encounter run-map INSTALL REALM SECTION TEAM_A TEAM_B SEED TICKS NEW_SNAPSHOT\n"
               "       native-encounter resume SNAPSHOT "
               "TICKS NEW_SNAPSHOT\n       native-encounter edit-terrain "
               "SNAPSHOT X Y Z KIND MASK VALUE NEW_SNAPSHOT\n";
  return 2;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
