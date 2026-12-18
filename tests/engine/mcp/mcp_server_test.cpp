#include "../rpc/harness.hpp"
#include "engine/crash/activity.hpp"
#include "engine/mcp/server.hpp"
#include "engine/mcp/tools.hpp"
#include "engine/version.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::core::InvariantError;
using ulsp::mcp::McpServer;
using ulsp::mcp::ToolRegistry;
using ulsp::mcp::ToolResult;
using ulsp::mcp::ToolSpec;
using ulsp::rpc::ErrorCode;
using ulsp::rpc::JsonValue;
using ulsp::rpc::Protocol;
using ulsp::rpc::RequestContext;
using ulsp::test::error_code;
using ulsp::test::Harness;
using ulsp::test::parse;

constexpr const char* initialize =
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18",)"
    R"("capabilities":{},"clientInfo":{"name":"test","version":"1"}}})";

ToolSpec failing_tool() {
    return ToolSpec{
        .name = "fails",
        .description = "always fails",
        .input_schema = R"({"type":"object"})",
        .read_only = true,
        .destructive = false,
        .handler = [](const JsonValue&, RequestContext&) -> ToolResult {
            throw ulsp::core::IoError("test tool", "index missing", "run `ulsp index`");
        },
        .meta = {},
    };
}

/// Breaks an invariant, naming what a crash file would say the thread was doing.
ToolSpec broken_tool() {
    ToolSpec spec = failing_tool();
    spec.name = "broken";
    spec.handler = [](const JsonValue&, RequestContext&) -> ToolResult {
        throw InvariantError("test tool", "doing " + std::string(ulsp::crash::activity.request),
                             "a fix");
    };
    return spec;
}

struct Session {
    explicit Session(std::vector<ToolSpec> more = {})
        : server(h.dispatcher, tools(h.clock, std::move(more))) {}

    static ToolRegistry tools(const ulsp::core::Clock& clock, std::vector<ToolSpec> more) {
        ToolRegistry registry;
        registry.add(ulsp::mcp::status_tool(clock));
        registry.add(failing_tool());
        for (ToolSpec& spec : more) {
            registry.add(std::move(spec));
        }
        return registry;
    }

    /// Initializes, then returns the response to `request`.
    std::string call(const std::string& request) {
        h.send(initialize);
        h.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        h.send(request);
        return h.out.wait_for(2)[1];
    }

    Harness h{Protocol::mcp};
    McpServer server;
};

TEST(EngineMcpServer, InitializeNegotiatesAndDescribesTheServer) {
    Session s;
    s.h.send(initialize);
    const auto doc = parse(s.h.out.wait_for(1)[0]);
    const auto result = doc.root().require("result");
    EXPECT_EQ(result.require("protocolVersion").as_string(), "2025-06-18");
    EXPECT_EQ(result.require("serverInfo").require("name").as_string(), "ulsp");
    EXPECT_EQ(result.require("serverInfo").require("version").as_string(), ulsp::version_string());
    EXPECT_FALSE(result.require("capabilities").require("tools").require("listChanged").as_bool());
    EXPECT_LE(result.require("instructions").as_string().size(), 1024U);
}

TEST(EngineMcpServer, AnUnknownVersionGetsTheNewest) {
    Session s;
    s.h.send(
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"1999-01-01"}})");
    const auto doc = parse(s.h.out.wait_for(1)[0]);
    EXPECT_EQ(doc.root().require("result").require("protocolVersion").as_string(),
              ulsp::rpc::mcp_protocol_versions.front());
}

TEST(EngineMcpServer, PingWorksBeforeInitializeAndToolsDoNot) {
    Session s;
    s.h.send(R"({"jsonrpc":"2.0","id":1,"method":"ping"})");
    EXPECT_EQ(s.h.out.wait_for(1)[0], R"({"jsonrpc":"2.0","id":1,"result":{}})");
    s.h.send(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    EXPECT_EQ(error_code(s.h.out.wait_for(2)[1]), static_cast<int>(ErrorCode::invalid_request));
}

TEST(EngineMcpServer, ToolsListCarriesSchemaAndHints) {
    Session s;
    const auto doc = parse(s.call(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})"));
    const auto tools = doc.root().require("result").require("tools").elements();
    ASSERT_EQ(tools.size(), 2U);
    EXPECT_EQ(tools[0].require("name").as_string(), "status");
    EXPECT_EQ(tools[0].require("inputSchema").require("type").as_string(), "object");
    EXPECT_TRUE(tools[0].require("annotations").require("readOnlyHint").as_bool());
    EXPECT_FALSE(tools[0].require("annotations").require("destructiveHint").as_bool());
}

TEST(EngineMcpServer, StatusReportsVersionAndUptime) {
    Session s;
    s.h.clock.advance(std::chrono::seconds{90});
    const auto doc = parse(s.call(
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"status","arguments":{}}})"));
    const auto result = doc.root().require("result");
    EXPECT_FALSE(result.require("isError").as_bool());
    const auto content = result.require("content").elements();
    ASSERT_EQ(content.size(), 1U);
    EXPECT_EQ(content[0].require("type").as_string(), "text");
    const std::string_view text = content[0].require("text").as_string();
    EXPECT_NE(text.find("uptime_s: 90\n"), std::string::npos) << text;
    EXPECT_NE(text.find(std::string("version: ") + ulsp::version_string()), std::string::npos);
}

