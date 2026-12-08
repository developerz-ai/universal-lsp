// Compact encodings of FileFacts and RESOLVE columns in the cache: what makes
// the on-disk cache small (docs/engine/performance.md: ≤ 0.5× the source).
// Decoded facts are the same plain vectors either way; only the bytes differ.
//
//   1-byte enums       raw
//   u16 / u32          LEB128 of v + 1 (kNone = 0xffffffff wraps to 0: one byte)
//   u64                zigzag delta from the previous value (ascending ids)
//   StrRef             offset as a zigzag delta from the previous offset, length
//   Span               begin as a zigzag delta from the previous begin, end - begin
//   Range              its span as above, start line as a zigzag delta from the
//                      previous start line, start column, line count, end column
//
// Positions within a file mostly ascend, so deltas are small: a 24-byte Range
// typically takes 6-8 bytes, an 8-byte StrRef 2-3.
#ifndef ULSP_ENGINE_CACHE_COLUMN_CODEC_HPP
#define ULSP_ENGINE_CACHE_COLUMN_CODEC_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/cache/byte_codec.hpp"

#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace ulsp::cache::columns {

inline std::uint64_t zigzag(std::int64_t v) noexcept {
    return (static_cast<std::uint64_t>(v) << 1U) ^ static_cast<std::uint64_t>(v >> 63);
}

inline std::int64_t unzigzag(std::uint64_t v) noexcept {
    return static_cast<std::int64_t>(v >> 1U) ^ -static_cast<std::int64_t>(v & 1U);
}

inline std::uint32_t u32_of(ByteReader& in, std::uint64_t v) {
    if (v > 0xffffffffULL) {
        in.fail("value " + std::to_string(v) + " does not fit 32 bits");
    }
    return static_cast<std::uint32_t>(v);
}

/// One element's state while a column is written or read: the previous
/// element, which the next one is a delta from.
struct Previous {
    std::int64_t offset = 0;
    std::int64_t line = 0;
};

// ---- one element

template <class T>
    requires(std::is_enum_v<T> && sizeof(T) == 1) || std::is_same_v<T, std::uint8_t>
void put(ByteWriter& w, T v, Previous& /*prev*/) {
    w.u8(static_cast<std::uint8_t>(v));
}

template <class T>
    requires(std::is_enum_v<T> && sizeof(T) == 1) || std::is_same_v<T, std::uint8_t>
void get(ByteReader& r, T& v, Previous& /*prev*/) {
    v = static_cast<T>(r.u8());
}

template <class T>
    requires std::is_same_v<T, std::uint16_t> || std::is_same_v<T, std::uint32_t>
void put(ByteWriter& w, T v, Previous& /*prev*/) {
    w.varint(static_cast<std::uint32_t>(std::uint32_t{v} + 1U)); // kNone wraps to 0
}

template <class T>
    requires std::is_same_v<T, std::uint16_t> || std::is_same_v<T, std::uint32_t>
void get(ByteReader& r, T& v, Previous& /*prev*/) {
    const auto plus_one = u32_of(r, r.varint());
    const std::uint32_t value = plus_one - 1U;
    if constexpr (std::is_same_v<T, std::uint16_t>) {
        if (value > 0xffffU) {
            r.fail("value " + std::to_string(value) + " does not fit 16 bits");
        }
    }
    v = static_cast<T>(value);
}

/// Ids that mostly ascend (graph ids): a zigzag delta from the previous one.
inline void put(ByteWriter& w, std::uint64_t v, Previous& prev) {
    w.varint(zigzag(static_cast<std::int64_t>(v - static_cast<std::uint64_t>(prev.offset))));
    prev.offset = static_cast<std::int64_t>(v);
}

inline void get(ByteReader& r, std::uint64_t& v, Previous& prev) {
    v = static_cast<std::uint64_t>(prev.offset) + static_cast<std::uint64_t>(unzigzag(r.varint()));
    prev.offset = static_cast<std::int64_t>(v);
}

inline void put(ByteWriter& w, const analysis::extract::StrRef& v, Previous& prev) {
    w.varint(zigzag(std::int64_t{v.offset} - prev.offset));
    w.varint(v.length);
    prev.offset = v.offset;
}

inline void get(ByteReader& r, analysis::extract::StrRef& v, Previous& prev) {
    v.offset = u32_of(r, static_cast<std::uint64_t>(prev.offset + unzigzag(r.varint())));
    v.length = u32_of(r, r.varint());
    prev.offset = v.offset;
}

inline void put(ByteWriter& w, const analysis::extract::Span& v, Previous& prev) {
    w.varint(zigzag(std::int64_t{v.begin} - prev.offset));
    w.varint(zigzag(std::int64_t{v.end} - v.begin));
    prev.offset = v.begin;
}

inline void get(ByteReader& r, analysis::extract::Span& v, Previous& prev) {
    v.begin = u32_of(r, static_cast<std::uint64_t>(prev.offset + unzigzag(r.varint())));
    v.end = u32_of(r, static_cast<std::uint64_t>(std::int64_t{v.begin} + unzigzag(r.varint())));
    prev.offset = v.begin;
}

inline void put(ByteWriter& w, const analysis::extract::Range& v, Previous& prev) {
    put(w, v.bytes, prev);
    w.varint(zigzag(std::int64_t{v.start_line} - prev.line));
    w.varint(v.start_col);
    w.varint(zigzag(std::int64_t{v.end_line} - v.start_line));
    w.varint(v.end_col);
    prev.line = v.start_line;
}

inline void get(ByteReader& r, analysis::extract::Range& v, Previous& prev) {
    get(r, v.bytes, prev);
    v.start_line = u32_of(r, static_cast<std::uint64_t>(prev.line + unzigzag(r.varint())));
    v.start_col = u32_of(r, r.varint());
    v.end_line =
        u32_of(r, static_cast<std::uint64_t>(std::int64_t{v.start_line} + unzigzag(r.varint())));
    v.end_col = u32_of(r, r.varint());
    prev.line = v.start_line;
}

// ---- a column: its row count, then the elements

template <class T>
void put_column(ByteWriter& w, const std::vector<T>& column) {
    w.u32(static_cast<std::uint32_t>(column.size()));
    Previous prev;
    for (const auto& v : column) {
        put(w, v, prev);
    }
}

template <class T>
std::vector<T> get_column(ByteReader& r) {
    std::vector<T> column(r.count(1)); // every element takes at least one byte
    Previous prev;
    for (auto& v : column) {
        get(r, v, prev);
    }
    return column;
}

} // namespace ulsp::cache::columns

#endif // ULSP_ENGINE_CACHE_COLUMN_CODEC_HPP
