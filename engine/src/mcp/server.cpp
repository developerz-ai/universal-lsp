#include "engine/mcp/server.hpp"

#include "engine/version.h"

#include <algorithm>
#include <utility>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_tool_name = 128;

bool valid_tool_name(std::string_view name) noexcept {
    return !name.empty() && name.size() <= max_tool_name && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-' || c == '.';
    });
}

[[noreturn]] void bad_tool(const std::string& name, const std::string& problem) {
    throw core::InvariantError("mcp::ToolRegistry::add", "tool '" + name + "' " + problem,
                               "fix the ToolSpec in engine/src/mcp/tools/");
}

} // namespace

std::string_view instructions() noexcept {
    return "ulsp is a code-intelligence engine for the workspace it was started in. It parses "
           "the code itself (no external language servers) and answers structural questions: "
           "what a symbol is, who calls it, what breaks if it changes. Answers are text with "
           "repo-relative path:line references and line-numbered source, so a follow-up file "
           "read is rarely needed. Today the only tool is `status` (engine version, uptime). "
           "The code tools (explore, search, symbol, relations, impact, path, map, "
           "structural_search, settle, edit_symbol, rename) arrive in later releases; `explore` "
           "will be the one to call first. A tool that fails returns isError with the cause and "
           "the fix.";
}

void ToolRegistry::add(ToolSpec spec) {
    if (!valid_tool_name(spec.name)) {
        bad_tool(spec.name, "has an invalid name (1-128 of [A-Za-z0-9_.-])");
    }
    if (find(spec.name) != nullptr) {
        bad_tool(spec.name, "is registered twice");
    }
    if (!spec.handler) {
        bad_tool(spec.name, "has no handler");
    }
    rpc::JsonDoc schema = [&] {
        try {
            return rpc::JsonDoc::parse(spec.input_schema);
        } catch (const core::ProtocolError& e) {
            bad_tool(spec.name, std::string("has an input schema that is not JSON: ") + e.what());
        }
    }();
    const rpc::JsonValue type = schema.root().field("type");
    if (!schema.root().is_object() || !type.is_string() || type.as_string() != "object") {
        bad_tool(spec.name, "has an input schema whose \"type\" is not \"object\"");
    }
    entries_.push_back(Entry{std::move(spec), std::move(schema)});
}

const ToolRegistry::Entry* ToolRegistry::find(std::string_view name) const noexcept {
    const auto found =
        std::ranges::find_if(entries_, [&](const Entry& entry) { return entry.spec.name == name; });
    return found == entries_.end() ? nullptr : &*found;
}

McpServer::McpServer(rpc::Dispatcher& dispatcher, ToolRegistry tools)
    : dispatcher_(dispatcher), tools_(std::move(tools)) {
    if (dispatcher_.protocol() != rpc::Protocol::mcp) {
        throw core::InvariantError("mcp::McpServer", "dispatcher speaks LSP",
                                   "construct the dispatcher with rpc::Protocol::mcp");
    }
    const rpc::MethodOptions io{rpc::Exec::io_thread, {}};
    dispatcher_.add_request(
        "initialize", [this](rpc::RequestContext& context) { return initialize(context); }, io);
    dispatcher_.add_notification(
        "notifications/initialized",
        [this](const rpc::JsonValue& /*params*/) { dispatcher_.lifecycle().initialized(); }, io);
    dispatcher_.add_request(
        "ping", [](rpc::RequestContext& context) { return context.out().object(); }, io);
    dispatcher_.add_request("tools/list",
                            [this](rpc::RequestContext& context) { return list_tools(context); });
    dispatcher_.add_request("tools/call",
                            [this](rpc::RequestContext& context) { return call_tool(context); });
}

McpServer::~McpServer() {
    dispatcher_.drain();
}

rpc::MutVal McpServer::initialize(rpc::RequestContext& context) {
    const std::string_view requested = context.params().require("protocolVersion").as_string();
    rpc::MutDoc& out = context.out();

    rpc::MutVal tools = out.object();
    out.set(tools, "listChanged", out.boolean(false));
    rpc::MutVal capabilities = out.object();
    out.set(capabilities, "tools", tools);
    rpc::MutVal info = out.object();
    out.set(info, "name", out.string(server_name));
    out.set(info, "version", out.string(version_string()));

    rpc::MutVal result = out.object();
    out.set(result, "protocolVersion", out.string(rpc::negotiate_mcp_version(requested)));
    out.set(result, "capabilities", capabilities);
    out.set(result, "serverInfo", info);
    out.set(result, "instructions", out.string(instructions()));
    dispatcher_.lifecycle().initialize_answered();
    return result;
}

rpc::MutVal McpServer::list_tools(rpc::RequestContext& context) const {
    rpc::MutDoc& out = context.out();
    rpc::MutVal list = out.array();
    for (const ToolRegistry::Entry& entry : tools_.entries()) {
        rpc::MutVal annotations = out.object();
        out.set(annotations, "readOnlyHint", out.boolean(entry.spec.read_only));
        out.set(annotations, "destructiveHint", out.boolean(entry.spec.destructive));
        out.set(annotations, "openWorldHint", out.boolean(false)); // never the network
        rpc::MutVal tool = out.object();
        out.set(tool, "name", out.string(entry.spec.name));
        out.set(tool, "description", out.string(entry.spec.description));
        out.set(tool, "inputSchema", out.copy(entry.schema.root()));
        out.set(tool, "annotations", annotations);
        out.push(list, tool);
    }
    rpc::MutVal result = out.object();
    out.set(result, "tools", list);
    return result;
}

rpc::MutVal McpServer::call_tool(rpc::RequestContext& context) const {
    const std::string_view name = context.params().require("name").as_string();
    const ToolRegistry::Entry* entry = tools_.find(name);
    if (entry == nullptr) {
        throw rpc::RpcError(rpc::ErrorCode::invalid_params, "mcp::tools/call",
                            "unknown tool '" + std::string(name) + "'",
                            "call tools/list for the tool names this server has");
    }
    const rpc::JsonValue arguments = context.params().field("arguments");
    ToolResult outcome;
    try {
        if (arguments.present() && !arguments.is_object()) {
            throw core::ProtocolError("mcp::tools/call", "arguments must be an object",
                                      "pass the tool's arguments as a JSON object");
        }
        outcome = entry->spec.handler(arguments, context);
    } catch (const core::Cancelled&) {
        throw; // the dispatcher answers a cancelled request, not the tool
    } catch (const core::Error& e) {
        outcome = ToolResult{e.what(), true};
    }
    rpc::MutDoc& out = context.out();
    rpc::MutVal text = out.object();
    out.set(text, "type", out.string("text"));
    out.set(text, "text", out.string(outcome.text));
    rpc::MutVal content = out.array();
    out.push(content, text);
    rpc::MutVal result = out.object();
    out.set(result, "content", content);
    out.set(result, "isError", out.boolean(outcome.is_error));
    return result;
}

} // namespace ulsp::mcp
