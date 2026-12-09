#include "engine/index/scip_import.hpp"

#include "engine/index/queries.hpp"
#include "engine/index/trace.hpp"
#include "index/protobuf.hpp"

#include <map>
#include <optional>
#include <set>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

constexpr std::size_t max_examples = 20;
constexpr std::int32_t role_definition = 1;
constexpr std::int32_t role_import = 2;

struct Occ {
    std::int32_t line = 0;
    std::string symbol;
    std::int32_t roles = 0;
};

struct Doc {
    std::string path;
    std::vector<Occ> occurrences;
};

Occ read_occurrence(std::string_view bytes) {
    Occ o;
    proto::Reader r(bytes);
    proto::Field f;
    while (r.next(f)) {
        if (f.number == 1) {
            const auto range = proto::Reader::int32s(f);
            o.line = range.empty() ? 0 : range.front();
        } else if (f.number == 2 && f.wire == proto::Wire::bytes) {
            o.symbol = std::string(f.bytes);
        } else if (f.number == 3 && f.wire == proto::Wire::varint) {
            o.roles = static_cast<std::int32_t>(f.value);
        }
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
            } else if (g.number == 2 && g.wire == proto::Wire::bytes) {
                doc.occurrences.push_back(read_occurrence(g.bytes));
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

} // namespace

ScipComparison compare_scip(const IndexSnapshot& snap, std::string_view scip) {
    const auto docs = read_documents(scip);
    ScipComparison out;
    out.documents = docs.size();
    std::map<std::string, std::uint32_t> defined; // SCIP symbol -> our dense node
    for (const auto& doc : docs) {
        const auto file = snap.file_index(doc.path);
        out.documents_indexed += file ? 1U : 0U;
        for (const auto& o : doc.occurrences) {
            if ((o.roles & role_definition) == 0 || o.symbol.starts_with("local ")) {
                continue;
            }
            ++out.definitions;
            if (!file) {
                continue;
            }
            if (const auto row =
                    enclosing_definition(snap, *file, static_cast<std::uint32_t>(o.line))) {
                ++out.definitions_matched;
                defined.emplace(o.symbol, snap.row_node(*row));
            }
        }
    }
    const auto& g = snap.graph();
    std::set<std::pair<std::uint32_t, std::uint32_t>> seen;
    for (const auto& doc : docs) {
        const auto file = snap.file_index(doc.path);
        if (!file) {
            continue;
        }
        for (const auto& o : doc.occurrences) {
            if ((o.roles & role_definition) != 0) {
                continue;
            }
            const auto target = defined.find(o.symbol);
            if (target == defined.end()) {
                continue;
            }
            const auto row = enclosing_definition(snap, *file, static_cast<std::uint32_t>(o.line));
            const std::uint32_t source = row ? snap.row_node(*row) : snap.file_node(*file);
            if (source == kNoIndex || source == target->second ||
                !seen.emplace(source, target->second).second) {
                continue;
            }
            ++out.references;
            // An import names a symbol; the graph records it file to file.
            const std::uint32_t target_file = (o.roles & role_import) != 0
                                                  ? snap.file_node(g.ref(target->second).file)
                                                  : kNoIndex;
            std::optional<bool> sure;
            for (const auto& e : g.out(source)) {
                if ((e.node == target->second || e.node == target_file) &&
                    e.kind != EdgeKind::contains && e.kind != EdgeKind::co_changes) {
                    sure = sure.value_or(false) || certain(e);
                }
            }
            const std::string example = doc.path + ":" + std::to_string(o.line + 1) + " " +
                                        where(snap, source) + " -> " + where(snap, target->second);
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
