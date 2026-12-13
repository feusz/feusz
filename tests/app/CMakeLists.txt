qt_add_executable(test_gui_smoke test_gui_smoke.cpp)
target_link_libraries(test_gui_smoke PRIVATE Feusz::gui Qt6::Test)
feusz_set_warnings(test_gui_smoke)
# (one large file: a Debug build has more sections than MSVC's default
# object format holds, error C1128)
if(MSVC)
    target_compile_options(test_gui_smoke PRIVATE /bigobj)
endif()
if(FEUSZ_WITH_PYTHON)
    feusz_copy_python_dll(test_gui_smoke)
    target_compile_definitions(test_gui_smoke PRIVATE FEUSZ_WITH_PYTHON)
endif()
add_test(NAME test_gui_smoke COMMAND test_gui_smoke)
set_tests_properties(test_gui_smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_compile_definitions(test_gui_smoke PRIVATE
    FEUSZ_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/tests/data/golden"
    FEUSZ_SELFTEST_DIR="${PROJECT_SOURCE_DIR}/tests/data/selftests")

# The startup regression test launches the application (beside the test
# binary on Windows only, so it is given its path)
add_dependencies(test_gui_smoke feusz)
target_compile_definitions(test_gui_smoke PRIVATE FEUSZ_EXECUTABLE="$<TARGET_FILE:feusz>")

qt_add_executable(test_editlink test_editlink.cpp)
target_link_libraries(test_editlink PRIVATE Feusz::olelink Qt6::Test)
feusz_set_warnings(test_editlink)
add_test(NAME test_editlink COMMAND test_editlink)

qt_add_executable(test_batch test_batch.cpp)
target_link_libraries(test_batch PRIVATE Feusz::gui Qt6::Test)
feusz_set_warnings(test_batch)
if(FEUSZ_WITH_PYTHON)
    feusz_copy_python_dll(test_batch)
    target_compile_definitions(test_batch PRIVATE FEUSZ_WITH_PYTHON)
endif()
add_test(NAME test_batch COMMAND test_batch)
set_tests_properties(test_batch PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_compile_definitions(test_batch PRIVATE
    FEUSZ_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/tests/data/golden")
# --export is run with the application
add_dependencies(test_batch feusz)
target_compile_definitions(test_batch PRIVATE FEUSZ_EXECUTABLE="$<TARGET_FILE:feusz>")

qt_add_executable(test_translation test_translation.cpp)
target_link_libraries(test_translation PRIVATE Feusz::gui Qt6::Test)
feusz_set_warnings(test_translation)
if(FEUSZ_WITH_PYTHON)
    feusz_copy_python_dll(test_translation)
endif()
add_test(NAME test_translation COMMAND test_translation)
set_tests_properties(test_translation PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
