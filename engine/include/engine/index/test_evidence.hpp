// What an answer knows of the tests a change may break, and how sure it is. An edge ties a test to
// the change or it does not; that none does was printed as "0 tests" and read as "nothing tests
// this", for a method that three lines of a test file call on a value no rule types.
//
// So who counts tests asks here (`impact` and `explore`, over MCP, the command line and LSP), and
// gets both halves: the tests that proven edges reach, and those that only may run it. The second
// are found by a guessed edge, or by the name of the changed symbol in a test file where no edge
// says what it means (engine/index/name_uses.hpp). None of either is `unknown`: a test may still
// reach the change by the name of something that depends on it, which is not looked for here.
// `affected` (engine/index/affected.hpp) follows those too, however long it takes.
#ifndef ULSP_ENGINE_INDEX_TEST_EVIDENCE_HPP
#define ULSP_ENGINE_INDEX_TEST_EVIDENCE_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct Impact;

/// Why a test file may run what was asked about, the strongest first.
enum class TestClue : std::uint8_t {
    /// It writes the name, and no edge says what that means.
    unexplained_use,
    /// An edge that is not certain leads there.
    guessed_edge,
    /// It makes an instance of a class whose method leads to the change, and who calls that
    /// method the edges do not all say (index/far_tests.hpp).
    instance,
    /// A string in it spells the name (`"pkg.crew.Crew.aid"`), and nothing better was found.
    string,
    /// It is over the size limit, so in no index, and its text writes the name.
    bounded_prefix,
};

/// `unexplained_use`, ...: the word of `--json`.
std::string_view to_string(TestClue clue) noexcept;

struct PossibleTest {
    std::uint32_t file = 0; // index into IndexSnapshot::files()
    /// Where it writes the name, 0-based and ascending. Empty: a guess that is some hops away, or
    /// one of very many.
    std::vector<std::uint32_t> lines;
    TestClue clue = TestClue::unexplained_use;
    /// When no file ID exists, this is the path from the skipped-file inventory.
    std::string unindexed_path{};

    std::string_view path(const IndexSnapshot& snap) const {
        return unindexed_path.empty() ? snap.files()[file]->path : unindexed_path;
    }
};

enum class TestsKnown : std::uint8_t {
    proven,       // one at the least; there may be more
    possible,     // none is proven, and some may
    unknown,      // none was found, which proves nothing
    none_indexed, // the index has no test file
};

std::string_view to_string(TestsKnown known) noexcept;

struct TestEvidence {
    /// The test files that proven edges reach, over any number of them: those of Impact first,
    /// as it has them, then the further ones, the nearest first.
    std::vector<std::string> proven;
    /// Others that may: the strongest clue first, those with a place before those without, then by
    /// path. Who lists a few lists the ones to look at.
    std::vector<PossibleTest> possible;
    /// The test files that may write the name and were not read: for the deadline, or because more
    /// would have to be parsed than such an answer may.
    std::size_t unread = 0;
    /// The changed symbols whose names were not looked for: a large diff has thousands.
    std::size_t names_left = 0;
    /// A name stands in more places of the tests than are looked at.
    bool more = false;
    /// The deadline stopped the walk over the edges: more may be proven, too.
    bool cut = false;
    /// More edges lead back from the change than the walk to its tests looks at.
    bool bounded = false;
    bool any_indexed = true;
    /// Tests over the size limit that do not write the name of the change, and may run it all the
    /// same: they write that of something that depends on it, or not all of that, or of them, was
    /// read.
    std::vector<std::string> over_limit;

    TestsKnown known() const noexcept;

    /// Every place there is was looked at.
    bool complete() const noexcept {
        return unread == 0 && names_left == 0 && !more && !cut && !bounded && over_limit.empty();
    }

    /// After the word "tests": `2 proven, 1 possible`, `none proven, 3 possible`, `unknown`,
    /// `none in the index`. Never a number that may be too small without a word that says so.
    std::string describe() const;
};

/// The tests of what `impact` found, and of what lies past its depth: the depth bounds the
/// dependents an answer lists, never the tests a change may break. `scan`: how far to look
/// (NameScan::root, expired, ...); its limits are set here.
TestEvidence test_evidence(const IndexSnapshot& snap, const Impact& impact, const NameScan& scan);

/// The same of each of `nodes`: over proven edges to the end, over guesses at most `depth` hops.
std::vector<TestEvidence> test_evidence(const IndexSnapshot& snap,
                                        std::span<const std::uint32_t> nodes, std::uint32_t depth,
                                        const NameScan& scan);

/// Impact::tests, and the proven ones past its depth: each test file that `tests` of an answer for
/// a program names, by path.
std::vector<std::string> tests_told(const Impact& impact, const TestEvidence& tests);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_TEST_EVIDENCE_HPP
