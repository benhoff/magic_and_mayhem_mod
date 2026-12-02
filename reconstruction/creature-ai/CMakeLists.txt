cmake_minimum_required(VERSION 3.16)
project(mnm_original_creature_ai LANGUAGES CXX)
add_library(mnm-original-creature-ai STATIC
    ../combat/autonomy.cpp ../combat/ai.cpp ../combat/control.cpp
    owner_campaign_tasks.cpp)
target_compile_features(mnm-original-creature-ai PUBLIC cxx_std_17)
target_include_directories(mnm-original-creature-ai PUBLIC ../combat)
target_compile_options(mnm-original-creature-ai PRIVATE -Wall -Wextra -Werror -pedantic)

enable_testing()
add_executable(owner-campaign-tasks-test ../../tests/owner-campaign-tasks-test.cpp
    owner_planner.cpp ../combat/melee.cpp)
target_link_libraries(owner-campaign-tasks-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-tasks-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-tasks COMMAND owner-campaign-tasks-test)
