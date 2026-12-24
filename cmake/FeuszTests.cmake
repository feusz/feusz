# SPDX-License-Identifier: GPL-3.0-or-later
# Register either a Qt Test executable or a Python test script.
function(feusz_register_test name)
    set(env "QT_QPA_PLATFORM=offscreen" "PYTHONHOME=")
    if(FEUSZ_BUNDLE_PYTHON)
        # (such a build knows no Python but the one installed with it)
        list(APPEND env "FEUSZ_PYTHONHOME=${FEUSZ_PYTHON_HOME}")
    else()
        list(APPEND env "FEUSZ_PYTHONHOME=")
    endif()
    if(WIN32)
        # Keep tests and the applications they launch out of the user's profile.
        set(profile "${CMAKE_BINARY_DIR}/Testing/profiles/${name}")
        file(MAKE_DIRECTORY "${profile}/AppData/Local" "${profile}/AppData/Roaming")
        list(APPEND env "USERPROFILE=${profile}" "LOCALAPPDATA=${profile}/AppData/Local"
                        "APPDATA=${profile}/AppData/Roaming")
    endif()
    if(TARGET ${name})
        # Windows GUI executables may have no stdout even under CTest.
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/Testing/Qt")
        add_test(NAME ${name} COMMAND ${name} -o -,txt
                 -o "${CMAKE_BINARY_DIR}/Testing/Qt/${name}.txt,txt")
    else()
        add_test(NAME ${name} COMMAND "${Python_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/${name}.py")
        list(APPEND env "PYTHONPATH=${CMAKE_BINARY_DIR}/python" "PYTHONNOUSERSITE=1")
    endif()
    if(WIN32)
        if(CMAKE_VERSION VERSION_LESS 3.22)
            # CMake 3.21 predates ENVIRONMENT_MODIFICATION.
            string(REPLACE ";" "\\;" old_path "$ENV{PATH}")
            list(APPEND env "PATH=$<TARGET_FILE_DIR:Qt6::Core>\\;${old_path}")
        else()
            set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION
                                 "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
        endif()
    endif()
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "${env}")
endfunction()
