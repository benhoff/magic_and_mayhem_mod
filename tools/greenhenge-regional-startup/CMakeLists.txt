cmake_minimum_required(VERSION 3.16)
project(mnm_greenhenge_regional_startup LANGUAGES CXX)
add_subdirectory(../../apps/command-session command-session EXCLUDE_FROM_ALL)
add_subdirectory(../../assets assets EXCLUDE_FROM_ALL)
add_executable(greenhenge-regional-startup main.cpp
    ../../reconstruction/creature-ai/regional_startup_graph.cpp)
target_link_libraries(greenhenge-regional-startup PRIVATE mnm-native-command-session
    mnm-map-loader mnm-mps-loader)
target_compile_options(greenhenge-regional-startup PRIVATE -Wall -Wextra -Werror -pedantic)
