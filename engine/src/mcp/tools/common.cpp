#include "mcp/tools/common.hpp"

#include "analysis/index/symbol_table.hpp"

namespace ulsp::mcp::detail {

Argument handle_argument(std::string name) {
    return arg::required(arg::text(std::move(name), "#handle or name"));
}

Argument heuristic_argument(std::string about) {
    return arg::flag("allow_heuristic", std::move(about));
}

Argument keep_argument() {
    return arg::list("keep", 500, "Uses to leave as they are: path:line, a file or a directory");
}

Argument limit_argument(std::int64_t max, std::int64_t fallback) {
    return arg::integer("limit", 1, max, fallback);
}

Argument cursor_argument() {
    return arg::text("cursor", "From a next: line");
}

Argument budget_argument() {
    return arg::integer("budget_chars", render::min_budget_chars, render::max_budget_chars,
                        std::nullopt,
                        "Default 13000, 18000 or 24000 by repository "
                        "size");
}

Argument apply_argument() {
    return arg::flag("apply", "Write it; without, only the diff");
}

std::string location(const indexer::IndexSnapshot& snap, std::uint32_t node) {
    const indexer::NodeView v = indexer::view(snap, node);
    return v.line == 0 ? v.path : v.path + ":" + std::to_string(v.line);
}

std::string node_line(const indexer::IndexSnapshot& snap, std::uint32_t node) {
    const indexer::NodeView v = indexer::view(snap, node);
    if (!v.row) {
        return "file " + v.path;
    }
    return v.kind + " " + v.name + " (" + v.path + ":" + std::to_string(v.line) + ") " +
           indexer::symbol_handle(snap, *v.row);
}

bool is_test_path(std::string_view path) {
    return (analysis::index::path_flags(path) & analysis::index::symbol_flags::test) != 0;
}

indexer::NameScan name_scan(const ToolEnv& env, std::size_t limit) {
    return {.root = env.root,
            .limit = limit,
            .expired = [&env] { return env.deadline.passed(); },
            .stop = env.deadline.stop(),
            .indexed_words = true,
            .imports_told = true,
            .progress = env.session == nullptr ? nullptr : &env.session->scanned()};
}

indexer::NameScan name_scan_to_write(const ToolEnv& env, std::size_t limit) {
    auto scan = name_scan(env, limit);
    scan.indexed_words = false;
    scan.imports_told = false;
    return scan;
}

namespace {

/// A spec as an agent copies it out of prose or code: "`run()`".
std::string_view bare(std::string_view spec) {
    while (!spec.empty() && (spec.front() == ' ' || spec.front() == '`')) {
        spec.remove_prefix(1);
    }
    while (!spec.empty() && (spec.back() == ' ' || spec.back() == '`' || spec.back() == ')')) {
        spec.remove_suffix(1);
    }
    if (spec.ends_with("(")) {
        spec.remove_suffix(1);
    }
    return spec;
}

} // namespace

std::vector<indexer::Row> lookup(const indexer::IndexSnapshot& snap, std::string_view spec) {
    spec = bare(spec);
    return spec.empty() ? std::vector<indexer::Row>{} : indexer::resolve_symbol(snap, spec);
}

std::vector<std::vector<indexer::Row>> named(const indexer::IndexSnapshot& snap,
                                             std::string_view spec) {
    spec = bare(spec);
    return spec.empty() ? std::vector<std::vector<indexer::Row>>{}
                        : indexer::named_symbols(snap, spec);
}

render::Frame not_found(const indexer::IndexSnapshot& snap, std::string_view spec,
                        const render::Call& again, std::string_view argument) {
    render::Frame f;
    f.status = "not_found";
    f.summary = "no symbol matches \"" + std::string(spec) + "\"";
    const auto hits = indexer::search(snap, spec, 8);
    if (hits.empty()) {
        f.body = "Nothing similar is indexed either. The name may be outside the indexed "
                 "languages, or new since the last settle.\n";
        f.next.push_back({"settle", {}});
        f.next.push_back({"explore", {{"query", render::quote(spec)}}});
        return f;
    }
    f.body = "Nearest matches:\n";
    for (const auto& hit : hits) {
        f.body += "- " + node_line(snap, snap.row_node(hit.row)) + "\n";
    }
    f.next.push_back(
        again
            .without("apply") // a write is offered for what was named, never for a near miss
            .with(argument, render::quote(indexer::symbol_handle(snap, hits.front().row))));
    return f;
}

std::vector<indexer::Row> rows_of_one(const ToolEnv& env, std::string_view spec,
                                      render::Frame& frame, std::string_view argument) {
    auto symbols = named(*env.snap, spec);
    if (symbols.empty()) {
        frame = not_found(*env.snap, spec, env.call, argument);
        return {};
    }
    if (symbols.size() > 1) {
        std::vector<indexer::Row> choices;
        choices.reserve(symbols.size());
        for (const auto& rows : symbols) {
            choices.push_back(rows.front());
        }
        frame = which_of(env, spec, choices, argument);
        return {};
    }
    return std::move(symbols.front());
}

std::optional<indexer::Row> one_symbol(const ToolEnv& env, std::string_view spec,
                                       render::Frame& frame, bool unique) {
    const auto rows = rows_of_one(env, spec, frame, "handle");
    if (rows.empty()) {
        return std::nullopt;
    }
    if (unique && rows.size() > 1) {
        frame = which_of(env, spec, rows, "handle");
        return std::nullopt;
    }
    return rows.front();
}

render::Frame which_of(const ToolEnv& env, std::string_view spec,
                       const std::vector<indexer::Row>& choices, std::string_view argument) {
    constexpr std::size_t listed = 50;
    constexpr std::size_t offered = 3;
    const auto& snap = *env.snap;
    render::Frame f;
    f.status = "refused";
    f.summary = "\"" + std::string(spec) + "\" names " + std::to_string(choices.size()) +
                " symbols, and this is about one: ask again with its handle";
    f.body = "Candidates:\n";
    for (std::size_t i = 0; i < choices.size() && i < listed; ++i) {
        f.body += "- " + node_line(snap, snap.row_node(choices[i])) + "\n";
        if (i < offered) {
            f.next.push_back(env.call.without("apply").with(
                argument, render::quote(indexer::symbol_handle(snap, choices[i]))));
        }
    }
    if (choices.size() > listed) {
        f.body += "- +" + std::to_string(choices.size() - listed) + " more\n";
    }
    return f;
}

render::Call impact_of(const std::vector<std::string>& handles) {
    return {"impact", {{"handles", render::quote(handles)}}};
}

std::string language_id(const indexer::IndexSnapshot& snap, std::string_view tool,
                        std::string_view name) {
    const auto& languages = snap.languages();
    if (const auto* found = languages.find_by_name(name)) {
        return std::string(found->id());
    }
    std::string known;
    for (const auto& l : languages.languages()) {
        known.append(known.empty() ? "" : ", ").append(l->id());
    }
    throw BadArgument(std::string(tool), "no language is named \"" + std::string(name) + "\"",
                      "use one of: " + known);
}

std::string fence_language(const indexer::IndexSnapshot& snap, std::uint32_t file) {
    const auto& record = *snap.files()[file];
    return record.extracted ? record.extracted->summary().language : std::string();
}

std::string source_key(const indexer::IndexSnapshot& snap, indexer::Row row) {
    const auto& t = snap.symbols();
    return std::string(t.path(row)) + ":" + std::to_string(t.start_line[row] + 1) + "-" +
           std::to_string(t.end_line[row] + 1) + "@" +
           std::to_string(snap.files()[snap.row_file(row)]->content.low);
}

const render::SourceFile& SourceCache::get(std::uint32_t file) {
    auto it = files_.find(file);
    if (it == files_.end()) {
        it = files_.emplace(file, render::SourceFile::read(root_, *snap_.files()[file])).first;
    }
    return it->second;
}

std::optional<std::string> SourceCache::signature(indexer::Row row) {
    const auto file = snap_.row_file(row);
    return render::signature(get(file), *snap_.files()[file], snap_.row_def(row));
}

bool fits(const render::Frame& frame, std::string_view text, std::size_t after) {
    constexpr std::size_t reserve = 3000; // for the frame's own lines and what ends the body
    return frame.body.size() + text.size() + after + reserve <= frame.cap;
}

bool Page::takes(std::size_t at, const render::Frame& frame, std::string_view line) {
    if (at > begin && !fits(frame, line, after)) {
        end = at;
        next_cursor = make_cursor(at);
        return false;
    }
    return true;
}

Page page(std::size_t total, std::size_t offset, std::size_t limit) {
    Page p;
    p.begin = std::min(offset, total);
    p.end = std::min(total, p.begin + limit);
    if (p.end < total) {
        p.next_cursor = make_cursor(p.end);
    }
    return p;
}

} // namespace ulsp::mcp::detail
