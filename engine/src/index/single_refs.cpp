#include "index/single_refs.hpp"

#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/name_subject.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ulsp::indexer {

std::span<const ProvenRef> proven_ref(const IndexSnapshot& snap, std::uint32_t file,
                                      std::uint32_t ref) {
    const auto& rows = snap.files()[file]->resolved.proven_refs;
    return std::ranges::equal_range(rows, ref, {}, &ProvenRef::reference);
}

SingleRefs::SingleRefs(const IndexSnapshot& snap, std::uint32_t node,
                       std::function<bool(std::uint32_t node)> ours)
    : snap_(snap), own_(snap.graph().ref(node).row), ours_(std::move(ours)) {}

bool SingleRefs::may_be_ours(Row row) const {
    const auto& t = snap_.symbols();
    // `Ref` and `Ref<T&>`: a reference does not tell the cases of a template apart.
    const auto case_of = [&](Row a, Row b) {
        const auto one = t.qualified_name(a);
        const auto other = t.qualified_name(b);
        return other.starts_with(one) && other.substr(one.size()).starts_with('<');
    };
    const auto one = [&](Row a, Row b) {
        return a != kNoIndex && b != kNoIndex &&
               (a == b || case_of(a, b) || case_of(b, a) || SymbolParts::possible(snap_, a, b));
    };
    // `new Till()` is of the class and of its constructor.
    const auto made = [&](Row type, Row member) {
        return analysis::graph::names_type(t.kind[type]) &&
               one(type, type_of_member(snap_, member));
    };
    return setter_of(snap_, own_, row).has_value() || one(own_, row) || made(own_, row) ||
           made(row, own_);
}

bool SingleRefs::unrelated(std::uint32_t node) const {
    const auto [it, fresh] = unrelated_.try_emplace(node, true);
    if (const auto row = snap_.graph().ref(node).row; fresh && row != kNoIndex) {
        it->second = own_ == kNoIndex || !may_be_ours(row); // else a module of that name
    }
    return it->second;
}

RefMeaning SingleRefs::of(std::uint32_t file, std::uint32_t ref) const {
    const auto rows = proven_ref(snap_, file, ref);
    if (rows.empty()) {
        return RefMeaning::of_edge;
    }
    std::size_t ours = 0;
    std::size_t others = 0;
    for (const ProvenRef& row : rows) {
        const auto node = snap_.graph().dense(row.node);
        if (!node) {
            return RefMeaning::open;
        }
        const Row to = snap_.graph().ref(*node).row;
        const bool with_it =
            own_ != kNoIndex && to != kNoIndex && setter_of(snap_, own_, to).value_or(false);
        ours += with_it || ours_(*node) ? 1U : 0U;
        others += unrelated(*node) ? 1U : 0U;
    }
    return ours == rows.size()     ? RefMeaning::subject
           : ours != 0             ? RefMeaning::one_of
           : others == rows.size() ? RefMeaning::another
                                   : RefMeaning::open;
}

bool setter(std::string_view called, std::string_view name) noexcept {
    return called.size() == name.size() + 1 && called.ends_with('=') && called.starts_with(name);
}

const std::vector<std::uint32_t>& ProvenOf::of(std::uint32_t ref, std::uint32_t scope) {
    const auto rows = proven_ref(snap_, file_, ref);
    if (rows.empty()) {
        const auto [it, fresh] = by_scope_.try_emplace(scope);
        if (fresh) {
            it->second = by_edges(scope);
        }
        return it->second;
    }
    alone_.clear();
    for (const ProvenRef& row : rows) {
        const auto node = snap_.graph().dense(row.node);
        if (!node) {
            alone_.clear();
            break;
        }
        alone_.push_back(*node);
    }
    return alone_;
}

std::vector<std::uint32_t> ProvenOf::by_edges(std::uint32_t scope) const {
    const auto& record = *snap_.files()[file_];
    const auto from = snap_.graph().dense(
        scope == analysis::extract::kNone ? record.file_node : record.def_nodes[scope]);
    std::vector<std::uint32_t> out;
    if (!from) {
        return out;
    }
    for (const QueryEdge& e : snap_.graph().out(*from)) {
        const Row to = snap_.graph().ref(e.node).row;
        if (to == kNoIndex || !is_dependency(e.kind) ||
            (snap_.symbols().name(to) != name_ && !setter(snap_.symbols().name(to), name_))) {
            continue;
        }
        if (!certain(e)) {
            return {};
        }
        out.push_back(e.node);
    }
    return out;
}

} // namespace ulsp::indexer
