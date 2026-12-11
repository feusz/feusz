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
# built with; FEUSZ_PYTHONHOME overrides it at run time.
execute_process(COMMAND "${Python_EXECUTABLE}" -c "import sys; print(sys.base_prefix, end='')"
    OUTPUT_VARIABLE FEUSZ_PYTHON_HOME)
file(TO_CMAKE_PATH "${FEUSZ_PYTHON_HOME}" FEUSZ_PYTHON_HOME)
target_compile_definitions(feusz_python PRIVATE FEUSZ_PYTHON_HOME="${FEUSZ_PYTHON_HOME}")

# Copy the Python DLL next to an executable (Windows has no rpath).
function(feusz_copy_python_dll target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${Python_RUNTIME_LIBRARY_DIRS}/python${Python_VERSION_MAJOR}${Python_VERSION_MINOR}.dll"
                "${Python_RUNTIME_LIBRARY_DIRS}/python${Python_VERSION_MAJOR}.dll"
                "$<TARGET_FILE_DIR:${target}>")
    endif()
endfunction()

function(feusz_use_python target)
    target_link_libraries(${target} PRIVATE Feusz::python Python::Python)
    target_compile_definitions(${target} PRIVATE FEUSZ_WITH_PYTHON)
    feusz_copy_python_dll(${target})
endfunction()
