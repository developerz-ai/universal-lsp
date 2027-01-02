#include "engine/mcp/code_tools.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/session/workspace_host.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <string_view>
#include <utility>

namespace ulsp::mcp {
namespace {

/// How long a caller is told to wait for a workspace that is still loading.
constexpr std::chrono::seconds loading_retry{2};

/// The `projectPath` every tool takes (dz contract #1). Left out: the session's own.
/// `explore`, which a host always loads, says so for them all.
Argument project_path(std::string about = {}) {
    return arg::text("projectPath", std::move(about));
}

/// A string or the strings of an array: `call` is checked already.
void strings_of(const rpc::JsonValue& value, std::vector<std::string>& out) {
    if (value.is_string()) {
        out.emplace_back(value.as_string());
    } else if (value.is_array()) {
        for (const auto& item : value.elements()) {
            out.emplace_back(item.as_string());
        }
    }
}

/// Where the file of `path:name` ends, 0 for a symbol named without one (`A::b`, `a.b`).
std::size_t file_part(std::string_view spec) {
    const auto colon = spec.find(':');
    const bool file = colon != std::string_view::npos && !spec.substr(colon).starts_with("::") &&
                      spec.substr(0, colon).find_first_of("./\\") != std::string_view::npos;
    return file ? colon : 0;
}

/// What a call names, for demand indexing on a workspace not fully indexed
/// yet (ADR 0015): the symbols and words it asks about, the files it names.
session::Demand demand_of(const ToolArgs& args) {
    session::Demand demand;
    const rpc::JsonValue& call = args.call();
    if (!call.present()) {
        return demand;
    }
    std::vector<std::string> words;
    for (const std::string_view key : {"handle", "handles", "from", "to"}) {
        strings_of(call.field(key), words);
    }
    for (std::string& word : words) { // a path is one file, not the words it is made of
        if (const auto end = file_part(word); end != 0) {
            demand.paths.push_back(word.substr(0, end));
            word.erase(0, end + 1);
        }
    }
    for (const std::string_view key : {"query", "focus", "pattern", "diff"}) {
        strings_of(call.field(key), words);
    }
    for (const auto& word : words) {
        demand.query += (demand.query.empty() ? "" : " ") + word;
    }
    for (const std::string_view key : {"file", "paths", "files_ranges"}) {
        strings_of(call.field(key), demand.paths);
    }
    if (call.field("trace").present()) {
        demand.trace = call.field("trace").as_string();
    }
    const auto apply = call.field("apply"); // of every tool that writes, and of no other
    demand.everywhere = apply.present() && !apply.is_null() && apply.as_bool();
    return demand;
}

/// What kept a request that the deadline cut short, and before the body the files its
/// snapshot does not hold, when those are few enough to name all. "" when nothing cut it.
std::string say_cut(render::Frame& frame, const session::Answerable& answer) {
    if (!answer.timed_out) {
        return {};
    }
    const std::size_t pending = answer.snapshot->status().pending;
    const auto& files = answer.backlog.files;
    std::string missing;
    // Ten of thousands tell nobody whether his file is among them: the `index:` line counts them.
    if (!files.empty() && files.size() >= pending) {
        missing = "Changed on disk, not in this answer (" + std::to_string(pending) + "):\n";
        for (const std::string& path : files) {
            missing += "- " + path + "\n";
        }
    }
    frame.body = missing + (missing.empty() || frame.body.empty() ? "" : "\n") + frame.body;
    return answer.backlog.doing.empty() ? "the workspace is busy" : answer.backlog.doing;
}

/// The call as a `next:` line repeats it: what the client passed.
render::Call repeated(const ToolArgs& args) {
    render::Call out{args.tool(), {}};
    if (!args.call().present()) {
        return out;
    }
    rpc::MutDoc doc;
    yyjson_obj_iter at = yyjson_obj_iter_with(args.call().raw());
    while (yyjson_val* key = yyjson_obj_iter_next(&at)) {
        const std::string name(yyjson_get_str(key), yyjson_get_len(key));
        if (args.has(name)) {
            out.arguments.emplace_back(name, doc.write(doc.copy(args.call().field(name))));
        }
    }
    return out;
}

/// A handle means a symbol of the repository it was printed for: the same definition in
/// two checkouts has one handle, so a call without the repository would answer for, or
/// write to, the session's own.
void name_project(render::Call& call, std::string_view root) {
    if (std::ranges::find(call.arguments, "projectPath",
                          &std::pair<std::string, std::string>::first) == call.arguments.end()) {
        call.arguments.emplace_back("projectPath", render::quote(root));
    }
}

ToolSpec status_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "status",
        .description =
            "Explains an answer that looks stale or incomplete: the repository's state (cold, "
            "indexing or warm), epoch, files pending, files not read and why, symbols per "
            "language, problems; a line for each other one. Also version and memory.",
        .arguments = {project_path("Only this repository; default: every one served")},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& /*request*/) {
                session::Session& s = *ctx.workspaces;
                return ToolResult{
                    args.has("projectPath")
                        ? session::render_status(s.registry(), s.process(),
                                                 &s.workspace(args.text("projectPath")))
                        : session::render_status(s),
                    false};
            },
        .meta = {},
    };
}

} // namespace

