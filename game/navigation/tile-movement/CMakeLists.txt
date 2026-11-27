cmake_minimum_required(VERSION 3.16)
project(mnm_tile_movement LANGUAGES CXX)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
if(NOT TARGET mnm-world)
    add_subdirectory(../.. world)
endif()
add_subdirectory(../tile-search tile-search)
find_package(Threads REQUIRED)
add_library(mnm-tile-movement STATIC tile_movement.cpp)
target_link_libraries(mnm-tile-movement PUBLIC mnm-world PRIVATE mnm-tile-search Threads::Threads)
target_compile_options(mnm-tile-movement PRIVATE -Wall -Wextra -Werror -pedantic)

add_library(mnm-frozen-regional-routing STATIC
    ../../../apps/world-sandbox/frozen_regional_routing.cpp
    ../../../reconstruction/creature-ai/regional_graph.cpp
    ../../../reconstruction/creature-ai/regional_navigation.cpp
    ../../../reconstruction/creature-ai/regional_maintenance.cpp
    ../../../reconstruction/pathfinding/route_line.cpp)
target_include_directories(mnm-frozen-regional-routing PUBLIC ../../../apps/world-sandbox
    PRIVATE ../../../reconstruction/creature-ai)
target_link_libraries(mnm-frozen-regional-routing PUBLIC mnm-tile-movement PRIVATE mnm_pathfinding mnm-frozen-navigation)
target_compile_options(mnm-frozen-regional-routing PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(mnm-native-tile-sandbox ../../../apps/world-sandbox/tile_movement_main.cpp)
target_link_libraries(mnm-native-tile-sandbox PRIVATE mnm-frozen-regional-routing mnm-frozen-navigation)
target_compile_options(mnm-native-tile-sandbox PRIVATE -Wall -Wextra -Werror -pedantic)

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(native-tile-movement-test ../../../tests/native-tile-movement-test.cpp)
    target_link_libraries(native-tile-movement-test PRIVATE mnm-tile-movement)
    target_compile_options(native-tile-movement-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME native-tile-movement COMMAND native-tile-movement-test)
    add_test(NAME native-tile-movement-process COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/../../../tests/test-native-tile-movement.py"
             "$<TARGET_FILE:mnm-native-tile-sandbox>")
    add_executable(native-regional-routing-test ../../../tests/native-regional-routing-test.cpp)
    target_link_libraries(native-regional-routing-test PRIVATE mnm-frozen-regional-routing)
    target_compile_options(native-regional-routing-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME native-regional-routing COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/../../../tests/test-native-regional-routing.py"
             "$<TARGET_FILE:mnm-native-tile-sandbox>" "$<TARGET_FILE:native-regional-routing-test>")
endif()
