// What the list of `ulsp affected` says: no other test can reach the change. Each case has a
// route no edge of the graph shows. Its test is on the list, or the list is every test file
// (cli_affected_every_test.cpp has what that list is).
#include "cli_fixture.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;
using Files = std::vector<std::pair<std::string, std::string>>;

class CliAffectedWhole : public CliFixture {
protected:
    /// What `affected changed` answers in a repository of `files` alone.
    CliRun affected(const Files& files, const std::string& changed) {
        index(files);
        return run({"affected", changed});
    }

    void index(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        ASSERT_EQ(run({"init"}).exit, Exit::ok);
    }

    static void expect_whole(const CliRun& r, const std::string& tests) {
        EXPECT_EQ(r.out, tests);
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.err, "");
    }

    static std::vector<std::string_view> strings(const rpc::JsonValue& array) {
        std::vector<std::string_view> out;
        for (const auto& value : array.elements()) {
            out.push_back(value.as_string());
        }
        return out;
    }

    void expect_bounded(std::vector<std::string_view> args,
                        const std::vector<std::string_view>& tests,
                        const std::vector<std::string_view>& sure = {}) {
        args.push_back("--json");
        const auto r = run(args);
        ASSERT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.err, "");
        const auto doc = r.json();
        const auto data = doc.root().require("data");
        EXPECT_EQ(strings(data.require("paths")), tests);
        EXPECT_FALSE(data.require("all").as_bool()) << r.out;
        EXPECT_TRUE(data.require("doubts").elements().empty()) << r.out;
        EXPECT_EQ(strings(data.require("sure")), sure);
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

// ActiveJob runs `perform`, and nobody writes that name.
TEST_F(CliAffectedWhole, AMethodAFrameworkCallsLeadsToWhoHasItsClass) {
    const Files files{
        {"app/sync_job.rb", "class SyncJob < ApplicationJob\n  def perform(id)\n"
                            "    Dep.call(id)\n  end\nend\n"},
        {"app/dep.rb", "class Dep\n  def self.call(x) = new(x).call\n"
                       "  def initialize(x)\n    @x = x\n  end\n"
                       "  def call = @x\nend\n"},
        {"test/sync_job_test.rb", "class SyncJobTest < ActiveSupport::TestCase\n  test 'runs' do\n"
                                  "    SyncJob.perform_now(1)\n  end\nend\n"},
        {"test/other_test.rb", "class OtherTest < ActiveSupport::TestCase\n  test 'adds' do\n"
                               "    assert 1 + 1\n  end\nend\n"}};
    expect_whole(affected(files, "app/dep.rb"), "test/sync_job_test.rb\n");
}

// The class is opened twice; the method stands where no test looks.
TEST_F(CliAffectedWhole, AClassOpenedAgainIsStillOneClass) {
    const Files files{
        {"app/sync_job.rb", "class SyncJob\n  def name\n    1\n  end\nend\n"},
        {"app/sync_job/run.rb", "class SyncJob\n  def perform(id)\n    Dep.make(id)\n  end\nend\n"},
        {"app/dep.rb", "class Dep\n  def self.make(x)\n    x\n  end\nend\n"},
        {"test/jobs_test.rb", "class JobsTest < ActiveSupport::TestCase\n  test 'runs' do\n"
                              "    SyncJob.perform_now(1)\n  end\nend\n"}};
    expect_whole(affected(files, "app/dep.rb"), "test/jobs_test.rb\n");
}

// The same in Java: the pool runs `run`.
TEST_F(CliAffectedWhole, AnInterfaceOfALibraryRunsItsMethod) {
    const Files files{
        {"src/main/java/shop/Leaf.java",
         "package shop;\nclass Leaf {\n  static int size() { return 1; }\n}\n"},
        {"src/main/java/shop/Job.java", "package shop;\nclass Job implements Runnable {\n  public "
                                        "void run() { Leaf.size(); }\n}\n"},
        {"src/test/java/shop/PoolTest.java",
         "package shop;\nclass PoolTest {\n  @Test void runs() { pool.submit(new Job()); }\n}\n"}};
    expect_whole(affected(files, "src/main/java/shop/Leaf.java"),
                 "src/test/java/shop/PoolTest.java\n");
}

