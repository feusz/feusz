# SPDX-License-Identifier: GPL-3.0-or-later
# feusz._core and the feusz package (plan D4 ②; a Phase B prototype of the
# wheel, built with scikit-build-core as plan §5 says)
nanobind_add_module(feusz_pymodule NB_STATIC module.cpp)
set_target_properties(feusz_pymodule PROPERTIES
    OUTPUT_NAME _core
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/python/feusz"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/python/feusz")
foreach(config ${CMAKE_CONFIGURATION_TYPES})
    string(TOUPPER ${config} c)
    set_target_properties(feusz_pymodule PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY_${c} "${CMAKE_BINARY_DIR}/python/feusz"
        RUNTIME_OUTPUT_DIRECTORY_${c} "${CMAKE_BINARY_DIR}/python/feusz")
endforeach()
target_link_libraries(feusz_pymodule PRIVATE Feusz::render Feusz::python Qt6::Gui)
target_compile_definitions(feusz_pymodule PRIVATE FEUSZ_VERSION="${PROJECT_VERSION}")
feusz_set_warnings(feusz_pymodule)

# the package beside it; in a development build, where Qt's DLLs are
set(FEUSZ_PACKAGE_FILES feusz/__init__.py feusz/embed.py)
foreach(f ${FEUSZ_PACKAGE_FILES})
    configure_file(${f} "${CMAKE_BINARY_DIR}/python/${f}" COPYONLY)
endforeach()
if(WIN32)
    get_target_property(_qtcorefile Qt6::Core IMPORTED_LOCATION_RELEASE)
    if(NOT _qtcorefile)
        get_target_property(_qtcorefile Qt6::Core IMPORTED_LOCATION)
    endif()
    get_filename_component(_qtbin "${_qtcorefile}" DIRECTORY)
    file(WRITE "${CMAKE_BINARY_DIR}/python/feusz/_paths.py"
        "# Written by CMake for this build: where its DLLs are\n"
        "dll_dirs = [r\"${_qtbin}\", r\"${CMAKE_BINARY_DIR}\"]\n")
endif()

# The wheel (only this component, not the application) holds Qt (owner's
# decision: a Qt built with a library infix, e.g. Qt6Core_feusz.dll, so
# that it never meets PyQt's or PySide's Qt in one process) and its
# plugins. On Windows the DLLs the extension needs are copied beside it;
# on Linux and macOS auditwheel and delocate do that.
if(SKBUILD)
    option(FEUSZ_WHEEL_REQUIRE_QT_INFIX "Refuse to build a wheel with a Qt without a library infix"
        OFF)
    # (Qt6Core_feusz.dll, libQt6Core_feusz.so.6, or on macOS a framework's
    # QtCore_feusz. What cannot be told has none.)
    set(_qtcorename "")
    foreach(property IMPORTED_LOCATION_RELEASE IMPORTED_LOCATION_RELWITHDEBINFO
            IMPORTED_LOCATION)
        get_target_property(_qtcore Qt6::Core ${property})
        if(_qtcore)
            get_filename_component(_qtcorename "${_qtcore}" NAME_WE)
            break()
        endif()
    endforeach()
    if(NOT _qtcorename MATCHES "^(lib)?Qt6?Core_[A-Za-z0-9_]+$")
        set(_msg "this Qt has no library infix: the wheel cannot be imported together with "
                 "PyQt or PySide (build Qt with -qtlibinfix, see tools/wheel)")
        if(FEUSZ_WHEEL_REQUIRE_QT_INFIX)
            message(FATAL_ERROR ${_msg})
        endif()
        message(WARNING ${_msg})
    endif()

    if(WIN32)
        set(_dirs "${_qtbin}" "${CMAKE_BINARY_DIR}/python/feusz")
        if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
            list(APPEND _dirs "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
        endif()
        install(TARGETS feusz_pymodule
            RUNTIME_DEPENDENCIES
                DIRECTORIES ${_dirs}
                # (never Python's own DLL, nor the C runtime Python ships;
                # the C++ runtime is taken, as Python has none)
                PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-" "^[Pp][Yy][Tt][Hh][Oo][Nn][0-9]*\\."
                    "^[Vv][Cc][Rr][Uu][Nn][Tt][Ii][Mm][Ee]"
                POST_EXCLUDE_REGEXES "[Ss]ystem32"
                POST_INCLUDE_REGEXES "[Mm][Ss][Vv][Cc][Pp]140[_0-9A-Za-z]*\\.[Dd][Ll][Ll]$"
            LIBRARY DESTINATION feusz COMPONENT python
            RUNTIME DESTINATION feusz COMPONENT python)
    else()
        install(TARGETS feusz_pymodule LIBRARY DESTINATION feusz COMPONENT python)
    endif()
    install(FILES ${FEUSZ_PACKAGE_FILES} DESTINATION feusz COMPONENT python)
    # Qt's plugins: drawing on a screen or none, and image formats
    foreach(plugin QWindowsIntegrationPlugin QCocoaIntegrationPlugin QXcbIntegrationPlugin
            QWaylandIntegrationPlugin QOffscreenIntegrationPlugin)
        if(TARGET Qt6::${plugin})
            install(FILES $<TARGET_FILE:Qt6::${plugin}> DESTINATION feusz/plugins/platforms
                COMPONENT python)
        endif()
    endforeach()
    foreach(plugin QJpegPlugin QGifPlugin QICOPlugin QSvgPlugin QTiffPlugin QWebpPlugin)
        if(TARGET Qt6::${plugin})
            install(FILES $<TARGET_FILE:Qt6::${plugin}> DESTINATION feusz/plugins/imageformats
                COMPONENT python)
        endif()
    endforeach()
endif()
