// The tests that proven edges alone tie to a change.
#ifndef ULSP_ENGINE_SRC_INDEX_SURE_TESTS_HPP
#define ULSP_ENGINE_SRC_INDEX_SURE_TESTS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// The test files that use `changed` (dense nodes) over certain edges, at most `depth` of them:
/// the nearest first, then by path. A guess, a name nothing explains, or a method that somebody
/// with an instance may run, ties nothing.
std::vector<std::string> sure_tests(const IndexSnapshot& snap,
                                    std::span<const std::uint32_t> changed, std::uint32_t depth);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SURE_TESTS_HPP
