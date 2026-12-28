// What bounds the list of `ulsp affected` where the change reaches something that is started from
// outside the code: `[affected] outside`, what a plugin says of its test framework, and the name of
// a program. Beside each bound stands the case it does not hold for: there the list is every test.
#include "cli_fixture.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;
using Files = std::vector<std::pair<std::string, std::string>>;

class CliAffectedSelect : public CliFixture {
protected:
    void index(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        ASSERT_EQ(run({"init"}).exit, Exit::ok);
    }

    /// The list alone, which has to be bounded.
    std::string bounded(std::string_view changed) {
        const auto r = run({"affected", changed});
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.err.find("every test file is listed"), std::string::npos) << r.err;
        return r.out;
    }

    /// Why the list is every test file; "" where it is not.
    std::string unbounded(std::string_view changed) {
        const auto r = run({"affected", changed});
        const std::string_view every = "ulsp: every test file is listed: ";
        return r.err.starts_with(every) ? r.err.substr(every.size()) : "";
    }

    void configure(const std::string& outside) {
        spit(repo() / "ulsp.toml", "[affected]\noutside = " + outside + "\n");
        ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    }
};

const std::string kLeaf = "def leaf():\n    return 1\n";
const std::string kImport = "from pkg.leaf import leaf\n\n\n";

/// `leaf()` with a test of its own, a test that starts the program, and one that does neither.
Files shop(const std::string& path, const std::string& text) {
    return {{"pkg/leaf.py", kLeaf},
            {path, text},
            {"tests/e2e/test_browse.py", "def test_browse(browser):\n    browser.get(\"/\")\n"},
            {"tests/test_leaf.py", kImport + "def test_leaf():\n    assert leaf()\n"},
            {"tests/test_other.py", "def test_other():\n    assert 1\n"}};
}

const std::string kRoute = kImport + "app = Flask(__name__)\n\n\n@app.route(\"/size\")\n"
                                     "def size():\n    return leaf()\n";
const std::string kMain = kImport + "def main():\n    return leaf()\n";

// ---- [affected] outside

TEST_F(CliAffectedSelect, OutsideBoundsARouteAndAMain) {
    for (const auto& [path, text] : Files{{"pkg/web.py", kRoute}, {"pkg/start.py", kMain}}) {
        SCOPED_TRACE(path);
        index(shop(path, text));
        const std::string because = unbounded("pkg/leaf.py");
        EXPECT_NE(because.find("[affected] outside in ulsp.toml"), std::string::npos) << because;

        configure("[\"tests/e2e/\"]");
        EXPECT_EQ(bounded("pkg/leaf.py"), "tests/test_leaf.py\ntests/e2e/test_browse.py\n");
        const auto json = run({"affected", "pkg/leaf.py", "--json"}).json();
        const auto data = json.root().require("data");
        EXPECT_FALSE(data.require("all").as_bool());
        ASSERT_EQ(data.require("doubts").elements().size(), 1U) << "the place is told all the same";
        EXPECT_EQ(data.require("doubts").elements()[0].require("path").as_string(), path);

        configure("[]");
        EXPECT_EQ(bounded("pkg/leaf.py"), "tests/test_leaf.py\n") << "no test starts the program";
        EXPECT_EQ(bounded("tests/test_other.py"), "tests/test_other.py\n")
            << "nothing started from outside was reached";
    }
}

// Rails finds the policy by its name, for a request.
TEST_F(CliAffectedSelect, OutsideBoundsAClassNothingNames) {
    const std::string test = "Test < ActiveSupport::TestCase\n  test 'it' do\n    assert ";
    index({{"app/dep.rb", "class Dep\n  def self.make(x)\n    x\n  end\nend\n"},
           {"app/admin_policy.rb", "class AdminPolicy < ApplicationPolicy\n"
                                   "  def show?\n    Dep.make(1)\n  end\nend\n"},
           {"test/system/admin_test.rb", "class Admin" + test + "visit '/'\n  end\nend\n"},
           {"test/dep_test.rb", "class Dep" + test + "Dep.make(1)\n  end\nend\n"},
           {"test/other_test.rb", "class Other" + test + "1\n  end\nend\n"}});
    EXPECT_NE(unbounded("app/dep.rb"), "");
    configure("[\"test/system/\"]");
    EXPECT_EQ(bounded("app/dep.rb"), "test/dep_test.rb\ntest/system/admin_test.rb\n");
}

