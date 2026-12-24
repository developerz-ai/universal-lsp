// Which test files a change can break, and what keeps that list from being whole
// (`ulsp affected`). A pipeline runs these tests and no other, so what may be missing from
// the list is told, never left to be found out.
//
// It starts at the change and at what overrides a changed method. A route from there to a test
// is an edge, certain or guessed, a call of a method that one overrides, or one of these, where
// no edge can say it:
//   - a place that spells the name of what was reached, and that nothing explains
//     (engine/index/name_uses.hpp);
//   - who has an instance of the type, or the module, that a method is of. `SyncJob` runs
//     its `perform` through `perform_now`, a `Port` runs the `step` of what implements it:
//     nobody there writes the name of the method;
//   - who loads the file, for what nothing proven uses;
//   - the C or C++ function of its name that may be the same one (index/same_name.hpp);
//   - the test file called after the file (`tests`).
// What a test file defines leads to other tests alone, and the method of a class in it to who names
// that class, but by a proven edge: `x.run` is a test's `run` where somebody has one of it.
// Where a route leaves the code (a request, a process, a runner that loads a file) no walk
// goes on: that is a Doubt.
#ifndef ULSP_ENGINE_INDEX_AFFECTED_HPP
#define ULSP_ENGINE_INDEX_AFFECTED_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Why a test that a change can break may be on no list.
enum class DoubtKind : std::uint8_t {
    /// Reached, and started from outside the code: a route, the program's `main`, what a
    /// framework finds by its name or its place.
    entry_point,
    /// Reached beside the tests, and named by none of them: a fixture, a factory.
    test_support,
    /// Changed, and nothing indexed uses the file.
    unused_file,
    /// More places spell its name than are looked at, or a file could not be read.
    unread_uses,
};

/// `entry_point`, ...: the word of `--json`.
std::string_view to_string(DoubtKind kind) noexcept;

struct Doubt {
    std::uint32_t node = 0; // dense
    DoubtKind kind = DoubtKind::entry_point;
};

struct AffectedTests {
    std::vector<std::string> files; // sorted
    /// More depends on the change, further away than the depth asked for.
    bool deeper = false;
    /// By path, then line; none when every test file there is is listed.
    std::vector<Doubt> doubts;
};

inline constexpr std::uint32_t kAnyDepth = 0xffffffff;

/// The test files that `changed` (dense nodes) can break, at most `depth` hops away. A test
/// file is one by its path, or one with a test in it that is reached (Rust's `mod tests`,
/// `size_unittest.cc`). Reads files below `root`, as unexplained_uses does.
AffectedTests affected_tests(const IndexSnapshot& snap, std::span<const std::uint32_t> changed,
                             std::uint32_t depth, const std::filesystem::path& root);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_AFFECTED_HPP
