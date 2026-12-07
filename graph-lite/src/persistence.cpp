// The C ABI seam for persistence. Exactly what the public header promises:
// validate arguments, catch every exception, and never publish a partial graph.
#include "persistence.hpp"

#include "graph-lite.h"

#include "mapped_file.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <memory>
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
        // The identity prefix comes through the same handle: a file that
        // cannot be mapped (larger than the address space, say) is still
        // VERSION_MISMATCH when it is another format version, as promised.
        std::array<unsigned char, graph_lite::internal::kVersionOffset + 2> prefix{};
        size_t prefix_read = 0;
        if (!MappedFile::open(path, &file, prefix, &prefix_read)) {
            if (prefix_read == prefix.size() &&
                graph_lite::internal::verify_identity(prefix, nullptr) ==
                    GRAPH_LITE_ERR_VERSION_MISMATCH)
                return report(GRAPH_LITE_ERR_VERSION_MISMATCH, graph_lite::internal::kVersionOffset,
                              error_offset);
            return report(GRAPH_LITE_ERR_IO, 0, error_offset);
        }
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
