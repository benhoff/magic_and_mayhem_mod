cmake_minimum_required(VERSION 3.16)
project(mnm_original_creature_ai LANGUAGES CXX)
add_library(mnm-original-creature-ai STATIC
    ../combat/autonomy.cpp ../combat/ai.cpp ../combat/control.cpp
    ../combat/melee.cpp
    owner_campaign_tasks.cpp owner_campaign_candidates.cpp owner_campaign_summon.cpp
    owner_campaign_interaction.cpp owner_campaign_general_queue.cpp
    owner_campaign_wizard.cpp owner_campaign_status.cpp owner_campaign_ally_effect.cpp
    owner_campaign_enchant.cpp
    owner_campaign_movement_spells.cpp
    owner_campaign_mana.cpp
    owner_campaign_area.cpp
    owner_campaign_elevation.cpp
    owner_campaign_control_spells.cpp
    owner_campaign_terrain_spells.cpp
    owner_campaign_fire_spells.cpp
    owner_campaign_ground_effects.cpp
    owner_campaign_entangling.cpp
    owner_campaign_actor_utility.cpp
    owner_campaign_scout_raise.cpp
    owner_campaign_teleport.cpp
    owner_campaign_lightning.cpp
    owner_campaign_group_haste.cpp
    owner_campaign_script_cast.cpp
    owner_campaign_kind11.cpp
    owner_campaign_bombardment.cpp
    owner_campaign_summon_effects.cpp owner_campaign_bolts.cpp owner_campaign_area_damage.cpp
    wizard_target_task.cpp wizard_projectile_task.cpp
    owner_kind6_planning.cpp owner_planner.cpp owner_group_features.cpp
    owner_task6_feature_inputs.cpp wizard_spell_control.cpp ownership_helpers.cpp
    owner_planner_features.cpp owner_memory_groups.cpp owner_task_lifecycle.cpp
    owner_task_probe.cpp regional_danger.cpp brain_inference.cpp
    regional_navigation.cpp ../pathfinding/route_search.cpp ../pathfinding/route_neighbors.cpp)
target_compile_features(mnm-original-creature-ai PUBLIC cxx_std_17)
target_include_directories(mnm-original-creature-ai PUBLIC ../combat)
target_compile_options(mnm-original-creature-ai PRIVATE -Wall -Wextra -Werror -pedantic)

enable_testing()
add_executable(owner-campaign-tasks-test ../../tests/owner-campaign-tasks-test.cpp)
target_link_libraries(owner-campaign-tasks-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-tasks-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-tasks COMMAND owner-campaign-tasks-test)

add_executable(owner-campaign-candidates-test ../../tests/owner-campaign-candidates-test.cpp)
target_link_libraries(owner-campaign-candidates-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-candidates-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-candidates COMMAND owner-campaign-candidates-test)

add_executable(owner-campaign-defence-test ../../tests/owner-campaign-defence-test.cpp)
target_link_libraries(owner-campaign-defence-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-defence-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-defence COMMAND owner-campaign-defence-test)

add_executable(owner-campaign-interaction-test ../../tests/owner-campaign-interaction-test.cpp)
target_link_libraries(owner-campaign-interaction-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-interaction-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-interaction COMMAND owner-campaign-interaction-test)

add_executable(owner-campaign-wizard-test ../../tests/owner-campaign-wizard-test.cpp)
target_link_libraries(owner-campaign-wizard-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-wizard-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-wizard COMMAND owner-campaign-wizard-test)

add_executable(owner-campaign-status-test ../../tests/owner-campaign-status-test.cpp)
target_link_libraries(owner-campaign-status-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-status-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-status COMMAND owner-campaign-status-test)

add_executable(owner-campaign-effects-test ../../tests/owner-campaign-effects-test.cpp)
target_link_libraries(owner-campaign-effects-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-effects-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-effects COMMAND owner-campaign-effects-test)

add_executable(owner-campaign-enchant-test ../../tests/owner-campaign-enchant-test.cpp)
target_link_libraries(owner-campaign-enchant-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-enchant-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-enchant COMMAND owner-campaign-enchant-test)

add_executable(owner-campaign-movement-test ../../tests/owner-campaign-movement-test.cpp)
target_link_libraries(owner-campaign-movement-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-movement-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-movement COMMAND owner-campaign-movement-test)

add_executable(owner-campaign-mana-test ../../tests/owner-campaign-mana-test.cpp)
target_link_libraries(owner-campaign-mana-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-mana-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-mana COMMAND owner-campaign-mana-test)

add_executable(owner-campaign-area-test ../../tests/owner-campaign-area-test.cpp)
target_link_libraries(owner-campaign-area-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-area-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-area COMMAND owner-campaign-area-test)

