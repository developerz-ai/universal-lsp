// The smallest tool there is, for suites about the server and not about an index.
#ifndef ULSP_TESTS_ENGINE_MCP_BARE_TOOL_HPP
#define ULSP_TESTS_ENGINE_MCP_BARE_TOOL_HPP

#include "engine/mcp/server.hpp"

#include <string>

namespace ulsp::test {

/// `echo {"text": "..."}`: answers the text it was given.
inline mcp::ToolSpec echo_tool() {
    return {.name = "echo",
            .description = "Answers its text",
            .arguments = {mcp::arg::text("text", "What to answer")},
            .read_only = true,
            .destructive = false,
            .handler = [](const mcp::ToolArgs& args,
                          rpc::RequestContext&) { return mcp::ToolResult{args.text("text")}; },
            .meta = {}};
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_MCP_BARE_TOOL_HPP
