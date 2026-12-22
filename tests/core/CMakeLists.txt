function(feusz_add_test name)
    qt_add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE Feusz::core Qt6::Test)
    feusz_set_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endfunction()

feusz_add_test(test_pyrepr)
feusz_add_test(test_spec)
feusz_add_test(test_document)
feusz_add_test(test_vszio)
target_compile_definitions(test_vszio PRIVATE
    FEUSZ_TEST_DATA_DIR="${PROJECT_SOURCE_DIR}/tests/data")
feusz_add_test(test_golden)
target_compile_definitions(test_golden PRIVATE
    FEUSZ_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/tests/data/golden")
if(FEUSZ_WITH_PYTHON)
    feusz_use_python(test_golden)
    feusz_add_test(test_python)
    feusz_use_python(test_python)
endif()
feusz_add_test(test_preferences)
feusz_add_test(test_datapath)
feusz_add_test(test_datasets)
target_compile_definitions(test_datasets PRIVATE
    FEUSZ_DATA_CASES="${PROJECT_SOURCE_DIR}/tests/data/data_cases.txt"
    FEUSZ_SELFTEST_DIR="${PROJECT_SOURCE_DIR}/tests/data/selftests")
if(FEUSZ_WITH_HDF5)
    feusz_add_test(test_hdf5)
    target_link_libraries(test_hdf5 PRIVATE Feusz::hdf5)
    target_compile_definitions(test_hdf5 PRIVATE
        FEUSZ_SELFTEST_DIR="${PROJECT_SOURCE_DIR}/tests/data/selftests")
endif()
