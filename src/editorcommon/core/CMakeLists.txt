# Copyright © 2026 CCP ehf.

# Parts of the editors that don't depend on the UI, so that they can be tested: asset references and loading, user settings files
find_package(nlohmann_json CONFIG REQUIRED)

set(EDITOR_COMMON_SOURCES
    assetLoader.cpp
    assetLoader.h
    pathResolver.cpp
    pathResolver.h
    userSettings.cpp
    userSettings.h
)

add_library(CarbonMeshEditorCommon STATIC ${EDITOR_COMMON_SOURCES})
set_build_flavor(CarbonMeshEditorCommon)
set_property(TARGET CarbonMeshEditorCommon PROPERTY COMPILE_WARNING_AS_ERROR ON)
ccp_enable_vs_analizers(CarbonMeshEditorCommon)
target_compile_features(CarbonMeshEditorCommon PUBLIC cxx_std_17)
target_link_libraries(CarbonMeshEditorCommon PUBLIC CarbonMesh PRIVATE nlohmann_json::nlohmann_json)
target_include_directories(CarbonMeshEditorCommon PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
