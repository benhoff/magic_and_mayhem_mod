#include "terrain_preparation.hpp"

#include <limits>
#include <stdexcept>

namespace mnm::scene {
namespace {
template<class T, class E>
T requireDecoded(std::variant<T, E> result, const std::string& path) {
    if (const auto* error = std::get_if<E>(&result))
        throw std::invalid_argument(path + ": " + error->detail);
    return std::get<T>(std::move(result));
}
}

TerrainPreparation::TerrainPreparation(TerrainSource identity,
                                       const assets::Bytes& map,
                                       const assets::Bytes& terrain) {
    if (identity.mapPath.empty() || identity.catalogPath.empty())
        throw std::invalid_argument("Terrain preparation requires MAP and TTD identities");
    source_ = requireDecoded(assets::decodeMap(map), identity.mapPath);
    auto catalog = std::make_shared<const assets::TerrainCatalog>(
        requireDecoded(assets::decodeTerrainCatalog(terrain), identity.catalogPath));
    auto projection = projectMapNavigation(source_, *catalog, identity.crop);
    current_ = std::make_shared<const PreparedTerrain>(
        PreparedTerrain{std::move(identity), 0, std::move(catalog), std::move(projection)});
}

std::shared_ptr<const PreparedTerrain> TerrainPreparation::current() const {
    const std::lock_guard lock(mutex_);
    return current_;
}

std::shared_ptr<const PreparedTerrain> TerrainPreparation::commit(
    const std::shared_ptr<const PreparedTerrain>& expected,
    const std::vector<TerrainEdit>& edits) {
    const std::lock_guard lock(mutex_);
    if (expected != current_)
        throw std::invalid_argument("Terrain edit targets a different map or revision");
    if (edits.empty())
        return current_;
    if (current_->revision == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Terrain revision exhausted");

    auto nextSource = source_;
    for (const auto& edit : edits) {
        if (edit.definition >= current_->catalog->records.size())
            throw std::invalid_argument("Terrain edit refers to a missing TTD definition");
        const auto& cell = nextSource.cell(edit.x, edit.y, edit.z);
        const auto index = &cell - nextSource.cells.data();
        auto& changed = nextSource.cells[index];
        changed.definition = edit.definition;
        changed.flags8 = edit.flags8;
        changed.flags10 = edit.flags10;
    }
    auto projection = projectMapNavigation(nextSource, *current_->catalog, current_->source.crop);
    auto next = std::make_shared<const PreparedTerrain>(PreparedTerrain{
        current_->source, current_->revision + 1, current_->catalog, std::move(projection)});
    source_ = std::move(nextSource);
    current_ = std::move(next);
    return current_;
}
}
