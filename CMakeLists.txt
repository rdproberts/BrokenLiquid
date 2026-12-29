cmake_minimum_required(VERSION 3.27)

# The Linux triplet needs the target system libraries before project() runs vcpkg.
if(VCPKG_TARGET_TRIPLET STREQUAL "arm64-linux-rel" AND NOT DEFINED ENV{BL_ARM64_SYSROOT})
    set(ENV{BL_ARM64_SYSROOT} "${CMAKE_CURRENT_SOURCE_DIR}/.toolchain/arm64/sysroot")
endif()

project(BrokenLiquid
    VERSION 0.9.0
    DESCRIPTION "Free, local, parametric 3D CAD"
    HOMEPAGE_URL "https://github.com/rdproberts/BrokenLiquid"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(BL_BUILD_TESTS  "Build unit tests"              ON)
option(BL_BUILD_SPIKES "Build Phase 0 spike programs"  ON)
option(BL_BUILD_BENCH  "Build the benchmark runner"    ON)
option(BL_ASAN         "Build with AddressSanitizer (PLAN.md 11.4, preset asan)" OFF)

# --- Dependencies (provided by vcpkg, see vcpkg.json) ------------------------------------------
if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
    set(_bl_sysroot "$ENV{BL_ARM64_SYSROOT}/usr")
    list(APPEND CMAKE_PREFIX_PATH "${_bl_sysroot}")
    add_link_options("-Wl,-rpath-link,${_bl_sysroot}/lib/aarch64-linux-gnu")
endif()
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets Network Svg Concurrent PrintSupport)
# QZipReader/QZipWriter (QtCore private API) for the .blpart container (ADR 0008).
find_package(Qt6 REQUIRED COMPONENTS CorePrivate)
find_package(OpenCASCADE CONFIG REQUIRED)
find_package(Freetype REQUIRED) # OCCT's own; the sketch text reads letter outlines with it
find_package(Eigen3 CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
# Scripts (PLAN.md 6.11). Not debug: there is only the release Python.
if(CMAKE_CROSSCOMPILING)
    # vcpkg supplies target headers and libraries. Only the host can run the packer.
    find_program(Python_EXECUTABLE NAMES python python3
        PATHS "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/python3" NO_DEFAULT_PATH REQUIRED)
endif()
find_package(Python 3.12 COMPONENTS Interpreter Development.Embed REQUIRED)
find_package(pybind11 CONFIG REQUIRED)

qt_standard_project_setup()

# --- Build id (short git hash, or "dev") ----------------------------------------------------------
set(BL_BUILD_ID "dev")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE _bl_git_hash OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_bl_git_hash)
        set(BL_BUILD_ID ${_bl_git_hash})
    endif()
endif()

# --- Common compile options -----------------------------------------------------------------------
add_library(bl_options INTERFACE)
add_library(bl::options ALIAS bl_options)
if(MSVC)
    target_compile_options(bl_options INTERFACE
        /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /MP
        /external:anglebrackets /external:W0
        /wd4251)  # DLL-interface warnings from third-party headers
    target_compile_definitions(bl_options INTERFACE NOMINMAX _USE_MATH_DEFINES UNICODE _UNICODE)
else()
    # Aggregates are made with some of their members named: the rest keep their defaults.
    target_compile_options(bl_options INTERFACE -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
    if(APPLE)
        # Apple's compiler joins a * b + c into one step, which rounds differently from the PC builds
        # (as cmake/ports/opencascade): the same model has to give the same numbers and drawings.
        target_compile_options(bl_options INTERFACE -ffp-contract=off)
    endif()
    # The headers of the libraries vcpkg built are theirs: no warnings from them (/external:anglebrackets
    # on Windows). A folder given with -isystem as well as -I is searched as a system one.
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        target_compile_options(bl_options INTERFACE
            "SHELL:-isystem ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include"
            "SHELL:-isystem ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include/opencascade")
    endif()
endif()

# Release: optimised across files, with symbols kept beside the programs to read crash dumps with.
if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Release")
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    add_compile_options(/Zi)
    add_link_options(/DEBUG:FULL /OPT:REF /OPT:ICF)
endif()

# AddressSanitizer: every target of this project is instrumented; the dependencies (DLLs) are not,
# which is supported, and their allocations still go through the sanitizer's checked heap.
if(BL_ASAN)
    if(MSVC)
        get_filename_component(_bl_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(_bl_asan_runtime "${_bl_cl_dir}/clang_rt.asan_dynamic-x86_64.dll")
        if(NOT EXISTS "${_bl_asan_runtime}")
            message(FATAL_ERROR "BL_ASAN needs the \"C++ AddressSanitizer\" component of Visual Studio "
                "(Visual Studio Installer > Modify > Individual components); ${_bl_asan_runtime} is missing.")
        endif()
        add_compile_options(/fsanitize=address)
        add_link_options(/INCREMENTAL:NO) # incremental linking and the sanitizer do not mix
        # The runtime next to the programs, so they also run outside a developer shell.
        file(COPY "${_bl_asan_runtime}" DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    else()
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
    endif()
endif()

# OCCT: imported targets carry their include dirs in recent versions; add the variable as a fallback.
add_library(bl_occt INTERFACE)
add_library(bl::occt ALIAS bl_occt)
target_link_libraries(bl_occt INTERFACE ${OpenCASCADE_LIBRARIES})
target_include_directories(bl_occt SYSTEM INTERFACE ${OpenCASCADE_INCLUDE_DIR})

add_subdirectory(src)
add_subdirectory(bench) # the benchmark models are always built: the app's --bench mode uses them

if(BL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(BL_BUILD_SPIKES)
    add_subdirectory(spikes)
endif()

# Run by hand, see tools/make_icons.cpp.
add_executable(make_icons EXCLUDE_FROM_ALL tools/make_icons.cpp)
target_link_libraries(make_icons PRIVATE bl::options Qt6::Gui Qt6::Svg)
