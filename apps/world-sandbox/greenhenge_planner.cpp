#include "greenhenge_planner.hpp"

#include "../../reconstruction/creature-ai/owner_campaign_general_queue.hpp"

#include <algorithm>
#include <fstream>
#include <locale>
#include <stdexcept>

namespace mnm::sandbox {
namespace {
namespace model = reconstruction::combat;
constexpr model::Extent greenhengeDimensions{80, 80, 23};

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
} // namespace

std::filesystem::path greenhengePlannerPath(const std::filesystem::path& terrain) {
    auto path = terrain;
    path += ".planner";
    return path;
}

GreenhengePlannerInput readGreenhengePlanner(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::ate);
    require(bool(in), "Missing Greenhenge planner input. Run prepare-greenhenge-viewer.py");
    require(in.tellg() > 0 && in.tellg() <= 8 * 1024 * 1024, "Invalid Greenhenge planner input size");
    in.seekg(0);
    in.imbue(std::locale::classic());
    GreenhengePlannerInput input;
    auto& movement = input.query.movement;
    std::string version;
    int count = 0;
    in >> version >> count >> input.start >> input.target >> input.goal >> input.speed >> input.score
       >> movement.type_0c >> movement.type_08 >> movement.object_104 >> movement.type_44
       >> input.triggerLow >> input.triggerHigh;
    require(bool(in) && version == "MNMREGUS2" && count > 1 && count <= 4096 &&
            input.start >= 0 && input.start < count && input.target >= 0 && input.target < count &&
            input.start != input.target && withinMap(input.goal) && input.score == 1 &&
            input.speed == 742 && movement.type_0c == 3 && movement.type_08 == 2 &&
            movement.object_104 == 0 && movement.type_44 == 1 &&
            input.triggerLow == model::Cell{26, 28, 5} && input.triggerHigh == model::Cell{31, 35, 7},
            "Invalid Greenhenge planner header");
    input.query.creature = false;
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
    in >> std::ws;
    require(in.eof(), "Unexpected trailing Greenhenge planner input");
    return input;
}

int installGreenhengeOrder(const GreenhengePlannerInput& input,
                           model::CampaignInteractionTask& task,
                           model::CampaignInteractionBook& book,
                           const model::CampaignTaskSource& source,
                           const model::CampaignInteractionActor& actor,
                           const model::CampaignInteractionExecutionServices& execution,
                           int tick) {
    using Id = model::CampaignTaskId;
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
    candidates.passable = [&](Id, model::Cell point) { return point == input.goal; };
    candidates.regionAt = [&](Id, model::Cell point) { return point == input.goal ? input.target : -1; };
    int cost = -1;
    auto regions = input.regions;
    candidates.search = [&](Id id, int start, int target, int budget, bool reset,
                            model::RegionalSearchState& state) {
        require(id == source.id && start == input.start && target == input.target,
                "Greenhenge planner changed a retained regional endpoint");
        // Match the headless split probe. Both slices belong to the same
        // installation visit and the World is still at its spawn pose.
        if (reset)
            budget = std::min(budget, 2);
        std::array<int, 50> path{};
        const bool reached = model::searchNavigationRegions(
            regions, start, target, input.query, execution.dimensions, path, budget, reset, state, {});
        const auto last = std::find(path.begin(), path.end(), -1);
        require(last != path.begin() && path[0] == start && (!reached || last[-1] == target),
                "Greenhenge regional search returned an invalid path");
        const auto node = std::find_if(state.records.begin(), state.records.end(),
                                      [&](const auto& row) { return row.node == last[-1]; });
        require(node != state.records.end(), "Greenhenge regional search returned no path cost");
        const auto pathCost = reconstruction::neighbor_movement(node->movement).accumulated_cost;
        if (reached)
            cost = pathCost;
        return model::CampaignCandidatePath{reached, budget, pathCost, 0,
                                            std::vector<int>(path.begin(), last)};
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
                model::CampaignGeneralResult::installed && task.winner && cost >= 0 &&
                queue.storage.tasks.size() == 1 && queue.storage.tasks.begin()->second.slot.kind == 5,
            "Greenhenge kind 5 order did not install");
    return cost;
}

} // namespace mnm::sandbox
