#include "mcp/tools/common.hpp"

#include "analysis/extract/operator_names.hpp"
#include "analysis/index/symbol_table.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/render/choices.hpp"

#include <algorithm>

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

std::string node_in_file(const indexer::IndexSnapshot& snap, std::uint32_t node) {
    const indexer::NodeView v = indexer::view(snap, node);
    return v.row ? v.kind + " " + v.name + " :" + std::to_string(v.line) + " " +
                       indexer::symbol_handle(snap, *v.row)
                 : "file";
}

bool is_test_path(std::string_view path) {
    return (analysis::index::path_flags(path) & analysis::index::symbol_flags::test) != 0;
}

indexer::NameScan name_scan(const ToolEnv& env, std::size_t limit) {
    return {.root = env.root,
            .limit = limit,
            .threads = env.threads_to_use(),
            .expired = [&env] { return env.deadline.passed(); },
            .stop = env.deadline.stop(),
            .indexed_words = true,
            .imports_told = true,
            .progress = env.session == nullptr ? nullptr : &env.session->scanned(),
            .reading = env.reading,
            .looks = &env.looks};
}

std::function<bool()> half_the_time(const ToolEnv& env) {
    return [step = env.deadline.half()] { return step.passed(); };
}

indexer::NameScan name_scan_step(const ToolEnv& env, std::size_t limit, std::atomic<bool>& cut) {
    auto scan = name_scan(env, limit);
    scan.expired = [&cut, passed = half_the_time(env)] {
        const bool over = passed();
        if (over) {
            cut = true;
        }
        return over;
    };
    return scan;
}

indexer::NameScan name_scan_to_the_end(const ToolEnv& env, std::size_t limit) {
    auto scan = name_scan(env, limit);
    scan.expired = [&env] { return env.deadline.stop().stop_requested(); };
    return scan;
}

indexer::NameScan name_scan_to_write(const ToolEnv& env, std::size_t limit) {
    auto scan = name_scan(env, limit);
    scan.indexed_words = false;
    scan.imports_told = false;
    return scan;
}