ToolResult run_tool(const ToolContext& ctx, const ToolArgs& args, rpc::RequestContext& request,
                    const std::function<render::Frame(const ToolEnv&)>& answer) {
    // From before it looks at the disk until all is written: the next one plans on that.
    std::optional<session::IndexSlots::Slot> turn;
    return run_tool(
        ctx, args, request,
        [&](session::WorkspaceHost& host) {
            const auto demand = demand_of(args);
            auto left = ctx.deadline;
            if (demand.everywhere) {
                const Deadline all(*ctx.clock, ctx.deadline, request.stop());
                turn = host.writers().take(request.stop(),
                                           std::chrono::steady_clock::now() + ctx.deadline);
                if (!turn) {
                    throw IndexUnavailable("other calls are writing to the workspace " +
                                               core::path_text(host.root()) +
                                               ", and this one has written nothing",
                                           "retry the call shortly", loading_retry);
                }
                left = all.left();
            }
            return host.prepare(demand, request.stop(), left);
        },
        answer);
}

ToolResult run_tool(const ToolContext& ctx, const ToolArgs& args, rpc::RequestContext& request,
                    const std::function<session::Answerable(session::WorkspaceHost&)>& prepare,
                    const std::function<render::Frame(const ToolEnv&)>& answer) {
    try {
        session::WorkspaceHost& host = ctx.workspaces->workspace(args.text("projectPath"));
        // The deadline starts before the wait for an index: the whole answer fits in it.
        const Deadline deadline(*ctx.clock, ctx.deadline, request.stop());
        auto before = host.latest();
        const auto ready = prepare(host);
        const auto& snap = ready.snapshot;
        if (!snap) {
            throw IndexUnavailable("the workspace " + core::path_text(host.root()) +
                                       " is still loading",
                                   "retry the call shortly", loading_retry);
        }
        const ToolEnv env{snap,
                          host.root(),
                          deadline,
                          ctx.session.get(),
                          &host,
                          core::path_from_utf8(host.status().cache_dir),
                          std::move(before),
                          ready.timed_out || !snap->status().whole(),
                          repeated(args)};
        render::Frame frame = answer(env);
        const std::string cut = say_cut(frame, ready);
        render::qualify(frame, snap->status(), cut);
        frame.problem = host.status().problem;
        if (frame.freshness.empty()) {
            frame.freshness = render::freshness(snap->status());
        }
        if (args.has("projectPath")) {
            for (render::Call& call : frame.next) {
                name_project(call, args.text("projectPath"));
            }
        } else if (ctx.workspaces->own_root().by != cache::WorkspaceRoot::By::itself) {
            frame.root = core::path_text(host.root());
        }
        std::string text = render::render(frame);
        ctx.session->note_sent(frame.sources, text);
        ctx.session->note_epoch(host.root(), snap->status().epoch);
        return ToolResult{std::move(text), frame.status == "error"};
    } catch (const core::Cancelled&) {
        throw;
    } catch (const IndexUnavailable& e) {
        return ToolResult{error_text(e, e.retry_after()), true};
    } catch (const cache::CacheRejected& e) {
        // This answer met it; the workspace it came from is being rebuilt already.
        return ToolResult{error_text(e, loading_retry), true};
    } catch (const core::Error& e) {
        if (auto* log = ctx.workspaces->registry().options().host.log;
            log != nullptr && !core::how_to_report(e).empty()) {
            log->log(core::LogLevel::error, e.what(), {}, e.where());
        }
        return ToolResult{error_text(e), true};
    }
}