// In Go nothing says which types an interface is of. Its method changes along with theirs, and
// who calls the interface's runs them.
TEST_F(CliAffectedWhole, AnOverriddenMethodAndWhatOverridesItAreReachedFromEachOther) {
    const Files files{
        {"go.mod", "module m\n"},
        {"move/mover.go", "package move\n\ntype Mover interface {\n\tMove(n int)\n}\n"},
        {"move/drive.go", "package move\n\nfunc Drive(m Mover) {\n\tm.Move(1)\n}\n"},
        {"move/robot.go", "package move\n\ntype Robot struct{}\n\nfunc (r Robot) Move(n int) {}\n"},
        {"move/drive_test.go", "package move\n\nimport \"testing\"\n\n"
                               "func TestDrive(t *testing.T) {\n\tDrive(nil)\n}\n"},
        {"move/robot_test.go", "package move\n\nimport \"testing\"\n\n"
                               "func TestRobot(t *testing.T) {\n\tRobot{}.Move(1)\n}\n"},
        {"count/count.go", "package count\n\nfunc Count() int {\n\treturn 1\n}\n"},
        {"count/count_test.go", "package count\n\nimport \"testing\"\n\n"
                                "func TestCount(t *testing.T) {\n\tCount()\n}\n"}};
    const std::string both = "move/drive_test.go\nmove/robot_test.go\n";
    EXPECT_EQ(affected(files, "move/mover.go").out, both);
    EXPECT_EQ(affected(files, "move/robot.go").out, both);
}

// A call past the candidates one reference may have is no edge, however far from the change.
TEST_F(CliAffectedWhole, ANameNoEdgeExplainsIsFollowedFromEveryHop) {
    Files files = python("pkg/all.py", "def serve_all():\n    return leaf()\n");
    for (int i = 0; i < 40; ++i) {
        files.emplace_back("many/m" + std::to_string(i) + ".py",
                           "def serve_all():\n    return 1\n");
    }
    files.emplace_back("tests/test_late.py",
                       "def test_late(plugin):\n    assert plugin.serve_all()\n");
    expect_whole(affected(files, "pkg/leaf.py"), "tests/test_late.py\n");
}

// Who has one of a test's class wrote the name of that class: no `x.run_one` elsewhere means the
// `run_one` in it, in the program or in a test. Following it was following it to every test there
// is. What helps the tests is used by its name, and so is a function of a test file.
TEST_F(CliAffectedWhole, AMethodInATestLeadsToWhoNamesItsClass) {
    const std::string test_it = " < Minitest::Test\n  def test_it\n    assert ";
    const Files files{
        {"lib/pool.rb", "class Pool\n  def drain(job)\n    job.run_one\n  end\nend\n"},
        {"lib/base.rb", "class Base\n  def run_one\n  end\nend\n"},
        {"test/setup_test.rb", "class SetupTest < Minitest::Test\n  def run_one\n    1\n  end\n\n"
                               "  def test_it\n    assert run_one\n  end\nend\n"},
        {"test/more_test.rb",
         "class MoreTest < SetupTest\n  def test_more\n    assert 1\n  end\nend\n"},
        {"test/pool_test.rb",
         "class PoolTest" + test_it + "Pool.new.drain(Base.new)\n  end\nend\n"},
        {"test/given_test.rb",
         "class GivenTest" + test_it + "go(1)\n  end\n\n  def go(x) = x.run_one\nend\n"},
        {"test/support/jobs.rb", "class FakeJob\n  def run_one\n    2\n  end\nend\n"},
        {"test/fake_test.rb", "class FakeTest" + test_it + "FakeJob.new\n  end\nend\n"}};
    expect_whole(affected(files, "test/setup_test.rb"), "test/more_test.rb\ntest/setup_test.rb\n");
    const auto support = run({"affected", "test/support/jobs.rb"});
    for (const std::string test :
         {"test/fake_test.rb\n", "test/given_test.rb\n", "test/pool_test.rb\n"}) {
        EXPECT_NE(support.out.find(test), std::string::npos) << test << support.out;
    }
}

