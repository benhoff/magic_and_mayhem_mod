#include "greenhenge_planner.hpp"
#include "frozen_navigation.hpp"
#include "frozen_regional_routing.hpp"

#include "../../assets/creature_movement.hpp"
#include "../../assets/evt.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_general_queue.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"

#include <algorithm>
#include <fstream>
#include <locale>
#include <stdexcept>
#include <string_view>

namespace mnm::sandbox {
namespace {
namespace model = reconstruction::combat;
constexpr model::Extent greenhengeDimensions{80, 80, 23};
constexpr int greenhengeBoundary = 0;

bool withinMap(model::Cell cell) {
    return cell.x >= 0 && cell.x < greenhengeDimensions.x &&
           cell.y >= 0 && cell.y < greenhengeDimensions.y &&
           cell.z >= 0 && cell.z < greenhengeDimensions.z;
}

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::istream& operator>>(std::istream& in, model::Cell& cell) {
    return in >> cell.x >> cell.y >> cell.z;
}
template<class T, class E>
T checkedAsset(std::variant<T, E> result, const std::string& path) {
    if (const auto* error = std::get_if<E>(&result))
        throw std::runtime_error(path + ": " + error->detail);
    return std::get<T>(std::move(result));
}

void checkCropPlacement(const GreenhengeCropPlacement& crop) {
    require(crop.regus == model::Cell{13, 29, 7} && crop.destination == model::Cell{23, 29, 6} &&
            crop.cornelius == model::Cell{27, 33, 6}, "Invalid Greenhenge crop placements");
}

void initializeStartup(GreenhengePlannerInput& input, const std::filesystem::path& installation,
                       const std::vector<std::byte>& retained, unsigned capacity,
                       const std::array<GreenhengeSectionPlacement, 7>& sections,
                       const GreenhengeTerrainObserver& observeTerrain, bool installedLookup,
                       const std::optional<GreenhengeCropPlacement>& crop) {
    const auto lookupMovement = installedLookup ? std::optional{input.query.movement} : std::nullopt;
    auto graph = buildGreenhengeStartupGraph(installation, retained, capacity, sections, observeTerrain,
                                             lookupMovement, crop);
    input.regions = std::move(graph.regions);
    input.lookup = std::move(graph.lookup);
    input.movementCrop = std::move(graph.movementCrop);
    input.assembledAtStartup = true;
    input.installedStartupTerrain = retained.empty();
    input.installedEndpointLookup = installedLookup;
}

const assets::EvtArea& uniqueMarker(const assets::EvtAsset& evt, std::string_view name) {
    const assets::EvtArea* found = nullptr;
    for (const auto& area : evt.areas) {
        if (assets::evtAreaName(area) != name)
            continue;
        if (found)
            throw std::runtime_error("Ambiguous Greenhenge EVT name: " + std::string(name));
        found = &area;
    }
    if (!found)
        throw std::runtime_error("Missing Greenhenge EVT name: " + std::string(name));
    return *found;
}
} // namespace

GreenhengePlannerInput readInstalledGreenhengePlanner(
    const std::filesystem::path& installation, const GreenhengeTerrainObserver& observeTerrain) {
    const auto store = checkedAsset(assets::AssetStore::create(installation), installation.string());
    const std::string scriptPath = "Realms/Celtic/CelticScript2.CFG";
    const auto script = checkedAsset(assets::loadConfig(*checkedAsset(store.open(scriptPath), scriptPath)), scriptPath);
    const auto event = [&](const char* field) -> std::string_view {
        const auto* value = script.find("EVENT_8", field);
        return value ? std::string_view(*value) : std::string_view{};
    };
    const auto valid = event("Valid");
    const auto* actions = script.find("EVENT_8", "NumberOfActions");
    require((valid == "True" || valid == "TRUE" || valid == "true" || valid == "1" ||
             valid == "yes" || valid == "on") &&
            event("EventType") == "COMMAND" && event("CommandCharacter") == "Regus" &&
            event("DestinationType") == "LOCATION" && event("DestinationLocation") == "CP1 Unicorn2" &&
            event("DependentCharacter") == "Cornelius" && event("DependentLocation") == "CP1 Unicorn Trigger" &&
            event("Rating") == "100" && (!actions || *actions == "0"),
            "Unsupported Greenhenge event 8 binding");

    const std::string evtPath = "Realms/Celtic/Plains/CPsec01.evt";
    const auto evt = checkedAsset(assets::loadEvt(*checkedAsset(store.open(evtPath), evtPath)), evtPath);
    const auto& regus = uniqueMarker(evt, "CP1 Unicorn Start");
    const auto& destination = uniqueMarker(evt, event("DestinationLocation"));
    const auto& cornelius = uniqueMarker(evt, "CP1 Mana Sprite");
    const auto& trigger = uniqueMarker(evt, event("DependentLocation"));
    const auto layout = generateGreenhengeLayout(store);
    const auto markerSection = std::find_if(layout.sections.begin(), layout.sections.end(),
                                           [](const auto& section) { return section.section == 1; });
    require(markerSection != layout.sections.end() && markerSection->rotation == 3,
            "Unexpected Greenhenge event section placement");
    const auto world = [&](const std::array<std::int32_t, 3>& point) {
        const auto [x, y, z] = point;
        require(x >= 0 && x < 40 && y >= 0 && y < 40 && z >= 0 && z < greenhengeDimensions.z,
                "Greenhenge EVT point outside CPsec01");
        return model::Cell{markerSection->x + y, markerSection->y + 39 - x, z};
    };
    const GreenhengeCropPlacement crop{world(regus.first), world(destination.first), world(cornelius.first)};
    checkCropPlacement(crop);

    const auto first = world(trigger.first), second = world(trigger.second);
    GreenhengePlannerInput input;
    input.goal = crop.destination;
    input.triggerLow = {std::min(first.x, second.x), std::min(first.y, second.y), std::min(first.z, second.z)};
    input.triggerHigh = {std::max(first.x, second.x), std::max(first.y, second.y), std::max(first.z, second.z)};
    require(input.triggerLow == model::Cell{26, 28, 5} && input.triggerHigh == model::Cell{31, 35, 7},
            "Unexpected Greenhenge trigger area");

    const std::string creaturePath = "CFG/Encrypted/creature.cfg";
    const auto cfg = checkedAsset(assets::loadConfig(*checkedAsset(store.open(creaturePath), creaturePath), true), creaturePath);
    const auto unicorn = reconstruction::normalizeCreatureMovementConfig(assets::creatureMovementConfig(cfg, 7));
    input.query = {{unicorn.height, unicorn.width, 0, unicorn.swimming, 0, 7, 0}, false};
    input.score = 1;
    input.speed = 742; // The installed ANI profile is checked against this maximum during crop assembly.
    initializeStartup(input, installation, {}, 1345, layout.sections, observeTerrain, true, crop);
    return input;
}

GreenhengePlannerInput readGreenhengePlanner(const std::filesystem::path& installation,
                                            const std::filesystem::path& terrain,
                                            const GreenhengeTerrainObserver& observeTerrain) {
    auto plannerPath = terrain;
    plannerPath += ".planner";
    std::ifstream in(plannerPath, std::ios::ate);
    require(bool(in), "Missing Greenhenge planner input. Run prepare-greenhenge-viewer.py");
    require(in.tellg() > 0 && in.tellg() <= 8 * 1024 * 1024, "Invalid Greenhenge planner input size");
    in.seekg(0);
    in.imbue(std::locale::classic());
    GreenhengePlannerInput input;
    auto& movement = input.query.movement;
    std::string version;
    int count = 0;
    in >> version;
    const bool installedCrop = version == "MNMREGUS7";
    const bool installedLookup = installedCrop || version == "MNMREGUS6";
    const bool installedTerrain = installedLookup || version == "MNMREGUS5";
    const bool startup = installedTerrain || version == "MNMREGUS4";
    require(startup || version == "MNMREGUS3", "Unsupported Greenhenge planner input. Run prepare-greenhenge-viewer.py");
    in >> count >> input.goal >> input.speed >> input.score
       >> movement.type_0c >> movement.type_08 >> movement.object_104 >> movement.type_44
       >> input.triggerLow >> input.triggerHigh;
    require(bool(in) && count > 1 && count <= 4096 && withinMap(input.goal) && input.score == 1 &&
            input.speed == 742 && movement.type_0c == 3 && movement.type_08 == 2 &&
            movement.object_104 == 0 && movement.type_44 == 1 &&
            input.triggerLow == model::Cell{26, 28, 5} && input.triggerHigh == model::Cell{31, 35, 7},
            "Invalid Greenhenge planner header");
    movement.type_index = 7;
    input.query.creature = false;
    if (startup) {
        std::optional<GreenhengeCropPlacement> crop;
        if (installedCrop) {
            crop.emplace();
            crop->destination = input.goal;
            in >> crop->regus >> crop->cornelius;
            require(bool(in), "Invalid Greenhenge crop placements");
            checkCropPlacement(*crop);
        }
        std::array<GreenhengeSectionPlacement, 7> sections{};
        for (auto& section : sections)
            in >> section.section >> section.x >> section.y >> section.rotation;
        require(bool(in), "Invalid Greenhenge startup section table");
        std::vector<std::byte> retained;
        if (!installedTerrain) {
            auto startupPath = terrain;
            startupPath += ".startup";
            retained = readFrozenNavigationBytes(startupPath.string());
        }
        initializeStartup(input, installation, retained, unsigned(count), sections, observeTerrain,
                          installedLookup, crop);
    } else {
        input.regions.resize(unsigned(count));
        for (auto& region : input.regions) {
            unsigned degree = 0;
            in >> region.position >> degree;
            require(bool(in) && withinMap(region.position) && degree <= region.connections.size(),
                    "Invalid Greenhenge navigation region");
            for (unsigned edge = 0; edge < degree; ++edge) {
                auto& connection = region.connections[edge];
                in >> connection.cost >> connection.destination;
                require(bool(in) && connection.cost > 0 && connection.cost <= 0xffff &&
                        connection.destination >= 0 &&
                        connection.destination < count, "Invalid Greenhenge navigation connection");
                for (auto& limit : connection.clearance) {
                    int value = 0;
                    in >> value;
                    require(bool(in) && value >= -128 && value <= 127, "Invalid Greenhenge navigation clearance");
                    limit = std::int8_t(value);
                }
            }
        }
    }
    in >> std::ws;
    require(in.eof(), "Unexpected trailing Greenhenge planner input");
    if (!installedLookup) {
        auto lookupPath = terrain;
        lookupPath += ".regional";
        require(std::filesystem::exists(lookupPath),
                "Missing Greenhenge lookup terrain. Run prepare-greenhenge-viewer.py");
        input.lookup = bindFrozenRegionalLookup(readFrozenNavigationBytes(lookupPath.string()),
                                                greenhengeDimensions, greenhengeBoundary, movement);
    }
    return input;
}

GreenhengeRegionalPlan installGreenhengeOrder(const GreenhengePlannerInput& input,
                           model::CampaignInteractionTask& task,
                           model::CampaignInteractionBook& book,
                           const model::CampaignTaskSource& source,
                           const model::CampaignInteractionActor& observed,
                           const model::CampaignInteractionExecutionServices& execution,
                           int tick) {
    using Id = model::CampaignTaskId;
    GreenhengeRegionalPlan plan;
    const auto observe = [&](GreenhengeLookupKind kind, model::Cell from, model::Cell to, bool result) {
        plan.probes.push_back({kind, from, to, result});
        return result;
    };
    const model::RegionalServices lookup{
        [&](auto p) { return observe(GreenhengeLookupKind::legality, p, p, input.lookup.legal(p)); },
        [&](auto a, auto b) { return observe(GreenhengeLookupKind::line, a, b, input.lookup.line(a, b)); },
        [&](auto a, auto b) { return observe(GreenhengeLookupKind::boundedRoute, a, b, input.lookup.boundedRoute(a, b)); },
        input.lookup.danger};
    const auto regionAt = [&](model::Cell point) {
        const int region = model::lookupNavigationRegion(input.regions, point, input.query,
            greenhengeDimensions, greenhengeBoundary, 0, 0, lookup);
        plan.endpoints.push_back({point, region});
        return region;
    };
    auto actor = observed;
    actor.region = regionAt(actor.position);
    require(actor.region >= 0, "Greenhenge could not resolve Regus's navigation region");
    const auto actorAt = [&](Id id) {
        require(id == source.id, "Greenhenge planner selected an unknown actor");
        return actor;
    };
    const model::CampaignInteractionPreparationServices prepare{
        false, execution.members, actorAt, [](Id id) { return id; }};
    model::CampaignInteractionCandidateServices candidates;
    candidates.dimensions = execution.dimensions;
    candidates.members = [&](Id id, Id cursor) {
        require(id == cursor, "Greenhenge planner changed the source cursor");
        return execution.members(id);
    };
    candidates.actor = actorAt;
    candidates.matches = [&](Id, Id id) { return id == source.id; };
    candidates.pointTarget = [&](model::CampaignInteractionGoal goal, Id) -> std::optional<model::Cell> {
        return goal == model::CampaignInteractionGoal::coordinate
                   ? std::optional<model::Cell>(input.goal) : std::nullopt;
    };
    candidates.passable = [&](Id, model::Cell point) { return lookup.legal(point); };
    candidates.regionAt = [&](Id, model::Cell point) { return regionAt(point); };
    auto regions = input.regions;
    candidates.search = [&](Id id, int start, int target, int budget, bool reset,
                            model::RegionalSearchState& state) {
        require(id == source.id && start == actor.region,
                "Greenhenge planner changed the actor's navigation region");
        // Match the headless split probe. Both slices belong to the same
        // installation visit and the World is still at its spawn pose.
        if (reset)
            budget = std::min(budget, 2);
        std::array<int, 50> path{};
        const bool reached = model::searchNavigationRegions(
            regions, start, target, input.query, greenhengeDimensions, path, budget, reset, state, lookup);
        const auto last = std::find(path.begin(), path.end(), -1);
        require(last != path.begin() && path[0] == start && (!reached || last[-1] == target),
                "Greenhenge regional search returned an invalid path");
        const auto node = std::find_if(state.records.begin(), state.records.end(),
                                      [&](const auto& row) { return row.node == last[-1]; });
        require(node != state.records.end(), "Greenhenge regional search returned no path cost");
        const auto pathCost = reconstruction::neighbor_movement(node->movement).accumulated_cost;
        std::vector<int> chain(path.begin(), last);
        if (reached) {
            plan.cost = pathCost;
            plan.path = chain;
        }
        return model::CampaignCandidatePath{reached, budget, pathCost, 0, std::move(chain)};
    };

    model::CampaignInteractionScan scan;
    model::CampaignGeneralQueue queue;
    queue.evaluators = {model::CampaignGeneralSlot{5, 5}};
    model::CampaignGeneralServices general;
    general.members = [&](Id id, unsigned) { return execution.members(id); };
    general.actor = [&](Id id) { return model::CampaignGeneralActor{3, actorAt(id).kind, false}; };
    general.commander = [](unsigned) -> std::optional<Id> { return {}; };
    general.prepare = [&](model::CampaignGeneralSlot, Id, unsigned, int, bool) {
        model::prepareCampaignInteractionTask(task, source, prepare);
    };
    general.next = [&](model::CampaignGeneralSlot, int, int& budget) {
        return model::nextCampaignInteractionCandidate(task, scan, budget, book, candidates);
    };
    general.save = [&](model::CampaignGeneralSlot) { model::saveCampaignInteractionWinner(task); };
    general.discard = [](model::CampaignGeneralSlot) {};
    general.swapSnapshot = [] {};
    general.installation.lifetime = [&](Id) {
        return model::installCampaignInteractionLifetime(task, book, execution);
    };
    general.installation.sourceOwner = [](Id, unsigned) { return 3; };
    general.installation.outcomes = [](unsigned) -> std::optional<std::pair<int, int>> { return {}; };
    general.installation.factory = [](model::CampaignGeneralSlot slot) { return std::optional{slot}; };

    int budget = 1;
    require(model::advanceCampaignGeneralQueue(queue, source, tick, budget, general) ==
                model::CampaignGeneralResult::yielded, "Greenhenge regional search did not yield");
    budget = 149;
    require(model::advanceCampaignGeneralQueue(queue, source, tick, budget, general) ==
                model::CampaignGeneralResult::installed && task.winner && plan.cost >= 0 &&
                queue.storage.tasks.size() == 1 && queue.storage.tasks.begin()->second.slot.kind == 5,
            "Greenhenge kind 5 order did not install");
    return plan;
}

} // namespace mnm::sandbox
