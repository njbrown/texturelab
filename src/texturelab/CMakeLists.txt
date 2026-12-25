cmake_minimum_required(VERSION 3.10)

project(texturelab VERSION 0.5.0 LANGUAGES CXX)

# Release channel this build belongs to: "stable" or "beta". It is part of the
# build's identity, not of its version — the version above stays purely numeric,
# and the update checker asks this channel's feed (beta also hears of newer
# stables; the server decides that). Together with the git commit count and
# short hash (GetGitHash.cmake) it forms the identifier shown in-app and in
# artifact names, e.g. "0.4.0-beta-039faa9". The build and release workflows
# read these same two lines, so keep the set() on one line.
set(TEXTURELAB_CHANNEL "beta")
if(NOT TEXTURELAB_CHANNEL MATCHES "^(stable|beta)$")
    message(FATAL_ERROR "TEXTURELAB_CHANNEL must be stable or beta, got '${TEXTURELAB_CHANNEL}'")
endif()
# Display form for places with no room for the hash (Windows file properties).
set(TEXTURELAB_FULL_VERSION "${PROJECT_VERSION}-${TEXTURELAB_CHANNEL}")

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets OpenGL)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets OpenGLWidgets Network)
find_package(OpenGL REQUIRED)

set(LIBRARYV1
    ./libraries/v1/blend.cpp
    ./libraries/v1/brickgenerator.cpp
    ./libraries/v1/brightnesscontrast.cpp
    ./libraries/v1/cell.cpp
    ./libraries/v1/checkerboard.cpp
    ./libraries/v1/copy.cpp
    ./libraries/v1/color.cpp
    ./libraries/v1/directionalwarp.cpp
    ./libraries/v1/fractalnoise.cpp
    ./libraries/v1/gradient.cpp
    ./libraries/v1/gradientmap.cpp
    ./libraries/v1/heightshift.cpp
    ./libraries/v1/hexagon.cpp
    ./libraries/v1/invert.cpp
    ./libraries/v1/linecell.cpp
    ./libraries/v1/maprange.cpp
    ./libraries/v1/mask.cpp
    ./libraries/v1/mirror.cpp
    ./libraries/v1/normalmap.cpp
    ./libraries/v1/output.cpp
    ./libraries/v1/perlin3d.cpp
    ./libraries/v1/shapes.cpp
    ./libraries/v1/solidcell.cpp
    ./libraries/v1/splat.cpp
    ./libraries/v1/threshold.cpp
    ./libraries/v1/tile.cpp
    ./libraries/v1/transform2d.cpp
    ./libraries/v1/warp.cpp
    ./libraries/v1/wave.cpp
)

set(LIBRARYV2
    ./libraries/v2/advancesplatter.cpp
    ./libraries/v2/anisotropicblur.cpp
    ./libraries/v2/bevel.cpp
    ./libraries/v2/blur.cpp
    ./libraries/v2/capsule.cpp
    ./libraries/v2/cartesiantopolar.cpp
    ./libraries/v2/circularsplatter.cpp
    ./libraries/v2/clamp.cpp
    ./libraries/v2/combinenormals.cpp
    ./libraries/v2/directionalblur.cpp
    ./libraries/v2/directionalwarpv2.cpp
    ./libraries/v2/extractchannel.cpp
    ./libraries/v2/floodfill.cpp
    ./libraries/v2/floodfillsampler.cpp
    ./libraries/v2/floodfilltobbox.cpp
    ./libraries/v2/floodfilltocolor.cpp
    ./libraries/v2/floodfilltogradient.cpp
    ./libraries/v2/floodfilltorandomcolor.cpp
    ./libraries/v2/floodfilltorandomintensity.cpp
    ./libraries/v2/gradientdynamic.cpp
    ./libraries/v2/gradientnoise.cpp
    ./libraries/v2/gradientnoisefractalsum.cpp
    ./libraries/v2/grayscale.cpp
    ./libraries/v2/histogramscan.cpp
    ./libraries/v2/histogramselect.cpp
    ./libraries/v2/histogramshift.cpp
    ./libraries/v2/hsl.cpp
    ./libraries/v2/hslextract.cpp
    ./libraries/v2/imagenode.cpp
    ./libraries/v2/invertnormal.cpp
    ./libraries/v2/normalmapv2.cpp
    ./libraries/v2/polartocartesian.cpp
    ./libraries/v2/pow.cpp
    ./libraries/v2/quantize.cpp
    ./libraries/v2/rgbamerge.cpp
    ./libraries/v2/rgbashuffle.cpp
    ./libraries/v2/simplexnoisev2.cpp
    ./libraries/v2/skew.cpp
    ./libraries/v2/slopeblur.cpp
    ./libraries/v2/softflower.cpp
    ./libraries/v2/splatv2.cpp
    ./libraries/v2/star.cpp
    ./libraries/v2/stripes.cpp
    ./libraries/v2/tilesampler.cpp
    ./libraries/v2/transform2dv2.cpp
    ./libraries/v2/valuenoise.cpp
    ./libraries/v2/valuenoisefractalsum.cpp
    ./libraries/v2/warpv2.cpp
)

