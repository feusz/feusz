# `import feusz` from the Python Feusz was built with (plan D4 ②)
add_test(NAME test_pymodule
    COMMAND "${Python_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_pymodule.py")
set_tests_properties(test_pymodule PROPERTIES
    ENVIRONMENT "PYTHONPATH=${CMAKE_BINARY_DIR}/python;QT_QPA_PLATFORM=offscreen"
    DEPENDS feusz_pymodule)
