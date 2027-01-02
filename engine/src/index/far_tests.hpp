// The tests a change may break, looked for to the end. How far a test stands from what it runs
// says nothing of whether it breaks: rack's `BodyProxy#close` fails a test of a class that makes
// one, four files away.
//
// Two ways lead back. Proven edges, over any number of them. And, where who calls a method cannot
// all be known (its name is not its alone, or it overrides one), an object: a method runs when
// something made an instance of its class, so what makes one may run it. Of rack's
// `BodyProxy#close` the first way finds 1 of 13 test files, both find 13, and 2 that still pass.
#ifndef ULSP_ENGINE_SRC_INDEX_FAR_TESTS_HPP
#define ULSP_ENGINE_SRC_INDEX_FAR_TESTS_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/test_files.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace ulsp::indexer {

/// Files, by index, the nearest first.
struct FarTests {
    std::vector<std::uint32_t> proven;
    /// Of the others, those that make an instance of a class whose method leads to the change.
    std::vector<std::uint32_t> by_instance;
    /// `stop` fired first: there may be more.
    bool cut = false;
    /// The steps were used up first: there may be more.
    bool bounded = false;
    /// The dense nodes that the walk came by, the seeds too.
    std::vector<std::uint32_t> nodes;
};

/// The edges an answer may look at for them. The whole of django has 420,000, and a change of what
/// most of a program stands on is one to run every test for.
inline constexpr std::size_t far_steps = 200'000;

/// Of all of `seeds` together: one walk, that comes by a node once, the proven edges first. `stop`
/// is polled at each node, and none is gone on from after `steps` edges.
FarTests tests_to_the_end(const IndexSnapshot& snap, const TestFiles& tests,
                          std::span<const std::uint32_t> seeds, std::size_t steps,
                          const std::function<bool()>& stop);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FAR_TESTS_HPP
