# SPDX-License-Identifier: GPL-3.0-or-later
add_library(feusz_core STATIC
    error.h
    spec.h spec.cpp
    pyrepr.h pyrepr.cpp
    setting.h setting.cpp
    widget.h widget.cpp
    document.h document.cpp
    operations.h operations.cpp
    binding.h binding.cpp
    commandinterface.h commandinterface.cpp
    vszreader.h vszreader.cpp
    vszwriter.h vszwriter.cpp
    pngembed.h pngembed.cpp
    dataset.h dataset.cpp
    datasetedit.h datasetedit.cpp
    datapath.h datapath.cpp
    datasetrename.h datasetrename.cpp
    pastedata.h pastedata.cpp
    dates.h dates.cpp
    numberformat.h numberformat.cpp
    parts.h parts.cpp
    analysis.h analysis.cpp
    curves.h curves.cpp
    simpleread.h simpleread.cpp
    capture.h capture.cpp
    linkedfile.h linkedfile.cpp
    reload.h reload.cpp
    preferences.h preferences.cpp
    clipboard.h clipboard.cpp
    importplugins.h importplugins.cpp
    inflate.h inflate.cpp
    arrayshape.h
    arrayimport.h arrayimport.cpp
    readfits.h readfits.cpp
    readhdf5.h readhdf5.cpp writehdf5.cpp hdf5util.h
    importtree.h
    readcsv.h readcsv.cpp
    derived.h derived.cpp
    expression.h expression.cpp
    customs.h
)
add_library(Feusz::core ALIAS feusz_core)

# The Veusz compatibility contract, extracted from the reference
# implementation by tools/spec_extract (see docs/plan, principle 1).
qt_add_resources(feusz_core "feusz_spec"
    PREFIX "/feusz/spec"
    BASE "${PROJECT_SOURCE_DIR}/spec"
    FILES "${PROJECT_SOURCE_DIR}/spec/veusz-4.2.1.json"
          "${PROJECT_SOURCE_DIR}/spec/feusz-extensions.json"
)

target_include_directories(feusz_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(feusz_core PUBLIC Qt6::Core)

# Veusz' HDF5 import (h5py there) uses the HDF5 C library: HDF5's own CMake
# package (as vcpkg installs it, see vcpkg.json), else CMake's FindHDF5
# (e.g. a system package). Feusz::hdf5 is the library, for the tests too.
if(FEUSZ_WITH_HDF5)
    add_library(feusz_hdf5 INTERFACE)
    add_library(Feusz::hdf5 ALIAS feusz_hdf5)
    find_package(hdf5 CONFIG QUIET)
    if(TARGET hdf5::hdf5-shared)
        target_link_libraries(feusz_hdf5 INTERFACE hdf5::hdf5-shared)
    elseif(TARGET hdf5::hdf5-static)
        target_link_libraries(feusz_hdf5 INTERFACE hdf5::hdf5-static)
    else()
        find_package(HDF5 COMPONENTS C)
        if(NOT HDF5_FOUND)
            message(FATAL_ERROR "The HDF5 library was not found. Build with vcpkg (see README.md) "
                                "or a system HDF5 package, or set -DFEUSZ_WITH_HDF5=OFF.")
        endif()
        target_link_libraries(feusz_hdf5 INTERFACE HDF5::HDF5)
    endif()
    target_compile_definitions(feusz_hdf5 INTERFACE FEUSZ_HAVE_HDF5)
    target_link_libraries(feusz_core PRIVATE feusz_hdf5)
endif()
feusz_set_warnings(feusz_core)
