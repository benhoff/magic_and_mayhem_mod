cmake_minimum_required(VERSION 3.16)
project(mnm_installed_native_encounter LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_subdirectory(../command-session command-session)
add_subdirectory(../../reconstruction/rendering/effect-creature wizard-effects)
# Decode-only entry points have no filesystem/Qt dependency. The unused
# AssetFile wrappers are discarded; no substitute AssetFile implementation.
add_library(mnm-encounter-input-decoders STATIC
  ../../assets/config_loader.cpp ../../assets/packed_container.cpp ../../assets/dat.cpp
  ../../assets/wizard.cpp ../../assets/sp1_balance.cpp ../../assets/effect_animation_catalog.cpp
  ../../assets/creature_movement.cpp ../../assets/map.cpp ../../assets/mps.cpp
  ../../assets/evt.cpp ../../assets/nod.cpp ../../assets/region_recipe.cpp ../../assets/scenario_script.cpp
  ../../assets/encrypted_cfg_catalog.cpp ../../assets/ui_config_catalog.cpp
  ../../assets/terrain_catalog.cpp ../world-scene/map_navigation.cpp
  ../../reconstruction/rendering/terrain_map.cpp
  ../../reconstruction/rendering/terrain_sections.cpp
  ../../reconstruction/rendering/terrain_region.cpp
  ../../reconstruction/rendering/terrain_selection.cpp
  ../../reconstruction/rendering/terrain_constraints.cpp
  ../../reconstruction/rendering/terrain_specific.cpp
  ../../reconstruction/rendering/terrain_solver.cpp
  ../../reconstruction/rendering/terrain_generation.cpp
  ../../reconstruction/rendering/terrain_catalog.cpp
  ../../reconstruction/rendering/terrain_generated.cpp
  ../../reconstruction/rendering/terrain_entity_updates.cpp
  ../../reconstruction/rendering/terrain_power_points.cpp)
target_compile_features(mnm-encounter-input-decoders PUBLIC cxx_std_17)
target_compile_options(mnm-encounter-input-decoders PRIVATE -ffunction-sections -fdata-sections)
target_include_directories(mnm-encounter-input-decoders PRIVATE ../../assets ../../reconstruction/rendering ../../reconstruction/pathfinding ../../reconstruction/motion)
target_link_libraries(mnm-encounter-input-decoders PUBLIC mnm-native-command-session)
add_library(mnm-native-encounter STATIC profile.cpp species.cpp realm_map.cpp realm_battle.cpp realm_battle_decode.cpp realm_battle_mps_terrain.cpp realm_battle_arena_setup.cpp region_stitch.cpp combat.cpp combat_aux.cpp combat_veterancy.cpp combat_services_helpers.cpp combat_movement_status.cpp combat_damage.cpp combat_ranged.cpp combat_projectiles.cpp combat_world_artifacts.cpp combat_artifact_effects.cpp combat_world_systems.cpp commander.cpp navigation.cpp wizards.cpp wizards_summons.cpp wizards_casting.cpp wizards_ai.cpp wizards_ai_execute.cpp wizards_projectiles.cpp wizards_projectile_los.cpp wizard_profile.cpp spell_catalog.cpp spell_catalog_config.cpp spell_catalog_blast_collapse.cpp spell_catalog_advance.cpp spell_catalog_fire_advance.cpp spell_catalog_zone_advance.cpp spell_catalog_effects.cpp spell_catalog_zone_pulses.cpp spell_catalog_totems.cpp spell_catalog_terrain_lightning.cpp spell_catalog_placement.cpp spell_catalog_summon_teleport.cpp spell_catalog_delivery.cpp spell_catalog_delivery_tick.cpp strategic_ai.cpp strategic_ai_geometry.cpp strategic_ai_orders.cpp strategic_ai_candidates.cpp strategic_ai_wizard_tactics.cpp strategic_ai_wizard_support.cpp strategic_ai_wizard_summons.cpp strategic_ai_wizard_offense.cpp pe32_dual_owner_brain.cpp pe32_dual_owner_brain1.cpp pe32_dual_owner_brain_codec.cpp campaign_mission.cpp
  ../../reconstruction/creature-ai/owner_campaign_kind11.cpp
  ../../reconstruction/creature-ai/owner_campaign_mana.cpp
  ../../reconstruction/creature-ai/owner_campaign_wizard.cpp
  ../../reconstruction/creature-ai/owner_campaign_status.cpp campaign_mission_init.cpp campaign_mission_doors.cpp campaign_mission_deployments.cpp campaign_mission_actions.cpp campaign_mission_dialogue_portals.cpp campaign_mission_traps.cpp campaign_mission_checkpoint.cpp campaign_mission_loader.cpp
  ../../reconstruction/combat/health.cpp ../../reconstruction/casting/admission.cpp
  ../../reconstruction/creature-ai/owner_campaign_summon.cpp
  ../../reconstruction/creature-ai/owner_conversion.cpp
  ../../reconstruction/creature-ai/regional_seed_graph.cpp
  ../../reconstruction/casting/cure_effect.cpp ../../reconstruction/casting/projectile.cpp
  ../../reconstruction/rendering/effect_motion_initializer.cpp
  ../../reconstruction/rendering/effect_trajectory_initializer.cpp
  ../../reconstruction/rendering/effect_animation_selection.cpp)
target_compile_features(mnm-native-encounter PUBLIC cxx_std_17)
target_compile_options(mnm-native-encounter PRIVATE -Wall -Wextra -Werror -pedantic)
target_link_options(mnm-native-encounter INTERFACE -Wl,--gc-sections)
target_link_libraries(mnm-native-encounter PUBLIC mnm-encounter-input-decoders mnm-effect-creature mnm-ai-decision-profile mnm-doors-gates mnm-pe32-doors-traps-ai mnm-pe32-spell-handlers mnm-pe32-los-projectile mnm-pe32-iso-drowning-speech mnm-pe32-creature-status-fsm)
add_executable(native-encounter main.cpp)
target_link_libraries(native-encounter PRIVATE mnm-native-encounter)
target_compile_options(native-encounter PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-encounter-test ../../tests/native-encounter-test.cpp)
target_link_libraries(native-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(native-encounter-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-species-skirmish-test ../../tests/native-species-skirmish-test.cpp)
target_link_libraries(native-species-skirmish-test PRIVATE mnm-native-encounter)
target_compile_options(native-species-skirmish-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-full-map-test ../../tests/native-full-map-test.cpp)
target_link_libraries(native-full-map-test PRIVATE mnm-native-encounter)
target_compile_options(native-full-map-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-realm-battle-test ../../tests/native-realm-battle-test.cpp)
target_link_libraries(native-realm-battle-test PRIVATE mnm-native-encounter)
target_compile_options(native-realm-battle-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-wizard-spellbook-test ../../tests/native-wizard-spellbook-test.cpp)
target_link_libraries(native-wizard-spellbook-test PRIVATE mnm-native-encounter)
target_compile_options(native-wizard-spellbook-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(pure-native-spell-artifact-parity-test ../../tests/pure-native-spell-artifact-parity-test.cpp)
target_link_libraries(pure-native-spell-artifact-parity-test PRIVATE mnm-native-encounter)
target_compile_options(pure-native-spell-artifact-parity-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-all-species-test ../../tests/native-all-species-test.cpp)
target_link_libraries(native-all-species-test PRIVATE mnm-native-encounter)
target_compile_options(native-all-species-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-campaign-mission-test ../../tests/native-campaign-mission-test.cpp)
target_link_libraries(native-campaign-mission-test PRIVATE mnm-native-encounter)
target_compile_options(native-campaign-mission-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-region-stitch-test ../../tests/native-region-stitch-test.cpp)
target_link_libraries(native-region-stitch-test PRIVATE mnm-native-encounter)
target_compile_options(native-region-stitch-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-wizard-wzd-ai-test ../../tests/native-wizard-wzd-ai-test.cpp)
target_link_libraries(native-wizard-wzd-ai-test PRIVATE mnm-native-encounter)
target_compile_options(native-wizard-wzd-ai-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(pe32-dual-owner-brain1-test ../../tests/pe32-dual-owner-brain1-test.cpp)
target_link_libraries(pe32-dual-owner-brain1-test PRIVATE mnm-native-encounter mnm-save-library)
target_compile_options(pe32-dual-owner-brain1-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-multi-wizard-test ../../tests/native-multi-wizard-test.cpp)
target_link_libraries(native-multi-wizard-test PRIVATE mnm-native-encounter)
target_compile_options(native-multi-wizard-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-multiwizard-skirmish-soak-test ../../tests/native-multiwizard-skirmish-soak-test.cpp)
target_link_libraries(native-multiwizard-skirmish-soak-test PRIVATE mnm-native-encounter)
target_compile_options(native-multiwizard-skirmish-soak-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-determinism-benchmark-test ../../tests/native-determinism-benchmark-test.cpp)
target_link_libraries(native-determinism-benchmark-test PRIVATE mnm-native-encounter mnm-battle-replay)
target_compile_options(native-determinism-benchmark-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-campaign-all-regions-endurance-test ../../tests/native-campaign-all-regions-endurance-test.cpp)
target_link_libraries(native-campaign-all-regions-endurance-test PRIVATE mnm-native-encounter mnm-campaign-progression)
target_compile_options(native-campaign-all-regions-endurance-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-campaign-bot-reload-fuzz-test ../../tests/native-campaign-bot-reload-fuzz-test.cpp)
target_link_libraries(native-campaign-bot-reload-fuzz-test PRIVATE mnm-native-encounter mnm-battle-replay mnm-save-library)
target_compile_options(native-campaign-bot-reload-fuzz-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-persistence-codec-fuzz-test
  ../../tests/native-persistence-codec-fuzz-test.cpp
  ../../assets/save_loader.cpp
  ../../assets/save_world.cpp
  ../../assets/save_campaign.cpp)
target_link_libraries(native-persistence-codec-fuzz-test PRIVATE mnm-native-encounter mnm-campaign-progression mnm-save-library mnm-battle-replay mnm-campaign)
target_compile_options(native-persistence-codec-fuzz-test PRIVATE -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections)
add_executable(native-chaos-soak-fuzz-test ../../tests/native-chaos-soak-fuzz-test.cpp)
target_link_libraries(native-chaos-soak-fuzz-test PRIVATE mnm-native-encounter)
target_compile_options(native-chaos-soak-fuzz-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-spell-edge-lockstep-fuzz-test ../../tests/native-spell-edge-lockstep-fuzz-test.cpp)
target_link_libraries(native-spell-edge-lockstep-fuzz-test PRIVATE mnm-native-encounter mnm-pe32-lockstep)
target_compile_options(native-spell-edge-lockstep-fuzz-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-artifact-door-trap-fuzz-test ../../tests/native-artifact-door-trap-fuzz-test.cpp)
target_link_libraries(native-artifact-door-trap-fuzz-test PRIVATE mnm-native-encounter)
target_compile_options(native-artifact-door-trap-fuzz-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-campaign-script-verifier ../../tests/native-campaign-script-verifier.cpp)
target_link_libraries(native-campaign-script-verifier PRIVATE mnm-native-encounter)
target_compile_options(native-campaign-script-verifier PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-checkpoint-invariant-test
  ../../tests/native-checkpoint-invariant-test.cpp)
target_link_libraries(native-checkpoint-invariant-test PRIVATE mnm-native-encounter)
target_compile_options(native-checkpoint-invariant-test PRIVATE -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections)
add_executable(native-completion-bot-arch-test
  ../../tests/native-completion-bot-arch-test.cpp
  ../../tests/completion_bot/bot_navigation.cpp
  ../../tests/completion_bot/bot_planner.cpp
  ../../tests/completion_bot/bot_movement_controller.cpp
  ../../tests/completion_bot/bot_casting_controller.cpp
  ../../tests/completion_bot/bot_escort_controller.cpp
  ../../tests/completion_bot/bot_playguide_controller.cpp
  ../../tests/completion_bot/bot_squad_controller.cpp
  ../../tests/completion_bot/bot_policies.cpp
  ../../tests/completion_bot/bot_driver.cpp
  ../../assets/save_loader.cpp
  ../../assets/save_world.cpp
  ../../assets/save_campaign.cpp)
target_link_libraries(native-completion-bot-arch-test PRIVATE mnm-native-encounter mnm-save-library)
target_compile_options(native-completion-bot-arch-test PRIVATE -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections)
add_executable(native-campaign-37region-completion-test
  ../../tests/native-campaign-37region-completion-test.cpp
  ../../tests/completion_bot/bot_navigation.cpp
  ../../tests/completion_bot/bot_planner.cpp
  ../../tests/completion_bot/bot_movement_controller.cpp
  ../../tests/completion_bot/bot_casting_controller.cpp
  ../../tests/completion_bot/bot_escort_controller.cpp
  ../../tests/completion_bot/bot_playguide_controller.cpp
  ../../tests/completion_bot/bot_squad_controller.cpp
  ../../tests/completion_bot/bot_policies.cpp
  ../../tests/completion_bot/bot_driver.cpp
  ../../tests/completion_bot/bot_search.cpp
  ../../assets/save_loader.cpp
  ../../assets/save_world.cpp
  ../../assets/save_campaign.cpp)
target_link_libraries(native-campaign-37region-completion-test PRIVATE mnm-native-encounter mnm-save-library)
target_compile_options(native-campaign-37region-completion-test PRIVATE -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections)
add_executable(native-pe32-parity-dump
  pe32_parity_dump_main.cpp
  ../../assets/save_loader.cpp
  ../../assets/save_world.cpp
  ../../assets/save_campaign.cpp
  ../../renderer/scenes/pe32_light_fow_mist.cpp)
target_link_libraries(native-pe32-parity-dump PRIVATE mnm-native-encounter mnm-save-library)
target_compile_options(native-pe32-parity-dump PRIVATE -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections)
add_executable(native-pe32-fow-driver-test
  ../../tests/native-pe32-fow-driver-test.cpp
  ../../renderer/scenes/pe32_light_fow_mist.cpp)
target_link_libraries(native-pe32-fow-driver-test PRIVATE mnm-native-encounter)
target_compile_options(native-pe32-fow-driver-test PRIVATE -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections)
set(MNM_ENCOUNTER_INSTALL "" CACHE PATH "Installation for bounded encounter test")
if(MNM_ENCOUNTER_INSTALL)
  enable_testing()
  add_test(NAME native-installed-encounter COMMAND native-encounter-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-species-skirmish COMMAND native-species-skirmish-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-full-map COMMAND native-full-map-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-realm-battle COMMAND native-realm-battle-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-wizard-spellbook COMMAND native-wizard-spellbook-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME pure-native-spell-artifact-parity COMMAND pure-native-spell-artifact-parity-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-all-species COMMAND native-all-species-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-campaign-mission COMMAND native-campaign-mission-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-region-stitch COMMAND native-region-stitch-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-wizard-wzd-ai COMMAND native-wizard-wzd-ai-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME pe32-dual-owner-brain1 COMMAND pe32-dual-owner-brain1-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-multi-wizard COMMAND native-multi-wizard-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-multiwizard-skirmish-soak COMMAND native-multiwizard-skirmish-soak-test "${MNM_ENCOUNTER_INSTALL}")
  add_test(NAME native-determinism-benchmark COMMAND native-determinism-benchmark-test "${MNM_ENCOUNTER_INSTALL}" --ticks 40)
  add_test(NAME native-campaign-all-regions-endurance COMMAND native-campaign-all-regions-endurance-test "${MNM_ENCOUNTER_INSTALL}" --ticks 20)
  add_test(NAME native-spell-edge-lockstep-fuzz COMMAND native-spell-edge-lockstep-fuzz-test "${MNM_ENCOUNTER_INSTALL}" --ticks 45)
  add_test(NAME native-artifact-door-trap-fuzz COMMAND native-artifact-door-trap-fuzz-test "${MNM_ENCOUNTER_INSTALL}" --ticks 50)
endif()
option(MNM_ENCOUNTER_ORIGINAL_REFERENCE "Build private Linux/i386 original trace oracles" OFF)
add_executable(paired-encounter-helper-test ../../tests/paired-encounter-helper-test.cpp)
target_link_libraries(paired-encounter-helper-test PRIVATE mnm-native-encounter)
target_compile_options(paired-encounter-helper-test PRIVATE -Wall -Wextra -Werror)
foreach(suite combat control motion)
  set(_trace_src "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/encounter-${suite}-trace-reference.cpp")
  if(NOT EXISTS "${_trace_src}")
    set(_trace_src "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/archive/gameplay/encounter-${suite}-trace-reference.cpp")
  endif()
  if(EXISTS "${_trace_src}")
    add_executable(encounter-${suite}-trace-reference "${_trace_src}")
    target_link_libraries(encounter-${suite}-trace-reference PRIVATE mnm-native-encounter)
    target_compile_options(encounter-${suite}-trace-reference PRIVATE -Wall -Wextra -Werror $<$<NOT:$<BOOL:${MNM_ENCOUNTER_ORIGINAL_REFERENCE}>>:-pedantic>)
    target_include_directories(encounter-${suite}-trace-reference PRIVATE ../../assets ../../reconstruction/combat ../../reconstruction/animation)
  endif()
endforeach()
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
  target_compile_definitions(paired-encounter-helper-test PRIVATE MNM_PAIRED_REFERENCE)
  add_executable(paired-encounter-reference ../../tests/paired-encounter-reference.cpp)
  target_link_libraries(paired-encounter-reference PRIVATE mnm-native-encounter)
  target_compile_options(paired-encounter-reference PRIVATE -Wall -Wextra -Werror)
  target_compile_definitions(encounter-combat-trace-reference PRIVATE MNM_HEALTH_REFERENCE)
  target_compile_definitions(encounter-control-trace-reference PRIVATE MNM_CONTROL_REFERENCE)
  target_compile_definitions(encounter-motion-trace-reference PRIVATE MNM_EXECUTION_REFERENCE)
  target_link_libraries(encounter-control-trace-reference PRIVATE mnm-native-command-session)
endif()

add_executable(paired-encounter-native ../../tests/paired-encounter-native.cpp)
target_link_libraries(paired-encounter-native PRIVATE mnm-native-encounter)
target_compile_options(paired-encounter-native PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(cached-attack-test ../../tests/cached-attack-test.cpp)
target_link_libraries(cached-attack-test PRIVATE mnm-native-encounter)
target_compile_options(cached-attack-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(cached-attack-test PRIVATE MNM_PAIRED_REFERENCE)
endif()
add_executable(crowded-selection-test ../../tests/crowded-selection-test.cpp)
target_link_libraries(crowded-selection-test PRIVATE mnm-native-encounter)
target_compile_options(crowded-selection-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(crowded-selection-test PRIVATE MNM_PAIRED_REFERENCE)
endif()

add_executable(friendly-displacement-test ../../tests/friendly-displacement-test.cpp)
target_link_libraries(friendly-displacement-test PRIVATE mnm-native-encounter)
target_compile_options(friendly-displacement-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(friendly-displacement-test PRIVATE MNM_PAIRED_REFERENCE)
endif()
add_executable(regional-navigation-test ../../tests/regional-navigation-test.cpp)
target_link_libraries(regional-navigation-test PRIVATE mnm-native-encounter)
target_compile_options(regional-navigation-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-navigation-test PRIVATE MNM_PAIRED_REFERENCE)
endif()
add_executable(regional-encounter-test ../../tests/regional-encounter-test.cpp)
target_link_libraries(regional-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(regional-encounter-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-encounter-test PRIVATE MNM_PAIRED_REFERENCE)
endif()
add_executable(regional-map-admission-test ../../tests/regional-map-admission-test.cpp)
target_link_libraries(regional-map-admission-test PRIVATE mnm-encounter-input-decoders)
target_link_options(regional-map-admission-test PRIVATE -Wl,--gc-sections)
target_compile_options(regional-map-admission-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(regional-graph-test ../../tests/regional-graph-test.cpp)
target_link_libraries(regional-graph-test PRIVATE mnm-native-encounter)
target_compile_options(regional-graph-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-graph-test PRIVATE MNM_PAIRED_REFERENCE)
endif()

add_executable(regional-graph-encounter-test ../../tests/regional-encounter-test.cpp)
target_link_libraries(regional-graph-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(regional-graph-encounter-test PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(regional-graph-encounter-test PRIVATE MNM_GENERATED_GRAPH)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-graph-encounter-test PRIVATE MNM_PAIRED_REFERENCE)
endif()

add_executable(regional-maintenance-test ../../tests/regional-maintenance-test.cpp)
target_link_libraries(regional-maintenance-test PRIVATE mnm-native-encounter)
target_compile_options(regional-maintenance-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-maintenance-test PRIVATE MNM_PAIRED_REFERENCE)
endif()

add_executable(regional-danger-test ../../tests/regional-danger-test.cpp)
target_link_libraries(regional-danger-test PRIVATE mnm-native-encounter)
target_compile_options(regional-danger-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-danger-test PRIVATE MNM_PAIRED_REFERENCE)
endif()
add_executable(native-regional-danger-test ../../tests/native-regional-danger-test.cpp)
target_link_libraries(native-regional-danger-test PRIVATE mnm-native-encounter)
target_compile_options(native-regional-danger-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(owner-knowledge-test ../../tests/owner-knowledge-test.cpp)
target_link_libraries(owner-knowledge-test PRIVATE mnm-native-encounter)
target_compile_options(owner-knowledge-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(owner-knowledge-test PRIVATE MNM_PAIRED_REFERENCE)
endif()
add_executable(native-owner-knowledge-test ../../tests/native-owner-knowledge-test.cpp)
target_link_libraries(native-owner-knowledge-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-knowledge-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(regional-danger-encounter-test ../../tests/regional-danger-encounter-test.cpp)
target_link_libraries(regional-danger-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(regional-danger-encounter-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-danger-encounter-test PRIVATE MNM_PAIRED_REFERENCE)
endif()

add_executable(regional-maintenance-encounter-test ../../tests/regional-maintenance-encounter-test.cpp)
target_link_libraries(regional-maintenance-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(regional-maintenance-encounter-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(regional-maintenance-encounter-test PRIVATE MNM_PAIRED_REFERENCE)
endif()

add_executable(owner-knowledge-encounter-test ../../tests/regional-danger-encounter-test.cpp)
target_link_libraries(owner-knowledge-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(owner-knowledge-encounter-test PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(owner-knowledge-encounter-test PRIVATE MNM_OWNER_KNOWLEDGE)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(owner-knowledge-encounter-test PRIVATE MNM_PAIRED_REFERENCE)
endif()

add_executable(owner-visibility-test ../../tests/owner-visibility-test.cpp)
target_link_libraries(owner-visibility-test PRIVATE mnm-native-encounter)
target_compile_options(owner-visibility-test PRIVATE -Wall -Wextra -Werror)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(owner-visibility-test PRIVATE MNM_VISIBILITY_REFERENCE)
endif()
add_executable(owner-visibility-encounter-test ../../tests/regional-danger-encounter-test.cpp)
target_link_libraries(owner-visibility-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(owner-visibility-encounter-test PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(owner-visibility-encounter-test PRIVATE MNM_OWNER_KNOWLEDGE MNM_OWNER_VISIBILITY)
if(MNM_ENCOUNTER_ORIGINAL_REFERENCE)
 target_compile_definitions(owner-visibility-encounter-test PRIVATE MNM_PAIRED_REFERENCE)
endif()
add_executable(native-owner-visibility-test ../../tests/native-owner-visibility-test.cpp)
target_link_libraries(native-owner-visibility-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-visibility-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-regional-ai-visibility-parity-test ../../tests/native-regional-ai-visibility-parity-test.cpp)
target_link_libraries(native-regional-ai-visibility-parity-test PRIVATE mnm-native-encounter)
target_compile_options(native-regional-ai-visibility-parity-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-owner-planner-test ../../tests/native-owner-planner-test.cpp)
target_link_libraries(native-owner-planner-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-planner-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-owner-group-planner-test ../../tests/native-owner-group-planner-test.cpp)
target_link_libraries(native-owner-group-planner-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-group-planner-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-owner-replanning-test ../../tests/native-owner-replanning-test.cpp)
target_link_libraries(native-owner-replanning-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-replanning-test PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(native-owner-task-inputs-test ../../tests/native-owner-task-inputs-test.cpp)
target_link_libraries(native-owner-task-inputs-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-task-inputs-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-owner-sources-test ../../tests/native-owner-sources-test.cpp)
target_link_libraries(native-owner-sources-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-sources-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-owner-source-decisions-test ../../tests/native-owner-source-decisions-test.cpp)
target_link_libraries(native-owner-source-decisions-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-source-decisions-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-owner-skirmish-test ../../tests/native-owner-skirmish-test.cpp)
target_link_libraries(native-owner-skirmish-test PRIVATE mnm-native-encounter)
target_compile_options(native-owner-skirmish-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-wizard-encounter-test ../../tests/native-wizard-encounter-test.cpp)
target_link_libraries(native-wizard-encounter-test PRIVATE mnm-native-encounter)
target_compile_options(native-wizard-encounter-test PRIVATE -Wall -Wextra -Werror -pedantic)

add_executable(native-sav-export-live
  sav_export_live_main.cpp
  ../../assets/save_loader.cpp
  ../../assets/save_world.cpp
  ../../assets/save_campaign.cpp
  ../../assets/save_roundtrip.cpp
  ../../renderer/scenes/pe32_light_fow_mist.cpp)
target_link_libraries(native-sav-export-live PRIVATE mnm-native-encounter)
target_compile_options(native-sav-export-live PRIVATE -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections)
