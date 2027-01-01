// `workspace/symbol` with nothing typed: the specification has a client ask for every symbol so,
// and pickers open with it, as Claude Code's tool did when it had no words to send.
#include "lsp_navigation_fixture.hpp"

#include <set>
#include <string>

namespace ulsp::test {
namespace {

class LspEverySymbol : public LspNavigation {
protected:
    void SetUp() override {
        std::string many;
        for (int i = 0; i < 150; ++i) {
            many += "export function made" + std::to_string(i) + "() { return 1; }\n";
        }
        spit(repo() / "aaa/made.ts", many);
        spit(repo() / "ulsp.toml", "[index]\nrank_lower = [\"aaa/\"]\n");
        LspNavigation::SetUp();
    }

    std::multiset<std::string> names(const std::string& query) {
        const Reply r = request("workspace/symbol", R"({"query":")" + query + "\"}");
        EXPECT_EQ(r.error(), 0) << r.message();
        std::multiset<std::string> out;
        for (const auto& hit : r.result().elements()) {
            out.emplace(hit.require("name").as_string());
        }
        return out;
    }
};

TEST_F(LspEverySymbol, IsAsManyAsAnAnswerHasTheOnesThatMatterFirst) {
    const auto found = names("");
    EXPECT_EQ(found.size(), 100U);
    EXPECT_TRUE(found.contains("parseConfig"));
    EXPECT_TRUE(found.contains("Square"));
    EXPECT_TRUE(found.contains("made0")) << "what ranks lower is there where there is room";
    EXPECT_FALSE(found.contains("made149"));
    EXPECT_FALSE(names("nothingIsCalledThis").contains("parseConfig"));
}

} // namespace
} // namespace ulsp::test
