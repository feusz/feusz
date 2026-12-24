# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)

project(Feusz
    VERSION 0.0.5
    DESCRIPTION "Scientific plotting application (Veusz successor)"
    HOMEPAGE_URL "https://github.com/feusz/feusz"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Feusz uses no C++20 modules: skip CMake's module scan (an extra compiler
# run per source with Ninja, which compiler caches cannot reuse)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
# The static libraries (feusz_core, feusz_render, ...) are linked into the
# Python extension module, a shared object, so on Linux they must be
# position-independent. A Qt that asks for it (the official builds) makes
# its users so already; a distribution's Qt may not.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# No fused multiply-adds: Clang (macOS) contracts a*b+c into one rounding
# by default, GCC in ISO C++ mode and MSVC do not, so the last bits of
# results, which decide e.g. into how many pieces 3D lines are cut, would
# differ between platforms (and from Veusz)
if(NOT MSVC)
    add_compile_options(-ffp-contract=off)
endif()

option(FEUSZ_BUILD_APP "Build the Qt Widgets application" ON)
option(FEUSZ_BUILD_TESTS "Build the unit tests" ON)
option(FEUSZ_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(FEUSZ_WITH_PYTHON "Embed CPython (needed for documents that are Python programs)" ON)
option(FEUSZ_WITH_HDF5 "Read HDF5 files (Veusz ImportFileHDF5; needs the HDF5 C library)" ON)
option(FEUSZ_BUILD_PYMODULE "Build the feusz Python package (import feusz)" ON)
option(FEUSZ_BUILD_OLE "Build the OLE plot server feusz_ole (Windows only)" ON)

# Minimum supported Qt (D10: CI and releases track the latest stable Qt)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core)
if(FEUSZ_BUILD_APP)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Gui Network Widgets PrintSupport Svg)
endif()
if(FEUSZ_BUILD_TESTS)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    enable_testing()
    include(cmake/FeuszTests.cmake)
endif()

qt_standard_project_setup()

function(feusz_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(FEUSZ_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        # GCC warns of any reference-returning call given a temporary,
        # such as group(w, QStringLiteral("Border")), which returns a part
        # of `w` (GCC bug 107532). GCC 14 narrows the warning, but GCC 15
        # still gives it for every group() call in src/render.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE -Wno-dangling-reference)
        endif()
        if(FEUSZ_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

add_subdirectory(src/core)
if(FEUSZ_WITH_PYTHON)
    # D2: the API is exposed with nanobind; the interpreter is embedded
    # with the CPython C API. D17: the latest stable Python.
    find_package(Python 3.12 REQUIRED COMPONENTS Interpreter Development.Module Development.Embed)
    include(FetchContent)
    FetchContent_Declare(nanobind
        GIT_REPOSITORY https://github.com/wjakob/nanobind.git
        GIT_TAG v3.1.0
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(nanobind)
    if(NOT COMMAND nanobind_build_library)
        include("${nanobind_SOURCE_DIR}/cmake/nanobind-config.cmake")
    endif()
    add_subdirectory(src/python)
endif()
if(FEUSZ_BUILD_APP)
    add_subdirectory(src/render)
    add_subdirectory(src/olelink)
    if(WIN32)
        add_subdirectory(src/olestorage)
    endif()
    add_subdirectory(src/app)
    if(FEUSZ_WITH_PYTHON AND FEUSZ_BUILD_PYMODULE)
        add_subdirectory(src/pymodule)
    endif()
    if(WIN32 AND FEUSZ_BUILD_OLE)
        add_subdirectory(src/ole)
    endif()
    include(cmake/FeuszPackaging.cmake)
endif()
if(FEUSZ_BUILD_TESTS)
    add_subdirectory(tests/core)
    if(FEUSZ_BUILD_APP)
        add_subdirectory(tests/render)
        add_subdirectory(tests/app)
        if(FEUSZ_WITH_PYTHON AND FEUSZ_BUILD_PYMODULE)
            add_subdirectory(tests/python)
        endif()
        if(WIN32 AND FEUSZ_BUILD_OLE)
            add_subdirectory(tests/ole)
        endif()
    endif()
endif()
