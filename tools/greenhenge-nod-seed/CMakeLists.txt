cmake_minimum_required(VERSION 3.16)
project(mnm_greenhenge_nod_seed LANGUAGES CXX)

add_subdirectory(../../assets assets EXCLUDE_FROM_ALL)
add_executable(greenhenge-nod-seed main.cpp
    ../../reconstruction/creature-ai/regional_seed_graph.cpp)
target_link_libraries(greenhenge-nod-seed PRIVATE mnm-nod-loader mnm-map-loader)
target_compile_features(greenhenge-nod-seed PRIVATE cxx_std_17)
target_compile_options(greenhenge-nod-seed PRIVATE -Wall -Wextra -Werror -pedantic)
