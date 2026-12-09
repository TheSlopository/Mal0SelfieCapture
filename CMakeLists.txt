cmake_minimum_required(VERSION 3.24)

project(
	Mal0SelfieCapture
	VERSION 0.1.0
	LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

if("${PROJECT_SOURCE_DIR}" STREQUAL "${PROJECT_BINARY_DIR}")
	message(FATAL_ERROR "In-source builds are not allowed.")
endif()

# CommonLibSSE-NG (git submodule, pinned to a release tag). In GitHub Actions it links the
# release's prebuilt library instead of compiling ~16 minutes of source.
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/CommonLibSSE-NG EXCLUDE_FROM_ALL)
if(NOT COMMAND add_commonlibsse_plugin)
	include(extern/CommonLibSSE-NG/cmake/CommonLibSSE.cmake)
endif()

find_package(directxtk CONFIG REQUIRED)

set(sources
	src/Capture.cpp
	src/Config.cpp
	src/LogWatcher.cpp
	src/Output.cpp
	src/Selfie.cpp
	src/main.cpp
)

add_commonlibsse_plugin(
	${PROJECT_NAME}
	AUTHOR "TheSlopository"
	USE_ADDRESS_LIBRARY
	SOURCES ${sources}
)

target_include_directories(${PROJECT_NAME} PRIVATE src)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
# Capture.cpp talks to D3D11 / WIC through the Windows SDK headers, which do not mix with
# CommonLib's own Windows declarations: it is built without the precompiled header.
set_source_files_properties(src/Capture.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
target_link_libraries(${PROJECT_NAME} PRIVATE Microsoft::DirectXTK d3d11 dxgi windowscodecs ole32)

set(MAL0SC_BUILD "local" CACHE STRING "Build label shown in the log next to the version")
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX
	MAL0SC_VERSION="${PROJECT_VERSION}"
	MAL0SC_BUILD="${MAL0SC_BUILD}")

if(MSVC)
	target_compile_options(${PROJECT_NAME} PRIVATE /W4 /permissive- /Zc:preprocessor /utf-8)
	target_link_options(${PROJECT_NAME} PRIVATE /DEBUG:FULL)
endif()

# Lay out the mod exactly as it goes into Data\.
set(DIST_DIR "${CMAKE_BINARY_DIR}/dist")
add_custom_command(
	TARGET ${PROJECT_NAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E make_directory "${DIST_DIR}/SKSE/Plugins"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${DIST_DIR}/SKSE/Plugins/"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_PDB_FILE:${PROJECT_NAME}>" "${DIST_DIR}/SKSE/Plugins/"
	COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/dist" "${DIST_DIR}"
	VERBATIM
)
