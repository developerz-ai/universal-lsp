// `ulsp affected`, the test selection a CI job runs, and what the question verbs
// say of a change they cannot follow: a path the index does not hold, input that
// is no diff, a name whose uses no edge explains.
#include "cli_fixture.hpp"

#include <atomic>
#include <chrono>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliAffected : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }

    /// The tests that `args` proves tied to the change, the nearest first.
    std::string sure(std::vector<std::string_view> args, const std::string& in = {}) {
        args.push_back("--json");
        const auto json = run(args, in).json();
        std::string out;
        for (const auto& path : json.root().require("data").require("sure").elements()) {
            out += std::string(path.as_string()) + "\n";
        }
        return out;
    }

    /// Every test file of the fixture.
    const std::string every_ = "test/config.test.ts\ntests/test_service.py\n";
};

// A changed line in no definition, or in one nothing proven calls, is still what
// the file's importers run: the diff and the path name the same tests, and both reach the
// `main` whose file loads this one, which a test may start. `sure` has the importer for a line
// at the top, and for a field of an interface (line 11) who calls the function that writes it.
TEST_F(CliAffected, AffectedByADiffFindsTheTestsOfTheWholeFile) {
    for (const std::string line : {"1", "5", "11"}) {
        const std::string diff =
            "--- a/src/config.ts\n+++ b/src/config.ts\n@@ -" + line + " +" + line + " @@\n-x\n+y\n";
        const auto by_diff = run({"affected", "--diff", "-"}, diff);
        EXPECT_EQ(by_diff.exit, Exit::ok) << by_diff.err;
        EXPECT_EQ(by_diff.out, every_) << "line " << line;
        EXPECT_NE(by_diff.err.find("(src/main.ts"), std::string::npos) << by_diff.err;
        EXPECT_EQ(sure({"affected", "--diff", "-"}, diff), "test/config.test.ts\n")
            << "line " << line;
    }
    EXPECT_EQ(sure({"affected", "src/config.ts"}), "test/config.test.ts\n");
}

// CI runs what this prints: a file it knows nothing of may break any test, and is never
// read as "no tests". `impact` prints no list to run, and fails.
TEST_F(CliAffected, OfAPathThatIsNotIndexedEveryTestIsListed) {
    const auto named = run({"affected", "pkg/store.py", "nope/gone.py", "nope/more.py"});
    EXPECT_EQ(named.exit, Exit::ok);
    EXPECT_EQ(named.out, "tests/test_service.py\ntest/config.test.ts\n") << "the proven one first";
    EXPECT_EQ(named.err, "ulsp: every test file is listed: nope/gone.py is not indexed, so what "
                         "depends on it is unknown (and 1 more reason); --sure lists the 1 of 2 "
                         "that proven edges tie to the change\n");
    EXPECT_EQ(sure({"affected", "pkg/store.py", "nope/gone.py"}), "tests/test_service.py\n");
    const std::string diff = "--- a/nope.py\n+++ b/nope.py\n@@ -1 +1 @@\n-x\n+y\n";
    for (const std::string_view verb : {"affected", "impact"}) {
        const auto r = run({verb, "--diff", "-"}, diff);
        EXPECT_EQ(r.exit, verb == "impact" ? Exit::verdict_false : Exit::ok) << verb;
        EXPECT_NE(r.err.find("nope.py"), std::string::npos) << verb << r.err;
        const auto junk = run({verb, "--diff", "-"}, "src/config.ts\n");
        EXPECT_EQ(junk.exit, Exit::usage) << verb;
        EXPECT_NE(junk.err.find("no unified diff"), std::string::npos) << junk.err;
        const auto none = run({verb, "--diff", "-"}, "");
        EXPECT_EQ(none.exit, Exit::ok) << "no change, no tests";
        if (verb == "affected") {
            EXPECT_EQ(none.out + none.err, "");
        }
    }
}

