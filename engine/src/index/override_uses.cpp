// A method and what it overrides, both ways: who calls the one may run the other
// (callers.hpp), and none of them writes its name (index/through_bases.hpp).
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

/// Whether `node` is a member of a type: asked of every node a walk comes by.
bool may_be_overridden(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& t = snap.symbols();
    const Row row = snap.graph().ref(node).row;
    return row != kNoIndex && !analysis::graph::names_type(t.kind[row]) &&
           (t.kind[row] == NodeKind::method || t.parent[row] != SymbolTable::kNoRow);
}

/// Whether `row` is a member of a Python class that one below it can have too: `__x` is written
/// `_Till__x` by the compiler, and each class has its own. `__x__` stays as it is.
bool shared_name(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto name = t.name(row);
    return t.language(row) == "python" && t.parent[row] != SymbolTable::kNoRow &&
           (!name.starts_with("__") || name.ends_with("__"));
}

/// Whether `self.x = 1` in a class with a base makes `row`. Its file's facts are decoded to know,
/// so not of the methods, which is what most walks come by.
bool assigned_attribute(const IndexSnapshot& snap, Row row) {
    if (snap.symbols().kind[row] != NodeKind::field || !shared_name(snap, row)) {
        return false;
    }
    const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
    return (defs.modifiers[snap.row_def(row)] & analysis::extract::modifier::handed) != 0;
}

/// The first definition of `name` in the class `cls`, kNoIndex for none. `assigned`: only what
/// assigned_attribute() says is one.
std::uint32_t attribute_in(const IndexSnapshot& snap, std::uint32_t cls, std::string_view name,
                           bool assigned) {
    const auto& g = snap.graph();
    Row first = kNoIndex;
    for (const QueryEdge& e : g.entity_out(cls, EdgeKind::contains)) {
        const Row row = g.ref(e.node).row;
        if (row < first && snap.symbols().name(row) == name &&
            (!assigned || assigned_attribute(snap, row))) {
            first = row;
        }
    }
    return first == kNoIndex ? kNoIndex : snap.row_node(first);
}

/// attribute_in() of the first class that has one, in each line of the classes above that of
/// `row`, or below it. All of them, however many there are: a rename that misses one breaks it.
std::vector<QueryEdge> attribute_of_kin(const IndexSnapshot& snap, Row row, bool up,
                                        bool assigned) {
    const auto& g = snap.graph();
    const auto name = snap.symbols().name(row);
    std::vector<QueryEdge> out;
    std::vector<std::uint32_t> classes{g.canonical(snap.row_node(snap.symbols().parent[row]))};
    std::set<std::uint32_t> known(classes.begin(), classes.end());
    for (std::size_t i = 0; i < classes.size(); ++i) {
        for (const QueryEdge& e : up ? g.entity_out(classes[i], EdgeKind::extends)
                                     : g.entity_in(classes[i], EdgeKind::extends)) {
            const auto cls = g.canonical(e.node);
            if (!certain(e) || !known.insert(cls).second) {
                continue;
            }
            const auto has = attribute_in(snap, cls, name, assigned);
            if (has != kNoIndex) {
                out.push_back({.node = has, .kind = EdgeKind::overrides});
            } else {
                classes.push_back(cls);
            }
        }
    }
    return out;
}

} // namespace

std::vector<QueryEdge> attribute_above(const IndexSnapshot& snap, std::uint32_t node) {
    const Row row = snap.graph().ref(node).row;
    return row == kNoIndex || !assigned_attribute(snap, row)
               ? std::vector<QueryEdge>{}
               : attribute_of_kin(snap, row, true, false);
}

std::vector<QueryEdge> attribute_below(const IndexSnapshot& snap, std::uint32_t node) {
    const Row row = snap.graph().ref(node).row;
    return row == kNoIndex || snap.symbols().kind[row] != NodeKind::field || !shared_name(snap, row)
               ? std::vector<QueryEdge>{}
               : attribute_of_kin(snap, row, false, true);
}

std::uint32_t declared_above(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    const auto& t = snap.symbols();
    const Row row = g.ref(node).row;
    if (row == kNoIndex || !assigned_attribute(snap, row)) {
        return kNoIndex;
    }
    const auto set_here = [&](std::uint32_t attribute) {
        return std::ranges::any_of(g.entity_in(attribute, EdgeKind::writes), [&](const auto& e) {
            auto by = certain(e) ? g.ref(e.node).row : kNoIndex;
            while (by != kNoIndex && by != SymbolTable::kNoRow && by != t.parent[row]) {
                by = t.parent[by];
            }
            return by == t.parent[row];
        });
    };
    if (set_here(node)) {
        return kNoIndex;
    }
    const auto bases = overridden_by(snap, node);
    const auto declared = std::ranges::find_if(bases, set_here);
    return declared == bases.end() ? kNoIndex : *declared;
}

