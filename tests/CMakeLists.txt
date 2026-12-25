cmake_minimum_required(VERSION 3.10)

# QtTest rather than gtest or catch2: Qt is already a hard dependency, so this
# adds no third-party code to vendor, update, or explain.

set(CMAKE_AUTOMOC ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Test Gui Network)

# Each test file becomes its own binary, so one crashing suite can't take the
# others' results with it.
function(texturelab_add_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE
        catalog
        Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Test
    )
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endfunction()

texturelab_add_test(tst_database)
texturelab_add_test(tst_catalogindex)
texturelab_add_test(tst_thumbnailcache)
# QImage/QPixmap round-trip needs the GUI module.
target_link_libraries(tst_thumbnailcache PRIVATE Qt${QT_VERSION_MAJOR}::Gui)

# Update version ordering: pure QtCore, so it compiles straight into a test.
texturelab_add_test(tst_versioncompare)
target_sources(tst_versioncompare PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/update/versioncompare.cpp)
target_include_directories(tst_versioncompare PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/update)

# Which server gets asked, and on which channel. Needs Network (the checker
# owns a QNetworkAccessManager) but makes no request.
texturelab_add_test(tst_updateendpoint)
target_sources(tst_updateendpoint PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/update/updatechecker.cpp
    ${CMAKE_SOURCE_DIR}/src/texturelab/update/versioncompare.cpp)
target_include_directories(tst_updateendpoint PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/update
    ${CMAKE_SOURCE_DIR}/src/texturelab)
target_link_libraries(tst_updateendpoint PRIVATE Qt${QT_VERSION_MAJOR}::Network)
# The launcher's model is deliberately free of app dependencies — Qt plus the
# catalog and nothing else — so its .cpp can be compiled straight into a test
# without dragging in the node graph or an OpenGL context.
texturelab_add_test(tst_texturelistmodel)
target_sources(tst_texturelistmodel PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/launcher/texturelistmodel.cpp)
target_include_directories(tst_texturelistmodel PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/launcher)
target_link_libraries(tst_texturelistmodel PRIVATE Qt${QT_VERSION_MAJOR}::Gui)

# Loose types in old project files: numbers as strings, ints as floats.
# Header-only, so the test just includes it.
texturelab_add_test(tst_jsonutils)
target_include_directories(tst_jsonutils PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab)

# Texture variables: format round trip, tolerant loading, compatibility.
# Compiles the model straight in, with props and their value types.
texturelab_add_test(tst_variables)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS OpenGL)
target_sources(tst_variables PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/variables.cpp
    ${CMAKE_SOURCE_DIR}/src/texturelab/props.cpp
    ${CMAKE_SOURCE_DIR}/src/texturelab/package/assetstore.cpp
    ${CMAKE_SOURCE_DIR}/src/texturelab/curve.cpp
    ${CMAKE_SOURCE_DIR}/src/colorpicker/gradient.cpp)
target_include_directories(tst_variables PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab
    ${CMAKE_SOURCE_DIR}/src/viewer3d
    ${CMAKE_SOURCE_DIR}/src/colorpicker)
# The asset store loads models (viewer3d's meshdata).
target_link_libraries(tst_variables PRIVATE
    Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::OpenGL viewer3d)

# Load/save round trips over the fixture corpus, and keeping what a newer
# version wrote (unknown nodes, props and keys). Links the app's core library.
texturelab_add_test(tst_project)
target_link_libraries(tst_project PRIVATE texturelab_core)
target_compile_definitions(tst_project PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    TEXTURELAB_ASSETS_DIR="${CMAKE_SOURCE_DIR}/public/assets")

# The .tlab package (M1): legacy import, refusals, assets, round trips.
texturelab_add_test(tst_package)
target_link_libraries(tst_package PRIVATE texturelab_core)
target_compile_definitions(tst_package PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    TEXTURELAB_ASSETS_DIR="${CMAKE_SOURCE_DIR}/public/assets")