// `should 'shut' do` is a test of shoulda's, and its file no fixture that others may use.
TEST_F(CliAffectedWhole, AFileOfShouldaTestsIsATestFile) {
    const Files files{{"app/till.rb", "class Till\n  def shut = 1\nend\n"},
                      {"test/till_test.rb",
                       "class TillTest < ActiveSupport::TestCase\n  context '#shut' do\n"
                       "    should 'shut' do\n      assert Till.new.shut\n    end\n"
                       "  end\nend\n"},
                      {"test/other_test.rb", "class OtherTest < ActiveSupport::TestCase\n"
                                             "  should 'add' do\n    assert 1 + 1\n  end\nend\n"}};
    expect_whole(affected(files, "app/till.rb"), "test/till_test.rb\n");
    expect_whole(run({"affected", "test/till_test.rb"}), "test/till_test.rb\n");
}

// In the program a `test_it` is no test, but this file's path says that a runner starts it: it is
// no fixture that any other may be given.
TEST_F(CliAffectedWhole, AMethodCalledLikeATestIsOneBesideTheTests) {
    const std::string test_it = "\n  def test_it\n    assert 1\n  end\nend\n";
    const Files files{{"test/probe.rb", "class Probe" + test_it},
                      {"test/other_test.rb", "class OtherTest < Minitest::Test" + test_it}};
    expect_whole(affected(files, "test/probe.rb"), "test/probe.rb\n");
}

TEST_F(CliAffectedWhole, AFunctionOfATestFileLeadsToTheTestsThatWriteItsName) {
    const Files files{{"tests/test_make.py", "def make():\n    return 1\n\n\n"
                                             "def test_make():\n    assert make()\n"},
                      {"tests/test_given.py", "def test_given(helpers):\n    helpers.make()\n"},
                      {"pkg/shop.py", "def open_it(x):\n    return x.make()\n"},
                      {"tests/test_shop.py", "from pkg.shop import open_it\n\n\n"
                                             "def test_shop():\n    open_it(1)\n"}};
    expect_whole(affected(files, "tests/test_make.py"),
                 "tests/test_given.py\ntests/test_make.py\n");
}

// Rust's tests stand in the file they test, and GoogleTest's where the project puts them.
TEST_F(CliAffectedWhole, AFileWithATestInItIsATestFile) {
    const Files rust{{"Cargo.toml", "[package]\nname = \"x\"\nversion = \"0.1.0\"\n"},
                     {"src/lib.rs", "mod a;\nmod b;\n"},
                     {"src/a.rs", "pub fn size() -> u32 {\n    1\n}\n"},
                     {"src/b.rs", "use crate::a::size;\n\npub fn twice() -> u32 {\n"
                                  "    size() * 2\n}\n\n#[cfg(test)]\nmod tests {\n"
                                  "    use super::*;\n\n    #[test]\n    fn doubles() {\n"
                                  "        assert_eq!(twice(), 2);\n    }\n}\n"}};
    expect_whole(affected(rust, "src/a.rs"), "src/b.rs\n");
    const Files cpp{{"src/size.h", "int size();\n"},
                    {"src/size.cc", "#include \"size.h\"\nint size() { return 1; }\n"},
                    {"src/size_unittest.cc", "#include \"size.h\"\n#include <gtest/gtest.h>\n"
                                             "TEST(Size, IsOne) { EXPECT_EQ(size(), 1); }\n"}};
    expect_whole(affected(cpp, "src/size.cc"), "src/size_unittest.cc\n");
}

// `int size();` alone in a header is C's, which says nothing of the parameters, and no edge joins
// it to the definition (ADR 0020). The other function of the file has users: without this the
// list was short of a test and the exit code 0.
TEST_F(CliAffectedWhole, AFunctionThatMayBeTheOneDeclaredElsewhereIsFollowed) {
    const Files files{{"src/size.h", "int size();\nint area(int side);\n"},
                      {"src/size.cc", "#include \"size.h\"\nint size() { return 1; }\n"
                                      "int area(int side) { return side * side; }\n"},
                      {"tests/area_test.cc", "#include \"../src/size.h\"\n"
                                             "TEST(Area, Squares) { EXPECT_EQ(area(2), 4); }\n"},
                      {"tests/measure_test.cc", "#include \"../src/size.h\"\n"
                                                "TEST(Size, IsOne) { EXPECT_EQ(size(), 1); }\n"}};
    expect_whole(affected(files, "src/size.cc"), "tests/area_test.cc\ntests/measure_test.cc\n");
}

