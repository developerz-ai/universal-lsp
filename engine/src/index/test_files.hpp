// Which files of the workspace are tests, by where they are and by what stands in them, and
// which of them a test runner is given.
#ifndef ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP

#include "analysis/index/beside_code.hpp"
#include "engine/index/index_snapshot.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

class TestFiles {
public:
    explicit TestFiles(const IndexSnapshot& snap) : snap_(snap) {}

    /// `tests/`, `_test.go`: a test, or what helps one.
    static bool by_path(std::string_view path);

    bool by_path(std::uint32_t file) const { return by_path(snap_.files()[file]->path); }

    /// Whether `fn` holds for a test in the file: its node, or kNoIndex where nothing says
    /// which definition it is (`it("reads", () => ...)`).
    template <class Fn>
    bool any(std::uint32_t file, const Fn& fn) const {
        const auto& record = *snap_.files()[file];
        if (record.is_config() || analysis::index::is_document(record.language())) {
            return false; // a page shows how to write one
        }
        const auto& tests = record.extracted->surface().tests;
        const bool named = by_path(file); // of what only its name calls one
        for (std::size_t i = 0; i < tests.size(); ++i) {
            const auto def = tests.def[i];
            if ((named || tests.kind[i] != analysis::extract::TestKind::named) &&
                fn(def == analysis::extract::kNone
                       ? kNoIndex
                       : snap_.row_node(snap_.rows_of_file(file)[def]))) {
                return true;
            }
        }
        return false;
    }

    /// Whether a test stands in it: Rust's `mod tests`, whatever its path says. The index has it
    /// beside the facts, and nothing is decoded for it.
    bool has(std::uint32_t file) const {
        const auto& record = *snap_.files()[file];
        if (record.is_config() || analysis::index::is_document(record.language())) {
            return false;
        }
        const auto& in = record.extracted->summary();
        return in.tests || (in.named_tests && by_path(file));
    }

    /// A test, or what helps one.
    bool either(std::uint32_t file) const { return by_path(file) || has(file); }

    /// Whether a runner may be given it: a test is in it, or its path says so and its language
    /// can have one. `tests/users.yml` is none, nor is `tests/app/Gemfile`: a runner stops at it.
    bool runs(std::uint32_t file) const;

    /// The half of it that the path tells.
    bool runs_by_path(std::uint32_t file) const;

    /// The same once something in the file was reached: by its path, or because a test in it was,
    /// which `test_reached` says of its node.
    template <class Fn>
    bool reached(std::uint32_t file, const Fn& test_reached) const {
        return by_path(file) ? runs(file) : any(file, [&](std::uint32_t test) {
            return test == kNoIndex || test_reached(test);
        });
    }

    /// Whether what stands in `row` of `file` (kNoIndex: in no definition) is part of a test: by
    /// the file's path, or because a test is around it. Where nothing says which definition a
    /// test is, any place in the file may be of it.
    bool covers(std::uint32_t file, analysis::index::Row row) const;

    /// Every file that `runs`, by path.
    std::vector<std::string> all() const;

    /// A usable fixture rule matched, even if its scope contains no runnable files.
    bool fixture(std::uint32_t file) const;

    /// Runnable files in the union of scopes of touched fixtures, without reaching them.
    /// Empty when no usable fixture rule matched any touched file.
    std::vector<bool> fixture_tests(const std::vector<bool>& touched) const;

    /// Whether there is one.
    bool any_runs() const;

    /// The languages with files here that may have tests, and whose plugin has no rule for one:
    /// theirs are known by their path alone. By name.
    std::vector<std::string> languages_without_a_rule() const;

    /// Whether `path`, which the index does not have, may be a test that stands below `root`: no
    /// plugin reads it, or it was left out. One that was deleted is none.
    bool may_be_unseen(const std::filesystem::path& root, const std::string& path) const;

private:
    /// What a plugin says of tests: a rule, none, or nothing that could be one (YAML, CSS).
    enum class Rule : std::uint8_t { has, none, no_code };

    Rule rule(std::string_view language) const;

    /// `Gemfile`, `Rakefile`: a file its whole name makes what it is, a tool's and no runner's.
    bool built_with(std::string_view language, std::string_view path) const;

    /// Empty means no usable match; an empty string inside means workspace-root scope.
    const std::vector<std::string>& fixture_scopes(std::uint32_t file) const;

    const IndexSnapshot& snap_;
    mutable std::map<std::string, Rule, std::less<>> rules_;
    mutable std::map<std::uint32_t, std::vector<std::string>> fixture_scopes_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP
