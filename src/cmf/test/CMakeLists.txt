# Copyright © 2025 CCP ehf.

set(CMF_TEST_SOURCES
    animation.cpp
    animationadditiveblend.cpp
    animationadditivespace.cpp
    animationblend1d.cpp
    animationscalarcurves.cpp
    animationblend2d.cpp
    animationdebugview.cpp
    animationmarkerevents.cpp
    animationmarkerloading.cpp
    animationmarkers.cpp
    animationnetwork.cpp
    animationnetworkbuilder.cpp
    animationnetworkinstance.cpp
    animationnetworkreference.cpp
    animationruntime.cpp
    animationsignals.cpp
    animationstatemachine.cpp
    animationsyncgroup.cpp
    networktestutils.h
    main.cpp
    transforms.cpp
    writer.cpp
)
    
find_package(GTest CONFIG REQUIRED)

add_executable(cmftest ${CMF_TEST_SOURCES})
target_link_libraries(cmftest PRIVATE CarbonMesh GTest::gtest GTest::gtest_main GTest::gmock GTest::gmock_main)

if (WIN32)
    add_custom_command(
            TARGET cmftest POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
            $<TARGET_RUNTIME_DLLS:cmftest>
            $<TARGET_FILE_DIR:cmftest>
            COMMAND_EXPAND_LISTS
            VERBATIM
    )
endif ()
