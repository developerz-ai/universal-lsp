// The list of every test file, which `ulsp affected` prints where nothing bounds the change: what
// is on it, what exit 1 says of it, and `sure`, the tests that proven edges tie to the change.
#include "cli_fixture.hpp"

#include <algorithm>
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

/// How the line on stderr ends where no test is proven, and what it says of a start that the
/// configuration can bound.
const std::string kNone = "; no proven edge ties one of them to the change\n";
const std::string kOutside = "; [affected] outside in ulsp.toml says which tests do";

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
    EXPECT_EQ(r.out, "src/lib.rs\ntests/test_leaf.py\ntests/test_other.py\n");
    // It may be how some tests are run, and a list that lacks it says so.
    EXPECT_EQ(field("unlisted", {"bun.lock"}), "tests/run.sh\n");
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
           // A module of tests that others include, and a helper, which has none.
           {"test/shared.rb", "module Shared\n  def test_shared\n  end\nend\n"},
           {"test/helper.rb", "def help = 1\n"}});
    EXPECT_EQ(run({"affected", "bun.lock"}).out,
              "checks/anonymous.rb\nchecks/till.rb\npolls/plain.py\npolls/tests.py\n"
              "test/shared.rb\n");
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

// What a link leads to is no file of the repository: git tells of the link, and of nothing below
// one that is a directory. Its name says what it is, and nobody reads what is behind it.
TEST_F(CliAffectedEvery, AChangedLinkIsJudgedByItsNameAlone) {
    index(leaf());
    const auto outside = scratch_.path() / "outside";
    spit(outside / "test_out.py", "def test_out():\n    assert 1\n");
    spit(outside / "secret", std::string("\x89PNG\0\0", 6));
    std::error_code error;
    fs::create_symlink(outside / "secret", repo() / "tests/test_link.py", error);
#ifdef _WIN32
    if (error == std::errc::permission_denied || error.value() == 1314) {
        GTEST_SKIP() << "Creating a Windows symlink requires Developer Mode or elevation";
    }
#endif
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink(outside / "test_out.py", repo() / "tests/linked.unheard");
    fs::create_directory_symlink(outside, repo() / "tests/there");
    // A picture is no test, and that it leads to one nobody knows who does not follow it.
    for (const std::string link : {"tests/test_link.py", "tests/linked.unheard", "tests/there"}) {
        EXPECT_EQ(field("tests_not_indexed", {link}), link + "\n");
    }
    EXPECT_EQ(field("tests_not_indexed", {"tests/there/test_out.py"}), "");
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
    const std::string few = "; --sure lists the 1 of 2 that proven edges tie to the change\n";
    EXPECT_EQ(line({"pkg/leaf.py", "uv.lock"}),
              every +
                  "uv.lock is not indexed, so what depends on it is unknown (and 2 more reasons)" +
                  few);
    EXPECT_EQ(line({"config/app.yml"}), every +
                                            "nothing indexed uses the changed file "
                                            "(config/app.yml)" +
                                            kNone);
    EXPECT_EQ(line({"pkg/leaf.py"}),
              every +
                  "the change reaches function main (pkg/cli.py:4), which a request, a process or "
                  "a framework may start (and 1 more reason)" +
                  kOutside + few);
}

