#include "engine/index/export.hpp"

#include "analysis/extract/operator_names.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/written_refs.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/render/source_block.hpp"
#include "engine/render/text_frame.hpp"
#include "engine/version.h"
#include "index/protobuf.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

void validate_xml(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto seq = core::utf8::decode(text, i);
        const auto c = static_cast<unsigned char>(text[i]);
        const auto bytes = text.substr(i, seq.bytes);
        if (!seq.valid || bytes == "\xEF\xBF\xBE" || bytes == "\xEF\xBF\xBF" ||
            (c < 0x20 && c != '\t' && c != '\n' && c != '\r')) {
            throw core::ConfigError("GraphML export",
                                    "an indexed path or symbol contains text forbidden in XML 1.0",
                                    "rename the file or symbol, or export in another format");
        }
        i += seq.bytes;
    }
}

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
        case '\r':
            out += "&#13;";
            break;
        default:
            out += c;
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
    for (const char c : core::utf8::repaired(name)) { // protobuf has no other text
        out += c == '`' ? "``" : std::string(1, c);
    }
    return out + "`";
}

std::vector<std::string_view> name_parts(std::string_view qualified) {
    std::vector<std::string_view> parts;
    if (const auto own = analysis::extract::operator_in(qualified);
        own != std::string_view::npos) { // `Till::operator std::string` is of two
        const auto around = qualified.substr(0, qualified.find_last_not_of(".:", own - 1) + 1);
        parts = own == 0 ? parts : name_parts(around);
        parts.push_back(qualified.substr(own));
        return parts;
    }
    std::size_t start = 0;
    for (std::size_t i = 0; i < qualified.size(); ++i) {
        const bool colons = qualified.substr(i, 2) == "::";
        if (qualified[i] == '.' || qualified[i] == '\\' || colons) {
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
    /// A definition's whole span (SCIP enclosing_range); `range` is its name.
    std::vector<std::int32_t> enclosing;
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

namespace {

/// Overloads share a qualified name and kind; the ordinal among them (the symbol key's, ADR 0009)
/// keeps their descriptors apart: `f().`, `f(+1).`. Of each row of `file`, into `out`, by row.
void number_overloads(const IndexSnapshot& snap, std::uint32_t file,
                      std::vector<std::uint32_t>& out) {
    const auto& t = snap.symbols();
    std::map<std::pair<analysis::graph::NodeKind, std::uint32_t>, std::uint32_t> seen;
    for (const auto row : snap.rows_of_file(file)) {
        if (t.live(row)) {
            out[row] = seen[{t.kind[row], t.qname_sid[row]}]++;
        }
    }
}

std::string symbol_of(const IndexSnapshot& snap, analysis::index::Row row, std::uint32_t ordinal) {
    const auto& t = snap.symbols();
    const std::string overload = ordinal == 0 ? "" : "+" + std::to_string(ordinal);
    std::string out = "ulsp . . . " + escaped(t.path(row)) + "/";
    const auto parts = name_parts(t.qualified_name(row));
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const bool last = i + 1 == parts.size();
        if (!last || analysis::graph::names_type(t.kind[row])) {
            out += escaped(parts[i]) + "#";
        } else if (analysis::graph::callable(t.kind[row])) {
            out += escaped(parts[i]) + "(" + overload + ").";
        } else {
            out += escaped(parts[i]) + (overload.empty() ? "." : "(" + overload + ").");
        }
    }
    return out;
}

} // namespace

std::string scip_symbol(const IndexSnapshot& snap, analysis::index::Row row) {
    std::vector<std::uint32_t> ordinals(snap.symbols().size());
    number_overloads(snap, snap.row_file(row), ordinals);
    return symbol_of(snap, row, ordinals[row]);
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
            << ",\"provenance\":"
            << render::quote(analysis::graph::to_string(
                   analysis::graph::told_provenance(e.kind, e.provenance)))
            << ",\"candidates\":" << e.candidates
            << ",\"certain\":" << (certain(e) ? "true" : "false") << "}\n";
        ++counts.edges;
    });
    return counts;
}

