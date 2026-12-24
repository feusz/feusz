# SPDX-License-Identifier: GPL-3.0-or-later
qt_add_executable(test_ole test_ole.cpp)
target_link_libraries(test_ole PRIVATE Feusz::oleplot Qt6::Test)
feusz_set_warnings(test_ole)
feusz_register_test(test_ole)

qt_add_executable(test_native_ole test_native_ole.cpp)
target_link_libraries(test_native_ole PRIVATE feusz_oleserver Qt6::Test)
feusz_set_warnings(test_native_ole)
feusz_register_test(test_native_ole)

qt_add_executable(test_ole_clipboard test_ole_clipboard.cpp)
target_link_libraries(test_ole_clipboard PRIVATE feusz_oleserver Feusz::gui Qt6::Test)
feusz_set_warnings(test_ole_clipboard)
feusz_register_test(test_ole_clipboard)