TEST(EngineMcpServer, AFailingToolIsAnIsErrorResultWithTheFix) {
    Session s;
    const auto doc = parse(
        s.call(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"fails"}})"));
    const auto result = doc.root().require("result");
    EXPECT_TRUE(result.require("isError").as_bool());
    const std::string_view text =
        result.require("content").elements()[0].require("text").as_string();
    EXPECT_NE(text.find("run `ulsp index`"), std::string::npos) << text;
    EXPECT_EQ(text.find("ulsp report"), std::string::npos) << "not a bug of ours: " << text;
}

TEST(EngineMcpServer, ABrokenInvariantNamesTheReportAndACrashWouldNameTheTool) {
    Session s({broken_tool()});
    const auto doc = parse(
        s.call(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"broken"}})"));
    const auto result = doc.root().require("result");
    EXPECT_TRUE(result.require("isError").as_bool());
    const std::string_view text =
        result.require("content").elements()[0].require("text").as_string();
    EXPECT_NE(text.find("doing broken"), std::string::npos) << text;
    EXPECT_NE(text.find("`ulsp report`"), std::string::npos) << text;
}

TEST(EngineMcpServer, NonObjectArgumentsAreAToolError) {
    Session s;
    const auto doc = parse(s.call(
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"status","arguments":[1]}})"));
    EXPECT_TRUE(doc.root().require("result").require("isError").as_bool());
}

TEST(EngineMcpServer, AnUnknownArgumentIsAToolErrorWhenTheSchemaIsClosed) {
    Session s;
    const auto doc = parse(s.call(
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"status","arguments":{"bogus":1}}})"));
    const auto result = doc.root().require("result");
    EXPECT_TRUE(result.require("isError").as_bool());
    const std::string_view text =
        result.require("content").elements()[0].require("text").as_string();
    EXPECT_NE(text.find("unknown argument 'bogus'"), std::string::npos) << text;
}

TEST(EngineMcpServer, AnOpenSchemaAcceptsAnyArgument) {
    Session s; // `fails` has no additionalProperties: its handler runs (and fails on its own)
    const auto doc = parse(s.call(
        R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"fails","arguments":{"x":1}}})"));
    const std::string_view text =
        doc.root().require("result").require("content").elements()[0].require("text").as_string();
    EXPECT_NE(text.find("index missing"), std::string::npos) << text;
}

TEST(EngineMcpServer, AnUnknownToolIsInvalidParams) {
    Session s;
    const std::string response =
        s.call(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"nope"}})");
    EXPECT_EQ(error_code(response), static_cast<int>(ErrorCode::invalid_params));
}

TEST(EngineMcpServer, BadToolDefinitionsAreBugs) {
    ToolRegistry registry;
    ToolSpec spec = failing_tool();
    spec.name = "has space";
    EXPECT_THROW(registry.add(spec), InvariantError);
    spec = failing_tool();
    spec.input_schema = R"({"type":"string"})";
    EXPECT_THROW(registry.add(spec), InvariantError);
    spec = failing_tool();
    spec.input_schema = "not json";
    EXPECT_THROW(registry.add(spec), InvariantError);
    spec = failing_tool();
    spec.input_schema = R"({"type":"object","additionalProperties":"no"})";
    EXPECT_THROW(registry.add(spec), InvariantError);
    spec = failing_tool();
    spec.input_schema = R"({"type":"object","properties":[],"additionalProperties":false})";
    EXPECT_THROW(registry.add(spec), InvariantError);
    registry.add(failing_tool());
    EXPECT_THROW(registry.add(failing_tool()), InvariantError);
}

} // namespace