std::vector<std::uint32_t> overridden_by(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    std::vector<std::uint32_t> out;
    if (!may_be_overridden(snap, node)) {
        return out;
    }
    const auto direct = g.entity_out(node, EdgeKind::overrides);
    const auto attributes = attribute_above(snap, node);
    if (direct.empty() && attributes.empty()) {
        return out;
    }
    std::set<std::uint32_t> seen{g.canonical(node)};
    const auto add = [&](const std::vector<QueryEdge>& edges) {
        for (const QueryEdge& e : edges) {
            if (seen.insert(g.canonical(e.node)).second) {
                out.push_back(e.node);
            }
        }
    };
    const auto above = [&](std::uint32_t from) {
        add(g.entity_out(from, EdgeKind::overrides));
        add(attribute_above(snap, from));
    };
    add(direct);
    add(attributes);
    for (std::size_t i = 0; i < out.size(); ++i) {
        above(out[i]);
    }
    return out;
}

BesideOverrides overridden_beside(const IndexSnapshot& snap, std::uint32_t node) {
    constexpr std::size_t kMostClasses = 256; // distinct canonical types, including the owner
    const auto& g = snap.graph();
    const auto& t = snap.symbols();
    std::vector<std::uint32_t> out;
    const Row method = g.ref(node).row;
    const Row owner = method == kNoIndex ? SymbolTable::kNoRow : t.parent[method];
    if (owner == SymbolTable::kNoRow || t.kind[method] != NodeKind::method ||
        !analysis::graph::names_type(t.kind[owner])) {
        return {};
    }
    const auto own = g.canonical(snap.row_node(owner));
    const auto children = g.entity_in(own, EdgeKind::extends);
    if (children.empty()) {
        return {}; // a sibling base requires a subclass that joins it to this owner
    }
    const bool php = t.language(method) == "php";
    std::map<std::uint32_t, std::uint32_t> named; // the class of each other method of the name
    std::set<std::uint32_t> known{own};
    /// Behind each of `classes`, from the one at `from` on: what is built on it, or it on.
    const auto climb = [&](std::vector<std::uint32_t>& classes, std::size_t from, bool up) {
        for (const QueryEdge& e :
             up ? g.entity_out(classes[from], EdgeKind::extends)
                : (from == 0 ? children : g.entity_in(classes[from], EdgeKind::extends))) {
            if (!certain(e)) {
                continue;
            }
            const auto candidate = g.canonical(e.node);
            if (known.insert(candidate).second) {
                if (known.size() > kMostClasses) {
                    return false;
                }
                classes.push_back(candidate);
            }
        }
        return true;
    };
    std::vector<std::uint32_t> heirs{own};
    for (std::size_t i = 0; i < heirs.size(); ++i) {
        if (!climb(heirs, i, false)) {
            // A unique name cannot have a beside target even when the type walk is capped.
            // Only ask on overflow: exact() materializes every namesake, not just a count.
            return {.targets = {}, .complete = snap.exact(t.name(method)).size() <= 1};
        }
    }
    std::vector<std::uint32_t> beside(heirs.begin() + 1, heirs.end());
    const auto built = beside.size();
    for (std::size_t i = 0; i < beside.size(); ++i) {
        // Only a base beside the owner needs a namesake lookup. Most methods have none;
        // building this table for each of them makes a batch quadratic in namesakes.
        if (i == built) {
            for (const Row row : snap.exact(t.name(method))) {
                if (t.kind[row] != NodeKind::method || t.name(row) != t.name(method) ||
                    t.parent[row] == SymbolTable::kNoRow) {
                    continue;
                }
                const auto owner_node = snap.row_node(t.parent[row]);
                const auto member_node = snap.row_node(row);
                if (owner_node == kNoIndex || member_node == kNoIndex) {
                    continue;
                }
                const auto cls = g.canonical(owner_node);
                if (cls == own) {
                    continue;
                }
                const auto member = php ? g.canonical(member_node) : member_node;
                const auto [it, fresh] = named.try_emplace(cls, member);
                if (php && !fresh && it->second != member) {
                    it->second = kNoIndex; // multiple distinct methods in this owner
                }
            }
        }
        if (const auto has = named.find(beside[i]); i >= built && has != named.end()) {
            if (has->second == kNoIndex) {
                return {.targets = {}, .complete = false};
            }
            out.push_back(has->second); // it overrides what is above it
        } else if (!climb(beside, i, true)) {
            return {.targets = {}, .complete = false};
        }
    }
    return {.targets = std::move(out)};
}

std::vector<QueryEdge> overriders_of(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    std::vector<QueryEdge> out;
    if (!may_be_overridden(snap, node)) {
        return out;
    }
    std::set<std::uint32_t> seen{g.canonical(node)};
    const auto below = [&](std::uint32_t of, bool sure) {
        for (const auto& edges :
             {g.entity_in(of, EdgeKind::overrides), attribute_below(snap, of)}) {
            for (QueryEdge e : edges) {
                if (seen.insert(g.canonical(e.node)).second) {
                    e.provenance = sure ? e.provenance : analysis::graph::Provenance::heuristic;
                    out.push_back(e);
                }
            }
        }
    };
    below(node, true);
    for (std::size_t i = 0; i < out.size(); ++i) {
        below(out[i].node, certain(out[i]));
    }
    return out;
}

bool runs_unnamed(const IndexSnapshot& snap, Row row) {
    const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
    return (defs.modifiers[snap.row_def(row)] & analysis::extract::modifier::implicit) != 0;
}

} // namespace ulsp::indexer
