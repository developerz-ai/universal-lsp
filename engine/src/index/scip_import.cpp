#include "engine/index/scip_import.hpp"

#include "engine/core/utf8.hpp"
#include "engine/index/queries.hpp"
#include "engine/render/source_block.hpp"
#include "index/protobuf.hpp"

#include <map>
#include <optional>
#include <unordered_map>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

constexpr std::size_t max_examples = 20;
constexpr std::int32_t role_definition = 1;
constexpr std::int32_t role_import = 2;

struct Occ {
    std::int32_t line = 0;
    std::int32_t column = 0;
    std::int32_t end_line = 0;
    std::int32_t end_column = 0;
    std::string symbol;
    std::int32_t roles = 0;
    bool valid = false; // a 3- or 4-element range of non-negative numbers
};

/// SCIP's Document.position_encoding: what a range's columns count.
enum class Encoding : std::uint8_t { utf8 = 1, utf16 = 2, utf32 = 3 };

struct Doc {
    std::string path;
    std::optional<std::string_view> text; // Document.text borrows the input bytes
    std::vector<Occ> occurrences;
    Encoding encoding = Encoding::utf8; // unspecified (0) reads as UTF-8
};

Occ read_occurrence(std::string_view bytes) {
    Occ o;
    // Protobuf lets a repeated field arrive packed, unpacked, or split across
    // several packed runs: the range is every value, in order.
    std::vector<std::int32_t> range;
    proto::Reader r(bytes);
    proto::Field f;
    while (r.next(f)) {
        if (f.number == 1) {
            const auto part = proto::Reader::int32s(f);
            range.insert(range.end(), part.begin(), part.end());
        } else if (f.number == 2 && f.wire == proto::Wire::bytes) {
            o.symbol = std::string(f.bytes);
        } else if (f.number == 3 && f.wire == proto::Wire::varint) {
            o.roles = static_cast<std::int32_t>(f.value);
        }
    }
    o.valid = (range.size() == 3 || range.size() == 4) &&
              std::all_of(range.begin(), range.end(), [](std::int32_t v) { return v >= 0; });
    if (o.valid) {
        o.line = range[0];
        o.column = range[1];
        o.end_line = range.size() == 3 ? o.line : range[2];
        o.end_column = range.back();
    }
    return o;
}

std::vector<Doc> read_documents(std::string_view scip) {
    std::vector<Doc> docs;
    proto::Reader index(scip);
    proto::Field f;
    while (index.next(f)) {
        if (f.number != 2 || f.wire != proto::Wire::bytes) {
            continue;
        }
        Doc doc;
        proto::Reader d(f.bytes);
        proto::Field g;
        while (d.next(g)) {
            if (g.number == 1 && g.wire == proto::Wire::bytes) {
                doc.path = std::string(g.bytes);
            } else if (g.number == 5 && g.wire == proto::Wire::bytes) {
                doc.text = g.bytes;
            } else if (g.number == 2 && g.wire == proto::Wire::bytes) {
                doc.occurrences.push_back(read_occurrence(g.bytes));
            } else if (g.number == 6 && g.wire == proto::Wire::varint) {
                doc.encoding = g.value == 2   ? Encoding::utf16
                               : g.value == 3 ? Encoding::utf32
                                              : Encoding::utf8;
            }
        }
        docs.push_back(std::move(doc));
    }
    return docs;
}

std::string where(const IndexSnapshot& snap, std::uint32_t node) {
    const NodeView v = view(snap, node);
    return v.name.empty() ? v.path : v.name;
}

/// An indexed document's text as the index saw it, as line starts; nullopt
/// when the file drifted (byte positions would be wrong).
struct Located {
    std::uint32_t file = 0;
    std::string text;
    std::vector<std::uint32_t> starts;
    Encoding encoding = Encoding::utf8;
};

/// Byte offset of a column, provided it lies on the line and does not split a UTF-16 pair.
std::optional<std::uint64_t> column_bytes(std::string_view line, std::uint64_t column,
                                          Encoding encoding) {
    if (encoding == Encoding::utf8) {
        return column <= line.size() ? std::optional(column) : std::nullopt;
    }
    std::uint64_t units = 0;
    std::size_t i = 0;
    while (i < line.size() && units < column) {
        const auto seq = core::utf8::decode(line, i);
        units += encoding == Encoding::utf16 && seq.bytes == 4 ? 2 : 1;
        i += seq.bytes;
    }
    return units == column ? std::optional<std::uint64_t>(i) : std::nullopt;
}

std::optional<Located> locate(const IndexSnapshot& snap, const std::filesystem::path& root,
                              const std::string& path, Encoding encoding) {
    const auto file = snap.file_index(path);
    if (!file) {
        return std::nullopt;
    }
    const auto source = render::SourceFile::read(root, *snap.files()[*file]);
    if (source.state() != render::SourceFile::State::fresh) {
        return std::nullopt;
    }
    Located out{*file, source.text(), {0}, encoding};
    const std::string_view text = out.text;
    for (std::uint32_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            out.starts.push_back(i + 1);
        }
    }
    return out;
}

std::optional<std::uint64_t> offset(const Located& doc, std::size_t line, std::uint64_t column) {
    if (line >= doc.starts.size()) {
        return std::nullopt;
    }
    const std::size_t end =
        line + 1 < doc.starts.size() ? doc.starts[line + 1] - 1 : doc.text.size();
    auto text = std::string_view(doc.text).substr(doc.starts[line], end - doc.starts[line]);
    if (line + 1 < doc.starts.size() && text.ends_with('\r')) {
        text.remove_suffix(1);
    }
    const auto byte = column_bytes(text, column, doc.encoding);
    return byte ? std::optional<std::uint64_t>(doc.starts[line] + *byte) : std::nullopt;
}

