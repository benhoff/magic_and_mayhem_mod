#pragma once
#include "../../reconstruction/creature-ai/regional_graph.hpp"
#include "../../reconstruction/creature-ai/contribution_account.hpp"
#include "../command-session/native_providers.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../world-scene/map_navigation.hpp"
#include <filesystem>
namespace mnm::encounter {
namespace cs = command_session;
struct MpsCreatureSpawn {
  cs::model::Cell position;
  unsigned type = 0, chance = 0, owner = 0;
};
struct MpsPlacementSummary {
  std::vector<cs::model::Cell> wizardAnchors;
  std::vector<MpsCreatureSpawn> creatures;
  std::vector<cs::model::Cell> artifacts;
  std::vector<cs::model::Cell> powerPoints;
};
struct RealmMapRequest {
  std::string realm;
  std::string section;
  std::optional<scene::MapCrop> crop;
  unsigned targetWidth = 0;
  unsigned targetHeight = 0;
  bool sealBorder = false;
  bool loadMps = true;
};
struct Profile {
  game::Bytes bytes;
  cs::NativeCreatureProfile native;
  cs::Continuation initial;
  reconstruction::combat::MeleeInputs melee;
  reconstruction::combat::ContributionProfiles taskCredit;
  unsigned maximum = 0, scenario = 0;
  std::vector<std::size_t> navigationSeal;
  unsigned projectedObjects = 0, projectedReferences = 0;
  // Opt-in mixed wizard encounter; older ordinary profiles retain their input.
  std::array<std::array<int,28>,28> stun{};
  std::string realmLabel;
  std::optional<MpsPlacementSummary> mps;
};
// Portable immutable inputs: encrypted CFG/HTH, ANI, MAP, TTD and crop.
game::Bytes loadInputs(const std::filesystem::path &, scene::MapCrop,
                       unsigned scenario = 0);
Profile decodeInputs(game::Bytes);
std::array<cs::model::RegionalCreatureShape, 28>
navigationShapes(const Profile &);
void enableRegionalNavigation(Profile &, unsigned capacity = 512);
void enableRegionalDanger(Profile &);
void enableOwnerKnowledge(Profile &);
void enableOwnerVisibility(Profile &);
void placeOwnerPlannerEncounter(Profile &);
void enableOwnerPlanner(Profile &, const std::filesystem::path &brain, unsigned seed);
// Installed Plains battle. Keep the autonomous fixture as the default.
enum class ManaControl { neutral, player, enemy, contested };
struct ManaSite {
  // Actor stands, in cell coordinates, on the installed 32x32 Plains crop.
  static constexpr cs::model::Cell center{1, 4, 3};
  ManaControl control = ManaControl::neutral;
  int player = -1, enemy = -1;
};
ManaSite manaSite(const cs::Continuation &);
bool clearSpellShot(const cs::Continuation &, const Profile &, unsigned source,
                    unsigned target);
enum class BattleMode { standard, power, veterancy, roster };
BattleMode battleMode(const game::Bytes &inputs);
bool isManaBattle(const game::Bytes &inputs);
inline bool isVeterancyBattle(BattleMode mode) {
  return mode == BattleMode::veterancy || mode == BattleMode::roster;
}
inline bool isVeterancyBattle(const game::Bytes &inputs) {
  return isVeterancyBattle(battleMode(inputs));
}
inline bool isRosterBattle(const game::Bytes &inputs) {
  return battleMode(inputs) == BattleMode::roster;
}
struct SpeciesMetadata {
  unsigned type = 0;
  const char *name = "";
  const char *animationPath = "";
};
struct SkirmishUnitSpec {
  unsigned type = 0;
  unsigned owner = 0;
};
std::optional<SpeciesMetadata> speciesMetadata(unsigned type);
inline bool isCombatCreature(unsigned type) {
  return cs::isOrdinaryCombatType(type);
}
bool isOrdinaryGroundSpecies(unsigned type);
std::vector<unsigned> ordinaryGroundSpecies();
const char *creatureName(unsigned type);
bool isSpeciesSkirmish(const game::Bytes &inputs);
bool isRealmMapSkirmish(const game::Bytes &inputs);
game::Bytes loadSpeciesSkirmishInputs(const std::filesystem::path &install,
                                      scene::MapCrop crop,
                                      const std::vector<SkirmishUnitSpec> &units);
game::Bytes loadRealmMapSkirmishInputs(const std::filesystem::path &install,
                                       const RealmMapRequest &request,
                                       const std::vector<SkirmishUnitSpec> &units);

struct Veterancy {
  unsigned xp, rank, next; // Next threshold is zero at the highest rank.
};
void initializeVeterancy(cs::Continuation &);
void resetVeterancy(cs::Continuation &, unsigned slot);
std::optional<Veterancy> veterancy(const cs::Continuation &, game::Handle);

game::Bytes battleInputs(const std::filesystem::path &install, BattleMode);
game::State newBattle(const std::filesystem::path &install, BattleMode = BattleMode::standard,
                      std::uint32_t seed = 17);
void enableMixedRetreatPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedGuardPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedInteractionPlanner(Profile &);
void enableMixedGeneralPlanner(Profile &, const std::filesystem::path &brain);
void enableMixedGroupPlanner(Profile &);
void editTerrain(game::CreatureRuleSession &, const Profile &,
                 const std::vector<cs::NativeTerrainEdit> &);
cs::NativeConsequenceFactory consequences(const Profile &);
using WizardVerifier = std::function<void(const cs::Continuation &)>;
std::shared_ptr<const cs::Runtime> runtime(const Profile &,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {});
game::CreatureRuleSession create(const Profile &, unsigned seed,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {});
cs::LiveSession createLive(const Profile &, unsigned seed,cs::NativeOwnerTaskVerifier = {}, WizardVerifier = {});
struct Statistics {
  unsigned hits = 0, damage = 0, stuns = 0, knockbacks = 0, deaths = 0,
           cues = 0;
};
Statistics statistics(const cs::Continuation &);
} // namespace mnm::encounter
