#include "zipguard.h"

#include <miniz.h>

#include <unordered_set>

namespace zipguard {

const char* toString(Verdict v)
{
    switch (v) {
    case Verdict::Ok:             return "ok";
    case Verdict::NotAZip:        return "not a zip";
    case Verdict::TooManyEntries: return "too many entries";
    case Verdict::BadName:        return "bad entry name";
    case Verdict::DuplicateName:  return "duplicate entry name";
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
    std::vector<uint8_t>* keep = nullptr; // null: count only
};

size_t sinkWrite(void* opaque, mz_uint64, const void* buf, size_t n)
{
    auto* sink = static_cast<Sink*>(opaque);
    sink->written += n;
    // Returning less than n stops extraction: the entry inflates past what it
    // claimed (or past the cap), so don't let it keep going.
    if (sink->written > sink->cap)
        return 0;
    if (sink->keep) {
        const auto* p = static_cast<const uint8_t*>(buf);
        sink->keep->insert(sink->keep->end(), p, p + n);
    }
    return n;
}

Verdict walk(const uint8_t* data, size_t size, const Limits& limits,
             std::vector<Entry>* out)
{
    mz_zip_archive zip = {};
    if (!data || size == 0 || !mz_zip_reader_init_mem(&zip, data, size, 0))
        return Verdict::NotAZip;

    Verdict verdict = Verdict::Ok;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    uint64_t total = 0;
    std::unordered_set<std::string> seen;
    if (count > limits.maxEntries)
        verdict = Verdict::TooManyEntries;

    for (mz_uint i = 0; verdict == Verdict::Ok && i < count; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) {
            verdict = Verdict::Corrupt;
            break;
        }
        // Directory entries end in '/', so they fail here too: a flat
        // package has none.
        if (!isSafeEntryName(st.m_filename)) {
            verdict = Verdict::BadName;
            break;
        }
        if (!seen.insert(st.m_filename).second) {
            verdict = Verdict::DuplicateName;
            break;
        }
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
        Entry entry;
        Sink sink;
        sink.cap = st.m_uncomp_size;
        if (out) {
            entry.name = st.m_filename;
            entry.stored = st.m_method == 0;
            entry.data.reserve(size_t(st.m_uncomp_size));
            sink.keep = &entry.data;
        }
        if (!mz_zip_reader_extract_to_callback(&zip, i, sinkWrite, &sink, 0)) {
            verdict = sink.written > sink.cap ? Verdict::SizeMismatch
                                              : Verdict::Corrupt;
            break;
        }
        if (sink.written != st.m_uncomp_size) {
            verdict = Verdict::SizeMismatch;
            break;
        }
        total += sink.written;
        if (out)
            out->push_back(std::move(entry));
    }

    mz_zip_reader_end(&zip);
    if (verdict != Verdict::Ok && out)
        out->clear();
    return verdict;
}
} // namespace

Verdict inspect(const uint8_t* data, size_t size, const Limits& limits)
{
    return walk(data, size, limits, nullptr);
}

Verdict readAll(const uint8_t* data, size_t size, std::vector<Entry>& out,
                const Limits& limits)
{
    out.clear();
    return walk(data, size, limits, &out);
}

} // namespace zipguard
