// The MCP front-end (ADR 0012): `initialize` with protocol-version
// negotiation and agent-facing `instructions`, `ping`, `tools/list` and
// `tools/call` over a fixed tool registry.
//
// A tool answers text (ADR 0012: text with `path:line`, not JSON). A tool that
// fails — a thrown `core::Error`, including bad arguments — answers
// `isError: true` in the frame `error_text` writes, so the agent can correct
// itself; only an unknown tool name is a JSON-RPC error (MCP 2025-11-25, tools).
#ifndef ULSP_ENGINE_MCP_SERVER_HPP
#define ULSP_ENGINE_MCP_SERVER_HPP

#include "engine/mcp/tool_args.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/rpc/json.hpp"

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp {

/// The server name clients show (ADR 0012).
inline constexpr std::string_view server_name = "ulsp";

/// `initialize`'s `instructions`: what the tools are for, under 1 KiB so a
/// host can put it in every system prompt.
std::string_view instructions() noexcept;

struct ToolResult {
    std::string text;
    bool is_error = false;
};

/// A failed call, in the frame every answer has: `status: error`, the problem as the
/// summary, then `cause:`, `fix:` and `retry:` (after `retry` when waiting is the fix),
/// and how to report it when it is a bug of ours.
std::string error_text(const core::Error& error,
                       std::optional<std::chrono::seconds> retry = std::nullopt);

/// The `result` of a `tools/call` that came to `outcome`.
rpc::MutVal result_of(rpc::MutDoc& doc, const ToolResult& outcome);

/// Runs on an interactive worker, `args` already checked against the tool's
/// declaration. `context.stop()` fires on cancellation; `context.progress()` reports to
/// a client that asked for it.
using ToolHandler = std::function<ToolResult(const ToolArgs& args, rpc::RequestContext& context)>;

struct ToolSpec {
    /// 1-128 of [A-Za-z0-9_.-] (MCP 2025-11-25). Public contract: ADR 0012.
    std::string name;
    std::string description;
    /// What it takes, and nothing else: its input schema (tool_args.hpp).
    Arguments arguments;
    bool read_only = true;
    bool destructive = false;
    ToolHandler handler;
    /// The tool's `_meta` in tools/list, as JSON object text; empty for none
    /// (`{"anthropic/alwaysLoad":true}` keeps a tool loaded in hosts that defer tools).
    std::string meta;
};

/// The tool set, fixed before serving (`tools.listChanged` is false).
class ToolRegistry {
public:
    /// Validates name, uniqueness and arguments; throws `InvariantError` — a bad
    /// tool definition is a bug in this repo, never client input.
    void add(ToolSpec spec);

    struct Entry {
        ToolSpec spec;
        std::optional<rpc::JsonDoc> meta;
    };

    const Entry* find(std::string_view name) const noexcept;

    const std::vector<Entry>& entries() const noexcept { return entries_; }

private:
    std::vector<Entry> entries_;
};

class McpServer {
public:
    /// Registers the MCP methods on `dispatcher`, which must speak `Protocol::mcp`.
    /// `initialized` runs on a worker once the client has said so, before any tool call.
    McpServer(rpc::Dispatcher& dispatcher, ToolRegistry tools,
              std::function<void()> initialized = {});
    /// Drains the dispatcher: its queued handlers point into this object.
    ~McpServer();
    McpServer(const McpServer&) = delete;
    McpServer& operator=(const McpServer&) = delete;
    McpServer(McpServer&&) = delete;
    McpServer& operator=(McpServer&&) = delete;

private:
    rpc::MutVal initialize(rpc::RequestContext& context);
    rpc::MutVal list_tools(rpc::RequestContext& context) const;
    rpc::MutVal call_tool(rpc::RequestContext& context) const;

    rpc::Dispatcher& dispatcher_;
    ToolRegistry tools_;
};

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_SERVER_HPP