ExportCounts export_graphml(const IndexSnapshot& snap, std::ostream& out) {
    const auto& g = snap.graph();
    // Validate before writing the header, including when stdout is the destination.
    for (std::uint32_t n = 0; n < g.size(); ++n) {
        if (g.live(n)) {
            const auto& ref = g.ref(n);
            if (ref.row == kNoIndex) {
                validate_xml(snap.files()[ref.file]->path);
            } else {
                validate_xml(snap.symbols().qualified_name(ref.row));
            }
        }
    }
    ExportCounts counts;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<graphml xmlns=\"http://graphml.graphdrawing.org/xmlns\">\n"
           "  <key id=\"kind\" for=\"node\" attr.name=\"kind\" attr.type=\"string\"/>\n"
           "  <key id=\"name\" for=\"node\" attr.name=\"name\" attr.type=\"string\"/>\n"
           "  <key id=\"path\" for=\"node\" attr.name=\"path\" attr.type=\"string\"/>\n"
           "  <key id=\"line\" for=\"node\" attr.name=\"line\" attr.type=\"int\"/>\n"
           "  <key id=\"end_line\" for=\"node\" attr.name=\"end_line\" attr.type=\"int\"/>\n"
           "  <key id=\"handle\" for=\"node\" attr.name=\"handle\" attr.type=\"string\"/>\n"
           "  <key id=\"ekind\" for=\"edge\" attr.name=\"kind\" attr.type=\"string\"/>\n"
           "  <key id=\"provenance\" for=\"edge\" attr.name=\"provenance\" attr.type=\"string\"/>\n"
           "  <key id=\"candidates\" for=\"edge\" attr.name=\"candidates\" attr.type=\"int\"/>\n"
           "  <key id=\"certain\" for=\"edge\" attr.name=\"certain\" attr.type=\"boolean\"/>\n"
           "  <graph id=\"ulsp\" edgedefault=\"directed\">\n";
    for (std::uint32_t n = 0; n < g.size(); ++n) {
        if (!g.live(n)) {
            continue;
        }
        const NodeView v = view(snap, n);
        out << "    <node id=\"n" << n << "\"><data key=\"kind\">" << xml(v.kind)
            << "</data><data key=\"name\">" << xml(v.name) << "</data><data key=\"path\">"
            << xml(v.path) << "</data><data key=\"line\">" << v.line
            << "</data><data key=\"end_line\">" << v.end_line << "</data><data key=\"handle\">"
            << xml(handle_of(snap, v)) << "</data></node>\n";
        ++counts.nodes;
    }
    each_edge(snap, [&](std::uint32_t from, const QueryEdge& e) {
        out << "    <edge source=\"n" << from << "\" target=\"n" << e.node
            << "\"><data key=\"ekind\">" << analysis::graph::to_string(e.kind)
            << "</data><data key=\"provenance\">"
            << analysis::graph::to_string(analysis::graph::told_provenance(e.kind, e.provenance))
            << "</data><data key=\"candidates\">" << e.candidates << "</data><data key=\"certain\">"
            << (certain(e) ? "true" : "false") << "</data></edge>\n";
        ++counts.edges;
    });
    out << "  </graph>\n</graphml>\n";
    return counts;
}

