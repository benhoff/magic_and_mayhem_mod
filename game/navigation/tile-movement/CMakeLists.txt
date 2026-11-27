cmake_minimum_required(VERSION 3.16)
project(mnm_tile_movement LANGUAGES CXX)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
add_subdirectory(../.. world)
add_subdirectory(../tile-search tile-search)
find_package(Threads REQUIRED)
add_library(mnm-tile-movement STATIC tile_movement.cpp)
target_link_libraries(mnm-tile-movement PUBLIC mnm-world PRIVATE mnm-tile-search Threads::Threads)
target_compile_options(mnm-tile-movement PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(mnm-native-tile-sandbox ../../../apps/world-sandbox/tile_movement_main.cpp)
target_link_libraries(mnm-native-tile-sandbox PRIVATE mnm-tile-movement mnm-frozen-navigation)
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
endif()
