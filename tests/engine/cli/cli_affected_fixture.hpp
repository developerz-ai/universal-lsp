// What the suites of `ulsp affected` ask: a repository of a few files, and its list for one change.
#ifndef ULSP_TESTS_CLI_AFFECTED_FIXTURE_HPP
#define ULSP_TESTS_CLI_AFFECTED_FIXTURE_HPP

#include "cli_fixture.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

class CliAffected : public CliFixture {
protected:
    using Exit = cli::Exit;
    using Files = std::vector<std::pair<std::string, std::string>>;

    /// What `affected changed` answers in a repository of `files` alone.
    CliRun affected(const Files& files, const std::string& changed) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        EXPECT_EQ(run({"init"}).exit, Exit::ok);
        return run({"affected", changed});
    }

    static void expect_whole(const CliRun& r, const std::string& tests) {
        EXPECT_EQ(r.out, tests);
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.err, "");
    }

    /// Nothing bounds the change, for `reason`: `tests` are all there are.
    static void expect_every(const CliRun& r, const std::string& tests, const std::string& reason) {
        EXPECT_EQ(r.out, tests);
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: ")) << r.err;
        EXPECT_NE(r.err.find(reason), std::string::npos) << r.err;
        EXPECT_EQ(std::ranges::count(r.err, '\n'), 1) << r.err;
    }

    /// `def leaf()` in Python and one that calls it from `path`.
    static Files python(const std::string& path, const std::string& text) {
        return {{"pkg/leaf.py", "def leaf():\n    return 1\n"},
                {path, "from pkg.leaf import leaf\n\n\n" + text},
                {"tests/test_other.py", "def test_other(browser):\n    browser.get(\"/\")\n"}};
    }
};

} // namespace ulsp::test

#endif // ULSP_TESTS_CLI_AFFECTED_FIXTURE_HPP
