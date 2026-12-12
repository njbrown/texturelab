// Fuzz target for the package (zip) reader. Two builds:
//
//  - With -DTEXTURELAB_BUILD_FUZZERS=ON and clang: a libFuzzer binary.
//      build/tests/fuzz/fuzz_zip tests/fuzz/corpus -max_total_time=300
//  - Otherwise: a replay driver that runs each file (or every file in each
//    directory) given on the command line through the same entry point,
//    so crashes found by the fuzzer become regression inputs anyone can run.
//
// The target is zipguard::inspect for now; the .tlab PackageReader replaces
// it in M1 (spec §A8, "Zip hardening passes fuzzing").

#include "package/zipguard.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    // Small limits so the fuzzer can reach the limit paths cheaply.
    zipguard::Limits limits;
    limits.maxEntries = 64;
    limits.maxEntryBytes = 1 << 20;
    limits.maxTotalBytes = 4 << 20;
    std::vector<zipguard::Entry> entries;
    zipguard::readAll(data, size, entries, limits);
    return 0;
}

#ifndef TEXTURELAB_LIBFUZZER
static int runFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
    zipguard::Limits limits;
    auto verdict = zipguard::inspect(bytes.data(), bytes.size(), limits);
    std::printf("%-40s %s\n", path.filename().string().c_str(),
                zipguard::toString(verdict));
    return LLVMFuzzerTestOneInput(bytes.data(), bytes.size());
}

int main(int argc, char** argv)
{
    namespace fs = std::filesystem;
    for (int i = 1; i < argc; ++i) {
        fs::path p(argv[i]);
        if (fs::is_directory(p)) {
            for (const auto& e : fs::directory_iterator(p))
                if (e.is_regular_file())
                    runFile(e.path());
        } else {
            runFile(p);
        }
    }
    return 0;
}
#endif
