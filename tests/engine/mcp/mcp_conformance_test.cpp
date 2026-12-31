// tools/list and tools/call conformance for the code tools: the ADR 0012
// set with honest annotations, bad arguments as isError (MCP 2025-11-25)
// naming the fix, an unknown tool as -32602, an unindexed workspace answered
// on demand (ADR 0015), descriptions worded as facts (gold-standards write
// safety), concurrent calls.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <future>
#include <regex>
#include <set>

namespace {

using namespace ulsp;
namespace fs = std::filesystem;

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
        // By `apply` alone the shim knows a call that it must not make twice when the daemon
        // dies under it (engine/src/daemon/relay.cpp).
        const auto apply = tool.require("inputSchema").require("properties").field("apply");
        ASSERT_EQ(apply.present(), writes) << name;
        if (writes) {
            EXPECT_FALSE(apply.require("default").as_bool()) << name;
        }
        if (name == "explore") {
            EXPECT_TRUE(tool.require("_meta").require("anthropic/alwaysLoad").as_bool());
        }
    }
    EXPECT_EQ(names,
              (std::set<std::string>{"explore", "search", "symbol", "relations", "impact", "path",
                                     "map", "structural_search", "status", "settle", "edit_symbol",
                                     "rename", "changes_since", "trace_to_symbols"}));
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
    // A host that loads one tool at once shows the others by name alone: 101 recorded runs asked
    // `impact` once (docs/engine/evals.md). So the one it shows says whose question that is.
    for (const auto& tool : doc.root().require("result").require("tools").elements()) {
        const std::string description(tool.require("description").as_string());
        if (tool.require("name").as_string() == "explore") {
            EXPECT_NE(description.find("What breaks if X changes: `impact`"), std::string::npos)
                << description;
        }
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
        {R"({"name":"explore","arguments":{"query":"x","projectPath":"no/such/dir"}})",
         "is not a directory"},
        {R"({"name":"explore","arguments":{"query":"x","projectPath":7}})",
         "'projectPath' must be a string"},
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

// ADR 0015: a workspace is indexed on demand by the first call naming it;
// there is no `ulsp init` step to forget.
TEST_F(EngineMcpConformance, AnUnindexedWorkspaceAnswersWithoutInit) {
    start(false, std::chrono::minutes{1}); // a cold load, however slow the machine
    const auto r = call("explore", R"({"query":"open_store"})");
    EXPECT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("- `open_store` (pkg/store.py:6)"), std::string::npos) << r.text;
    EXPECT_FALSE(call("status").is_error);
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
    start(true, std::chrono::milliseconds{0}); // loaded: the deadline cuts the answer
    for (const auto& [tool, args] : std::vector<std::pair<std::string, std::string>>{
             {"explore", R"({"query":"main parseConfig"})"},
             {"structural_search", R"j({"pattern":"main()","lang":"typescript"})j"}}) {
        const auto r = call(tool, args);
        EXPECT_FALSE(r.is_error) << r.text;
        EXPECT_TRUE(r.text.starts_with("status: partial\n")) << tool << "\n" << r.text;
        EXPECT_NE(r.text.find("\nretry_after: 1s\n"), std::string::npos) << r.text;
    }
}

// It blamed the file with the definition, and its advice was to leave that one out.
TEST_F(EngineMcpConformance, ARenameWithoutTimeSaysThatTheSearchTookIt) {
    start(true, std::chrono::milliseconds{0});
    const auto path = repo() / "src/config.ts";
    const auto before = ulsp::test::slurp(path);
    for (const std::string more : {"", R"(,"apply":true)", R"(,"allow_heuristic":true)",
                                   R"(,"apply":true,"allow_heuristic":true)"}) {
        const auto r =
            call("rename", R"({"handle":"parseConfig","new_name":"readConfig")" + more + "}");
        EXPECT_FALSE(r.is_error) << r.text;
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("took all the time of this answer"), std::string::npos) << r.text;
        EXPECT_NE(r.text.find("ask again"), std::string::npos) << r.text;
        EXPECT_EQ(ulsp::test::slurp(path), before);
    }
}

