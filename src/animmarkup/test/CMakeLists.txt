# Copyright © 2026 CCP ehf.

set(ANIMMARKUP_TEST_SOURCES
    animationsourcetest.cpp
    main.cpp
    markerdatatest.cpp
    sessiontest.cpp
    settingstest.cpp
    testutils.h
)

find_package(GTest CONFIG REQUIRED)

add_executable(animmarkuptest ${ANIMMARKUP_TEST_SOURCES})
set_build_flavor(animmarkuptest)
set_property(TARGET animmarkuptest PROPERTY COMPILE_WARNING_AS_ERROR ON)
target_link_libraries(animmarkuptest PRIVATE AnimMarkupCore GTest::gtest)
# Reuses the in-memory test assets of the CarbonMesh tests
target_include_directories(animmarkuptest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../cmf/test)

if(WIN32)
    add_custom_command(
            TARGET animmarkuptest POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:animmarkuptest>
            $<TARGET_FILE_DIR:animmarkuptest>
            COMMAND_EXPAND_LISTS
            VERBATIM
    )
endif()
