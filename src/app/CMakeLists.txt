# SPDX-License-Identifier: GPL-3.0-or-later
# GUI components as a library so tests can drive them offscreen.
add_library(feusz_gui STATIC
    mainwindow.h mainwindow.cpp mainwindow_bars.cpp
    plotdatadialog.h plotdatadialog.cpp
    commandsearch.h commandsearch.cpp
    documentsession.h documentsession.cpp
    widgettreemodel.h widgettreemodel.cpp
    propertyeditor.h propertyeditor.cpp
    pageview.h pageview.cpp
    databrowser.h databrowser.cpp
    partspane.h partspane.cpp
    variablespane.h variablespane.cpp
    functionspane.h functionspane.cpp
    valuemenu.h valuemenu.cpp
    datasetpicker.h datasetpicker.cpp
    historyview.h historyview.cpp
    datacreatedialog.h datacreatedialog.cpp
    datacreate2ddialog.h datacreate2ddialog.cpp
    histodatadialog.h histodatadialog.cpp
    filterdialog.h filterdialog.cpp
    plugindialog.h plugindialog.cpp
    pluginfields.h pluginfields.cpp
    analysispane.h analysispane.cpp
    reloaddialog.h reloaddialog.cpp
    capturedialog.h capturedialog.cpp
    customdialog.h customdialog.cpp
    palettedialog.h palettedialog.cpp
    recentfilesbutton.h recentfilesbutton.cpp
    exportdialog.h exportdialog.cpp
    backgroundwork.h backgroundwork.cpp
    stylesheetdialog.h stylesheetdialog.cpp
    fullscreenview.h fullscreenview.cpp
    preferencesdialog.h preferencesdialog.cpp
    tutorial.h tutorial.cpp
    uicolors.h uicolors.cpp
    shortcutsdialog.h shortcutsdialog.cpp
    textformat.h textformat.cpp
    imageclipboard.h imageclipboard.cpp
    dataeditor.h dataeditor.cpp
    tabletext.h tabletext.cpp
    dialoghistory.h dialoghistory.cpp
    importdialog.h importdialog.cpp
    importtreemodel.h importtreemodel.cpp
    settingicons.h settingicons.cpp
    icons.h icons.cpp insertgroups.h insertgroups.cpp
    updatecheck.h updatecheck.cpp
    aboutdialog.h aboutdialog.cpp
    oleclipboard.h oleclipboard.cpp
    batch.h batch.cpp
    fileopen.h fileopen.cpp
    translation.h translation.cpp
    spectexts.cpp
)
add_library(Feusz::gui ALIAS feusz_gui)
target_include_directories(feusz_gui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(feusz_gui PUBLIC Feusz::core Feusz::render Feusz::olelink Qt6::Gui Qt6::Network Qt6::Widgets
                                        Qt6::PrintSupport Qt6::Svg)
feusz_set_warnings(feusz_gui)
if(WIN32)
    target_link_libraries(feusz_gui PUBLIC Feusz::olestorage)
endif()
# Veusz' icons (icons/LICENSE-icons), read as SVG by Qt's icon engine
file(GLOB feusz_icons RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/icons/*.svg")
qt_add_resources(feusz_gui "feusz_icons" PREFIX "/" FILES ${feusz_icons})
# Feusz' own application icon (provisional)
qt_add_resources(feusz_gui "feusz_appicon" PREFIX "/" FILES appicon/feusz.svg)
# the licence and those of what Feusz includes, shown by Help > About
file(GLOB feusz_licenses CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/LICENSES/*.txt")
qt_add_resources(feusz_gui "feusz_license" PREFIX "/" BASE "${PROJECT_SOURCE_DIR}"
                 FILES "${PROJECT_SOURCE_DIR}/LICENSE"
                       "${PROJECT_SOURCE_DIR}/THIRD_PARTY_LICENSES.md"
                       "${PROJECT_SOURCE_DIR}/src/app/icons/LICENSE-icons" ${feusz_licenses})
target_compile_definitions(feusz_gui PRIVATE FEUSZ_HOMEPAGE_URL="${PROJECT_HOMEPAGE_URL}")
# Veusz' check for a newer version: the project's latest GitHub release;
# packagers may turn it off (Veusz disableVersionChecks)
string(REPLACE "https://github.com/" "https://api.github.com/repos/" feusz_update_default
       "${PROJECT_HOMEPAGE_URL}/releases/latest")
set(FEUSZ_UPDATE_URL "${feusz_update_default}" CACHE STRING
    "Where Feusz looks for a newer release (GitHub's latest-release API)")
option(FEUSZ_DISABLE_VERSION_CHECK "Never look online for a newer Feusz release" OFF)
target_compile_definitions(feusz_gui PRIVATE FEUSZ_UPDATE_URL="${FEUSZ_UPDATE_URL}")
if(FEUSZ_DISABLE_VERSION_CHECK)
    target_compile_definitions(feusz_gui PRIVATE FEUSZ_DISABLE_VERSION_CHECK)
endif()
if(FEUSZ_WITH_PYTHON)
    target_link_libraries(feusz_gui PUBLIC Feusz::python Python::Python)
    target_sources(feusz_gui PRIVATE consolewindow.h consolewindow.cpp)
    target_compile_definitions(feusz_gui PRIVATE FEUSZ_WITH_PYTHON)
endif()

qt_add_executable(feusz WIN32 MACOSX_BUNDLE main.cpp)
target_link_libraries(feusz PRIVATE Feusz::gui)
target_compile_definitions(feusz PRIVATE FEUSZ_VERSION="${PROJECT_VERSION}")
feusz_set_warnings(feusz)
if(FEUSZ_WITH_PYTHON)
    feusz_copy_python_dll(feusz)
endif()

set_target_properties(feusz PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME "Feusz"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.feusz.Feusz"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
)

# (installed by cmake/FeuszPackaging.cmake)

# Translations (plan §8.1): translations/feusz_<language>.ts, Veusz'
# translations carried over by tools/translations/import_veusz.py, built
# into Feusz as :/i18n/feusz_<language>.qm when Qt's Linguist tools are
# installed (update them with the update_translations target)
find_package(Qt6 QUIET COMPONENTS LinguistTools)
if(Qt6LinguistTools_FOUND)
    set(feusz_languages de_DE fr_FR it_IT ja pt_BR ru_RU zh_CN)
    set(feusz_ts_files "")
    foreach(language IN LISTS feusz_languages)
        list(APPEND feusz_ts_files "${PROJECT_SOURCE_DIR}/translations/feusz_${language}.ts")
    endforeach()
    qt_add_translations(TARGETS feusz_gui SOURCE_TARGETS feusz_gui TS_FILES ${feusz_ts_files}
                        RESOURCE_PREFIX "/i18n"
                        LUPDATE_OPTIONS -locations none -no-obsolete)
else()
    message(STATUS "Qt Linguist tools not found: Feusz is built without its translations")
endif()
