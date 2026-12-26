// What `ulsp impact` says of tests: the ones that are proven, those that only may run the change,
// and that none found is not none. In text, and in the fields of `--json`, whose old ones keep
// their meaning (docs/engine/cli-json.md).
#include "cli_fixture.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliImpactTests : public CliFixture {
protected:
    /// `Crew._aid` with one proven caller, 40 methods of its name (past the 32 candidates that a
    /// reference may have, so no edge records a call on a value nothing types), and `files`.
    void index(const std::vector<std::pair<std::string, std::string>>& files) {
        fs::remove_all(repo());
        spit(repo() / "pkg/crew.py", "class Crew:\n    def _aid(self):\n        return 1\n\n"
                                     "    def near(self):\n        return self._aid()\n");
        for (int i = 0; i < 40; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("many/m" + n + ".py"),
                 "class M" + n + ":\n    def _aid(self):\n        return 1\n");
        }
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        ASSERT_EQ(run({"init"}).exit, Exit::ok);
    }
};

constexpr const char* kTest =
    "def test_it(crew):\n    assert crew._aid()\n    assert crew._aid() == 1\n";

TEST_F(CliImpactTests, APossibleTestIsToldWithItsPlacesAndNeverAsZero) {
    index({{"tests/test_crew.py", kTest}});
    const auto diff = "--- a/pkg/crew.py\n+++ b/pkg/crew.py\n@@ -3 +3 @@\n-        return 1\n"
                      "+        return 2\n";
    for (const auto& text : {run({"impact", "Crew._aid"}), run({"impact", "--diff", "-"}, diff)}) {
        const auto headline = text.out.substr(0, text.out.find('\n'));
        EXPECT_NE(headline.find("; tests: none proven, 1 possible"), std::string::npos) << text.out;
        EXPECT_NE(text.out.find(", tests none proven, 1 possible)\n"), std::string::npos)
            << text.out;
        EXPECT_NE(text.out.find("tests: none proven, 1 possible\n"
                                "  possible: tests/test_crew.py:2, 3\n"),
                  std::string::npos)
            << text.out;
        EXPECT_EQ(text.out.find("0 test"), std::string::npos) << text.out;
        EXPECT_EQ(text.out.find("tests 0"), std::string::npos) << text.out;
    }
}

// `new Till()` can mean either part of the class: a line of one of them is a change of it.
TEST_F(CliImpactTests, ALineOfAPartialClassIsAChangeOfTheClass) {
    index({{"shop/Shop.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n"},
           {"shop/Till.cs", "namespace Shop;\npublic partial class Till {}\n"},
           {"shop/Cash.cs", "namespace Shop;\npublic partial class Till {}\n"},
           {"shop/Desk.cs", "namespace Shop;\npublic class Desk {\n"
                            "  public object Make() { return new Till(); }\n}\n"}});
    const auto r =
        run({"impact", "--diff", "-"}, "--- a/shop/Till.cs\n+++ b/shop/Till.cs\n@@ -2 +2 @@\n"
                                       "-class Till {}\n+public partial class Till {}\n");
    EXPECT_NE(r.out.find("Desk.Make"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("(any of its 2)"), std::string::npos) << r.out;
}

TEST_F(CliImpactTests, TheFieldsOfJsonTellPossibleFromProven) {
    index({{"tests/test_crew.py", kTest},
           {"tests/test_near.py", "from pkg.crew import Crew\n\n\n"
                                  "def test_near():\n    assert Crew().near()\n"}});
    const auto doc = run({"impact", "Crew._aid", "--json"}).json();
    const auto data = doc.root().require("data");
    EXPECT_EQ(data.require("tests_known").as_string(), "proven");
    ASSERT_EQ(data.require("tests").elements().size(), 1U);
    EXPECT_EQ(data.require("tests").elements()[0].as_string(), "tests/test_near.py");
    EXPECT_EQ(data.require("risk").require("tests").as_int(), 1);
    const auto possible = data.require("possible_tests").elements();
    ASSERT_EQ(possible.size(), 1U);
    EXPECT_EQ(possible[0].require("path").as_string(), "tests/test_crew.py");
    EXPECT_EQ(possible[0].require("why").as_string(), "unexplained_use");
    const auto lines = possible[0].require("lines").elements();
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(lines[0].as_int(), 2);
    EXPECT_EQ(data.require("test_files_unread").as_int(), 0);
    EXPECT_EQ(data.require("test_names_not_checked").as_int(), 0);
    EXPECT_FALSE(data.require("test_walk_cut").as_bool());
    // The depth bounds `dependents`, not the tests: this one is two hops away.
    const auto near = run({"impact", "Crew._aid", "--depth", "1", "--json"}).json();
    EXPECT_EQ(near.root().require("data").require("dependents").elements().size(), 1U);
    ASSERT_EQ(near.root().require("data").require("tests").elements().size(), 1U);
    EXPECT_EQ(near.root().require("data").require("risk").require("tests").as_int(), 1);
}

// A test in Lua calls what C defines through a table nothing here fills.
TEST_F(CliImpactTests, ATestOfAnotherLanguageMayRunWhatCLinks) {
    index({{"src/api.c", "int nvim_paths(int all) { return all; }\n"},
           {"test/api_spec.lua", "local api = require('test.helpers').api\n"
                                 "it('lists', function()\n  eq(1, api.nvim_paths(1))\nend)\n"}});
    const auto r = run({"impact", "nvim_paths"});
    EXPECT_NE(r.out.find("  possible: test/api_spec.lua:3\n"), std::string::npos) << r.out;
}

// `tests` empty and `risk.tests` 0 are "none found": `tests_known` says what that is worth.
TEST_F(CliImpactTests, AnEmptyListSaysWhetherAnyoneKnows) {
    const auto known = [&] {
        const auto doc = run({"impact", "Crew._aid", "--json"}).json();
        const auto data = doc.root().require("data");
        EXPECT_TRUE(data.require("tests").elements().empty());
        EXPECT_EQ(data.require("risk").require("tests").as_int(), 0);
        return std::string(data.require("tests_known").as_string());
    };
    index({{"tests/test_crew.py", kTest}});
    EXPECT_EQ(known(), "possible");
    index({{"tests/test_other.py", "def test_other():\n    assert 1\n"}});
    EXPECT_EQ(known(), "unknown");
    index({});
    EXPECT_EQ(known(), "none_indexed");
}

} // namespace
} // namespace ulsp::test
