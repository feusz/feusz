# SPDX-License-Identifier: GPL-3.0-or-later
# Rendering (plan §5.6): display lists, QPainter replay, SVG writer, export.
# Depends on Qt Gui only, so it can run headless (no Widgets).
add_library(feusz_render STATIC
    displaylist.h displaylist.cpp
    painter.h painter.cpp
    svgwriter.h svgwriter.cpp
    emfwriter.h emfwriter.cpp
    style.h style.cpp
    text.h text.cpp textsymbols.inc
    axisticks.h axisticks.cpp
    numberformat.h
    axis.h axis.cpp
    plotters.h plotters.cpp
    clip.h clip.cpp
    beziers.h beziers.cpp
    errorbars.h errorbars.cpp
    colormap.h colormap.cpp colormaps.inc
    palette.h palette.cpp
    data2d.h data2d.cpp
    image.h image.cpp
    picture.h picture.cpp
    excerpt.h excerpt.cpp
    colorbar.h colorbar.cpp
    markers.h markers.cpp markershapes.inc
    barplot.h barplot.cpp
    boxplot.h boxplot.cpp
    fit.h fit.cpp
    peakmodel.h peakmodel.cpp
    functionplot.h functionplot.cpp
    histo.h histo.cpp
    implicit.h implicit.cpp
    contour.h contour.cpp
    contourtrace.h contourtrace.cpp
    nonorth.h nonorth.cpp
    key.h key.cpp
    shapes.h shapes.cpp
    textlabel.h
    textlabel.cpp
    controls.h
    controls.cpp
    picker.h picker.cpp
    vectorfield.h vectorfield.cpp
    xyplot.h xyplot.cpp
    renderer.h renderer.cpp
    export.h export.cpp
    recorder.h recorder.cpp
    axis3d.h axis3d.cpp
    plotters3d.h plotters3d.cpp
    scene3d.h scene3d.cpp
    # 3D scenes, ported from Veusz src/threed
    threed/mmaths.h threed/mmaths.cpp
    threed/properties.h
    threed/fragment.h threed/fragment.cpp
    threed/camera.h threed/camera.cpp
    threed/twod.h threed/twod.cpp
    threed/objects.h threed/objects.cpp
    threed/clipcontainer.h threed/clipcontainer.cpp
    threed/bsp.h threed/bsp.cpp
    threed/scene.h threed/scene.cpp
)
add_library(Feusz::render ALIAS feusz_render)
target_include_directories(feusz_render PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(feusz_render PUBLIC Feusz::core Qt6::Gui Qt6::Svg)
feusz_set_warnings(feusz_render)
