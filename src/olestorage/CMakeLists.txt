#SPDX - License - Identifier : GPL - 3.0 - or -later
#How OLE stores Feusz plots : shared by the OLE server and Feusz, which
#puts plots on the clipboard as objects to embed(Windows only).
add_library(feusz_olestorage STATIC plotstorage.h plotstorage.cpp)
    add_library(Feusz::olestorage ALIAS feusz_olestorage)
        target_link_libraries(feusz_olestorage PUBLIC Qt6::Core ole32 uuid)
            target_include_directories(feusz_olestorage PUBLIC "${PROJECT_SOURCE_DIR}/src")
                feusz_set_warnings(feusz_olestorage)
