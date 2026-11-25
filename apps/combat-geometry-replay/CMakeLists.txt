cmake_minimum_required(VERSION 3.16)
project(mnm_combat_geometry_replay LANGUAGES CXX)
add_library(mnm-combat-geometry STATIC ../../compat/legacy/combat_geometry.cpp
    ../../game/combat-positioning/positions.cpp ../../reconstruction/combat/control.cpp
    ../../reconstruction/pathfinding/route_search.cpp ../../reconstruction/pathfinding/route_request.cpp ../../reconstruction/pathfinding/route_neighbors.cpp
    ../../reconstruction/pathfinding/route_creature_acceptance.cpp ../../reconstruction/pathfinding/route_movement.cpp
    ../../reconstruction/pathfinding/route_cell.cpp ../../reconstruction/pathfinding/route_occupancy.cpp
    ../../reconstruction/pathfinding/route_validity.cpp ../../reconstruction/pathfinding/route_cell_validity.cpp
    ../../reconstruction/pathfinding/route_record_query.cpp ../../reconstruction/pathfinding/route_cell_support.cpp
    ../../reconstruction/pathfinding/route_boundary.cpp ../../reconstruction/pathfinding/route_clearance.cpp
    ../../reconstruction/pathfinding/route_line.cpp)
target_compile_features(mnm-combat-geometry PUBLIC cxx_std_17)
target_compile_options(mnm-combat-geometry PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(combat-geometry-replay main.cpp)
target_link_libraries(combat-geometry-replay PRIVATE mnm-combat-geometry)
target_compile_options(combat-geometry-replay PRIVATE -Wall -Wextra -Werror -pedantic)
