#include "index/shapes.hpp"

#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/base_names.hpp"
#include "index/file_text.hpp"
#include "index/name_subject.hpp"
#include "index/named_files.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::RefContext;
using analysis::extract::Visibility;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

bool is_member(NodeKind kind) {
    return kind == NodeKind::method || kind == NodeKind::field;
}

/// Whether the language goes by what a type has, for some of its types at least.
bool by_shape(std::string_view language) {
    return is_script(language) || language == "python";
}

bool used(const IndexSnapshot& snap, std::uint32_t node) {
    return std::ranges::any_of(snap.graph().entity_in(node),
                               [](const QueryEdge& e) { return is_dependency(e.kind); });
}

/// Whether type `row` says that it is a `Protocol`.
bool says_protocol(const IndexSnapshot& snap, Row row) {
    const auto& facts = snap.files()[snap.row_file(row)]->extracted->facts();
    const auto def = snap.row_def(row);
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.enclosing[r] == def && facts.refs.context[r] == RefContext::inherit &&
            last_part(facts.str(facts.refs.name[r])) == "Protocol") {
            return true;
        }
    }
    return false;
}

} // namespace

const Shapes::Type& Shapes::type(std::uint32_t node) {
    constexpr std::size_t most_types = 64; // it and its bases
    const auto [it, fresh] = types_.try_emplace(node);
    Type& out = it->second;
    if (!fresh) {
        return out;
    }
    const auto& g = snap_.graph();
    const auto& t = snap_.symbols();
    std::vector<std::uint32_t> chain{node};
    std::set<std::uint32_t> known{node};
    for (std::size_t i = 0; i < chain.size() && i < most_types; ++i) {
        for (const QueryEdge& e : g.entity_out(chain[i], EdgeKind::contains)) {
            const Row row = g.ref(e.node).row;
            if (row == kNoIndex || !is_member(t.kind[row])) {
                continue;
            }
            const auto& defs = snap_.files()[snap_.row_file(row)]->extracted->surface().defs;
            const auto def = snap_.row_def(row);
            const auto name = t.name(row);
            if ((defs.modifiers[def] & analysis::extract::modifier::static_) != 0 ||
                name == "constructor" || name == "__init__") {
                continue; // no object has it, or each its own
            }
            out.closed =
                out.closed || name.starts_with('#') ||
                (is_script(t.language(row)) && (defs.visibility[def] == Visibility::private_ ||
                                                defs.visibility[def] == Visibility::protected_));
            out.members.try_emplace(name, row);
        }
        out.open_ended = out.open_ended || snap_.base_names().open_ended(snap_, chain[i]);
        for (const auto base : snap_.base_names().of(snap_, chain[i])) {
            if (known.insert(base).second) {
                chain.push_back(base);
            }
        }
    }
    const Row row = g.ref(node).row;
    out.protocol = t.language(row) == "python" && says_protocol(snap_, row);
    return out;
}

bool Shapes::optional(Row member) {
    const auto [it, fresh] = optional_.try_emplace(member, false);
    if (!fresh || !is_script(snap_.symbols().language(member))) {
        return it->second;
    }
    // `shut?(): void`, which the index does not keep. A file that has changed says nothing of it.
    const auto& record = *snap_.files()[snap_.row_file(member)];
    const FileText held(scan_, record.path);
    const auto name = record.extracted->surface().defs.name_range[snap_.row_def(member)].bytes;
    const auto text = held.view();
    it->second = name.end <= text.size() &&
                 text.substr(name.begin, name.end - name.begin) == snap_.symbols().name(member) &&
                 text.substr(name.end).starts_with('?');
    return it->second;
}

bool Shapes::has_shape_of(std::uint32_t own, std::uint32_t asked) {
    const Type& has = type(own);
    const Type& wants = type(asked);
    const bool script = is_script(snap_.symbols().language(snap_.graph().ref(asked).row));
    if (wants.closed || (!script && !wants.protocol)) {
        return false;
    }
    return has.open_ended || std::ranges::all_of(wants.members, [&](const auto& member) {
               return has.members.contains(member.first) || optional(member.second);
           });
}

std::vector<std::uint32_t> Shapes::stood_for(std::uint32_t node) {
    const auto& t = snap_.symbols();
    const Row row = snap_.graph().ref(node).row;
    std::vector<std::uint32_t> out;
    if (row == kNoIndex || !is_member(t.kind[row]) || !by_shape(t.language(row)) ||
        t.parent[row] == SymbolTable::kNoRow || t.kind[t.parent[row]] != NodeKind::class_) {
        return out;
    }
    const auto own = snap_.row_node(t.parent[row]);
    for (const Row other : snap_.exact(t.name(row))) {
        const Row asked = t.parent[other];
        if (t.name(other) != t.name(row) || !is_member(t.kind[other]) ||
            asked == SymbolTable::kNoRow || asked == t.parent[row] ||
            is_script(t.language(other)) != is_script(t.language(row)) ||
            !by_shape(t.language(other))) {
            continue;
        }
        const bool itself =
            t.name(asked) == t.name(t.parent[row]) && snap_.row_file(asked) == snap_.row_file(row);
        const auto kind = t.kind[asked];
        const bool a_type =
            kind == NodeKind::interface || kind == NodeKind::class_ || kind == NodeKind::type;
        // An interface called as the class beside it is more of that.
        if (a_type && !itself && used(snap_, snap_.row_node(other)) &&
            has_shape_of(own, snap_.row_node(asked))) {
            out.push_back(snap_.row_node(other));
        }
    }
    return out;
}

} // namespace ulsp::indexer
