// tools/list and tools/call conformance for the code tools: the ADR 0012
// set with honest annotations, bad arguments as isError (MCP 2025-11-25)
// naming the fix, an unknown tool as -32602, a missing index as isError
// (dz contract #3), descriptions worded as facts (gold-standards write
// safety), concurrent calls.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <regex>
#include <set>

namespace {

using ulsp::test::McpFixture;

class EngineMcpConformance : public McpFixture {};

TEST_F(EngineMcpConformance, ListsTheAdr0012ToolsWithHonestAnnotations) {
    start();
    const auto doc = ulsp::rpc::JsonDoc::parse(request("tools/list", "{}"));
    std::set<std::string> names;
    for (const auto& tool : doc.root().require("result").require("tools").elements()) {
        const std::string name(tool.require("name").as_string());
        names.insert(name);
        const auto ann = tool.require("annotations");
        const bool writes = name == "edit_symbol" || name == "rename";
        EXPECT_EQ(ann.require("readOnlyHint").as_bool(), !writes) << name;
        EXPECT_EQ(ann.require("destructiveHint").as_bool(), writes) << name;
        EXPECT_FALSE(ann.require("openWorldHint").as_bool()) << name;
        if (name == "explore") {
            EXPECT_TRUE(tool.require("_meta").require("anthropic/alwaysLoad").as_bool());
        }
    }
    EXPECT_EQ(names, (std::set<std::string>{"explore", "search", "symbol", "relations", "impact",
                                            "path", "map", "structural_search", "status", "settle",
                                            "edit_symbol", "rename"}));
}

TEST_F(EngineMcpConformance, DescriptionsAndInstructionsStateFactsNotOrders) {
    start();
    // gold-standards mcp-write-safety.md "Word it as a fact, not an order".
    const std::regex order(
        R"(\b(you must|never|always|must|start here|before calling|if unsure)\b)",
        std::regex::icase);
    const auto doc = ulsp::rpc::JsonDoc::parse(request("tools/list", "{}"));
    for (const auto& tool : doc.root().require("result").require("tools").elements()) {
        const std::string description(tool.require("description").as_string());
        EXPECT_FALSE(std::regex_search(description, order)) << tool.require("name").as_string();
    }
    const std::string instructions(ulsp::mcp::instructions());
    EXPECT_FALSE(std::regex_search(instructions, order)) << instructions;
    EXPECT_LE(instructions.size(), 1000U);
}

TEST_F(EngineMcpConformance, BadArgumentsAreToolErrorsNamingTheFix) {
    start();
    const std::vector<std::pair<std::string, std::string>> cases{
        {R"({"name":"explore","arguments":{}})", "'query' is required"},
        {R"({"name":"explore","arguments":{"query":7}})", "must be a string"},
        {R"({"name":"explore","arguments":{"query":"x","max_files":99}})", "outside 1..20"},
        {R"({"name":"search","arguments":{"query":"x","bogus":true}})", "unknown argument 'bogus'"},
        {R"({"name":"relations","arguments":{"handle":"x","direction":"sideways"}})", "use one of"},
        {R"({"name":"edit_symbol","arguments":{"handle":"x","op":"replace_body","text":"y","apply":"yes"}})",
         "must be true or false"},
        {R"({"name":"search","arguments":{"query":"x","cursor":"zz"}})",
         "not one this server issued"},
        {R"({"name":"explore","arguments":"query"})", "arguments must be an object"},
        {R"({"name":"explore","arguments":{"query":"x","projectPath":"/"}})",
         "outside the workspace"},
        {R"({"name":"explore","arguments":{"query":")" + std::string(2001, 'a') + R"("}})",
         "the limit is 2000"},
    };
    for (const auto& [params, expected] : cases) {
        const auto doc = ulsp::rpc::JsonDoc::parse(request("tools/call", params));
        const auto result = doc.root().require("result");
        EXPECT_TRUE(result.require("isError").as_bool()) << params;
        const std::string text(result.require("content").elements()[0].require("text").as_string());
        EXPECT_NE(text.find(expected), std::string::npos) << params << "\n" << text;
    }
}

TEST_F(EngineMcpConformance, AnUnknownToolIsInvalidParams) {
    start();
    EXPECT_EQ(ulsp::test::error_code(
                  request("tools/call", R"({"name":"codegraph_explore","arguments":{}})")),
              -32602);
}

TEST_F(EngineMcpConformance, AMissingIndexIsAnErrorWithTheFix) {
    start(false);
    const auto r = call("explore", R"({"query":"main"})");
    EXPECT_TRUE(r.is_error);
    EXPECT_NE(r.text.find("status: error"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("no index for"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("ulsp init"), std::string::npos) << r.text;
    EXPECT_TRUE(call("status").is_error);
}

TEST_F(EngineMcpConformance, AnIndexBuiltLaterIsPickedUpWithoutARestart) {
    start(false);
    EXPECT_TRUE(call("explore", R"({"query":"main"})").is_error);
    ASSERT_EQ(run({"init", "--no-marker"}).exit, ulsp::cli::Exit::ok);
    const auto r = call("explore", R"({"query":"main"})");
    EXPECT_FALSE(r.is_error) << r.text;
}

TEST_F(EngineMcpConformance, ConcurrentCallsAllAnswer) {
    start();
    constexpr int calls = 24;
    const std::size_t before = sent_;
    for (int i = 0; i < calls; ++i) {
        const char* tool = i % 3 == 0 ? "explore" : i % 3 == 1 ? "impact" : "search";
        const std::string args = i % 3 == 0   ? R"({"query":"serve"})"
                                 : i % 3 == 1 ? R"({"handles":["serve"]})"
                                              : R"({"query":"store"})";
        harness_.send(R"({"jsonrpc":"2.0","id":)" + std::to_string(1000 + i) +
                      R"(,"method":"tools/call","params":{"name":")" + tool + R"(","arguments":)" +
                      args + "}}");
    }
    const auto all = harness_.out.wait_for(before + calls);
    ASSERT_EQ(all.size(), before + calls);
    for (std::size_t i = before; i < all.size(); ++i) {
        const auto doc = ulsp::rpc::JsonDoc::parse(all[i]);
        EXPECT_FALSE(doc.root().require("result").require("isError").as_bool()) << all[i];
    }
}

TEST_F(EngineMcpConformance, APassedDeadlineAnswersPartialWithRetryAfter) {
    start(true, std::chrono::milliseconds{0});
    ASSERT_FALSE(call("status").is_error); // status waits for the index on its own
    for (const auto& [tool, args] : std::vector<std::pair<std::string, std::string>>{
             {"explore", R"({"query":"main parseConfig"})"},
             {"structural_search", R"j({"pattern":"main()","lang":"typescript"})j"}}) {
        const auto r = call(tool, args);
        EXPECT_FALSE(r.is_error) << r.text;
        EXPECT_TRUE(r.text.starts_with("status: partial\n")) << tool << "\n" << r.text;
        EXPECT_NE(r.text.find("\nretry_after: 1s\n"), std::string::npos) << r.text;
    }
}

TEST_F(EngineMcpConformance, EveryAnswerCarriesTheFrame) {
    start();
    for (const auto& [tool, args] : std::vector<std::pair<std::string, std::string>>{
             {"explore", R"({"query":"main"})"},
             {"search", R"({"query":"main"})"},
             {"symbol", R"({"handle":"main"})"},
             {"relations", R"({"handle":"main"})"},
             {"impact", R"({"handles":["main"]})"},
             {"path", R"({"from":"restart","to":"main"})"},
             {"map", "{}"},
             {"structural_search", R"j({"pattern":"main()","lang":"typescript"})j"},
             {"settle", "{}"},
         }) {
        const auto r = call(tool, args);
        EXPECT_TRUE(r.text.starts_with("status: ")) << tool << "\n" << r.text;
        EXPECT_NE(r.text.find("\nsummary: "), std::string::npos) << tool;
        EXPECT_NE(r.text.find("\nindex: epoch "), std::string::npos) << tool;
    }
}

} // namespace
