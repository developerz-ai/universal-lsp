// Internal declarations for the on-disk form. Never included from a public
// header: the byte layout is documented in docs/graph-lite/persistence.md and
// stays private to src/.
#ifndef GRAPH_LITE_PERSISTENCE_HPP
#define GRAPH_LITE_PERSISTENCE_HPP

#include "graph-lite.h"

#include "store.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace graph_lite::internal {

constexpr uint16_t kFormatVersion = 1;
constexpr uint64_t kHeaderBytes = 64;
constexpr uint64_t kFooterBytes = 56;
constexpr uint64_t kMinFileBytes = kHeaderBytes + kFooterBytes;
constexpr uint64_t kMaxFileBytes = 256ULL * 1024 * 1024;
constexpr uint16_t kChecksumFlag = 1;

constexpr size_t kMagicOffset = 0;
constexpr size_t kNamespaceOffset = 4;
constexpr size_t kVersionOffset = 8;
constexpr size_t kFlagsOffset = 10;
constexpr size_t kReservedOffset = 12;
constexpr size_t kTotalSizeOffset = 16;
constexpr size_t kHeaderHashOffset = 24;
constexpr size_t kNodeCountOffset = 32;
constexpr size_t kEdgeCountOffset = 40;
constexpr size_t kPropertyCountOffset = 48;
constexpr size_t kStringBytesOffset = 56;

constexpr size_t kNodeRecordBytes = 16;
constexpr size_t kEdgeRecordBytes = 32;
constexpr size_t kPropertyRecordBytes = 26;

inline uint32_t checked_string_offset(uint64_t base, uint64_t relative) {
#ifdef GRAPH_LITE_TEST_OFFSET_LIMIT
    constexpr uint64_t maximum = GRAPH_LITE_TEST_OFFSET_LIMIT;
#else
    constexpr uint64_t maximum = std::numeric_limits<uint32_t>::max();
#endif
    if (base > maximum || relative > maximum - base)
        throw std::length_error("graph-lite: string offset exceeds file format");
    return static_cast<uint32_t>(base + relative);
}

// FNV-1a 64-bit. Chosen for a fixed byte layout and a trivial C binding: no
// table, no platform word assumptions, and every byte position is verifiable
// by hand when a golden fixture is audited.
uint64_t hash_bytes(const unsigned char* data, size_t len);

// Builds the complete v1 byte image, with header hash and trailing file hash.
// Throws std::bad_alloc / std::length_error on impossible sizes.
std::vector<unsigned char> encode(const graph_lite_graph& graph);

// Validates every byte before publishing any state: version first, then bounds,
// header hash, arrays and file hash. On failure sets error_offset.
// On success populates a temporary graph and returns it by pointer; the caller
// owns it. Never throws across the C ABI.
graph_lite_status decode(const std::vector<unsigned char>& bytes, graph_lite_graph** out,
                         uint64_t* error_offset);

// Writes `bytes` to a temporary file beside `path`, flushes it and renames it
// into place. A failure after rename can leave the new file visible even though
// directory durability was not confirmed. Returns an errno-like status value.
int replace_file_atomically(const char* path, const std::vector<unsigned char>& bytes);

} // namespace graph_lite::internal

#endif // GRAPH_LITE_PERSISTENCE_HPP