// `package.json` is read for what it says of the build, and has no node: a diff of one line of
// it was "no tests" with exit 0, which skips every test after a dependency went up.
TEST_F(CliAffected, OfAChangedBuildFileEveryTestIsListedByDiffAndByPath) {
    spit(repo() / "package.json", "{\n  \"dependencies\": { \"left\": \"1.0.0\" }\n}\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const std::string diff = "--- a/package.json\n+++ b/package.json\n@@ -2 +2 @@\n-x\n+y\n";
    for (const auto& r :
         {run({"affected", "package.json"}), run({"affected", "--diff", "-"}, diff)}) {
        EXPECT_EQ(r.exit, Exit::ok) << r.out;
        EXPECT_EQ(r.out, every_);
        EXPECT_NE(r.err.find("package.json is not indexed"), std::string::npos) << r.err;
    }
    const auto impact = run({"impact", "--diff", "-"}, diff);
    EXPECT_EQ(impact.exit, Exit::verdict_false) << impact.out;
    EXPECT_NE(impact.err.find("package.json\n"), std::string::npos) << impact.err;
}

// Nothing of a lockfile is indexed, and the sync that saw it change has seen it all the same:
// it was "changed since the last sync" for every command until some code changed too.
TEST_F(CliAffected, AChangedLockfileIsNotPendingAfterASync) {
    const auto pending = [&] {
        const auto r = run({"affected", "pkg/store.py", "--json"});
        EXPECT_EQ(r.exit, Exit::ok) << r.out;
        return r.json().root().require("data").require("index").require("pending_files").as_int();
    };
    for (const std::string text : {"{ \"left\": 1 }\n", "{ \"left\": 2, \"right\": 1 }\n"}) {
        spit(repo() / "bun.lock", text);
        ASSERT_EQ(run({"sync"}).exit, Exit::ok);
        EXPECT_EQ(pending(), 0) << text;
    }
    fs::remove(repo() / "bun.lock");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(pending(), 0) << "deleted";
}

// A list that is short of a test says so: whoever runs it believes it is all.
TEST_F(CliAffected, WhatALimitOrTheDepthLeavesOutIsSaid) {
    spit(repo() / "pkg/base.py", "def base_value():\n    return 1\n");
    spit(repo() / "pkg/mid.py", "from pkg.base import base_value\n\n\n"
                                "def mid_value():\n    return base_value()\n");
    for (const std::string name : {"one", "two"}) {
        spit(repo() / ("tests/test_" + name + ".py"), "from pkg.mid import mid_value\n\n\n"
                                                      "def test_" +
                                                          name + "():\n    assert mid_value()\n");
    }
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto whole = run({"affected", "pkg/base.py", "--json"});
    const auto expect = [](const CliRun& r, std::int64_t total, bool truncated, bool deeper) {
        const auto doc = r.json();
        const auto data = doc.root().require("data");
        EXPECT_EQ(data.require("total").as_int(), total) << r.out;
        EXPECT_EQ(data.require("truncated").as_bool(), truncated) << r.out;
        EXPECT_EQ(data.require("deeper").as_bool(), deeper) << r.out;
    };
    expect(whole, 2, false, false);
    EXPECT_EQ(whole.err, "");

    // One dependent more than one: the walk itself is never cut.
    const auto cut = run({"affected", "pkg/base.py", "--limit", "1"});
    EXPECT_EQ(cut.exit, Exit::verdict_false);
    EXPECT_EQ(cut.out, "tests/test_one.py\n");
    EXPECT_NE(cut.err.find("1 of 2 test files are listed"), std::string::npos) << cut.err;
    expect(run({"affected", "pkg/base.py", "--limit", "1", "--json"}), 2, true, false);

    const auto near = run({"affected", "pkg/base.py", "--depth", "1"});
    EXPECT_EQ(near.exit, Exit::verdict_false);
    EXPECT_EQ(near.out, "");
    EXPECT_NE(near.err.find("beyond --depth 1"), std::string::npos) << near.err;
    expect(run({"affected", "pkg/base.py", "--depth", "1", "--json"}), 0, false, true);

    // The limit cuts a list of every test file too; the depth cuts nothing of it.
    const auto every = run({"affected", "bun.lock", "--limit", "1"});
    EXPECT_EQ(every.exit, Exit::verdict_false);
    EXPECT_EQ(every.out, "test/config.test.ts\n");
    EXPECT_NE(every.err.find("1 of 4 test files are listed"), std::string::npos) << every.err;
    const auto deep = run({"affected", "bun.lock", "pkg/base.py", "--depth", "1", "--json"});
    EXPECT_EQ(deep.exit, Exit::ok) << deep.err;
    expect(deep, 4, false, true);
}

// `drive` calls the interface's method, and the test calls `drive`: neither names Fake, whose
// `step` is what both of them run.
TEST_F(CliAffected, AChangedOverrideIsReachedThroughWhatItOverrides) {
    spit(repo() / "src/port.ts", "export interface Port {\n  step(): void;\n}\n");
    spit(repo() / "src/fake.ts", "import { Port } from './port';\n"
                                 "export class Fake implements Port {\n  step() {}\n"
                                 "  alone() {}\n}\n");
    spit(repo() / "src/drive.ts", "import { Port } from './port';\n"
                                  "export function drive(p: Port) {\n  p.step();\n}\n");
    spit(repo() / "src/spare.ts", "import { Fake } from './fake';\n"
                                  "function spare() {\n  return new Fake();\n}\n");
    spit(repo() / "test/drive.test.ts", "import { drive } from '../src/drive';\n"
                                        "test('drives', () => {\n  drive(null);\n});\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto changed = [](const std::string& line) {
        return "--- a/src/fake.ts\n+++ b/src/fake.ts\n@@ -" + line + " +" + line + " @@\n-x\n+y\n";
    };
    EXPECT_EQ(run({"affected", "--diff", "-"}, changed("3")).out, "test/drive.test.ts\n");
    EXPECT_EQ(run({"affected", "--diff", "-"}, changed("4")).out, "") << "nothing runs that one";
    const auto impact = run({"impact", "Fake.step"});
    EXPECT_NE(impact.out.find("  overrides Port.step (src/port.ts:2): a call of that may run this "
                              "one\n"),
              std::string::npos)
        << impact.out;
    EXPECT_NE(impact.out.find("unexplained: "), std::string::npos) << impact.out;
    EXPECT_EQ(impact.out.find("none found"), std::string::npos) << impact.out;
    const auto json = run({"impact", "Fake.step", "--json"});
    const auto doc = json.json();
    const auto zero = doc.root().require("data").require("unexplained_uses").elements();
    ASSERT_EQ(zero.size(), 1U) << json.out;
    EXPECT_EQ(zero[0].require("through_overridden").as_int(), 1) << json.out;
}

TEST_F(CliAffected, AZeroNamesTheUsesNoEdgeExplains) {
    spit(repo() / "pkg/late.py", "def late(plugin):\n    return plugin.serve_all()\n");
    spit(repo() / "pkg/all.py", "def serve_all():\n    return 1\n");
    // Past the 32 candidates a reference may have, so that no edge records the call.
    for (int i = 0; i < 40; ++i) {
        spit(repo() / ("many/m" + std::to_string(i) + ".py"), "def serve_all():\n    return 1\n");
    }
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto text = run({"relations", "pkg/all.py:serve_all"});
    EXPECT_NE(text.out.find("unexplained: 1 use of the name: pkg/late.py:2\n"), std::string::npos)
        << text.out;
    const auto json = run({"impact", "pkg/all.py:serve_all", "--json"});
    const auto doc = json.json();
    const auto uses = doc.root().require("data").require("unexplained_uses");
    ASSERT_EQ(uses.elements().size(), 1U) << json.out;
    EXPECT_EQ(uses.elements()[0].require("symbol").require("name").as_string(), "serve_all");
    const auto places = uses.elements()[0].require("uses").elements();
    ASSERT_EQ(places.size(), 1U) << json.out;
    EXPECT_EQ(places[0].require("line").as_int(), 2);
    EXPECT_NE(json.out.find("\"risk\":{\"level\":"), std::string::npos) << json.out;
}

TEST_F(CliAffected, OneCallerProvenHidesNoOtherUse) {
    for (int i = 0; i < 40; ++i) { // past the 32 candidates a reference may have
        const std::string n = std::to_string(i);
        spit(repo() / ("many/m" + n + ".py"),
             "class M" + n + ":\n    def aid(self):\n        return 1\n");
    }
    spit(repo() / "pkg/crew.py", "class Crew:\n    def aid(self):\n        return 1\n\n"
                                 "    def near(self):\n        return self.aid()\n");
    spit(repo() / "pkg/late.py", "def late(plugin):\n    return plugin.aid()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::string_view verb : {"symbol", "relations"}) {
        const auto r = run({verb, "Crew.aid"});
        EXPECT_NE(r.out.find("unexplained: 1 use of the name: pkg/late.py:2\n"), std::string::npos)
            << r.out;
    }
    const auto impact = run({"impact", "Crew.aid"});
    EXPECT_NE(impact.out.find("unexplained: looked for in tests alone, for 1 changed name"),
              std::string::npos)
        << impact.out;
    const auto json = run({"impact", "Crew.aid", "--json"}).json();
    EXPECT_EQ(json.root().require("data").require("names_not_checked").as_int(), 1);
}

TEST_F(CliAffected, ASyncedEditKeepsProvenAndPossibleTestsSeparate) {
    spit(repo() / "app/models/invoice.rb", "class Invoice < ApplicationRecord\n"
                                           "  def seal_invoice\n    1\n  end\nend\n");
    spit(repo() / "app/models/customer.rb",
         "class Customer < ApplicationRecord\n  has_many :invoices\nend\n");
    spit(repo() / "test/customer_test.rb", "class CustomerTest < Minitest::Test\n"
                                           "  def test_customer\n    Customer.new\n  end\nend\n");
    // An untyped receiver with more candidates than a reference may store has no edge.
    for (int i = 0; i < 40; ++i) {
        const auto n = std::to_string(i);
        spit(repo() / ("lib/other" + n + ".rb"),
             "class Other" + n + "\n  def seal_invoice\n    2\n  end\nend\n");
    }
    spit(repo() / "test/dynamic_test.rb", "class DynamicTest < Minitest::Test\n"
                                          "  def test_dynamic\n    plugin.seal_invoice\n"
                                          "  end\nend\n");
    const auto edit = [&](const std::string& name) {
        spit(repo() / ("test/" + name + "_test.rb"),
             "class " + name +
                 "Test < Minitest::Test\n"
                 "  def test_invoice\n    assert Invoice.new.seal_invoice\n  end\nend\n");
    };
    edit("Old");
    edit("Stable");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(sure({"affected", "app/models/invoice.rb", "--sure"}),
              "test/Old_test.rb\ntest/Stable_test.rb\n");

    fs::remove(repo() / "test/Old_test.rb");
    edit("Current");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto strict = run({"affected", "app/models/invoice.rb", "--sure", "--json"});
    EXPECT_EQ(strict.exit, Exit::ok) << strict.err;
    const auto doc = strict.json();
    const auto data = doc.root().require("data");
    const auto paths = data.require("paths").elements();
    ASSERT_EQ(paths.size(), 2U) << strict.out;
    EXPECT_EQ(paths[0].as_string(), "test/Current_test.rb");
    EXPECT_EQ(paths[1].as_string(), "test/Stable_test.rb");
    const auto holders = data.require("by_association").elements();
    ASSERT_EQ(holders.size(), 1U) << strict.out;
    EXPECT_EQ(holders.front().require("name").as_string(), "Customer");
    EXPECT_NE(strict.err.find("only an association ties Customer to the change"), std::string::npos)
        << strict.err;
    EXPECT_EQ(data.require("index").require("pending_files").as_int(), 0);

    const auto whole = run({"affected", "app/models/invoice.rb", "--json"});
    EXPECT_EQ(whole.exit, Exit::ok) << whole.err;
    const auto whole_doc = whole.json();
    const auto whole_data = whole_doc.root().require("data");
    const auto whole_holders = whole_data.require("by_association").elements();
    ASSERT_EQ(whole_holders.size(), 1U) << whole.out;
    EXPECT_EQ(whole_holders.front().require("name").as_string(), "Customer");
    const auto proven = whole_data.require("sure").elements();
    ASSERT_EQ(proven.size(), paths.size()) << whole.out;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        EXPECT_EQ(proven[i].as_string(), paths[i].as_string());
    }
    const auto whole_paths = whole_data.require("paths").elements();
    ASSERT_GE(whole_paths.size(), paths.size() + 2) << whole.out;
    std::string listed;
    for (const auto& path : whole_paths) {
        listed += std::string(path.as_string()) + "\n";
    }
    EXPECT_TRUE(listed.starts_with("test/Current_test.rb\ntest/Stable_test.rb\n")) << listed;
    EXPECT_NE(listed.find("test/customer_test.rb\n"), std::string::npos) << listed;
    EXPECT_NE(listed.find("test/dynamic_test.rb\n"), std::string::npos) << listed;
    EXPECT_EQ(listed.find("test/Old_test.rb\n"), std::string::npos) << listed;
}

