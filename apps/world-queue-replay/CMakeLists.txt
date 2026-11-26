cmake_minimum_required(VERSION 3.16)
project(mnm_world_queue_replay LANGUAGES CXX)

add_executable(world-queue-replay main.cpp)
target_compile_features(world-queue-replay PRIVATE cxx_std_20)
target_compile_options(world-queue-replay PRIVATE -Wall -Wextra -Werror)

option(MNM_QUEUE_PIXEL_REPLAY "Build a CPU and GPU source replay comparison" OFF)
if(MNM_QUEUE_PIXEL_REPLAY)
    add_subdirectory(../../compat/legacy/world-rolling world-rolling EXCLUDE_FROM_ALL)
    add_executable(world-queue-pixels pixels.cpp)
    target_link_libraries(world-queue-pixels PRIVATE mnm-world-rolling)
    target_compile_options(world-queue-pixels PRIVATE -Wall -Wextra -Werror)
endif()
