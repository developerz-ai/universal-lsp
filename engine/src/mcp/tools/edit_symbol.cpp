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
#include "engine/core/utf8.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/symbol_parts.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/write_plan.hpp"

#include <algorithm>
#include <set>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_text = 1'000'000;

struct EditParams {
    std::string spec;
    std::string op;
    std::string text;
    bool apply = false;
    detail::Keep keep{{}};
};

/// How many definitions of `after` have the qualified name of row `row` of the snapshot;
/// nothing when its language cannot be read.
std::optional<std::size_t> declared(const indexer::IndexSnapshot& snap, indexer::Row row,
                                    const std::string& after, const std::stop_token& stop) {
    const auto& t = snap.symbols();
    const auto* language = snap.languages().find(t.language(row));
    if (language == nullptr) {
        return std::nullopt;
    }
    const auto facts =
        analysis::extract::extract_file_facts(*language, after,
                                              {.registry = &snap.languages(),
                                               .stop = stop,
                                               .scratch = std::pmr::get_default_resource(),
                                               .skip = {}});
    if (!facts) {
        throw core::Cancelled("edit_symbol", "stopped while reading the edited file",
                              "none: the request was cancelled");
    }
    return static_cast<std::size_t>(
        std::ranges::count_if(facts.value().defs.qualified_name, [&](const auto& name) {
            return facts.value().str(name) == t.qualified_name(row);
        }));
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
};

