# SPDX-License-Identifier: GPL-3.0-or-later
nanobind_build_library(nanobind-static)
# nanobind's headers are not built with Feusz' warning flags
set_target_properties(nanobind-static PROPERTIES SYSTEM ON)

add_library(feusz_python STATIC
    runtime.h runtime.cpp
)
add_library(Feusz::python ALIAS feusz_python)
# Python::Module only: the feusz extension (src/pymodule) must not link
# libpython, which on Linux and macOS the Python importing it may not have
# (it is built into the interpreter); programs that embed Python add
# Python::Python (feusz_use_python, feusz_gui).
target_link_libraries(feusz_python PUBLIC Feusz::core PRIVATE nanobind-static Python::Module)
feusz_set_warnings(feusz_python)
qt_add_resources(feusz_python "feusz_python_driver"
    PREFIX "/feusz/python"
    FILES driver.py datasetplugin.py plugin_field.py plugin_formatting.py nodes.py
          toolsplugin.py)

# Development builds find the standard library of the Python they were
# built with; FEUSZ_PYTHONHOME overrides it at run time. Packages with their
# own Python (FEUSZ_BUNDLE_PYTHON) do not have that folder's name in them: it
# is the build machine's, where anyone might put something on another.
execute_process(COMMAND "${Python_EXECUTABLE}" -I -X utf8 -c
    "import sys; print(sys.base_prefix, end='')"
    OUTPUT_VARIABLE FEUSZ_PYTHON_HOME ENCODING UTF-8 COMMAND_ERROR_IS_FATAL ANY)
file(TO_CMAKE_PATH "${FEUSZ_PYTHON_HOME}" FEUSZ_PYTHON_HOME)
set(FEUSZ_PYTHON_HOME "${FEUSZ_PYTHON_HOME}" PARENT_SCOPE) # (cmake/FeuszTests.cmake)
message(STATUS "Feusz embedded Python ${Python_VERSION}: ${FEUSZ_PYTHON_HOME}")
# The extension can be built in an isolated wheel build without numpy.
# Tests also use the embedded interpreter, which sees the base installation.
if(FEUSZ_BUILD_TESTS OR FEUSZ_BUNDLE_PYTHON)
    if(FEUSZ_BUILD_TESTS)
        set(FEUSZ_PYTHON_CHECK_MODE tests)
    else()
        set(FEUSZ_PYTHON_CHECK_MODE package)
    endif()
    execute_process(COMMAND "${Python_EXECUTABLE}" -I -c [=[
import subprocess, sys
import numpy
print(numpy.__version__)
if sys.argv[1] == "tests" and sys.prefix != sys.base_prefix:
    # A venv's packages are invisible to PyConfig_InitIsolatedConfig.
    subprocess.run([sys._base_executable, "-I", "-c", "import numpy"], check=True)
]=] "${FEUSZ_PYTHON_CHECK_MODE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE numpy_version
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_VARIABLE reason)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Cannot import numpy with ${Python_EXECUTABLE} -I. "
                "Install numpy in the selected Python (also in the base installation "
                "${FEUSZ_PYTHON_HOME} for tests) or select another Python_EXECUTABLE.\n${reason}")
    endif()
    message(STATUS "Feusz numpy: ${numpy_version}")
endif()
if(NOT FEUSZ_BUNDLE_PYTHON)
    target_compile_definitions(feusz_python PRIVATE FEUSZ_PYTHON_HOME="${FEUSZ_PYTHON_HOME}")
endif()

# (Python_RUNTIME_LIBRARY_DIRS may name several directories)
function(feusz_find_python_dll result name)
    foreach(dir IN LISTS Python_RUNTIME_LIBRARY_DIRS)
        if(EXISTS "${dir}/${name}")
            set(${result} "${dir}/${name}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "${name} not found in: ${Python_RUNTIME_LIBRARY_DIRS}")
endfunction()

# Copy the Python DLL next to an executable (Windows has no rpath).
# qt_standard_project_setup() puts every executable in one directory
# (CMAKE_RUNTIME_OUTPUT_DIRECTORY) on Windows: one target copies the DLLs
# there, once, and the executables depend on it. (A copy after linking each
# of them raced in parallel builds: one copy read the DLL while another
# wrote it, "permission denied".)
function(feusz_copy_python_dll target)
    if(NOT WIN32)
        return()
    endif()
    feusz_find_python_dll(versioned "python${Python_VERSION_MAJOR}${Python_VERSION_MINOR}.dll")
    feusz_find_python_dll(stable "python${Python_VERSION_MAJOR}.dll")
    set(dlls "${versioned}" "${stable}")
    if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
        # (each executable in its own directory: no copies to race)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${dlls} "$<TARGET_FILE_DIR:${target}>")
        return()
    endif()
    if(NOT TARGET feusz_python_dlls)
        # (multi-configuration generators put executables in a directory
        # per configuration below it)
        get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
        set(dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
        if(multi)
            string(APPEND dir "/$<CONFIG>")
        endif()
        add_custom_target(feusz_python_dlls
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${dlls} "${dir}"
            VERBATIM)
    endif()
    add_dependencies(${target} feusz_python_dlls)
endfunction()

function(feusz_use_python target)
    target_link_libraries(${target} PRIVATE Feusz::python Python::Python)
    target_compile_definitions(${target} PRIVATE FEUSZ_WITH_PYTHON)
    feusz_copy_python_dll(${target})
endfunction()
