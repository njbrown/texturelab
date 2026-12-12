# Zip fuzzing (spec M0 item 2 / §A8). The replay driver always builds; the
# libFuzzer binary needs clang and -DTEXTURELAB_BUILD_FUZZERS=ON.
add_library(zipinspect STATIC zipinspect.cpp zipinspect.h)
target_link_libraries(zipinspect PUBLIC miniz)
target_include_directories(zipinspect PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

option(TEXTURELAB_BUILD_FUZZERS "Build libFuzzer targets (clang only)" OFF)
add_executable(fuzz_zip fuzz_zip.cpp)
target_link_libraries(fuzz_zip PRIVATE zipinspect)
if(TEXTURELAB_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "TEXTURELAB_BUILD_FUZZERS needs clang")
    endif()
    target_compile_definitions(fuzz_zip PRIVATE TEXTURELAB_LIBFUZZER)
    target_compile_options(fuzz_zip PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_zip PRIVATE -fsanitize=fuzzer,address,undefined)
    target_compile_options(zipinspect PRIVATE -fsanitize=fuzzer-no-link,address,undefined)
    target_compile_options(miniz PRIVATE -fsanitize=fuzzer-no-link,address,undefined)
endif()
