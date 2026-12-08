#include "engine/index/export.hpp"

#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/render/text_frame.hpp"
#include "engine/version.h"
#include "index/protobuf.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <map>
#include <tuple>

namespace ulsp::indexer {
namespace {

using analysis::graph::NodeKind;

std::string xml(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            // XML 1.0 forbids most control characters even escaped.
            out += (static_cast<unsigned char>(c) < 0x20 && c != '\t' && c != '\n') ? '?' : c;
        }
    }
    return out;
}

std::string handle_of(const IndexSnapshot& snap, const NodeView& v) {
    return v.row ? symbol_handle(snap, *v.row) : "";
}

template <class F>
void each_edge(const IndexSnapshot& snap, F&& fn) {
    const auto& g = snap.graph();
    for (std::uint32_t n = 0; n < g.size(); ++n) {
        if (!g.live(n)) {
            continue;
        }
        for (const auto& e : g.out(n)) {
            fn(n, e);
        }
    }
}

bool simple(std::string_view name) {
    return !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '+' ||
               c == '-' || c == '$';
    });
}

std::string escaped(std::string_view name) {
    if (simple(name)) {
        return std::string(name);
    }
    std::string out = "`";
    for (const char c : name) {
        out += c == '`' ? "``" : std::string(1, c);
    }
    return out + "`";
}

bool type_like(NodeKind kind) {
    switch (kind) {
    case NodeKind::class_:
    case NodeKind::struct_:
    case NodeKind::interface:
    case NodeKind::trait:
    case NodeKind::enum_:
    case NodeKind::type_alias:
    case NodeKind::type:
        return true;
    default:
        return false;
    }
}

std::vector<std::string_view> name_parts(std::string_view qualified) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i < qualified.size(); ++i) {
        const bool colons = qualified.substr(i, 2) == "::";
        if (qualified[i] == '.' || colons) {
            parts.push_back(qualified.substr(start, i - start));
            i += colons ? 1 : 0;
            start = i + 1;
        }
    }
    parts.push_back(qualified.substr(start));
    return parts;
}

/// Start offset of every line of `text`.
std::vector<std::uint32_t> line_starts(std::string_view text) {
    std::vector<std::uint32_t> starts{0};
    for (std::uint32_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            starts.push_back(i + 1);
        }
    }
    return starts;
}

std::pair<std::int32_t, std::int32_t> position(const std::vector<std::uint32_t>& starts,
                                               std::uint32_t byte) {
    const auto it = std::upper_bound(starts.begin(), starts.end(), byte);
    const auto line = static_cast<std::size_t>(it - starts.begin()) - 1;
    return {static_cast<std::int32_t>(line), static_cast<std::int32_t>(byte - starts[line])};
}

struct Occurrence {
    std::vector<std::int32_t> range;
    std::string symbol;
    std::int32_t roles = 0;
};

constexpr std::int32_t role_definition = 1;
constexpr std::int32_t role_import = 2;
constexpr std::int32_t role_read = 8;

std::vector<std::int32_t> range(const std::vector<std::uint32_t>& starts, std::uint32_t begin,
                                std::uint32_t end) {
    const auto [l0, c0] = position(starts, begin);
    const auto [l1, c1] = position(starts, end);
    if (l0 == l1) {
        return {l0, c0, c1};
    }
    return {l0, c0, l1, c1};
}

} // namespace

std::string scip_symbol(const IndexSnapshot& snap, analysis::index::Row row) {
    const auto& t = snap.symbols();
    std::string out = "ulsp . . . " + escaped(t.path(row)) + "/";
    const auto parts = name_parts(t.qualified_name(row));
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const bool last = i + 1 == parts.size();
        if (!last) {
            out += escaped(parts[i]) + "#";
        } else if (type_like(t.kind[row])) {
            out += escaped(parts[i]) + "#";
        } else if (t.kind[row] == NodeKind::function || t.kind[row] == NodeKind::method) {
            out += escaped(parts[i]) + "().";
        } else {
            out += escaped(parts[i]) + ".";
        }
    }
    return out;
}

ExportCounts export_jsonl(const IndexSnapshot& snap, std::ostream& out) {
    ExportCounts counts;
    const auto& g = snap.graph();
    for (std::uint32_t n = 0; n < g.size(); ++n) {
        if (!g.live(n)) {
            continue;
        }
        const NodeView v = view(snap, n);
        out << "{\"type\":\"node\",\"id\":" << n << ",\"kind\":" << render::quote(v.kind)
            << ",\"name\":" << render::quote(v.name) << ",\"path\":" << render::quote(v.path)
            << ",\"line\":" << v.line << ",\"end_line\":" << v.end_line
            << ",\"handle\":" << render::quote(handle_of(snap, v)) << "}\n";
        ++counts.nodes;
    }
    each_edge(snap, [&](std::uint32_t from, const QueryEdge& e) {
        out << "{\"type\":\"edge\",\"from\":" << from << ",\"to\":" << e.node
            << ",\"kind\":" << render::quote(analysis::graph::to_string(e.kind))
            << ",\"provenance\":" << render::quote(analysis::graph::to_string(e.provenance))
            << ",\"candidates\":" << e.candidates << ",\"certain\":" << (certain(e) ? "true" : "false")
            << "}\n";
        ++counts.edges;
    });
    return counts;
}

