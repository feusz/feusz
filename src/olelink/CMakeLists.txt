#SPDX - License - Identifier : GPL - 3.0 - or -later
#How the OLE server and the Feusz editing one of its plots talk(a local
#socket); not tied to Windows, so Feusz builds it everywhere.
add_library(feusz_olelink STATIC editlink.h editlink.cpp)
    add_library(Feusz::olelink ALIAS feusz_olelink)
        target_link_libraries(feusz_olelink PUBLIC Qt6::Core Qt6::Network)
            target_include_directories(feusz_olelink PUBLIC "${PROJECT_SOURCE_DIR}/src")
                feusz_set_warnings(feusz_olelink)
