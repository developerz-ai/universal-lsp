// The agent extensions over LSP — the same engine calls as the MCP tools, so
// an LSP-native agent (Claude Code's LSP tool, OpenCode, Helix) gets them
// without a second protocol:
//   ulsp/settle   integrate every pending disk change, then answer (spec §6.5)
//   ulsp/impact   what breaks if this changes: a symbol, the cursor, or a diff
//   ulsp/explore  the `explore` answer text (ADR 0012)
//   ulsp/status   folders, index state and open documents
#include "engine/core/path_encoding.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/symbol_diff.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/text_frame.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <span>

namespace ulsp::lsp::detail {
namespace {

using std::chrono::milliseconds;

std::uint32_t uint_param(const rpc::JsonValue& params, std::string_view key,
                         std::uint32_t fallback) {
    const rpc::JsonValue value = params.field(key);
    return value.present() ? value.as_uint32() : fallback;
}

/// Files of `after` that are new or whose content differs from `before`'s.
std::size_t changed_files(const indexer::SnapshotPtr& before, const indexer::IndexSnapshot& after) {
    if (!before) {
        return after.files().size();
    }
    const auto changed = indexer::changed_files(*before, after);
    return static_cast<std::size_t>(std::ranges::count_if(
        changed, [](const indexer::FileChange& file) { return file.after.has_value(); }));
}

rpc::MutVal settle(Service& service, rpc::RequestContext& context) {
    const milliseconds timeout{uint_param(context.params(), "timeoutMs", 8000)};
    rpc::MutDoc& out = context.out();
    rpc::MutVal folders = out.array();
    const mcp::Deadline deadline(*service.options().clock, timeout, context.stop()); // of all
    bool settled = true;
    for (const FolderPtr& folder : service.folders().all()) {
        context.throw_if_cancelled();
        rpc::MutVal entry = out.object();
        out.set(entry, "uri", out.string(folder->uri));
        try {
            if (folder->host == nullptr) {
                throw core::ConfigError("ulsp/settle", folder->problem, "fix that and ask again");
            }
            const indexer::SnapshotPtr before = folder->peek();
            const session::Answerable answer =
                folder->host->settle(context.stop(), deadline.left());
            const bool finished = !answer.timed_out && answer.snapshot != nullptr;
            settled = settled && finished;
            out.set(entry, "finished", out.boolean(finished));
            if (answer.snapshot) {
                out.set(entry, "changed",
                        out.integer(
                            static_cast<std::int64_t>(changed_files(before, *answer.snapshot))));
                out.set(entry, "epoch",
                        out.integer(static_cast<std::int64_t>(answer.snapshot->status().epoch)));
            }
            if (!finished) {
                out.set(entry, "waitingFor", out.string(answer.backlog.doing));
                if (answer.snapshot && answer.snapshot->status().reconciled) {
                    out.set(
                        entry, "pending",
                        out.integer(static_cast<std::int64_t>(answer.snapshot->status().pending)));
                }
            }
        } catch (const core::Cancelled&) {
            throw;
        } catch (const core::Error& e) {
            settled = false;
            out.set(entry, "finished", out.boolean(false));
            out.set(entry, "problem", out.string(e.what()));
        }
        out.push(folders, entry);
    }
    rpc::MutVal result = out.object();
    out.set(result, "settled", out.boolean(settled));
    out.set(result, "folders", folders);
    return result;
}

/// The folder a request without a document names: `folder` (a URI), else the first
/// (Service::asked_of has the same).
FolderPtr pick_folder(Service& service, const rpc::JsonValue& params) {
    const std::vector<FolderPtr> all = service.folders().all();
    const rpc::JsonValue named = params.field("folder");
    if (named.present()) {
        for (const FolderPtr& f : all) {
            if (f->uri == named.as_string()) {
                return f;
            }
        }
        throw core::ProtocolError(
            "ulsp/*", "folder " + std::string(named.as_string()) + " is not a workspace folder",
            "pass one of the workspaceFolders URIs");
    }
    return all.empty() ? nullptr : all.front();
}

indexer::SnapshotPtr ready(const FolderPtr& folder, const std::stop_token& stop) {
    indexer::SnapshotPtr snap = folder ? folder->snapshot(stop) : nullptr;
    if (!snap) {
        throw rpc::RpcError(rpc::ErrorCode::content_modified, "ulsp/*",
                            "the workspace index is not ready" +
                                (folder && !folder->problem.empty() ? ": " + folder->problem : ""),
                            "call ulsp/settle, or retry shortly");
    }
    return snap;
}

rpc::MutVal impact(Service& service, rpc::RequestContext& context) {
    const rpc::JsonValue& params = context.params();
    const mcp::Deadline deadline(*service.options().clock, mcp::default_deadline, context.stop());
    std::vector<std::uint32_t> seeds;
    indexer::DiffSeeds changed;
    FolderPtr folder;
    indexer::SnapshotPtr snap;
    if (params.field("textDocument").present()) {
        const ViewPtr view =
            service.documents().view(params.require("textDocument").require("uri").as_string());
        const auto cursor = cursor_at(*view, view->facts(context.stop()),
                                      request_offset(context, *view, service.encoding()));
        if (cursor) {
            for (const Symbol& s : resolve(service, view, *cursor, context.stop())) {
                if (s.snap && s.row != kNoRow && (seeds.empty() || s.certain)) {
                    folder = s.folder;
                    snap = s.snap;
                    seeds.push_back(s.snap->row_node(s.row));
                }
            }
        }
        if (!snap) {
            folder = context_of(service, *view, context.stop()).folder;
            snap = ready(folder, context.stop());
        }
    } else {
        folder = pick_folder(service, params);
        snap = ready(folder, context.stop());
        if (params.field("symbol").present()) {
            for (const Row row :
                 indexer::resolve_symbol(*snap, params.require("symbol").as_string())) {
                seeds.push_back(snap->row_node(row));
            }
        } else {
            changed = indexer::seeds_for_diff(
                *snap, folder->root, params.require("diff").as_string(),
                {.threads = 1, .expired = [&] { return deadline.passed(); }});
            seeds = std::move(changed.nodes);
        }
    }
    seeds = indexer::with_every_place(*snap, std::move(seeds));
    const rpc::JsonValue allow = params.field("allowHeuristic");
    const indexer::Impact result =
        indexer::impact(*snap, seeds, uint_param(params, "depth", 3),
                        allow.present() && allow.as_bool(), nullptr, changed.gone.definitions);
    const indexer::TestEvidence tests =
        indexer::test_evidence(*snap, result,
                               {.root = folder->root,
                                .expired = [&deadline] { return deadline.passed(); },
                                .stop = context.stop(),
                                .indexed_words = true,
                                .imports_told = true});
    // It cuts the list, never what is counted.
    const std::size_t listed =
        std::min<std::size_t>(uint_param(params, "limit", 200), result.items.size());
    rpc::MutDoc& out = context.out();
    rpc::MutVal items = out.array();
    for (const indexer::ImpactItem& item : std::span(result.items).first(listed)) {
        const indexer::NodeView v = indexer::view(*snap, item.node);
        rpc::MutVal entry = out.object();
        out.set(entry, "name", out.string(v.name.empty() ? v.path : v.name));
        out.set(entry, "kind", out.string(v.kind));
        out.set(entry, "uri", out.string(service.uri_for(*folder, v.path)));
        out.set(entry, "line", out.integer(v.line == 0 ? 0 : v.line - 1));
        out.set(entry, "depth", out.integer(item.depth));
        out.set(entry, "via", out.string(analysis::graph::to_string(item.via)));
        out.set(entry, "heuristic", out.boolean(item.heuristic));
        out.push(items, entry);
    }
    const auto strings = [&out](const std::vector<std::string>& list) {
        rpc::MutVal array = out.array();
        for (const std::string& s : list) {
            out.push(array, out.string(s));
        }
        return array;
    };
    rpc::MutVal possible = out.array();
    for (const indexer::PossibleTest& test : tests.possible) {
        rpc::MutVal entry = out.object();
        out.set(entry, "path", out.string(test.path(*snap)));
        rpc::MutVal lines = out.array();
        for (const std::uint32_t line : test.lines) { // 0-based, as `items` has them
            out.push(lines, out.integer(line));
        }
        out.set(entry, "lines", lines);
        out.set(entry, "why", out.string(indexer::to_string(test.clue)));
        out.push(possible, entry);
    }
    rpc::MutVal gone = out.array();
    for (const indexer::GoneDefinition& each : changed.gone.definitions) {
        rpc::MutVal entry = out.object();
        out.set(entry, "name", out.string(each.name));
        out.set(entry, "kind", out.string(each.kind));
        out.set(entry, "uri", out.string(service.uri_for(*folder, each.path)));
        out.set(entry, "line", out.integer(each.line == 0 ? 0 : each.line - 1));
        out.set(entry, "certain", out.boolean(each.certain));
        rpc::MutVal uses = out.array();
        for (const indexer::GoneUse& use : each.uses) {
            rpc::MutVal place = out.object();
            out.set(place, "uri",
                    out.string(service.uri_for(*folder, snap->files()[use.file]->path)));
            out.set(place, "line", out.integer(use.line));
            out.push(uses, place);
        }
        out.set(entry, "uses", uses);
        out.push(gone, entry);
    }
    rpc::MutVal answer = out.object();
    out.set(answer, "seeds", out.integer(static_cast<std::int64_t>(result.seeds.size())));
    out.set(answer, "items", items);
    out.set(answer, "files", strings(result.files));
    out.set(answer, "tests", strings(indexer::tests_told(result, tests)));
    out.set(answer, "testsKnown", out.string(indexer::to_string(tests.known())));
    out.set(answer, "possibleTests", possible);
    out.set(answer, "testFilesUnread", out.integer(static_cast<std::int64_t>(tests.unread)));
    out.set(answer, "testFilesOverLimit", strings(tests.over_limit));
    out.set(answer, "testWalkCut", out.boolean(tests.cut || tests.bounded));
    out.set(answer, "testNamesNotChecked",
            out.integer(static_cast<std::int64_t>(tests.names_left)));
    out.set(answer, "notIndexed", strings(changed.unknown)); // files of the diff, not answered for
    // Those that do not have its lines: every definition of them is among the seeds.
    out.set(answer, "takenWhole", strings(changed.taken_whole));
    out.set(answer, "cut", strings(changed.cut)); // what came after is not answered for
    out.set(answer, "gone", gone);                // no symbol of the index, so none of `seeds`
    out.set(answer, "goneUnread", out.integer(static_cast<std::int64_t>(changed.gone.unread)));
    out.set(answer, "goneCut", out.boolean(changed.gone.cut)); // more may write a name of `gone`
    out.set(answer, "total", out.integer(static_cast<std::int64_t>(result.items.size())));
    out.set(answer, "truncated", out.boolean(listed < result.items.size()));
    out.set(answer, "deeper", out.boolean(result.deeper));
    out.set(answer, "uncertain", out.integer(static_cast<std::int64_t>(result.uncertain)));
    return answer;
}

rpc::MutVal explore(Service& service, rpc::RequestContext& context) {
    const rpc::JsonValue& params = context.params();
    const FolderPtr folder = pick_folder(service, params);
    const mcp::ToolEnv env{
        ready(folder, context.stop()),
        folder->root,
        mcp::Deadline(*service.options().clock, mcp::default_deadline, context.stop()),
        nullptr,
        folder->host,
        {}};
    mcp::ExploreParams p;
    p.query = std::string(params.require("query").as_string());
    if (params.field("maxFiles").present()) {
        p.max_files = params.require("maxFiles").as_uint32();
    }
    if (params.field("budgetChars").present()) {
        p.budget_chars = params.require("budgetChars").as_uint32();
    }
    render::Frame frame = mcp::explore(env, p);
    render::qualify(frame, env.snap->status());
    frame.problem = folder->host->status().problem;
    frame.freshness = render::freshness(env.snap->status());
    rpc::MutDoc& out = context.out();
    rpc::MutVal result = out.object();
    out.set(result, "status", out.string(frame.status));
    out.set(result, "text", out.string(render::render(frame)));
    return result;
}

rpc::MutVal status(Service& service, rpc::RequestContext& context) {
    rpc::MutDoc& out = context.out();
    rpc::MutVal folders = out.array();
    for (const FolderPtr& folder : service.folders().all()) {
        rpc::MutVal entry = out.object();
        out.set(entry, "uri", out.string(folder->uri));
        out.set(entry, "root", out.string(core::path_to_utf8(folder->root)));
        const indexer::SnapshotPtr snap = folder->peek();
        const std::string problem = folder->trouble();
        const bool complete = snap && snap->status().whole();
        const bool evicted =
            folder->host != nullptr && folder->host->state() == session::HostState::evicted;
        out.set(entry, "state",
                out.string(complete           ? "ready"
                           : !problem.empty() ? "unavailable"
                           : evicted          ? "evicted" // the next request reloads it
                                              : "loading"));
        if (!problem.empty()) {
            out.set(entry, "problem", out.string(problem));
        }
        if (snap) {
            out.set(entry, "epoch", out.integer(static_cast<std::int64_t>(snap->status().epoch)));
            out.set(entry, "files", out.integer(static_cast<std::int64_t>(snap->files().size())));
            out.set(entry, "symbols", out.integer(static_cast<std::int64_t>(snap->symbol_count())));
            out.set(entry, "pending",
                    out.integer(static_cast<std::int64_t>(snap->status().pending)));
        }
        out.push(folders, entry);
    }
    rpc::MutVal documents = out.array();
    for (const ViewPtr& view : service.documents().all()) {
        rpc::MutVal entry = out.object();
        out.set(entry, "uri", out.string(view->uri()));
        out.set(entry, "version", out.integer(view->version()));
        const auto tier = service.tier(view->language());
        out.set(entry, "language",
                out.string(view->language() != nullptr ? view->language()->id() : "plaintext"));
        out.set(entry, "tier", out.string(tier ? to_string(*tier) : "none"));
        out.push(documents, entry);
    }
    rpc::MutVal result = out.object();
    out.set(result, "positionEncoding", out.string(text::wire_name(service.encoding())));
    // The process and every workspace it serves, editors' and agents' alike.
    const session::Session& workspaces = *service.options().workspaces;
    out.set(result, "text",
            out.string(session::render_status(workspaces.registry(), workspaces.process())));
    out.set(result, "folders", folders);
    out.set(result, "documents", documents);
    return result;
}

} // namespace

void advertise_extensions(rpc::MutDoc& out, rpc::MutVal capabilities) {
    rpc::MutVal methods = out.array();
    for (const char* method : {"ulsp/settle", "ulsp/impact", "ulsp/explore", "ulsp/status"}) {
        out.push(methods, out.string(method));
    }
    // build_capabilities made `experimental.ulsp`; the methods join it.
    yyjson_mut_val* experimental = yyjson_mut_obj_get(capabilities, "experimental");
    yyjson_mut_val* ulsp =
        experimental != nullptr ? yyjson_mut_obj_get(experimental, "ulsp") : nullptr;
    if (ulsp == nullptr) {
        throw core::InvariantError("lsp::advertise_extensions", "no experimental.ulsp capability",
                                   "build_capabilities creates it before backends advertise");
    }
    out.set(ulsp, "methods", methods);
}

void register_extensions(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_workspace_request(dispatcher, "ulsp/settle", [&service](rpc::RequestContext& c) {
        return settle(service, c);
    });
    service.add_workspace_request(dispatcher, "ulsp/impact", [&service](rpc::RequestContext& c) {
        return impact(service, c);
    });
    service.add_workspace_request(dispatcher, "ulsp/explore", [&service](rpc::RequestContext& c) {
        return explore(service, c);
    });
    service.add_workspace_request(dispatcher, "ulsp/status", [&service](rpc::RequestContext& c) {
        return status(service, c);
    });
}

} // namespace ulsp::lsp::detail
