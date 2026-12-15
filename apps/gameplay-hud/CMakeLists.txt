cmake_minimum_required(VERSION 3.16)
project(mnm_gameplay_hud LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets)

add_library(mnm-gameplay-hud STATIC
    hud_snapshot.hpp
    control_groups.hpp
    control_groups.cpp
    minimap_widget.hpp
    minimap_widget.cpp
    wizard_spell_bar.hpp
    wizard_spell_bar.cpp
    selection_panel.hpp
    selection_panel.cpp
    mission_overlay.hpp
    mission_overlay.cpp
    native_input_router.hpp
    native_input_router.cpp
    gameplay_hud.hpp
    gameplay_hud.cpp
)
set_target_properties(mnm-gameplay-hud PROPERTIES AUTOMOC ON)
target_include_directories(mnm-gameplay-hud PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mnm-gameplay-hud PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets)
target_compile_definitions(mnm-gameplay-hud PRIVATE QT_NO_KEYWORDS)
target_compile_options(mnm-gameplay-hud PRIVATE -Wall -Wextra -Werror -pedantic)

include(CTest)
if(BUILD_TESTING AND (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR OR MNM_APP STREQUAL "gameplay-hud"))
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    add_executable(gameplay-hud-test ../../tests/gameplay-hud-test.cpp)
    target_link_libraries(gameplay-hud-test PRIVATE mnm-gameplay-hud Qt6::Test)
    target_compile_options(gameplay-hud-test PRIVATE -Wall -Wextra -Werror -pedantic)
    add_test(NAME gameplay-hud COMMAND gameplay-hud-test)
    set_tests_properties(gameplay-hud PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
endif()
