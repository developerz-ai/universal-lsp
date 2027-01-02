// `edit_symbol` (write): a symbol-addressed edit (Serena's idea, with no
// language server behind it). The handle locates the definition in the
// index; the file must still hold the indexed bytes; the result must parse
// with no more errors than before. Preview unless `apply` is true.
//
// An edit after which the name is gone (a delete, a body or signature that
// declares another) leaves every use of it naming nothing: apply refuses while
// some are left that `keep` does not list, as `rename` does.
#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/fixed_names.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/symbol_parts.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/uses.hpp"
#include "engine/session/workspace_host.hpp"
#include "index/trusted_sites.hpp"
#include "mcp/tools/carried_files.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/refuse_unseen.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp/tools/stopped_move.hpp"
#include "mcp/tools/symbol_edit.hpp"
#include "mcp/tools/unreadable.hpp"
#include "mcp/tools/write_plan.hpp"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <set>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_text = 1'000'000;
constexpr std::string_view may_use_it = "use it";

struct EditParams {
    std::string spec;
    std::string op;
    std::string text;
    bool apply = false;
    detail::Keep keep;
};

/// How many definitions of `facts` have the qualified name `name`.
std::size_t declared(const analysis::extract::FileFacts& facts, std::string_view name) {
    return static_cast<std::size_t>(std::ranges::count_if(
        facts.defs.qualified_name, [&](const auto& ref) { return facts.str(ref) == name; }));
}

/// What else defines the symbol of `row` (index/symbol_parts.hpp), for an edit that takes
/// this definition away: it is not gone with it.
std::string other_definitions(const ToolEnv& env, indexer::Row row) {
    constexpr std::size_t listed = 10;
    const auto parts = indexer::other_parts(*env.snap, row, detail::name_scan(env, listed));
    if (parts.empty()) {
        return {};
    }
    std::string out =
        "defined elsewhere too, which stays (" + std::to_string(parts.size()) + "):\n";
    for (std::size_t i = 0; i < std::min(parts.size(), listed); ++i) {
        out += "- " + detail::node_line(*env.snap, env.snap->row_node(parts[i].row)) +
               (parts[i].proven ? "\n" : "  (may be another symbol of that name)\n");
    }
    if (parts.size() > listed) {
        out += "- +" + std::to_string(parts.size() - listed) + " more\n";
    }
    return out;
}

struct LeftBehind {
    std::size_t count = 0;
    std::string lines; // `- path:line  code` each
    bool all = true;   // every use there is was looked at, but for `shut`
    /// For a reader, and they stop nothing: the strings that spell the name (NameUses::quoted), and
    /// what is presumed to be another's.
    std::string strings;
    /// Which files nobody judged, a bundle or one over the size limit: they stop nothing.
    std::string not_read;
    /// What cannot be read and `keep` does not list, which stops it as a use does.
    std::vector<indexer::UnreadFile> shut;
};

