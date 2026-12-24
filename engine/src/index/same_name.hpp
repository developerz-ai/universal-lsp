// The definitions elsewhere that share a symbol's qualified name, for a walk that would rather
// follow one too many than stop at one too few (engine/index/affected.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_SAME_NAME_HPP
#define ULSP_ENGINE_SRC_INDEX_SAME_NAME_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::indexer {

/// The nodes with the qualified name of `row`, its own among them: a type or a module wherever
/// it is opened again.
std::vector<std::uint32_t> of_the_name(const IndexSnapshot& snap, analysis::index::Row row);

/// The C or C++ functions that may be `node`, declared or defined elsewhere: where the syntax
/// does not say what one of the two takes (`int size();` in a header, an `#if` among the
/// parameters), no edge joins them (ADR 0020).
std::vector<std::uint32_t> maybe_twins(const IndexSnapshot& snap, std::uint32_t node);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SAME_NAME_HPP