TEST_F(CliAffectedWhole, TheWalkGoesToItsEndUnlessDepthSaysLess) {
    Files files = python("pkg/f0.py", "def f0():\n    return leaf()\n");
    for (int i = 1; i <= 12; ++i) {
        const auto n = std::to_string(i);
        const auto last = "f" + std::to_string(i - 1);
        files.emplace_back("pkg/f" + n + ".py", "from pkg." + last + " import " + last +
                                                    "\n\n\ndef f" + n + "():\n    return " + last +
                                                    "()\n");
    }
    files.emplace_back("tests/test_far.py",
                       "from pkg.f12 import f12\n\n\ndef test_far():\n    assert f12()\n");
    expect_whole(affected(files, "pkg/leaf.py"), "tests/test_far.py\n");
    const auto near = run({"affected", "pkg/leaf.py", "--depth", "8"});
    EXPECT_EQ(near.exit, Exit::verdict_false);
    EXPECT_EQ(near.out, "");
}

// Who asks for `/size` names no function of the program.
TEST_F(CliAffectedWhole, ARouteBoundsNothing) {
    const auto r = affected(python("pkg/web.py", "from flask import Flask\n\n"
                                                 "app = Flask(__name__)\n\n\n"
                                                 "@app.route(\"/size\")\ndef size():\n"
                                                 "    return leaf()\n"),
                            "pkg/leaf.py");
    expect_every(r, "tests/test_other.py\n", "the change reaches route GET /size (pkg/web.py:");
    const auto json = run({"affected", "pkg/leaf.py", "--json"}).json();
    EXPECT_EQ(json.root().require("status").as_string(), "ok");
    EXPECT_TRUE(json.root().require("data").require("all").as_bool());
    const auto doubts = json.root().require("data").require("doubts").elements();
    ASSERT_EQ(doubts.size(), 1U);
    EXPECT_EQ(doubts[0].require("why").as_string(), "entry_point");
    EXPECT_EQ(doubts[0].require("path").as_string(), "pkg/web.py");
}

// Once every test file is the answer, another reason changes nothing: `--json` read each name of a
// repository for hundreds of them, ten seconds where the plain list took a tenth of one.
TEST_F(CliAffectedWhole, TheReasonsOfTheJsonAreThoseThePlainListStopsAt) {
    Files files = python("pkg/web.py", "from flask import Flask\n\n"
                                       "app = Flask(__name__)\n\n\n"
                                       "@app.route(\"/size\")\ndef size():\n"
                                       "    return leaf()\n");
    // Its name alone, in a string, leads from `spare` to a second start.
    files.emplace_back("pkg/spare.py",
                       "from pkg.leaf import leaf\n\n\ndef spare():\n    return leaf()\n");
    files.emplace_back("pkg/late.py", "def main(kit):\n    return kit.run(\"spare\")\n\n\n"
                                      "if __name__ == \"__main__\":\n    main(None)\n");
    const auto r = affected(files, "pkg/leaf.py");
    expect_every(r, "tests/test_other.py\n", "the change reaches route GET /size (pkg/web.py:");
    EXPECT_EQ(r.err.find("more reason"), std::string::npos) << r.err;
    const auto json = run({"affected", "pkg/leaf.py", "--json"}).json();
    const auto doubts = json.root().require("data").require("doubts").elements();
    ASSERT_EQ(doubts.size(), 1U);
    EXPECT_EQ(doubts[0].require("path").as_string(), "pkg/web.py");
}

