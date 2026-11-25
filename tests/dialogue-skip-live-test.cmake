# Opt-in probe build only. The ordinary shell's source and build are unchanged.
# Main supplies its real presentation probe to the existing smoke-test ABI.
function(mnm_dialogue_probe)
    if(NOT TARGET mnm-qt-shell)
        message(FATAL_ERROR "Dialogue probe requires the Qt shell project")
    endif()
    set_property(SOURCE "${CMAKE_SOURCE_DIR}/campaign_smoke_test.cpp" APPEND PROPERTY
        COMPILE_DEFINITIONS installCampaignSmokeTest=installBaselineCampaignSmokeTest)
    target_sources(mnm-qt-shell PRIVATE "${CMAKE_SOURCE_DIR}/../../tests/dialogue-skip-live-test.cpp")
    target_include_directories(mnm-qt-shell PRIVATE "${CMAKE_SOURCE_DIR}")
endfunction()
cmake_language(DEFER CALL mnm_dialogue_probe)
