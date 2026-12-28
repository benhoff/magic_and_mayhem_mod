cmake_minimum_required(VERSION 3.16)
project(mnm_assets LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui)
add_library(mnm-assets STATIC path_resolver.cpp asset_file.cpp)
target_include_directories(mnm-assets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mnm-assets PRIVATE Qt6::Core)
target_compile_options(mnm-assets PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-profile-loader STATIC profile.cpp)
add_library(mnm-effect-lighting-loader STATIC effect_lighting.cpp)
target_link_libraries(mnm-effect-lighting-loader PUBLIC mnm-profile-loader mnm-persistence-loader)
target_compile_options(mnm-effect-lighting-loader PRIVATE -Wall -Wextra -Werror -pedantic)
target_link_libraries(mnm-profile-loader PUBLIC mnm-assets)
target_compile_options(mnm-profile-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-profile-compare ../tests/profile-api/native.cpp)
target_link_libraries(mnm-profile-compare PRIVATE mnm-profile-loader)
target_compile_options(mnm-profile-compare PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-sprite-loader STATIC sprite_loader.cpp)
add_library(mnm-terrain-catalog STATIC terrain_catalog.cpp)
target_link_libraries(mnm-terrain-catalog PUBLIC mnm-assets)
target_compile_options(mnm-terrain-catalog PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-effect-animation-catalog STATIC effect_animation_catalog.cpp)
target_link_libraries(mnm-effect-animation-catalog PUBLIC mnm-persistence-loader mnm-animation-loader)
target_compile_options(mnm-effect-animation-catalog PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-animation-loader STATIC animation.cpp animation_decode.cpp)
target_link_libraries(mnm-animation-loader PUBLIC mnm-assets)
target_compile_options(mnm-animation-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-animation-inspect animation_inspect_main.cpp)
target_link_libraries(mnm-animation-inspect PRIVATE mnm-animation-loader Qt6::Core)
target_compile_options(mnm-animation-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
target_link_libraries(mnm-sprite-loader PUBLIC mnm-assets)
target_compile_options(mnm-sprite-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-sprite-inspect sprite_inspect_main.cpp)
target_link_libraries(mnm-sprite-inspect PRIVATE mnm-sprite-loader Qt6::Core)
target_compile_options(mnm-sprite-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-asset-compare compare_main.cpp)
target_link_libraries(mnm-asset-compare PRIVATE mnm-assets Qt6::Core)
target_compile_options(mnm-asset-compare PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-persistence-loader STATIC palette_lighting.cpp packed_container.cpp config_loader.cpp creature_movement.cpp save_loader.cpp save_world.cpp save_campaign.cpp save_roundtrip.cpp sp1_balance.cpp)
target_link_libraries(mnm-persistence-loader PUBLIC mnm-assets)
target_compile_options(mnm-persistence-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-sav-roundtrip sav_roundtrip_main.cpp)
target_link_libraries(mnm-sav-roundtrip PRIVATE mnm-persistence-loader)
target_compile_options(mnm-sav-roundtrip PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-region-recipe-loader STATIC region_recipe.cpp)
add_executable(mnm-region-recipe-inspect region_recipe_inspect_main.cpp)
target_link_libraries(mnm-region-recipe-inspect PRIVATE mnm-region-recipe-loader Qt6::Core)
target_compile_options(mnm-region-recipe-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(region-recipe-test ../tests/region-recipe-test.cpp)
target_link_libraries(region-recipe-test PRIVATE mnm-region-recipe-loader)
target_link_libraries(mnm-region-recipe-loader PUBLIC mnm-persistence-loader)
target_compile_options(mnm-region-recipe-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-map-loader STATIC map.cpp)
target_link_libraries(mnm-map-loader PUBLIC mnm-persistence-loader)
target_compile_options(mnm-map-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-map-inspect map_inspect_main.cpp)
target_link_libraries(mnm-map-inspect PRIVATE mnm-map-loader Qt6::Core)
target_compile_options(mnm-map-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-persistence-inspect persistence_inspect_main.cpp)
target_link_libraries(mnm-persistence-inspect PRIVATE mnm-persistence-loader Qt6::Core)
target_compile_options(mnm-persistence-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-wizard-loader STATIC wizard.cpp)
target_link_libraries(mnm-wizard-loader PUBLIC mnm-persistence-loader)
target_compile_options(mnm-wizard-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-wizard-inspect wizard_inspect_main.cpp)
target_link_libraries(mnm-wizard-inspect PRIVATE mnm-wizard-loader Qt6::Core)
target_compile_options(mnm-wizard-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-cursor-loader STATIC cursor.cpp)
target_link_libraries(mnm-cursor-loader PUBLIC mnm-assets)
target_compile_options(mnm-cursor-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-cursor-inspect cursor_inspect_main.cpp)
target_link_libraries(mnm-cursor-inspect PRIVATE mnm-cursor-loader Qt6::Core)
target_compile_options(mnm-cursor-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-pcx-loader STATIC pcx.cpp)
target_link_libraries(mnm-pcx-loader PUBLIC mnm-assets)
target_compile_options(mnm-pcx-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-pcx-inspect pcx_inspect_main.cpp)
target_link_libraries(mnm-pcx-inspect PRIVATE mnm-pcx-loader Qt6::Core)
target_compile_options(mnm-pcx-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-bmp-loader STATIC bmp.cpp)
target_link_libraries(mnm-bmp-loader PUBLIC mnm-assets)
target_compile_options(mnm-bmp-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-bmp-inspect bmp_inspect_main.cpp)
target_link_libraries(mnm-bmp-inspect PRIVATE mnm-bmp-loader Qt6::Core)
target_compile_options(mnm-bmp-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-jpeg-loader STATIC jpeg.cpp)
target_link_libraries(mnm-jpeg-loader PUBLIC mnm-assets PRIVATE Qt6::Gui)
target_compile_options(mnm-jpeg-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-jpeg-inspect jpeg_inspect_main.cpp)
add_executable(mnm-jpeg-word-cache jpeg_word_cache_main.cpp)
target_link_libraries(mnm-jpeg-word-cache PRIVATE mnm-jpeg-loader Qt6::Core)
target_compile_options(mnm-jpeg-word-cache PRIVATE -Wall -Wextra -Werror -pedantic)
target_link_libraries(mnm-jpeg-inspect PRIVATE mnm-jpeg-loader Qt6::Core)
target_compile_options(mnm-jpeg-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-mps-loader STATIC mps.cpp)
target_link_libraries(mnm-mps-loader PUBLIC mnm-assets)
target_compile_options(mnm-mps-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-mps-inspect mps_inspect_main.cpp)
target_link_libraries(mnm-mps-inspect PRIVATE mnm-mps-loader Qt6::Core)
target_compile_options(mnm-mps-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-evt-loader STATIC evt.cpp)
target_link_libraries(mnm-evt-loader PUBLIC mnm-assets)
target_compile_options(mnm-evt-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-evt-inspect evt_inspect_main.cpp)
target_link_libraries(mnm-evt-inspect PRIVATE mnm-evt-loader Qt6::Core)
target_compile_options(mnm-evt-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-tag-loader STATIC tag.cpp)
target_link_libraries(mnm-tag-loader PUBLIC mnm-assets)
target_compile_options(mnm-tag-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-tag-inspect tag_inspect_main.cpp)
target_link_libraries(mnm-tag-inspect PRIVATE mnm-tag-loader Qt6::Core)
target_compile_options(mnm-tag-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-fp-loader STATIC fp.cpp)
target_link_libraries(mnm-fp-loader PUBLIC mnm-assets)
target_compile_options(mnm-fp-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-fp-inspect fp_inspect_main.cpp)
target_link_libraries(mnm-fp-inspect PRIVATE mnm-fp-loader Qt6::Core)
target_compile_options(mnm-fp-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-sft-loader STATIC sft.cpp)
target_link_libraries(mnm-sft-loader PUBLIC mnm-sprite-loader)
target_compile_options(mnm-sft-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-sft-inspect sft_inspect_main.cpp)
target_link_libraries(mnm-sft-inspect PRIVATE mnm-sft-loader Qt6::Core Qt6::Gui)
target_compile_options(mnm-sft-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-nod-loader STATIC nod.cpp)
target_link_libraries(mnm-nod-loader PUBLIC mnm-assets)
target_compile_options(mnm-nod-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-nod-inspect nod_inspect_main.cpp)
target_link_libraries(mnm-nod-inspect PRIVATE mnm-nod-loader Qt6::Core)
target_compile_options(mnm-nod-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-text-loader STATIC text.cpp wbt.cpp)
target_link_libraries(mnm-text-loader PUBLIC mnm-assets)
target_compile_options(mnm-text-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-text-inspect text_inspect_main.cpp)
target_link_libraries(mnm-text-inspect PRIVATE mnm-text-loader Qt6::Core)
target_compile_options(mnm-text-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-dat-loader STATIC dat.cpp)
target_link_libraries(mnm-dat-loader PUBLIC mnm-assets)
target_compile_options(mnm-dat-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-dat-inspect dat_inspect_main.cpp)
target_link_libraries(mnm-dat-inspect PRIVATE mnm-dat-loader Qt6::Core)
target_compile_options(mnm-dat-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-scenario-script-loader STATIC scenario_script.cpp)
target_link_libraries(mnm-scenario-script-loader PUBLIC mnm-mps-loader mnm-evt-loader)
target_compile_options(mnm-scenario-script-loader PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-multiplayer-catalog STATIC multiplayer_catalog.cpp)
target_link_libraries(mnm-multiplayer-catalog PUBLIC mnm-region-recipe-loader mnm-scenario-script-loader)
target_compile_options(mnm-multiplayer-catalog PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-ui-config-catalog STATIC ui_config_catalog.cpp)
target_link_libraries(mnm-ui-config-catalog PUBLIC mnm-assets)
target_compile_options(mnm-ui-config-catalog PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-grimoire-catalog STATIC grimoire_catalog.cpp)
target_link_libraries(mnm-grimoire-catalog PUBLIC mnm-persistence-loader)
target_compile_options(mnm-grimoire-catalog PRIVATE -Wall -Wextra -Werror -pedantic)
add_library(mnm-encrypted-cfg-catalog STATIC encrypted_cfg_catalog.cpp)
target_link_libraries(mnm-encrypted-cfg-catalog PUBLIC mnm-persistence-loader)
target_compile_options(mnm-encrypted-cfg-catalog PRIVATE -Wall -Wextra -Werror -pedantic)
add_executable(mnm-scenario-inspect scenario_script_inspect_main.cpp)
target_link_libraries(mnm-scenario-inspect PRIVATE mnm-scenario-script-loader Qt6::Core)
target_compile_options(mnm-scenario-inspect PRIVATE -Wall -Wextra -Werror -pedantic)
include(CTest)
if(BUILD_TESTING)
    add_executable(scenario-script-loader-test ../tests/scenario-script-loader-test.cpp)
    target_link_libraries(scenario-script-loader-test PRIVATE mnm-scenario-script-loader)
    target_compile_options(scenario-script-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME scenario-script-loader COMMAND scenario-script-loader-test)
    add_executable(multiplayer-catalog-test ../tests/multiplayer-catalog-test.cpp)
    target_link_libraries(multiplayer-catalog-test PRIVATE mnm-multiplayer-catalog)
    target_compile_options(multiplayer-catalog-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME multiplayer-catalog-loader COMMAND multiplayer-catalog-test)
    add_executable(ui-config-catalog-test ../tests/ui-config-catalog-test.cpp)
    target_link_libraries(ui-config-catalog-test PRIVATE mnm-ui-config-catalog)
    target_compile_options(ui-config-catalog-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME ui-config-catalog-loader COMMAND ui-config-catalog-test)
    add_executable(grimoire-catalog-test
        ../tests/grimoire-catalog-test.cpp
        ../game/simulation/grimoire_research.cpp
        ../game/simulation/campaign_progression.cpp
        ../game/simulation/pe32_progression_rules.cpp
        ../game/persistence/campaign.cpp
        ../game/persistence/snapshot.cpp
        ../game/persistence/store_posix.cpp
        ../game/simulation/world.cpp
        ../game/simulation/tick_clock.cpp
        ../game/simulation/movement.cpp
        ../game/simulation/occupancy.cpp)
    target_include_directories(grimoire-catalog-test PRIVATE ../game)
    target_link_libraries(grimoire-catalog-test PRIVATE mnm-grimoire-catalog)
    target_compile_options(grimoire-catalog-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME grimoire-catalog-loader COMMAND grimoire-catalog-test)
    add_executable(encrypted-cfg-catalog-test
        ../tests/encrypted-cfg-catalog-test.cpp
        ../game/simulation/difficulty_artifacts.cpp
        ../game/simulation/grimoire_research.cpp
        ../game/simulation/campaign_progression.cpp
        ../game/simulation/pe32_progression_rules.cpp
        ../game/persistence/campaign.cpp
        ../game/persistence/snapshot.cpp
        ../game/persistence/store_posix.cpp
        ../game/simulation/world.cpp
        ../game/simulation/tick_clock.cpp
        ../game/simulation/movement.cpp
        ../game/simulation/occupancy.cpp)
    target_include_directories(encrypted-cfg-catalog-test PRIVATE ../game)
    target_link_libraries(encrypted-cfg-catalog-test PRIVATE mnm-encrypted-cfg-catalog)
    target_compile_options(encrypted-cfg-catalog-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME encrypted-cfg-catalog-loader COMMAND encrypted-cfg-catalog-test)
    add_executable(scenario-script-replay-test
        ../tests/scenario-script-replay-test.cpp
        ../game/simulation/scenario_runner.cpp
        ../game/simulation/scenario_runner_triggers.cpp
        ../game/simulation/scenario_runner_world.cpp
        ../game/simulation/scenario_runner_conditions.cpp
        ../game/simulation/scenario_runner_actions.cpp
        ../game/simulation/scenario_runner_snapshot.cpp
        ../game/simulation/pe32_doors_traps.cpp
        ../game/simulation/pe32_evt_vm.cpp
        ../game/simulation/campaign_progression.cpp
        ../game/simulation/pe32_progression_rules.cpp
        ../game/persistence/campaign.cpp
        ../game/persistence/campaign_import.cpp
        ../game/persistence/snapshot.cpp
        ../game/persistence/store_posix.cpp
        ../game/simulation/world.cpp
        ../game/simulation/tick_clock.cpp
        ../game/simulation/movement.cpp
        ../game/simulation/occupancy.cpp)
    target_include_directories(scenario-script-replay-test PRIVATE ../game)
    target_link_libraries(scenario-script-replay-test PRIVATE
        mnm-scenario-script-loader
        mnm-region-recipe-loader
        mnm-wizard-loader
        mnm-persistence-loader)
    target_compile_options(scenario-script-replay-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME scenario-script-replay COMMAND scenario-script-replay-test)
    add_executable(campaign-36-region-playthrough-test
        ../tests/campaign-36-region-playthrough-test.cpp
        ../game/simulation/campaign_playthrough.cpp
        ../game/simulation/difficulty_artifacts.cpp
        ../game/simulation/grimoire_research.cpp
        ../game/simulation/scenario_runner.cpp
        ../game/simulation/scenario_runner_triggers.cpp
        ../game/simulation/scenario_runner_world.cpp
        ../game/simulation/scenario_runner_conditions.cpp
        ../game/simulation/scenario_runner_actions.cpp
        ../game/simulation/scenario_runner_snapshot.cpp
        ../game/simulation/pe32_doors_traps.cpp
        ../game/simulation/pe32_evt_vm.cpp
        ../game/simulation/campaign_progression.cpp
        ../game/simulation/pe32_progression_rules.cpp
        ../game/persistence/campaign.cpp
        ../game/persistence/campaign_import.cpp
        ../game/persistence/snapshot.cpp
        ../game/persistence/store_posix.cpp
        ../game/simulation/world.cpp
        ../game/simulation/tick_clock.cpp
        ../game/simulation/movement.cpp
        ../game/simulation/occupancy.cpp)
    target_include_directories(campaign-36-region-playthrough-test PRIVATE ../game)
    target_link_libraries(campaign-36-region-playthrough-test PRIVATE
        mnm-scenario-script-loader
        mnm-region-recipe-loader
        mnm-wizard-loader
        mnm-persistence-loader
        mnm-grimoire-catalog
        mnm-encrypted-cfg-catalog)
    target_compile_options(campaign-36-region-playthrough-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME campaign-36-region-playthrough COMMAND campaign-36-region-playthrough-test)
    add_test(NAME region-recipe-owned COMMAND region-recipe-test)
    add_executable(save-world-loader-test ../tests/save-world-loader-test.cpp)
    target_link_libraries(save-world-loader-test PRIVATE mnm-persistence-loader)
    target_compile_options(save-world-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME save-world-loader COMMAND save-world-loader-test)
    add_executable(save-campaign-loader-test ../tests/save-campaign-loader-test.cpp)
    target_link_libraries(save-campaign-loader-test PRIVATE mnm-persistence-loader)
    target_compile_options(save-campaign-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME save-campaign-loader COMMAND save-campaign-loader-test)
    add_executable(legacy-asset-loader-test ../tests/legacy-asset-loader-test.cpp)
    target_link_libraries(legacy-asset-loader-test PRIVATE mnm-animation-loader mnm-sprite-loader)
    target_compile_options(legacy-asset-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME legacy-asset-loader COMMAND legacy-asset-loader-test)
    add_executable(dat-loader-test ../tests/dat-loader-test.cpp)
    target_link_libraries(dat-loader-test PRIVATE mnm-dat-loader)
    target_compile_options(dat-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME dat-loader COMMAND dat-loader-test)
    add_executable(text-loader-test ../tests/text-loader-test.cpp)
    target_link_libraries(text-loader-test PRIVATE mnm-text-loader)
    target_compile_options(text-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME text-wbt-loader COMMAND text-loader-test)
    add_executable(nod-loader-test ../tests/nod-loader-test.cpp)
    target_link_libraries(nod-loader-test PRIVATE mnm-nod-loader)
    target_compile_options(nod-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME nod-loader COMMAND nod-loader-test)
    add_executable(sft-loader-test ../tests/sft-loader-test.cpp)
    target_link_libraries(sft-loader-test PRIVATE mnm-sft-loader)
    target_compile_options(sft-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME sft-loader COMMAND sft-loader-test)
    add_executable(map-loader-test ../tests/map-loader-test.cpp)
    target_link_libraries(map-loader-test PRIVATE mnm-map-loader)
    add_test(NAME map-loader-owned-grid COMMAND map-loader-test)
    add_executable(fp-loader-test ../tests/fp-loader-test.cpp)
    target_link_libraries(fp-loader-test PRIVATE mnm-fp-loader)
    target_compile_options(fp-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME fp-loader COMMAND fp-loader-test)
    add_executable(tag-loader-test ../tests/tag-loader-test.cpp)
    target_link_libraries(tag-loader-test PRIVATE mnm-tag-loader)
    target_compile_options(tag-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME tag-loader COMMAND tag-loader-test)
    add_executable(terrain-catalog-test ../tests/terrain-catalog-test.cpp)
    target_link_libraries(terrain-catalog-test PRIVATE mnm-terrain-catalog)
    add_test(NAME terrain-catalog-owned-records COMMAND terrain-catalog-test)
    add_executable(evt-loader-test ../tests/evt-loader-test.cpp)
    target_link_libraries(evt-loader-test PRIVATE mnm-evt-loader)
    target_compile_options(evt-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME evt-loader COMMAND evt-loader-test)
    add_executable(mps-loader-test ../tests/mps-loader-test.cpp)
    target_link_libraries(mps-loader-test PRIVATE mnm-mps-loader)
    target_compile_options(mps-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME mps-loader COMMAND mps-loader-test)
    add_executable(jpeg-loader-test ../tests/jpeg-loader-test.cpp)
    target_link_libraries(jpeg-loader-test PRIVATE mnm-jpeg-loader Qt6::Gui)
    target_compile_options(jpeg-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME jpeg-loader COMMAND jpeg-loader-test)
    add_executable(bmp-loader-test ../tests/bmp-loader-test.cpp)
    target_link_libraries(bmp-loader-test PRIVATE mnm-bmp-loader)
    target_compile_options(bmp-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME bmp-loader COMMAND bmp-loader-test)
    add_executable(pcx-loader-test ../tests/pcx-loader-test.cpp)
    target_link_libraries(pcx-loader-test PRIVATE mnm-pcx-loader)
    target_compile_options(pcx-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME pcx-loader COMMAND pcx-loader-test)
    add_executable(cursor-loader-test ../tests/cursor-loader-test.cpp)
    target_link_libraries(cursor-loader-test PRIVATE mnm-cursor-loader)
    target_compile_options(cursor-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME cursor-loader COMMAND cursor-loader-test)
    add_executable(wizard-loader-test ../tests/wizard-loader-test.cpp)
    target_link_libraries(wizard-loader-test PRIVATE mnm-wizard-loader)
    target_compile_options(wizard-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME wizard-loader COMMAND wizard-loader-test)
    add_executable(persistence-loaders-test ../tests/persistence-loaders-test.cpp)
    target_link_libraries(persistence-loaders-test PRIVATE mnm-persistence-loader)
    target_compile_options(persistence-loaders-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME persistence-loaders COMMAND persistence-loaders-test)
    add_executable(animation-loader-test ../tests/animation-loader-test.cpp)
    target_link_libraries(animation-loader-test PRIVATE mnm-animation-loader)
    target_compile_options(animation-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME animation-loader COMMAND animation-loader-test)
    add_executable(sprite-loader-test ../tests/sprite-loader-test.cpp)
    target_link_libraries(sprite-loader-test PRIVATE mnm-sprite-loader Qt6::Core)
    target_compile_options(sprite-loader-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME sprite-loader COMMAND sprite-loader-test)
    add_executable(asset-path-test ../tests/asset-path-test.cpp)
    target_link_libraries(asset-path-test PRIVATE mnm-assets Qt6::Core)
    target_compile_options(asset-path-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME asset-path-resolution COMMAND asset-path-test)
    add_executable(asset-file-test ../tests/asset-file-test.cpp)
    target_link_libraries(asset-file-test PRIVATE mnm-assets Qt6::Core)
    target_compile_options(asset-file-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME asset-file-io COMMAND asset-file-test)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import PIL.Image"
        RESULT_VARIABLE MNM_PILLOW_IMPORT_RESULT OUTPUT_QUIET ERROR_QUIET)
    if(NOT MNM_PILLOW_IMPORT_RESULT EQUAL 0)
        message(FATAL_ERROR "Asset JPEG comparison tests require Python Pillow (PIL)")
    endif()
    add_test(NAME save-world-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-save-world-loader.py" $<TARGET_FILE:mnm-persistence-inspect>)
    add_test(NAME save-campaign-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-save-campaign-import.py" $<TARGET_FILE:mnm-persistence-inspect>)
    add_test(NAME legacy-asset-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-legacy-asset-loaders.py"
        $<TARGET_FILE:mnm-animation-inspect> $<TARGET_FILE:mnm-sprite-inspect>)
    add_test(NAME dat-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-dat-loader.py" $<TARGET_FILE:mnm-dat-inspect>)
    add_test(NAME text-wbt-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-text-loader.py" $<TARGET_FILE:mnm-text-inspect>)
    add_test(NAME nod-record-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-nod-loader.py" $<TARGET_FILE:mnm-nod-inspect>)
    add_test(NAME sft-glyph-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-sft-loader.py" $<TARGET_FILE:mnm-sft-inspect>)
    add_test(NAME fp-point-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-fp-loader.py" $<TARGET_FILE:mnm-fp-inspect>)
    add_test(NAME tag-record-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-tag-loader.py" $<TARGET_FILE:mnm-tag-inspect>)
    add_test(NAME evt-record-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-evt-loader.py" $<TARGET_FILE:mnm-evt-inspect>)
    add_test(NAME mps-record-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-mps-loader.py" $<TARGET_FILE:mnm-mps-inspect>)
    add_test(NAME scenario-inventory-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-scenario-inventory.py" $<TARGET_FILE:mnm-scenario-inspect>)
    add_test(NAME jpeg-pixel-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-jpeg-loader.py" $<TARGET_FILE:mnm-jpeg-inspect>)
    add_test(NAME bmp-byte-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-bmp-loader.py" $<TARGET_FILE:mnm-bmp-inspect>)
    add_test(NAME pcx-byte-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-pcx-loader.py" $<TARGET_FILE:mnm-pcx-inspect>)
    add_test(NAME cursor-byte-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-cursor-loader.py" $<TARGET_FILE:mnm-cursor-inspect>)
    add_test(NAME wizard-text-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-wizard-loader.py" $<TARGET_FILE:mnm-wizard-inspect>)
    add_test(NAME persistence-codec-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-persistence-loaders.py" $<TARGET_FILE:mnm-persistence-inspect>)
    add_test(NAME asset-byte-comparison COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/test-asset-compare.py" $<TARGET_FILE:mnm-asset-compare>)
endif()

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set_property(GLOBAL PROPERTY MNM_BMP_FIXTURES_DIR "${CMAKE_CURRENT_BINARY_DIR}/bmp-fixtures")
    add_test(NAME bmp-encoding-fixtures COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/test-rendering-twentyfifth-ten.py" --fixtures-only "${CMAKE_CURRENT_BINARY_DIR}/bmp-fixtures")
    set_tests_properties(bmp-encoding-fixtures PROPERTIES FIXTURES_SETUP bmp_encodings TIMEOUT 30)
    add_executable(bmp-encoding-test ../tests/bmp-encoding-test.cpp)
    target_link_libraries(bmp-encoding-test PRIVATE mnm-bmp-loader)
    add_test(NAME bmp-native-encodings COMMAND bmp-encoding-test "${CMAKE_CURRENT_BINARY_DIR}/bmp-fixtures")
    set_tests_properties(bmp-native-encodings PROPERTIES FIXTURES_REQUIRED bmp_encodings TIMEOUT 60)
    target_compile_options(bmp-encoding-test PRIVATE -Wall -Wextra -Werror -pedantic)

    add_executable(assets-binary-parser-fuzz-test ../tests/assets-binary-parser-fuzz-test.cpp)
    target_link_libraries(assets-binary-parser-fuzz-test PRIVATE
        mnm-animation-loader mnm-sprite-loader mnm-sft-loader mnm-cursor-loader
        mnm-pcx-loader mnm-bmp-loader mnm-mps-loader mnm-map-loader
        mnm-evt-loader mnm-tag-loader mnm-terrain-catalog mnm-fp-loader
        mnm-nod-loader mnm-dat-loader mnm-text-loader mnm-wizard-loader
        mnm-persistence-loader mnm-scenario-script-loader
        mnm-encrypted-cfg-catalog mnm-ui-config-catalog)
    target_compile_options(assets-binary-parser-fuzz-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME assets-binary-parser-fuzz COMMAND assets-binary-parser-fuzz-test "" --iters 150)
    set_tests_properties(assets-binary-parser-fuzz PROPERTIES TIMEOUT 60)

    add_executable(assets-sav-corpus-fuzz-test
        ../tests/assets-sav-corpus-fuzz-test.cpp
        ../game/persistence/battle_replay.cpp
        ../game/persistence/campaign.cpp
        ../game/persistence/campaign_import.cpp
        ../game/persistence/snapshot.cpp
        ../game/persistence/store_posix.cpp
        ../game/simulation/world.cpp
        ../game/simulation/tick_clock.cpp
        ../game/simulation/movement.cpp
        ../game/simulation/occupancy.cpp)
    target_include_directories(assets-sav-corpus-fuzz-test PRIVATE ../game)
    target_link_libraries(assets-sav-corpus-fuzz-test PRIVATE
        mnm-animation-loader mnm-sprite-loader mnm-sft-loader mnm-cursor-loader
        mnm-pcx-loader mnm-bmp-loader mnm-jpeg-loader mnm-mps-loader mnm-map-loader
        mnm-evt-loader mnm-tag-loader mnm-terrain-catalog mnm-fp-loader
        mnm-nod-loader mnm-dat-loader mnm-text-loader mnm-wizard-loader
        mnm-persistence-loader mnm-scenario-script-loader mnm-region-recipe-loader
        mnm-effect-animation-catalog mnm-effect-lighting-loader mnm-profile-loader
        mnm-grimoire-catalog mnm-multiplayer-catalog
        mnm-encrypted-cfg-catalog mnm-ui-config-catalog Qt6::Gui)
    target_compile_options(assets-sav-corpus-fuzz-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME assets-sav-corpus-fuzz COMMAND assets-sav-corpus-fuzz-test "" --no-corpus --iters 60)
    set_tests_properties(assets-sav-corpus-fuzz PROPERTIES TIMEOUT 90)

    add_executable(assets-coverage-hardening-test ../tests/assets-coverage-hardening-test.cpp)
    target_link_libraries(assets-coverage-hardening-test PRIVATE
        mnm-persistence-loader mnm-effect-animation-catalog mnm-effect-lighting-loader
        mnm-profile-loader mnm-grimoire-catalog mnm-encrypted-cfg-catalog
        mnm-multiplayer-catalog mnm-map-loader mnm-terrain-catalog mnm-wizard-loader)
    target_compile_options(assets-coverage-hardening-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME assets-coverage-hardening COMMAND assets-coverage-hardening-test)
endif()
