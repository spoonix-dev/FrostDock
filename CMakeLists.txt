# FrostDock - macOS-style frosted glass dock for the Windows 11 taskbar
# Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
# https://github.com/spoonix-dev/FrostDock
#
# Targets
#   GlassShellCore  (SHARED)  in-process COM shell extension loaded by explorer.exe
#   GlassStudio     (WIN32)   iOS-style configurator; exits when its window closes
#
# Both are C++20, MSVC/clang-cl, STATIC runtime (/MT) -> no VC++ redistributable and no
# VCRUNTIME / MSVCP / ucrt DLL imports, only Windows system libraries.
#
# CI notes (keep):
#   * no /WX: minor warnings (C4100, C4244, C4505, ...) must never break the build
#   * /MT is enforced globally AND per target
#   * x64: C++ frame handler 4 (FH4) is disabled with /d2FH4-, and /GL + /LTCG are NOT used,
#     because FH4 needs the VCRUNTIME140_1 runtime and LTCG can silently re-enable it

cmake_minimum_required(VERSION 3.21)

project(FrostDock
    VERSION      1.0.0
    DESCRIPTION  "macOS-style frosted glass dock for the Windows 11 taskbar - zero background processes"
    HOMEPAGE_URL "https://github.com/spoonix-dev/FrostDock"
    LANGUAGES    CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Single-config generators (Ninja, Makefiles) get a Release build unless told otherwise.
get_property(FROSTDOCK_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT FROSTDOCK_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Static MSVC runtime: /MT (Release) and /MTd (Debug). Must be set BEFORE any target exists
# so that every target - including the tests - picks it up (policy CMP0091 is NEW via 3.21).
set(FROSTDOCK_MSVC_RUNTIME "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${FROSTDOCK_MSVC_RUNTIME}")
endif()

option(FROSTDOCK_BUILD_TESTS "Build the platform-neutral spring-physics tests" OFF)

# ------------------------------------------------------------------------------------
# Portable unit tests (spring solver has no Windows dependency)
# ------------------------------------------------------------------------------------
if(FROSTDOCK_BUILD_TESTS)
    enable_testing()
    add_executable(SpringPhysicsTests tests/SpringPhysicsTests.cpp src/SpringPhysics.cpp)
    target_include_directories(SpringPhysicsTests PRIVATE include)
    if(MSVC)
        set_property(TARGET SpringPhysicsTests PROPERTY MSVC_RUNTIME_LIBRARY "${FROSTDOCK_MSVC_RUNTIME}")
    endif()
    add_test(NAME SpringPhysics COMMAND SpringPhysicsTests)
endif()

# ------------------------------------------------------------------------------------
# Windows binaries
# ------------------------------------------------------------------------------------
if(NOT (WIN32 AND MSVC))
    message(WARNING "FrostDock's binaries need Windows + MSVC (or clang-cl). "
                    "Only the portable tests are configured on this platform.")
    return()
endif()

enable_language(RC)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# x64 detection (CMAKE_CXX_COMPILER_ARCHITECTURE_ID is "x64" / "X86" / "ARM64" for MSVC).
set(FROSTDOCK_IS_X64 OFF)
if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "^(x64|AMD64|x86_64)$")
    set(FROSTDOCK_IS_X64 ON)
elseif(NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
    set(FROSTDOCK_IS_X64 ON)
endif()

# Settings shared by both binaries.
function(frostdock_configure target)
    target_include_directories(${target} PRIVATE "${CMAKE_SOURCE_DIR}/include")
    target_compile_features(${target} PRIVATE cxx_std_20)

    # Strict static runtime on every target.
    set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "${FROSTDOCK_MSVC_RUNTIME}")

    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE
        WIN32_LEAN_AND_MEAN NOMINMAX
        WINVER=0x0A00 _WIN32_WINNT=0x0A00        # Windows 10+ API surface (Win11 target)
        _CRT_SECURE_NO_WARNINGS)

    # Options are language-scoped so they never reach the resource compiler, and each option
    # gets its own generator expression (a space inside one would split the argument).
    # NOTE: deliberately no /WX and no /GL.
    set(_cxx_opts /W4 /permissive- /Zc:__cplusplus /Zc:inline /utf-8 /EHsc /MP /wd4100 /wd4244 /wd4505)
    set(_cxx_release_opts /O2 /Gy /Oi)
    set(_link_release_opts /OPT:REF /OPT:ICF /INCREMENTAL:NO)
    set(_link_opts /DYNAMICBASE /NXCOMPAT)

    if(FROSTDOCK_IS_X64)
        list(APPEND _cxx_opts /d2FH4-)          # no FH4 -> no dependency on VCRUNTIME140_1.dll
        list(APPEND _link_opts /CETCOMPAT)
    endif()

    foreach(_o IN LISTS _cxx_opts)
        target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${_o}>")
    endforeach()
    foreach(_o IN LISTS _cxx_release_opts)
        target_compile_options(${target} PRIVATE "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:${_o}>")
    endforeach()
    foreach(_o IN LISTS _link_opts)
        target_link_options(${target} PRIVATE "${_o}")
    endforeach()
    foreach(_o IN LISTS _link_release_opts)
        target_link_options(${target} PRIVATE "$<$<CONFIG:Release>:${_o}>")
    endforeach()
