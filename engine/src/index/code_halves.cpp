#include "index/code_halves.hpp"

#include "analysis/extract/file_facts.hpp"
#include "engine/index/queries.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <unordered_set>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::index::Row;
namespace cpp_shape = analysis::extract::cpp_shape;

struct Half {
    bool body = false;
    bool called = false; // a function, not a variable
    bool open = false;   // `int open();` of C, which does not say what it takes
    analysis::extract::CppTypes types = analysis::extract::kUnknownParameters;
};

/// Nothing of what one file alone has: a type, a `static`, a variable in a function.
std::optional<Half> half(const IndexSnapshot& snap, Row row) {
    const auto& facts = snap.files()[snap.row_file(row)]->extracted->surface();
    const auto def = snap.row_def(row);
    const auto& arity = *facts.arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def ||
        facts.defs.visibility[def] == analysis::extract::Visibility::file) {
        return std::nullopt;
    }
    const auto i = static_cast<std::size_t>(at - arity.function.begin());
    const auto shape = arity.shape.empty() ? std::uint8_t{0} : arity.shape[i];
    if ((shape & cpp_shape::internal) != 0) {
        return std::nullopt;
    }
    return Half{.body = (shape & cpp_shape::body) != 0,
                .called = analysis::extract::callable(facts.defs.kind[def]),
                .open = facts.language == "c" && arity.least[i] == 0 &&
                        arity.types(i) == analysis::extract::kUnknownParameters,
                .types = arity.types(i)};
}

/// `void open();` of a header that is read as C, and the code of C++ that takes nothing.
bool takes_nothing(const Half& a, const Half& b) {
    const auto nothing = analysis::extract::cpp_no_parameters();
    return (a.open && b.types == nothing) || (b.open && a.types == nothing);
}

/// The files that `file` includes, or those that include it, by whatever way, and itself.
std::unordered_set<std::uint32_t> reached(const IndexSnapshot& snap, std::uint32_t file,
                                          bool included) {
    const auto& g = snap.graph();
    std::unordered_set<std::uint32_t> out{file};
    std::vector<std::uint32_t> open{file};
    while (!open.empty()) {
        const auto node = snap.file_node(open.back());
        open.pop_back();
        for (const QueryEdge& e : included ? g.out(node) : g.in(node)) {
            const auto& to = g.ref(e.node);
            if (e.kind == EdgeKind::imports && certain(e) && to.row == kNoIndex &&
                out.insert(to.file).second) {
                open.push_back(to.file);
            }
        }
    }
    return out;
}

/// The row of the body among the declarations of one function; kNoIndex where there is none.
Row body_of(const IndexSnapshot& snap, std::uint32_t node) {
    for (const auto each : snap.graph().entity(node)) {
        const Row row = snap.graph().ref(each).row;
        if (const auto its = half(snap, row); its && its->body) {
            return row;
        }
    }
    return kNoIndex;
}

} // namespace

std::vector<QueryEdge> code_halves(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    const auto& t = snap.symbols();
    std::vector<QueryEdge> out;
    const Row asked = g.ref(node).row;
    if (asked == kNoIndex || speech(t.language(asked)) != speech("c")) {
        return out;
    }
    const Row body = body_of(snap, node);
    const Row own = body == kNoIndex ? asked : body;
    const auto mine = half(snap, own);
    if (!mine) {
        return out;
    }
    std::vector<Row> others;
    for (const Row row : snap.exact(t.name(own))) {
        if (t.qname_sid[row] != t.qname_sid[own] || snap.row_node(row) == kNoIndex ||
            g.canonical(snap.row_node(row)) == g.canonical(node)) {
            continue;
        }
        const auto its = half(snap, row);
        if (!its || its->body == mine->body || its->called != mine->called) {
            continue;
        }
        // C has one function of a name, however its parameters are written.
        const bool plain = t.language(row) == "c" && t.language(own) == "c";
        const bool alike = plain || takes_nothing(*its, *mine) ||
                           (its->types == mine->types &&
                            (!its->called || its->types != analysis::extract::kUnknownParameters));
        if (alike && (its->body || body_of(snap, snap.row_node(row)) == kNoIndex)) {
            others.push_back(row);
        }
    }
    if (others.empty()) {
        return out; // as of nearly all, and no include is followed for those
    }
    const auto files = reached(snap, snap.row_file(own), mine->body);
    for (const Row row : others) {
        if (files.contains(snap.row_file(row))) {
            out.push_back({.node = snap.row_node(row), .kind = EdgeKind::overrides});
        }
    }
    return out;
}

} // namespace ulsp::indexer
