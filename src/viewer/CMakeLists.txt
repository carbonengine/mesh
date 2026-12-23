# Copyright © 2025 CCP ehf.

project(CarbonMeshViewer VERSION 0.1.0)

cmake_minimum_required(VERSION 3.10)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

if(WIN32)
    enable_language(RC)
endif()

find_package(glfw3 CONFIG REQUIRED)
find_package(Vulkan REQUIRED)
find_package(imgui REQUIRED)
find_package(carbon-math CONFIG REQUIRED)
find_package(tinyfiledialogs  CONFIG REQUIRED)

set(VCPKG_INSTALLED_PATH "${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")

set( SHADER_BINARY_TO_SHADER_CACHE ${CMAKE_CURRENT_SOURCE_DIR}/scripts/shaderCacheCreator.py)  
set( SOURCE_SHADER_DIR  ${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/)  
set( GENERATED_SHADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/GeneratedShaders)  
set( GLSLC_EXECUTABLE "${VCPKG_INSTALLED_PATH}/tools/shaderc/glslc.exe")
set( FONT_AWESOME_GENERATOR ${CMAKE_CURRENT_SOURCE_DIR}/scripts/fontAwesomeCreator.py)  
set( GENERATED_FONTAWESOME_DIR ${CMAKE_CURRENT_BINARY_DIR}/GeneratedFontAwesome)  
set( ENV{VK_LAYER_PATH} "${VCPKG_INSTALLED_PATH}/bin")
set( ENV{VULKAN_SDK} "${VCPKG_INSTALLED_PATH}")

find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(APPLE)
    set( ENV{VK_LAYER_PATH} "${VCPKG_INSTALLED_PATH}/share/vulkan/explicit_layer.d")
    set( GLSLC_EXECUTABLE "${VCPKG_INSTALLED_PATH}/tools/shaderc/glslc")
else()
    set( CMAKE_INSTALL_RPATH "$ORIGIN/" )
endif()

message(STATUS "Using glslc executable at: ${GLSLC_EXECUTABLE}")
message(STATUS "VK layer path: $ENV{VK_LAYER_PATH}")

# macOS has no native Vulkan driver, so we build MoltenVK (Vulkan on top of Metal) from the vendored submodule and
# deploy libMoltenVK.dylib + MoltenVK_icd.json next to the executable. main.cpp points the Vulkan loader at that
# manifest at startup. MoltenVK is built as a separate CMake project so it neither sees our toolchain / vcpkg
# settings nor our custom build configurations (Internal, TrinityDev, ...); it is always built as Release.
if(APPLE)
    include(ExternalProject)

    get_filename_component(MOLTENVK_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../vendor/github.com/moltenVK" ABSOLUTE)
    set(MOLTENVK_INSTALL_DIR "${CMAKE_CURRENT_BINARY_DIR}/MoltenVK-install")
    set(MOLTENVK_DYLIB "${MOLTENVK_INSTALL_DIR}/lib/libMoltenVK.dylib")
    # this manifest uses a library_path relative to itself ("./libMoltenVK.dylib"), which is what we want when deploying
    set(MOLTENVK_ICD_JSON "${MOLTENVK_SOURCE_DIR}/MoltenVK/icd/MoltenVK_icd.json")

    if(NOT EXISTS "${MOLTENVK_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "MoltenVK submodule not found at ${MOLTENVK_SOURCE_DIR}. Run: git submodule update --init vendor/github.com/moltenVK")
    endif()

    if(CMAKE_GENERATOR MATCHES "Ninja")
        set(MOLTENVK_GENERATOR "Ninja")
        set(MOLTENVK_MAKE_PROGRAM_ARG "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}")
    else()
        set(MOLTENVK_GENERATOR "Unix Makefiles")
        set(MOLTENVK_MAKE_PROGRAM_ARG "")
    endif()

    # CMAKE_OSX_ARCHITECTURES may be a list (e.g. "arm64;x86_64"), which must survive being passed through CMAKE_ARGS
    string(REPLACE ";" "|" MOLTENVK_OSX_ARCHITECTURES "${CMAKE_OSX_ARCHITECTURES}")

    ExternalProject_Add(MoltenVKBuild
        LIST_SEPARATOR |
        SOURCE_DIR "${MOLTENVK_SOURCE_DIR}"
        BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/MoltenVK-build"
        INSTALL_DIR "${MOLTENVK_INSTALL_DIR}"
        CMAKE_GENERATOR "${MOLTENVK_GENERATOR}"
        CMAKE_ARGS
            ${MOLTENVK_MAKE_PROGRAM_ARG}
            -DCMAKE_BUILD_TYPE=Release
            -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
            -DCMAKE_INSTALL_LIBDIR=lib
            "-DCMAKE_OSX_ARCHITECTURES=${MOLTENVK_OSX_ARCHITECTURES}"
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            -DMVK_EXCLUDE_SPIRV_TOOLS=ON
            -DMVK_EXCLUDE_CEREAL=ON
            -DMVK_CONFIG_LOG_LEVEL=warn
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release --parallel
        INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --config Release
        BUILD_BYPRODUCTS "${MOLTENVK_DYLIB}"
        USES_TERMINAL_CONFIGURE TRUE
        USES_TERMINAL_BUILD TRUE
    )
    message(STATUS "MoltenVK will be built from ${MOLTENVK_SOURCE_DIR}")
endif()


file( GLOB SHADERS
    ${SOURCE_SHADER_DIR}/*.*
)

include_directories(
	.
    $ENV{VULKAN_SDK}/include
)

link_directories($ENV{VULKAN_SDK}/lib)

file(GLOB_RECURSE SOURCES
    *.*
)

set(RESOURCE_FILES "")
if(WIN32)
    list(APPEND RESOURCE_FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/CarbonMeshViewerResource.h
        ${CMAKE_CURRENT_SOURCE_DIR}/CarbonMeshViewer.rc
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-16.ico
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-24.ico
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-32.ico
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-48.ico
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-64.ico
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-96.ico
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-128.ico
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/carbon_trans-256.ico
    )
endif()

add_executable(CarbonMeshViewer ${SOURCES} ${RESOURCE_FILES} ${GENERATED_SHADER_DIR})
set_build_flavor(CarbonMeshViewer)

set_property(TARGET CarbonMeshViewer PROPERTY COMPILE_WARNING_AS_ERROR ON)
ccp_enable_vs_analizers(CarbonMeshViewer)

set(COMPILED_SHADERS "")

# Compile shaders to SPIR-V and generate header files
foreach( SHADER_PATH ${SHADERS} )
    file( RELATIVE_PATH SHADER_RELATIVE_PATH ${SOURCE_SHADER_DIR} ${SHADER_PATH} )

    get_filename_component( SHADER_NAME ${SHADER_RELATIVE_PATH} NAME )
	get_filename_component( SHADER_EXTENSION ${SHADER_RELATIVE_PATH} EXT )

    if( NOT EXISTS ${GENERATED_SHADER_DIR} )
        file( MAKE_DIRECTORY ${GENERATED_SHADER_DIR} )
    endif()
	if( "${SHADER_EXTENSION}" STREQUAL ".comp" OR "${SHADER_EXTENSION}" STREQUAL ".vert" OR "${SHADER_EXTENSION}" STREQUAL ".frag" )
		add_custom_command(
			OUTPUT "${GENERATED_SHADER_DIR}/${SHADER_NAME}.spv.h" 
			DEPENDS ${SHADER_PATH} 
			COMMAND ${GLSLC_EXECUTABLE} "${SHADER_PATH}" -mfmt=num -o "${GENERATED_SHADER_DIR}/${SHADER_NAME}.spv.h" 
			COMMENT "Compiling shader: ${SHADER_PATH} to ${GENERATED_SHADER_DIR}/${SHADER_NAME}.spv.h"
		)
		list( APPEND COMPILED_SHADERS "${GENERATED_SHADER_DIR}/${SHADER_NAME}.spv.h" )
    endif()
endforeach()

# shader cache generation
add_custom_command( 
    OUTPUT "${GENERATED_SHADER_DIR}/generatedShaderCache.h"
    DEPENDS ${SHADERS} ${COMPILED_SHADERS} ${SHADER_BINARY_TO_SHADER_CACHE}
    COMMAND ${Python3_EXECUTABLE} ${SHADER_BINARY_TO_SHADER_CACHE} "${SOURCE_SHADER_DIR}" "${GENERATED_SHADER_DIR}" "${GENERATED_SHADER_DIR}/generatedShaderCache.h"
    COMMENT "Generating shader cache header ${GENERATED_SHADER_DIR}/generatedShaderCache.h"
)

list( APPEND COMPILED_SHADERS "${GENERATED_SHADER_DIR}/generatedShaderCache.h" )

message(STATUS "generated files: ${COMPILED_SHADERS}")

add_custom_target(CompileShaders DEPENDS ${COMPILED_SHADERS})
add_dependencies(CarbonMeshViewer CompileShaders)

# font awesome generation
get_filename_component(FONT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../vendor/github.com/FortAwesome/Font-Awesome" ABSOLUTE)

add_custom_command(
	OUTPUT "${GENERATED_FONTAWESOME_DIR}/faBinary.h" "${GENERATED_FONTAWESOME_DIR}/faLookup.h"
    DEPENDS ${FONT_AWESOME_GENERATOR} "${FONT_DIR}/webfonts/fa-solid-900.ttf" "${FONT_DIR}/metadata/icons.json"

	COMMAND ${Python3_EXECUTABLE} ${FONT_AWESOME_GENERATOR} "${FONT_DIR}/webfonts/fa-solid-900.ttf" "${FONT_DIR}/metadata/icons.json" "${GENERATED_FONTAWESOME_DIR}/faBinary.h" "${GENERATED_FONTAWESOME_DIR}/faLookup.h"
	COMMENT "Generating Font Awesome header ${GENERATED_FONTAWESOME_DIR}/faBinary.h and ${GENERATED_FONTAWESOME_DIR}/faLookup.h from ${CMAKE_CURRENT_SOURCE_DIR} and ${FONT_DIR}."
)
add_custom_target(CompileFontAwesome DEPENDS "${GENERATED_FONTAWESOME_DIR}/faBinary.h" "${GENERATED_FONTAWESOME_DIR}/faLookup.h")
add_dependencies(CarbonMeshViewer CompileFontAwesome)

target_link_libraries(CarbonMeshViewer PUBLIC CarbonMesh CcpMath glfw Vulkan::Vulkan imgui::imgui tinyfiledialogs::tinyfiledialogs)
target_precompile_headers(CarbonMeshViewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/stdafx.h)
target_include_directories(CarbonMeshViewer PRIVATE ${GENERATED_SHADER_DIR})
target_include_directories(CarbonMeshViewer PRIVATE ${GENERATED_FONTAWESOME_DIR})

target_compile_options(CarbonMeshViewer PRIVATE $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-fms-extensions>)
target_compile_features(CarbonMeshViewer PRIVATE cxx_std_17)

if(APPLE)

set_target_properties(CarbonMeshViewer PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    BUILD_WITH_INSTALL_RPATH FALSE
    BUILD_RPATH "@executable_path"
)

add_dependencies(CarbonMeshViewer MoltenVKBuild)

# deploy MoltenVK next to the executable so the viewer can be run straight from the build folder
add_custom_command(TARGET CarbonMeshViewer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MOLTENVK_DYLIB}" "${MOLTENVK_ICD_JSON}" $<TARGET_FILE_DIR:CarbonMeshViewer>
    COMMENT "Copying MoltenVK next to CarbonMeshViewer"
)
else()
set_target_properties(CarbonMeshViewer PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
)
endif()

if(CMAKE_GENERATOR STREQUAL "Xcode" OR CMAKE_GENERATOR MATCHES "Visual Studio.*")
    source_group(
        TREE "${CMAKE_CURRENT_SOURCE_DIR}"
        PREFIX "Sources"
        FILES ${SOURCES} ${RESOURCE_FILES}
    )
endif()

IF (APPLE)
    # Automatically set Xcode scheme environment variables for Vulkan when building on macOS with Xcode
    if(APPLE AND CMAKE_GENERATOR STREQUAL "Xcode")
        # VK_DRIVER_FILES is intentionally not set here: main.cpp resolves the MoltenVK manifest next to the executable
        set(xcode_environment_variables "")
        list( APPEND xcode_environment_variables "VK_LAYER_PATH=$ENV{VK_LAYER_PATH}" )
        set_target_properties(CarbonMeshViewer PROPERTIES
            XCODE_SCHEME_ENVIRONMENT "${xcode_environment_variables}"
        )
        message(STATUS "Set Xcode scheme environment variables to ${xcode_environment_variables}")
    endif()
    
    # Portability subset definition needed for MoltenVK
    add_compile_definitions(VKB_ENABLE_PORTABILITY)
    # Beta extensions are needed for the portability subset in MoltenVK
    add_compile_definitions(VK_ENABLE_BETA_EXTENSIONS) 
    add_compile_definitions("APPLE")
ENDIF()

if (INSTALL_TO_MONOLITH)
	install(
			TARGETS CarbonMeshViewer
			EXPORT CarbonMeshViewerTarget
			${TOOLS_RUNTIME_DEPENDENCY_ARGS}
			CONFIGURATIONS ${CMAKE_CONFIGURATION_TYPES}
			LIBRARY DESTINATION lib/${CCP_PLATFORM}/${CCP_ARCHITECTURE}/${CCP_TOOLSET}/
			ARCHIVE DESTINATION lib/${CCP_PLATFORM}/${CCP_ARCHITECTURE}/${CCP_TOOLSET}/
			RUNTIME DESTINATION bin/${CCP_PLATFORM}/${CCP_ARCHITECTURE}/${CCP_TOOLSET}/
	)
	install(
		FILES $<TARGET_RUNTIME_DLLS:CarbonMeshViewer>
		DESTINATION bin/${CCP_PLATFORM}/${CCP_ARCHITECTURE}/${CCP_TOOLSET}/
	)
	set(VIEWER_RUNTIME_DESTINATION bin/${CCP_PLATFORM}/${CCP_ARCHITECTURE}/${CCP_TOOLSET}/)
else()
	install(
			TARGETS CarbonMeshViewer
			${TOOLS_RUNTIME_DEPENDENCY_ARGS}
			CONFIGURATIONS ${CMAKE_CONFIGURATION_TYPES}
			RUNTIME DESTINATION bin
	)
	set(VIEWER_RUNTIME_DESTINATION bin)
endif()

if(APPLE)
	install(
        DIRECTORY "${MOLTENVK_INSTALL_DIR}/lib/"
        DESTINATION ${VIEWER_RUNTIME_DESTINATION}
        FILES_MATCHING PATTERN "libMoltenVK*.dylib"
    )
    install(
        FILES "${MOLTENVK_ICD_JSON}"
        DESTINATION ${VIEWER_RUNTIME_DESTINATION}
    )
endif()

set_directory_properties(
    PROPERTIES
    ADDITIONAL_MAKE_CLEAN_FILES "${GENERATED_SHADER_DIR}"
)


add_custom_command(TARGET CarbonMeshViewer POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy -t $<TARGET_FILE_DIR:CarbonMeshViewer> $<TARGET_RUNTIME_DLLS:CarbonMeshViewer>
  COMMAND_EXPAND_LISTS
)