// Nobody starts these: every test runs with what they say.
TEST_F(CliAffectedSelect, OutsideDoesNotBoundWhatABuildOrAToolLoads) {
    Files files = shop("pkg/start.py", kMain);
    files.emplace_back("CMakeLists.txt", "project(shop)\nadd_library(shop size.cpp)\n");
    files.emplace_back("Rakefile", "task(:test) { ruby \"test/all.rb\" }\n");
    files.emplace_back("web/size.ts", "export function size() {\n  return 1;\n}\n");
    files.emplace_back("web/vite.config.ts",
                       "import { size } from './size';\nexport default defineConfig(size());\n");
    files.emplace_back("pkg/settings.py", kImport + "SIZE = leaf()\n");
    index(files);
    configure("[\"tests/e2e/\"]");
    EXPECT_NE(unbounded("CMakeLists.txt").find("file (CMakeLists.txt)"), std::string::npos);
    EXPECT_NE(unbounded("Rakefile").find("file (Rakefile)"), std::string::npos);
    EXPECT_NE(unbounded("web/size.ts").find("file (web/vite.config.ts)"), std::string::npos);
    const std::string settings = unbounded("pkg/leaf.py");
    EXPECT_NE(settings.find("(pkg/settings.py"), std::string::npos) << settings;
    EXPECT_EQ(settings.find("[affected] outside"), std::string::npos)
        << "it is said already, and bounds nothing here\n"
        << settings;
}

// A typo there would drop a test from every list, and nothing would show it.
TEST_F(CliAffectedSelect, AnOutsidePatternThatMatchesNoTestIsRefused) {
    index(shop("pkg/start.py", kMain));
    for (const std::string_view pattern : {"tests/e3e/", "pkg/"}) {
        configure("[\"tests/e2e/\", \"" + std::string(pattern) + "\"]");
        const auto r = run({"affected", "pkg/leaf.py"});
        EXPECT_EQ(r.exit, Exit::unusable) << r.err;
        EXPECT_EQ(r.out, "");
        EXPECT_NE(r.err.find("ulsp.toml:2: affected.outside entry '" + std::string(pattern) +
                             "' matches no test file"),
                  std::string::npos)
            << r.err;
    }
}

// ---- what a test framework hands to its tests

const std::string kFixture = "import pytest\n" + kImport +
                             "@pytest.fixture\ndef one():\n"
                             "    return leaf()\n";

TEST_F(CliAffectedSelect, AConftestReachesTheTestsOfItsDirectoryAndBelow) {
    const std::string test = "():\n    assert 1\n";
    const Files files{{"pkg/leaf.py", kLeaf},
                      {"pkg/twig.py", "def twig():\n    return 1\n"},
                      {"tests/conftest.py", "import pytest\nfrom pkg.twig import twig\n\n\n"
                                            "@pytest.fixture\ndef all():\n    return twig()\n"},
                      {"tests/a/conftest.py", kFixture},
                      {"tests/a/deep/test_deep.py", "def test_deep" + test},
                      {"tests/a/test_a.py", "def test_a" + test},
                      {"tests/b/conftest.py", "import pytest\n"},
                      {"tests/b/test_b.py", "def test_b" + test},
                      {"tests/test_top.py", "def test_top" + test},
                      {"web/size.test.ts", "it('adds', () => {});\n"}};
    index(files);
    const std::string of_a = "tests/a/deep/test_deep.py\ntests/a/test_a.py\n";
    EXPECT_EQ(bounded("pkg/leaf.py"), of_a);
    EXPECT_EQ(bounded("tests/a/conftest.py"), of_a);
    EXPECT_EQ(bounded("tests/b/conftest.py"), "tests/b/test_b.py\n");
    EXPECT_EQ(bounded("pkg/twig.py"), of_a + "tests/b/test_b.py\ntests/test_top.py\n");
}