namespace {

/// A spec as an agent copies it out of prose or code: "`run()`". The brackets of `operator()` are
/// its name.
std::string_view bare(std::string_view spec) {
    while (!spec.empty() && (spec.front() == ' ' || spec.front() == '`')) {
        spec.remove_prefix(1);
    }
    while (!spec.empty() && (spec.back() == ' ' || spec.back() == '`')) {
        spec.remove_suffix(1);
    }
    if (const auto asked = analysis::extract::asked_operator(spec);
        asked && asked->size == spec.size()) {
        return spec;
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

std::vector<indexer::Row> lookup(const indexer::IndexSnapshot& snap, std::string_view spec,
                                 indexer::Spelling spelling) {
    spec = bare(spec);
    return spec.empty() ? std::vector<indexer::Row>{}
                        : indexer::resolve_symbol(snap, spec, spelling);
}

std::vector<std::vector<indexer::Row>> named(const indexer::IndexSnapshot& snap,
                                             std::string_view spec, indexer::Spelling spelling) {
    spec = bare(spec);
    return spec.empty() ? std::vector<std::vector<indexer::Row>>{}
                        : indexer::named_symbols(snap, spec, spelling);
}

indexer::Meant meant(const indexer::IndexSnapshot& snap, std::string_view spec) {
    spec = bare(spec);
    return spec.empty() ? indexer::Meant{} : indexer::meant_symbol(snap, spec);
}

namespace {

/// The answer to a spec that names all of `choices` where the question is about one: each
/// with its handle and its uses, and the same call for the first of them. `what`: what it is
/// about one of.
render::Frame which_of(const ToolEnv& env, std::string_view spec, const render::Symbols& choices,
                       std::string_view argument, std::string_view what = "symbols") {
    constexpr std::size_t listed = 12;
    constexpr std::size_t offered = 3;
    render::Frame f;
    f.status = "refused";
    f.summary = "\"" + std::string(spec) + "\" names " + std::to_string(choices.size()) + " " +
                std::string(what) + ", and this is about one: ask again with its handle";
    f.body = "Candidates:\n" + render::candidates(*env.snap, choices, listed);
    for (std::size_t i = 0; i < std::min(choices.size(), offered); ++i) {
        f.next.push_back(env.call.without("apply").with(
            argument, render::quote(indexer::symbol_handle(*env.snap, choices[i].front()))));
    }
    return f;
}

/// The answer to a spec that names the file `path` where the question is about a symbol: the calls
/// that do take one.
render::Frame names_a_file(const ToolEnv& env, const std::string& path, std::string_view argument) {
    const auto& snap = *env.snap;
    render::Frame f;
    f.status = "not_found";
    f.summary = path + " is a file, and this is about a symbol";
    const auto rows = snap.rows_of_file(*snap.file_index(path));
    const bool of_files = std::ranges::any_of(env.call.arguments, [](const auto& each) {
        return each.first == "direction" &&
               (each.second == "\"importers\"" || each.second == "\"imports\"");
    });
    if (of_files && !rows.empty()) { // of any symbol it asks about the file
        f.next.push_back(
            env.call.with(argument, render::quote(indexer::symbol_handle(snap, *rows.begin()))));
    }
    f.next.push_back({"symbol", {{"file", render::quote(path)}}});
    f.next.push_back({"impact", {{"files_ranges", render::quote(std::vector<std::string>{path})}}});
    return f;
}

} // namespace

std::optional<std::string> file_named(const ToolEnv& env, std::string_view spec) {
    auto path = spec.starts_with('#') ? std::nullopt : indexer::path_below(env.root, spec);
    return path && env.snap->file_index(*path) ? path : std::nullopt;
}

std::string nearest_lines(const indexer::IndexSnapshot& snap,
                          const std::vector<indexer::Row>& nearest) {
    std::string out;
    for (const auto row : nearest) {
        out += "- " + node_line(snap, snap.row_node(row)) + "\n";
    }
    return out;
}

render::Frame not_found(const indexer::IndexSnapshot& snap, std::string_view spec,
                        const render::Call& again, std::string_view argument) {
    render::Frame f;
    f.status = "not_found";
    f.summary = "no symbol matches \"" + std::string(spec) + "\"";
    if (spec.starts_with('#') && snap.status().whole()) {
        f.body = "No definition has this handle now: a rename or a move gives another. Ask by "
                 "name.\n";
        return f;
    }
    const auto nearest = indexer::nearest_symbols(snap, spec, nearest_shown);
    if (snap.status().whole() && !indexer::holds_code(snap.files(), snap.languages())) {
        f.body = "No file here is in a programming language ulsp reads";
        const auto seen = snap.status().workspace_files;
        f.body +=
            seen == 0 ? ": there is none.\n" : " (" + std::to_string(seen) + " files seen).\n";
    }
    const bool unread = !snap.status().whole();
    if (unread) {
        // render::qualify puts `settle` before it: then the same question has its answer.
        f.next.push_back(again.with(argument, render::quote(spec)));
    }
    if (nearest.empty() && unread) {
        f.body += "Nothing read so far is spelled like it, and files are still to be read.\n";
        return f;
    }
    if (nearest.empty()) {
        f.body += "Nothing here is spelled like it. It may be in a language or a directory that is "
                  "not indexed.\n";
        f.next.push_back({"map", {}});
        return f;
    }
    f.body += "Nearest names:\n" + nearest_lines(snap, nearest);
    f.next.push_back(
        again
            .without("apply") // a write is offered for what was named, never for a near miss
            .with(argument, render::quote(indexer::symbol_handle(snap, nearest.front()))));
    return f;
}

indexer::Meant one_symbol(const ToolEnv& env, std::string_view spec, render::Frame& frame,
                          std::string_view argument) {
    auto one = meant(*env.snap, spec);
    const auto& [rows, named, others] = one;
    if (rows.empty()) {
        const auto file = others.empty() ? file_named(env, spec) : std::nullopt;
        frame = file             ? names_a_file(env, *file, argument)
                : others.empty() ? not_found(*env.snap, spec, env.call, argument)
                                 : which_of(env, spec, others, argument);
        return one;
    }
    frame.body += render::other_side(*env.snap, bare(spec), rows);
    frame.body += render::passed_over(*env.snap, spec, others);
    if (const auto places = indexer::places_of(*env.snap, rows); !places.empty()) {
        frame.body += render::place_lines(*env.snap, places) + "\n";
    }
    return one;
}

bool asks_for_other_side(const ToolEnv& env, std::string_view spec,
                         const std::vector<indexer::Row>& rows, render::Frame& frame) {
    const auto note = render::other_side(*env.snap, bare(spec), rows);
    if (note.empty()) {
        return false;
    }
    render::Symbols each;
    for (const auto row : rows) {
        each.push_back({row});
    }
    frame = which_of(env, spec, each, "handle");
    frame.summary = note.substr(0, note.size() - 1) + ": ask again with its handle";
    return true;
}

std::optional<indexer::Row> one_to_write(const ToolEnv& env, std::string_view spec,
                                         render::Frame& frame, bool qualified_exact) {
    const auto symbols = qualified_exact ? indexer::exactly_qualified_symbols(*env.snap, bare(spec))
                                         : named(*env.snap, spec, indexer::Spelling::exact);
    if (symbols.empty()) {
        const auto file = file_named(env, spec);
        frame = file ? names_a_file(env, *file, "handle") : not_found(*env.snap, spec, env.call);
        // What the name is the end of is nearer than what is spelled like it.
        auto ended = qualified_exact ? lookup(*env.snap, spec, indexer::Spelling::exact)
                                     : std::vector<indexer::Row>{};
        if (!ended.empty()) {
            ended.resize(std::min(ended.size(), nearest_shown));
            frame.body = "Nearest names:\n" + nearest_lines(*env.snap, ended);
            frame.next = {env.call.without("apply").with(
                "handle", render::quote(indexer::symbol_handle(*env.snap, ended.front())))};
        }
        return std::nullopt;
    }
    render::Symbols each; // one definition is written, whatever else is the same symbol
    for (const auto& symbol : symbols) {
        for (const auto row : symbol) {
            each.push_back({row});
        }
    }
    if (asks_for_other_side(env, spec, symbols.front(), frame)) {
        return std::nullopt;
    }
    if (each.size() > 1) {
        frame = which_of(env, spec, each, "handle",
                         each.size() == symbols.size() ? "symbols" : "definitions");
        return std::nullopt;
    }
    return each.front().front();
}

bool is_named_whole(const indexer::IndexSnapshot& snap, std::string_view spec, indexer::Row row) {
    const auto symbols = indexer::exactly_qualified_symbols(snap, bare(spec));
    return std::ranges::any_of(symbols, [&](const std::vector<indexer::Row>& symbol) {
        return std::ranges::any_of(symbol, [&](indexer::Row each) {
            return each == row || indexer::name_owner(snap, each) == row; // `Till.Till`, of Java
        });
    });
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
