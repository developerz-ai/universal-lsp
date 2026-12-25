// An answer that is a part says so, and one about several places is about all of them: whichever
// tool is asked, and however the symbol is named.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

/// A method so many have by name that no edge records its uses: `lines` of the program's, and one
/// of a test.
class EngineMcpCrowdedName : public ulsp::test::McpFixture {
protected:
    void with_uses(int lines) {
        std::string many;
        for (int i = 0; i < 40; ++i) {
            many +=
                "class M" + std::to_string(i) + ":\n    def spare(self):\n        return 1\n\n\n";
        }
        spit(repo() / "app/many.py", many);
        spit(repo() / "app/tool.py", "class Tool:\n    def spare(self):\n        return 1\n");
        std::string late = "from elsewhere import make\n\n\ndef late():\n";
        for (int i = 0; i < lines; ++i) {
            late += "    make().spare()\n";
        }
        spit(repo() / "app/late.py", late);
        spit(repo() / "test/test_late.py",
             "from elsewhere import make\n\n\ndef test_late():\n    assert make().spare()\n");
        start();
    }
};

// The first twenty uses were the program's, and no test was looked at.
TEST_F(EngineMcpCrowdedName, TheTestsAreLookedThroughForTheTests) {
    with_uses(25);
    const auto r = call("relations", R"({"handle":"app/tool.py:Tool.spare","direction":"tests"})");
    EXPECT_TRUE(has(r, "\nunexplained: 1 use of the name: test/test_late.py:5\n")) << r.text;
    EXPECT_TRUE(has(r, "; 1 unexplained use of the name\n")) << r.text;
    const auto all =
        call("relations", R"({"handle":"app/tool.py:Tool.spare","direction":"callers"})");
    EXPECT_TRUE(has(all, "\nunexplained: at least 20 uses of the name: app/late.py:5")) << all.text;
}

/// A class in two files, and who makes one: which part `new Till()` means no one can tell, and
/// nobody has to.
class EngineMcpPartialClass : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "shop/Shop.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n");
        spit(repo() / "shop/Till.cs", "namespace Shop;\npublic partial class Till {\n"
                                      "  public int coins;\n  public void Open() {}\n}\n");
        spit(repo() / "shop/Cash.cs", "namespace Shop;\npublic partial class Till {\n"
                                      "  public void Count() {}\n}\n");
        spit(repo() / "shop/Desk.cs", "namespace Shop;\npublic class Desk {\n"
                                      "  public object Make() {\n    return new Till();\n  }\n}\n");
        start();
    }
};

// A changed line is in one of the files, and what makes a Till depends on the class.
TEST_F(EngineMcpPartialClass, ALineOfOnePartIsAChangeOfTheClass) {
    const auto dependents = [](const ToolCall& answer) {
        const auto from = answer.text.find("\ndependents (");
        return from == std::string::npos
                   ? answer.text
                   : answer.text.substr(from, answer.text.find("\n\n", from) - from);
    };
    const auto whole = dependents(call("impact", R"({"handles":["Till"]})"));
    ASSERT_NE(whole.find("dependents (1 certain; "), std::string::npos) << whole;
    const auto line = call("impact", R"({"files_ranges":["shop/Till.cs:2"]})");
    EXPECT_EQ(dependents(line), whole) << line.text;
    const auto diff =
        call("impact", R"({"diff":"--- a/shop/Cash.cs\n+++ b/shop/Cash.cs\n@@ -2 +2 @@\n)"
                       R"(-class Till {\n+public partial class Till {\n"})");
    EXPECT_EQ(dependents(diff), whole) << diff.text;
}

TEST_F(EngineMcpPartialClass, IsUsedWhicheverToolIsAsked) {
    const auto related = call("relations", R"({"handle":"Till","direction":"references"})");
    EXPECT_TRUE(has(related, "Desk.Make")) << related.text;
    EXPECT_TRUE(has(related, "(any of its 2)")) << related.text;
    const auto about = call("symbol", R"({"handle":"Till"})");
    EXPECT_FALSE(has(about, "uncertain")) << about.text;
    const auto change = call("impact", R"({"handles":["Till"]})");
    EXPECT_TRUE(has(change, "dependents (1 certain; ")) << change.text;

    const auto all = call("explore", R"({"query":"Till"})");
    EXPECT_FALSE(has(all, "0 callers proven")) << all.text;
    EXPECT_FALSE(has(all, "0 references proven")) << all.text;
    std::size_t lines = 0; // of the class in the blast radius: one, whatever part is ranked first
    for (const auto* place : {"` (shop/Till.cs:2) — ", "` (shop/Cash.cs:2) — "}) {
        lines += has(all, place) ? 1U : 0U;
    }
    EXPECT_EQ(lines, 1U) << all.text;
    const auto uses = all.text.find("**Uses of `");
    ASSERT_NE(uses, std::string::npos) << all.text;
    EXPECT_EQ(all.text.find("**Uses of `", uses + 1), std::string::npos) << all.text;
    EXPECT_NE(all.text.find("\n- shop/Desk.cs:4 in `", uses), std::string::npos) << all.text;
    EXPECT_NE(all.text.find("Desk.Make`: `return new Till();`", uses), std::string::npos)
        << "no doubt between them\n"
        << all.text;
}

} // namespace
