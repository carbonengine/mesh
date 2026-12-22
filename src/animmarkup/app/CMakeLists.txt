# Copyright © 2026 CCP ehf.

# AnimMarkup: graphical editor for animation markers (.cam files)
if(WIN32)
    enable_language(RC)
endif()

set(ANIMMARKUP_SOURCES
    appContext.h
    application.cpp
    application.h
    main.cpp
    panels.cpp
    panels.h
    preview.cpp
    preview.h
    stdafx.h
    timeline.cpp
    timeline.h
)
if(WIN32)
    list(APPEND ANIMMARKUP_SOURCES AnimMarkup.rc)
endif()

add_executable(AnimMarkup ${ANIMMARKUP_SOURCES})
set_build_flavor(AnimMarkup)
set_property(TARGET AnimMarkup PROPERTY COMPILE_WARNING_AS_ERROR ON)
ccp_enable_vs_analizers(AnimMarkup)
target_link_libraries(AnimMarkup PRIVATE AnimMarkupCore CarbonMeshEditorUi CarbonMeshRender)
target_precompile_headers(AnimMarkup PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/stdafx.h)
target_compile_options(AnimMarkup PRIVATE $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-fms-extensions>)

if(APPLE)
    set_target_properties(AnimMarkup PROPERTIES BUILD_WITH_INSTALL_RPATH FALSE LINK_FLAGS "-Wl,-rpath,./")
endif()

if(INSTALL_TO_MONOLITH)
    install(
        TARGETS AnimMarkup
        CONFIGURATIONS ${CMAKE_CONFIGURATION_TYPES}
        RUNTIME DESTINATION bin/${CCP_PLATFORM}/${CCP_ARCHITECTURE}/${CCP_TOOLSET}/
    )
    install(
        FILES $<TARGET_RUNTIME_DLLS:AnimMarkup>
        DESTINATION bin/${CCP_PLATFORM}/${CCP_ARCHITECTURE}/${CCP_TOOLSET}/
    )
else()
    install(
        TARGETS AnimMarkup
        CONFIGURATIONS ${CMAKE_CONFIGURATION_TYPES}
        RUNTIME DESTINATION bin
    )
endif()

if(WIN32)
    add_custom_command(TARGET AnimMarkup POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:AnimMarkup> $<TARGET_FILE_DIR:AnimMarkup>
        COMMAND_EXPAND_LISTS
    )
endif()