// A test may start the program, though another calls its `main` too.
TEST_F(CliAffectedWhole, WhereTheProgramStartsBoundsNothing) {
    Files files = python("pkg/cli.py", "def main():\n    return leaf()\n\n\n"
                                       "if __name__ == \"__main__\":\n    main()\n");
    files.emplace_back("tests/test_cli.py",
                       "from pkg.cli import main\n\n\ndef test_cli():\n    assert main()\n");
    const auto r = affected(files, "pkg/leaf.py");
    expect_every(r, "tests/test_cli.py\ntests/test_other.py\n", "function main (pkg/cli.py:4)");
}

TEST_F(CliAffectedWhole, AClassNothingNamesBoundsNothing) {
    const Files files{{"app/dep.rb", "class Dep\n  def self.make(x)\n    x\n  end\nend\n"},
                      {"app/admin_policy.rb", "class AdminPolicy < ApplicationPolicy\n"
                                              "  def show?\n    Dep.make(1)\n  end\nend\n"},
                      {"test/other_test.rb",
                       "class OtherTest < ActiveSupport::TestCase\n  test 'adds' do\n"
                       "    assert 1 + 1\n  end\nend\n"}};
    expect_every(affected(files, "app/dep.rb"), "test/other_test.rb\n",
                 "class AdminPolicy (app/admin_policy.rb:1)");
}

// pytest loads a conftest for its directory and descendants, not its siblings.
TEST_F(CliAffectedWhole, AFixtureAddsOnlyItsDirectoryToTheWalk) {
    Files files{{"tests/one/conftest.py", "@pytest.fixture\ndef one():\n    return 1\n"},
                {"tests/test_other.py", "def test_other():\n    assert True\n"}};
    files.emplace_back("tests/conftest.py", "@pytest.fixture\ndef parent():\n    return 2\n");
    files.emplace_back("tests/two/conftest.py", "@pytest.fixture\ndef two():\n    return 3\n");
    files.emplace_back("tests/one/test_one.py", "def test_one(one):\n    assert one\n");
    files.emplace_back("tests/one/deeper/test_child.py", "def test_child():\n    assert True\n");
    files.emplace_back("tests/two/test_two.py", "def test_two(two):\n    assert two\n");
    files.emplace_back("tests/one_extra/test_prefix.py", "def test_prefix():\n    assert True\n");
    files.emplace_back("tests/one/test_foreign.rb",
                       "describe 'foreign' do\n  it('works') {}\nend\n");
    ASSERT_NO_FATAL_FAILURE(index(files));
    const std::vector<std::string_view> one{
        "tests/one/conftest.py", "tests/one/deeper/test_child.py", "tests/one/test_one.py"};
    expect_whole(run({"affected", "tests/one/conftest.py"}),
                 "tests/one/conftest.py\ntests/one/deeper/test_child.py\ntests/one/test_one.py\n");
    expect_bounded({"affected", "tests/one/conftest.py"}, one, {"tests/one/conftest.py"});
    expect_bounded({"affected", "tests/two/conftest.py"},
                   {"tests/two/conftest.py", "tests/two/test_two.py"}, {"tests/two/conftest.py"});
    const std::vector<std::string_view> parent{
        "tests/conftest.py",     "tests/one/conftest.py",          "tests/one/deeper/test_child.py",
        "tests/one/test_one.py", "tests/one_extra/test_prefix.py", "tests/test_other.py",
        "tests/two/conftest.py", "tests/two/test_two.py"};
    expect_bounded({"affected", "tests/conftest.py"}, parent, {"tests/conftest.py"});
    expect_bounded(
        {"affected", "tests/one/conftest.py", "tests/conftest.py", "tests/two/conftest.py"}, parent,
        {"tests/conftest.py", "tests/one/conftest.py", "tests/two/conftest.py"});
}

