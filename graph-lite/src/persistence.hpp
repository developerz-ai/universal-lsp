// Internal declarations for the on-disk form. Never included from a public
// header: the byte layout is documented in docs/graph-lite/persistence.md and
// stays private to src/.
//
// Format v2 in one paragraph: a 64-byte header, a table of 64-byte section
// rows, then the sections themselves — each 64-byte aligned (4 KiB once it
// reaches 1 MiB) and laid out back to back with zero padding — and finally the
// block table: one xxh3-64 per 64 KiB block of every other section. The base
// segment's arrays ARE sections, so a load verifies the bytes and points the
// arrays into the mapping. Little-endian only.
#ifndef GRAPH_LITE_PERSISTENCE_HPP
#define GRAPH_LITE_PERSISTENCE_HPP

#include "graph-lite.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace graph_lite::internal {

class MappedFile; // mapped_file.hpp

constexpr uint16_t kFormatVersion = 2;

// Header fields (byte offsets). Magic and version sit where v1 kept them, so
// every version is refused at the same byte.
constexpr size_t kHeaderBytes = 64;
constexpr size_t kMagicOffset = 0;       // "GLGF" "GLGF"
constexpr size_t kVersionOffset = 8;     // u16
constexpr size_t kFlagsOffset = 10;      // u16, zero
constexpr size_t kCountOffset = 12;      // u32 section rows, block table included
constexpr size_t kTotalSizeOffset = 16;  // u64
constexpr size_t kNextNodeOffset = 24;   // u64
constexpr size_t kNextEdgeOffset = 32;   // u64
constexpr size_t kReservedOffset = 40;   // u64, zero
constexpr size_t kTableHashOffset = 48;  // u64 xxh3-64 of every row
constexpr size_t kHeaderHashOffset = 56; // u64 xxh3-64 of bytes 0..55

// Section row fields, relative to the row.
constexpr size_t kRowBytes = 64;
constexpr size_t kRowKind = 0;      // u32
constexpr size_t kRowFlags = 4;     // u32, bit 0 = REQUIRED
constexpr size_t kRowOffset = 8;    // u64
constexpr size_t kRowLength = 16;   // u64 = count * elem_size
constexpr size_t kRowElemSize = 24; // u32
constexpr size_t kRowReserved = 28; // u32 zero, then bytes 48..63 zero
constexpr size_t kRowCount = 32;    // u64
constexpr size_t kRowHash = 40;     // u64 xxh3-64 of the section bytes
constexpr size_t kRowTail = 48;
constexpr uint32_t kRequired = 1;

constexpr uint64_t kSmallAlign = 64;
constexpr uint64_t kPageAlign = 4096;
constexpr uint64_t kPageAlignFrom = uint64_t{1} << 20; // sections this long are page aligned
constexpr uint64_t kBlockBytes = uint64_t{64} * 1024;

// Property record: owner id u64, value u64, key offset u64, owner kind u8,
// value kind u8, six zero bytes. Offsets index the strings section.
constexpr uint32_t kPropertyBytes = 32;

// On disk a kind is a u32 (the section table's kind field); every defined
// value fits a byte, so the enum is one, and every serialization casts to
// uint32_t explicitly.
enum class Kind : uint8_t {
    NodeIds = 1,
    NodeTags = 2,
    EdgeIds = 3,
    EdgeFrom = 4,
    EdgeTo = 5,
    EdgeTags = 6,
    OutOff = 7,
    OutNbr = 8,
    OutEdge = 9,
    InOff = 10,
    InNbr = 11,
    InEdge = 12,
    NodeTagValues = 13,
    EdgeTagValues = 14,
    NodePostingOff = 15,
    NodePostingMembers = 16,
    EdgePostingOff = 17,
    EdgePostingMembers = 18,
    Properties = 19,
    Strings = 20,
    Blocks = 21, // always the last row; covers every other section
};

constexpr uint32_t kKnownKinds = 21;

// Element size of a known kind; 0 for an unknown one.
constexpr uint32_t elem_size_of(uint32_t kind) noexcept {
    if (kind == 0 || kind > kKnownKinds) // a file's kind field is any u32
        return 0;
    switch (static_cast<Kind>(kind)) {
    case Kind::NodeIds:
    case Kind::EdgeIds:
    case Kind::OutOff:
    case Kind::InOff:
    case Kind::NodeTagValues:
    case Kind::EdgeTagValues:
    case Kind::NodePostingOff:
    case Kind::EdgePostingOff:
    case Kind::Blocks:
        return 8;
    case Kind::NodeTags:
    case Kind::EdgeFrom:
    case Kind::EdgeTo:
    case Kind::EdgeTags:
    case Kind::OutNbr:
    case Kind::OutEdge:
    case Kind::InNbr:
    case Kind::InEdge:
    case Kind::NodePostingMembers:
    case Kind::EdgePostingMembers:
        return 4;
    case Kind::Properties:
        return kPropertyBytes;
    case Kind::Strings:
        return 1;
    }
    return 0;
}

