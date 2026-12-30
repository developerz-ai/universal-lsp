#include "index/asked_name.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/added_definitions.hpp"
#include "index/single_refs.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

bool inherits(EdgeKind kind) {
    return kind == EdgeKind::extends || kind == EdgeKind::extends_candidate ||
           kind == EdgeKind::implements;
}

template <class Map, class Key>
void add_found(const Map& map, const Key& key, std::vector<std::size_t>& out) {
    if (const auto it = map.find(key); it != map.end()) {
        out.insert(out.end(), it->second.begin(), it->second.end());
    }
}

} // namespace

AskedName::AskedName(const IndexSnapshot& snap, std::string_view text) : snap_(snap), text_(text) {}

void AskedName::add(std::size_t symbol, const NameSubject& subject) {
    symbols_.push_back(symbol);
    if (subject.name != text_) {
        by_attribute_.push_back(symbol);
        return;
    }
    crowded_ = crowded_ || subject.crowded;
    types_ = types_ || subject.type;
    special_ = special_ || subject.page_name != PageName::none || subject.qualified.ends_with('>');
    for (const auto node : subject.nodes) {
        by_node_[node].push_back(symbol);
        by_qualified_[snap_.symbols().qname_sid[snap_.graph().ref(node).row]].push_back(symbol);
    }
    if (subject.inherited && !subject.owner.empty()) {
        by_type_[subject.owner].push_back(symbol);
    }
    if (std::ranges::any_of(subject.nodes, [&](std::uint32_t node) {
            const auto& ref = snap_.graph().ref(node);
            return of_any_type(snap_, node) ||
                   adds_to_another(snap_.files()[ref.file]->extracted->surface(),
                                   snap_.row_def(ref.row));
        })) {
        of_any_type_.push_back(symbol);
    }
}

std::optional<std::vector<std::size_t>> AskedName::concerned(const ProvenPlace& place) const {
    const auto& t = snap_.symbols();
    const auto& g = snap_.graph();
    if (special_) {
        return std::nullopt;
    }
    Symbols out = by_attribute_;
    if (place.definition) {
        out.insert(out.end(), of_any_type_.begin(), of_any_type_.end());
    }
    for (const Row row : place.rows) {
        if (setter(t.name(row), text_) ||
            (t.name(row).starts_with('@') && t.name(row).substr(1) == text_)) {
            return std::nullopt; // `till.total = 1` is of `total=`, and `total` has to do with it
        }
        const auto node = snap_.row_node(row);
        const Row type = types_ ? member_of(snap_, row) : SymbolTable::kNoRow;
        // The cases of a template are renamed together, and with each its constructors.
        if (t.qualified_name(row).ends_with('>') ||
            (type != SymbolTable::kNoRow && t.qualified_name(type).ends_with('>'))) {
            return std::nullopt;
        }
        add_found(by_node_, node, out);
        add_found(by_qualified_, t.qname_sid[row], out);
        if (type != SymbolTable::kNoRow) { // the name of a constructor is its type's
            add_found(by_node_, snap_.row_node(type), out);
            add_found(by_qualified_, t.qname_sid[type], out);
        }
        // Swift: a link says a method of the name, and nobody asked for the labels
        // (told_by_labels).
        const bool nearest = t.language(row) == "swift" && analysis::graph::callable(t.kind[row]);
        if (!place.definition && !nearest) {
            continue;
        }
        // What overrides a method answers for it, and the other way round.
        for (const auto& edges :
             {g.entity_out(node, EdgeKind::overrides), g.entity_in(node, EdgeKind::overrides)}) {
            for (const QueryEdge& e : edges) {
                add_found(by_node_, e.node, out);
            }
        }
        if (const auto owner = owner_of(t, row); !owner.empty() && !by_type_.empty()) {
            const auto& found = relatives(owner);
            if (!found) {
                return std::nullopt;
            }
            out.insert(out.end(), found->begin(), found->end());
            // What the body of an enum's constant gives anew is told by the enum's name too.
            const Row up = t.parent[row];
            if (up != SymbolTable::kNoRow &&
                (t.kind[up] == NodeKind::enum_member || t.kind[up] == NodeKind::enum_)) {
                add_found(by_type_, owner, out);
            }
        }
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

std::optional<std::set<std::string_view>> AskedName::bases(std::string_view type) const {
    const auto& t = snap_.symbols();
    const auto& g = snap_.graph();
    constexpr std::size_t furthest = 256; // FileNames::related's
    std::vector<std::uint32_t> reached;
    std::set<std::uint32_t> seen;
    for (const Row row : snap_.exact(type)) {
        if (t.name(row) == type && analysis::graph::names_type(t.kind[row]) &&
            seen.insert(snap_.row_node(row)).second) {
            reached.push_back(snap_.row_node(row));
        }
    }
    std::set<std::string_view> out;
    for (std::size_t i = 0; i < reached.size(); ++i) {
        if (seen.size() >= furthest) {
            return std::nullopt;
        }
        if (const Row row = g.ref(reached[i]).row; row != kNoIndex && t.name(row) != type) {
            out.insert(t.name(row));
        }
        for (const QueryEdge& e : g.out(reached[i])) {
            if (inherits(e.kind) && seen.insert(e.node).second) {
                reached.push_back(e.node);
            }
        }
    }
    return out;
}

const std::optional<AskedName::Symbols>& AskedName::relatives(const std::string& type) const {
    const std::scoped_lock lock(relatives_mutex_); // what is in the map stays where it is
    const auto [it, fresh] = relatives_.try_emplace(type);
    if (!fresh) {
        return it->second;
    }
    if (!bases_read_) {
        bases_read_ = true;
        for (const auto& [owner, symbols] : by_type_) {
            const auto above = bases(owner);
            if (!above) {
                of_too_many_.insert(of_too_many_.end(), symbols.begin(), symbols.end());
                continue;
            }
            for (const auto base : *above) {
                auto& below = by_base_[base];
                below.insert(below.end(), symbols.begin(), symbols.end());
            }
        }
    }
    const auto above = bases(type);
    if (!above) {
        return it->second; // null
    }
    Symbols out = of_too_many_;
    for (const auto base : *above) {
        add_found(by_type_, base, out);
    }
    add_found(by_base_, std::string_view(type), out);
    return it->second = std::move(out);
}

} // namespace ulsp::indexer