set(LIBRARYV3
    ./libraries/v3/ambientocclusion.cpp
    ./libraries/v3/bevelv2.cpp
    ./libraries/v3/curvenode.cpp
    ./libraries/v3/curvature.cpp
    ./libraries/v3/maskedblur.cpp
    ./libraries/v3/rays.cpp
    ./libraries/v3/swirl.cpp
    ./libraries/v3/floodfillv2.cpp
    ./libraries/v3/floodfillv2tocolor.cpp
    ./libraries/v3/floodfillv2torandomcolor.cpp
    ./libraries/v3/floodfillv2torandomintensity.cpp
    ./libraries/v3/floodfillv2tobbox.cpp
    ./libraries/v3/floodfillv2togradient.cpp
    ./libraries/v3/floodfillv2sampler.cpp
    # Phase 1 — Filters / Color
    ./libraries/v3/blendv3.cpp
    ./libraries/v3/edgedetect.cpp
    ./libraries/v3/highpass.cpp
    ./libraries/v3/emboss.cpp
    ./libraries/v3/vibrance.cpp
    ./libraries/v3/colortomask.cpp
    ./libraries/v3/setalpha.cpp
    ./libraries/v3/toongradient.cpp
    ./libraries/v3/autolevels.cpp
    # Phase 2 — Generators
    ./libraries/v3/bricks2.cpp
    ./libraries/v3/directionalscratches.cpp
    ./libraries/v3/roughgrain.cpp
    ./libraries/v3/voronoifractal.cpp
    ./libraries/v3/truchet.cpp
    ./libraries/v3/fbmdomainwarp.cpp
    ./libraries/v3/perlinnoise.cpp
    ./libraries/v3/perlinnoise3d.cpp
    ./libraries/v3/cellv3.cpp
    ./libraries/v3/linecellv3.cpp
    ./libraries/v3/solidcellv3.cpp
    # Phase 3 — Multi-pass
    ./libraries/v3/blurhq.cpp
    ./libraries/v3/distancetransform.cpp
    ./libraries/v3/spread.cpp
    ./libraries/v3/fastao.cpp
    ./libraries/v3/heightblend.cpp
    ./libraries/v3/atlas2x2.cpp
    ./libraries/v3/makeittile.cpp
    ./libraries/v3/normalmapv3.cpp
)

set(LIBRARYV4
    ./libraries/v4/bevelv4.cpp
    ./libraries/v4/directionalscratchesv4.cpp
    ./libraries/v4/distancetransformv4.cpp
    ./libraries/v4/maprangev4.cpp
    ./libraries/v4/strands.cpp
    ./libraries/v4/stripesv4.cpp
    ./libraries/v4/tilesamplerv4.cpp
)

