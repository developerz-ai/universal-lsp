#include "engine/mcp/server.hpp"

#include "engine/crash/activity.hpp"
#include "engine/mcp/tool_args.hpp"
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

/// The property names of a closed schema (`"additionalProperties":false`);
/// nullopt for an open one.
std::optional<std::vector<std::string>> closed_properties(const std::string& name,
                                                          const rpc::JsonValue& schema) {
    const rpc::JsonValue additional = schema.field("additionalProperties");
    if (!additional.present()) {
        return std::nullopt;
    }
    if (!yyjson_is_bool(additional.raw())) {
        bad_tool(name, "has an input schema whose additionalProperties is not a boolean");
    }
    if (additional.as_bool()) {
        return std::nullopt;
    }
    std::vector<std::string> names;
    const rpc::JsonValue properties = schema.field("properties");
    if (!properties.present()) {
        return names;
    }
    if (!properties.is_object()) {
        bad_tool(name, "has an input schema whose properties is not an object");
    }
    yyjson_obj_iter iter = yyjson_obj_iter_with(properties.raw());
    for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&iter)) != nullptr;) {
        names.emplace_back(yyjson_get_str(key), yyjson_get_len(key));
    }
    return names;
}

/// Rejects a key the tool's closed schema does not declare, before the
/// handler runs: one check for every tool, whatever its handler reads.
void check_closed(const ToolRegistry::Entry& entry, const rpc::JsonValue& arguments) {
    if (!entry.closed_properties || !arguments.present()) {
        return;
    }
    const auto& known = *entry.closed_properties;
    yyjson_obj_iter iter = yyjson_obj_iter_with(arguments.raw());
    for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&iter)) != nullptr;) {
        const std::string_view arg(yyjson_get_str(key), yyjson_get_len(key));
        if (std::ranges::find(known, arg) == known.end()) {
            std::string list;
            for (const auto& k : known) {
                list += (list.empty() ? "" : ", ") + k;
            }
            throw BadArgument(entry.spec.name, "unknown argument '" + std::string(arg) + "'",
                              known.empty() ? "call it with no arguments: {}"
                                            : "pass only these arguments: " + list);
        }
    }
}

} // namespace

std::string_view instructions() noexcept {
    return "ulsp is a code-intelligence engine for this workspace. It parses the code itself "
           "(no external language servers) and answers with repo-relative path:line references "
           "and line-numbered verbatim source. `explore` takes a question or symbol names and "
           "returns blast radius, relationships and source in one call: the general entry "
           "point. `search` finds symbols; `symbol`, `relations`, `impact` (also from a diff), "
           "`path` and `map` go deeper; `structural_search` matches code shapes ($X, $$$); "
           "`trace_to_symbols` maps a stack trace to definitions. Before an edit, `impact` shows "
           "who else is affected: fix the cause they share, not one caller. Symbol lines carry a "
           "#handle any tool accepts. `settle` waits until edits on disk are indexed; "
           "`changes_since` lists definitions changed after an epoch. `edit_symbol` and "
           "`rename` write only with apply:true and refuse edits that add parse errors. "
           "Answers open with status, summary and index freshness and close with next: calls.";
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
    auto closed = closed_properties(spec.name, schema.root());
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
    entries_.push_back(
        Entry{std::move(spec), std::move(schema), std::move(meta), std::move(closed)});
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
    const rpc::JsonValue arguments = context.params().field("arguments");
    ToolResult outcome;
    try {
        if (arguments.present() && !arguments.is_object()) {
            throw core::ProtocolError("mcp::tools/call", "arguments must be an object",
                                      "pass the tool's arguments as a JSON object");
        }
        check_closed(*entry, arguments);
        outcome = entry->spec.handler(arguments, context);
    } catch (const core::Cancelled&) {
        throw; // the dispatcher answers a cancelled request, not the tool
    } catch (const core::Error& e) {
        const std::string_view bug = core::how_to_report(e);
        outcome =
            ToolResult{std::string(e.what()).append(bug.empty() ? "" : "\n").append(bug), true};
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
