# SPDX-License-Identifier: GPL-3.0-or-later
# Installing Feusz as a program that runs on its own (plan §11): the
# install components "app" and (with FEUSZ_BUNDLE_PYTHON) "bundled_python",
# `cmake --install build --component app --prefix <dir>` and the same for
# bundled_python, give
#   Windows  bin/feusz.exe, feusz_ole.exe, Qt (windeployqt), HDF5, Python
#            and the C++ runtime's DLLs, bin/python (with FEUSZ_BUNDLE_PYTHON),
#            bin/examples, LICENSE, THIRD_PARTY_LICENSES.md,
#            LICENSES and README.md
#   macOS    feusz.app (macdeployqt), Contents/Resources/python and examples
#   Linux    bin/feusz, lib/feusz/python, share/feusz/examples, the desktop
#            entry, file types and icon;
#            linuxdeploy adds Qt and the libraries and makes the AppImage
#            (.github/workflows/release.yml)
# The wheel (component "python", pyproject.toml) is separate.

option(FEUSZ_BUNDLE_PYTHON
       "Install the Python standard library and numpy with Feusz (for releases)" OFF)

include(GNUInstallDirs)

install(TARGETS feusz COMPONENT app
        BUNDLE DESTINATION .
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET feusz_ole)
    install(TARGETS feusz_ole COMPONENT app RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# Feusz' licence and those of what it includes (GPL-3.0 §4 and §6)
if(WIN32)
    set(feusz_doc_dest .)
elseif(APPLE)
    set(feusz_doc_dest feusz.app/Contents/Resources)
else()
    set(feusz_doc_dest ${CMAKE_INSTALL_DOCDIR})
endif()
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_LICENSES.md"
              "${PROJECT_SOURCE_DIR}/README.md"
        DESTINATION ${feusz_doc_dest} COMPONENT app)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/LICENSES" DESTINATION ${feusz_doc_dest} COMPONENT app)
install(FILES "${PROJECT_SOURCE_DIR}/src/app/icons/LICENSE-icons"
        DESTINATION ${feusz_doc_dest}/LICENSES RENAME icons.txt COMPONENT app)

# Veusz' example documents (Help > Example documents; app/fileopen.h
# exampleDirectory()), with their data. FDR_example is left out: its data
# file (FDR_sample_data.csv, 2 MB) is not in Feusz' sources.
if(WIN32)
    set(feusz_examples_dest ${CMAKE_INSTALL_BINDIR}/examples)
elseif(APPLE)
    set(feusz_examples_dest feusz.app/Contents/Resources/examples)
else()
    set(feusz_examples_dest ${CMAKE_INSTALL_DATADIR}/feusz/examples)
endif()
file(GLOB feusz_examples
     "${PROJECT_SOURCE_DIR}/tests/data/golden/*.vsz"
     "${PROJECT_SOURCE_DIR}/tests/data/golden/*.csv"
     "${PROJECT_SOURCE_DIR}/tests/data/golden/*.dat")
list(FILTER feusz_examples EXCLUDE REGEX "/FDR_example\.vsz$")
install(FILES ${feusz_examples} DESTINATION ${feusz_examples_dest} COMPONENT app)

# Qt's libraries and plugins (Qt's deployment tools; Feusz' translations
# are built in, Qt's own are deployed for its dialogs)
# (Windows: not the C++ runtime's installer, whose DLLs are installed
# beside Feusz below, nor Mesa's software OpenGL: Feusz draws with QPainter)
set(feusz_deploy_options "")
if(WIN32)
    set(feusz_deploy_options DEPLOY_TOOL_OPTIONS --no-compiler-runtime --no-opengl-sw)
endif()
# (Linux: linuxdeploy's Qt plugin, which also makes the AppImage, does it)
if(WIN32 OR APPLE)
    qt_generate_deploy_app_script(TARGET feusz OUTPUT_SCRIPT feusz_qt_deploy
                                  NO_UNSUPPORTED_PLATFORM_ERROR ${feusz_deploy_options})
    install(SCRIPT "${feusz_qt_deploy}" COMPONENT app)
endif()