TEST_F(CliAffectedWhole, AReachedFixtureKeepsTheOutsideNameWalkHitButNotItsSibling) {
    Files files =
        python("tests/local/conftest.py", "@pytest.fixture\ndef local():\n    return leaf()\n");
    files.emplace_back("tests/local/test_local.py", "def test_local(local):\n    assert local\n");
    files.emplace_back("tests/sibling/conftest.py", "def sibling_value():\n    return 1\n");
    files.emplace_back("pkg/next.py",
                       "from pkg.leaf import leaf\n\ndef next_value():\n    return leaf()\n");
    files.emplace_back("outside/test_late.py",
                       "def test_late(plugin):\n    assert plugin.next_value()\n");
    ASSERT_NO_FATAL_FAILURE(index(files));
    // The helper is reached by an edge; framework loading and name-only calls prove no more.
    expect_bounded({"affected", "pkg/leaf.py"},
                   {"outside/test_late.py", "tests/local/conftest.py", "tests/local/test_local.py"},
                   {"tests/local/conftest.py"});
}

TEST_F(CliAffectedWhole, RootAndEmptyFixtureScopesAreBoundedEvenOutsideTestPaths) {
    const Files files{{"conftest.py", "@pytest.fixture\ndef root_value():\n    return 1\n"},
                      {"empty/conftest.py", "@pytest.fixture\ndef empty_value():\n    return 2\n"},
                      {"test_root.py", "def test_root(root_value):\n    assert root_value\n"},
                      {"nested/tests/test_child.py", "def test_child():\n    assert True\n"},
                      {"empty_extra/test_other.py", "def test_other():\n    assert True\n"},
                      {"tests/foreign_test.rb", "describe 'foreign' do\n  it('works') {}\nend\n"}};
    ASSERT_NO_FATAL_FAILURE(index(files));
    expect_bounded({"affected", "conftest.py"},
                   {"empty_extra/test_other.py", "nested/tests/test_child.py", "test_root.py"});
    expect_bounded({"affected", "empty/conftest.py"}, {});
}

TEST_F(CliAffectedWhole, ACodeHelperWithoutAUsableFixtureDeclarationKeepsTheFallback) {
    const Files files{{"tests/support/session.py", "def session_value():\n    return 1\n"},
                      {"tests/test_one.py", "def test_one():\n    assert True\n"}};
    ASSERT_NO_FATAL_FAILURE(index(files));
    const auto r = run({"affected", "tests/support/session.py", "--json"});
    ASSERT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_NE(r.err.find("which a test framework loads"), std::string::npos) << r.err;
    const auto doc = r.json();
    const auto data = doc.root().require("data");
    EXPECT_TRUE(data.require("all").as_bool());
    EXPECT_EQ(strings(data.require("paths")),
              (std::vector<std::string_view>{"tests/support/session.py", "tests/test_one.py"}));
    const auto doubts = data.require("doubts").elements();
    ASSERT_EQ(doubts.size(), 1U);
    EXPECT_EQ(doubts[0].require("why").as_string(), "test_support");
}

TEST_F(CliAffectedWhole, ARealStartInAMatchedFixtureStillListsEveryTest) {
    const Files files{{"tests/local/conftest.py", "def main():\n    return 1\n"},
                      {"tests/local/test_local.py", "def test_local():\n    assert True\n"},
                      {"tests/outside/test_other.py", "def test_other():\n    assert True\n"}};
    ASSERT_NO_FATAL_FAILURE(index(files));
    const auto r = run({"affected", "tests/local/conftest.py", "--json"});
    ASSERT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_NE(r.err.find("which a request, a process or a framework may start"), std::string::npos)
        << r.err;
    const auto doc = r.json();
    const auto data = doc.root().require("data");
    EXPECT_TRUE(data.require("all").as_bool());
    EXPECT_EQ(strings(data.require("paths")),
              (std::vector<std::string_view>{"tests/local/conftest.py", "tests/local/test_local.py",
                                             "tests/outside/test_other.py"}));
    const auto doubts = data.require("doubts").elements();
    ASSERT_EQ(doubts.size(), 1U);
    EXPECT_EQ(doubts[0].require("why").as_string(), "entry_point");
    EXPECT_EQ(doubts[0].require("path").as_string(), "tests/local/conftest.py");
}