/// What still uses `row` once its file loses bytes [begin, end), but for what
/// `keep` lists. `gone`: nothing takes its place, which who imports it by another name
/// would get instead (`export default` of a new name).
LeftBehind left_behind(const ToolEnv& env, indexer::Row row, std::uint32_t begin, std::uint32_t end,
                       bool gone, const detail::Keep& keep) {
    constexpr std::size_t scan_limit = 5000;
    constexpr std::size_t listed = 40;
    const auto& snap = *env.snap;
    const auto node = snap.row_node(row);
    detail::SourceCache sources(snap, env.root);
    LeftBehind out;
    std::set<std::pair<std::uint32_t, std::uint32_t>> seen;
    const auto add = [&](std::uint32_t file, std::uint32_t at, std::uint32_t line,
                         std::string_view what) {
        const auto& path = snap.files()[file]->path;
        if ((file == snap.row_file(row) && at >= begin && at < end) ||
            !seen.insert({file, line}).second || keep.covers(path, line)) {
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
    for (const auto& s : indexer::settled_sites(snap, node, detail::name_scan(env, scan_limit))) {
        add(s.file, s.begin, s.line + 1, s.certain ? "" : "  (uncertain)");
    }
    for (const auto& s : indexer::accessor_sites(snap, node)) {
        add(s.file, s.begin, s.line + 1, "  (an accessor of it, in another language)");
    }
    const auto uses =
        indexer::unexplained_uses(snap, node, detail::name_scan_to_write(env, scan_limit));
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
    if (out.count > listed) {
        out.lines += "- +" + std::to_string(out.count - listed) + " more\n";
    }
    if (const auto pending = snap.status().pending; pending != 0) {
        out.count += 1;
        out.lines +=
            "- " + core::counted(pending, "file") + " not indexed yet: there may be more\n";
    }
    if (!uses.complete || uses.more) {
        out.count += 1;
        out.lines += std::string("- the search for other uses stopped early") +
                     (env.deadline.passed() ? " (asked again, it goes on from there)" : "") +
                     ": there may be more\n";
    }
    return out;
}

std::string with_newline(std::string text) {
    if (!text.empty() && !text.ends_with('\n')) {
        text += '\n';
    }
    return text;
}

render::Frame edit_symbol(const ToolEnv& env, const EditParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    const auto row = detail::one_to_write(env, p.spec, f);
    if (!row) {
        return f;
    }
    const auto file = snap.row_file(*row);
    const auto before = detail::fresh_text(env, file, f);
    if (!before) {
        return f;
    }
    const auto& facts = snap.files()[file]->extracted->facts();
    const auto def = snap.row_def(*row);
    const auto range = facts.defs.range[def];
    const auto src = render::SourceFile::from_text(*before);
    const auto line_begin = src.line_start(range.start_line + 1);
    const auto next_line = src.line_start(range.end_line + 2);
    edit::TextEdit e;
    if (p.op == "replace_body") {
        e = {range.bytes.begin, range.bytes.end, p.text};
    } else if (p.op == "replace_signature") {
        const auto sig = facts.defs.signature[def];
        if (sig.empty()) {
            f.status = "refused";
            f.summary = "no signature is recorded for " + p.spec;
            f.body = "fix: read it, then op replace_body with the whole definition\n";
            f.next.push_back(
                {"symbol", {{"handle", render::quote(indexer::symbol_handle(snap, *row))}}});
            return f;
        }
        e = {sig.begin, sig.end, p.text};
    } else if (p.op == "insert_before") {
        e = {line_begin, line_begin, with_newline(p.text)};
    } else if (p.op == "insert_after") {
        const bool eof_without_newline = next_line == before->size() && !before->ends_with('\n');
        e = {next_line, next_line, (eof_without_newline ? "\n" : "") + with_newline(p.text)};
    } else { // delete: the definition's whole lines
        e = {line_begin, next_line, ""};
    }
    const auto v = indexer::view(snap, snap.row_node(*row));
    detail::WriteRequest request;
    request.tool = "edit_symbol";
    request.target = p.op + " " + v.name + " " + indexer::symbol_handle(snap, *row) + " (" +
                     v.path + ":" + std::to_string(v.line) + ")";
    request.files.push_back({file, *before, {e}});
    const auto& t = snap.symbols();
    const auto had = static_cast<std::size_t>(
        std::ranges::count_if(snap.rows_of_file(file), [&](indexer::Row r) {
            return t.qualified_name(r) == t.qualified_name(*row);
        }));
    const std::size_t has =
        p.op == "insert_before" || p.op == "insert_after"
            ? had
            : declared(snap, *row, edit::apply_edits(*before, {e}), env.deadline.stop())
                  .value_or(had);
    const bool removes = has == 0;
    const LeftBehind left = removes ? left_behind(env, *row, range.bytes.begin, range.bytes.end,
                                                  p.op == "delete", p.keep)
                                    : LeftBehind{};
    const std::string left_text =
        left.count == 0
            ? std::string()
            : "uses that would name nothing (" + std::to_string(left.count) + "):\n" + left.lines +
                  "fix: change those first (settle, then ask again), or list the ones "
                  "that may stay in keep (\"path:line\", or a file or directory)\n";
    request.notes = left_text + (has < had ? other_definitions(env, *row) : std::string());
    request.again = env.call.with("handle", render::quote(indexer::symbol_handle(snap, *row)));
    // What stops the edit itself, a parse error or a drifted file, is said first.
    request.apply = p.apply && left.count == 0;
    f = detail::commit(env, request);
    if (left.count == 0 || f.status != "preview") {
        return f;
    }
    const std::string uses =
        std::to_string(left.count) + (left.count == 1 ? " use of " : " uses of ") + v.name;
    if (!p.apply) {
        f.summary += "; " + uses + " would be left behind, so apply is refused";
        f.next.clear();
        return f;
    }
    f = {};
    f.status = "refused";
    f.summary = request.target + ": " + uses + " would be left behind; nothing was written";
    f.body = request.notes;
    f.next.push_back({"relations",
                      {{"handle", render::quote(indexer::symbol_handle(snap, *row))},
                       {"direction", "\"references\""}}});
    if (env.host != nullptr) {
        env.host->audit("tool=edit_symbol target=" + request.target +
                        " apply=true result=refused left=" + std::to_string(left.count));
    }
    return f;
}

} // namespace

ToolSpec edit_symbol_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "edit_symbol",
        .description =
            "Edits one symbol. Returns the diff, and writes it only with apply:true. Refuses an "
            "edit that adds a parse error, one that takes a name away while uses of it are left "
            "(listed; `keep` allows them), and a file changed since it was indexed.",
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
                    p.keep = detail::Keep(args.list("keep"));
                    p.apply = args.flag("apply");
                    return edit_symbol(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
