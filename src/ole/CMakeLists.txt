# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit per-user registration only: feusz_ole -regserverperuser.
add_library(feusz_oleplot STATIC oleplot.h oleplot.cpp)
add_library(Feusz::oleplot ALIAS feusz_oleplot)
target_link_libraries(feusz_oleplot PUBLIC Feusz::olelink Feusz::olestorage Feusz::render Qt6::Widgets)
target_include_directories(feusz_oleplot PUBLIC "${PROJECT_SOURCE_DIR}/src")
feusz_set_warnings(feusz_oleplot)

add_library(feusz_oleserver STATIC nativeserver.h nativeserver.cpp)
target_link_libraries(feusz_oleserver PUBLIC Feusz::oleplot gdi32 shell32)
feusz_set_warnings(feusz_oleserver)
# (a GUI program: no console window when OLE starts it)
qt_add_executable(feusz_ole WIN32 main.cpp)
target_link_libraries(feusz_ole PRIVATE feusz_oleserver)
feusz_set_warnings(feusz_ole)
