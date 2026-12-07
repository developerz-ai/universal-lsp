// A second, test-side writer for format v2, written from
// docs/graph-lite/persistence.md rather than from the library's encoder.
// parse() splits a valid file into sections; build() lays sections out and
// seals every hash. Tests use it to craft files that are checksum-valid but
// structurally wrong — the only way to reach the structural checks — and the
// golden test proves build(parse(file)) reproduces the library's bytes, so
// the spec and the encoder cannot drift apart silently.
#pragma once

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace v2 {

using Bytes = std::vector<unsigned char>;

// Section kinds, from the table in docs/graph-lite/persistence.md.
enum : uint32_t {
    kNodeIds = 1,
    kNodeTags,
    kEdgeIds,
    kEdgeFrom,
    kEdgeTo,
    kEdgeTags,
    kOutOff,
    kOutNbr,
    kOutEdge,
    kInOff,
    kInNbr,
    kInEdge,
    kNodeTagValues,
    kEdgeTagValues,
    kNodePostingOff,
    kNodePostingMembers,
    kEdgePostingOff,
    kEdgePostingMembers,
    kProperties,
    kStrings,
    kBlocks,
};

constexpr uint64_t kBlockBytes = 64 * 1024;

inline uint64_t get64(const unsigned char* p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i)
        v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return v;
}

inline uint32_t get32(const unsigned char* p) {
    uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
        v |= static_cast<uint32_t>(p[i]) << (8 * i);
    return v;
}

inline void put64(unsigned char* p, uint64_t v) {
    for (unsigned i = 0; i < 8; ++i)
        p[i] = static_cast<unsigned char>(v >> (8 * i));
}

inline void put32(unsigned char* p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
        p[i] = static_cast<unsigned char>(v >> (8 * i));
}

struct Section {
    uint32_t kind = 0;
    uint32_t flags = 1; // REQUIRED
    uint32_t elem = 1;
    Bytes bytes;

    [[nodiscard]] uint64_t count() const { return elem == 0 ? 0 : bytes.size() / elem; }

    [[nodiscard]] uint64_t u64(size_t i) const { return get64(&bytes.at(8 * i)); }

    [[nodiscard]] uint32_t u32(size_t i) const { return get32(&bytes.at(4 * i)); }

    void set64(size_t i, uint64_t v) { put64(&bytes.at(8 * i), v); }

    void set32(size_t i, uint32_t v) { put32(&bytes.at(4 * i), v); }
};

struct Image {
    uint64_t next_node = 1;
    uint64_t next_edge = 1;
    std::vector<Section> sections; // file order, block table excluded

    Section& at(uint32_t kind) {
        for (Section& s : sections)
            if (s.kind == kind)
                return s;
        throw std::out_of_range("no section of kind " + std::to_string(kind));
    }
};

inline uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1) / a * a;
}

inline uint64_t alignment(uint64_t length) {
    return length >= (uint64_t{1} << 20) ? 4096 : 64;
}

inline Image parse(const Bytes& file) {
    Image image;
    image.next_node = get64(&file.at(24));
    image.next_edge = get64(&file.at(32));
    const uint32_t rows = get32(&file.at(12));
    for (uint32_t i = 0; i + 1 < rows; ++i) {
        const unsigned char* r = &file.at(64 + 64 * size_t{i});
        Section s;
        s.kind = get32(r);
        s.flags = get32(r + 4);
        s.elem = get32(r + 24);
        const uint64_t offset = get64(r + 8);
        const uint64_t length = get64(r + 16);
        s.bytes.assign(file.begin() + static_cast<long>(offset),
                       file.begin() + static_cast<long>(offset + length));
        image.sections.push_back(std::move(s));
    }
    return image;
}

inline Bytes build(const Image& image) {
    const uint64_t rows = image.sections.size() + 1;
    uint64_t cursor = 64 + 64 * rows;
    std::vector<uint64_t> offsets;
    uint64_t block_count = 0;
    for (const Section& s : image.sections) {
        offsets.push_back(align_up(cursor, alignment(s.bytes.size())));
        cursor = offsets.back() + s.bytes.size();
        block_count += (s.bytes.size() + kBlockBytes - 1) / kBlockBytes;
    }
    const uint64_t blocks_offset = align_up(cursor, alignment(8 * block_count));
    Bytes out(blocks_offset + 8 * block_count, 0);
    std::memcpy(out.data(), "GLGFGLGF", 8);
    out[8] = 2;
    put32(&out[12], static_cast<uint32_t>(rows));
    put64(&out[16], out.size());
    put64(&out[24], image.next_node);
    put64(&out[32], image.next_edge);
    uint64_t block = 0;
    for (size_t i = 0; i <= image.sections.size(); ++i) {
        unsigned char* r = &out[64 + 64 * i];
        const bool last = i == image.sections.size();
        const uint64_t offset = last ? blocks_offset : offsets[i];
        uint64_t length = 8 * block_count;
        if (!last) {
            const Section& s = image.sections[i];
            length = s.bytes.size();
            if (length > 0)
                std::memcpy(&out[offset], s.bytes.data(), length);
            for (uint64_t at = 0; at < length; at += kBlockBytes, ++block)
                put64(&out[blocks_offset + 8 * block],
                      XXH3_64bits(&out[offset + at], std::min(kBlockBytes, length - at)));
            put32(r, s.kind);
            put32(r + 4, s.flags);
            put32(r + 24, s.elem);
            put64(r + 32, s.count());
        } else {
            put32(r, kBlocks);
            put32(r + 4, 1);
            put32(r + 24, 8);
            put64(r + 32, block_count);
        }
        put64(r + 8, offset);
        put64(r + 16, length);
    }
    // Section hashes need the block table complete, so they go in last.
    for (size_t i = 0; i <= image.sections.size(); ++i) {
        unsigned char* r = &out[64 + 64 * i];
        put64(r + 40, XXH3_64bits(&out[get64(r + 8)], get64(r + 16)));
    }
    put64(&out[48], XXH3_64bits(&out[64], 64 * rows));
    put64(&out[56], XXH3_64bits(out.data(), 56));
    return out;
}

// Row and payload offsets of a kind in a built file.
inline uint64_t row_of(const Bytes& file, uint32_t kind) {
    const uint32_t rows = get32(&file.at(12));
    for (uint32_t i = 0; i < rows; ++i)
        if (get32(&file.at(64 + 64 * size_t{i})) == kind)
            return 64 + 64 * uint64_t{i};
    throw std::out_of_range("no row of kind " + std::to_string(kind));
}

inline uint64_t offset_of(const Bytes& file, uint32_t kind) {
    return get64(&file.at(row_of(file, kind) + 8));
}

inline Bytes read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.good())
        throw std::runtime_error("cannot read " + path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

inline void write_file(const std::string& path, const Bytes& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.good())
        throw std::runtime_error("cannot write " + path);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

} // namespace v2