constexpr uint64_t align_of_length(uint64_t length) noexcept {
    return length >= kPageAlignFrom ? kPageAlign : kSmallAlign;
}

// Blocks a section of `length` bytes contributes to the block table.
constexpr uint64_t blocks_of(uint64_t length) noexcept {
    return length / kBlockBytes + (length % kBlockBytes != 0 ? 1 : 0);
}

inline uint64_t load64(const unsigned char* p) noexcept {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= static_cast<uint64_t>(p[i]) << (8 * i);
    return value;
}

inline uint32_t load32(const unsigned char* p) noexcept {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= static_cast<uint32_t>(p[i]) << (8 * i);
    return value;
}

inline void store64(unsigned char* p, uint64_t value) noexcept {
    for (unsigned i = 0; i < 8; ++i)
        p[i] = static_cast<unsigned char>(value >> (8 * i));
}

inline void store32(unsigned char* p, uint32_t value) noexcept {
    for (unsigned i = 0; i < 4; ++i)
        p[i] = static_cast<unsigned char>(value >> (8 * i));
}

// xxh3-64 (persistence_hash.cpp, the only translation unit that sees xxhash).
uint64_t hash_bytes(const unsigned char* data, size_t length) noexcept;

// Hashes one section: its 64 KiB block hashes into `blocks` (blocks_of(length)
// little-endian u64s) and the whole-section hash as the return value, in one
// read.
uint64_t hash_section(const unsigned char* data, uint64_t length, unsigned char* blocks) noexcept;

// Verifies one section against its stored block hashes (little-endian u64s).
// Returns the index of the first block whose hash differs, or kSectionIntact.
// The blocks cover every byte of the section, so the row's whole-section hash
// would hash each byte a second time and prove nothing more: a reader skips it.
constexpr uint64_t kSectionIntact = UINT64_MAX;
uint64_t verify_section(const unsigned char* data, uint64_t length,
                        const unsigned char* stored_blocks) noexcept;

// The complete v2 image of a graph. Throws std::bad_alloc / std::length_error.
std::vector<unsigned char> encode(const graph_lite_graph& graph);

// One verified row of the section table.
struct Section {
    uint32_t kind = 0;
    uint64_t offset = 0;
    uint64_t length = 0;
    uint64_t count = 0;
    size_t row = 0; // file offset of the row, for error reporting
};

// The verified shape of an image: every known section by kind (absent ones
// have length 0 and row 0), the id counters, and the unknown optional
// sections a loader may release.
struct Layout {
    std::array<Section, kKnownKinds + 1> known{}; // indexed by kind
    std::vector<Section> skipped;
    uint64_t next_node = 0;
    uint64_t next_edge = 0;
};

// Magic, then format version: what a file is, decided from its first
// kVersionOffset + 2 bytes alone. CORRUPT or VERSION_MISMATCH, with the offset.
graph_lite_status verify_identity(std::span<const unsigned char> prefix, uint64_t* error_offset);

// The fixed header, from the file's first kHeaderBytes (fewer for a shorter
// file) and its size: identity, header hash, zero fields, declared total
// size. Everything decidable before any byte past the header is read.
graph_lite_status verify_header(std::span<const unsigned char> prefix, uint64_t file_size,
                                uint64_t* error_offset);

// Header, table, padding and every checksum (persistence_layout.cpp). Reads
// every byte once; examines no array until the version is accepted. On
// failure sets *error_offset to the failing byte or to the start of the
// failing 64 KiB block.
// `file` is the mapping `bytes` lie in, asked for each part before it is read
// (MappedFile::readable): IO, at offset 0, when the system refuses one. Null
// for bytes in memory. Throws std::bad_alloc only.
graph_lite_status verify_layout(std::span<const unsigned char> bytes, const MappedFile* file,
                                Layout* layout, uint64_t* error_offset);

// verify_layout, then the structural checks, then a new graph whose base
// arrays point into `bytes` (persistence_decode.cpp). `bytes` must be 64-byte
// aligned and stay valid while `keepalive` lives; the graph holds keepalive.
// *out is set only on success. On success `unused` (optional) receives the
// sections the graph never reads again — copied into the heap or skipped —
// which a mapping may release. `file`: as for verify_layout. Throws
// std::bad_alloc only.
graph_lite_status decode(std::span<const unsigned char> bytes, const MappedFile* file,
                         std::shared_ptr<const void> keepalive, graph_lite_graph** out,
                         uint64_t* error_offset, std::vector<Section>* unused);

// Writes `bytes` to a temporary file beside `path`, flushes it and renames it
// into place. A failure after rename can leave the new file visible even though
// directory durability was not confirmed. Returns an errno-like status value.
int replace_file_atomically(const char* path, const std::vector<unsigned char>& bytes);

} // namespace graph_lite::internal

#endif // GRAPH_LITE_PERSISTENCE_HPP
