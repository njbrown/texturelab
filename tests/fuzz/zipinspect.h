#pragma once

// Hardened walk over an untrusted zip, as the .tlab reader will do it (spec
// §A8, M1). This is the fuzz harness's target until the real PackageReader
// exists; then fuzz_zip.cpp calls that instead and this file goes.
//
// Every limit is checked against the central directory *and* against what
// decompression actually produces, since the directory can lie.

#include <cstddef>
#include <cstdint>
#include <string>

namespace zipinspect {

struct Limits {
    uint32_t maxEntries = 10000;
    uint64_t maxEntryBytes = 512ull << 20;  // one asset
    uint64_t maxTotalBytes = 2048ull << 20; // whole package, uncompressed
    uint32_t maxRatio = 200;                // uncompressed : compressed
};

enum class Verdict {
    Ok,
    NotAZip,
    TooManyEntries,
    BadName,       // absolute, "..", backslash, drive letter, control chars
    TooLarge,      // entry or total over the limit
    BombRatio,     // compression ratio over the limit
    Corrupt,       // decompression or CRC failed
    SizeMismatch,  // produced more or fewer bytes than the directory says
};

const char* toString(Verdict v);

// True if `name` is safe to use as a path inside the package.
bool isSafeEntryName(const std::string& name);

Verdict inspect(const uint8_t* data, size_t size, const Limits& limits = {});

} // namespace zipinspect
