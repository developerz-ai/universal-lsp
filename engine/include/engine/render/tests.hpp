// The tests of an answer, said one way by all that count them (`impact`, `explore`, over MCP and on
// the command line). The words after "tests" are indexer::TestEvidence::describe(); under them the
// tests that may run the change, with the places that say so, and what was not looked at:
//
//   possible: test/line_test.rb:22, 58, 96
//   possible: test/desk_test.rb:14 (a guessed edge)
//   possible: test/till_test.rb (makes an instance of a class that leads there)
//   possible: test/shop_test.rb:3 (a string)
//   more depends on this than the walk to its tests looks at: `ulsp affected` does
//   not read: 12 test files that may write the name
//
// Where nothing was found a line says what that is worth, for a zero is read as a fact:
//
//   no edge leads to a test, and no code of a test file in the index writes a changed name. A test
//   of what depends on it may still run it
//
// And the last one where more are: proven edges lead to under half of the tests that run a
// function. The list there has nearly all, and is not said to have every one
// (docs/engine/evals.md).
//
//   a wider list of tests to run: `ulsp affected`
#ifndef ULSP_ENGINE_RENDER_TESTS_HPP
#define ULSP_ENGINE_RENDER_TESTS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/render/answers.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::render {

/// `test/line_test.rb:22, 58, 96, +4 more`, or only a path for unindexed evidence.
std::string possible_test(const indexer::IndexSnapshot& snap, const indexer::PossibleTest& test);

/// The lines above, each after `indent`: at most `shown` possible tests, and how many more there
/// are. `wider`: how to get the list of all that may depend on the change, "" where that was said.
std::string test_lines(const indexer::IndexSnapshot& snap, const indexer::TestEvidence& tests,
                       std::string_view indent, std::size_t shown, std::string_view wider);

/// What was not looked at, or what finding nothing is worth; "" for neither.
std::string tests_open(const indexer::TestEvidence& tests);

/// `data.tests_known`, `possible_tests`, `test_files_unread`, `test_files_over_limit`,
/// `test_walk_cut` and `test_names_not_checked`.
void add_tests(const indexer::IndexSnapshot& snap, const indexer::TestEvidence& tests, JsonOut out);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_TESTS_HPP
