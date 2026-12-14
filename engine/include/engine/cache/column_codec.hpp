// Compact encodings of FileFacts and RESOLVE columns in the cache: what makes
// the on-disk cache small (docs/engine/performance.md: ≤ 0.5× the source).
// Decoded facts are the same plain vectors either way; only the bytes differ.
//
//   a column           its row count (LEB128), then its elements:
//   1-byte enums       raw
//   u16 / u32          LEB128 of v + 1 (kNone = 0xffffffff wraps to 0: one byte)
//   u64                zigzag delta from the previous value (ascending ids)
//   StrRef             length, then (non-empty only) the offset as a zigzag
//                      delta from the previous offset; an empty one reads back
//                      at offset 0
//   Span               begin as a zigzag delta from the previous begin, end - begin
//   Range              its span as above, start line as a zigzag delta from the
//                      previous start line, start column, then the zigzag line
//                      count shifted left once: bit 0 set when the end column
//                      follows, clear when it is implied (one line, the end
//                      column start column + span length — ASCII)
//
// Positions within a file mostly ascend, so deltas are small: a 24-byte Range
// typically takes 5-7 bytes, an 8-byte StrRef 1-3.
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
    w.varint(v.length);
    if (v.length != 0) {
        w.varint(zigzag(std::int64_t{v.offset} - prev.offset));
        prev.offset = v.offset;
    }
}

inline void get(ByteReader& r, analysis::extract::StrRef& v, Previous& prev) {
    v.length = u32_of(r, r.varint());
    v.offset = 0;
    if (v.length != 0) {
        const std::int64_t offset = prev.offset + unzigzag(r.varint());
        if (offset < 0) {
            r.fail("string offset " + std::to_string(offset) + " before the pool");
        }
        v.offset = u32_of(r, static_cast<std::uint64_t>(offset));
        prev.offset = v.offset;
    }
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

/// The end column a one-line range of single-byte characters has.
inline std::int64_t implied_end_col(const analysis::extract::Range& v) noexcept {
    return std::int64_t{v.start_col} + v.bytes.end - v.bytes.begin;
}

inline void put(ByteWriter& w, const analysis::extract::Range& v, Previous& prev) {
    put(w, v.bytes, prev);
    w.varint(zigzag(std::int64_t{v.start_line} - prev.line));
    w.varint(v.start_col);
    const bool implied =
        v.end_line == v.start_line && std::int64_t{v.end_col} == implied_end_col(v);
    w.varint((zigzag(std::int64_t{v.end_line} - v.start_line) << 1U) | (implied ? 0U : 1U));
    if (!implied) {
        w.varint(v.end_col);
    }
    prev.line = v.start_line;
}

inline void get(ByteReader& r, analysis::extract::Range& v, Previous& prev) {
    get(r, v.bytes, prev);
    v.start_line = u32_of(r, static_cast<std::uint64_t>(prev.line + unzigzag(r.varint())));
    v.start_col = u32_of(r, r.varint());
    const auto lines = r.varint();
    v.end_line =
        u32_of(r, static_cast<std::uint64_t>(std::int64_t{v.start_line} + unzigzag(lines >> 1U)));
    if ((lines & 1U) != 0) {
        v.end_col = u32_of(r, r.varint());
    } else {
        const auto end_col = implied_end_col(v);
        if (end_col < 0 || v.end_line != v.start_line) {
            r.fail("an implied end column for a range that is not one forward line");
        }
        v.end_col = u32_of(r, static_cast<std::uint64_t>(end_col));
    }
    prev.line = v.start_line;
}

// ---- a column: its row count (a varint), then the elements

template <class T>
void put_column(ByteWriter& w, const std::vector<T>& column) {
    w.varint(column.size());
    Previous prev;
    for (const auto& v : column) {
        put(w, v, prev);
    }
}

/// Into `column`, which is empty: a file has some forty, most with no row.
template <class T>
void get_column(ByteReader& r, std::vector<T>& column) {
    column.resize(r.varcount(1)); // every element takes at least one byte
    Previous prev;
    for (auto& v : column) {
        get(r, v, prev);
    }
}

template <class T>
std::vector<T> get_column(ByteReader& r) {
    std::vector<T> column;
    get_column(r, column);
    return column;
}

} // namespace ulsp::cache::columns

#endif // ULSP_ENGINE_CACHE_COLUMN_CODEC_HPP
