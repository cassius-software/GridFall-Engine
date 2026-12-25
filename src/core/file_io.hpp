// ===========================================================================
//  core/file_io.hpp - LLP64-safe whole-file reads (docs/PORTABILITY.md §4.3)
//
//  `long std::ftell(FILE*)` is 32 bits on Windows (LLP64), so any size above
//  2 GiB wraps negative, and a size stored in `long` silently truncates when it
//  crosses a 64-bit boundary. Nothing here calls ftell: files are read in fixed
//  chunks with std::size_t accounting and an explicit byte cap, and the total
//  is reported as int64_t. The same code is correct on LP64, LLP64 and ILP32.
// ===========================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace gridfall::core {

enum class ReadStatus : uint8_t { Ok = 0, Missing = 1, TooLarge = 2, IoError = 3, Empty = 4 };

// Reads the whole file into `out`. Fails (and leaves `out` empty) when the file
// is missing, empty, unreadable, or larger than `max_bytes`.
inline ReadStatus read_file_bytes(const char* path, std::vector<uint8_t>& out, std::size_t max_bytes) {
    out.clear();
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return ReadStatus::Missing;
    constexpr std::size_t kChunk = 64 * 1024;
    std::size_t total = 0;
    ReadStatus status = ReadStatus::Ok;
    for (;;) {
        if (total > max_bytes) { status = ReadStatus::TooLarge; break; }
        const std::size_t want = kChunk;
        out.resize(total + want);
        const std::size_t got = std::fread(out.data() + total, 1, want, f);
        total += got;
        if (got < want) {
            if (std::ferror(f)) status = ReadStatus::IoError;
            break;
        }
    }
    std::fclose(f);
    if (status == ReadStatus::Ok && total > max_bytes) status = ReadStatus::TooLarge;
    if (status == ReadStatus::Ok && total == 0) status = ReadStatus::Empty;
    if (status != ReadStatus::Ok) { out.clear(); return status; }
    out.resize(total);
    return ReadStatus::Ok;
}

// Byte size of a file as a signed 64-bit count; -1 when it cannot be opened.
// Counts by reading (bounded by `limit`), so it is exact past 2 GiB on LLP64.
inline int64_t file_size_bytes(const char* path, int64_t limit = (int64_t{1} << 40)) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return -1;
    static thread_local unsigned char buf[64 * 1024];
    int64_t total = 0;
    for (;;) {
        const std::size_t got = std::fread(buf, 1, sizeof buf, f);
        total += static_cast<int64_t>(got);
        if (got < sizeof buf || total >= limit) break;
    }
    std::fclose(f);
    return total;
}

} // namespace gridfall::core
