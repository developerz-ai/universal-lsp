#include "index/name_kin.hpp"

#include "engine/index/queries.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::Visibility;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;
namespace modifier = analysis::extract::modifier;

namespace {

const analysis::extract::FileFacts& facts_of(const IndexSnapshot& snap, Row row) {
    return snap.files()[snap.row_file(row)]->extracted->surface();
}

bool is_private(const IndexSnapshot& snap, Row row) {
    return facts_of(snap, row).defs.visibility[snap.row_def(row)] == Visibility::private_;
}

bool is_static(const IndexSnapshot& snap, Row row) {
    return (facts_of(snap, row).defs.modifiers[snap.row_def(row)] & modifier::static_) != 0;
}

bool holds_value(NodeKind kind) {
    return kind == NodeKind::field || kind == NodeKind::constant;
}

/// Whether an object of the lower of two classes, one built on the other, has one of `a` and `b`
/// alone. What `overrides` edges say of (every method but those of an enum's constant) is not
/// asked here.
bool one_of_an_object(const IndexSnapshot& snap, Row a, Row b) {
    const auto& t = snap.symbols();
    const auto language = t.language(a);
    if (language != t.language(b)) {
        return false;
    }
    if (language == "python") {
        // Its compiler writes `__x` as `_Till__x`: each class has its own. `__x__` it leaves.
        const auto name = t.name(a);
        return !name.starts_with("__") || name.ends_with("__");
    }
    if (is_private(snap, a) || is_private(snap, b)) {
        return false;
    }
    const bool alike = t.kind[a] == t.kind[b];
    if (language == "php") { // `kind()`, `$kind` and the constant `kind` are three
        return alike && holds_value(t.kind[a]);
    }
    if (enum_around(t, a) == SymbolTable::kNoRow && enum_around(t, b) == SymbolTable::kNoRow) {
        return false;
    }
    if (language == "kotlin" && alike && holds_value(t.kind[a])) {
        return true;
    }
    const auto takes = [&](Row row) {
        return facts_of(snap, row).parameters_of(snap.row_def(row));
    };
    return alike && t.kind[a] == NodeKind::method && !is_static(snap, a) && !is_static(snap, b) &&
           !takes(a).empty() && takes(a) == takes(b);
}

} // namespace

Row enum_around(const SymbolTable& t, Row row) {
    const Row up = row == SymbolTable::kNoRow ? row : t.parent[row];
    return up == SymbolTable::kNoRow || t.kind[up] != NodeKind::enum_member ? SymbolTable::kNoRow
                                                                            : t.parent[up];
}

MembersOfKin::MembersOfKin(const IndexSnapshot& snap, std::string_view name) : snap_(snap) {
    const auto& t = snap.symbols();
    const auto& g = snap.graph();
    for (const Row row : snap.exact(name)) {
        const Row up = t.parent[row];
        const auto language = t.language(row);
        if (up == SymbolTable::kNoRow || t.name(row) != name ||
            (language != "python" && language != "php" && language != "java" &&
             language != "kotlin")) {
            continue;
        }
        const Row its_enum = enum_around(t, row);
        if (its_enum == SymbolTable::kNoRow && !analysis::graph::names_type(t.kind[up])) {
            continue;
        }
        const auto type = g.canonical(snap.row_node(up));
        auto& rows = members_[type];
        rows.push_back(row);
        if (its_enum != SymbolTable::kNoRow && rows.size() == 1) {
            constants_[g.canonical(snap.row_node(its_enum))].push_back(type);
        }
    }
}

std::uint32_t MembersOfKin::in(std::uint32_t type, Row member) const {
    const auto found = members_.find(type);
    if (found == members_.end()) {
        return kNoIndex;
    }
    // The first: what else a class of these languages calls so is another part of that one.
    const auto one = std::ranges::find_if(
        found->second, [&](Row row) { return one_of_an_object(snap_, member, row); });
    return one == found->second.end() ? kNoIndex : snap_.row_node(*one);
}

std::vector<std::uint32_t> MembersOfKin::above(std::uint32_t type) const {
    const auto& g = snap_.graph();
    const auto& t = snap_.symbols();
    if (const Row row = g.ref(type).row; t.kind[row] == NodeKind::enum_member) {
        return {g.canonical(snap_.row_node(t.parent[row]))};
    }
    std::vector<std::uint32_t> out;
    for (const auto kind : {EdgeKind::extends, EdgeKind::implements}) {
        for (const QueryEdge& e : g.entity_out(type, kind)) {
            if (certain(e) && g.ref(e.node).row != kNoIndex) {
                out.push_back(g.canonical(e.node));
            }
        }
    }
    return out;
}

std::vector<std::uint32_t> MembersOfKin::below(std::uint32_t type) const {
    const auto& g = snap_.graph();
    std::vector<std::uint32_t> out;
    if (const auto found = constants_.find(type); found != constants_.end()) {
        out = found->second;
    }
    for (const auto kind : {EdgeKind::extends, EdgeKind::implements}) {
        for (const QueryEdge& e : g.entity_in(type, kind)) {
            if (certain(e) && g.ref(e.node).row != kNoIndex) {
                out.push_back(g.canonical(e.node));
            }
        }
    }
    return out;
}

std::vector<QueryEdge> MembersOfKin::of(std::uint32_t node) const {
    auto out = in_line(node, true);
    std::ranges::move(in_line(node, false), std::back_inserter(out));
    return out;
}

std::vector<QueryEdge> MembersOfKin::in_line(std::uint32_t node, bool up) const {
    const auto& g = snap_.graph();
    const Row row = g.ref(node).row;
    std::vector<QueryEdge> out;
    if (members_.empty() || row == kNoIndex || snap_.symbols().parent[row] == SymbolTable::kNoRow) {
        return out;
    }
    const auto own = g.canonical(snap_.row_node(snap_.symbols().parent[row]));
    if (!members_.contains(own)) {
        return out;
    }
    std::vector<std::uint32_t> types{own};
    std::set<std::uint32_t> known{own};
    for (std::size_t i = 0; i < types.size(); ++i) {
        for (const auto type : up ? above(types[i]) : below(types[i])) {
            if (!known.insert(type).second) {
                continue;
            }
            const auto has = in(type, row);
            if (has != kNoIndex) {
                out.push_back({.node = has, .kind = EdgeKind::overrides});
            } else {
                types.push_back(type);
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
