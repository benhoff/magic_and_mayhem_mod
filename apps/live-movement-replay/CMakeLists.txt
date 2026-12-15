cmake_minimum_required(VERSION 3.16)
project(mnm_live_movement_replay LANGUAGES CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)

add_subdirectory(../../game/navigation/tile-search tile-search)
add_subdirectory(../../reconstruction/pathfinding pathfinding)

add_executable(mnm-live-movement-replay main.cpp)
target_link_libraries(mnm-live-movement-replay PRIVATE mnm-tile-search mnm_pathfinding)
target_compile_options(mnm-live-movement-replay PRIVATE -Wall -Wextra -Werror -pedantic)

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME live-movement-replay COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test-live-movement-replay.py"
        "$<TARGET_FILE:mnm-live-movement-replay>")
endif()

add_executable(mnm-ordinary-route-worker ordinary_worker.cpp route_terrain_cache.cpp)
target_link_libraries(mnm-ordinary-route-worker PRIVATE mnm_pathfinding)
target_include_directories(mnm-ordinary-route-worker PRIVATE ../../protocols/include)
target_compile_options(mnm-ordinary-route-worker PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(mnm-pathfinding-worker pathfinding_worker.cpp)
target_link_libraries(mnm-pathfinding-worker PRIVATE mnm_pathfinding)
target_include_directories(mnm-pathfinding-worker PRIVATE ../../protocols/include)
target_compile_options(mnm-pathfinding-worker PRIVATE -O3 -Wall -Wextra -Werror -pedantic)
