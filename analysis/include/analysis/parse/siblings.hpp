// The siblings of a node, without tree-sitter's walk from the root for every call.
//
// ts_node_prev_sibling and ts_node_next_sibling find the node's parent first, by a
// descent from the root that scans the children of each level, and then scan the
// parent's own. A walk from sibling to sibling costs the square of its length, and so
// does a single step from each of many siblings: 20 000 comment lines above one Rust
// function took 15 s. Here a parent's children are read once, whoever asks.
#ifndef ULSP_ANALYSIS_PARSE_SIBLINGS_HPP
#define ULSP_ANALYSIS_PARSE_SIBLINGS_HPP

#include <tree_sitter/api.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::parse {

/// Nodes of several trees may be asked about; the trees must outlive it. A node's parent
/// comes from parse::parent_of.
class SiblingIndex {
public:
    /// The named siblings before `node`, or after it, in document order: none for a root
    /// and for an anonymous node. Valid until the next call.
    std::span<const TSNode> before(TSNode node);
    std::span<const TSNode> after(TSNode node);

private:
    struct Key {
        const void* id;
        std::uint32_t start;

        bool operator==(const Key&) const = default;
    };

    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            return std::hash<const void*>{}(k.id) ^ (std::size_t{k.start} * 0x9e3779b97f4a7c15U);
        }
    };

    /// All of one parent's named children in nodes_: [begin, end).
    struct Family {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
    };

    struct Place {
        Family family;
        std::uint32_t at = 0; // the node itself, in nodes_
    };

    static Key key(TSNode node) { return {node.id, ts_node_start_byte(node)}; }

    /// An empty family for a node without a place among named siblings.
    Place place(TSNode node);

    std::vector<TSNode> nodes_; // the named children of every parent read, one after another
    std::unordered_map<Key, Family, KeyHash> families_; // by parent
    std::unordered_map<Key, std::uint32_t, KeyHash> places_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_SIBLINGS_HPP