/// What still uses `row` once its file loses the bytes of `cut`, but for what
/// `keep` lists. `gone`: nothing takes its place, which who imports it by another name
/// would get instead (`export default` of a new name).
LeftBehind left_behind(const ToolEnv& env, indexer::Row row, const std::vector<edit::TextEdit>& cut,
                       bool gone, const detail::Keep& keep) {
    constexpr std::size_t scan_limit = 5000;
    constexpr std::size_t listed = 40;
    const auto& snap = *env.snap;
    const auto node = snap.row_node(row);
    detail::SourceCache sources(snap, env.root);
    LeftBehind out;
    std::set<std::pair<std::uint32_t, std::uint32_t>> seen;
    const auto goes = [&](std::uint32_t file, std::uint32_t at) {
        return file == snap.row_file(row) && std::ranges::any_of(cut, [&](const edit::TextEdit& e) {
                   return at >= e.begin && at < e.end;
               });
    };
    const auto add = [&](std::uint32_t file, std::uint32_t at, std::uint32_t line,
                         std::string_view what) {
        const auto& path = snap.files()[file]->path;
        const bool kept = keep.covers(path, line); // asked of what goes too: it is a use
        if (goes(file, at) || !seen.insert({file, line}).second || kept) {
            return;
        }
        if (out.count++ < listed) {
            const auto& src = sources.get(file);
            auto code = src.state() == render::SourceFile::State::fresh ? src.line(line)
                                                                        : std::string_view{};
            code.remove_prefix(std::min(code.find_first_not_of(" \t"), code.size()));
            out.lines += "- " + path + ":" + std::to_string(line) + "  " +
                         core::one_line(std::string(core::utf8::head(code, 160))) +
                         std::string(what) + "\n";
        }
    };
    for (const auto twin : snap.graph().entity(node)) {
        if (twin != node) {
            const auto v = indexer::view(snap, twin);
            const auto other = snap.graph().ref(twin);
            add(other.file, snap.symbols().start_byte[other.row], v.line, "  (declares it too)");
        }
    }
    const auto definition = [&](std::uint32_t other, std::string_view what) {
        const auto& ref = snap.graph().ref(other);
        add(ref.file, snap.symbols().start_byte[ref.row], indexer::view(snap, other).line, what);
    };
    for (const auto& e : snap.graph().entity_out(node, analysis::graph::EdgeKind::overrides)) {
        definition(e.node,
                   indexer::certain(e) ? "  (it overrides this)" : "  (it may override this)");
    }
    for (const auto& e : indexer::overriders_of(snap, node)) {
        definition(e.node, indexer::certain(e) ? "  (overrides it)" : "  (may override it)");
    }
    for (const auto& s :
         indexer::settled_sites(snap, node, detail::name_scan_to_the_end(env, scan_limit))) {
        add(s.file, s.begin, s.line + 1, s.certain ? "" : "  (uncertain)");
    }
    for (const auto& s : indexer::short_sites(snap, node)) {
        add(s.file, s.begin, s.line + 1, s.certain ? "" : "  (uncertain)");
    }
    for (const auto& s : indexer::trusted_sites(snap, node)) {
        add(s.file, s.begin, s.line + 1, "  (uncertain)");
    }
    for (const auto& s : indexer::accessor_sites(snap, node)) {
        add(s.file, s.begin, s.line + 1, "  (an accessor of it, in another language)");
    }
    auto scan = detail::name_scan_to_write(env, scan_limit);
    scan.again = true; // what is presumed to be another's, too
    auto uses = indexer::unexplained_uses(snap, node, scan);
    for (const auto& use : uses.along) {
        add(use.file, use.begin, use.line + 1, "  (has its name)");
    }
    for (const auto& use : uses.taken) {
        add(use.file, use.begin, use.line + 1, "  (imports it)");
    }
    for (const auto& use : uses.unexplained) {
        add(use.file, use.begin, use.line + 1, "  (unexplained)");
    }
    for (const auto& use : uses.elsewhere) {
        add(use.file, use.begin, use.line + 1, "  (by its name in another language, unexplained)");
    }
    if (gone) {
        for (const auto& use : uses.aliases) {
            add(use.file, use.begin, use.line + 1, "  (imports it under another name)");
        }
    }
    for (auto* told : {&uses.quoted, &uses.presumed}) {
        std::erase_if(*told, [&](const indexer::NameUse& use) {
            const bool kept = keep.covers(snap.files()[use.file]->path, use.line + 1);
            return kept || goes(use.file, use.begin);
        });
    }
    if (!uses.quoted.empty()) {
        constexpr std::size_t strings = 5;
        out.strings = "strings that spell the name, which may look it up (" +
                      std::to_string(uses.quoted.size()) + "):\n" +
                      render::use_lines(snap, uses.quoted, strings);
    }
    out.strings += detail::presumed_lines(snap, uses.presumed, {}, {});
    if (out.count > listed) {
        out.lines += "- +" + std::to_string(out.count - listed) + " more\n";
    }
    if (const auto pending = snap.status().pending; pending != 0) {
        out.all = false;
        out.count += 1;
        out.lines +=
            "- " + core::counted(pending, "file") + " not indexed yet: there may be more\n";
    }
    out.shut = detail::not_kept(uses.unreadable, keep);
    out.not_read = detail::path_lines(uses.passed_over, "not read, and may use it");
    if (!uses.complete || uses.more) {
        out.all = false;
        out.count += 1;
        out.lines += std::string("- the search for other uses stopped early") +
                     (env.deadline.passed() ? " (asked again, it goes on from there)" : "") +
                     ": there may be more\n";
    }
    return out;
}

