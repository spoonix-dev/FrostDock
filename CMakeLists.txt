# FrostDock - macOS-style frosted glass dock for the Windows 11 taskbar
# Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
# https://github.com/spoonix-dev/FrostDock
#
# Targets
#   GlassShellCore  (SHARED)  in-process COM shell extension loaded by explorer.exe
#   GlassStudio     (WIN32)   iOS-style configurator; exits when its window closes
#
# Both are C++20, MSVC/clang-cl, static runtime (/MT) -> no VC++ redistributable and no
# external DLLs beyond the Windows system libraries.

cmake_minimum_required(VERSION 3.21)

project(FrostDock
    VERSION      1.0.0
    DESCRIPTION  "macOS-style frosted glass dock for the Windows 11 taskbar - zero background processes"
    HOMEPAGE_URL "https://github.com/spoonix-dev/FrostDock"
    LANGUAGES    CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FROSTDOCK_BUILD_TESTS "Build the platform-neutral spring-physics tests" OFF)

# ------------------------------------------------------------------------------------
# Portable unit tests (spring solver has no Windows dependency)
# ------------------------------------------------------------------------------------
if(FROSTDOCK_BUILD_TESTS)
    enable_testing()
    add_executable(SpringPhysicsTests tests/SpringPhysicsTests.cpp src/SpringPhysics.cpp)
    target_include_directories(SpringPhysicsTests PRIVATE include)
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

# Static MSVC runtime: /MT (Release) and /MTd (Debug). Requires policy CMP0091 (NEW via 3.21).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# Flags shared by both binaries.
function(frostdock_configure target)
    target_include_directories(${target} PRIVATE "${CMAKE_SOURCE_DIR}/include")
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE
        WIN32_LEAN_AND_MEAN NOMINMAX
        WINVER=0x0A00 _WIN32_WINNT=0x0A00        # Windows 10+ API surface (Win11 target)
        _CRT_SECURE_NO_WARNINGS)
    target_compile_options(${target} PRIVATE
        /W4 /permissive- /Zc:__cplusplus /Zc:inline /utf-8 /EHsc /MP
        $<$<CONFIG:Release>:/O2 /Gy /GL /Oi>)
    target_link_options(${target} PRIVATE
        /DYNAMICBASE /NXCOMPAT /CETCOMPAT
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)
endfunction()

# ------------------------------------------------------------------------------------
# Target A: GlassShellCore.dll  (in-process COM shell extension, no standalone process)
# ------------------------------------------------------------------------------------
add_library(GlassShellCore SHARED
    src/GlassShellCore.cpp
    src/SpringPhysics.cpp
    resources/version.rc)

set_target_properties(GlassShellCore PROPERTIES
    OUTPUT_NAME "GlassShellCore"
    PREFIX ""
    WINDOWS_EXPORT_ALL_SYMBOLS OFF)

frostdock_configure(GlassShellCore)

# FROSTDOCK_SHELL_DLL=1 also selects the DLL block in version.rc.
target_compile_definitions(GlassShellCore PRIVATE FROSTDOCK_SHELL_DLL=1)

target_link_libraries(GlassShellCore PRIVATE
    dwmapi uiautomationcore ole32 oleaut32 user32 advapi32)

# ------------------------------------------------------------------------------------
# Target B: GlassStudio.exe  (iOS-style configurator; Phase 2 sources)
# Configured automatically as soon as the Phase 2 files exist, so Phase 1 builds cleanly.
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

    # Optional application manifest (DPI awareness, etc.) once it is added.
    if(EXISTS "${CMAKE_SOURCE_DIR}/resources/GlassStudio.manifest")
        target_sources(GlassStudio PRIVATE resources/GlassStudio.manifest)
    endif()

    set_target_properties(GlassStudio PROPERTIES OUTPUT_NAME "GlassStudio")
    frostdock_configure(GlassStudio)
    target_link_libraries(GlassStudio PRIVATE
        d2d1 dwrite dcomp d3d11 dxgi dwmapi shell32 advapi32 user32 gdi32 ole32 uuid)

    # Studio drops the DLL next to itself; keep both in one folder.
    add_dependencies(GlassStudio GlassShellCore)
else()
    message(STATUS "GlassStudio sources are not present yet (Phase 2) - building GlassShellCore only.")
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