// That another fixture names it does not say that nothing else gets it: this one is `autouse`.
TEST_F(CliAffectedSelect, AFixtureThatIsNamedMayBeGivenToOthersToo) {
    index({{"pkg/leaf.py", kLeaf},
           {"tests/conftest.py", "import pytest\n" + kImport +
                                     "@pytest.fixture(autouse=True)\ndef one():\n"
                                     "    return leaf()\n"},
           {"tests/test_named.py", "def test_named(one):\n    assert one\n"},
           {"tests/test_silent.py", "def test_silent():\n    assert 1\n"}});
    EXPECT_EQ(bounded("pkg/leaf.py"), "tests/test_named.py\ntests/test_silent.py\n");
}

TEST_F(CliAffectedSelect, WhatHelpsASuiteReachesItsTests) {
    const std::string spec = "RSpec.describe 'x' do\n  it 'adds' do\n    expect(1).to eq 1\n"
                             "  end\nend\n";
    index({{"lib/till.rb", "class Till\n  def self.shut = 1\nend\n"},
           {"spec/support/till.rb", "RSpec.configure do |c|\n  c.before { Till.shut }\nend\n"},
           {"spec/factories/tills.rb", "FactoryBot.define do\n  factory(:till)\nend\n"},
           {"spec/fixtures/users.yml", "one: 1\n"},
           {"spec/spec_helper.rb", "RSpec.configure do |c|\n  c.order = :random\nend\n"},
           {"spec/one_spec.rb", spec},
           {"shop/spec/two_spec.rb", spec},
           {"tests/test_other.py", "def test_other():\n    assert 1\n"}});
    for (const std::string_view changed :
         {"lib/till.rb", "spec/support/till.rb", "spec/factories/tills.rb",
          "spec/fixtures/users.yml", "spec/spec_helper.rb"}) {
        EXPECT_EQ(bounded(changed), "spec/one_spec.rb\n") << changed;
        EXPECT_EQ(run({"affected", changed}).err, "") << "it helps the tests, and is no program";
    }
}

// Go runs `TestMain` before each test of the package, and none of them names it.
TEST_F(CliAffectedSelect, WhatRunsBeforeEachTestOfAPackageReachesThem) {
    const std::string import = "package till\n\nimport \"testing\"\n\n";
    index(
        {{"go.mod", "module m\n"},
         {"till/open.go", "package till\n\nfunc Open() int {\n\treturn 1\n}\n"},
         {"till/main_test.go", import + "func TestMain(m *testing.M) {\n\tOpen()\n\tm.Run()\n}\n"},
         {"till/shut_test.go", import + "func TestShut(t *testing.T) {}\n"},
         {"count/count_test.go", "package count\n\nimport \"testing\"\n\n"
                                 "func TestCount(t *testing.T) {}\n"}});
    EXPECT_EQ(bounded("till/open.go"), "till/main_test.go\ntill/shut_test.go\n");
}

// ---- programs that are started by their name

/// `tools/show_sizes.py`, which calls `leaf()`.
Files tool() {
    return shop("tools/show_sizes.py", "#!/usr/bin/env python3\n" + kMain +
                                           "\n\nif __name__ == \"__main__\":\n    main()\n");
}

TEST_F(CliAffectedSelect, AScriptThatNoTestNamesReachesNone) {
    Files files = tool();
    files.emplace_back("README.md", "# Shop\n\nRun `tools/show_sizes.py`.\n");
    files.emplace_back(".github/workflows/size.yml", "run: python tools/show_sizes.py\n");
    files.emplace_back(".hooks/settings.json", "{\"run\": \"tools/show_sizes.py\"}\n");
    index(files);
    EXPECT_EQ(bounded("pkg/leaf.py"), "tests/test_leaf.py\n");
    EXPECT_EQ(bounded("tools/show_sizes.py"), "");
}