TEST_F(CliAffectedWhole, AChangedFileNothingUsesBoundsNothingAndADocumentBreaksNothing) {
    Files files = python("pkg/one.py", "def one():\n    return leaf()\n");
    files.emplace_back("config/app.yml", "name: x\n");
    files.emplace_back("tests/fixtures/users.yml", "one: 1\n");
    files.emplace_back("README.md", "# Shop\n\n```python\nfrom pkg.one import one\n\n"
                                    "def main():\n    one()\n\nmain()\n```\n");
    expect_every(affected(files, "config/app.yml"), "tests/test_other.py\n",
                 "nothing indexed uses the changed file (config/app.yml)");
    const auto yaml = run({"affected", "tests/fixtures/users.yml", "--json"});
    ASSERT_EQ(yaml.exit, Exit::ok) << yaml.err;
    EXPECT_NE(yaml.err.find("file (tests/fixtures/users.yml), which a test framework loads"),
              std::string::npos)
        << yaml.err;
    const auto doc = yaml.json();
    const auto data = doc.root().require("data");
    EXPECT_TRUE(data.require("all").as_bool());
    EXPECT_EQ(strings(data.require("paths")),
              (std::vector<std::string_view>{"tests/test_other.py"}));
    EXPECT_TRUE(data.require("sure").elements().empty());
    const auto doubts = data.require("doubts").elements();
    ASSERT_EQ(doubts.size(), 1U);
    EXPECT_EQ(doubts[0].require("why").as_string(), "test_support");
    // A test may read it, and that is said.
    const auto readme = run({"affected", "README.md"});
    EXPECT_EQ(readme.out, "");
    EXPECT_EQ(readme.exit, Exit::ok) << readme.err;
    EXPECT_EQ(readme.err, "ulsp: a test that reads README.md is not looked for\n");
    // Of every test, none is missing.
    expect_every(run({"affected", "README.md", "config/app.yml"}), "tests/test_other.py\n",
                 "nothing indexed uses the changed file (config/app.yml)");
}

TEST_F(CliAffectedWhole, SeveralChangedDocumentsAreOneLine) {
    Files files = python("pkg/one.py", "def one():\n    return leaf()\n");
    files.emplace_back("README.md", "# Shop\n");
    files.emplace_back("docs/a.md", "# A\n\n## B\n");
    files.emplace_back("docs/c.md", "# C\n");
    static_cast<void>(affected(files, "pkg/one.py"));
    EXPECT_EQ(run({"affected", "docs/a.md", "README.md", "docs/c.md"}).err,
              "ulsp: a test that reads README.md or 2 other changed documents is not looked for\n");
    EXPECT_EQ(run({"affected", "docs/a.md", "docs/c.md"}).err,
              "ulsp: a test that reads docs/a.md or 1 other changed document is not looked for\n");
}

// The one zero that is proven: no code here has the name of what the change reaches.
TEST_F(CliAffectedWhole, APlainFunctionNothingNamesBreaksNoTest) {
    expect_whole(affected(python("pkg/one.py", "def one():\n    return leaf()\n"), "pkg/leaf.py"),
                 "");
}

// With every test on the list, none is missing.
TEST_F(CliAffectedWhole, NothingIsInDoubtWhenEveryTestIsListed) {
    auto files = python("pkg/cli.py", "def main():\n    return leaf()\n");
    files.back() = {"tests/test_cli.py",
                    "from pkg.cli import main\n\n\ndef test_cli():\n    assert main()\n"};
    expect_whole(affected(files, "pkg/leaf.py"), "tests/test_cli.py\n");
}

// A test written since the last `ulsp sync` is in no index.
TEST_F(CliAffectedWhole, AnIndexBehindTheDiskVouchesForNothing) {
    ASSERT_EQ(affected(python("pkg/one.py", "def one():\n    return leaf()\n"), "pkg/leaf.py").exit,
              Exit::ok);
    spit(repo() / "tests/test_new.py",
         "from pkg.leaf import leaf\n\n\ndef test_new():\n    assert leaf()\n");
    const auto r = run({"affected", "pkg/leaf.py"});
    EXPECT_EQ(r.exit, Exit::verdict_false) << r.out;
    EXPECT_NE(r.err.find("1 file changed on disk since the last sync"), std::string::npos) << r.err;
}

} // namespace
} // namespace ulsp::test