# The GLB loader (M7): node transforms, merged primitives, MikkTSpace.
texturelab_add_test(tst_meshdata)
target_link_libraries(tst_meshdata PRIVATE viewer3d Qt${QT_VERSION_MAJOR}::Gui)
target_include_directories(tst_meshdata PRIVATE ${CMAKE_SOURCE_DIR}/src/viewer3d)
target_compile_definitions(tst_meshdata PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# Multi-texture documents (M2): commands, assets, saving N textures, export names.
texturelab_add_test(tst_document)
target_link_libraries(tst_document PRIVATE texturelab_core)
target_compile_definitions(tst_document PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# Shader textures (spec Part B): interface, diagnostics, @texture nodes.
texturelab_add_test(tst_shadertexture)
target_link_libraries(tst_shadertexture PRIVATE texturelab_core)
target_compile_definitions(tst_shadertexture PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
# Gradients from sampled colours, and the colours under a path on the screen.
texturelab_add_test(tst_gradient)
target_link_libraries(tst_gradient PRIVATE colorpicker Qt${QT_VERSION_MAJOR}::Widgets)
target_include_directories(tst_gradient PRIVATE ${CMAKE_SOURCE_DIR}/src/colorpicker)

# The node graph's items: who owns whom.
texturelab_add_test(tst_nodegraph)
target_link_libraries(tst_nodegraph PRIVATE nodegraph Qt${QT_VERSION_MAJOR}::Widgets)
target_include_directories(tst_nodegraph PRIVATE ${CMAKE_SOURCE_DIR}/src/nodegraph)

# M0 dependencies (miniz, mikktspace, glslang): built, linked, and working.
texturelab_add_test(tst_dependencies)
target_link_libraries(tst_dependencies PRIVATE texturelab_core)

# Zip fuzz harness (tests/fuzz) and adversarial zips through it.
add_subdirectory(fuzz)
texturelab_add_test(tst_zipfuzz)
target_link_libraries(tst_zipfuzz PRIVATE zipguard)

# The renderer on a real GL context: retire list and render fences.
texturelab_add_test(tst_renderer)
target_link_libraries(tst_renderer PRIVATE texturelab_core)
target_compile_definitions(tst_renderer PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    TEXTURELAB_ASSETS_DIR="${CMAKE_SOURCE_DIR}/public/assets")
# Real GL: use the session's display (xvfb in CI), not the offscreen platform.
set_tests_properties(tst_renderer PROPERTIES ENVIRONMENT "")

# The 3D view's offscreen pipeline, on real GL like tst_renderer.
texturelab_add_test(tst_viewer3d)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS OpenGLWidgets Widgets)
target_include_directories(tst_viewer3d PRIVATE ${CMAKE_SOURCE_DIR}/src/viewer3d)
target_link_libraries(tst_viewer3d PRIVATE viewer3d
    Qt${QT_VERSION_MAJOR}::OpenGLWidgets Qt${QT_VERSION_MAJOR}::Widgets)
target_compile_definitions(tst_viewer3d PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
set_tests_properties(tst_viewer3d PROPERTIES ENVIRONMENT "")

# Editing layouts on a real (offscreen) ADS dock manager.
texturelab_add_test(tst_layoutmanager)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
target_sources(tst_layoutmanager PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab/layouts/layoutmanager.cpp)
target_include_directories(tst_layoutmanager PRIVATE
    ${CMAKE_SOURCE_DIR}/src/texturelab
    ${CMAKE_SOURCE_DIR}/src/ads/src)
target_link_libraries(tst_layoutmanager PRIVATE
    qtadvanceddocking-qt6 Qt${QT_VERSION_MAJOR}::Widgets)

# Old graphs open through the library version migrator before any node is
# built: which type names move, which settings keep the old look.
texturelab_add_test(tst_libraryversionmigrator)
target_link_libraries(tst_libraryversionmigrator PRIVATE texturelab_core)
target_compile_definitions(tst_libraryversionmigrator PRIVATE
    TEXTURELAB_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
