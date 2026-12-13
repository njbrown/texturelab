# Fence hand-off between the texture render worker and the views that sample
# its textures (see rendersync.h). Tiny and dependency-free so the nodegraph
# and viewer3d libraries can use it without linking the app core.
find_package(Qt6 COMPONENTS Gui OpenGL REQUIRED)
add_library(rendersync STATIC rendersync.cpp rendersync.h glformat.h)
target_link_libraries(rendersync PUBLIC Qt6::Gui Qt6::OpenGL)
target_include_directories(rendersync PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
