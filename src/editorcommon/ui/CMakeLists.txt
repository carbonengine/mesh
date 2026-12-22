# Copyright © 2026 CCP ehf.

# ImGui and rendering parts shared by the editors: file dialogs, plot drawing helpers, the path prefix editor and the 3D preview
find_package(tinyfiledialogs CONFIG REQUIRED)

set(EDITOR_UI_SOURCES
    fileDialogs.cpp
    fileDialogs.h
    plotUtils.cpp
    plotUtils.h
    prefixesWindow.cpp
    prefixesWindow.h
    previewScene.cpp
    previewScene.h
)

add_library(CarbonMeshEditorUi STATIC ${EDITOR_UI_SOURCES})
set_build_flavor(CarbonMeshEditorUi)
set_property(TARGET CarbonMeshEditorUi PROPERTY COMPILE_WARNING_AS_ERROR ON)
ccp_enable_vs_analizers(CarbonMeshEditorUi)
target_compile_features(CarbonMeshEditorUi PUBLIC cxx_std_17)
target_link_libraries(CarbonMeshEditorUi PUBLIC CarbonMeshEditorCommon CarbonMeshRender PRIVATE tinyfiledialogs::tinyfiledialogs)
target_include_directories(CarbonMeshEditorUi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(CarbonMeshEditorUi PRIVATE $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-fms-extensions>)
