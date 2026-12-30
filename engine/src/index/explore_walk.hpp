// What is around the symbols a query leads to: a random walk with restart over the dependency
// graph, from weighted seeds.
#ifndef ULSP_ENGINE_SRC_INDEX_EXPLORE_WALK_HPP
#define ULSP_ENGINE_SRC_INDEX_EXPLORE_WALK_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <unordered_map>

namespace ulsp::indexer {

/// A namespace, a module: it holds what a file defines, and has no line of its own to show.
bool container(const analysis::index::SymbolTable& t, analysis::index::Row row);

/// Dense nodes with what each has of the walk, 1 in all. `seeds`: where it starts and returns to.
std::unordered_map<std::uint32_t, double>
walk_from(const IndexSnapshot& snap, const std::unordered_map<std::uint32_t, double>& seeds);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_EXPLORE_WALK_HPP
