// A file that is no source, a bundle say, is in the index without a symbol. Every answer about it
// says that it was not read; one with a picture in a long line is a source like any other.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

constexpr std::string_view kWhy = "minified, its lines are too long for source";

class EngineMcpUnreadFile : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        std::string bundle;
        for (int i = 0; i < 400; ++i) {
            bundle += "function f" + std::to_string(i) + "(a){return parseConfig(a)};";
        }
        spit(repo() / "web/app.js", bundle);
        std::string logo = "import { parseConfig } from '../src/config';\n\n"
                           "export function Logo() {\n  parseConfig('logo');\n  return (\n"
                           "    <svg>\n      <path d=\"";
        for (int i = 0; i < 2000; ++i) {
            logo += "M" + std::to_string(i) + " 1.5";
        }
        spit(repo() / "web/logo.tsx", logo + "\" />\n    </svg>\n  );\n}\n");
        start();
    }
};

TEST_F(EngineMcpUnreadFile, ASourceWithOneLongLineIsRead) {
    const auto r = call("relations", R"({"handle":"parseConfig"})");
    EXPECT_TRUE(has(r, "function Logo")) << r.text;
    EXPECT_FALSE(has(call("symbol", R"({"file":"web/logo.tsx"})"), "0 symbols"));
}

TEST_F(EngineMcpUnreadFile, StatusNamesTheFilesThatWereNotRead) {
    const auto r = call("status", "{}");
    EXPECT_TRUE(has(r, "\n  unparsed: 1\n")) << r.text;
    EXPECT_TRUE(has(r, "\n  unparsed_files:\n    web/app.js: " + std::string(kWhy) + "\n"))
        << r.text;
}

// Nothing is said of what is not there: a repository of thirty languages has thirty such lines.
TEST_F(EngineMcpUnreadFile, StatusCountsOfALanguageWhatThereIs) {
    const auto r = call("status", "{}");
    EXPECT_TRUE(has(r, "    javascript: 1 file, 0 symbols, 1 not parsed, tier ")) << r.text;
    EXPECT_FALSE(has(r, " 0 with parse errors")) << r.text;
    EXPECT_FALSE(has(r, " 0 failed")) << r.text;
}

TEST_F(EngineMcpUnreadFile, AnOutlineOfItIsNotEmpty) {
    const auto r = call("symbol", R"({"file":"web/app.js"})");
    EXPECT_TRUE(has(r, "summary: web/app.js was not read: " + std::string(kWhy) + "\n")) << r.text;
    EXPECT_FALSE(has(r, "0 symbols")) << r.text;
}

TEST_F(EngineMcpUnreadFile, AnAnswerAboutItSaysSo) {
    const auto r = call("explore", R"({"query":"web/app.js"})");
    EXPECT_TRUE(has(r, "summary: web/app.js was not read: " + std::string(kWhy) + "\n")) << r.text;
    const auto with = call("explore", R"({"query":"web/app.js parseConfig"})");
    EXPECT_TRUE(has(with, "Not read: `web/app.js` (" + std::string(kWhy) + ")")) << with.text;
    EXPECT_TRUE(has(with, "- `parseConfig` (src/config.ts:2) — ")) << with.text;
}

// Its dependents are not none: nobody looked.
TEST_F(EngineMcpUnreadFile, TheImpactOfAChangeInItIsNotNothing) {
    for (const std::string question :
         {R"({"files_ranges":["web/app.js"]})", R"({"files_ranges":["web/app.js:1"]})",
          R"({"diff":"--- a/web/app.js\n+++ b/web/app.js\n@@ -1 +1 @@\n-a\n+b\n"})"}) {
        const auto r = call("impact", question);
        EXPECT_TRUE(has(r, "; 1 changed file was not read")) << question << r.text;
        EXPECT_TRUE(has(r, "\nnot read (1):\n- web/app.js: " + std::string(kWhy) + "\n")) << r.text;
    }
    EXPECT_FALSE(has(call("impact", R"({"handles":["parseConfig"]})"), "not read"));
}

} // namespace
