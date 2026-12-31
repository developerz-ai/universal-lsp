// A workspace as it is after a diff, asked what the diff took away.
#ifndef ULSP_TESTS_ENGINE_CLI_GONE_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_CLI_GONE_FIXTURE_HPP

#include "cli_fixture.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

using Files = std::vector<std::pair<std::string, std::string>>;
using Paths = std::vector<std::string>;

class CliGone : public CliFixture {
protected:
    /// An index of `files`, which are the workspace after the diff.
    void index(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        const auto r = run({"init"});
        ASSERT_EQ(r.exit, cli::Exit::ok) << r.err;
    }

    /// The tests to run for `diff`.
    Paths affected(const std::string& diff) {
        const auto r = run({"affected", "--diff", "-"}, diff);
        EXPECT_EQ(r.exit, cli::Exit::ok) << r.err;
        Paths out;
        std::istringstream lines(r.out);
        for (std::string line; std::getline(lines, line);) {
            out.push_back(line);
        }
        return out;
    }

    /// `path:line` of all that `impact` says still writes what `diff` takes away, after the name of
    /// that: `delta tests/test_delta.py:1`.
    Paths still_written(const std::string& diff) {
        const auto r = run({"impact", "--diff", "-", "--json"}, diff);
        const auto json = r.json();
        const auto gone = json.root().require("data").field("gone");
        Paths out;
        if (!gone.present()) {
            ADD_FAILURE() << r.out;
            return out;
        }
        for (const auto& each : gone.elements()) {
            for (const auto& use : each.require("uses").elements()) {
                out.push_back(std::string(each.require("name").as_string()) + " " +
                              std::string(use.require("path").as_string()) + ":" +
                              std::to_string(use.require("line").as_int()));
            }
        }
        return out;
    }
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CLI_GONE_FIXTURE_HPP