ExportCounts export_scip(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::ostream& out) {
    const auto& t = snap.symbols();

    // Compact: byte spans and rows only; symbol strings are made per document.
    struct Site {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        analysis::index::Row row = 0;
        std::int32_t roles = 0;
    };

    std::vector<std::uint32_t> ordinals(t.size());
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        number_overloads(snap, file, ordinals);
    }
    const auto symbol = [&](analysis::index::Row row) {
        return symbol_of(snap, row, ordinals[row]);
    };
    std::vector<std::vector<Site>> sites(snap.files().size());
    WrittenRefs written(snap);
    for (analysis::index::Row r = 0; r < t.size(); ++r) {
        const std::uint32_t node = t.live(r) ? snap.row_node(r) : kNoIndex;
        if (node == kNoIndex) {
            continue;
        }
        sites[snap.row_file(r)].push_back({t.start_byte[r], t.end_byte[r], r, role_definition});
        for (const auto& site : reference_sites(snap, node, {}, &written)) {
            if (site.certain) {
                sites[site.file].push_back(
                    {site.begin, site.end, r, site.import ? role_import : role_read});
            }
        }
    }
    {
        proto::Writer tool;
        tool.bytes(1, "ulsp");
        tool.bytes(2, version_string());
        proto::Writer metadata;
        metadata.varint(1, 0); // UnspecifiedProtocolVersion: the only one defined
        metadata.bytes(2, tool.data());
        metadata.bytes(3, lsp::path_to_uri(root)); // percent-encoded: `#` is no fragment
        metadata.varint(4, 1);                     // UTF8
        proto::Writer field;
        field.bytes(1, metadata.data());
        out << field.data();
    }
    ExportCounts counts;
    analysis::index::DocReader docs(t);
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& rec = *snap.files()[file];
        if (!rec.extracted) {
            continue; // a resolver config file, not source
        }
        render::SourceFile source;
        std::vector<Occurrence> occurrences;
        if (!sites[file].empty()) {
            // Ranges come from the indexed bytes: a file edited or deleted since
            // would put every occurrence on the wrong line.
            source = render::SourceFile::read(root, rec);
            if (source.state() != render::SourceFile::State::fresh) {
                throw core::ConfigError("indexer::export_scip",
                                        rec.path + " changed on disk since it was indexed",
                                        "run `ulsp sync`, then export again");
            }
            const auto starts = line_starts(source.text());
            for (const Site& site : sites[file]) {
                if (site.roles != role_definition) {
                    occurrences.push_back(
                        {range(starts, site.begin, site.end), symbol(site.row), site.roles, {}});
                    continue;
                }
                const auto name =
                    rec.extracted->facts().defs.name_range[snap.row_def(site.row)].bytes;
                occurrences.push_back({range(starts, name.begin, name.end), symbol(site.row),
                                       site.roles, range(starts, site.begin, site.end)});
            }
        }
        std::sort(occurrences.begin(), occurrences.end(), [](const auto& a, const auto& b) {
            return std::tie(a.range, a.symbol, a.roles) < std::tie(b.range, b.symbol, b.roles);
        });
        proto::Writer doc;
        doc.bytes(1, rec.path);
        for (const auto& o : occurrences) {
            proto::Writer occ;
            occ.packed(1, o.range);
            occ.bytes(2, o.symbol);
            occ.varint(3, static_cast<std::uint64_t>(o.roles));
            if (!o.enclosing.empty()) {
                occ.packed(7, o.enclosing);
            }
            doc.bytes(2, occ.data());
            ++counts.edges;
        }
        for (const auto r : snap.rows_of_file(file)) {
            if (!t.live(r)) {
                continue;
            }
            proto::Writer info;
            info.bytes(1, symbol(r));
            if (const auto said = docs.of(r); !said.empty()) {
                info.bytes(3, said);
            }
            info.bytes(6, t.name(r));
            doc.bytes(3, info.data());
        }
        doc.bytes(4, rec.extracted->facts().language);
        if (source.state() == render::SourceFile::State::fresh) {
            doc.bytes(5, source.text()); // consumers can reject stale positions
        }
        doc.varint(6, 1); // UTF8CodeUnitOffsetFromLineStart
        proto::Writer field;
        field.bytes(2, doc.data());
        out << field.data();
        ++counts.nodes;
    }
    return counts;
}

} // namespace ulsp::indexer
