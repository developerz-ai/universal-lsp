// Which test files to run for a change (`ulsp affected`). A pipeline runs these tests and no
// other, so the list is always one that is safe to run: the tests that the change can break, or,
// where nothing here bounds what it can, every test file the index knows (AffectedTests::all).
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
// Where a route leaves the code (a request, a process, a runner that loads a file) no walk goes
// on: that is a Doubt, and with one doubt the list is every test file. A repository may declare
// such starters as `outside` tests (AffectedAsk::outside_declared): the doubt stays in
// AffectedTests::doubts, but only the declared tests are added to the list; `all` stays false.
#ifndef ULSP_ENGINE_INDEX_AFFECTED_HPP
#define ULSP_ENGINE_INDEX_AFFECTED_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/workspace/gitignore.hpp"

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
    /// Certain edges from the change to it. kNoIndex: it may be reached, and that is not proven.
    std::uint32_t hops = kNoIndex;
    /// What was used by a guess on the way there, the first of them: `empty?` of the changed class,
    /// called on something nobody knows the type of. kNoIndex: nothing was.
    std::uint32_t guessed = kNoIndex;
};

inline constexpr std::uint32_t kAnyDepth = 0xffffffff;

struct AffectedAsk {
    /// At most so many hops from the change.
    std::uint32_t depth = kAnyDepth;
    /// A changed path is in no index: the list is every test file, whatever the others reach.
    bool unknown = false;
    /// AffectedTests::sure is wanted, and doubts where `unknown` alone decides the list.
    bool reasons = false;
    /// `[affected] outside` was declared: an entry-point doubt adds only the matching
    /// indexed tests below instead of making `all` true. The doubts stay in the answer.
    bool outside_declared = false;
    /// Indexed test files that can start the program; workspace-relative gitignore patterns.
    std::vector<workspace::PathPattern> outside;
};

struct AffectedTests {
    /// The test files to run, sorted.
    std::vector<std::string> files;
    /// `files` is every test file the index knows, for `doubts` or AffectedAsk::unknown.
    bool all = false;
    /// Those that proven edges alone tie to the change, the nearest first (AffectedAsk::reasons).
    std::vector<std::string> sure;
    /// More depends on the change, further away than the depth asked for.
    bool deeper = false;
    /// Why the change is not bounded, as far as the walk went: it stops at the first round that
    /// finds a start of the program, for the list is every test file by then. By path, then line.
    std::vector<Doubt> doubts;
};

/// What to run when `changed` (dense nodes) did. A test file is one by its path, or one with a
/// test in it (Rust's `mod tests`, `size_unittest.cc`). Reads files below `root`, as
/// unexplained_uses does.
AffectedTests affected_tests(const IndexSnapshot& snap, std::span<const std::uint32_t> changed,
                             const std::filesystem::path& root, const AffectedAsk& ask = {});

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_AFFECTED_HPP
