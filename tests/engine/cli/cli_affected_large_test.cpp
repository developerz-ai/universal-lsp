// What `ulsp affected` says of a file over the 4 MiB that an index takes: a test is on the list, or
// named as one that was not searched, and data beside the tests is neither.
#include "cli_affected_fixture.hpp"

#include <algorithm>
#include <cstdint>

namespace ulsp::test {
namespace {

class CliAffectedLarge : public CliAffected {};

// It is in no index, and its text is read all the same: one that writes the name, wherever, may run
// the change, and one that writes none of its names is no doubt.
TEST_F(CliAffectedLarge, ATestThatIsTooLargeToBeIndexedIsSearchedToItsEnd) {
    auto files = python("tests/test_leaf.py", "def test_leaf():\n    assert leaf()\n");
    const std::string padding(std::size_t{5} << 20, '\n');
    const std::string test = "from pkg import leaf as it\n\n\ndef test_large():\n    assert it\n";
    files.emplace_back("tests/test_large.py", "");
    for (const auto& text : {test + padding, padding + test}) {
        files.back().second = text;
        expect_whole(affected(files, "pkg/leaf.py"), "tests/test_leaf.py\ntests/test_large.py\n");
    }
    files.back().second = "def test_large():\n    assert leaflet(a_leaf)\n" + padding;
    expect_whole(affected(files, "pkg/leaf.py"), "tests/test_leaf.py\n");
    const auto impact = run({"impact", "pkg/leaf.py:leaf"});
    EXPECT_EQ(impact.out.find("over the 4 MiB index limit"), std::string::npos) << impact.out;
}

// Past 64 MiB nobody reads it, and what its beginning does not write rules nothing out.
TEST_F(CliAffectedLarge, ATestThatIsTooLargeToBeSearchedIsNamed) {
    auto files = python("tests/test_leaf.py", "def test_leaf():\n    assert leaf()\n");
    files.emplace_back("tests/test_large.py", std::string(std::size_t{9} << 10, '\n'));
    static_cast<void>(affected(files, "pkg/leaf.py"));
    fs::resize_file(repo() / "tests/test_large.py", (std::uintmax_t{64} << 20) + 1);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto gap = run({"affected", "pkg/leaf.py"});
    EXPECT_EQ(gap.out, "tests/test_leaf.py\n");
    EXPECT_EQ(gap.exit, Exit::verdict_false);
    EXPECT_NE(
        gap.err.find("incomplete test coverage: over the 4 MiB index limit: tests/test_large.py"),
        std::string::npos)
        << gap.err;
    // It is asked what depends on a change, not for a list to run: it names the gap all the same.
    const auto impact = run({"impact", "pkg/leaf.py:leaf"});
    EXPECT_EQ(impact.exit, Exit::ok) << impact.out << impact.err;
    EXPECT_NE(impact.out.find("over the 4 MiB index limit: tests/test_large.py"), std::string::npos)
        << impact.out;
}

// With each indexed test on the list the walk was at its end, before it had asked who writes the
// names.
TEST_F(CliAffectedLarge, ATestThatIsTooLargeIsNamedBesideAListOfAllTheOthers) {
    auto files = python("tests/test_leaf.py", "def test_leaf():\n    assert leaf()\n");
    files.back() = {"tests/test_large.py",
                    "from pkg.leaf import leaf\n\n\ndef test_large():\n    assert leaf()\n" +
                        std::string(std::size_t{5} << 20, '\n')};
    const auto r = affected(files, "pkg/leaf.py");
    EXPECT_EQ(r.out, "tests/test_leaf.py\ntests/test_large.py\n");
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    const auto sure = run({"affected", "pkg/leaf.py", "--sure"});
    EXPECT_EQ(sure.out, "tests/test_leaf.py\n");
}

// The change reaches the program's `main`, so every test may break: that one too, which starts the
// program and writes no name of it.
TEST_F(CliAffectedLarge, EveryTestFileIsNotOneThatIsTooLargeToBeIndexed) {
    auto files = python("pkg/cli.py", "def main():\n    return leaf()\n");
    files.emplace_back("tests/test_large.py", "def test_large(browser):\n    browser.get(\"/\")\n" +
                                                  std::string(std::size_t{5} << 20, '\n'));
    const auto r = affected(files, "pkg/leaf.py");
    EXPECT_EQ(r.out, "tests/test_other.py\n");
    EXPECT_EQ(r.exit, Exit::verdict_false);
    const std::string said =
        "incomplete test coverage: over the 4 MiB index limit: tests/test_large.py";
    EXPECT_NE(r.err.find(said), std::string::npos) << r.err;
    // That each test of the index is on the list by its own call of `main` says nothing of it.
    files[2] = {"tests/test_cli.py",
                "from pkg.cli import main\n\n\ndef test_cli():\n    assert main()\n"};
    const auto called = affected(files, "pkg/leaf.py");
    EXPECT_EQ(called.out, "tests/test_cli.py\n");
    EXPECT_EQ(called.exit, Exit::verdict_false);
    EXPECT_NE(called.err.find(said), std::string::npos) << called.err;
}

TEST_F(CliAffectedLarge, UnrelatedLargeDataAndSourcesAreNotTestGaps) {
    auto files = python("tests/test_leaf.py", "def test_leaf():\n    assert leaf()\n");
    const std::string padding(std::size_t{5} << 20, '\n');
    files.emplace_back("data/dump.csv", "a,b\n1,2\n" + padding);
    files.emplace_back("tests/fixtures/uri.perf.data.txt", "leaf\n" + padding);
    files.emplace_back("tests/baselines/huge.types", "leaf\n" + padding);
    files.emplace_back("pkg/tables.py", "TABLE = 1\n" + padding);
    files.emplace_back("pkg/big.rs", "pub fn table() {}\n" + padding);
    expect_whole(affected(files, "pkg/leaf.py"), "tests/test_leaf.py\n");
    files.back().second = "pub fn table() { leaf(); }\n" + padding;
    static_cast<void>(affected(files, "pkg/leaf.py"));
    const auto r = run({"affected", "pkg/leaf.py", "--json"});
    const auto data = r.json();
    const auto fields = data.root().require("data");
    EXPECT_EQ(r.exit, Exit::verdict_false) << r.out << r.err;
    EXPECT_TRUE(fields.require("test_files_over_limit").elements().empty()) << r.out;
    const auto large = fields.require("too_large").elements();
    ASSERT_EQ(large.size(), 1U) << r.out;
    EXPECT_EQ(large.front().as_string(), "pkg/big.rs");
}

// Nobody knows what reads it: that it is no test itself does not make the list whole.
TEST_F(CliAffectedLarge, ChangedLargeDataOfTheTestsIsSaidNotToBeIndexed) {
    auto files = python("tests/test_leaf.py", "def test_leaf():\n    assert leaf()\n");
    files.emplace_back("tests/fixtures/dump.txt", std::string(std::size_t{5} << 20, '\n'));
    const auto r = affected(files, "tests/fixtures/dump.txt");
    EXPECT_EQ(r.exit, Exit::verdict_false) << r.out;
    EXPECT_NE(r.err.find("the index does not have it: tests/fixtures/dump.txt"), std::string::npos)
        << r.err;
}

// A pattern of a directory has its data too, which starts no program.
TEST_F(CliAffectedLarge, LargeDataBesideAnOutsideTestLeavesTheListAsShort) {
    auto files = python("pkg/cli.py", "def main():\n    return leaf()\n");
    files.emplace_back("tests/e2e/test_cli.py", "def test_cli(browser):\n    browser.get(\"/\")\n");
    files.emplace_back("tests/e2e/dump.txt", std::string(std::size_t{5} << 20, '\n'));
    files.emplace_back("ulsp.toml", "[affected]\noutside = [\"tests/e2e/**\"]\n");
    expect_whole(affected(files, "pkg/leaf.py"), "tests/e2e/test_cli.py\n");
    // Alone it is no reason to take the pattern: with no test that starts the program, the list
    // would be short, and say nothing of it.
    files.back().second = "[affected]\noutside = [\"tests/e2e/*.txt\"]\n";
    const auto refused = affected(files, "pkg/leaf.py");
    EXPECT_NE(refused.exit, Exit::ok) << refused.out;
    EXPECT_EQ(refused.out, "");
    EXPECT_NE(refused.err.find("'tests/e2e/*.txt' matches no test file"), std::string::npos)
        << refused.err;
}

TEST_F(CliAffectedLarge, AChangedOverLimitTestSelectsItselfWithoutANameMatch) {
    auto files = python("tests/test_leaf.py", "def test_leaf():\n    assert leaf()\n");
    files.emplace_back("tests/test_large.py", "def test_large():\n    assert True\n" +
                                                  std::string(std::size_t{5} << 20, '\n'));
    static_cast<void>(affected(files, "tests/test_large.py"));
    const auto r = run({"affected", "tests/test_large.py", "--json"});
    const auto data = r.json();
    const auto fields = data.root().require("data");
    EXPECT_TRUE(std::ranges::any_of(fields.require("paths").elements(), [](const auto& path) {
        return path.as_string() == "tests/test_large.py";
    })) << r.out;
    EXPECT_TRUE(fields.require("tests_not_indexed").elements().empty()) << r.out;
}

TEST_F(CliAffectedLarge, AnOverLimitOutsideTestLeavesTheListUnbounded) {
    auto files = python("pkg/cli.py", "def main():\n    return leaf()\n");
    files.emplace_back("src/lib.rs",
                       "#[test]\nfn checks() {}\n" + std::string(std::size_t{5} << 20, '\n'));
    files.emplace_back("ulsp.toml", "[affected]\noutside = [\"src/lib.rs\"]\n");
    static_cast<void>(affected(files, "pkg/leaf.py"));
    const auto r = run({"affected", "pkg/leaf.py", "--json"});
    const auto data = r.json();
    const auto fields = data.root().require("data");
    EXPECT_EQ(r.exit, Exit::verdict_false) << r.out << r.err;
    EXPECT_TRUE(fields.require("all").as_bool()) << r.out;
    EXPECT_EQ(fields.require("paths").elements().size(), 1U) << r.out;
    EXPECT_EQ(fields.require("test_files_over_limit").elements().front().as_string(), "src/lib.rs");
}

} // namespace
} // namespace ulsp::test