add_executable(owner-campaign-elevation-test ../../tests/owner-campaign-elevation-test.cpp)
target_link_libraries(owner-campaign-elevation-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-elevation-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-elevation COMMAND owner-campaign-elevation-test)

add_executable(owner-campaign-control-spells-test ../../tests/owner-campaign-control-spells-test.cpp)
target_link_libraries(owner-campaign-control-spells-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-control-spells-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-control-spells COMMAND owner-campaign-control-spells-test)

add_executable(owner-campaign-terrain-spells-test ../../tests/owner-campaign-terrain-spells-test.cpp)
target_link_libraries(owner-campaign-terrain-spells-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-terrain-spells-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-terrain-spells COMMAND owner-campaign-terrain-spells-test)

add_executable(owner-campaign-bombardment-test ../../tests/owner-campaign-bombardment-test.cpp)
target_link_libraries(owner-campaign-bombardment-test PRIVATE mnm-original-creature-ai)
add_test(NAME owner-campaign-bombardment COMMAND owner-campaign-bombardment-test)

add_executable(owner-campaign-summon-effects-test ../../tests/owner-campaign-summon-effects-test.cpp)
target_link_libraries(owner-campaign-summon-effects-test PRIVATE mnm-original-creature-ai)
add_test(NAME owner-campaign-summon-effects COMMAND owner-campaign-summon-effects-test)
add_executable(owner-campaign-totem-lorelei-test ../../tests/owner-campaign-totem-lorelei-test.cpp)
target_link_libraries(owner-campaign-totem-lorelei-test PRIVATE mnm-original-creature-ai)
add_test(NAME owner-campaign-totem-lorelei COMMAND owner-campaign-totem-lorelei-test)
add_executable(owner-campaign-bolts-test ../../tests/owner-campaign-bolts-test.cpp)
target_link_libraries(owner-campaign-bolts-test PRIVATE mnm-original-creature-ai)
add_test(NAME owner-campaign-bolts COMMAND owner-campaign-bolts-test)
add_executable(owner-campaign-area-damage-test ../../tests/owner-campaign-area-damage-test.cpp)
target_link_libraries(owner-campaign-area-damage-test PRIVATE mnm-original-creature-ai)
add_test(NAME owner-campaign-area-damage COMMAND owner-campaign-area-damage-test)

add_executable(owner-campaign-fire-spells-test ../../tests/owner-campaign-fire-spells-test.cpp)
target_link_libraries(owner-campaign-fire-spells-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-fire-spells-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-fire-spells COMMAND owner-campaign-fire-spells-test)

add_executable(owner-campaign-ground-effects-test ../../tests/owner-campaign-ground-effects-test.cpp)
target_link_libraries(owner-campaign-ground-effects-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-ground-effects-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-ground-effects COMMAND owner-campaign-ground-effects-test)

add_executable(owner-campaign-entangling-test ../../tests/owner-campaign-entangling-test.cpp)
target_link_libraries(owner-campaign-entangling-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-entangling-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-entangling COMMAND owner-campaign-entangling-test)

add_executable(owner-campaign-actor-utility-test ../../tests/owner-campaign-actor-utility-test.cpp)
target_link_libraries(owner-campaign-actor-utility-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-actor-utility-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-actor-utility COMMAND owner-campaign-actor-utility-test)

add_executable(owner-campaign-scout-raise-test ../../tests/owner-campaign-scout-raise-test.cpp)
target_link_libraries(owner-campaign-scout-raise-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-scout-raise-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-scout-raise COMMAND owner-campaign-scout-raise-test)

add_executable(owner-campaign-final-test ../../tests/owner-campaign-final-test.cpp)
target_link_libraries(owner-campaign-final-test PRIVATE mnm-original-creature-ai)
target_compile_options(owner-campaign-final-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME owner-campaign-final COMMAND owner-campaign-final-test)

add_executable(creature-ai-edge-coverage-test ../../tests/creature-ai-edge-coverage-test.cpp
    regional_graph.cpp regional_maintenance.cpp
    owner_brain_driver.cpp owner_group_task.cpp
    source_decision.cpp source_lifecycle.cpp source_graph.cpp source_pending.cpp source_owned.cpp source_controller.cpp
    ../pathfinding/route_line.cpp)
target_link_libraries(creature-ai-edge-coverage-test PRIVATE mnm-original-creature-ai)
target_include_directories(creature-ai-edge-coverage-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(creature-ai-edge-coverage-test PRIVATE -Wall -Wextra -Werror -pedantic -UNDEBUG)
add_test(NAME creature-ai-edge-coverage COMMAND creature-ai-edge-coverage-test)
