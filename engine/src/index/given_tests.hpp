// What a test framework hands to tests that do not name it (`tests.given` of a plugin): pytest a
// `conftest.py` to those of its directory and below, RSpec its `support/` to the suite. A change
// that reaches it reaches those tests, and no others for that.
#ifndef ULSP_ENGINE_SRC_INDEX_GIVEN_TESTS_HPP
#define ULSP_ENGINE_SRC_INDEX_GIVEN_TESTS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/workspace/gitignore.hpp"
#include "index/test_files.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

class GivenTests {
public:
    /// `tests` has to outlive it.
    GivenTests(const IndexSnapshot& snap, const TestFiles& tests);

    /// The test files that are given `file`, ascending. Empty: none here, or no plugin says so.
    std::vector<std::uint32_t> of_file(std::uint32_t file) const;

    /// Those of a function that the framework calls by its name (Go's `TestMain`).
    std::vector<std::uint32_t> of_function(analysis::index::Row row) const;

private:
    struct Rule {
        std::string language;
        workspace::IgnoreRules files;
        std::vector<std::string> functions;
        plugin::GivenTo to{};
    };

    void add(const Rule& rule, std::string_view path, std::vector<std::uint32_t>& out) const;
    /// Every test file of `language` and what is one with it, ascending.
    const std::vector<std::uint32_t>& tests_of(std::string_view language) const;

    const IndexSnapshot& snap_;
    const TestFiles& tests_;
    std::vector<Rule> rules_;
    /// tests_of(), once: thousands of files may give something to all of them.
    mutable std::map<std::string, std::vector<std::uint32_t>> by_speech_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_GIVEN_TESTS_HPP