/// The refusal of an edit that is not certain to change this definition alone, with the ones
/// it would take along.
render::Frame not_alone(const std::string& target, const std::string& path,
                        const edit::Definitions& before, const std::string& why) {
    render::Frame f;
    f.status = "refused";
    f.summary = target + ": it cannot be taken out alone; nothing was written";
    f.body = "cause: " + why + "\n";
    if (const auto others = edit::beside(before, before.extents.row); !others.empty()) {
        f.body += "other definitions there (" + std::to_string(others.size()) + "):\n";
        for (const auto other : others) {
            f.body += detail::definition_line(before, path, other) + "\n";
        }
    }
    f.body += "fix: edit the file by hand\n";
    return f;
}

/// The refusal of a text that says by its indentation that it belongs somewhere else.
render::Frame not_there(const std::string& target, const std::string& why) {
    render::Frame f;
    f.status = "refused";
    f.summary = target + ": the text would not stand where it is asked for; nothing was written";
    f.body = "cause: " + why +
             "\nfix: indent all of the text as the definition is, or none of it, and put what "
             "belongs elsewhere there with a call of its own\n";
    return f;
}

render::Frame edit_symbol(const ToolEnv& env, const EditParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    // Another file that a call which was killed has out of its place is nothing to an edit of this
    // one. So it is looked for where this one may be it, or where its uses count.
    const auto given_back = [&] {
        return p.apply ? detail::end_stopped_writes(env, "edit_symbol", p.spec) : std::nullopt;
    };
    const auto row = detail::one_to_write(env, p.spec, f, p.op == "delete");
    if (!row) {
        auto ended = f.status == "not_found" ? given_back() : std::nullopt;
        return ended ? *std::move(ended) : f;
    }
    const auto file = snap.row_file(*row);
    const auto before = detail::fresh_text(env, file, f);
    if (!before) {
        const auto path = env.root / core::path_from_utf8(snap.files()[file]->path);
        const bool gone = detail::kind_on_disk(path) == std::filesystem::file_type::not_found;
        auto ended = gone ? given_back() : std::nullopt;
        return ended ? *std::move(ended) : f;
    }
    const auto def = snap.row_def(*row);
    const auto& language = detail::language_of(snap, file);
    const auto stop = env.deadline.stop();
    const auto was = edit::read_definitions(snap.languages(), language, *before, def, stop);
    if (def >= was.facts.defs.size() ||
        was.facts.str(was.facts.defs.qualified_name[def]) != snap.symbols().qualified_name(*row)) {
        throw core::InvariantError("mcp::edit_symbol",
                                   "definition " + std::to_string(def) + " of " + p.spec +
                                       " is another one when its unchanged file is read again",
                                   "report it: the same text must give the same definitions");
    }
    if (p.op == "replace_signature" && was.facts.defs.signature[def].empty()) {
        f.status = "refused";
        f.summary = "no signature is recorded for " + p.spec;
        f.body = "fix: read it, then op replace_body with the whole definition\n";
        f.next.push_back(
            {"symbol", {{"handle", render::quote(indexer::symbol_handle(snap, *row))}}});
        return f;
    }
    const auto v = indexer::view(snap, snap.row_node(*row));
    detail::WriteRequest request;
    request.tool = "edit_symbol";
    request.target = p.op + " " + v.name + " " + indexer::symbol_handle(snap, *row) + " (" +
                     v.path + ":" + std::to_string(v.line) + ")";
    request.apply = p.apply;
    request.ask_first = detail::taken_for(env, p.spec, *row);
    const auto plan =
        detail::plan_symbol_edit(snap.languages(), language, was, {p.op, p.text}, stop);
    if (!plan.refused.empty()) {
        detail::audit(env, request, "refused_not_alone file=" + v.path);
        return not_alone(request.target, v.path, was, plan.refused);
    }
    if (!plan.astray.empty()) {
        detail::audit(env, request, "refused_astray file=" + v.path);
        return not_there(request.target, plan.astray);
    }
    request.files.push_back({file, *before, plan.edits, plan.aim});
    const auto name = snap.symbols().qualified_name(*row);
    const auto had = declared(was.facts, name);
    const auto text = edit::apply_edits(*before, plan.edits);
    const auto has = plan.aim.beside
                         ? had
                         : declared(edit::read_definitions(snap.languages(), language, text,
                                                           analysis::extract::kNone, stop)
                                        .facts,
                                    name);
    const bool removes = has == 0;
    if (p.op == "delete" || removes) { // a text of another name leaves nothing of this one either
        const auto node = snap.row_node(*row);
        if (auto refused = detail::refuse_unseen(env, request, {&node, 1}, std::nullopt)) {
            return std::move(*refused);
        }
    }
    if (removes) {
        if (auto ended = given_back()) {
            return *std::move(ended);
        }
    }
    const LeftBehind left =
        removes ? left_behind(env, *row, plan.edits, p.op == "delete", p.keep) : LeftBehind{};
    request.again = env.call.with("handle", render::quote(indexer::symbol_handle(snap, *row)));
    if (removes && left.all) {
        if (auto refused = detail::refuse_idle(env, request, p.keep)) {
            return std::move(*refused);
        }
    }
    const std::string left_text =
        left.count == 0
            ? std::string()
            : "uses that would name nothing (" + std::to_string(left.count) + "):\n" + left.lines +
                  "fix: change those first (settle, then ask again), or list the ones "
                  "that may stay in keep (\"path:line\", or a file or directory)\n";
    const auto fixed = removes ? indexer::fixed_name(snap, *row) : std::nullopt;
    const std::string runs =
        fixed ? v.name + " " + fixed->why + ": that no use is listed does not say it is unused\n"
              : std::string();
    request.notes = plan.notes + runs + left_text +
                    detail::unreadable_lines(left.shut, may_use_it) + left.strings + left.not_read +
                    (has < had ? other_definitions(env, *row) : std::string());
    // What stops the edit itself, a parse error or a drifted file, is said first.
    const std::string why = left.count == 0 ? detail::unreadable_reason(left.shut, may_use_it)
                                            : std::to_string(left.count) +
                                                  (left.count == 1 ? " use of " : " uses of ") +
                                                  v.name + " would be left behind";
    if (why.empty() || !p.apply) {
        f = detail::commit(env, request);
        if (!why.empty() && f.status == "preview") {
            f.summary += "; " + why + ", so apply is refused";
            f.next.clear();
        }
        return f;
    }
    if (detail::refuses(env, request, request.files.front(), text, f)) {
        return f;
    }
    f.status = "refused";
    f.summary = request.target + ": " + why + "; nothing was written";
    f.body = request.notes;
    f.next.push_back({"relations",
                      {{"handle", render::quote(indexer::symbol_handle(snap, *row))},
                       {"direction", "\"references\""}}});
    if (env.host != nullptr) {
        env.host->audit(
            "tool=edit_symbol target=" + request.target +
            " apply=true result=refused left=" + std::to_string(left.count + left.shut.size()));
    }
    return f;
}

} // namespace

ToolSpec edit_symbol_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "edit_symbol",
        .description =
            "Edits one symbol. Returns the diff; writes only with apply:true, by a shortened name "
            "only once it was shown. Refuses an edit that adds a parse error, and one that takes a "
            "name away while uses of it are left (listed; `keep` allows them).",
        .arguments = {detail::handle_argument(),
                      arg::required(arg::choice("op",
                                                {"replace_body", "replace_signature",
                                                 "insert_before", "insert_after", "delete"},
                                                "", "replace_body replaces the whole definition")),
                      arg::text("text", "The new code; required but for delete", max_text),
                      detail::keep_argument(), detail::apply_argument()},
        .read_only = false,
        .destructive = true,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    EditParams p;
                    p.spec = args.text("handle");
                    p.op = args.text("op");
                    p.text = args.text("text");
                    if (p.op != "delete" && !args.has("text")) {
                        args.fail("'text' is required for " + p.op, "pass the new text");
                    }
                    p.keep = detail::Keep(env.root, args.list("keep"));
                    p.apply = args.flag("apply");
                    return edit_symbol(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