// What the index says of a file's words lets a scan leave it closed: not once it was written.
TEST_F(CliAffected, AUseWrittenSinceTheLastCommandIsNoZero) {
    fs::remove_all(repo());
    spit(repo() / "pkg/all.py", "def _idle():\n    return 1\n");
    spit(repo() / "pkg/late.py", "def late(plugin):\n    return plugin.other\n");
    clock_.pass(std::chrono::hours{1});
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::string_view verb : {"symbol", "relations", "impact"}) {
        const auto r = run({verb, "_idle"});
        EXPECT_NE(r.out.find("unexplained: none found in the indexed files"), std::string::npos)
            << verb << "\n"
            << r.out;
    }
    // As long as before, and past the candidates a reference may have: no edge records it.
    for (int i = 0; i < 40; ++i) {
        spit(repo() / ("many/m" + std::to_string(i) + ".py"), "def _idle():\n    return 1\n");
    }
    spit(repo() / "pkg/late.py", "def late(plugin):\n    return plugin._idle\n");
    for (const std::string_view verb : {"symbol", "relations", "impact"}) {
        const auto r = run({verb, "pkg/all.py:_idle"});
        EXPECT_NE(r.out.find("unexplained: 1 use of the name: pkg/late.py:2"), std::string::npos)
            << verb << "\n"
            << r.out;
    }
}

