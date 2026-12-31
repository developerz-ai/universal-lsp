// A file that is no source, a bundle say, is in the index without a symbol. Every answer about it
// says that it was not read; one with a picture in a long line is a source like any other.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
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

// Of the two one was read: that neither defines a symbol nobody knows.
TEST_F(EngineMcpUnreadFile, OfSeveralFilesOnlyThoseThatWereReadDefineNothing) {
    write_file("src/note.js", "// nothing here\n");
    write_file("src/more.js", "// nor here\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"web/app.js src/note.js"})");
    EXPECT_TRUE(has(r, "summary: 2 files: 1 defines no symbol, 1 was not read\n")) << r.text;
    EXPECT_TRUE(has(r, "Not read: `web/app.js` (" + std::string(kWhy) + ")")) << r.text;
    const auto read = call("explore", R"({"query":"src/note.js src/more.js"})");
    EXPECT_TRUE(has(read, "summary: 2 files, none of which defines a symbol\n")) << read.text;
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

// What it writes nobody has judged, so that nothing else uses the name is no "none", and a rename
// leaves it behind.
TEST_F(EngineMcpUnreadFile, WhatMayUseANameThereIsTold) {
    std::string wide = "calledWide();";
    for (int i = 0; i < 1000; ++i) {
        wide += "var a" + std::to_string(i) + "=[" + std::to_string(i) + "];";
    }
    write_file("web/wide.js", wide + "\n");
    write_file("src/only.js", "function calledWide() {\n  return 1;\n}\n\n"
                              "function called() {\n  return 2;\n}\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const std::string told =
        "; not read, and may use the name: web/wide.js (" + std::string(kWhy) + ")";
    for (const std::string tool : {"relations", "explore"}) {
        const std::string key = tool == "explore" ? "query" : "handle";
        EXPECT_TRUE(has(call(tool, "{\"" + key + "\":\"calledWide\"}"), told)) << tool;
    }
    EXPECT_FALSE(has(call("relations", R"({"handle":"called"})"), "web/wide.js"));
    // The search takes `calledWide` for a name like `called`, so the answer has a line about each.
    const auto both = call("explore", R"({"query":"called"})").text;
    const auto line_of = [&](const std::string& name) {
        const auto at = both.find("- `" + name + "` (");
        return at == std::string::npos ? std::string() : both.substr(at, both.find('\n', at) - at);
    };
    EXPECT_FALSE(line_of("called").empty()) << both;
    EXPECT_EQ(line_of("called").find("web/wide.js"), std::string::npos) << both;
    const auto unused = call("map", R"({"mode":"unreferenced"})");
    EXPECT_TRUE(has(unused, "- function called (src/only.js:5)")) << unused.text;
    EXPECT_FALSE(has(unused, "function calledWide")) << unused.text;
    const auto rename = call("rename", R"({"handle":"calledWide","new_name":"calledNarrow"})");
    EXPECT_TRUE(has(rename, "not read, and may use the name, not renamed (1):\n- web/wide.js: " +
                                std::string(kWhy) + "\n"))
        << rename.text;
}

// It was counted among the files that were searched, with a "0 matches" for all of them.
TEST_F(EngineMcpUnreadFile, WhatGrewOverTheLimitSinceIsNamedAsNotSearched) {
    auto& host = session_->workspace("");
    const auto indexed = host.latest();
    std::string big = "parseConfig('late');\n";
    while (big.size() <= std::size_t{4} << 20) {
        big += "const row = [1, 'some text of a row'];\n";
    }
    spit(repo() / "src/config.ts", big);
    const ulsp::core::FakeClock clock;
    const auto search = [&] {
        const ulsp::mcp::ToolEnv env{
            indexed, repo(), ulsp::mcp::Deadline(clock, ulsp::mcp::default_deadline),
            nullptr, &host,  {}};
        ulsp::mcp::StructuralParams asked;
        asked.pattern = "parseConfig($X)";
        asked.lang = "typescript";
        asked.paths = {"src/config.ts"};
        return ulsp::mcp::structural_search(env, asked).frame;
    };
    const auto grown = search();
    EXPECT_EQ(grown.status, "partial") << grown.summary;
    EXPECT_NE(grown.summary.find("; 1 file was not searched"), std::string::npos) << grown.summary;
    EXPECT_NE(grown.body.find("\nnot searched (1):\n- src/config.ts: it grew over"),
              std::string::npos)
        << grown.body;
    std::filesystem::remove(repo() / "src/config.ts");
    const auto gone = search();
    EXPECT_EQ(gone.status, "ok") << "nothing matches in it";
    EXPECT_EQ(gone.body.find("not searched"), std::string::npos) << gone.body;
}

// It is not in the index at all.
TEST_F(EngineMcpUnreadFile, SoIsWhatIsTooLargeToBeIndexed) {
    std::string big = "calledBig();\n";
    while (big.size() <= std::size_t{4} << 20) {
        big += "var row = [1, \"some text of a row\"];\n";
    }
    write_file("src/big.js", big);
    write_file("src/only.js", "function calledBig() {\n  return 1;\n}\n\n"
                              "function called() {\n  return 2;\n}\n");
    write_file("src/only.py", "def called_there():\n    return 1\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("relations", R"({"handle":"calledBig"})");
    EXPECT_TRUE(has(r, "; not read, and may use the name: src/big.js (")) << r.text;
    EXPECT_TRUE(has(r, " index limit)")) << r.text;
    for (const std::string name : {"called", "called_there"}) {
        const auto other = call("relations", "{\"handle\":\"" + name + "\"}");
        EXPECT_FALSE(has(other, "src/big.js")) << other.text;
    }
}

} // namespace
