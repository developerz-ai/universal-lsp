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
        // The fixed header is judged first, read through the same handle:
        // nothing past it is mapped or copied for a file it refuses, and a
        // file that cannot be mapped at all (larger than the address space,
        // say) still gets the header's verdict — VERSION_MISMATCH for another
        // format version — instead of IO.
        std::array<unsigned char, graph_lite::internal::kHeaderBytes> header{};
        MappedFile::Probe probe;
        probe.prefix = header;
        MappedFile file;
        const MappedFile::Admit admit = [](std::span<const unsigned char> prefix,
                                           uint64_t size) noexcept {
            return graph_lite::internal::verify_header(prefix, size, nullptr) == GRAPH_LITE_OK;
        };
        if (!MappedFile::open(path, &file, &probe, admit)) {
            if (probe.regular && !probe.cut_short()) {
                const graph_lite_status verdict = graph_lite::internal::verify_header(
                    probe.prefix.first(probe.read), probe.size, error_offset);
                if (verdict != GRAPH_LITE_OK)
                    return verdict;
            }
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
            graph_lite::internal::decode(bytes, mapping.get(), mapping, out, error_offset, &unused);
        mapping->advise(0, bytes.size(), MappedFile::Advice::Normal);
        // Sections copied into the heap or skipped are never read again.
        for (const auto& section : unused)
            mapping->advise(section.offset, section.length, MappedFile::Advice::DontNeed);
        // Whatever the checks said: they may have read zeros where the file was
        // cut, or have been done with a page the graph has just lost.
        if (probe.cut_short()) {
            graph_lite_graph_destroy(std::exchange(*out, nullptr));
            return report(GRAPH_LITE_ERR_IO, 0, error_offset);
        }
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