/// A minute goes by between two looks at it: every deadline is over once it is asked about.
class HurriedClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{std::chrono::minutes{++looks_}};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::now();
    }

private:
    mutable std::atomic<int> looks_{0};
};

// Each file of the language is opened to look for the name: from a disk that is busy that
// takes minutes, and whoever asked is gone by then.
TEST_F(CliAffected, AQuestionTheDeadlineStopsSaysHowManyFilesItDidNotRead) {
    fs::remove_all(repo());
    spit(repo() / "pkg/all.py", "def serve_all():\n    return 1\n");
    spit(repo() / "pkg/late.py", "def late():\n    return 2\n");
    spit(repo() / "pkg/later.py", "def later():\n    return 3\n");
    spit(repo() / "web/other.ts", "export function other() {}\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const HurriedClock hurried;
    for (const std::string_view verb : {"symbol", "relations", "impact"}) {
        SCOPED_TRACE(verb);
        told_ = &clock_;
        const auto whole = run({verb, "serve_all", "--json"});
        EXPECT_NE(whole.out.find(R"("complete":true,"unread_files":0)"), std::string::npos)
            << whole.out;

        told_ = &hurried;
        const auto text = run({verb, "serve_all"});
        EXPECT_EQ(text.exit, Exit::ok) << text.err;
        EXPECT_NE(text.out.find("unexplained: unknown, the deadline stopped the search for the "
                                "name: 3 files were not read\n"),
                  std::string::npos)
            << text.out;
        const auto json = run({verb, "serve_all", "--json"});
        EXPECT_NE(json.out.find(R"("complete":false,"unread_files":3)"), std::string::npos)
            << json.out;
    }
    // `map` decides nothing before it has read the last file, and the next process would begin
    // again: this one reads to the end, and shows a person how far it is (CliProgress).
    const auto map = run({"map", "--mode", "unreferenced"});
    EXPECT_NE(map.out.find("status: ok\nsummary: 3 definitions with no use found "),
              std::string::npos)
        << map.out;
}

// A test left out is a red build nobody saw: this one looks to the end, however long.
TEST_F(CliAffected, NoDeadlineStopsTheSearchForTheTestsToRun) {
    spit(repo() / "pkg/all.py", "def serve_all():\n    return 1\n");
    // Past the 32 candidates a reference may have, so that no edge records the call.
    for (int i = 0; i < 40; ++i) {
        spit(repo() / ("many/m" + std::to_string(i) + ".py"), "def serve_all():\n    return 1\n");
    }
    spit(repo() / "tests/test_late.py", "def test_late(plugin):\n    assert plugin.serve_all()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    ASSERT_EQ(run({"affected", "pkg/all.py"}).out, "tests/test_late.py\n");
    const HurriedClock hurried;
    told_ = &hurried;
    EXPECT_EQ(run({"affected", "pkg/all.py"}).out, "tests/test_late.py\n");
}

TEST_F(CliAffected, AffectedKeepsTheChangedPathWhenItNowNamesASymlink) {
    const auto changed = repo() / "src/config.ts";
    ASSERT_TRUE(fs::remove(changed));
    std::error_code error;
    fs::create_symlink("log.ts", changed, error);
#ifdef _WIN32
    if (error == std::errc::permission_denied || error.value() == 1314) {
        GTEST_SKIP() << "Creating a Windows symlink requires Developer Mode or elevation";
    }
#endif
    ASSERT_FALSE(error) << error.message();
    const auto expect_config_test = [&](const auto& path, const auto& cwd) {
        const auto result = run({"affected", path}, {}, cwd);
        EXPECT_EQ(result.err.find("not indexed"), std::string::npos) << result.err;
        EXPECT_TRUE(result.out.starts_with("test/config.test.ts\n")) << result.out;
    };
    expect_config_test("src/config.ts", repo());
    expect_config_test(changed.string(), repo());

    const auto alias = scratch_.path() / "alias";
    fs::create_directory_symlink(repo(), alias, error);
    ASSERT_FALSE(error) << error.message();
    expect_config_test("src/config.ts", alias);
    expect_config_test((alias / "src/config.ts").string(), repo());
}

TEST_F(CliAffected, AffectedDoesNotFollowAnOutsideSymlinkIntoTheCheckout) {
    const auto outside = scratch_.path() / "external-config.ts";
    std::error_code error;
    fs::create_symlink(repo() / "src/config.ts", outside, error);
#ifdef _WIN32
    if (error == std::errc::permission_denied || error.value() == 1314) {
        GTEST_SKIP() << "Creating a Windows symlink requires Developer Mode or elevation";
    }
#endif
    ASSERT_FALSE(error) << error.message();
    const auto result = run({"affected", "--json", outside.string()});
    EXPECT_EQ(result.exit, Exit::ok) << result.err;
    EXPECT_NE(result.out.find("\"all\":true,\"sure\":[]"), std::string::npos) << result.out;
    // The checkout root is canonical, but the supplied outside path may use a
    // Windows short-name alias for a parent directory.
    const auto lexical = outside.lexically_normal().lexically_relative(fs::canonical(repo()));
    ASSERT_FALSE(lexical.empty());
    EXPECT_NE(result.out.find("\"not_indexed\":[\"" + lexical.generic_string() + "\"]"),
              std::string::npos)
        << result.out;
}

// `git diff --name-only` names files from the top of the repository wherever it runs, and
// so does a diff: a list of the wrong file's tests would look like the right one.
TEST_F(CliAffected, StdinIsReadFromTheRootAsADiffIs) {
    spit(repo() / "services/api/src/config.ts", "export function apiOnly() { return 1; }\n");
    spit(repo() / "services/api/src/late.ts", "export function late() { return 1; }\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto api = repo() / "services/api";
    const auto named = run({"affected", "src/config.ts"});
    ASSERT_NE(named.out, "");

    const auto listed = run({"affected", "--stdin"}, "src/config.ts\n", api);
    EXPECT_EQ(listed.err.find("not indexed"), std::string::npos) << listed.err;
    EXPECT_EQ(listed.out, named.out);
    // It may have been meant from here, and both are files: said, with both.
    EXPECT_NE(listed.err.find("src/config.ts is read as src/config.ts, not as "
                              "services/api/src/config.ts"),
              std::string::npos)
        << listed.err;
    const auto absolute = (fs::canonical(repo()) / "src/config.ts").string() + "\n";
    const auto by_absolute = run({"affected", "--stdin"}, absolute, api);
    EXPECT_EQ(by_absolute.out, named.out);
    EXPECT_EQ(by_absolute.err.find("--relative"), std::string::npos) << by_absolute.err;

    // `--relative` names no file from the root: every test, and the reason beside it.
    const auto relative = run({"affected", "--stdin"}, "src/late.ts\n", api);
    EXPECT_EQ(relative.exit, Exit::ok);
    EXPECT_EQ(relative.out, every_);
    EXPECT_NE(relative.err.find("src/late.ts is not indexed"), std::string::npos) << relative.err;
    EXPECT_NE(relative.err.find("drop --relative"), std::string::npos) << relative.err;
    // An operand stays one from here.
    for (const auto& known : {run({"affected", "src/late.ts"}, {}, api),
                              run({"affected", "--stdin"}, "src/config.ts\n")}) {
        EXPECT_EQ(known.err.find("not indexed"), std::string::npos) << known.err;
        EXPECT_EQ(known.err.find("is read as"), std::string::npos) << known.err;
    }
}

TEST_F(CliAffected, AffectedReadsAListWithWindowsLineEnds) {
    const auto result = run({"affected", "--json", "--stdin"}, "\r\nsrc/config.ts\r\n");
    EXPECT_NE(result.out.find("\"not_indexed\":[]"), std::string::npos) << result.out;
    EXPECT_NE(result.out.find("test/config.test.ts"), std::string::npos) << result.out;
}

} // namespace
} // namespace ulsp::test