struct ByteRange {
    std::uint64_t begin;
    std::uint64_t end;
};

std::optional<ByteRange> byte_range(const Located& doc, const Occ& occurrence) {
    const auto begin = offset(doc, static_cast<std::size_t>(occurrence.line),
                              static_cast<std::uint64_t>(occurrence.column));
    const auto end = offset(doc, static_cast<std::size_t>(occurrence.end_line),
                            static_cast<std::uint64_t>(occurrence.end_column));
    if (!begin || !end || *begin > *end) {
        return std::nullopt;
    }
    return ByteRange{*begin, *end};
}

/// A definition's occurrence identifies the parsed declaration name. For a
/// reference, the innermost enclosing definition is the source node.
std::optional<analysis::index::Row> at(const IndexSnapshot& snap, const Located& doc,
                                       ByteRange range, bool declaration) {
    const auto& t = snap.symbols();
    const auto& rec = *snap.files()[doc.file];
    std::optional<analysis::index::Row> best;
    for (const auto r : snap.rows_of_file(doc.file)) {
        if (!t.live(r)) {
            continue;
        }
        if (declaration) {
            const auto name = rec.extracted->facts().defs.name_range[snap.row_def(r)].bytes;
            if (name.begin == range.begin && name.end == range.end) {
                return r;
            }
        } else if (t.start_byte[r] <= range.begin && range.begin < t.end_byte[r] &&
                   (!best || t.start_byte[r] >= t.start_byte[*best])) {
            best = r;
        }
    }
    return best;
}

} // namespace

ScipComparison compare_scip(const IndexSnapshot& snap, const std::filesystem::path& root,
                            std::string_view scip) {
    const auto docs = read_documents(scip);
    ScipComparison out;
    out.documents = docs.size();
    std::vector<std::optional<Located>> located;
    located.reserve(docs.size());
    // Every symbol SCIP defines in an indexed, fresh document is in scope; its
    // ULSP node is absent when our index has no definition there.
    std::map<std::string, std::optional<std::uint32_t>, std::less<>> defined;
    for (const auto& doc : docs) {
        located.push_back(locate(snap, root, doc.path, doc.encoding));
        if (located.back() && doc.text && *doc.text != located.back()->text) {
            // The index was built from other source: its positions mean nothing here.
            located.back().reset();
            ++out.documents_stale;
        }
        const auto& here = located.back();
        out.documents_indexed += here ? 1U : 0U;
        for (const auto& o : doc.occurrences) {
            if ((o.roles & role_definition) == 0 || o.symbol.starts_with("local ") || !o.valid) {
                continue;
            }
            ++out.definitions;
            if (!here) {
                continue;
            }
            const auto range = byte_range(*here, o);
            if (!range) {
                continue;
            }
            const auto row = at(snap, *here, *range, true);
            out.definitions_matched += row ? 1U : 0U;
            auto& target = defined[o.symbol];
            if (row && !target) {
                target = snap.row_node(*row);
            }
        }
    }
    const auto& g = snap.graph();
    // Per source: its targets and whether a certain edge reaches each.
    std::unordered_map<std::uint32_t, std::unordered_map<std::uint32_t, bool>> edges;
    const auto edges_of =
        [&](std::uint32_t source) -> const std::unordered_map<std::uint32_t, bool>& {
        auto it = edges.find(source);
        if (it == edges.end()) {
            std::unordered_map<std::uint32_t, bool> targets;
            for (const auto& e : g.out(source)) {
                if (e.kind != EdgeKind::contains && e.kind != EdgeKind::co_changes) {
                    targets[e.node] = targets[e.node] || certain(e);
                }
            }
            it = edges.emplace(source, std::move(targets)).first;
        }
        return it->second;
    };
    for (std::size_t d = 0; d < docs.size(); ++d) {
        const auto& doc = docs[d];
        const auto& here = located[d];
        if (!here) {
            continue;
        }
        for (const auto& o : doc.occurrences) {
            if ((o.roles & role_definition) != 0 || !o.valid) {
                continue;
            }
            const auto target = defined.find(o.symbol);
            if (target == defined.end()) {
                continue; // a library's symbol: out of scope
            }
            const auto range = byte_range(*here, o);
            if (!range) {
                continue;
            }
            const auto row = at(snap, *here, *range, false);
            const std::uint32_t source = row ? snap.row_node(*row) : snap.file_node(here->file);
            if (source == kNoIndex || (target->second && source == *target->second)) {
                continue; // recursion: the definition referring to itself
            }
            ++out.references;
            const std::string example = doc.path + ":" + std::to_string(std::int64_t{o.line} + 1) +
                                        " " + where(snap, source) + " -> " +
                                        (target->second ? where(snap, *target->second)
                                                        : o.symbol + " (no ulsp definition)");
            if (!target->second) {
                ++out.missing;
                if (out.missing_examples.size() < max_examples) {
                    out.missing_examples.push_back(example);
                }
                continue;
            }
            // An import names a symbol; the graph records it file to file.
            const std::uint32_t target_file = (o.roles & role_import) != 0
                                                  ? snap.file_node(g.ref(*target->second).file)
                                                  : kNoIndex;
            const auto& targets = edges_of(source);
            std::optional<bool> sure;
            for (const std::uint32_t t : {*target->second, target_file}) {
                if (const auto it = targets.find(t); it != targets.end()) {
                    sure = sure.value_or(false) || it->second;
                }
            }
            if (sure.value_or(false)) {
                ++out.confirmed;
            } else if (sure) {
                ++out.settled;
                if (out.settled_examples.size() < max_examples) {
                    out.settled_examples.push_back(example);
                }
            } else {
                ++out.missing;
                if (out.missing_examples.size() < max_examples) {
                    out.missing_examples.push_back(example);
                }
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
