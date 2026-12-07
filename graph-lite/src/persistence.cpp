// The C ABI seam for persistence. Exactly what the public header promises:
// validate arguments, catch every exception, and never publish a partial graph.
#include "persistence.hpp"

#include "graph-lite.h"

#include "mapped_file.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace {

// The format is little-endian and a load maps its arrays as they are; a
// big-endian host would read every one of them byte-swapped.
constexpr bool kLittleEndian = std::endian::native == std::endian::little;

graph_lite_status report(graph_lite_status status, uint64_t offset, uint64_t* error_offset) {
    if (error_offset)
        *error_offset = offset;
    return status;
}

// A file that cannot be mapped — larger than the address space, say — is
// still identified: one from another format version is VERSION_MISMATCH, as
// the header promises, not IO. Read without mapping; anything else is IO.
graph_lite_status unmappable(const char* path, uint64_t* error_offset) {
    using graph_lite::internal::kVersionOffset;
    std::array<unsigned char, kVersionOffset + 2> prefix{};
    std::error_code ignored; // not a regular file (a FIFO would block a read): IO
    if (!std::filesystem::is_regular_file(path, ignored))
        return report(GRAPH_LITE_ERR_IO, 0, error_offset);
    std::ifstream file(path, std::ios::binary);
    if (file.read(reinterpret_cast<char*>(prefix.data()), prefix.size()) &&
        graph_lite::internal::verify_identity(prefix, nullptr) == GRAPH_LITE_ERR_VERSION_MISMATCH)
        return report(GRAPH_LITE_ERR_VERSION_MISMATCH, kVersionOffset, error_offset);
    return report(GRAPH_LITE_ERR_IO, 0, error_offset);
}

} // namespace

extern "C" {

uint16_t graph_lite_format_version(void) {
    return graph_lite::internal::kFormatVersion;
}

graph_lite_status graph_lite_save(const graph_lite_graph* g, const char* path,
                                  uint64_t* error_offset) {
    if (!g || !path || *path == '\0')
        return report(GRAPH_LITE_ERR_INVALID_ARGUMENT, 0, error_offset);
    if constexpr (!kLittleEndian)
        return report(GRAPH_LITE_ERR_UNSUPPORTED, 0, error_offset);
    try {
        const std::vector<unsigned char> bytes = graph_lite::internal::encode(*g);
        if (graph_lite::internal::replace_file_atomically(path, bytes) != 0)
            return report(GRAPH_LITE_ERR_IO, 0, error_offset);
        return report(GRAPH_LITE_OK, bytes.size(), error_offset);
    } catch (...) {
        return report(GRAPH_LITE_ERR_OUT_OF_MEMORY, 0, error_offset);
    }
}

graph_lite_status graph_lite_load(const char* path, graph_lite_graph** out,
                                  uint64_t* error_offset) {
    using graph_lite::internal::MappedFile;
    if (!out)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!path || *path == '\0')
        return report(GRAPH_LITE_ERR_INVALID_ARGUMENT, 0, error_offset);
    if constexpr (!kLittleEndian)
        return report(GRAPH_LITE_ERR_UNSUPPORTED, 0, error_offset);
    try {
        MappedFile file;
        if (!MappedFile::open(path, &file))
            return unmappable(path, error_offset);
        auto mapping = std::make_shared<const MappedFile>(std::move(file));
        const auto bytes = mapping->bytes();
        // Verification reads front to back; the graph then reads at random.
        // No WILLNEED: on a sparse or oversized file it would read the whole
        // range before the header has been checked.
        mapping->advise(0, bytes.size(), MappedFile::Advice::Sequential);
        std::vector<graph_lite::internal::Section> unused;
        const graph_lite_status status =
            graph_lite::internal::decode(bytes, mapping, out, error_offset, &unused);
        mapping->advise(0, bytes.size(), MappedFile::Advice::Normal);
        // Sections copied into the heap or skipped are never read again.
        for (const auto& section : unused)
            mapping->advise(section.offset, section.length, MappedFile::Advice::DontNeed);
        return status;
    } catch (...) {
        if (*out) {
            graph_lite_graph_destroy(*out);
            *out = nullptr;
        }
        return report(GRAPH_LITE_ERR_OUT_OF_MEMORY, 0, error_offset);
    }
}

} // extern "C"
