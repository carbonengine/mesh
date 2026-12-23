# Copyright © 2026 CCP ehf.

set(CMF_PROCESSOR_TEST_SOURCES
    lodmeshopt.cpp
    lodrebuild.cpp
)

find_package(GTest CONFIG REQUIRED)

add_executable(cmfprocessortest ${CMF_PROCESSOR_TEST_SOURCES})
target_link_libraries(cmfprocessortest PRIVATE cmflod GTest::gtest GTest::gtest_main)
set_property(TARGET cmfprocessortest PROPERTY COMPILE_WARNING_AS_ERROR ON)

if (WIN32)
    add_custom_command(
            TARGET cmfprocessortest POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
            $<TARGET_RUNTIME_DLLS:cmfprocessortest>
            $<TARGET_FILE_DIR:cmfprocessortest>
            COMMAND_EXPAND_LISTS
            VERBATIM
    )
endif ()
