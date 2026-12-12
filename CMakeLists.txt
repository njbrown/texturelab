cmake_minimum_required(VERSION 3.10)

# Workspace root. The app's version lives in src/texturelab/CMakeLists.txt.
project(texturelab_workspace LANGUAGES C CXX)

# sentry-native (Crashpad backend for out-of-process crash capture)
include(FetchContent)
FetchContent_Declare(
  sentry
  GIT_REPOSITORY https://github.com/getsentry/sentry-native.git
  GIT_TAG        0.7.20
)
set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
if(WIN32)
  set(SENTRY_BACKEND "crashpad" CACHE STRING "" FORCE)
  set(SENTRY_TRANSPORT "winhttp" CACHE STRING "" FORCE)
elseif(APPLE)
  # Crashpad: out-of-process minidumps with full thread stacks (symbolicated via
  # the uploaded dSYM), same as Win/Linux. The inproc backend delivered crashes
  # but with no stack frames on Apple Silicon, so reports were unsymbolicatable.
  set(SENTRY_BACKEND "crashpad" CACHE STRING "" FORCE)
  set(SENTRY_TRANSPORT "curl" CACHE STRING "" FORCE)
else()
  set(SENTRY_BACKEND "crashpad" CACHE STRING "" FORCE)
  set(SENTRY_TRANSPORT "curl" CACHE STRING "" FORCE)
endif()
FetchContent_MakeAvailable(sentry)

# glslang: GLSL front end, to validate user shaders against the WebGL2 limits
# before the driver sees them (spec Part B). Front end only: no SPIR-V
# optimizer, HLSL, tools or tests.
FetchContent_Declare(
  glslang
  GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
  GIT_TAG        16.7.0
  GIT_SHALLOW    TRUE
)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_PCH OFF CACHE BOOL "" FORCE)
set(ALLOW_EXTERNAL_SPIRV_TOOLS OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glslang)

# Vendored: miniz (zip), mikktspace (tangents)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/thirdparty)

# Find Qt6 with GuiPrivate before adding subdirectories that need it
find_package(Qt6 COMPONENTS Core Gui Widgets REQUIRED)

# GuiPrivate is needed for ADS on Qt6 (for qpa/qplatformnativeinterface.h)
if(Qt6_VERSION VERSION_GREATER_EQUAL "6.0.0")
    find_package(Qt6 COMPONENTS GuiPrivate QUIET)
endif()

# Advanced Docking System (build as static library)
set(BUILD_STATIC ON CACHE BOOL "Build ADS as static library" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "Don't build ADS examples" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/ads)
# set_target_properties(qtadvanceddocking-qt6 PROPERTIES BUILD_STATIC TRUE)

# Theme / design-token system (single source of truth for colors, QSS, palette)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/theme)

# Launcher data layer (index.db + thumbs.db). Headless, no widgets.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/catalog)

# Render worker <-> views fence hand-off (used by nodegraph, viewer3d, app)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/rendersync)

# Node Graph
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/nodegraph)

# 3D Viewer
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/viewer3d)

# 3D Viewer
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/colorpicker)

# Main App
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/texturelab)

# Unit tests (QtTest). Off in release builds; enable with -DTEXTURELAB_BUILD_TESTS=ON.
option(TEXTURELAB_BUILD_TESTS "Build the unit test suite" ON)
if(TEXTURELAB_BUILD_TESTS)
    find_package(Qt6 COMPONENTS Test QUIET)
    if(Qt6Test_FOUND)
        enable_testing()
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/tests)
    else()
        message(STATUS "Qt6 Test module not found — skipping unit tests")
    endif()
endif()

