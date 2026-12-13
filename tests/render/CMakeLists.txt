qt_add_executable(test_render test_render.cpp veuszcompare.h veuszcompare.cpp)
target_link_libraries(test_render PRIVATE Feusz::render Qt6::Test)
target_compile_definitions(test_render PRIVATE
    FEUSZ_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/tests/data/golden"
    FEUSZ_SELFTEST_DIR="${PROJECT_SOURCE_DIR}/tests/data/selftests")
# Qt SVG only reads Feusz's SVG back in tests (plan §5.6)
find_package(Qt6 6.8 QUIET OPTIONAL_COMPONENTS Svg)
if(TARGET Qt6::Svg)
    target_link_libraries(test_render PRIVATE Qt6::Svg)
    target_compile_definitions(test_render PRIVATE FEUSZ_HAVE_QTSVG)
endif()
feusz_set_warnings(test_render)
if(FEUSZ_WITH_PYTHON)
    feusz_use_python(test_render)
endif()
add_test(NAME test_render COMMAND test_render)
set_tests_properties(test_render PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# plan §7.5: the copied part of a document
qt_add_executable(test_excerpt test_excerpt.cpp)
target_link_libraries(test_excerpt PRIVATE Feusz::render Qt6::Test)
target_compile_definitions(test_excerpt PRIVATE
    FEUSZ_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/tests/data/golden")
feusz_set_warnings(test_excerpt)
add_test(NAME test_excerpt COMMAND test_excerpt)
set_tests_properties(test_excerpt PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# review 9eb892f #15: performance budgets (FEUSZ_SKIP_PERF skips the timings)
qt_add_executable(test_perf test_perf.cpp)
target_link_libraries(test_perf PRIVATE Feusz::render Qt6::Test)
feusz_set_warnings(test_perf)
# the budgets are for optimised code: a Debug build reports its timings
# without failing on them
target_compile_definitions(test_perf PRIVATE $<$<CONFIG:Debug>:FEUSZ_PERF_UNOPTIMIZED>)
add_test(NAME test_perf COMMAND test_perf)
set_tests_properties(test_perf PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS perf)