// A path search the deadline cut before it found or ruled out a route is
// `partial`, never `not_found`: with guesses allowed and the best route over
// max_hops, a shorter guessed one may be a walk away (PR #288 review).
TEST_F(EngineMcpConformance, APathSearchCutByTheDeadlineIsPartialNotNotFound) {
    start(true, std::chrono::milliseconds{0});
    for (const std::string args : {
             R"({"from":"restart","to":"defaults","k":2,"max_hops":2,"allow_heuristic":true})",
             R"({"from":"restart","to":"defaults","k":2})",
             R"({"from":"restart","to":"defaults"})",
         }) {
        const auto r = call("path", args);
        EXPECT_FALSE(r.is_error) << r.text;
        EXPECT_TRUE(r.text.starts_with("status: partial\n")) << args << "\n" << r.text;
        EXPECT_NE(r.text.find("\nretry_after: 1s\n"), std::string::npos) << r.text;
        EXPECT_EQ(r.text.find("not_found"), std::string::npos) << r.text;
    }
}

// dz contract #3: a cold workspace out of time has nothing the call needs, so
// "no symbol matches" would be a lie. Whether the empty first snapshot is
// published before the deadline is a race, and both outcomes are honest:
// isError to retry in 2 s (no snapshot yet), or partial to retry in 1 s.
TEST_F(EngineMcpConformance, AColdWorkspaceOutOfTimeIsNeverSuccessShaped) {
    start(false, std::chrono::milliseconds{0}); // cold, and no time to index
    const auto r = call("explore", R"({"query":"open_store"})");
    if (r.is_error) {
        EXPECT_TRUE(r.text.starts_with("status: error\n")) << r.text;
        EXPECT_NE(r.text.find("\nretry_after: 2s\n"), std::string::npos) << r.text;
    } else {
        EXPECT_TRUE(r.text.starts_with("status: partial\n")) << r.text;
        EXPECT_NE(r.text.find("\nretry_after: 1s\n"), std::string::npos) << r.text;
    }
}

// dz contract #10, the part that holds on any machine: the handshake waits for
// no index. Another session has opened the same repository, whose first index
// is held at its start; `initialize` and `tools/list` answer regardless.
TEST_F(EngineMcpConformance, TheHandshakeAnswersWhileTheFirstIndexIsStillHeld) {
    std::promise<void> opening;
    std::promise<void> release;

    // Lets the host thread go on every way out, a failed assertion included.
    struct OpenOnExit {
        std::promise<void>& gate;

        ~OpenOnExit() { gate.set_value(); }
    };

    session::RegistryOptions options;
    options.host.registry = &analysis::parse::LanguageRegistry::builtin();
    options.host.clock = &harness_.clock;
    options.host.cache_env = cache_env();
    options.host.threads = 2;
    options.host.watcher = [&, gate = release.get_future().share()](const fs::path&) {
        opening.set_value();
        gate.wait();
        return std::make_unique<watch::NullWatcher>();
    };
    registry_.emplace(std::move(options));
    const session::Lease other = registry_->acquire(repo());
    const OpenOnExit opener{release};
    other.host().load();
    ASSERT_EQ(opening.get_future().wait_for(std::chrono::minutes{1}), std::future_status::ready);

    session_.emplace(*registry_, repo(), process_);
    server_.emplace(harness_.dispatcher,
                    mcp::code_tools(*session_, harness_.clock, mcp::CodeToolsOptions{}));
    EXPECT_NE(request("initialize", R"({"protocolVersion":"2025-06-18","capabilities":{}})")
                  .find(R"("serverInfo")"),
              std::string::npos);
    harness_.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
    EXPECT_NE(request("tools/list", "{}").find(R"("name":"explore")"), std::string::npos);
    EXPECT_EQ(other.host().latest(), nullptr) << "the index was not held: nothing proven";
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