TEST_F(CliAffectedSelect, AScriptReachesTheTestsThatWriteItsName) {
    Files files = tool();
    files.emplace_back("tests/test_tool.py",
                       "def test_tool():\n    subprocess.run([\"tools/show_sizes.py\"])\n");
    files.emplace_back("tests/test_each.py",
                       "def test_each(name):\n    subprocess.run(ROOT / \"tools\" / name)\n");
    files.emplace_back("lib/start.rb", "def start = system(\"tools/show_sizes.py\")\n");
    files.emplace_back("test/start_test.rb", "class StartTest < Minitest::Test\n  def test_it\n"
                                             "    assert start\n  end\nend\n");
    index(files);
    const std::string found = bounded("pkg/leaf.py");
    for (const std::string test : {"tests/test_tool.py\n", "tests/test_each.py\n",
                                   "test/start_test.rb\n", "tests/test_leaf.py\n"}) {
        EXPECT_NE(found.find(test), std::string::npos) << test << found;
    }
    EXPECT_EQ(found.find("tests/test_other.py"), std::string::npos) << found;
}

// From a package's list of programs, a build or a container nobody knows who starts it.
TEST_F(CliAffectedSelect, AScriptThatABuildNamesBoundsNothing) {
    for (const auto& [path, text] :
         Files{{"pyproject.toml", "[project.scripts]\nsizes = \"tools.show_sizes:main\"\n"},
               {"Makefile", "size:\n\tpython tools/show_sizes.py\n"},
               {"package.json", "{\"bin\": \"tools/show_sizes.py\"}\n"}}) {
        Files files = tool();
        files.emplace_back(path, text);
        index(files);
        EXPECT_NE(unbounded("pkg/leaf.py").find("(tools/show_sizes.py"), std::string::npos) << path;
    }
}

// What is in `bin/` is installed by a name of its own, and a file of routes is asked by a path.
TEST_F(CliAffectedSelect, AProgramWithAPlaceOrARouteIsNotStartedByItsNameAlone) {
    index({{"lib/crew.rb", "class Crew\n  def self.go = 1\nend\n"},
           {"bin/crew", "#!/usr/bin/env ruby\nCrew.go\n"},
           {"test/other_test.rb", "class OtherTest < Minitest::Test\n  def test_it\n"
                                  "    assert 1\n  end\nend\n"}});
    EXPECT_NE(unbounded("lib/crew.rb").find("file (bin/crew)"), std::string::npos);
    index(shop("pkg/web.py", "#!/usr/bin/env python3\n" + kRoute));
    EXPECT_NE(unbounded("pkg/leaf.py").find("route GET /size"), std::string::npos);
}

// Cargo builds each file of `examples/` as a program, `cargo run --example show`.
TEST_F(CliAffectedSelect, AnExampleIsStartedByItsName) {
    const std::string test = "#[test]\nfn it_is() {\n    ";
    Files files{{"Cargo.toml", "[package]\nname = \"till\"\nversion = \"0.1.0\"\n"},
                {"src/lib.rs", "pub fn size() -> u32 {\n    1\n}\n"},
                {"examples/show.rs", "fn main() {\n    till::size();\n}\n"},
                {"tests/size.rs", test + "till::size();\n}\n"},
                {"tests/other.rs", test + "assert!(true);\n}\n"}};
    index(files);
    EXPECT_EQ(bounded("src/lib.rs"), "tests/size.rs\n");
    files.emplace_back("tests/run.rs", test + "run(&[\"--example\", \"show\"]);\n}\n");
    index(files);
    EXPECT_EQ(bounded("src/lib.rs"), "tests/size.rs\ntests/run.rs\n");
}

