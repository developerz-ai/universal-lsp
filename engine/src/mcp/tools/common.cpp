#include "mcp/tools/common.hpp"

#include "analysis/index/symbol_table.hpp"

namespace ulsp::mcp::detail {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;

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

std::string provenance(const indexer::QueryEdge& edge) {
    if (edge.candidates != 0 || analysis::graph::is_candidate(edge.kind)) {
        return " (candidate" +
               (edge.candidates != 0 ? " 1 of " + std::to_string(edge.candidates) : "") + ")";
    }
    switch (edge.provenance) {
    case Provenance::resolved:
        return "";
    case Provenance::name_unique:
        return " (name_unique)";
    case Provenance::heuristic:
        return " (heuristic)";
    case Provenance::synthesized:
        return " (synthesized)";
    }
    return "";
}

bool dependency(EdgeKind kind) noexcept {
    return kind != EdgeKind::contains && kind != EdgeKind::co_changes && kind != EdgeKind::defines;
}

bool is_test_path(std::string_view path) {
    return (analysis::index::path_flags(path) & analysis::index::symbol_flags::test) != 0;
}

std::vector<indexer::Row> lookup(const indexer::IndexSnapshot& snap, std::string_view spec) {
    while (!spec.empty() && (spec.front() == ' ' || spec.front() == '`')) {
        spec.remove_prefix(1);
    }
    while (!spec.empty() && (spec.back() == ' ' || spec.back() == '`' || spec.back() == ')')) {
        spec.remove_suffix(1);
    }
    if (spec.ends_with("(")) {
        spec.remove_suffix(1);
    }
    return spec.empty() ? std::vector<indexer::Row>{} : indexer::resolve_symbol(snap, spec);
}

render::Frame not_found(const indexer::IndexSnapshot& snap, std::string_view spec,
                        std::string_view tool) {
    render::Frame f;
    f.status = "not_found";
    f.summary = "no symbol matches \"" + std::string(spec) + "\"";
    const auto hits = indexer::search(snap, spec, 8);
    if (hits.empty()) {
        f.body = "Nothing similar is indexed either. The name may be outside the indexed "
                 "languages, or new since the last settle.\n";
        f.next.push_back("settle {}");
        f.next.push_back("explore " + json_args({{"query", render::quote(spec)}}));
        return f;
    }
    f.body = "Nearest matches:\n";
    for (const auto& hit : hits) {
        f.body += "- " + node_line(snap, snap.row_node(hit.row)) + "\n";
    }
    f.next.push_back(
        std::string(tool) + " " +
        json_args({{"handle", render::quote(indexer::symbol_handle(snap, hits.front().row))}}));
    return f;
}

std::optional<indexer::Row> one_symbol(const indexer::IndexSnapshot& snap, std::string_view spec,
                                       std::string_view tool, render::Frame& frame, bool unique) {
    const auto rows = lookup(snap, spec);
    if (rows.empty()) {
        frame = not_found(snap, spec, tool);
        return std::nullopt;
    }
    if (unique && rows.size() > 1) {
        frame.status = "refused";
        frame.summary = "\"" + std::string(spec) + "\" names " + std::to_string(rows.size()) +
                        " symbols; this tool changes one";
        frame.body = "Candidates:\n";
        for (const auto r : rows) {
            frame.body += "- " + node_line(snap, snap.row_node(r)) + "\n";
        }
        frame.next.push_back(
            std::string(tool) + " " +
            json_args({{"handle", render::quote(indexer::symbol_handle(snap, rows.front()))}}));
        return std::nullopt;
    }
    return rows.front();
}

std::string fence_language(const indexer::IndexSnapshot& snap, std::uint32_t file) {
    const auto& record = *snap.files()[file];
    return record.extracted ? record.extracted->summary().language : std::string();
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
    const auto& record = *snap_.files()[file];
    const auto span = record.extracted->facts().defs.signature[snap_.row_def(row)];
    const auto& src = get(file);
    if (span.empty() || src.state() != render::SourceFile::State::fresh ||
        span.end > src.text().size()) {
        return std::nullopt;
    }
    std::string text;
    bool space = false;
    for (const char c : std::string_view(src.text()).substr(span.begin, span.end - span.begin)) {
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
            space = !text.empty();
            continue;
        }
        if (space) {
            text += ' ';
            space = false;
        }
        text += c;
    }
    constexpr std::size_t max_signature = 200;
    if (text.size() > max_signature) {
        text.resize(max_signature);
        text += "...";
    }
    return text;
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

std::string json_args(const std::vector<std::pair<std::string, std::string>>& pairs) {
    std::string out = "{";
    for (const auto& [k, v] : pairs) {
        out += (out.size() == 1 ? "" : ",") + render::quote(k) + ":" + v;
    }
    return out + "}";
}

} // namespace ulsp::mcp::detail
