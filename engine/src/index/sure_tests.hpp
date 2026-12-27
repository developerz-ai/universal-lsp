// What proven edges alone tie to a change: the tests, and how far away each place is.
#ifndef ULSP_ENGINE_SRC_INDEX_SURE_TESTS_HPP
#define ULSP_ENGINE_SRC_INDEX_SURE_TESTS_HPP

#include "engine/index/affected.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ulsp::indexer {

struct ProvenHops {
    /// By dense node: how many certain edges lead from the change to it; kNoIndex where none do. A
    /// guess, a name nothing explains, or a method that somebody with an instance may run, ties
    /// nothing.
    std::vector<std::uint32_t> away;
    /// The classes that have one of those by an association alone, ascending: what names them is
    /// tied to nothing for that (index/association_users.hpp).
    std::vector<std::uint32_t> holders;
};

/// At most `depth` edges from `changed`.
ProvenHops proven_hops(const IndexSnapshot& snap, std::span<const std::uint32_t> changed,
                       std::uint32_t depth);

/// Says of each of `doubts` how far from the change it is (Doubt::hops), by those `hops`.
void prove(const IndexSnapshot& snap, const std::vector<std::uint32_t>& hops,
           std::span<Doubt> doubts);

/// The test files among them: the nearest first, then by path.
std::vector<std::string> sure_tests(const IndexSnapshot& snap,
                                    const std::vector<std::uint32_t>& hops);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SURE_TESTS_HPP