if(WIN32)
    # the DLLs Feusz links other than Qt's (HDF5 and its filters from vcpkg,
    # Python), found where the build found them; not Windows' own
    set(feusz_dll_dirs "${Python_RUNTIME_LIBRARY_DIRS}")
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        list(APPEND feusz_dll_dirs "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    endif()
    set(feusz_dll_dirs_quoted "")
    foreach(dir IN LISTS feusz_dll_dirs)
        # (forward slashes: backslashes would be escapes in install(CODE))
        string(REPLACE "\\" "/" dir "${dir}")
        string(APPEND feusz_dll_dirs_quoted " \"${dir}\"")
    endforeach()
    set(feusz_executables "\"$<TARGET_FILE:feusz>\"")
    if(TARGET feusz_ole)
        string(APPEND feusz_executables " \"$<TARGET_FILE:feusz_ole>\"")
    endif()
    install(CODE "
        file(GET_RUNTIME_DEPENDENCIES
             EXECUTABLES ${feusz_executables}
             RESOLVED_DEPENDENCIES_VAR feusz_deps
             UNRESOLVED_DEPENDENCIES_VAR feusz_unresolved
             DIRECTORIES ${feusz_dll_dirs_quoted}
             PRE_EXCLUDE_REGEXES \"^api-ms-\" \"^ext-ms-\" \"^[Qq]t6\"
             POST_EXCLUDE_REGEXES \"[Ss]ystem32\" \"[Ww]in[Ss]x[Ss]\")
        # (a package without them would not start)
        if(feusz_unresolved)
            message(FATAL_ERROR \"DLLs not found: \${feusz_unresolved}\")
        endif()
        foreach(dll IN LISTS feusz_deps)
            file(INSTALL \"\${dll}\" DESTINATION \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\")
        endforeach()
        " COMPONENT app)
    # the C++ runtime (vcruntime, msvcp)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${CMAKE_INSTALL_BINDIR})
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT app)
    include(InstallRequiredSystemLibraries)
elseif(UNIX AND NOT APPLE)
    install(FILES "${PROJECT_SOURCE_DIR}/packaging/linux/io.github.feusz.Feusz.desktop"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications COMPONENT app)
    install(FILES "${PROJECT_SOURCE_DIR}/packaging/linux/io.github.feusz.Feusz.xml"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages COMPONENT app)
    install(FILES "${PROJECT_SOURCE_DIR}/src/app/appicon/feusz.svg"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
            RENAME io.github.feusz.Feusz.svg COMPONENT app)
endif()

# The Python Feusz embeds (plan D17): its standard library and numpy,
# where Feusz looks for them (python::bundledPythonHome())
if(FEUSZ_BUNDLE_PYTHON)
    if(NOT FEUSZ_WITH_PYTHON)
        message(FATAL_ERROR "FEUSZ_BUNDLE_PYTHON needs FEUSZ_WITH_PYTHON")
    endif()
    if(WIN32)
        set(feusz_python_dest "${CMAKE_INSTALL_BINDIR}/python")
    elseif(APPLE)
        set(feusz_python_dest "feusz.app/Contents/Resources/python")
    else()
        # (lib, not CMAKE_INSTALL_LIBDIR: lib/<multiarch> on Debian with
        # the prefix /usr; python::bundledPythonHome() looks in ../lib)
        set(feusz_python_dest "lib/feusz/python")
    endif()
    # (forward slashes: a Windows path given as -DPython_EXECUTABLE, e.g.
    # C:\hostedtoolcache\..., would be read as escapes in install(CODE))
    string(REPLACE "\\" "/" feusz_python_exe "${Python_EXECUTABLE}")
    install(CODE "
        execute_process(
            COMMAND \"${feusz_python_exe}\" -I
                    \"${PROJECT_SOURCE_DIR}/tools/packaging/bundle_python.py\"
                    \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${feusz_python_dest}\"
                    --python-version ${Python_VERSION_MAJOR}.${Python_VERSION_MINOR}
            RESULT_VARIABLE feusz_result)
        if(NOT feusz_result EQUAL 0)
            message(FATAL_ERROR \"Could not bundle Python\")
        endif()
        " COMPONENT bundled_python)
    if(WIN32)
        # (python3.dll: extension modules built for the stable ABI)
        feusz_find_python_dll(feusz_stable_dll "python${Python_VERSION_MAJOR}.dll")
        install(FILES "${feusz_stable_dll}"
                DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT bundled_python)
    endif()
endif()
