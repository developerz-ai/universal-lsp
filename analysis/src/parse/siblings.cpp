#include "analysis/parse/siblings.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"

namespace ulsp::analysis::parse {

SiblingIndex::Place SiblingIndex::place(TSNode node) {
    const TSNode parent = parent_of(node);
    if (ts_node_is_null(parent)) {
        return {};
    }
    const auto [family, fresh] = families_.try_emplace(key(parent));
    if (fresh) {
        family->second.begin = static_cast<std::uint32_t>(nodes_.size());
        for (const TSNode child : named_children(parent)) {
            places_.emplace(key(child), static_cast<std::uint32_t>(nodes_.size()));
            nodes_.push_back(child);
        }
        family->second.end = static_cast<std::uint32_t>(nodes_.size());
    }
    const auto at = places_.find(key(node));
    return at == places_.end() ? Place{} : Place{family->second, at->second};
}

std::span<const TSNode> SiblingIndex::before(TSNode node) {
    const Place p = place(node);
    return {nodes_.data() + p.family.begin, p.at - p.family.begin};
}

std::span<const TSNode> SiblingIndex::after(TSNode node) {
    const Place p = place(node);
    return p.family.end == 0 ? std::span<const TSNode>{}
                             : std::span(nodes_).subspan(p.at + 1, p.family.end - p.at - 1);
}

} // namespace ulsp::analysis::parse
