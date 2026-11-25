#pragma once
#include "../../game/combat-positioning/positions.hpp"
#include "../../reconstruction/pathfinding/route_cell_validity.hpp"
#include <array>
#include <string>
namespace mnm::legacy::combat_geometry {
using Word=std::uint32_t;
using Actor=std::array<Word,64>;
struct Snapshot {
    std::array<Word,32> header{};
    std::vector<std::int32_t> rows,layers;
    std::vector<reconstruction::OccupancyCell> cells;
    std::vector<reconstruction::TerrainValidityRecord> terrain;
    std::vector<Actor> actors;
};
std::vector<Snapshot> decode(const std::vector<std::byte>&);
// Single-snapshot diagnostics. Caller must bind to the complete combat trace and
// establish stationary target continuity. No prior plan or real lifetime/order
// identity is fabricated; all IDs below are local to this evaluation.
std::string evaluate(const Snapshot&,Word target,unsigned searchBudget=4096);
}