# Everything that loads, saves and renders a texture without a window: the
# document model, the node libraries and the GL renderer. The app links it, and
# so do the tests and texturelab-render (tools/), which is why it's separate.
# The zip layer of the .tlab reader: plain C++ and miniz, so the libFuzzer
# target (tests/fuzz) can link it without Qt.
add_library(zipguard STATIC ./package/zipguard.h ./package/zipguard.cpp)
target_link_libraries(zipguard PUBLIC miniz)
target_include_directories(zipguard PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

set(CORE_SOURCES
    ./exporter.h
    ./exporter.cpp
    ./clipboard.h
    ./clipboard.cpp
    ./package/assetstore.h
    ./package/assetstore.cpp
    ./package/tlab.h
    ./package/tlab.cpp
    ./document.h
    ./document.cpp
    ./scene.h
    ./scene.cpp
    ./shadertexture.h
    ./shadertexture.cpp
    ./shaderconvert.h
    ./shaderconvert.cpp
    ./shaderpreview.h
    ./shaderpreview.cpp
    ./textureinstancenode.h
    ./textureinstancenode.cpp
    ./exportnames.h
    ./exportnames.cpp
    ./undo/documentcommands.h
    ./undo/documentcommands.cpp
    ./undo/extracttexturecommand.h
    ./undo/extracttexturecommand.cpp
    ./telemetry.h
    ./telemetry.cpp
    ./systeminfo.h
    ./systeminfo.cpp
    ./utils.h
    ./jsonutils.h
    ./curve.h
    ./curve.cpp
    ./models.h
    ./models.cpp
    ./project.h
    ./project.cpp
    ./props.h
    ./props.cpp
    ./variables.h
    ./variables.cpp
    ./libraries/libv2.h
    ./libraries/libv3.h
    ./libraries/libv4.h
    ./libraries/library.h
    ./libraries/library.cpp
    ./libraries/libversion.h
    ./libraries/libversion.cpp
    ./libraries/libraryversionmigrator.h
    ./libraries/libraryversionmigrator.cpp
    ./graphinputnode.h
    ./graphinputnode.cpp
    ./graphics/rendergraph.h
    ./graphics/texturerenderer.h
    ./graphics/texturerenderer.cpp
    ./graphics/texturerenderer_instances.cpp
    ./graphics/renderutil.h
    ./graphics/noderenderer.h
    ./graphics/noderenderer.cpp
    ./graphics/renderworker.h
    ./graphics/renderworker.cpp
    ./shaders/glslvalidator.h
    ./shaders/glslvalidator.cpp
    ${LIBRARYV1}
    ${LIBRARYV2}
    ${LIBRARYV3}
    ${LIBRARYV4}
)

set(PROJECT_SOURCES
        ./main.cpp
        ./graphnodes.h
        ./graphnodes.cpp
        ./widgets/shader/codeeditor.h
        ./widgets/shader/codeeditor.cpp
        ./widgets/shader/findbar.h
        ./widgets/shader/findbar.cpp
        ./widgets/shader/glslhighlighter.h
        ./widgets/shader/glslhighlighter.cpp
        ./widgets/shader/shadereditorwidget.h
        ./widgets/shader/shadereditorwidget.cpp
        ./widgets/shader/problemswidget.h
        ./widgets/shader/problemswidget.cpp
        ./widgets/shader/shaderinterfacewidget.h
        ./widgets/shader/shaderinterfacewidget.cpp
        ./catalogservice.h
        ./catalogservice.cpp
        ./launcher/launcherwindow.h
        ./launcher/launcherwindow.cpp
        ./launcher/texturelistmodel.h
        ./launcher/texturelistmodel.cpp
        ./launcher/texturecarddelegate.h
        ./launcher/texturecarddelegate.cpp
        ./launcher/texturerowdelegate.h
        ./launcher/texturerowdelegate.cpp
        ./launcher/launcherformat.h
        ./launcher/launcherformat.cpp
        ./update/versioncompare.h
        ./update/versioncompare.cpp
        ./update/updatechecker.h
        ./update/updatechecker.cpp
        ./mainwindow.cpp
        ./mainwindow.h
        ./layouts/layoutmanager.h
        ./layouts/layoutmanager.cpp
        ./widgets/graphwidget.h
        ./widgets/graphwidget.cpp
        ./widgets/projectpanel.h
        ./widgets/projectpanel.cpp
        ./widgets/librarywidget.h
        ./widgets/librarywidget.cpp
        ./widgets/nodesearchpopup.h
        ./widgets/nodesearchpopup.cpp
        ./widgets/properties/propertieswidget.h
        ./widgets/properties/propertieswidget.cpp
        ./widgets/properties/sceneproperties.cpp
        ./widgets/properties/propwidgets.h
        ./widgets/properties/propwidgets.cpp
        ./widgets/themedicon.h
        ./widgets/themedicon.cpp
        ./widgets/variables/variableswidget.h
        ./widgets/variables/variableswidget.cpp
        ./widgets/properties/curvepropwidget.h
        ./widgets/properties/curvepropwidget.cpp
        ./widgets/properties/accordionwidget.h
        ./widgets/properties/accordionwidget.cpp
        ./widgets/view2dwidget.h
        ./widgets/view2dwidget.cpp
        ./widgets/toast.h
        ./widgets/scenepanel.h
        ./widgets/scenepanel.cpp
        ./widgets/renderpanel.h
        ./widgets/renderpanel.cpp
        ./widgets/toast.cpp
        ./widgets/view3dwidget.h
        ./widgets/view3dwidget.cpp
        ./undo/undocommands.h
        ./undo/undocommandids.h
        ./undo/addnodecommand.h
        ./undo/addnodecommand.cpp
        ./undo/deleteitemscommand.h
        ./undo/deleteitemscommand.cpp
        ./undo/convertshadercommand.h
        ./undo/convertshadercommand.cpp
        ./undo/addconnectioncommand.h
        ./undo/addconnectioncommand.cpp
        ./undo/removeconnectioncommand.h
        ./undo/removeconnectioncommand.cpp
        ./undo/cleanupinstancecommand.h
        ./undo/cleanupinstancecommand.cpp
        ./undo/moveitemscommand.h
        ./undo/moveitemscommand.cpp
        ./undo/propertychangecommand.h
        ./undo/propertychangecommand.cpp
        ./undo/projectsettingcommand.h
        ./undo/projectsettingcommand.cpp
        ./undo/randomseedchangecommand.h
        ./undo/randomseedchangecommand.cpp
        ./undo/addframecommand.h
        ./undo/addframecommand.cpp
        ./undo/addcommentcommand.h
        ./undo/addcommentcommand.cpp
        ./undo/editframecommand.h
        ./undo/editframecommand.cpp
        ./undo/editcommentcommand.h
        ./undo/editcommentcommand.cpp
        ./undo/pastecommand.h
        ./undo/pastecommand.cpp
        ./undo/texturechannelassigncommand.h
        ./undo/texturechannelassigncommand.cpp
        ./undo/variableschangecommand.h
        ./undo/variableschangecommand.cpp
        ./widgets/aboutdialog.h
        ./widgets/aboutdialog.cpp
        ./widgets/crashconsentdialog.h
        ./widgets/crashconsentdialog.cpp
        ./widgets/exportdialog.h
        ./widgets/exportdialog.cpp
)

set(PROJECT_RESOURCES
    ./assets.qrc
    ${CMAKE_SOURCE_DIR}/resources/theme.qrc)

# Platform application icons. The runtime window icon is set separately in
# main.cpp (QApplication::setWindowIcon); these give the built artifact its icon.
set(APP_ICON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../icons)
if(WIN32)
    # Embedded into the .exe via a resource script (icon + VERSIONINFO).
    configure_file(texturelab.rc.in ${CMAKE_CURRENT_BINARY_DIR}/texturelab.rc @ONLY)
    list(APPEND PROJECT_RESOURCES ${CMAKE_CURRENT_BINARY_DIR}/texturelab.rc)
elseif(APPLE)
    # Copied into TextureLab.app/Contents/Resources and named in Info.plist
    # through MACOSX_BUNDLE_ICON_FILE below.
    set(APP_ICON_MACOS ${APP_ICON_DIR}/logo.icns)
    set_source_files_properties(${APP_ICON_MACOS} PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources)
    list(APPEND PROJECT_RESOURCES ${APP_ICON_MACOS})
endif()

add_library(texturelab_core STATIC ${CORE_SOURCES})
target_link_libraries(texturelab_core PUBLIC
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::OpenGL
    OpenGL::GL
    colorpicker
    viewer3d
    rendersync
    sentry
    glslang::glslang
    glslang::glslang-default-resource-limits
    miniz
    zipguard
    mikktspace
)
target_include_directories(texturelab_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
    ../colorpicker
    ../viewer3d
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(texturelab
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
        ${PROJECT_RESOURCES}
    )
else()
    add_executable(texturelab
        ${PROJECT_SOURCES}
        ${PROJECT_RESOURCES}
    )
endif()

# note: openglwidgets is qt6 only
target_link_libraries(texturelab PRIVATE texturelab_core
                                         Qt${QT_VERSION_MAJOR}::Widgets
                                         Qt${QT_VERSION_MAJOR}::Network
                                         Qt${QT_VERSION_MAJOR}::OpenGL
                                         Qt${QT_VERSION_MAJOR}::OpenGLWidgets
                                         OpenGL::GL
                                         qtadvanceddocking-qt6
                                         theme
                                         nodegraph
                                         viewer3d
                                         colorpicker
                                         catalog
                                         sentry
                                         )
                                         
target_include_directories(texturelab PUBLIC
                            ../ads/src
                            ../theme
                            ../nodegraph
                            ../viewer3d
                            ../colorpicker
                            )
# DSN is empty by default for local builds (Sentry init becomes a no-op)
if(NOT DEFINED TEXTURELAB_SENTRY_DSN)
    set(TEXTURELAB_SENTRY_DSN "")
endif()

# Sentry environment: release.yml builds are "production", build.yml CI builds
# pass "nightly", anything else defaults to "development".
if(NOT DEFINED TEXTURELAB_SENTRY_ENVIRONMENT)
    set(TEXTURELAB_SENTRY_ENVIRONMENT "development")
endif()

# Compiles in the --sentry-crash-test flag (deliberate null deref to verify
# symbolication). Only build.yml's sentry_crash_test dispatch turns this on;
# it must never be in a shipped binary.
option(TEXTURELAB_CRASH_TEST_HOOK "Compile in the --sentry-crash-test flag" OFF)
if(TEXTURELAB_CRASH_TEST_HOOK)
    target_compile_definitions(texturelab PRIVATE TEXTURELAB_CRASH_TEST_HOOK)
endif()

target_compile_definitions(texturelab_core PUBLIC
    TEXTURELAB_VERSION="${PROJECT_VERSION}"
    TEXTURELAB_CHANNEL="${TEXTURELAB_CHANNEL}"
    TEXTURELAB_SENTRY_DSN="${TEXTURELAB_SENTRY_DSN}"
    TEXTURELAB_SENTRY_ENVIRONMENT="${TEXTURELAB_SENTRY_ENVIRONMENT}"
    # Absolute path to the theme source files, so `--dev-theme` can live-reload
    # colors/QSS from disk without a rebuild. Dev convenience only.
    TEXTURELAB_SOURCE_RESOURCES="${CMAKE_SOURCE_DIR}/resources"
    # Debug builds auto-enable theme hot-reload (no --dev-theme flag needed);
    # override at runtime with --no-dev-theme.
    $<$<CONFIG:Debug>:TEXTURELAB_DEV_BUILD>
)

# Generate version.h (git hash + commit count) at every build, not just configure time
add_custom_target(texturelab_version
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        -DBINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/GetGitHash.cmake"
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/version.h"
    COMMENT "Generating version.h"
)
add_dependencies(texturelab_core texturelab_version)
add_dependencies(texturelab texturelab_version)
target_include_directories(texturelab PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# MSVC: deterministically emit a PDB and embed a CodeView record in the exe, in
# every config (incl. Release). Without the CodeView record the shipped exe has
# no debug_id, so Sentry cannot match any PDB to a crash minidump ("Unknown
# function" frames). Attaching to the target is reliable; injecting /Zi + /DEBUG
# via CMAKE_*_FLAGS_RELEASE on the command line was not (VS generator + Qt).
if(MSVC)
    target_compile_options(texturelab PRIVATE /Zi)
    target_link_options(texturelab PRIVATE /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO)
endif()

# Copy crashpad_handler next to the executable so handler_path resolves at runtime
if(TARGET crashpad_handler)
    add_custom_command(TARGET texturelab POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:crashpad_handler>
            $<TARGET_FILE_DIR:texturelab>
        COMMENT "Copying crashpad_handler next to texturelab"
    )
endif()

set_target_properties(texturelab PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER io.texturelab.app
    MACOSX_BUNDLE_ICON_FILE logo.icns
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)


install(TARGETS texturelab
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})

# Linux executables carry no icon; desktops look it up through the .desktop
# entry's Icon= name in the hicolor theme.
if(UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(FILES ${CMAKE_SOURCE_DIR}/packaging/linux/texturelab.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES ${APP_ICON_DIR}/logo.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        RENAME texturelab.svg)
    install(FILES ${APP_ICON_DIR}/logo.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps
        RENAME texturelab.png)
endif()

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(texturelab)
endif()

# Headless renderer: .texture in, PNGs out. For the desktop/web parity check
# and golden images (scripts/parity.sh). Not shipped.
add_executable(texturelab-render tools/render_main.cpp)
target_link_libraries(texturelab-render PRIVATE texturelab_core)
