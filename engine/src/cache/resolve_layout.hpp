// What the writer and the reader of a RESOLVE section agree on (resolve_codec.cpp has the
// layout of a file's part).
#ifndef ULSP_ENGINE_SRC_CACHE_RESOLVE_LAYOUT_HPP
#define ULSP_ENGINE_SRC_CACHE_RESOLVE_LAYOUT_HPP

#include "analysis/graph/vocabulary.hpp"
#include "engine/cache/byte_codec.hpp"

#include <cstddef>
#include <cstdint>

namespace ulsp::cache::resolve_layout {

// Of an import.
inline constexpr std::uint8_t external_flag = 1U << 0U;
inline constexpr std::uint8_t wildcard_flag = 1U << 1U;
inline constexpr std::uint8_t declaring_only_flag = 1U << 2U;
inline constexpr std::uint8_t perhaps_flag = 1U << 3U;

inline constexpr auto last_edge_kind = static_cast<std::uint8_t>(analysis::graph::kLastEdgeKind);
inline constexpr auto last_provenance =
    static_cast<std::uint8_t>(analysis::graph::Provenance::synthesized);
// An edge's kind and provenance share a byte: bits 0-4 the kind, 5-6 the provenance.
inline constexpr unsigned provenance_shift = 5;
static_assert(last_edge_kind < (1U << provenance_shift) &&
                  last_provenance < (1U << (8U - provenance_shift)),
              "an edge kind or provenance outgrew its bits in RESOLVE's edge tag");

/// A set of candidates is this many targets at most, and a longer list several sets:
/// what a file of the section can make a reader allocate stays a multiple of its bytes.
inline constexpr std::size_t max_set = 1024;

/// An import takes at least: its targets, its flags, its two names.
inline constexpr std::size_t min_import = 1 + 1 + 1 + 1;
/// A file takes at least: imports 1, six edge columns 6, two name lists 2, counts 3.
inline constexpr std::size_t min_file = 1 + 6 + 2 + 3;

/// Passes over a column of numbers.
inline void skip_numbers(ByteReader& in) {
    in.skip_varints(in.varcount(1));
}

/// Passes over a column of bytes.
inline void skip_bytes(ByteReader& in) {
    in.skip(in.varcount(1));
}

} // namespace ulsp::cache::resolve_layout

#endif // ULSP_ENGINE_SRC_CACHE_RESOLVE_LAYOUT_HPP