// `x.empty?` in a Rakefile may be the one of any class. That it is started is no reason to name
// first, where a proven one is there, and a guess is called one where nothing else is.
TEST_F(CliAffectedEvery, AGuessIsNoReasonBeforeAProvenOne) {
    Files files{{"lib/crew.rb", "class Crew\n  def empty? = true\n\n  def go = 1\nend\n"},
                {"lib/other.rb", "class Other\n  def empty? = false\nend\n"},
                {"Rakefile", "task(:one) if ARGV.empty?\n"},
                {"test/other_test.rb", "class OtherTest < Minitest::Test\n  def test_it\n"
                                       "    assert 1\n  end\nend\n"}};
    index(files);
    const std::string every = "ulsp: every test file is listed: the change ";
    const std::string starts = ", which a request, a process or a framework may start";
    EXPECT_EQ(run({"affected", "lib/crew.rb"}).err,
              every + "may reach file (Rakefile) by a guessed use of `Crew::empty?`" + starts +
                  kNone);
    const auto guess = run({"affected", "lib/crew.rb", "--json"}).json();
    std::string guessed;
    for (const auto& doubt : guess.root().require("data").require("doubts").elements()) {
        if (doubt.require("path").as_string() == "Rakefile") {
            EXPECT_FALSE(doubt.require("proven").as_bool());
            guessed = doubt.require("guessed").as_string();
        }
    }
    EXPECT_EQ(guessed, "Crew::empty?");

    files.emplace_back("bin/crew", "#!/usr/bin/env ruby\nCrew.new.go\n");
    index(files);
    EXPECT_EQ(run({"affected", "lib/crew.rb"}).err, every + "reaches file (bin/crew)" + starts +
                                                        " (and 1 more reason)" + kOutside + kNone);
    const auto both = run({"affected", "lib/crew.rb", "--json"}).json();
    for (const auto& doubt : both.root().require("data").require("doubts").elements()) {
        const bool proven = doubt.require("path").as_string() == "bin/crew";
        EXPECT_EQ(doubt.require("proven").as_bool(), proven);
        EXPECT_EQ(doubt.field("guessed").present(), !proven);
    }
}

// The place to look at first: the path that sorts first may be a program five calls away.
TEST_F(CliAffectedEvery, TheNearestProvenPlaceIsTheReason) {
    Files files = leaf();
    files.emplace_back("pkg/tree.py", "from pkg.leaf import leaf\n\n\ndef tree():\n    leaf()\n");
    files.emplace_back("bin/far.py", "from pkg.tree import tree\n\n\ndef main():\n    tree()\n");
    files.emplace_back("bin/near.py", "from pkg.leaf import leaf\n\n\ndef main():\n    leaf()\n");
    index(files);
    EXPECT_EQ(run({"affected", "pkg/leaf.py"}).err,
              "ulsp: every test file is listed: the change reaches function main (bin/near.py:4), "
              "which a request, a process or a framework may start (and 1 more reason)" +
                  kOutside + "; --sure lists the 1 of 2 that proven edges tie to the change\n");
}

// Proven comes before guessed, whatever starts there: a program says more than what a test
// framework loads, but not where only a guess leads to it.
TEST_F(CliAffectedEvery, WhatTheTestsLoadComesBeforeAGuessedStart) {
    Files files = leaf();
    // Built on something, or no guess would lead on from it: who has one of these wrote its name.
    files.emplace_back("pkg/gate.py", "class Gate(Hatch):\n    def is_open(self):\n"
                                      "        return 1\n\n\n"
                                      "def gate():\n    return 1\n");
    files.emplace_back("pkg/door.py", "class Door:\n    def is_open(self):\n        return 1\n");
    files.emplace_back("bin/run.py", "import sys\n\n\ndef main():\n    sys.argv[0].is_open()\n");
    files.emplace_back("tests/serve.py",
                       "from pkg.gate import gate\n\n\ndef main():\n    gate()\n");
    files.emplace_back("compose.yml", "command: python tests/serve.py\n");
    index(files);
    EXPECT_EQ(run({"affected", "pkg/gate.py"}).err,
              "ulsp: every test file is listed: the change reaches function main "
              "(tests/serve.py:4), which a test framework loads and no test names "
              "(and 1 more reason)" +
                  kNone + "ulsp: no test runner is given tests/serve.py: not listed\n");
}

// Of two guesses on the way it is the first that whoever reads the line can check: the one of
// what was changed.
TEST_F(CliAffectedEvery, OfSeveralGuessesTheFirstIsNamed) {
    index({{"lib/crew.rb", "class Crew\n  def spare? = true\nend\n"},
           {"lib/other.rb", "class Other\n  def spare? = false\n\n  def deep(x) = 1\nend\n"},
           {"lib/mid.rb", "class Mid\n  def deep(x) = x.spare?\nend\n"},
           {"Rakefile", "ARGV.deep(1)\n"},
           {"test/other_test.rb", "class OtherTest < Minitest::Test\n  def test_it\n"
                                  "    assert 1\n  end\nend\n"}});
    EXPECT_EQ(run({"affected", "lib/crew.rb"}).err,
              "ulsp: every test file is listed: the change may reach file (Rakefile) by a guessed "
              "use of `Crew::spare?`, which a request, a process or a framework may start" +
                  kNone);
}

