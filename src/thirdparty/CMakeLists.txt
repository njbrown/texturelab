# Vendored third-party code. Each directory is an unmodified upstream copy;
# see the README in each for its version and licence.

# miniz: zip reading/writing for the .tlab package (spec Part A, M1).
add_library(miniz STATIC miniz/miniz.c)
target_include_directories(miniz PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/miniz)
set_target_properties(miniz PROPERTIES LINKER_LANGUAGE C POSITION_INDEPENDENT_CODE ON)
# miniz's zip64/large-file paths use fseeko/ftello.
if(NOT MSVC)
    target_compile_definitions(miniz PRIVATE _LARGEFILE64_SOURCE=1)
endif()

# MikkTSpace: tangent generation for meshes without tangents (spec Part C,
# M7). The standard every baker uses, so normal maps line up.
add_library(mikktspace STATIC mikktspace/mikktspace.c)
target_include_directories(mikktspace PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/mikktspace)
set_target_properties(mikktspace PROPERTIES LINKER_LANGUAGE C POSITION_INDEPENDENT_CODE ON)