void federate(const ToolContext& ctx, const ToolArgs& args, rpc::RequestContext& request,
              const ToolEnv& own, render::Frame& frame,
              const std::function<render::Frame(const ToolEnv&)>& answer) {
    const session::Demand demand = demand_of(args);
    std::size_t asked = 0;
    bool late = false;
    const bool missed = frame.status == "not_found";
    std::string found_in;
    for (const auto& host : ctx.workspaces->registry().hosts()) {
        if (host.get() == own.host || !host->loaded()) {
            continue;
        }
        ++asked;
        // One deadline for all of them, however many are loaded.
        const auto left = own.deadline.left();
        const session::Answerable other =
            left.count() == 0 ? session::Answerable{}
                              : host->prepare_if_loaded(demand, request.stop(), left);
        const std::string root = core::path_text(host->root());
        frame.body += "\n## workspace " + root + "\n";
        late = late || !other.snapshot || other.timed_out || !other.snapshot->status().whole();
        if (!other.snapshot) {
            frame.body +=
                left.count() == 0 ? "(not asked: the deadline passed)\n" : "(still loading)\n";
            continue;
        }
        const auto status = host->status();
        const ToolEnv env{
            .snap = other.snapshot,
            .root = host->root(),
            .deadline = own.deadline,
            .host = host.get(),
            .cache_dir = core::path_from_utf8(status.cache_dir),
            .call = own.call.without("federated").with("projectPath", render::quote(root))};
        render::Frame part = answer(env);
        frame.body += "index: " + render::freshness(other.snapshot->status()) + "\n";
        if (!status.problem.empty()) {
            frame.body += "problem: " + core::one_line(status.problem) + "\n";
        }
        frame.body += part.body.empty() ? part.summary + "\n" : part.body;
        if (part.status == "not_found") {
            continue;
        }
        if (missed && found_in.empty()) {
            frame.next.clear(); // it is found: nothing here is worth another look
        }
        found_in += (found_in.empty() ? "" : ", ") + root;
        if (!part.next.empty()) {
            name_project(part.next.front(), root); // one each: many repositories may be loaded
            frame.next.push_back(std::move(part.next.front()));
        }
    }
    if (missed && !found_in.empty()) {
        frame.status = "ok";
        frame.summary += " here; found in " + found_in;
    }
    if (late) {
        frame.status = "partial";
        frame.retry_after_s = 1;
    }
    if (asked == 0) {
        frame.body += "\nfederated: no other workspace is loaded in this process\n";
    } else {
        frame.body += "\nA #handle above is of the workspace it stands under: pass that as "
                      "projectPath with it.\n";
    }
}

ToolRegistry code_tools(session::Session& workspaces, const core::Clock& clock,
                        CodeToolsOptions options) {
    ToolContext ctx;
    ctx.workspaces = &workspaces;
    ctx.session = std::make_shared<SessionState>(options.resumed);
    ctx.clock = &clock;
    ctx.deadline = options.deadline;

    ToolRegistry tools;
    for (const auto& make :
         {explore_tool, search_tool, symbol_tool, relations_tool, impact_tool, path_tool, map_tool,
          structural_search_tool, status_tool, settle_tool, edit_symbol_tool, rename_tool,
          changes_since_tool, trace_to_symbols_tool}) {
        ToolSpec spec = make(ctx);
        if (spec.name == "explore") {
            spec.arguments.push_back(project_path(
                "In every tool: the repository to answer from; default: the session's"));
        }
        if (std::ranges::find(spec.arguments, "projectPath", &Argument::name) ==
            spec.arguments.end()) {
            spec.arguments.push_back(project_path());
        }
        tools.add(std::move(spec));
    }
    return tools;
}

} // namespace ulsp::mcp
