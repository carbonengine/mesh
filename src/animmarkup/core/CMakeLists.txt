# Copyright © 2026 CCP ehf.

# Editing logic of AnimMarkup that doesn't depend on the UI, so that it can be tested
find_package(nlohmann_json CONFIG REQUIRED)

set(ANIMMARKUP_CORE_SOURCES
    animationSource.cpp
    animationSource.h
    markerData.cpp
    markerData.h
    session.cpp
    session.h
    settings.cpp
    settings.h
)

add_library(AnimMarkupCore STATIC ${ANIMMARKUP_CORE_SOURCES})
set_build_flavor(AnimMarkupCore)
set_property(TARGET AnimMarkupCore PROPERTY COMPILE_WARNING_AS_ERROR ON)
ccp_enable_vs_analizers(AnimMarkupCore)
target_compile_features(AnimMarkupCore PUBLIC cxx_std_17)
target_link_libraries(AnimMarkupCore PUBLIC CarbonMesh CarbonMeshEditorCommon PRIVATE nlohmann_json::nlohmann_json)
target_include_directories(AnimMarkupCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