// `go run ./_examples/show`: a program of Go is called as its directory, and a test in it starts
// it by a dot.
TEST_F(CliAffectedSelect, AProgramOfGoIsStartedByTheNameOfItsDirectory) {
    const std::string test = "import \"testing\"\n\nfunc TestIt(t *testing.T) {\n\t";
    Files files{{"go.mod", "module m\n"},
                {"till.go", "package m\n\nfunc Size() int {\n\treturn 1\n}\n"},
                {"till_test.go", "package m\n\n" + test + "Size()\n}\n"},
                {"_examples/show/start.go",
                 "package main\n\nimport \"m\"\n\nfunc main() {\n\tm.Size()\n}\n"},
                {"other/other_test.go", "package other\n\n" + test + "t.Log(1)\n}\n"}};
    index(files);
    EXPECT_EQ(bounded("till.go"), "till_test.go\n");
    files.emplace_back("run/run_test.go",
                       "package run\n\n" + test + "sh(\"cd _examples/show && go run .\")\n}\n");
    files.emplace_back("_examples/show/show_test.go",
                       "package main\n\n" + test + "sh(\"go run .\")\n}\n");
    index(files);
    const std::string found = bounded("till.go");
    EXPECT_NE(found.find("run/run_test.go\n"), std::string::npos) << found;
    EXPECT_NE(found.find("_examples/show/show_test.go\n"), std::string::npos) << found;
    EXPECT_EQ(found.find("other/other_test.go"), std::string::npos) << found;
}

std::string minitest(const std::string& name, const std::string& asserted) {
    return "class " + name + "Test < Minitest::Test\n  def test_it\n    assert " + asserted +
           "\n  end\nend\n";
}

// A sample that the tests start is there for them alone. One that a setting names is not.
TEST_F(CliAffectedSelect, AProgramBesideTheTestsIsStartedByThem) {
    Files files{{"lib/rack.rb", "class Rack\n  def self.serve = 1\nend\n"},
                {"test/cgi/sample_app.ru", "Rack.serve\nrun ->(env) { [200, {}, []] }\n"},
                {"test/serve_test.rb", minitest("Serve", "Rack.serve")},
                {"test/other_test.rb", minitest("Other", "1")}};
    index(files);
    EXPECT_EQ(bounded("lib/rack.rb"), "test/serve_test.rb\n");
    files.emplace_back("test/cgi_test.rb", minitest("Cgi", "system(\"cgi/sample_app.ru\")"));
    index(files);
    EXPECT_EQ(bounded("lib/rack.rb"), "test/serve_test.rb\ntest/cgi_test.rb\n");

    files = shop("tests/server.py", kMain);
    files.emplace_back("compose.yml", "command: python tests/server.py\n");
    index(files);
    EXPECT_NE(unbounded("pkg/leaf.py").find("(tests/server.py"), std::string::npos);
}

// `end` is in every Ruby file. Read as a file's name it is in one.
TEST_F(CliAffectedSelect, AProgramWithTheNameOfACommonWordIsFoundAllTheSame) {
    std::string many;
    for (int i = 0; i < 250; ++i) {
        many += "def m" + std::to_string(i) + "\nend\n";
    }
    index({{"lib/rack.rb", "class Rack\n  def self.serve = 1\nend\n"},
           {"lib/many.rb", many},
           {"test/builder/end.ru", "Rack.serve\nrun ->(env) { [200, {}, []] }\n"},
           {"test/builder_test.rb", minitest("Builder", "load_file(\"end.ru\")")},
           {"test/many_test.rb", minitest("Many", "m1")}});
    EXPECT_EQ(bounded("lib/rack.rb"), "test/builder_test.rb\n");
}

// ---- which files are tests

TEST_F(CliAffectedSelect, AFileARunnerIsGivenIsATestWhateverIsRecognizedInIt) {
    index({{"src/lib.rs", "pub mod sum;\n#[cfg(test)]\nmod sum_tests;\n"},
           {"src/sum.rs", "pub fn sum(a: u32) -> u32 {\n    a\n}\n"},
           {"src/sum_tests.rs", "use crate::sum::sum;\n\nproptest! {\n    fn adds(a in 0u32..9) {\n"
                                "        assert_eq!(sum(a), a);\n    }\n}\n"},
           {"src/other.rs", "#[cfg(test)]\nmod tests {\n    #[test]\n    fn it() {}\n}\n"}});
    EXPECT_EQ(bounded("src/sum_tests.rs"), "src/sum_tests.rs\n");
    const std::string found = bounded("src/sum.rs");
    EXPECT_NE(found.find("src/sum_tests.rs\n"), std::string::npos) << found;
    EXPECT_EQ(found.find("src/other.rs\n"), std::string::npos) << found;
}

