// The list of every test file, which `ulsp affected` prints where nothing bounds the change: what
// is on it, what exit 1 says of it, and `sure`, the tests that proven edges tie to the change.
#include "cli_fixture.hpp"

#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;
using Files = std::vector<std::pair<std::string, std::string>>;

class CliAffectedEvery : public CliFixture {
protected:
    void index(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        EXPECT_EQ(run({"init"}).exit, Exit::ok);
    }

    /// `field` of the `data` that `affected args --json` answers: its strings, a line each.
    std::string field(std::string_view name, std::vector<std::string_view> args) {
        args.insert(args.begin(), "affected");
        args.push_back("--json");
        const auto json = run(args).json();
        std::string out;
        for (const auto& each : json.root().require("data").require(name).elements()) {
            out += std::string(each.as_string()) + "\n";
        }
        return out;
    }
};

/// `leaf()`, a test of it, and one that has nothing to do with it.
Files leaf() {
    return {{"pkg/leaf.py", "def leaf():\n    return 1\n"},
            {"tests/test_leaf.py", "from pkg.leaf import leaf\n\n\n"
                                   "def test_leaf():\n    assert leaf()\n"},
            {"tests/test_other.py", "def test_other():\n    assert 1\n"}};
}

// A runner is given these paths: it stops at a fixture in YAML, and at a style sheet.
TEST_F(CliAffectedEvery, OnlyWhatMayBeATestIsListed) {
    Files files = leaf();
    files.emplace_back("tests/users.yml", "one: 1\n");
    files.emplace_back("tests/page.html", "<p>one</p>\n");
    files.emplace_back("tests/page.css", ".one { color: red }\n");
    files.emplace_back("tests/README.md", "# How to run them\n");
    files.emplace_back("tests/CMakeLists.txt", "add_test(NAME one COMMAND one)\n");
    files.emplace_back("tests/run.sh", "one() { echo 1; }\none\n");
    files.emplace_back("tests/helpers.py", "def help():\n    return 1\n");
    files.emplace_back("src/lib.rs",
                       "pub fn one() -> i32 {\n    1\n}\n\n#[cfg(test)]\nmod tests {\n"
                       "    #[test]\n    fn is_one() {\n        super::one();\n    }\n}\n");
    index(files);
    const auto r = run({"affected", "bun.lock"});
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_EQ(r.out, "src/lib.rs\ntests/helpers.py\ntests/run.sh\ntests/test_leaf.py\n"
                     "tests/test_other.py\n");
    // Bash has no rule that says what a test is: `check.sh` outside of `tests/` would be missed.
    EXPECT_EQ(field("no_test_rule", {"bun.lock"}), "bash\n");
}

// A name is not enough: a program has a `test_file?` and a `test_connection`, and a page shows how
// to write a test. A runner that is given such a file stops, or runs the program.
TEST_F(CliAffectedEvery, WhatOnlyLooksLikeATestIsNot) {
    const std::string test = "class TillTest < Minitest::Test\n  def test_it\n  end\nend\n";
    index({{"lib/suite.rb", "class Suite\n  def test_file?(name) = name\nend\n"},
           {"lib/order.rb", "class Order\n  class << self\n    def test_order = 1\n  end\nend\n"},
           {"app/page_actions.rb", "module PageActions\n  def test_webhook\n  end\nend\n"},
           {"app/hooks_controller.rb",
            "class HooksController < ApplicationController\n  def test_delivery\n  end\nend\n"},
           {"lib/tester.rb", "class SpecDriver\n  def test_on(thread) = thread\nend\n"},
           {"pkg/db.py", "class Db:\n    def test_connection(self):\n        return 1\n"},
           {"skills/jobs.md", "# Jobs\n\n```ruby\n" + test + "```\n"},
           {"test/dummy/Gemfile", "gem 'rails'\n"},
           {"test/dummy/Rakefile", "task :one\n"},
           {"test/dummy/config.ru", "run App\n"},
           // And these are tests wherever they stand.
           {"checks/till.rb", test},
           {"checks/anonymous.rb", "Class.new(Minitest::Test) do\n  def test_it\n  end\nend\n"},
           {"polls/tests.py", "class PollTests(TestCase):\n    def test_it(self):\n        pass\n"},
           {"polls/plain.py", "def test_it():\n    assert 1\n"},
           // A module of tests that others include, and a helper: their path says so.
           {"test/shared.rb", "module Shared\n  def test_shared\n  end\nend\n"},
           {"test/helper.rb", "def help = 1\n"}});
    EXPECT_EQ(run({"affected", "bun.lock"}).out,
              "checks/anonymous.rb\nchecks/till.rb\npolls/plain.py\npolls/tests.py\n"
              "test/helper.rb\ntest/shared.rb\n");
}