endfunction()

# ------------------------------------------------------------------------------------
# Target A: GlassShellCore.dll  (in-process COM shell extension, no standalone process)
# The .def file exports DllGetClassObject / DllCanUnloadNow / DllRegisterServer /
# DllUnregisterServer (they are defined with plain STDAPI linkage in the source).
# ------------------------------------------------------------------------------------
add_library(GlassShellCore SHARED
    src/GlassShellCore.cpp
    src/SpringPhysics.cpp
    src/GlassShellCore.def
    resources/version.rc)

set_target_properties(GlassShellCore PROPERTIES
    OUTPUT_NAME "GlassShellCore"
    PREFIX "")

frostdock_configure(GlassShellCore)

# FROSTDOCK_SHELL_DLL=1 also selects the DLL block in version.rc.
target_compile_definitions(GlassShellCore PRIVATE FROSTDOCK_SHELL_DLL=1)

target_link_libraries(GlassShellCore PRIVATE
    dwmapi uiautomationcore ole32 oleaut32 user32 gdi32 advapi32)

# ------------------------------------------------------------------------------------
# Target B: GlassStudio.exe  (iOS-style configurator)
# ------------------------------------------------------------------------------------
set(FROSTDOCK_STUDIO_SOURCES
    src/main.cpp
    src/IosRenderer.cpp
    include/IosRenderer.hpp)

set(FROSTDOCK_STUDIO_READY TRUE)
foreach(_f IN LISTS FROSTDOCK_STUDIO_SOURCES)
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/${_f}")
        set(FROSTDOCK_STUDIO_READY FALSE)
    endif()
endforeach()

if(FROSTDOCK_STUDIO_READY)
    add_executable(GlassStudio WIN32
        ${FROSTDOCK_STUDIO_SOURCES}
        src/SpringPhysics.cpp
        resources/version.rc)

    # Application manifest (per-monitor DPI v2, no elevation) when present.
    if(EXISTS "${CMAKE_SOURCE_DIR}/resources/GlassStudio.manifest")
        target_sources(GlassStudio PRIVATE resources/GlassStudio.manifest)
    endif()

    set_target_properties(GlassStudio PROPERTIES OUTPUT_NAME "GlassStudio")
    frostdock_configure(GlassStudio)
    target_link_libraries(GlassStudio PRIVATE
        d2d1 dwrite dcomp d3d11 dxgi dwmapi shell32 advapi32 user32 gdi32 ole32 uuid)

    add_dependencies(GlassStudio GlassShellCore)
else()
    message(STATUS "GlassStudio sources are not present - building GlassShellCore only.")
endif()

# ------------------------------------------------------------------------------------
# Install / package:  cpack -G ZIP  ->  FrostDock-<ver>-win64.zip
# ------------------------------------------------------------------------------------
install(TARGETS GlassShellCore RUNTIME DESTINATION .)
if(FROSTDOCK_STUDIO_READY)
    install(TARGETS GlassStudio RUNTIME DESTINATION .)
endif()
foreach(_doc LICENSE README.md)
    if(EXISTS "${CMAKE_SOURCE_DIR}/${_doc}")
        install(FILES "${CMAKE_SOURCE_DIR}/${_doc}" DESTINATION .)
    endif()
endforeach()

set(CPACK_GENERATOR "ZIP")
set(CPACK_PACKAGE_NAME "FrostDock")
set(CPACK_PACKAGE_VENDOR "Mustafa Al-Aqrawi (spoonix-dev)")
set(CPACK_PACKAGE_FILE_NAME "FrostDock-${PROJECT_VERSION}-win64")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)