// `#[serial]` stood between the mark and the function, and no test was seen: two hundred files of
// one repository were on no list. What stands below `tests/` is on it by its path besides.
TEST_F(CliAffectedSelect, ATestWithASecondAttributeIsATest) {
    const auto test = [](const std::string& marks) {
        return marks + "async fn adds() {\n    till::sum(1);\n}\n";
    };
    index({{"Cargo.toml", "[package]\nname = \"till\"\nversion = \"0.1.0\"\n"},
           {"src/lib.rs", "pub fn sum(a: u32) -> u32 {\n    a\n}\n"},
           {"src/a.rs", test("#[tokio::test]\n#[serial_test::serial(world)]\n")},
           {"src/b.rs", test("#[test]\n#[ignore]\n#[should_panic]\n")},
           {"src/c.rs", test("#[inline]\n#[cfg(unix)]\n")},
           {"tests/world/main.rs", "mod sums;\n"},
           {"tests/world/sums.rs", "checks! {\n    adds => till::sum(1),\n}\n"},
           {"tests/common/mod.rs", "pub fn start() {}\n"}});
    EXPECT_EQ(run({"affected", "bun.lock"}).out,
              "src/a.rs\nsrc/b.rs\ntests/world/main.rs\ntests/world/sums.rs\n");
}

// `test_send.rb` is a file of the program, and `run.sh` one that no runner is given.
TEST_F(CliAffectedSelect, NoFileOutsideThePatternsIsListed) {
    index({{"app/services/test_send.rb", "class TestSend\n  def call = 1\nend\n"},
           {"app/mailer.rb", "class Mailer\n  def go = TestSend.new.call\nend\n"},
           {"test/mailer_test.rb", "class MailerTest < Minitest::Test\n  def test_it\n"
                                   "    assert Mailer.new.go\n  end\nend\n"},
           {"test/test_helper.rb", "require \"minitest/autorun\"\n"},
           {"test/support/fake.rb", "class Fake\nend\n"},
           {"test/all.sh", "one() { echo 1; }\none\n"},
           {"test/run.sh", "one() { echo 1; }\none\n"}});
    EXPECT_EQ(bounded("app/services/test_send.rb"), "test/mailer_test.rb\n");
    const auto every = run({"affected", "Gemfile.lock"});
    EXPECT_EQ(every.out, "test/mailer_test.rb\n");
    EXPECT_NE(
        every.err.find("ulsp: no test runner is given test/all.sh or 1 other such program: not "
                       "listed\n"),
        std::string::npos)
        << every.err;
}

// ---- --sure

TEST_F(CliAffectedSelect, SurePrintsWhatIsProvenAndTheListHasItFirst) {
    Files files = shop("pkg/web.py", kRoute);
    files.emplace_back("pkg/tree.py", kImport + "def tree():\n    return leaf()\n");
    files.emplace_back("tests/test_a_far.py", "from pkg.tree import tree\n\n\n"
                                              "def test_far():\n    assert tree()\n");
    index(files);
    const std::string sure = "tests/test_leaf.py\ntests/test_a_far.py\n";
    const auto r = run({"affected", "pkg/leaf.py"});
    EXPECT_EQ(r.out, sure + "tests/e2e/test_browse.py\ntests/test_other.py\n");
    EXPECT_NE(r.err.find("; --sure lists the 2 of 4 that proven edges tie to the change\n"),
              std::string::npos)
        << r.err;
    EXPECT_EQ(std::ranges::count(r.err, '\n'), 1) << r.err;

    const auto few = run({"affected", "pkg/leaf.py", "--sure"});
    EXPECT_EQ(few.out, sure);
    EXPECT_EQ(few.exit, Exit::ok) << few.err;
    EXPECT_EQ(few.err, "ulsp: a test may break that no proven edge ties to the change: the list "
                       "without --sure has 4, every one\n");
    EXPECT_EQ(run({"affected", "pkg/leaf.py", "--sure", "--limit", "1"}).exit, Exit::verdict_false);
    const auto none = run({"affected", "bun.lock"});
    EXPECT_NE(none.err.find("; no proven edge ties one of them to the change\n"), std::string::npos)
        << none.err;
}

} // namespace
} // namespace ulsp::test
