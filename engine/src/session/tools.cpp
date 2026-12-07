// The session's MCP tools. Every code tool names its workspace by
// `projectPath` (default: the client's cwd), demand-indexes what the query
// needs, answers from that snapshot and ends with the completeness footer.
// Rendering is engine/render's, shared with the CLI.
#include "engine/index/queries.hpp"
#include "engine/render/answers.hpp"
#include "engine/session/federation.hpp"
#include "engine/session/front_end.hpp"

#include <string>
#include <utility>

namespace ulsp::session {
namespace {

constexpr std::size_t default_limit = 20;
constexpr std::size_t federated_uses = 50;

const char* const project_path_schema =
    R"("projectPath":{"type":"string","description":"The repository to ask (absolute, or relative to the client's working directory). Default: the client's working directory. Indexed on demand; no init needed."})";

std::string string_arg(const rpc::JsonValue& args, std::string_view key) {
    const auto value = args.field(key);
    return value.present() && !value.is_null() ? std::string(value.as_string()) : std::string();
}

bool bool_arg(const rpc::JsonValue& args, std::string_view key) {
    const auto value = args.field(key);
    return value.present() && !value.is_null() && value.as_bool();
}

std::size_t limit_arg(const rpc::JsonValue& args) {
    const auto value = args.field("limit");
    return value.present() && !value.is_null() ? value.as_uint32() : default_limit;
}

std::string required(const rpc::JsonValue& args, std::string_view key) {
    std::string value = string_arg(args, key);
    if (value.empty()) {
        throw core::ProtocolError("session tools", "'" + std::string(key) + "' is required",
                                  "pass a non-empty '" + std::string(key) + "'");
    }
    return value;
}

/// A snapshot to answer from, or an error result saying the load is still running.
struct Prepared {
    WorkspaceHost* host = nullptr;
    Answerable answer;
};

Prepared prepare(Session& session, const FrontEndContext& context, const rpc::JsonValue& args,
                 const Demand& demand, rpc::RequestContext& request) {
    WorkspaceHost& host = session.workspace(string_arg(args, "projectPath"));
    Answerable answer = host.prepare(demand, request.stop(), context.answer_deadline);
    if (!answer.snapshot) {
        throw core::IoError("session tools",
                            "the workspace " + host.root().string() + " is still loading",
                            "retry in a second; call `settle` to wait for it");
    }
    return {&host, std::move(answer)};
}

std::string search_text(const indexer::IndexSnapshot& snap, const std::string& query,
                        std::size_t limit) {
    rpc::MutDoc doc;
    const auto hits = indexer::search(snap, query, limit);
    return render::search(snap, query, hits, {doc, doc.object()}).text;
}

mcp::ToolSpec status_tool(Session& session) {
    return {
        .name = "status",
        .description = "Engine state: version, uptime, and every workspace this process "
                       "serves (root, cold/indexing/warm/evicted, files done and pending, "
                       "memory, sessions, last use). Call it to check the server is alive.",
        .input_schema = R"({"type":"object","properties":{},"additionalProperties":false})",
        .read_only = true,
        .destructive = false,
        .handler =
            [&session](const rpc::JsonValue& /*args*/, rpc::RequestContext& /*ctx*/) {
                return mcp::ToolResult{render_status(session.registry(), session.process()), false};
            },
    };
}

mcp::ToolSpec search_tool(Session& session, const FrontEndContext& context) {
    return {
        .name = "search",
        .description = "Ranked symbol search by name, qualified name or words. Works on a "
                       "repository nobody indexed yet: the files the query needs are indexed "
                       "first, and `pending_files` says how much is still to come. "
                       "`federated: true` searches every workspace this server has loaded.",
        .input_schema =
            std::string(
                R"({"type":"object","properties":{"query":{"type":"string"},"limit":{"type":"integer","minimum":1},"federated":{"type":"boolean"},)") +
            project_path_schema + R"(},"required":["query"]})",
        .read_only = true,
        .destructive = false,
        .handler =
            [&session, &context](const rpc::JsonValue& args, rpc::RequestContext& ctx) {
                const std::string query = required(args, "query");
                const std::size_t limit = limit_arg(args);
                const Demand demand{{}, query};
                const Prepared own = prepare(session, context, args, demand, ctx);
                std::string text = search_text(*own.answer.snapshot, query, limit) +
                                   completeness(*own.answer.snapshot, own.answer.timed_out);
                if (bool_arg(args, "federated")) {
                    for (const auto& host : session.registry().hosts()) {
                        if (host.get() == own.host || !host->loaded()) {
                            continue;
                        }
                        const Answerable other =
                            host->prepare(demand, ctx.stop(), context.answer_deadline);
                        if (other.snapshot) {
                            text += "\n## workspace " + host->root().string() + "\n" +
                                    search_text(*other.snapshot, query, limit) +
                                    completeness(*other.snapshot, other.timed_out);
                        }
                    }
                }
                return mcp::ToolResult{std::move(text), false};
            },
    };
}

std::string federated_uses_text(Session& session, const WorkspaceHost& own,
                                const std::string& name) {
    const auto package = package_name(own.root());
    if (!package) {
        return "\nfederated: " + own.root().string() +
               " names no package (package.json, "
               "go.mod, Cargo.toml, pyproject.toml)\n";
    }
    std::string text = "\nused from other workspaces (" + moniker(*package, name) + "):\n";
    std::size_t found = 0;
    for (const auto& host : session.registry().hosts()) {
        if (host.get() == &own || !host->loaded()) {
            continue;
        }
        const Answerable other = host->prepare({}, std::stop_token{}, std::chrono::seconds{1});
        if (!other.snapshot) {
            continue;
        }
        for (const FederatedUse& use : uses_of(*other.snapshot, *package, name, federated_uses)) {
            text += "- " + host->root().string() + "/" + use.path + ":" + std::to_string(use.line) +
                    " (import " + use.spec + ")\n";
            ++found;
        }
    }
    return found == 0 ? text + "(none in the loaded workspaces)\n" : text;
}

mcp::ToolSpec symbol_tool(Session& session, const FrontEndContext& context) {
    return {
        .name = "symbol",
        .description = "Where a symbol is and what it looks like: `name`, `A.b`, "
                       "`path:A.b` or a `#handle`. `federated: true` adds the uses of it in "
                       "other loaded workspaces that import this one's package.",
        .input_schema =
            std::string(
                R"({"type":"object","properties":{"name":{"type":"string"},"federated":{"type":"boolean"},)") +
            project_path_schema + R"(},"required":["name"]})",
        .read_only = true,
        .destructive = false,
        .handler =
            [&session, &context](const rpc::JsonValue& args, rpc::RequestContext& ctx) {
                const std::string spec = required(args, "name");
                Demand demand{{}, spec};
                if (const auto colon = spec.find(':');
                    colon != std::string::npos && spec.find("::") == std::string::npos) {
                    demand.paths.push_back(spec.substr(0, colon));
                }
                const Prepared own = prepare(session, context, args, demand, ctx);
                const auto& snap = *own.answer.snapshot;
                const auto rows = indexer::resolve_symbol(snap, spec);
                rpc::MutDoc doc;
                std::string text =
                    render::symbols(snap, own.host->root(), spec, rows, {doc, doc.object()}).text;
                if (bool_arg(args, "federated") && !rows.empty()) {
                    text += federated_uses_text(
                        session, *own.host, std::string(snap.symbols().qualified_name(rows[0])));
                }
                return mcp::ToolResult{text + completeness(snap, own.answer.timed_out), false};
            },
    };
}

mcp::ToolSpec settle_tool(Session& session, const FrontEndContext& context) {
    return {
        .name = "settle",
        .description = "Wait until every file on disk is indexed (a cold repository is indexed "
                       "lazily, query by query). Returns the epoch and `pending_files: 0` once "
                       "complete.",
        .input_schema =
            std::string(
                R"({"type":"object","properties":{"timeout_ms":{"type":"integer","minimum":1},)") +
            project_path_schema + R"(}})",
        .read_only = true,
        .destructive = false,
        .handler =
            [&session, &context](const rpc::JsonValue& args, rpc::RequestContext& ctx) {
                WorkspaceHost& host = session.workspace(string_arg(args, "projectPath"));
                const auto timeout = args.field("timeout_ms");
                const std::chrono::milliseconds deadline =
                    timeout.present() && !timeout.is_null()
                        ? std::chrono::milliseconds{timeout.as_uint32()}
                        : context.settle_deadline;
                const Answerable answer = host.settle(ctx.stop(), deadline);
                if (!answer.snapshot) {
                    return mcp::ToolResult{"settled: false\nworkspace: " + host.root().string() +
                                               "\nstill loading\n",
                                           false};
                }
                const auto& snap = *answer.snapshot;
                return mcp::ToolResult{
                    "settled: " + std::string(answer.timed_out ? "false" : "true") +
                        "\nworkspace: " + host.root().string() +
                        "\nepoch: " + std::to_string(snap.status().epoch) +
                        "\nfiles: " + std::to_string(snap.files().size()) + "\n" +
                        completeness(snap, answer.timed_out),
                    false};
            },
    };
}

} // namespace

mcp::ToolRegistry session_tools(Session& session, const FrontEndContext& context) {
    mcp::ToolRegistry tools;
    tools.add(status_tool(session));
    tools.add(search_tool(session, context));
    tools.add(symbol_tool(session, context));
    tools.add(settle_tool(session, context));
    return tools;
}

} // namespace ulsp::session