ExportCounts export_graphml(const IndexSnapshot& snap, std::ostream& out) {
    ExportCounts counts;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<graphml xmlns=\"http://graphml.graphdrawing.org/xmlns\">\n"
           "  <key id=\"kind\" for=\"node\" attr.name=\"kind\" attr.type=\"string\"/>\n"
           "  <key id=\"name\" for=\"node\" attr.name=\"name\" attr.type=\"string\"/>\n"
           "  <key id=\"path\" for=\"node\" attr.name=\"path\" attr.type=\"string\"/>\n"
           "  <key id=\"line\" for=\"node\" attr.name=\"line\" attr.type=\"int\"/>\n"
           "  <key id=\"handle\" for=\"node\" attr.name=\"handle\" attr.type=\"string\"/>\n"
           "  <key id=\"ekind\" for=\"edge\" attr.name=\"kind\" attr.type=\"string\"/>\n"
           "  <key id=\"provenance\" for=\"edge\" attr.name=\"provenance\" attr.type=\"string\"/>\n"
           "  <key id=\"certain\" for=\"edge\" attr.name=\"certain\" attr.type=\"boolean\"/>\n"
           "  <graph id=\"ulsp\" edgedefault=\"directed\">\n";
    const auto& g = snap.graph();
    for (std::uint32_t n = 0; n < g.size(); ++n) {
        if (!g.live(n)) {
            continue;
        }
        const NodeView v = view(snap, n);
        out << "    <node id=\"n" << n << "\"><data key=\"kind\">" << xml(v.kind)
            << "</data><data key=\"name\">" << xml(v.name) << "</data><data key=\"path\">"
            << xml(v.path) << "</data><data key=\"line\">" << v.line
            << "</data><data key=\"handle\">" << xml(handle_of(snap, v)) << "</data></node>\n";
        ++counts.nodes;
    }
    each_edge(snap, [&](std::uint32_t from, const QueryEdge& e) {
        out << "    <edge source=\"n" << from << "\" target=\"n" << e.node
            << "\"><data key=\"ekind\">" << analysis::graph::to_string(e.kind)
            << "</data><data key=\"provenance\">" << analysis::graph::to_string(e.provenance)
            << "</data><data key=\"certain\">" << (certain(e) ? "true" : "false")
            << "</data></edge>\n";
        ++counts.edges;
    });
    out << "  </graph>\n</graphml>\n";
    return counts;
}

ExportCounts export_scip(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::ostream& out) {
    const auto& t = snap.symbols();
    std::map<std::uint32_t, std::vector<Occurrence>> by_file;
    std::map<std::uint32_t, std::vector<std::uint32_t>> starts;
    const auto lines_of = [&](std::uint32_t file) -> const std::vector<std::uint32_t>& {
        auto it = starts.find(file);
        if (it == starts.end()) {
            const auto text =
                workspace::read_text_if_exists(root / snap.files()[file]->path).value_or("");
            it = starts.emplace(file, line_starts(text)).first;
        }
        return it->second;
    };
    std::map<std::uint32_t, std::vector<analysis::index::Row>> rows_by_file;
    for (analysis::index::Row r = 0; r < t.size(); ++r) {
        const std::uint32_t node = t.live(r) ? snap.row_node(r) : kNoIndex;
        if (node == kNoIndex) {
            continue;
        }
        const std::uint32_t file = snap.row_file(r);
        const std::string symbol = scip_symbol(snap, r);
        rows_by_file[file].push_back(r);
        by_file[file].push_back(
            {range(lines_of(file), t.start_byte[r], t.end_byte[r]), symbol, role_definition});
        for (const auto& site : reference_sites(snap, node)) {
            if (!site.certain) {
                continue;
            }
            by_file[site.file].push_back({range(lines_of(site.file), site.begin, site.end), symbol,
                                          site.import ? role_import : role_read});
        }
    }
    proto::Writer index;
    {
        proto::Writer tool;
        tool.bytes(1, "ulsp");
        tool.bytes(2, version_string());
        proto::Writer metadata;
        metadata.varint(1, 0); // UnspecifiedProtocolVersion: the only one defined
        metadata.bytes(2, tool.data());
        metadata.bytes(3, "file://" + root.generic_string());
        metadata.varint(4, 1); // UTF8
        index.bytes(1, metadata.data());
    }
    ExportCounts counts;
    for (auto& [file, occurrences] : by_file) {
        std::sort(occurrences.begin(), occurrences.end(), [](const auto& a, const auto& b) {
            return std::tie(a.range, a.symbol, a.roles) < std::tie(b.range, b.symbol, b.roles);
        });
        const auto& rec = *snap.files()[file];
        proto::Writer doc;
        doc.bytes(1, rec.path);
        for (const auto& o : occurrences) {
            proto::Writer occ;
            occ.packed(1, o.range);
            occ.bytes(2, o.symbol);
            occ.varint(3, static_cast<std::uint64_t>(o.roles));
            doc.bytes(2, occ.data());
            ++counts.edges;
        }
        for (const auto r : rows_by_file[file]) {
            proto::Writer info;
            info.bytes(1, scip_symbol(snap, r));
            if (!t.doc_head(r).empty()) {
                info.bytes(3, t.doc_head(r));
            }
            info.bytes(6, t.name(r));
            doc.bytes(3, info.data());
        }
        if (rec.extracted) {
            doc.bytes(4, rec.extracted->facts.language);
        }
        doc.varint(6, 1); // UTF8CodeUnitOffsetFromLineStart
        index.bytes(2, doc.data());
        ++counts.nodes;
    }
    out << index.data();
    return counts;
}

} // namespace ulsp::indexer
