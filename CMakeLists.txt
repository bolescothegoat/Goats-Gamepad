cmake_minimum_required(VERSION 3.21)
project(GoatsGamepad VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# CommonLibSSE-NG 15.5.0 (alandtse fork) source folder: pass -DCOMMONLIB_DIR=<path>
set(COMMONLIB_DIR "" CACHE PATH "CommonLibSSE-NG source")
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR ON CACHE BOOL "" FORCE)

# static libs (spdlog, fmt, tomlplusplus), e.g. from vcpkg triplet x64-windows-static-md, found through deps/
list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/deps/x64-windows-static-md")
add_subdirectory("${COMMONLIB_DIR}" "${CMAKE_BINARY_DIR}/commonlib" EXCLUDE_FROM_ALL)

add_library(GoatsGamepad SHARED src/main.cpp src/Config.cpp src/Core.cpp src/Capture.cpp src/Menu.cpp)
target_include_directories(GoatsGamepad PRIVATE src)
target_precompile_headers(GoatsGamepad PRIVATE src/PCH.h)
target_link_libraries(GoatsGamepad PRIVATE CommonLibSSE::CommonLibSSE)
target_compile_definitions(GoatsGamepad PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(GoatsGamepad PRIVATE /permissive- /Zc:preprocessor /utf-8 /W4 /wd4100)

find_package(spdlog CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)
target_link_libraries(GoatsGamepad PRIVATE spdlog::spdlog tomlplusplus::tomlplusplus)

set_target_properties(GoatsGamepad PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/dist/SKSE/Plugins"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/dist/SKSE/Plugins"
)
