// Which files of the workspace are tests, by where they are and by what stands in them, and
// which of them a test runner is given.
#ifndef ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP

#include "analysis/index/beside_code.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/workspace/gitignore.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

class TestFiles {
public:
    explicit TestFiles(const IndexSnapshot& snap)
        : snap_(snap), by_path_(snap.files().size(), Known::unasked),
          runs_by_path_(snap.files().size(), Known::unasked) {}

    /// Whether its path says that it is a test, or helps one: it is in `tests/`, or it is called as
    /// the plugin of its language says that a test is (`tests.files`). `test_send.rb` in `app/` is
    /// a file of the program. Where the plugin says nothing, `_test.x` and the like are enough.
    bool by_path(std::uint32_t file) const;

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
            if (analysis::extract::provides(tests.kind[i])) {
                continue; // it helps the tests, and is none
            }
            if ((named || tests.kind[i] != analysis::extract::TestKind::named) &&
                fn(def == analysis::extract::kNone
                       ? kNoIndex
                       : snap_.row_node(snap_.rows_of_file(file)[def]))) {
                return true;
            }
        }
        return false;
    }

    /// Whether `row` is what a test framework hands to those that ask for it (`@pytest.fixture`).
    bool provides(analysis::index::Row row) const {
        const auto& tests = snap_.files()[snap_.row_file(row)]->extracted->surface().tests;
        for (std::size_t i = 0; i < tests.size(); ++i) {
            if (tests.def[i] == snap_.row_def(row) && analysis::extract::provides(tests.kind[i])) {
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

    /// Whether a runner is given it, by what its plugin says: a test is in it, or its path is one
    /// of `tests.files`. A runner starts what is in such a file.
    bool is_test(std::uint32_t file) const { return has(file) || declared(file).value_or(false); }

    /// Whether the plugin of its language says which files are tests, and so what its frameworks
    /// load beside them (index/given_tests.hpp).
    bool declares(std::uint32_t file) const { return declared(file).has_value(); }

    /// A test, or what helps one.
    bool either(std::uint32_t file) const { return by_path(file) || has(file); }

    /// Whether a runner may be given it: `is_test`, or, where its plugin does not say which files
    /// are, its path says so and its language can have one. `tests/users.yml` is none, nor is
    /// `tests/app/Gemfile`: a runner stops at it.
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

    /// Whether there is one.
    bool any_runs() const;

    /// `Gemfile`, `Rakefile`: a file its whole name makes what it is, a tool's and no runner's.
    bool built_with(std::uint32_t file) const;

    /// Every file beside the tests that `runs` is false of, and that `fn` holds for: of a language
    /// that can have a test. By path.
    std::vector<std::string> others(const std::function<bool(std::uint32_t)>& fn) const;

    /// The languages with files here that may have tests, and whose plugin has no rule for one:
    /// theirs are known by their path alone. By name.
    std::vector<std::string> languages_without_a_rule() const;

    /// Whether `path`, which the index does not have, may be a test that stands below `root`: no
    /// plugin reads it, or it was left out. One that was deleted is none, and a link is not
    /// followed: its name says whether it may.
    bool may_be_unseen(const std::filesystem::path& root, const std::string& path) const;

    struct Candidate {
        std::string_view path;
        std::string prefix;
        bool runnable = false;
        bool excluded = false;
        bool non_test = false; // a source prefix has no test evidence; not a claim about its tail
        bool unknown = false;  // unread, and its name is of no language there is
        /// Of search(): the names that its text writes, and whether all of it was searched.
        std::vector<std::string_view> written{};
        bool searched = false;

        /// Whether search() found one of `names`, which are sorted.
        bool mentions(std::span<const std::string_view> names) const;
    };

    /// An unread plausible path is still a candidate. Exclusions are retained so callers can
    /// reconcile other reports about the same path without reading it again.
    std::vector<Candidate> over_limit(const std::filesystem::path& root,
                                      const std::function<bool()>& expired = {},
                                      std::stop_token stop = {}) const;

    /// Looks in the whole text of each of `candidates` whose prefix was read for `names`: sorted,
    /// each once, and they outlive the candidates. Of one that there is no time to read to its end
    /// the prefix has to do.
    static void search(const std::filesystem::path& root, std::span<const std::string_view> names,
                       std::vector<Candidate>& candidates,
                       const std::function<bool()>& expired = {}, std::stop_token stop = {});

private:
    bool plausible_test(std::string_view path, std::string_view language) const;
    /// What a plugin says of tests: a rule, none, or nothing that could be one (YAML, CSS).
    enum class Rule : std::uint8_t { has, none, no_code };

    Rule rule(std::string_view language) const;

    /// Whether `tests.files` of the plugin covers it; nullopt where that is absent.
    std::optional<bool> declared(std::uint32_t file) const;
    std::optional<bool> declared(std::string_view path, std::string_view language) const;
    bool built_with(std::string_view path, std::string_view language) const;

    const IndexSnapshot& snap_;
    enum class Known : std::uint8_t { unasked, no, yes };

    mutable std::map<std::string, Rule, std::less<>> rules_;
    /// By language: `tests.files`, compiled.
    mutable std::map<std::string, std::optional<workspace::IgnoreRules>, std::less<>> declared_;
    mutable std::vector<Known> by_path_;      // by file: asked of each edge of a walk
    mutable std::vector<Known> runs_by_path_; // by file: asked again for each that gives something
};

/// What a test writes that runs one of `nodes`, sorted, each once: the names of definitions, and of
/// the types that methods are of, for a framework may call those.
std::vector<std::string_view> names_to_look_for(const IndexSnapshot& snap,
                                                std::span<const std::uint32_t> nodes);

/// The names by which code loads the files that are among `nodes` themselves: `till` of till.py,
/// and of till/__init__.py.
std::vector<std::string_view> files_to_look_for(const IndexSnapshot& snap,
                                                std::span<const std::uint32_t> nodes);

/// The last name of a qualified one that no row has any more: `open` of `Till#open`.
inline std::string_view last_name(std::string_view qualified) {
    return qualified.substr(qualified.find_last_of(".:#\\") + 1); // npos + 1 is 0
}

/// Of both, sorted, each once.
std::vector<std::string_view> both_of(std::span<const std::string_view> a,
                                      std::span<const std::string_view> b);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP
