#include "engine/mcp/server.hpp"

#include "engine/crash/activity.hpp"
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

std::string error_text(const core::Error& error, std::optional<std::chrono::seconds> retry) {
    const std::string wait = retry ? std::to_string(retry->count()) + "s" : "";
    std::string out = "status: error\nsummary: " + error.problem() + "\n";
    if (retry) {
        out += "retry_after: " + wait + "\n";
    }
    out += "\ncause: " + error.problem() + "\nfix: " + error.fix() +
           "\nretry: " + (retry ? "after " + wait : "after the fix") + ", same call\n";
    if (const auto bug = core::how_to_report(error); !bug.empty()) {
        out.append(bug).append("\n");
    }
    return out;
}

rpc::MutVal result_of(rpc::MutDoc& doc, const ToolResult& outcome) {
    rpc::MutVal text = doc.object();
    doc.set(text, "type", doc.string("text"));
    doc.set(text, "text", doc.string(outcome.text));
    rpc::MutVal content = doc.array();
    doc.push(content, text);
    rpc::MutVal result = doc.object();
    doc.set(result, "content", content);
    doc.set(result, "isError", doc.boolean(outcome.is_error));
    return result;
}

std::string_view instructions() noexcept {
    return "ulsp has parsed this repository and knows which definition a call means. It answers:\n"
           "- who calls or uses X, above all where other classes have a method of that name: "
           "`explore` with `Class.method`\n"
           "- how does Y work, where is it: `explore` with the question, and the file if it is "
           "known\n"
           "- what breaks if X changes, which tests run it: `impact` with names or a diff\n"
           "- how does A reach B: `path`; every use of X, in pages: `relations`\n"
           "- a stack trace: `trace_to_symbols`; code of a shape ($X, $$$): `structural_search`; "
           "an unknown repository: `map`\n"
           "A text search is right for strings, comments, config and files that are not code.\n"
           "Answers say what is proven, what is uncertain and what was not read, and close with "
           "next: calls. Symbol lines carry a #handle any tool accepts. After files were written, "
           "`settle` waits until they are indexed; `changes_since` lists what changed. "
           "`edit_symbol` and `rename` write only with apply:true, by a shortened name only once "
           "the diff was shown.";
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
    check_declaration(spec.name, spec.arguments);
    std::optional<rpc::JsonDoc> meta;
    if (!spec.meta.empty()) {
        try {
            meta = rpc::JsonDoc::parse(spec.meta);
        } catch (const core::ProtocolError& e) {
            bad_tool(spec.name, std::string("has _meta that is not JSON: ") + e.what());
        }
        if (!meta->root().is_object()) {
            bad_tool(spec.name, "has _meta that is not a JSON object");
        }
    }
    entries_.push_back(Entry{std::move(spec), std::move(meta)});
}

const ToolRegistry::Entry* ToolRegistry::find(std::string_view name) const noexcept {
    const auto found =
        std::ranges::find_if(entries_, [&](const Entry& entry) { return entry.spec.name == name; });
    return found == entries_.end() ? nullptr : &*found;
}

McpServer::McpServer(rpc::Dispatcher& dispatcher, ToolRegistry tools,
                     std::function<void()> initialized)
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
        [this, then = std::move(initialized)](const rpc::JsonValue& /*params*/) {
            dispatcher_.lifecycle().initialized();
            if (then) {
                dispatcher_.run_ahead("notifications/initialized", then);
            }
        },
        io);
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
        out.set(tool, "inputSchema", input_schema(out, entry.spec.arguments));
        out.set(tool, "annotations", annotations);
        if (entry.meta) {
            out.set(tool, "_meta", out.copy(entry.meta->root()));
        }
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
    const crash::Doing doing(&crash::Activity::request, entry->spec.name);
    ToolResult outcome;
    try {
        const ToolArgs args(context.params().field("arguments"), entry->spec.name,
                            entry->spec.arguments);
        outcome = entry->spec.handler(args, context);
    } catch (const core::Cancelled&) {
        throw; // the dispatcher answers a cancelled request, not the tool
    } catch (const core::Error& e) {
        outcome = ToolResult{error_text(e), true};
    }
    return result_of(context.out(), outcome);
}

} // namespace ulsp::mcp
