// The methods that one of a family is taken for by the shape of its class (index/shapes.hpp): no
// edge ties `class Job { run() {} }` to `interface Runs { run(): void }`, and a program that hands
// the one where the other is wanted does not hold once one of the two has another name.
#ifndef ULSP_ENGINE_SRC_INDEX_SHAPE_KIN_HPP
#define ULSP_ENGINE_SRC_INDEX_SHAPE_KIN_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <span>

namespace ulsp::indexer {

/// Adds to `uses.unexplained` where those are declared that are none of `family`: what a method of
/// it fits, and what fits a method of it.
void ask_by_shape(const IndexSnapshot& snap, std::span<const std::uint32_t> family,
                  const NameScan& scan, NameUses& uses);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SHAPE_KIN_HPP
