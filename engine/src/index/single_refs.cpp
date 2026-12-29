#include "index/single_refs.hpp"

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
    : snap_(snap), ours_(std::move(ours)) {
    if (const auto row = snap.graph().ref(node).row; row != kNoIndex) {
        qualified_ = snap.symbols().qualified_name(row);
    }
}

bool SingleRefs::unrelated(std::uint32_t node) const {
    const auto row = snap_.graph().ref(node).row;
    if (row == kNoIndex) {
        return true; // a module of that name
    }
    // `Till` and its constructor `Till.Till`, `Ref` and `Ref<T&>`.
    const auto other = snap_.symbols().qualified_name(row);
    return !other.starts_with(qualified_) && !qualified_.starts_with(other);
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
        ours += ours_(*node) ? 1U : 0U;
        others += unrelated(*node) ? 1U : 0U;
    }
    return ours == rows.size()     ? RefMeaning::subject
           : ours != 0             ? RefMeaning::one_of
           : others == rows.size() ? RefMeaning::another
                                   : RefMeaning::open;
}

} // namespace ulsp::indexer
