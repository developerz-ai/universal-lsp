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

} // namespace
