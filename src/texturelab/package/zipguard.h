#pragma once

// Hardened reading of an untrusted zip: the first layer of the .tlab reader
// (spec §A3). Plain C++ and miniz, no Qt, so the libFuzzer target can link it
// on its own.
//
// Every limit is checked against the central directory *and* against what
// decompression actually produces, since the directory can lie.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace zipguard {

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
    BadName,       // not a flat [A-Za-z0-9._-] name (spec §A3)
    DuplicateName, // two entries with the same name
    TooLarge,      // entry or total over the limit
    BombRatio,     // compression ratio over the limit
    Corrupt,       // decompression or CRC failed
    SizeMismatch,  // produced more or fewer bytes than the directory says
};

const char* toString(Verdict v);

// True if `name` is a valid entry name: one segment of [A-Za-z0-9._-], not
// starting with '.'. The package is flat, so this also rules out every path.
bool isSafeEntryName(const std::string& name);

struct Entry {
    std::string name;
    std::vector<uint8_t> data;
    bool stored = false; // no compression
};

// Checks the whole archive without keeping anything.
Verdict inspect(const uint8_t* data, size_t size, const Limits& limits = {});

// Checks the whole archive and returns every entry's bytes, in archive order.
// On anything but Ok, `out` is empty.
Verdict readAll(const uint8_t* data, size_t size, std::vector<Entry>& out,
                const Limits& limits = {});

} // namespace zipguard