// The index knows every test but this one, and it is what was changed.
TEST_F(CliAffectedEvery, AChangedTestTheIndexDoesNotHaveIsExitOne) {
    index(leaf());
    spit(repo() / "tests/run.unheard", "check one\n");
    spit(repo() / "tests/logo.png", std::string("\x89PNG\0\0", 6));
    spit(repo() / "tests/big.unheard.yml", "one: 1\n");
    spit(repo() / "notes.unheard", "one\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"affected", "tests/run.unheard"});
    EXPECT_EQ(r.exit, Exit::verdict_false);
    EXPECT_EQ(r.out, "tests/test_leaf.py\ntests/test_other.py\n");
    EXPECT_NE(r.err.find("ulsp: not listed, for the index does not have it: tests/run.unheard was "
                         "changed and may be a test\n"),
              std::string::npos)
        << r.err;
    EXPECT_EQ(field("tests_not_indexed", {"tests/run.unheard"}), "tests/run.unheard\n");
    // Deleted, a picture, or no test by its path: every test file is all there is to run.
    for (const std::string_view path :
         {"tests/gone.unheard", "tests/test_gone.py", "tests/logo.png", "notes.unheard"}) {
        const auto other = run({"affected", path});
        EXPECT_EQ(other.exit, Exit::ok) << path << other.err;
        EXPECT_EQ(other.out, r.out) << path;
        EXPECT_EQ(field("tests_not_indexed", {path}), "") << path;
    }
}

// Nothing printed is "run nothing", which here is not proven.
TEST_F(CliAffectedEvery, AnEmptyListOfEveryTestIsExitOne) {
    index({{"pkg/leaf.py", "def leaf():\n    return 1\n"},
           {"pkg/cli.py", "def main():\n    return 1\n"},
           {"pkg/load.py", "import pkg.leaf\n"}});
    for (const std::string_view path : {"bun.lock", "pkg/cli.py"}) {
        const auto r = run({"affected", path});
        EXPECT_EQ(r.exit, Exit::verdict_false) << path;
        EXPECT_EQ(r.out, "") << path;
        EXPECT_NE(r.err.find("ulsp: the index knows no test file here\n"), std::string::npos)
            << path << r.err;
    }
    const auto bounded = run({"affected", "pkg/leaf.py"});
    EXPECT_EQ(bounded.exit, Exit::ok) << bounded.err;
    EXPECT_EQ(bounded.out, "");
}

// What was changed itself says more than what it leads to, and a pipeline's log has one line.
TEST_F(CliAffectedEvery, TheReasonThatSaysMostStandsAlone) {
    Files files = leaf();
    files.emplace_back("pkg/cli.py", "from pkg.leaf import leaf\n\n\ndef main():\n    leaf()\n");
    files.emplace_back("pkg/late.py", "from pkg.leaf import leaf\n\n\ndef main():\n    leaf()\n");
    files.emplace_back("config/app.yml", "name: x\n");
    index(files);
    const auto line = [&](std::vector<std::string_view> args) {
        args.insert(args.begin(), "affected");
        return run(args).err;
    };
    const std::string every = "ulsp: every test file is listed: ";
    EXPECT_EQ(line({"pkg/leaf.py", "uv.lock"}),
              every + "uv.lock is not indexed, so what depends on it is unknown\n");
    EXPECT_EQ(line({"config/app.yml"}),
              every + "nothing indexed uses the changed file (config/app.yml)\n");
    EXPECT_EQ(line({"pkg/leaf.py"}),
              every +
                  "the change reaches function main (pkg/cli.py:4), which a request, a process or "
                  "a framework may start (and 1 more reason)\n");
}

// Proven edges alone, the nearest first: the test beside it, the one two calls away, and none
// that only spells the name, or that has an instance of the class.
TEST_F(CliAffectedEvery, SureIsProvenAndTheNearestFirst) {
    index({{"pkg/leaf.py", "class Leaf:\n    def fall(self):\n        return 1\n\n\n"
                           "def leaf():\n    return 1\n"},
           {"pkg/tree.py", "from pkg.leaf import leaf\n\n\ndef tree():\n    return leaf()\n"},
           {"tests/test_a_far.py", "from pkg.tree import tree\n\n\n"
                                   "def test_far():\n    assert tree()\n"},
           {"tests/test_near.py", "from pkg.leaf import leaf\n\n\n"
                                  "def test_near():\n    assert leaf()\n"},
           {"tests/test_guess.py", "def test_guess(plugin):\n    assert plugin.leaf()\n"},
           {"tests/test_other.py", "def test_other():\n    assert 1\n"}});
    const std::string sure = "tests/test_near.py\ntests/test_a_far.py\n";
    EXPECT_EQ(field("sure", {"pkg/leaf.py"}), sure);
    EXPECT_EQ(field("sure", {"pkg/leaf.py", "bun.lock"}), sure) << "also beside every test";
    EXPECT_EQ(field("sure", {"pkg/leaf.py", "--depth", "1"}), "tests/test_near.py\n");
    EXPECT_EQ(field("sure", {"bun.lock"}), "");
    const auto bounded = field("paths", {"pkg/leaf.py"});
    EXPECT_EQ(bounded, "tests/test_a_far.py\ntests/test_guess.py\ntests/test_near.py\n");
    EXPECT_NE(run({"affected", "pkg/leaf.py", "--json"}).out.find("\"all\":false"),
              std::string::npos);
}

} // namespace
} // namespace ulsp::test
