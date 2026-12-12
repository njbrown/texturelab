#include "zipinspect.h"

#include <miniz.h>

namespace zipinspect {

const char* toString(Verdict v)
{
    switch (v) {
    case Verdict::Ok:             return "ok";
    case Verdict::NotAZip:        return "not a zip";
    case Verdict::TooManyEntries: return "too many entries";
    case Verdict::BadName:        return "bad entry name";
    case Verdict::TooLarge:       return "too large";
    case Verdict::BombRatio:      return "compression ratio too high";
    case Verdict::Corrupt:        return "corrupt";
    case Verdict::SizeMismatch:   return "size mismatch";
    }
    return "?";
}

bool isSafeEntryName(const std::string& name)
{
    // The package is flat (spec §A3): every entry sits at the root, so a name
    // is one segment of [A-Za-z0-9._-]. That rules out '/', '\\', drive
    // letters and control characters in one go. A leading '.' would allow
    // "." and "..", so it's refused too.
    if (name.empty() || name.size() > 255 || name[0] == '.')
        return false;
    for (unsigned char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

namespace {
struct Sink {
    uint64_t written = 0;
    uint64_t cap = 0;
};

size_t countingWrite(void* opaque, mz_uint64, const void*, size_t n)
{
    auto* sink = static_cast<Sink*>(opaque);
    sink->written += n;
    // Returning less than n stops extraction: the entry inflates past what it
    // claimed (or past the cap), so don't let it keep going.
    return sink->written > sink->cap ? 0 : n;
}
} // namespace

Verdict inspect(const uint8_t* data, size_t size, const Limits& limits)
{
    mz_zip_archive zip = {};
    if (!mz_zip_reader_init_mem(&zip, data, size, 0))
        return Verdict::NotAZip;

    Verdict verdict = Verdict::Ok;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    uint64_t total = 0;
    if (count > limits.maxEntries)
        verdict = Verdict::TooManyEntries;

    for (mz_uint i = 0; verdict == Verdict::Ok && i < count; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) {
            verdict = Verdict::Corrupt;
            break;
        }
        if (!isSafeEntryName(st.m_filename)) {
            verdict = Verdict::BadName;
            break;
        }
        if (st.m_is_directory)
            continue;
        if (st.m_uncomp_size > limits.maxEntryBytes ||
            total + st.m_uncomp_size > limits.maxTotalBytes) {
            verdict = Verdict::TooLarge;
            break;
        }
        if (st.m_comp_size > 0 &&
            st.m_uncomp_size / st.m_comp_size > limits.maxRatio &&
            st.m_uncomp_size > (1u << 20)) {
            verdict = Verdict::BombRatio;
            break;
        }
        Sink sink;
        sink.cap = st.m_uncomp_size;
        if (!mz_zip_reader_extract_to_callback(&zip, i, countingWrite, &sink, 0)) {
            verdict = sink.written > sink.cap ? Verdict::SizeMismatch
                                              : Verdict::Corrupt;
            break;
        }
        if (sink.written != st.m_uncomp_size) {
            verdict = Verdict::SizeMismatch;
            break;
        }
        total += sink.written;
    }

    mz_zip_reader_end(&zip);
    return verdict;
}

} // namespace zipinspect
