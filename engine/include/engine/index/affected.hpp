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
//   - who still writes the name of what the change takes away (engine/index/gone.hpp);
//   - who loads the file, for what nothing proven uses, and for what a decorator gives to somebody
//     where only tests are seen to use it;
//   - each file with JSX in it, for the runtime the compiler has it call (index/implied_uses.hpp);
//   - the C or C++ function of its name that may be the same one (index/same_name.hpp);
//   - the test file called after the file (`tests`).
// What a test file defines leads to other tests alone, and the method of a class in it to who names
// that class, but by a proven edge: `x.run` is a test's `run` where somebody has one of it. So does
// a method of any other class that is had by its name alone (index/made_by_name.hpp).
// Where a route leaves the code (a request, a process, a runner that loads a file) no walk goes
// on: that is a Doubt, and with one doubt the list is every test file. Two things bound one:
//   - what a test framework loads, by the plugin of its language (index/given_tests.hpp), leads to
//     the tests that get it;
//   - a program that is started by its name (index/named_programs.hpp) to who writes that name.
// And the repository says which tests start the rest, a route or a `main`: AffectedAsk::outside.
#ifndef ULSP_ENGINE_INDEX_AFFECTED_HPP
#define ULSP_ENGINE_INDEX_AFFECTED_HPP

#include "engine/index/gone.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/workspace/config.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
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
    /// Whoever runs the program starts it, so AffectedAsk::outside bounds it. False of what a
    /// build or a tool may load for every test: `CMakeLists.txt`, `vite.config.ts`.
    bool from_outside = false;
};

inline constexpr std::uint32_t kAnyDepth = 0xffffffff;

struct AffectedAsk {
    /// At most so many hops from the change.
    std::uint32_t depth = kAnyDepth;
    /// A changed path is in no index, or the diff is cut short, and what else changed nobody knows:
    /// the list is every test file, whatever the others reach.
    bool unknown = false;
    /// What the change takes away: `changed` has none of it, and who still writes its name may
    /// break, one hop away. Of a search for that which did not end (Gone::whole) nobody knows who:
    /// the list is every test file.
    Gone gone{};
    std::span<const std::string> changed_unindexed{};
    /// The test files that start the program from outside (outside_tests()): those are added where
    /// a Doubt is `from_outside`, and it bounds the list then. nullopt: nobody said which.
    std::optional<std::vector<std::uint32_t>> outside{};
    /// NameScan::threads. `expired` is then called from each of them.
    std::size_t threads = 1;
    /// Polled where files are read; true ends the walk, with every test file for its answer. Null:
    /// to the end, however long it takes.
    std::function<bool()> expired{};
    std::stop_token stop{};
};

struct AffectedTests {
    /// The test files to run: `sure`, then the others by path.
    std::vector<std::string> files;
    /// `files` is every test file the index knows, for `doubts`, AffectedAsk::unknown or a
    /// AffectedAsk::gone that is not whole.
    bool all = false;
    /// How many test files the index knows.
    std::size_t known = 0;
    /// Those of them that proven edges alone tie to the change, the nearest first. A test may
    /// break that is not among them.
    std::vector<std::string> sure;
    /// Tests over the indexing limit that write no name of what the change reaches, and may break
    /// all the same: where `all`, or where not all of their text was searched.
    std::vector<std::string> over_limit;
    /// Dense nodes, ascending: the classes that have what `sure` is tied to by an association alone
    /// (Rails' `has_many :lines`). A test that names one may use it through that: it is in `files`,
    /// and not in `sure` for it.
    std::vector<std::uint32_t> holders;
    /// Programs beside the tests that the change may break, or any where `all`, and that are no
    /// test file by their plugin: `tests/run.sh`, and no `conftest.py`, which its plugin gives to
    /// tests. `files` does not have them. By path.
    std::vector<std::string> unlisted;
    /// Source over the size limit, which is in no index, that writes the name of something the
    /// change reaches: it may be a test, or lead to one, and `files` has neither. Where `all`, what
    /// is called like a test too. By path.
    std::vector<std::string> too_large;
    /// More depends on the change, further away than the depth asked for.
    bool deeper = false;
    /// Why the change is not bounded, as far as the walk went: it stops at the first round that
    /// finds a start of the program, for the list is every test file by then. By path, then line.
    std::vector<Doubt> doubts;
};

/// The test files that `[affected] outside` names, ascending; nullopt without that key. Throws
/// `ConfigError` for an entry that covers none: a typo there would drop a test from every list.
/// While the index is not whole that is no typo yet: nullopt, so nothing bounds the list.
std::optional<std::vector<std::uint32_t>> outside_tests(const IndexSnapshot& snap,
                                                        const workspace::Config& config);

/// What to run when `changed` (dense nodes) did. A test file is one by its path, or one with a
/// test in it (Rust's `mod tests`, `size_unittest.cc`). Reads files below `root`, as
/// unexplained_uses does.
AffectedTests affected_tests(const IndexSnapshot& snap, std::span<const std::uint32_t> changed,
                             const std::filesystem::path& root, const AffectedAsk& ask = {});

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_AFFECTED_HPP