// `test_kinds.rb` may be the test of `kinds.rb`: its name alone says so. A file has no name of its
// own, and `guessed` was empty.
TEST_F(CliAffectedEvery, AFileThatIsGuessedAtIsNamedByItsPath) {
    index({{"lib/kinds.rb", "Profiles.define \"kinds\" do\n  1\nend\n"},
           {"lib/test_kinds.rb", "Profiles.define \"test_kinds\" do\n  2\nend\n"},
           {"test/other_test.rb", "class OtherTest < Minitest::Test\n  def test_it\n"
                                  "    assert 1\n  end\nend\n"}});
    const auto json = run({"affected", "lib/kinds.rb", "--json"}).json();
    std::string guessed;
    for (const auto& doubt : json.root().require("data").require("doubts").elements()) {
        if (doubt.require("path").as_string() == "lib/test_kinds.rb") {
            guessed = doubt.require("guessed").as_string();
        }
    }
    EXPECT_EQ(guessed, "lib/kinds.rb");
}

// An edited index keeps the numbers of the definitions that are gone until they are a share of all
// of them, and they are in no file: `sure` went through all numbers, and wrote outside its list.
TEST_F(CliAffectedEvery, ADefinitionThatIsGoneIsInNoFile) {
    Files files = leaf();
    std::string many;
    for (int i = 0; i < 200; ++i) {
        many += "def m" + std::to_string(i) + "():\n    return 1\n\n\n";
    }
    files.emplace_back("pkg/many.py", many);
    files.emplace_back("pkg/old.py", "def one():\n    return 1\n\n\ndef two():\n    return 2\n");
    index(files);
    spit(repo() / "pkg/old.py", "def one():\n    return 1\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(field("sure", {"pkg/leaf.py"}), "tests/test_leaf.py\n");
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
    EXPECT_EQ(bounded, sure + "tests/test_guess.py\n") << "the proven ones first";
    EXPECT_NE(run({"affected", "pkg/leaf.py", "--json"}).out.find("\"all\":false"),
              std::string::npos);
}

// `name="shop.tasks.price"` in the decorator of `price` says what a queue calls it, and is no use
// of it: taken for one, the list had the test that a proven edge finds, and said nothing of any
// other.
TEST_F(CliAffectedEvery, ANameInItsOwnDecoratorIsNoUse) {
    Files files = leaf();
    files.emplace_back("pkg/tasks.py", "");
    for (const std::string mark : {"@task(bind=True)", "@task(name=\"price\")",
                                   "@task(name=\"pkg.tasks.price\")", "@task(\"cost\")"}) {
        SCOPED_TRACE(mark);
        files.back().second = "from queue_of import task\n\nfrom pkg.leaf import leaf\n\n\n" +
                              mark + "\ndef price():\n    return leaf()\n";
        index(files);
        const auto r = run({"affected", "pkg/leaf.py"});
        EXPECT_EQ(r.out, "tests/test_leaf.py\ntests/test_other.py\n");
        EXPECT_EQ(r.err, "ulsp: every test file is listed: the change reaches function price "
                         "(pkg/tasks.py:7), which a request, a process or a framework may start" +
                             kOutside +
                             "; --sure lists the 1 of 2 that proven edges tie to the change\n");
    }
    // Where the program writes the name, who runs that is known.
    files.back().second = "from queue_of import task\n\nfrom pkg.leaf import leaf\n\n\n"
                          "@task(name=\"pkg.tasks.price\")\ndef price():\n    return leaf()\n";
    files.emplace_back("pkg/later.py", "from queue_of import send\n\n\ndef later():\n"
                                       "    return send(\"pkg.tasks.price\")\n");
    files.emplace_back("tests/test_later.py", "from pkg.later import later\n\n\n"
                                              "def test_later():\n    assert later()\n");
    index(files);
    EXPECT_EQ(run({"affected", "pkg/leaf.py"}).out, "tests/test_leaf.py\ntests/test_later.py\n");
    // And no less where another part of it calls the function itself.
    files.emplace_back("pkg/shop.py", "from pkg.tasks import price\n\n\ndef buy():\n"
                                      "    return price()\n");
    files.emplace_back("tests/test_shop.py", "from pkg.shop import buy\n\n\n"
                                             "def test_shop():\n    assert buy()\n");
    index(files);
    EXPECT_EQ(run({"affected", "pkg/leaf.py"}).out,
              "tests/test_leaf.py\ntests/test_shop.py\ntests/test_later.py\n");
}

// Django finds a tag by the place of its file, and a page calls it by the name in the decorator.
// That a test imports the file, to call the function itself, does not make it the only one.
TEST_F(CliAffectedEvery, ATemplateTagIsRunByMoreThanWhoImportsItsFile) {
    Files files = leaf();
    files.emplace_back("shop/templatetags/money.py",
                       "from django import template\n\nregister = template.Library()\n\n\n"
                       "@register.filter(\"euro\")\ndef euro_filter(value):\n    return value\n\n\n"
                       "def plain(value):\n    return value\n");
    files.emplace_back("tests/test_money.py",
                       "from shop.templatetags.money import euro_filter, plain\n\n\n"
                       "def test_money():\n    assert euro_filter(1) == plain(1)\n");
    files.emplace_back("tests/test_page.py",
                       "from django.template import Template\n\n\ndef test_page():\n"
                       "    assert Template(\"{% load money %}{{ 1|euro }}\").render()\n");
    index(files);
    const auto of_line = [&](const std::string& line) {
        return run({"affected", "--diff", "-"},
                   "--- a/shop/templatetags/money.py\n+++ b/shop/templatetags/money.py\n@@ -" +
                       line + " +" + line + " @@\n-x\n+y\n")
            .out;
    };
    EXPECT_EQ(of_line("8"), "tests/test_money.py\ntests/test_leaf.py\ntests/test_other.py\n"
                            "tests/test_page.py\n");
    EXPECT_EQ(of_line("12"), "tests/test_money.py\n") << "no template can call this one";
}

// Most of the tests there are, for guesses alone: somebody who has a minute wants the other list,
// and nothing said that there is one, or that this is nearly everything.
TEST_F(CliAffectedEvery, AListOfMostTestsSaysSo) {
    Files files{{"pkg/till.py", "class Till(Desk):\n    def shut(self):\n        return 1\n"},
                {"pkg/door.py", "class Door(Desk):\n    def shut(self):\n        return 2\n"},
                {"tests/test_till.py", "from pkg.till import Till\n\n\n"
                                       "def test_till():\n    assert Till().shut()\n"}};
    for (int i = 100; i < 122; ++i) { // `x` may be either
        files.emplace_back("tests/test_any" + std::to_string(i) + ".py",
                           "def test_any(x):\n    assert x.shut()\n");
    }
    for (int i = 100; i < 108; ++i) {
        files.emplace_back("tests/test_other" + std::to_string(i) + ".py",
                           "def test_other():\n    assert 1\n");
    }
    index(files);
    const auto r = run({"affected", "pkg/till.py"});
    EXPECT_EQ(std::ranges::count(r.out, '\n'), 23) << r.out;
    const std::string most = "ulsp: 23 of all 31 test files are selected; --sure lists the 1 of 23 "
                             "that proven edges tie to the change\n";
    EXPECT_EQ(r.err, most);
    EXPECT_EQ(r.exit, Exit::ok) << "the list is whole";
    const auto cut = run({"affected", "pkg/till.py", "--limit", "5"});
    EXPECT_EQ(std::ranges::count(cut.out, '\n'), 5) << cut.out;
    EXPECT_EQ(cut.err, most + "ulsp: 5 of 23 test files are listed: --limit cut the others\n");
    const auto json = run({"affected", "pkg/till.py", "--json"}).json();
    EXPECT_EQ(json.root().require("summary").as_string(),
              "23 affected tests; 23 of all 31 test files are selected");
    EXPECT_EQ(run({"affected", "pkg/till.py", "--sure"}).out, "tests/test_till.py\n");
}

// A queue starts `price`, whether somebody wrote a test that calls it or not: with one the list was
// that test, and with none it was every test.
TEST_F(CliAffectedEvery, ATestOfItsOwnDoesNotBoundWhatAFrameworkStarts) {
    Files files = leaf();
    files.emplace_back("pkg/tasks.py",
                       "from queue_of import task\n\n\n@task\ndef price():\n    return 1\n");
    files.emplace_back("tests/test_price.py", "from pkg.tasks import price\n\n\n"
                                              "def test_price():\n    assert price()\n");
    index(files);
    const std::string in_price = "--- a/pkg/tasks.py\n+++ b/pkg/tasks.py\n@@ -6 +6 @@\n-x\n+y\n";
    const auto r = run({"affected", "--diff", "-"}, in_price);
    EXPECT_EQ(r.out, "tests/test_price.py\ntests/test_leaf.py\ntests/test_other.py\n");
    EXPECT_NE(r.err.find("the change reaches function price (pkg/tasks.py:5), which a request, a "
                         "process or a framework may start"),
              std::string::npos)
        << r.err;

    // The program calls it, or loads the file for what the decorator does: who runs that is known.
    for (const auto& [code, name] : std::vector<std::pair<std::string, std::string>>{
             {"from pkg.tasks import price\n\n\ndef buy():\n    return price()\n", "buy"},
             {"import pkg.tasks\n\n\ndef run_all():\n    return 2\n", "run_all"}}) {
        SCOPED_TRACE(name);
        Files more = files;
        more.emplace_back("pkg/shop.py", code);
        more.emplace_back("tests/test_shop.py", "from pkg.shop import " + name +
                                                    "\n\n\ndef test_shop():\n    assert " + name +
                                                    "()\n");
        index(more);
        EXPECT_EQ(run({"affected", "--diff", "-"}, in_price).out,
                  "tests/test_price.py\ntests/test_shop.py\n");
    }
}

// What stands beside the tests is there for them: only they use it, and that says who.
TEST_F(CliAffectedEvery, AHelperOfTheTestsUnderADecoratorIsTheirs) {
    Files files = leaf();
    files.emplace_back("tests/helpers.py",
                       "from tools import traced\n\n\n@traced\ndef make():\n    return 1\n");
    files.emplace_back("tests/test_made.py", "from tests.helpers import make\n\n\n"
                                             "def test_made():\n    assert make()\n");
    index(files);
    EXPECT_EQ(run({"affected", "tests/helpers.py"}).out, "tests/test_made.py\n");
}

// `RUNNER = "pkg.runner.Runner"` starts it for whoever reads the setting, and a test of the class
// hid that.
TEST_F(CliAffectedEvery, AClassThatASettingNamesHasMoreThanItsOwnTest) {
    Files files = leaf();
    files.emplace_back("pkg/runner.py",
                       "class Runner(Base):\n    def go(self):\n        return 1\n");
    files.emplace_back("pkg/settings.py", "RUNNER = \"pkg.runner.Runner\"\n");
    files.emplace_back("pkg/start.py", "from pkg import settings\n\n\ndef start():\n"
                                       "    return load(settings.RUNNER)\n");
    files.emplace_back("tests/test_runner.py", "from pkg.runner import Runner\n\n\n"
                                               "def test_runner():\n    assert Runner().go()\n");
    files.emplace_back("tests/test_start.py", "from pkg.start import start\n\n\n"
                                              "def test_start():\n    assert start()\n");
    index(files);
    EXPECT_EQ(run({"affected", "pkg/runner.py"}).out,
              "tests/test_runner.py\ntests/test_start.py\n");
}

} // namespace
} // namespace ulsp::test
